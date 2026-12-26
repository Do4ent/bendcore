// Dimension chains (stage E3; docs/assembly/TOLERANCE_CHAINS.md). Independent references: hand calculation of a
// three-link chain (frame 100, sleeve 30, gear 60, gap 10), the formulas T = sum T_i and T = t*sqrt(sum lambda T^2),
// numerical integration of the normal density for the percent out of tolerance, ISO 286 table values.

#include "assembly_document_helpers.hpp"
#include "../modeling/modeling_document_test_util.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/tolerance_chains.hpp>
#include <bendcore/drawing_v2/tolerances.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
namespace fs = std::filesystem;
namespace m = bendcore::modeling;
namespace tu = bendcore::modeling::testutil;

namespace {

// A plate of length `length` along X: a box (parameter "length") or an extruded sketch rectangle (DistanceX).
std::string boxText(const std::string& length) {
    m::PartDocument doc(m::partRegistry());
    tu::add(doc, {"Box", "Body", "", {{"length", length}, {"width", "20"}, {"height", "10"}}, {}, {}, false});
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc.toJson().value();
}

std::string sketchText(const std::string& length) {
    m::PartDocument doc(m::partRegistry());
    m::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    m::SketchBuilder sb;
    sb.rectangle("0", "0", length, "20");
    sk.sketch = sb.build();
    EXPECT_TRUE(doc.addFeature(sk).ok());
    m::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "10"}};
    ex.links = {{"sketch", "Profile"}};
    EXPECT_TRUE(doc.addFeature(ex).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc.toJson().value();
}

std::uint32_t faceAt(const TopoDS_Shape& shape, double x, double nx) {
    auto i = findFace(shape, [&](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
        if (s.GetType() != GeomAbs_Plane) return false;
        const gp_Ax3 a = s.Plane().Position();
        gp_Dir n = a.XDirection().Crossed(a.YDirection());
        if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
        return std::abs(a.Location().X() - x) < 1e-7 && std::abs(n.X() - nx) < 1e-9;
    });
    EXPECT_TRUE(i.has_value()) << "no face x=" << x << " n=" << nx;
    return i.value_or(0);
}

// Frame with a 100 mm pocket (x in [0, 100]), sleeve 30 and gear 60 stacked against the left wall: gap 10.
struct Scene {
    fs::path dir;
    PartResolver resolver;
    AssemblyDocument doc{"Chain"};
    DefinitionId frame = 0, sleeve = 0, gear = 0;
    OccurrenceId f = 0, s = 0, g = 0;
    MateId m1 = 0, m2 = 0;

    Scene() {
        dir = fs::path(BENDCORE_ASSEMBLY_TEST_TMP_DIR) / "chain";
        fs::remove_all(dir);
        fs::create_directories(dir);
        std::ofstream(dir / "sleeve.json") << sketchText("30");
        std::ofstream(dir / "gear.json") << boxText("60");
        resolver = filePartResolver(m::partRegistry(), dir.string());
        frame = doc.addPart("Frame", {cut(box(-10, -5, -5, 120, 30, 30), box(0, -6, 0, 100, 32, 40)), {}, {}, {}, {}, {}, false}).value();
        sleeve = doc.addPartFromSource("Sleeve", "sleeve.json", resolver).value();
        gear = doc.addPartFromSource("Gear", "gear.json", resolver).value();
        f = doc.addOccurrence(frame, Transform::identity()).value();
        s = doc.addOccurrence(sleeve, Transform::identity()).value();
        g = doc.addOccurrence(gear, Transform::fromTranslation(Vec3(30, 0, 0))).value();
        EXPECT_TRUE(doc.setFixed(f, true).ok());
        m1 = doc.addMate(MateSpec::coincident(ref(f, 0, 1), ref(s, 0, -1))).value();
        m2 = doc.addMate(MateSpec::coincident(ref(s, 30, 1), ref(g, 0, -1))).value();
    }
    ~Scene() { fs::remove_all(dir); }
    const TopoDS_Shape& shapeOf(OccurrenceId o) const { return doc.definition(doc.findOccurrence(o)->definition).shape; }
    GeometryRef ref(OccurrenceId o, double x, double nx) const {
        return {{o}, ElementRef::face(faceAt(shapeOf(o), x, nx)), EntityUse::Auto, std::nullopt};
    }
    // closing link: gear right face -> right wall of the pocket
    GeometryRef gearRight() const { return ref(g, 60, 1); }
    GeometryRef wall() const { return ref(f, 100, -1); }
};

ChainTolerance limits(double upper, double lower) { return {ChainToleranceKind::Limits, "", upper, lower}; }

ToleranceChain builtChain(const Scene& x) {
    auto c = buildToleranceChain(x.doc, x.gearRight(), x.wall(), {m::partRegistry()});
    EXPECT_TRUE(c.ok()) << (c.ok() ? "" : c.error().message);
    return c.value();
}

// Tolerances of the hand calculation: A1 = 100 +0.2/0, A2 = 30 0/-0.1, A3 = 60 0/-0.15.
void assign(ToleranceChain& c) {
    for (ChainLink& l : c.links) {
        if (l.tolerance.kind == ChainToleranceKind::Contact) continue;
        if (l.dimension.rfind("Body/", 0) == 0) l.tolerance = limits(0.0, -0.15);
        else if (l.dimension.empty()) l.tolerance = limits(0.2, 0.0);
        else l.tolerance = limits(0.0, -0.1);
    }
}

// Percent of a normal variable outside [lo, hi] by Simpson integration of the density inside the limits.
double integratedOut(double mean, double sigma, double lo, double hi) {
    const int n = 20000;
    const double h = (hi - lo) / n;
    auto pdf = [&](double x) {
        return std::exp(-0.5 * std::pow((x - mean) / sigma, 2)) / (sigma * std::sqrt(2 * kPi));
    };
    double sum = pdf(lo) + pdf(hi);
    for (int i = 1; i < n; ++i) sum += pdf(lo + i * h) * (i % 2 ? 4 : 2);
    return 100.0 * (1.0 - sum * h / 3.0);
}

}  // namespace

TEST(ToleranceChains, PartDimensionsOfBoxAndSketch) {
    auto box = partDimensions(boxText("60"), m::partRegistry());
    ASSERT_TRUE(box.ok());
    bool length = false;
    for (const auto& d : box.value())
        if (d.key == "Body/length") length = std::abs(d.value - 60) < 1e-9;
    EXPECT_TRUE(length);
    auto sk = partDimensions(sketchText("30"), m::partRegistry());
    ASSERT_TRUE(sk.ok());
    bool x = false;
    for (const auto& d : sk.value())
        if (d.key.rfind("Profile/c", 0) == 0 && std::abs(d.value - 30) < 1e-9) x = true;
    EXPECT_TRUE(x);
}

