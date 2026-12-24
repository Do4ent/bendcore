// Dimension chains (stage E3; docs/assembly/TOLERANCE_CHAINS.md). Independent references: hand calculation of a
// three-link chain (frame 100, sleeve 30, gear 60, gap 10), the formulas T = sum T_i and T = t*sqrt(sum lambda T^2),
// numerical integration of the normal density for the percent out of tolerance, ISO 286 table values.

#include "assembly_document_helpers.hpp"
#include "../modeling/modeling_document_test_util.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/tolerance_chains.hpp>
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