TEST(ToleranceChains, BuiltThroughMatesAndDimensionsWithDirections) {
    Scene x;
    ToleranceChain c = builtChain(x);
    ASSERT_EQ(c.links.size(), 5u);  // gear, contact, sleeve, contact, frame
    EXPECT_EQ(c.links[0].kind, ChainLinkKind::Part);
    EXPECT_EQ(c.links[0].dimension, "Body/length");
    EXPECT_EQ(c.links[1].mate, x.m2);
    EXPECT_EQ(c.links[2].dimension.rfind("Profile/c", 0), 0u);
    EXPECT_EQ(c.links[3].mate, x.m1);
    EXPECT_TRUE(c.links[4].dimension.empty());  // the frame has no part document

    const ChainEvaluation open = evaluateToleranceChain(x.doc, c);
    EXPECT_FALSE(open.ok());  // no tolerances yet
    EXPECT_EQ(open.problems.size(), 3u);
    for (const auto& p : open.problems) EXPECT_EQ(p.code, ChainProblemCode::NoTolerance);

    assign(c);
    const ChainEvaluation e = evaluateToleranceChain(x.doc, c);
    ASSERT_TRUE(e.ok());
    EXPECT_NEAR(e.nominal, 10.0, 1e-7);  // measured between the faces
    EXPECT_NEAR(e.sumNominal, -60 - 30 + 100, 1e-7);
    EXPECT_NEAR(e.closureError, 0.0, 1e-7);
    EXPECT_EQ(e.links[0].direction, -1);
    EXPECT_EQ(e.links[2].direction, -1);
    EXPECT_EQ(e.links[4].direction, 1);
    EXPECT_EQ(e.links[0].coefficient, -1.0);  // linear links: xi = direction
    EXPECT_EQ(e.links[4].coefficient, 1.0);
}

TEST(ToleranceChains, ThreeLinkHandCalculation) {
    Scene x;
    ToleranceChain c = builtChain(x);
    assign(c);
    c.required = ChainRequirement{0.35, 0.10};
    const ChainEvaluation e = evaluateToleranceChain(x.doc, c);
    ASSERT_TRUE(e.ok());
    // Maximum-minimum: ES = 0.2 - (-0.15 - 0.1) = 0.45, EI = 0, T = 0.2 + 0.1 + 0.15.
    EXPECT_NEAR(e.calculation.maxMin.upper, 0.45, 1e-12);
    EXPECT_NEAR(e.calculation.maxMin.lower, 0.0, 1e-12);
    EXPECT_NEAR(e.calculation.maxMin.tolerance, 0.45, 1e-12);
    // Probabilistic, normal law, t = 3: T = sqrt(0.2^2 + 0.1^2 + 0.15^2); middle = 0.1 + 0.05 + 0.075.
    const double t = std::sqrt(0.04 + 0.01 + 0.0225);
    EXPECT_NEAR(e.calculation.probabilistic.tolerance, t, 1e-12);
    EXPECT_NEAR(e.calculation.probabilistic.middle, 0.225, 1e-12);
    EXPECT_NEAR(e.calculation.probabilistic.upper, 0.225 + t / 2, 1e-12);
    EXPECT_NEAR(e.calculation.probabilistic.lower, 0.225 - t / 2, 1e-12);
    EXPECT_NEAR(e.links[4].shareMaxMin, 100 * 0.2 / 0.45, 1e-9);
    EXPECT_NEAR(e.links[0].shareMaxMin, 100 * 0.15 / 0.45, 1e-9);
    EXPECT_NEAR(e.links[4].shareProbabilistic, 100 * 0.04 / 0.0725, 1e-9);
    EXPECT_NEAR(e.links[2].shareProbabilistic, 100 * 0.01 / 0.0725, 1e-9);
    ASSERT_TRUE(e.outPercent.has_value());
    EXPECT_NEAR(*e.outPercent, integratedOut(0.225, t / 6, 0.10, 0.35), 1e-6);
    EXPECT_NEAR(*e.outPercent, 0.535, 0.01);

    // Uniform distribution of every link: lambda = 1/3, T grows by sqrt(3); t = 2 scales it by 2/3.
    for (ChainLink& l : c.links) l.law.lambda = 1.0 / 3.0;
    EXPECT_NEAR(evaluateToleranceChain(x.doc, c).calculation.probabilistic.tolerance, std::sqrt(3.0) * t, 1e-12);
    c.risk = 2.0;
    EXPECT_NEAR(evaluateToleranceChain(x.doc, c).calculation.probabilistic.tolerance, std::sqrt(3.0) * t * 2 / 3, 1e-12);
    // Asymmetry alpha shifts the middle by alpha*T/2 with the sign of the link.
    c.links[4].law.alpha = 0.2;
    EXPECT_NEAR(evaluateToleranceChain(x.doc, c).calculation.probabilistic.middle, 0.225 + 0.2 * 0.1, 1e-12);
}

TEST(ToleranceChains, Iso286ClassesAreTheOnesOfTheDrawings) {
    Scene x;
    ToleranceChain c = builtChain(x);
    assign(c);
    c.links[0].tolerance = {ChainToleranceKind::Class, "h11", 0, 0};  // 60: 0 / -0.190
    c.links[4].tolerance = {ChainToleranceKind::Class, "H11", 0, 0};  // 100: +0.220 / 0
    const ChainEvaluation e = evaluateToleranceChain(x.doc, c);
    ASSERT_TRUE(e.ok());
    EXPECT_NEAR(e.links[0].lower, -0.190, 1e-12);
    EXPECT_NEAR(e.links[4].upper, 0.220, 1e-12);
    EXPECT_NEAR(e.calculation.maxMin.tolerance, 0.190 + 0.1 + 0.220, 1e-12);
    c.links[0].tolerance.cls = "q7";
    const ChainEvaluation bad = evaluateToleranceChain(x.doc, c);
    ASSERT_EQ(bad.problems.size(), 1u);
    EXPECT_EQ(bad.problems[0].code, ChainProblemCode::BadTolerance);
}

TEST(ToleranceChains, OpenChainAndInterferenceSign) {
    Scene x;
    ToleranceChain c = builtChain(x);
    assign(c);
    ToleranceChain broken = c;
    broken.links.pop_back();  // without the frame the chain does not close
    const ChainEvaluation e = evaluateToleranceChain(x.doc, broken);
    ASSERT_EQ(e.problems.size(), 1u);
    EXPECT_EQ(e.problems[0].code, ChainProblemCode::NotClosed);
    EXPECT_NEAR(e.closureError, 100.0, 1e-7);
    // Manual links replace the removed one.
    auto manual = manualChainLink(x.doc, x.ref(x.f, 0, 1), x.wall());
    ASSERT_TRUE(manual.ok());
    manual.value().tolerance = limits(0.2, 0.0);
    broken.links.push_back(manual.value());
    EXPECT_TRUE(evaluateToleranceChain(x.doc, broken).ok());
    // A gear moved past the wall: the closing link between facing faces becomes negative.
    ASSERT_TRUE(x.doc.setMateSuppressed(x.m2, true).ok());
    ASSERT_TRUE(x.doc.setPlacement(x.g, Transform::fromTranslation(Vec3(45, 0, 0))).ok());
    EXPECT_NEAR(evaluateToleranceChain(x.doc, c).nominal, -5.0, 1e-7);
}

TEST(ToleranceChains, StoredChainsUndoAndFormat) {
    Scene x;
    EXPECT_GE(AssemblyDocument::kFormatVersion, 30);
    ToleranceChain c = builtChain(x);
    assign(c);
    c.required = ChainRequirement{0.35, 0.1};
    c.links[0].law = {1.0 / 6.0, 0.1};
    AssemblyHistory history(x.doc);
    ASSERT_TRUE(history.apply("add chain", [&](AssemblyDocument& d) -> Status {
                           auto r = d.addToleranceChain(c);
                           if (!r) return Status::failure(r.error().code, r.error().message);
                           return std::monostate{};
                       }).ok());
    ASSERT_EQ(history.document().toleranceChains().size(), 1u);
    EXPECT_EQ(history.document().toleranceChains()[0].id, "Chain001");
    ASSERT_TRUE(x.doc.addToleranceChain(c).ok());
    ASSERT_TRUE(x.doc.setDimensionTolerance(x.gear, "Body/length", limits(0.0, -0.3)).ok());
    // A new chain takes the tolerance remembered for the part dimension.
    EXPECT_EQ(builtChain(x).links[0].tolerance, limits(0.0, -0.3));

    const std::string text = x.doc.toJson().value();
    auto back = AssemblyDocument::fromJson(text, {x.resolver, {}, false});
    ASSERT_TRUE(back.ok()) << back.error().message;
    ASSERT_EQ(back.value().document.toleranceChains().size(), 1u);
    const ToleranceChain& r = back.value().document.toleranceChains()[0];
    EXPECT_EQ(r.links.size(), 5u);
    EXPECT_EQ(r.links[0].law, (ChainLaw{1.0 / 6.0, 0.1}));
    EXPECT_EQ(r.required, (ChainRequirement{0.35, 0.1}));
    ASSERT_EQ(back.value().document.dimensionTolerances().size(), 1u);
    const ChainEvaluation e1 = evaluateToleranceChain(x.doc, x.doc.toleranceChains()[0]);
    const ChainEvaluation e2 = evaluateToleranceChain(back.value().document, r);
    ASSERT_TRUE(e2.ok());
    EXPECT_NEAR(e1.calculation.probabilistic.tolerance, e2.calculation.probabilistic.tolerance, 1e-12);

    auto old = nlohmann::json::parse(text);
    old["version"] = 28;
    EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), {x.resolver, {}, false}).ok());
    ASSERT_TRUE(history.undo().ok());
    EXPECT_TRUE(history.document().toleranceChains().empty());
}

TEST(ToleranceChains, Report) {
    Scene x;
    ToleranceChain c = builtChain(x);
    EXPECT_FALSE(toleranceChainSheet(c, evaluateToleranceChain(x.doc, c), ChainSheetFormat::Svg, true).ok());
    assign(c);
    c.name = "A";
    const ChainEvaluation e = evaluateToleranceChain(x.doc, c);
    const std::string csv = toleranceChainCsv(x.doc, c, e, false);
    EXPECT_NE(csv.find("Nominal, mm"), std::string::npos);
    EXPECT_NE(csv.find("+0.4500"), std::string::npos);
    EXPECT_NE(toleranceChainCsv(x.doc, c, e, true).find("\"+0,4500\""), std::string::npos);
    auto svg = toleranceChainSheet(c, e, ChainSheetFormat::Svg, true);
    ASSERT_TRUE(svg.ok()) << svg.error().message;
    EXPECT_NE(svg.value().find("<svg"), std::string::npos);
    auto dxf = toleranceChainSheet(c, e, ChainSheetFormat::Dxf, false);
    ASSERT_TRUE(dxf.ok()) << dxf.error().message;
    EXPECT_NE(dxf.value().find("LWPOLYLINE"), std::string::npos);
}

// ---- stage F10: planar and angular chains, the inverse problem

namespace {

// Rods (cylinders along Z) at the given places; the references are their cylinder faces (axes).
struct Rods {
    AssemblyDocument doc{"Planar"};
    DefinitionId def = 0;
    TopoDS_Shape shape;
    std::vector<OccurrenceId> occ;
    explicit Rods(const std::vector<Transform>& places) {
        shape = cylinder(0, 0, 0, 5, 10);
        def = doc.addPart("Rod", {shape, {}, {}, {}, {}, {}, false}).value();
        for (const Transform& t : places) occ.push_back(doc.addOccurrence(def, t).value());
    }
    GeometryRef axis(std::size_t i) const {
        return {{occ[i]}, ElementRef::face(cylinderFace(shape, 5)), EntityUse::Auto, std::nullopt};
    }
};

Transform at(double x, double y, double z = 0.0) { return Transform::fromTranslation(Vec3(x, y, z)); }

ChainLink manual(const AssemblyDocument& doc, const GeometryRef& from, const GeometryRef& to, double upper, double lower) {
    auto link = manualChainLink(doc, from, to);
    EXPECT_TRUE(link.ok()) << (link.ok() ? "" : link.error().message);
    link.value().tolerance = limits(upper, lower);
    return link.value();
}

ToleranceChain planar(const Rods& r, std::size_t a, std::size_t b) {
    ToleranceChain c;
    c.type = ChainType::Planar;
    c.a = r.axis(a);
    c.b = r.axis(b);
    return c;
}

}  // namespace

TEST(ToleranceChainsF10, CoefficientsOfTheCalculation) {
    // xi = 0.5 and -2: ES = 0.5*0.1 + (-2)*(-0.3) = 0.65, EI = 0.5*(-0.1) + (-2)*0.2 = -0.45 (hand calculation).
    ChainTerm a{1, 0.1, -0.1, 1.0 / 9.0, 0.0, 0.5};
    ChainTerm b{-1, 0.2, -0.3, 1.0 / 9.0, 0.0, 2.0};
    const ChainCalculation c = calculateChain({a, b}, 3.0);
    EXPECT_NEAR(c.maxMin.upper, 0.65, 1e-12);
    EXPECT_NEAR(c.maxMin.lower, -0.45 - 0.0, 1e-12);
    EXPECT_NEAR(c.maxMin.tolerance, 0.5 * 0.2 + 2.0 * 0.5, 1e-12);
    EXPECT_NEAR(c.probabilistic.tolerance, 3.0 * std::sqrt((0.25 * 0.04 + 4.0 * 0.25) / 9.0), 1e-12);
    EXPECT_NEAR(c.shareMaxMin[0], 100.0 * 0.1 / 1.1, 1e-9);
    // The default coefficient 1 reproduces the old terms.
    const ChainCalculation d = calculateChain({{1, 0.2, 0.0, 1.0 / 9.0, 0.0}, {-1, 0.0, -0.1, 1.0 / 9.0, 0.0}}, 3.0);
    EXPECT_NEAR(d.maxMin.upper, 0.3, 1e-12);
    EXPECT_NEAR(d.maxMin.lower, 0.0, 1e-12);
}

TEST(ToleranceChainsF10, PlanarTriangle) {
    Rods r({at(0, 0), at(40, 0), at(40, 30), at(0, 30)});
    ToleranceChain c = planar(r, 0, 2);
    c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05), manual(r.doc, r.axis(1), r.axis(2), 0.1, -0.1)};
    const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
    ASSERT_TRUE(e.ok()) << (e.problems.empty() ? "" : e.problems[0].detail);
    EXPECT_EQ(e.type, ChainType::Planar);
    EXPECT_EQ(e.unit, "mm");
    EXPECT_NEAR(e.nominal, 50.0, 1e-9);
    EXPECT_NEAR(e.links[0].coefficient, 0.8, 1e-12);
    EXPECT_NEAR(e.links[1].coefficient, 0.6, 1e-12);
    EXPECT_NEAR(e.closureError, 0.0, 1e-9);
    EXPECT_NEAR(e.calculation.maxMin.tolerance, 0.2, 1e-12);
    EXPECT_NEAR(e.calculation.probabilistic.tolerance, std::sqrt(0.08 * 0.08 + 0.12 * 0.12), 1e-12);  // 0.14422
    EXPECT_NEAR(e.calculation.probabilistic.tolerance, 0.14422, 1e-5);
    // Non-linear check: the true diagonal of the extreme links.
    EXPECT_NEAR(std::hypot(40.05, 30.1) - 50.0, 0.1, 1e-3);
    EXPECT_NEAR(std::hypot(39.95, 29.9) - 50.0, -0.1, 1e-3);

    // The walk through (0,30) gives the same xi (swapped) and the same tolerance.
    ToleranceChain around = planar(r, 0, 2);
    around.links = {manual(r.doc, r.axis(0), r.axis(3), 0.1, -0.1), manual(r.doc, r.axis(3), r.axis(2), 0.05, -0.05)};
    const ChainEvaluation f = evaluateToleranceChain(r.doc, around);
    ASSERT_TRUE(f.ok());
    EXPECT_NEAR(f.links[0].coefficient, 0.6, 1e-12);
    EXPECT_NEAR(f.links[1].coefficient, 0.8, 1e-12);
    EXPECT_NEAR(f.calculation.maxMin.tolerance, 0.2, 1e-12);
    EXPECT_NEAR(f.calculation.probabilistic.tolerance, e.calculation.probabilistic.tolerance, 1e-12);
}

TEST(ToleranceChainsF10, PlanarNegativeCoefficientSwapsTheDeviations) {
    Rods r({at(0, 0), at(40, 0), at(40, 30), at(0, 30)});
    ToleranceChain c = planar(r, 0, 2);
    // (0,0) -> (40,0) -> (40,30) -> (0,30) -> (40,30): the last two links cancel in the sum; the first of them goes
    // against the closing direction (xi = -0.8) and has the deviations +0.05 / -0.03.
    c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.0, 0.0), manual(r.doc, r.axis(1), r.axis(2), 0.0, 0.0),
               manual(r.doc, r.axis(2), r.axis(3), 0.05, -0.03), manual(r.doc, r.axis(3), r.axis(2), 0.0, 0.0)};
    const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
    ASSERT_TRUE(e.ok());
    EXPECT_EQ(e.links[2].direction, -1);
    EXPECT_NEAR(e.links[2].coefficient, -0.8, 1e-12);
    EXPECT_NEAR(e.calculation.maxMin.upper, -0.8 * -0.03, 1e-12);  // xi * EI
    EXPECT_NEAR(e.calculation.maxMin.lower, -0.8 * 0.05, 1e-12);   // xi * ES
    EXPECT_NEAR(e.calculation.maxMin.tolerance, 0.8 * 0.08, 1e-12);
    EXPECT_NEAR(e.closureError, 0.0, 1e-9);
}

TEST(ToleranceChainsF10, PlanarAngularToleranceOfALink) {
    Rods r({at(0, 0), at(40, 0), at(40, 30)});
    ToleranceChain c = planar(r, 0, 2);
    c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05), manual(r.doc, r.axis(1), r.axis(2), 0.1, -0.1)};
    c.links[1].angle = limits(0.1, -0.1);  // degrees
    const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
    ASSERT_TRUE(e.ok());
    ASSERT_EQ(e.angleTerms.size(), 1u);
    EXPECT_EQ(e.angleTerms[0].link, 1);
    const double rad = 0.2 * std::acos(-1.0) / 180.0;  // 0.0034907
    EXPECT_NEAR(std::abs(e.angleTerms[0].coefficient), 30.0 * std::sin(std::atan2(0.8, 0.6)), 1e-9);  // L sin(theta) = 24
    EXPECT_NEAR(e.angleTerms[0].tolerance, 24.0 * rad, 1e-9);  // 0.08378
    EXPECT_NEAR(e.calculation.maxMin.tolerance, 0.2 + 24.0 * rad, 1e-9);
    // Numerical differentiation: the second link turned by +-0.1 degree about (40, 0).
    const double d = 0.1 * std::acos(-1.0) / 180.0;
    auto closing = [&](double turn) { return 40.0 * 0.8 + 30.0 * (-std::sin(turn) * 0.8 + std::cos(turn) * 0.6); };
    EXPECT_NEAR(std::abs(closing(d) - closing(-d)), e.angleTerms[0].tolerance, 1e-6);
    // Shares: three terms (link, link, angle) that add up to 100 %.
    EXPECT_NEAR(e.links[0].shareMaxMin + e.links[1].shareMaxMin + e.angleTerms[0].shareMaxMin, 100.0, 1e-9);
    EXPECT_NEAR(e.links[0].shareProbabilistic + e.links[1].shareProbabilistic + e.angleTerms[0].shareProbabilistic, 100.0, 1e-9);
    // A class is not an angle tolerance.
    c.links[1].angle = ChainTolerance{ChainToleranceKind::Class, "h7", 0, 0};
    const ChainEvaluation bad = evaluateToleranceChain(r.doc, c);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.problems[0].code, ChainProblemCode::BadTolerance);
}

TEST(ToleranceChainsF10, PlanarProblems) {
    {  // a rod tilted out of the plane
        Rods r({at(0, 0), at(40, 0), Transform::fromAxisAngle(Vec3::UnitX(), 0.3, Vec3(40, 30, 0))});
        ToleranceChain c = planar(r, 0, 2);
        c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05), manual(r.doc, r.axis(1), r.axis(2), 0.1, -0.1)};
        const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
        ASSERT_FALSE(e.ok());
        EXPECT_EQ(e.problems[0].code, ChainProblemCode::NotCoplanar);
        EXPECT_STREQ(toString(e.problems[0].code), "notCoplanar");
    }
    {  // links that do not reach the closing element
        Rods r({at(0, 0), at(40, 0), at(40, 30)});
        ToleranceChain c = planar(r, 0, 2);
        c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05)};
        const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
        ASSERT_FALSE(e.ok());
        EXPECT_EQ(e.problems.back().code, ChainProblemCode::NotClosed);
        EXPECT_NEAR(e.closureError, std::hypot(0.0, 30.0), 1e-9);
    }
    {  // a plane face has no reference point
        Rods r({at(0, 0), at(40, 0)});
        ToleranceChain c = planar(r, 0, 1);
        const GeometryRef top{{r.occ[0]}, ElementRef::face(horizontalFace(r.shape, 10, 1)), EntityUse::Auto, std::nullopt};
        c.links = {manual(r.doc, top, r.axis(1), 0.05, -0.05)};
        const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
        ASSERT_FALSE(e.ok());
        EXPECT_EQ(e.problems[0].code, ChainProblemCode::UnsupportedElement);
    }
    {  // no tolerance
        Rods r({at(0, 0), at(40, 0)});
        ToleranceChain c = planar(r, 0, 1);
        c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05)};
        c.links[0].tolerance = {};
        EXPECT_EQ(evaluateToleranceChain(r.doc, c).problems[0].code, ChainProblemCode::NoTolerance);
    }
}

TEST(ToleranceChainsF10, AngularChains) {
    const auto tilted = [](double deg) {
        return Transform::fromAxisAngle(Vec3::UnitY(), deg * std::acos(-1.0) / 180.0);
    };
    Rods r({tilted(0), tilted(30), tilted(75)});
    ToleranceChain c;
    c.type = ChainType::Angular;
    c.a = r.axis(0);
    c.b = r.axis(2);
    c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.1, -0.1), manual(r.doc, r.axis(1), r.axis(2), 0.2, -0.2)};
    const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
    ASSERT_TRUE(e.ok()) << (e.problems.empty() ? "" : e.problems[0].detail);
    EXPECT_EQ(e.unit, "deg");
    EXPECT_NEAR(e.nominal, 75.0, 1e-9);
    EXPECT_NEAR(e.links[0].nominal, 30.0, 1e-9);
    EXPECT_NEAR(e.links[1].nominal, 45.0, 1e-9);
    EXPECT_NEAR(e.calculation.maxMin.upper, 0.3, 1e-12);
    EXPECT_NEAR(e.calculation.maxMin.lower, -0.3, 1e-12);
    EXPECT_NEAR(e.calculation.probabilistic.upper, std::sqrt(0.2) / 2.0, 1e-12);
    EXPECT_NEAR(e.calculation.probabilistic.tolerance, 0.4472, 1e-4);  // +-0.2236
    // A tolerance class does not apply to an angle.
    ToleranceChain k = c;
    k.links[0].tolerance = ChainTolerance{ChainToleranceKind::Class, "h7", 0, 0};
    EXPECT_EQ(evaluateToleranceChain(r.doc, k).problems[0].code, ChainProblemCode::BadTolerance);
    // Links that do not add up to the closing angle.
    ToleranceChain open = c;
    open.links[1] = manual(r.doc, r.axis(1), r.axis(2), 0.2, -0.2);
    open.b = r.axis(1);
    const ChainEvaluation o = evaluateToleranceChain(r.doc, open);
    ASSERT_FALSE(o.ok());
    EXPECT_EQ(o.problems.back().code, ChainProblemCode::NotClosed);
}

TEST(ToleranceChainsF10, AngularOrientedPlanesTakeTheirAngleModulo360) {
    // Top faces of three plates turned about Y by 0, 100 and 300 degrees (normals are oriented): the closing angle
    // from the first to the last about n = a x b is 60 degrees, the links about the same n are 260 and 160.
    AssemblyDocument doc{"Planes"};
    const TopoDS_Shape plate = box(-20, -20, 0, 40, 40, 10);
    const DefinitionId def = doc.addPart("Plate", {plate, {}, {}, {}, {}, {}, false}).value();
    const auto turned = [&](double deg) {
        return doc.addOccurrence(def, Transform::fromAxisAngle(Vec3::UnitY(), deg * std::acos(-1.0) / 180.0)).value();
    };
    const OccurrenceId o0 = turned(0), o1 = turned(100), o2 = turned(300);
    const auto top = [&](OccurrenceId o) {
        return GeometryRef{{o}, ElementRef::face(horizontalFace(plate, 10, 1)), EntityUse::Auto, std::nullopt};
    };
    ToleranceChain c;
    c.type = ChainType::Angular;
    c.a = top(o0);
    c.b = top(o2);
    c.links = {manual(doc, top(o0), top(o1), 0.1, -0.1), manual(doc, top(o1), top(o2), 0.1, -0.1)};
    const ChainEvaluation e = evaluateToleranceChain(doc, c);
    ASSERT_TRUE(e.ok()) << (e.problems.empty() ? "" : e.problems[0].detail);
    EXPECT_NEAR(e.nominal, 60.0, 1e-9);
    EXPECT_NEAR(e.links[0].nominal, 260.0, 1e-9);
    EXPECT_NEAR(e.links[1].nominal, 160.0, 1e-9);
    EXPECT_NEAR(e.closureError, 0.0, 1e-9);  // 420 = 60 modulo 360
}

TEST(ToleranceChainsF10, DistributeEqual) {
    const std::vector<DistributeLink> three = {{100, 1.0}, {30, 1.0}, {60, 1.0}};
    auto r = distributeTolerance(0.45, three, DistributeMethod::MaxMin, DistributeRule::Equal, 3.0);
    ASSERT_TRUE(r.ok()) << r.error().message;
    for (const auto& p : r.value().links) EXPECT_NEAR(p.tolerance, 0.15, 1e-12);
    EXPECT_NEAR(r.value().achieved, 0.45, 1e-12);
    EXPECT_NEAR(r.value().reserve, 0.0, 1e-12);
    // Field js: +-T/2; H: 0/+T; h: -T/0.
    EXPECT_NEAR(r.value().links[0].upper, 0.075, 1e-12);
    auto h = distributeTolerance(0.45, {{100, 1.0, 1.0 / 9.0, false, 0, 0, "H"}, {30, 1.0, 1.0 / 9.0, false, 0, 0, "h"}},
                                 DistributeMethod::MaxMin, DistributeRule::Equal, 3.0);
    ASSERT_TRUE(h.ok());
    EXPECT_NEAR(h.value().links[0].upper, 0.225, 1e-12);
    EXPECT_NEAR(h.value().links[0].lower, 0.0, 1e-12);
    EXPECT_NEAR(h.value().links[1].lower, -0.225, 1e-12);
    // Probabilistic, t = 3, lambda = 1/9: T = T_delta / (t sqrt(sum lambda xi^2)) = 0.45 / sqrt(3) each.
    auto p = distributeTolerance(0.45, three, DistributeMethod::Probabilistic, DistributeRule::Equal, 3.0);
    ASSERT_TRUE(p.ok());
    EXPECT_NEAR(p.value().links[0].tolerance, 0.45 / std::sqrt(3.0), 1e-12);
    EXPECT_NEAR(p.value().achieved, 0.45, 1e-12);
    // xi = 0.8 and 0.6 (the planar triangle): T = 0.2 / (0.8 + 0.6).
    auto xi = distributeTolerance(0.2, {{40, 0.8}, {30, 0.6}}, DistributeMethod::MaxMin, DistributeRule::Equal, 3.0);
    ASSERT_TRUE(xi.ok());
    EXPECT_NEAR(xi.value().links[0].tolerance, 0.2 / 1.4, 1e-12);
}

TEST(ToleranceChainsF10, DistributeFixedLinks) {
    std::vector<DistributeLink> links = {{100, 1.0}, {30, 1.0}, {60, 1.0}};
    links[0].fixed = true;
    links[0].fixedUpper = 0.05;
    links[0].fixedLower = -0.05;  // T = 0.10
    auto r = distributeTolerance(0.45, links, DistributeMethod::MaxMin, DistributeRule::Equal, 3.0);
    ASSERT_TRUE(r.ok());
    EXPECT_TRUE(r.value().links[0].fixed);
    EXPECT_NEAR(r.value().links[0].tolerance, 0.10, 1e-12);
    EXPECT_NEAR(r.value().links[1].tolerance, 0.175, 1e-12);
    EXPECT_NEAR(r.value().links[2].tolerance, 0.175, 1e-12);
    // The fixed links use everything up.
    links[0].fixedUpper = 0.3;
    links[0].fixedLower = -0.3;
    EXPECT_FALSE(distributeTolerance(0.45, links, DistributeMethod::MaxMin, DistributeRule::Equal, 3.0).ok());
    for (auto& l : links) l.fixed = true;
    EXPECT_FALSE(distributeTolerance(0.45, links, DistributeMethod::MaxMin, DistributeRule::Equal, 3.0).ok());
}

TEST(ToleranceChainsF10, DistributeSameGradeAgainstIso286) {
    const std::vector<DistributeLink> three = {{100, 1.0}, {30, 1.0}, {60, 1.0}};
    auto r = distributeTolerance(0.45, three, DistributeMethod::MaxMin, DistributeRule::SameGrade, 3.0);
    ASSERT_TRUE(r.ok()) << r.error().message;
    // Hand calculation: i = 0.45 cbrt(D) + 0.001 D with D = sqrt(80*120), sqrt(18*30), sqrt(50*80) -> 2.172, 1.307,
    // 1.856 um; a = 450 / 5.335 = 84.3; IT10 = 140 + 84 + 120 = 344 um fits, IT11 = 220 + 130 + 190 = 540 does not.
    EXPECT_EQ(r.value().grade, 10);
    EXPECT_NEAR(r.value().unitCount, 450.0 / 5.335, 0.05);
    EXPECT_NEAR(r.value().links[0].tolerance, 0.140, 1e-9);
    EXPECT_NEAR(r.value().links[1].tolerance, 0.084, 1e-9);
    EXPECT_NEAR(r.value().links[2].tolerance, 0.120, 1e-9);
    EXPECT_NEAR(r.value().achieved, 0.344, 1e-9);
    EXPECT_NEAR(r.value().reserve, 0.106, 1e-9);
    EXPECT_EQ(r.value().links[0].cls, "js10");
    EXPECT_NEAR(r.value().links[0].upper, 0.070, 1e-9);
    EXPECT_NEAR(r.value().links[1].upper, 0.042, 1e-9);
    EXPECT_NEAR(r.value().links[2].lower, -0.060, 1e-9);
    // The proposal is the table of the drawing: the same deviations as limitDeviations.
    auto dev = bendcore::drawing_v2::annotations::limitDeviations(100.0, "js10");
    ASSERT_TRUE(dev.ok());
    EXPECT_NEAR(r.value().links[0].upper * 1000.0, dev.value().upperUm, 1e-9);
    // Fields H and h.
    std::vector<DistributeLink> fields = three;
    fields[0].field = "H";
    fields[1].field = "h";
    auto f = distributeTolerance(0.45, fields, DistributeMethod::MaxMin, DistributeRule::SameGrade, 3.0);
    ASSERT_TRUE(f.ok());
    EXPECT_EQ(f.value().links[0].cls, "H10");
    EXPECT_NEAR(f.value().links[0].upper, 0.140, 1e-9);
    EXPECT_NEAR(f.value().links[0].lower, 0.0, 1e-9);
    EXPECT_EQ(f.value().links[1].cls, "h10");
    EXPECT_NEAR(f.value().links[1].lower, -0.084, 1e-9);
}

TEST(ToleranceChainsF10, DistributeSameGradeProbabilisticAndErrors) {
    const std::vector<DistributeLink> three = {{100, 1.0}, {30, 1.0}, {60, 1.0}};
    // t = 3, lambda = 1/9: the condition is sqrt(sum IT^2) <= T_delta. ISO 286 values for 100, 30 and 60 mm (um):
    // IT10 140/84/120, IT11 220/130/190 -> sqrt(101400) = 318.43 um fits 0.35 mm; IT12 350/210/300 -> sqrt(256600) =
    // 506.6 um does not.
    auto r = distributeTolerance(0.35, three, DistributeMethod::Probabilistic, DistributeRule::SameGrade, 3.0);
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().grade, 11);
    EXPECT_NEAR(r.value().achieved, 0.318434, 1e-6);
    EXPECT_NEAR(r.value().reserve, 0.35 - 0.318434, 1e-6);
    // The same required tolerance with max-min: IT10 (344 um) is the last grade whose arithmetic sum fits, so the
    // probabilistic sum really is the one that is used above.
    auto arithmetic = distributeTolerance(0.35, three, DistributeMethod::MaxMin, DistributeRule::SameGrade, 3.0);
    ASSERT_TRUE(arithmetic.ok());
    EXPECT_EQ(arithmetic.value().grade, 10);
    EXPECT_NEAR(arithmetic.value().achieved, 0.344, 1e-9);
    // Over 500 mm is refused, deliberately.
    auto big = distributeTolerance(1.0, {{600, 1.0}, {30, 1.0}}, DistributeMethod::MaxMin, DistributeRule::SameGrade, 3.0);
    ASSERT_FALSE(big.ok());
    EXPECT_NE(big.error().message.find("500"), std::string::npos);
    // No grade fits: the message names the smallest reachable tolerance (IT1 of 100 and 30 mm: 2.5 + 1.5 um).
    auto none = distributeTolerance(0.0001, {{100, 1.0}, {30, 1.0}}, DistributeMethod::MaxMin, DistributeRule::SameGrade, 3.0);
    ASSERT_FALSE(none.ok());
    EXPECT_NE(none.error().message.find("0.0040"), std::string::npos) << none.error().message;
    // A grade not defined for a small nominal is skipped (IT14 and coarser for sizes up to 1 mm).
    auto small = distributeTolerance(0.5, {{0.5, 1.0}, {0.8, 1.0}}, DistributeMethod::MaxMin, DistributeRule::SameGrade, 3.0);
    ASSERT_TRUE(small.ok());
    EXPECT_EQ(small.value().grade, 13);  // IT14 and coarser are undefined up to 1 mm; IT13 up to 3 mm is 140 um
    EXPECT_NEAR(small.value().achieved, 0.28, 1e-9);
    EXPECT_FALSE(distributeTolerance(0.0, three, DistributeMethod::MaxMin, DistributeRule::Equal, 3.0).ok());
}

TEST(ToleranceChainsF10, ToleranceUnitMatchesIso286) {
    const double D = std::sqrt(80.0 * 120.0);
    auto i = bendcore::drawing_v2::annotations::toleranceUnitUm(100.0);
    ASSERT_TRUE(i.ok());
    EXPECT_NEAR(i.value(), 0.45 * std::cbrt(D) + 0.001 * D, 1e-12);
    EXPECT_NEAR(i.value(), 2.172, 1e-3);
    // IT7 = 16 i for 100 mm (ISO 286-1): 16 * 2.172 = 34.8 -> table 35 um.
    EXPECT_NEAR(16.0 * i.value(), 35.0, 0.5);
    auto first = bendcore::drawing_v2::annotations::toleranceUnitUm(2.0);
    ASSERT_TRUE(first.ok());
    EXPECT_NEAR(first.value(), 0.45 * std::cbrt(std::sqrt(3.0)) + 0.001 * std::sqrt(3.0), 1e-12);
    EXPECT_FALSE(bendcore::drawing_v2::annotations::toleranceUnitUm(4000.0).ok());
}

TEST(ToleranceChainsF10, FormatV39) {
    EXPECT_GE(AssemblyDocument::kFormatVersion, 39);
    Rods r({at(0, 0), at(40, 0), at(40, 30)});
    ToleranceChain c = planar(r, 0, 2);
    c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05), manual(r.doc, r.axis(1), r.axis(2), 0.1, -0.1)};
    c.links[1].angle = limits(0.1, -0.1);
    ASSERT_TRUE(r.doc.addToleranceChain(c).ok());
    ToleranceChain ang = c;
    ang.type = ChainType::Angular;
    ang.links[1].angle.reset();
    ASSERT_TRUE(r.doc.addToleranceChain(ang).ok());
    ToleranceChain lin = c;
    lin.type = ChainType::Linear;
    lin.links[1].angle.reset();
    ASSERT_TRUE(r.doc.addToleranceChain(lin).ok());

    const std::string text = r.doc.toJson().value();
    auto json = nlohmann::json::parse(text);
    EXPECT_EQ(json["toleranceChains"][0]["type"], "planar");
    EXPECT_EQ(json["toleranceChains"][1]["type"], "angular");
    EXPECT_FALSE(json["toleranceChains"][2].contains("type"));  // a linear chain has no key
    EXPECT_TRUE(json["toleranceChains"][0]["links"][1].contains("angle"));
    auto back = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(back.ok()) << back.error().message;
    const auto& chains = back.value().document.toleranceChains();
    ASSERT_EQ(chains.size(), 3u);
    EXPECT_EQ(chains[0].type, ChainType::Planar);
    EXPECT_EQ(chains[1].type, ChainType::Angular);
    EXPECT_EQ(chains[2].type, ChainType::Linear);
    ASSERT_TRUE(chains[0].links[1].angle.has_value());
    EXPECT_EQ(*chains[0].links[1].angle, limits(0.1, -0.1));
    EXPECT_FALSE(chains[0].links[0].angle.has_value());

    // A file of an older version with the new fields is refused; an old file without them reads as before.
    for (const int version : {30, 37, 38}) {
        auto old = json;
        old["version"] = version;
        EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), {}).ok()) << version;
        auto linear = old;
        linear["toleranceChains"].erase(linear["toleranceChains"].begin(), linear["toleranceChains"].begin() + 2);
        linear["toleranceChains"][0]["links"][1].erase("angle");
        auto ok = AssemblyDocument::fromJson(linear.dump(), {});
        EXPECT_TRUE(ok.ok()) << version << (ok.ok() ? "" : ok.error().message);
    }
    auto bad = json;
    bad["toleranceChains"][0]["type"] = "spatial";
    EXPECT_FALSE(AssemblyDocument::fromJson(bad.dump(), {}).ok());
    auto newer = json;
    newer["version"] = AssemblyDocument::kFormatVersion + 1;
    EXPECT_FALSE(AssemblyDocument::fromJson(newer.dump(), {}).ok());
}

TEST(ToleranceChainsF10, ReportOfPlanarAndAngularChains) {
    Rods r({at(0, 0), at(40, 0), at(40, 30)});
    ToleranceChain c = planar(r, 0, 2);
    c.name = "P";
    c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05), manual(r.doc, r.axis(1), r.axis(2), 0.1, -0.1)};
    c.links[1].angle = limits(0.1, -0.1);
    const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
    ASSERT_TRUE(e.ok());
    const std::string csv = toleranceChainCsv(r.doc, c, e, false);
    EXPECT_NE(csv.find(",xi,Unit,"), std::string::npos);
    EXPECT_NE(csv.find("Angular tolerance of link 2"), std::string::npos);
    EXPECT_NE(csv.find(",0.8000,mm,"), std::string::npos);
    auto svg = toleranceChainSheet(c, e, ChainSheetFormat::Svg, false);
    ASSERT_TRUE(svg.ok()) << svg.error().message;
}

// ---- review items: mixed angular chains, points, validation, the angular term in the inverse problem

TEST(ToleranceChainsF10, AngularMixedAxisAndPlaneNormalKeepTheModulusOfEachLink) {
    // Axis at 0 degrees, the top-face normal of a plate turned by 100 degrees, an axis at 150 degrees. Links touching
    // an axis are lines (modulo 180); the chain closes modulo 180.
    AssemblyDocument doc{"Mixed"};
    const TopoDS_Shape rod = cylinder(0, 0, 0, 5, 10);
    const TopoDS_Shape plate = box(-20, -20, 0, 40, 40, 10);
    const DefinitionId rodDef = doc.addPart("Rod", {rod, {}, {}, {}, {}, {}, false}).value();
    const DefinitionId plateDef = doc.addPart("Plate", {plate, {}, {}, {}, {}, {}, false}).value();
    const auto turn = [](double deg) { return Transform::fromAxisAngle(Vec3::UnitY(), deg * std::acos(-1.0) / 180.0); };
    const OccurrenceId r0 = doc.addOccurrence(rodDef, turn(0)).value();
    const OccurrenceId p1 = doc.addOccurrence(plateDef, turn(100)).value();
    const OccurrenceId r2 = doc.addOccurrence(rodDef, turn(150)).value();
    const GeometryRef a{{r0}, ElementRef::face(cylinderFace(rod, 5)), EntityUse::Auto, std::nullopt};
    const GeometryRef b{{r2}, ElementRef::face(cylinderFace(rod, 5)), EntityUse::Auto, std::nullopt};
    const GeometryRef n{{p1}, ElementRef::face(horizontalFace(plate, 10, 1)), EntityUse::Auto, std::nullopt};
    ToleranceChain c;
    c.type = ChainType::Angular;
    c.a = a;
    c.b = b;
    c.links = {manual(doc, a, n, 0.1, -0.1), manual(doc, n, b, 0.1, -0.1)};
    const ChainEvaluation e = evaluateToleranceChain(doc, c);
    ASSERT_TRUE(e.ok()) << (e.problems.empty() ? "" : e.problems[0].detail);
    EXPECT_NEAR(e.nominal, 150.0, 1e-9);
    EXPECT_NEAR(e.links[0].nominal, 100.0, 1e-9);
    EXPECT_NEAR(e.links[1].nominal, 50.0, 1e-9);
    EXPECT_NEAR(e.closureError, 0.0, 1e-9);
    // The line a with the normal turned the other way round: 100 + 180 = 280 degrees is the same line angle, 100.
    const OccurrenceId p2 = doc.addOccurrence(plateDef, turn(280)).value();
    ToleranceChain flipped = c;
    const GeometryRef n2{{p2}, ElementRef::face(horizontalFace(plate, 10, 1)), EntityUse::Auto, std::nullopt};
    flipped.links = {manual(doc, a, n2, 0.1, -0.1), manual(doc, n2, b, 0.1, -0.1)};
    const ChainEvaluation f = evaluateToleranceChain(doc, flipped);
    ASSERT_TRUE(f.ok());
    EXPECT_NEAR(f.links[0].nominal, 100.0, 1e-9);  // not 280: a line has no sense
    EXPECT_NEAR(f.links[1].nominal, 50.0, 1e-9);
}

TEST(ToleranceChainsF10, PlanarAndAngularChainsWithPoints) {
    // Planar chain of points only: the circle centres on the top of three rods (z = 10), the plane from three points.
    Rods r({at(0, 0), at(40, 0), at(40, 30)});
    const auto centre = [&](std::size_t i) {
        for (std::uint32_t k = 0; k < 16; ++k) {
            const GeometryRef ref{{r.occ[i]}, ElementRef::edge(k), EntityUse::Point, std::nullopt};
            auto e = r.doc.worldEntity(ref);
            if (e && e.value().type == EntityType::Point && std::abs(e.value().point.z() - 10.0) < 1e-9) return ref;
        }
        ADD_FAILURE() << "no circle edge at z = 10";
        return r.axis(i);
    };
    ToleranceChain c;
    c.type = ChainType::Planar;
    c.a = centre(0);
    c.b = centre(2);
    c.links = {manual(r.doc, centre(0), centre(1), 0.05, -0.05), manual(r.doc, centre(1), centre(2), 0.1, -0.1)};
    const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
    ASSERT_TRUE(e.ok()) << (e.problems.empty() ? "" : e.problems[0].detail);
    EXPECT_NEAR(e.nominal, 50.0, 1e-9);
    EXPECT_NEAR(e.links[0].coefficient, 0.8, 1e-12);
    EXPECT_NEAR(e.calculation.maxMin.tolerance, 0.2, 1e-12);
    // The canonical normal is +Z whatever the sign of the points' plane.
    EXPECT_NEAR(e.axis[0], 0.8, 1e-12);
    // A fourth point off the plane of the first three is not coplanar.
    Rods raised({at(0, 0), at(40, 0), at(40, 30), at(0, 30, 3)});
    const auto top = [&](std::size_t i) {
        for (std::uint32_t k = 0; k < 16; ++k) {
            const GeometryRef ref{{raised.occ[i]}, ElementRef::edge(k), EntityUse::Point, std::nullopt};
            auto en = raised.doc.worldEntity(ref);
            if (en && en.value().type == EntityType::Point && en.value().point.z() > 9.0) return ref;  // the upper circle
        }
        ADD_FAILURE() << "no upper circle edge";
        return raised.axis(i);
    };
    ToleranceChain off = c;
    off.a = top(0);
    off.b = top(2);
    off.links = {manual(raised.doc, top(0), top(1), 0.05, -0.05), manual(raised.doc, top(1), top(3), 0.05, -0.05),
                 manual(raised.doc, top(3), top(2), 0.05, -0.05)};
    const ChainEvaluation o = evaluateToleranceChain(raised.doc, off);
    ASSERT_FALSE(o.ok());
    EXPECT_EQ(o.problems[0].code, ChainProblemCode::NotCoplanar);
}

TEST(ToleranceChainsF10, AngularChainWithAPointIsUnsupported) {
    Rods r({at(0, 0), at(40, 0)});
    const auto centre = [&](std::size_t i) {
        for (std::uint32_t k = 0; k < 16; ++k) {
            const GeometryRef ref{{r.occ[i]}, ElementRef::edge(k), EntityUse::Point, std::nullopt};
            auto e = r.doc.worldEntity(ref);
            if (e && e.value().type == EntityType::Point) return ref;
        }
        return r.axis(i);
    };
    ToleranceChain c;
    c.type = ChainType::Angular;
    c.a = r.axis(0);
    c.b = r.axis(1);
    c.links = {manual(r.doc, r.axis(0), centre(1), 0.1, -0.1)};
    const ChainEvaluation e = evaluateToleranceChain(r.doc, c);
    ASSERT_FALSE(e.ok());
    EXPECT_EQ(e.problems[0].code, ChainProblemCode::UnsupportedElement);
    EXPECT_EQ(e.problems[0].link, 0);
}

TEST(ToleranceChainsF10, AngularToleranceOfALinkIsValidated) {
    Rods r({at(0, 0), at(40, 0)});
    ToleranceChain c = planar(r, 0, 1);
    c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05)};
    for (const ChainTolerance& bad : {limits(-0.1, 0.1), limits(std::nan(""), 0.0), ChainTolerance{ChainToleranceKind::Class, "", 0, 0},
                                      ChainTolerance{ChainToleranceKind::Class, "h7", 0, 0}}) {
        ToleranceChain t = c;
        t.links[0].angle = bad;
        EXPECT_FALSE(r.doc.addToleranceChain(t).ok());
    }
    ToleranceChain linear = c;
    linear.type = ChainType::Linear;
    linear.links[0].angle = limits(0.1, -0.1);
    EXPECT_FALSE(r.doc.addToleranceChain(linear).ok());
    ToleranceChain good = c;
    good.links[0].angle = limits(0.1, -0.1);
    EXPECT_TRUE(r.doc.addToleranceChain(good).ok());
}

TEST(ToleranceChainsF10, PlanarAngularTermDoesNotDependOnTheAxisSign) {
    // The same asymmetric angular tolerance gives the same closing deviations whichever way the axes point: the sign of
    // the normal of the plane is canonical.
    const auto run = [](const Transform& flip) {
        // The first rod turned by 180 degrees about X keeps its place but its axis points the other way (-Z).
        Rods q({flip, at(40, 0), at(40, 30)});
        ToleranceChain c = planar(q, 0, 2);
        c.links = {manual(q.doc, q.axis(0), q.axis(1), 0.05, -0.05), manual(q.doc, q.axis(1), q.axis(2), 0.1, -0.1)};
        c.links[1].angle = limits(0.3, -0.1);
        return evaluateToleranceChain(q.doc, c);
    };
    const ChainEvaluation a = run(Transform::identity());
    const ChainEvaluation b = run(Transform::fromAxisAngle(Vec3::UnitX(), std::acos(-1.0), Vec3::Zero()));
    ASSERT_TRUE(a.ok() && b.ok());
    EXPECT_NEAR(a.calculation.maxMin.upper, b.calculation.maxMin.upper, 1e-9);
    EXPECT_NEAR(a.calculation.maxMin.lower, b.calculation.maxMin.lower, 1e-9);
    // xi' = (n x v).d = -24 mm/rad with n = +Z: ES = 0.8*0.05 + 0.6*0.1 + (-24)*(-0.1 deg in rad), EI = ... + (-24)*(0.3 deg).
    const double rad = std::acos(-1.0) / 180.0;
    EXPECT_NEAR(a.calculation.maxMin.upper, 0.04 + 0.06 + 24.0 * 0.1 * rad, 1e-9);
    EXPECT_NEAR(a.calculation.maxMin.lower, -0.04 - 0.06 - 24.0 * 0.3 * rad, 1e-9);
}

TEST(ToleranceChainsF10, AngularTermIsSubtractedInTheInverseProblem) {
    Rods r({at(0, 0), at(40, 0), at(40, 30)});
    ToleranceChain c = planar(r, 0, 2);
    c.links = {manual(r.doc, r.axis(0), r.axis(1), 0.05, -0.05), manual(r.doc, r.axis(1), r.axis(2), 0.1, -0.1)};
    c.required = ChainRequirement{0.1, -0.1};  // T = 0.2
    DistributeChainOptions options;
    auto plain = distributeChainTolerance(r.doc, c, options);
    ASSERT_TRUE(plain.ok()) << plain.error().message;
    ASSERT_EQ(plain.value().links.size(), 2u);
    EXPECT_NEAR(plain.value().links[0].tolerance, 0.2 / 1.4, 1e-12);
    EXPECT_NEAR(plain.value().reserve, 0.0, 1e-12);
    // With +-0.1 degree on the second link its term 24 * 0.2 deg = 0.083776 mm is kept: 0.2 - 0.083776 = 0.116224 left.
    c.links[1].angle = limits(0.1, -0.1);
    auto kept = distributeChainTolerance(r.doc, c, options);
    ASSERT_TRUE(kept.ok());
    ASSERT_EQ(kept.value().links.size(), 2u);  // the term is not a proposal
    const double term = 24.0 * 0.2 * std::acos(-1.0) / 180.0;
    EXPECT_NEAR(kept.value().links[0].tolerance, (0.2 - term) / 1.4, 1e-12);
    EXPECT_NEAR(kept.value().achieved, 0.2, 1e-12);  // proposals + the angular term
    EXPECT_NEAR(kept.value().reserve, 0.0, 1e-12);
    // Same grade: the term is counted in the sum and in the reserve.
    options.rule = DistributeRule::SameGrade;
    auto grade = distributeChainTolerance(r.doc, c, options);
    ASSERT_TRUE(grade.ok());
    // IT10 (100 and 84 um) would need 0.0800 + 0.0504 + 0.0838 = 0.2142 mm > 0.2: IT9 (62 and 52 um) is the grade.
    EXPECT_EQ(grade.value().grade, 9);
    EXPECT_NEAR(grade.value().achieved, 0.8 * 0.062 + 0.6 * 0.052 + term, 1e-9);
    EXPECT_NEAR(grade.value().reserve, 0.2 - grade.value().achieved, 1e-12);
    // An angular chain and a missing required tolerance are refused.
    ToleranceChain angular = c;
    angular.type = ChainType::Angular;
    EXPECT_FALSE(distributeChainTolerance(r.doc, angular, options).ok());
    c.required.reset();
    EXPECT_FALSE(distributeChainTolerance(r.doc, c, options).ok());
    options.requiredT = 0.2;
    EXPECT_TRUE(distributeChainTolerance(r.doc, c, options).ok());
}
