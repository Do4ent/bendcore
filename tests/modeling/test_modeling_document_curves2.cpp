// Кривые уровня 2 в документе детали (этап B2a, docs/modeling/CURVES_LEVEL2.md): винтовая линия,
// кривая через точки, проекция, пересечение, составная кривая, кривая по уравнению, линия разъёма,
// пружина, моделированная резьба; кинематика и массив по кривой. Каждая модель перестраивается
// при изменении размера; эталоны — формулы (длина витка, теорема Паппа, основной профиль ГОСТ 9150),
// файл v15 читается и перестраивается.

#include "modeling_document_test_util.hpp"
#include "reference_parts.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;
using namespace bendcore::modeling::refparts;

namespace {

FeatureTable table(std::vector<std::string> columns, std::vector<std::vector<std::string>> rows) {
    return FeatureTable{std::move(columns), std::move(rows)};
}

FeatureSpec helixSpec(const std::string& id, std::map<std::string, std::string> params, std::map<std::string, std::string> options = {}) {
    FeatureSpec s;
    s.type = "Helix";
    s.id = id;
    s.parameters = std::move(params);
    s.options = std::move(options);
    return s;
}

// Plain decimal notation (the expression language has no exponent form).
std::string fixed(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.12f", v);
    return buf;
}

double helixLength(double r, double p, double n) { return n * std::sqrt(std::pow(2 * kPi * r, 2) + p * p); }

std::shared_ptr<const CurveResult> curveOf(const PartDocument& doc, const std::string& id) {
    auto i = info(doc, id);
    EXPECT_TRUE(i.curve != nullptr) << id << ": " << messages(i);
    return i.curve;
}

double distanceToEdges(const TopoDS_Shape& curve, const gp_Pnt& p) {
    double best = 1e300;
    for (TopExp_Explorer ex(curve, TopAbs_EDGE); ex.More(); ex.Next()) {
        double f, l;
        auto c = BRep_Tool::Curve(TopoDS::Edge(ex.Current()), f, l);
        GeomAPI_ProjectPointOnCurve proj(p, c, f, l);
        if (proj.NbPoints() > 0) best = std::min(best, proj.LowerDistance());
    }
    return best;
}

TopoDS_Face lateralFace(const TopoDS_Shape& s) {
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next())
        if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == GeomAbs_Cylinder) return TopoDS::Face(ex.Current());
    return {};
}

int faceCount(const TopoDS_Shape& s) {
    int n = 0;
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) ++n;
    return n;
}

}  // namespace

TEST(DocumentCurves2, HelixLengthFollowsVariablesAndSurvivesRebuild) {
    PartDocument doc{partRegistry()};
    setVar(doc, "R", 10);
    setVar(doc, "P", 4);
    setVar(doc, "N", 6);
    add(doc, helixSpec("H", {{"radius", "R"}, {"pitch", "P"}, {"turns", "N"}}));
    doc.rebuild();
    ASSERT_EQ(info(doc, "H").state, FeatureState::Ok) << messages(info(doc, "H"));
    auto c = curveOf(doc, "H");
    EXPECT_NEAR(c->length, helixLength(10, 4, 6), 1e-6 * helixLength(10, 4, 6));
    EXPECT_EQ(c->kind, "helix");
    ASSERT_TRUE(c->axis.has_value());
    EXPECT_NEAR(c->axis->Direction().Z(), 1.0, 1e-12);
    EXPECT_FALSE(c->closed);
    EXPECT_GT(c->named->count(ElementKind::Edge), 0u);
    // The body is untouched: no solid in the part.
    EXPECT_TRUE(doc.finalShape().isNull() || volume(doc.finalShape().shape()) == 0.0);

    setVar(doc, "R", 14);
    setVar(doc, "N", 3.5);
    doc.rebuild();
    EXPECT_NEAR(curveOf(doc, "H")->length, helixLength(14, 4, 3.5), 1e-6 * helixLength(14, 4, 3.5));

    // Definitions by height: the same curve.
    add(doc, helixSpec("H2", {{"radius", "14"}, {"pitch", "4"}, {"height", "14"}}, {{"definition", "heightPitch"}}));
    doc.rebuild();
    EXPECT_NEAR(curveOf(doc, "H2")->length, curveOf(doc, "H")->length, 1e-6 * curveOf(doc, "H")->length);
    // Left hand: the same length, the opposite turn.
    ASSERT_TRUE(doc.setOption("H2", "hand", "left").ok());
    doc.rebuild();
    EXPECT_NEAR(curveOf(doc, "H2")->length, curveOf(doc, "H")->length, 1e-6 * curveOf(doc, "H")->length);
    // Invalid input is diagnosed, the rest of the tree stays.
    ASSERT_TRUE(doc.setParameter("H2", "pitch", "0").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "H2").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "H2")).find("pitch"), std::string::npos) << messages(info(doc, "H2"));
    EXPECT_EQ(info(doc, "H").state, FeatureState::Ok);

    // Spiral: the length of the Archimedean spiral r = r0 + b*theta.
    add(doc, helixSpec("Sp", {{"radius", "5"}, {"pitch", "3"}, {"turns", "4"}}, {{"definition", "spiral"}}));
    doc.rebuild();
    ASSERT_EQ(info(doc, "Sp").state, FeatureState::Ok) << messages(info(doc, "Sp"));
    const double b = 3.0 / (2 * kPi), th = 2 * kPi * 4, r0 = 5.0;
    // Integral of sqrt(r^2 + b^2) dtheta = (r*sqrt(r^2+b^2) + b^2*asinh(r/b)) / (2b).
    auto prim = [&](double t) { const double r = r0 + b * t; return (r * std::sqrt(r * r + b * b) + b * b * std::asinh(r / b)) / (2 * b); };
    EXPECT_NEAR(curveOf(doc, "Sp")->length, prim(th) - prim(0), 1e-4 * (prim(th) - prim(0)));
}

TEST(DocumentCurves2, HelixAxisFromAnEdgeAndAStartVertex) {
    PartDocument doc{partRegistry()};
    add(doc, {"Cylinder", "Rod", "", {{"radius", "5"}, {"height", "30"}}, {}, {}, false});
    NamedShape s = built(doc);
    // The axis of the rod face; the helix radius 8 around it.
    const TopoReference face = refTo(s, lateralFace(s.shape()));
    FeatureSpec h = helixSpec("H", {{"radius", "8"}, {"pitch", "5"}, {"turns", "3"}}, {{"axis", "face"}});
    h.references["axisFace"] = {face};
    add(doc, h);
    doc.rebuild();
    ASSERT_EQ(info(doc, "H").state, FeatureState::Ok) << messages(info(doc, "H"));
    EXPECT_NEAR(curveOf(doc, "H")->length, helixLength(8, 5, 3), 1e-6 * helixLength(8, 5, 3));
    EXPECT_NEAR(std::abs(curveOf(doc, "H")->axis->Direction().Z()), 1.0, 1e-9);
    // A helix axis that is no axis: a diagnosed error.
    ASSERT_TRUE(doc.setOption("H", "axis", "edge").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "H").state, FeatureState::Error);
}

TEST(DocumentCurves2, SweepAlongAHelixFollowsTheSketchAndTheHelix) {
    PartDocument doc{partRegistry()};
    setVar(doc, "R", 10);
    setVar(doc, "A", 1);  // wire radius
    add(doc, helixSpec("H", {{"radius", "R"}, {"pitch", "5"}, {"turns", "4"}}));
    SketchBuilder sb;
    sb.fixedCircle("R", "0", "A");
    add(doc, sketchSpec("Prof", "XZ", sb.build()));
    FeatureSpec sw;
    sw.type = "Sweep";
    sw.id = "Coil";
    sw.options = {{"mode", "newBody"}, {"path", "curve"}, {"orientation", "binormal"}, {"binormal", "axis"}};
    sw.links = {{"sketch", "Prof"}, {"pathCurve", "H"}};
    add(doc, sw);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Coil").state, FeatureState::Ok) << messages(info(doc, "Coil")) << messages(info(doc, "H"));
    // Screw motion of a section in the axial plane: V = n * 2 pi r_c * A.
    auto vol = [](double r, double a, double n) { return n * 2 * kPi * r * kPi * a * a; };
    EXPECT_NEAR(volume(doc.finalShape().shape()), vol(10, 1, 4), 5e-3 * vol(10, 1, 4));
    // Dimensions: the whole chain follows.
    setVar(doc, "R", 12);
    setVar(doc, "A", 1.2);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Coil").state, FeatureState::Ok) << messages(info(doc, "Coil"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), vol(12, 1.2, 4), 5e-3 * vol(12, 1.2, 4));
    // Binormal 'axis' without a helix is a diagnosed error.
    ASSERT_TRUE(doc.setOption("Coil", "path", "sketch").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Coil").state, FeatureState::Error);

    // File v15: reads and rebuilds to the same volume.
    ASSERT_TRUE(doc.setOption("Coil", "path", "curve").ok());
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_EQ(json::parse(text.value()).at("version"), 15);
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    loaded.value().rebuild();
    EXPECT_EQ(info(loaded.value(), "Coil").state, FeatureState::Ok);
    EXPECT_NEAR(volume(loaded.value().finalShape().shape()), vol(12, 1.2, 4), 5e-3 * vol(12, 1.2, 4));
}

TEST(DocumentCurves2, CurveThroughPointsOfATableAndOfVertices) {
    PartDocument doc{partRegistry()};
    setVar(doc, "R", 10);
    FeatureSpec c;
    c.type = "CurveThroughPoints";
    c.id = "Arc";
    c.options = {{"source", "table"}};
    // Eight points of a semicircle of radius R in the plane XY (cells are expressions).
    std::vector<std::vector<std::string>> rows;
    const int n = 8;
    for (int i = 0; i <= n; ++i) {
        const double a = kPi * i / n;
        rows.push_back({"R*" + fixed(std::cos(a)), "R*" + fixed(std::sin(a)), "0"});
    }
    c.tables["curvePoints"] = table({"x", "y", "z"}, rows);
    add(doc, c);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Arc").state, FeatureState::Ok) << messages(info(doc, "Arc"));
    auto cr = curveOf(doc, "Arc");
    for (int i = 0; i <= n; ++i) {
        const double a = kPi * i / n;
        EXPECT_LT(distanceToEdges(cr->shape, gp_Pnt(10 * std::cos(a), 10 * std::sin(a), 0)), 1e-7) << i;
    }
    EXPECT_NEAR(cr->length, kPi * 10, 2e-3 * kPi * 10);
    setVar(doc, "R", 20);
    doc.rebuild();
    EXPECT_NEAR(curveOf(doc, "Arc")->length, kPi * 20, 2e-3 * kPi * 20);
    EXPECT_LT(distanceToEdges(curveOf(doc, "Arc")->shape, gp_Pnt(0, 20, 0)), 1e-7);

    // Vertices of the model.
    add(doc, {"Box", "Body", "", {{"length", "40"}, {"width", "30"}, {"height", "20"}}, {}, {}, false});
    NamedShape s = built(doc);
    std::vector<TopoReference> refs;
    const gp_Pnt corners[3] = {gp_Pnt(0, 0, 0), gp_Pnt(40, 0, 20), gp_Pnt(40, 30, 0)};
    for (const gp_Pnt& p : corners) {
        for (TopExp_Explorer ex(s.shape(), TopAbs_VERTEX); ex.More(); ex.Next())
            if (BRep_Tool::Pnt(TopoDS::Vertex(ex.Current())).Distance(p) < 1e-9) {
                refs.push_back(refTo(s, ex.Current()));
                break;
            }
    }
    ASSERT_EQ(refs.size(), 3u);
    FeatureSpec v;
    v.type = "CurveThroughPoints";
    v.id = "ByVertices";
    v.options = {{"source", "vertices"}};
    v.references["vertices"] = refs;
    add(doc, v);
    doc.rebuild();
    ASSERT_EQ(info(doc, "ByVertices").state, FeatureState::Ok) << messages(info(doc, "ByVertices"));
    for (const gp_Pnt& p : corners) EXPECT_LT(distanceToEdges(curveOf(doc, "ByVertices")->shape, p), 1e-7);
    // The vertices move with the box.
    ASSERT_TRUE(doc.setParameter("Body", "length", "60").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "ByVertices").state, FeatureState::Ok) << messages(info(doc, "ByVertices"));
    EXPECT_LT(distanceToEdges(curveOf(doc, "ByVertices")->shape, gp_Pnt(60, 0, 20)), 1e-7);
    // A point of the table without a coordinate is diagnosed.
    ASSERT_TRUE(doc.setTable("Arc", "curvePoints", table({"x", "y", "z"}, {{"0", "0", "0"}, {"1", "", "0"}})).ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Arc").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Arc")).find("row 2"), std::string::npos) << messages(info(doc, "Arc"));
}

TEST(DocumentCurves2, ProjectionIntersectionAndSplitLineKeepTheirNames) {
    PartDocument doc{partRegistry()};
    setVar(doc, "H", 10);
    setVar(doc, "L", 100);
    add(doc, {"Box", "Body", "", {{"length", "L"}, {"width", "60"}, {"height", "H"}}, {}, {}, false});
    SketchBuilder sb;
    sb.fixedCircle("30", "30", "5");
    add(doc, sketchSpec("Ring", "XY", sb.build()));
    NamedShape s = built(doc);
    const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 10));
    FeatureSpec pr;
    pr.type = "ProjectedCurve";
    pr.id = "OnTop";
    pr.options = {{"source", "sketch"}, {"target", "faces"}, {"direction", "Z"}};
    pr.links = {{"sourceSketch", "Ring"}};
    pr.references["targetFaces"] = {top};
    add(doc, pr);
    doc.rebuild();
    ASSERT_EQ(info(doc, "OnTop").state, FeatureState::Ok) << messages(info(doc, "OnTop"));
    EXPECT_NEAR(curveOf(doc, "OnTop")->length, 2 * kPi * 5, 1e-6 * 2 * kPi * 5);
    EXPECT_TRUE(curveOf(doc, "OnTop")->closed);
    EXPECT_LT(distanceToEdges(curveOf(doc, "OnTop")->shape, gp_Pnt(35, 30, 10)), 1e-6);

    // The split line cuts a disc out of the top face.
    FeatureSpec sp;
    sp.type = "SplitLine";
    sp.id = "Split";
    sp.links = {{"curve", "OnTop"}};
    sp.references["faces"] = {top};
    add(doc, sp);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Split").state, FeatureState::Ok) << messages(info(doc, "Split"));
    EXPECT_EQ(faceCount(doc.finalShape().shape()), 7);
    EXPECT_NEAR(volume(doc.finalShape().shape()), 100 * 60 * 10, 1e-6);
    // A feature that refers to the disc: a through hole d = 4 at its centre.
    TopoDS_Face disc;
    for (TopExp_Explorer ex(doc.finalShape().shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        GProp_GProps props;
        BRepGProp::SurfaceProperties(ex.Current(), props);
        if (std::abs(props.Mass() - kPi * 25) < 1e-6) disc = TopoDS::Face(ex.Current());
    }
    ASSERT_FALSE(disc.IsNull());
    const TopoReference discRef = refTo(doc.finalShape(), disc);
    add(doc, {"HoleWizard", "Pin", "", {{"diameter", "4"}, {"x", "30"}, {"y", "30"}, {"z", "H"}}, {{"face", {discRef}}},
              {{"kind", "plain"}, {"source", "free"}, {"end", "through"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Pin").state, FeatureState::Ok) << messages(info(doc, "Pin"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), 100 * 60 * 10 - kPi * 4 * 10, 1e-4);
    // Resize: the projection, the split and the hole follow; the disc is found again by its name.
    setVar(doc, "H", 16);
    setVar(doc, "L", 140);
    doc.rebuild();
    for (const char* id : {"OnTop", "Split", "Pin"}) EXPECT_EQ(info(doc, id).state, FeatureState::Ok) << id << ": " << messages(info(doc, id));
    // The split still cuts the disc out of the top face (the output of the node, before the hole).
    ASSERT_TRUE(info(doc, "Split").output != nullptr);
    EXPECT_EQ(faceCount(info(doc, "Split").output->shape()), 7);
    // The hole merges the annulus with the top face again (same-domain faces are unified).
    EXPECT_EQ(faceCount(doc.finalShape().shape()), 7);
    EXPECT_NEAR(volume(doc.finalShape().shape()), 140 * 60 * 16 - kPi * 4 * 16, 1e-4);
    EXPECT_NEAR(curveOf(doc, "OnTop")->length, 2 * kPi * 5, 1e-6 * 2 * kPi * 5);
    for (const auto& r : info(doc, "Pin").referenceReports) EXPECT_NE(r.resolution.method, ResolveMethod::Broken);

    // Intersection of a body and a plane / two faces: formulas of the section.
    PartDocument d2{partRegistry()};
    add(d2, {"Cylinder", "Rod", "", {{"radius", "10"}, {"height", "40"}}, {}, {}, false});
    FeatureSpec in;
    in.type = "IntersectionCurve";
    in.id = "Cut";
    in.options = {{"mode", "bodyPlane"}, {"plane", "XY"}};
    in.parameters = {{"offset", "15"}};
    add(d2, in);
    d2.rebuild();
    ASSERT_EQ(info(d2, "Cut").state, FeatureState::Ok) << messages(info(d2, "Cut"));
    EXPECT_NEAR(curveOf(d2, "Cut")->length, 2 * kPi * 10, 1e-6 * 2 * kPi * 10);
    EXPECT_TRUE(curveOf(d2, "Cut")->closed);
    ASSERT_TRUE(d2.setOption("Cut", "plane", "XZ").ok());
    ASSERT_TRUE(d2.setParameter("Cut", "offset", "0").ok());
    d2.rebuild();
    ASSERT_EQ(info(d2, "Cut").state, FeatureState::Ok) << messages(info(d2, "Cut"));
    EXPECT_NEAR(curveOf(d2, "Cut")->length, 2 * (20 + 40), 1e-5) << "rectangle 2r x h";
    // Two faces: the lateral face and the top face meet in the circle of the rim.
    NamedShape rod = d2.finalShape();
    FeatureSpec ff;
    ff.type = "IntersectionCurve";
    ff.id = "Rim";
    ff.options = {{"mode", "faces"}};
    ff.references["faces1"] = {refTo(rod, lateralFace(rod.shape()))};
    ff.references["faces2"] = {refTo(rod, planarFace(rod.shape(), gp::DZ(), 40))};
    add(d2, ff);
    d2.rebuild();
    ASSERT_EQ(info(d2, "Rim").state, FeatureState::Ok) << messages(info(d2, "Rim"));
    EXPECT_NEAR(curveOf(d2, "Rim")->length, 2 * kPi * 10, 1e-5);
}

TEST(DocumentCurves2, CompositeCurveChecksTheConnection) {
    PartDocument doc{partRegistry()};
    setVar(doc, "G", 0);  // gap between the two pieces
    FeatureSpec a, b;
    a.type = b.type = "CurveThroughPoints";
    a.id = "A";
    b.id = "B";
    a.tables["curvePoints"] = table({"x", "y", "z"}, {{"0", "0", "0"}, {"10", "0", "0"}, {"20", "5", "0"}});
    b.tables["curvePoints"] = table({"x", "y", "z"}, {{"20", "5", "G"}, {"30", "5", "0"}, {"40", "0", "0"}});
    add(doc, a);
    add(doc, b);
    FeatureSpec c;
    c.type = "CompositeCurve";
    c.id = "AB";
    c.links = {{"curve1", "A"}, {"curve2", "B"}};
    add(doc, c);
    doc.rebuild();
    ASSERT_EQ(info(doc, "AB").state, FeatureState::Ok) << messages(info(doc, "AB"));
    EXPECT_NEAR(curveOf(doc, "AB")->length, curveOf(doc, "A")->length + curveOf(doc, "B")->length, 1e-6);
    EXPECT_EQ(curveOf(doc, "AB")->components, 1);
    // Sweep and curve pattern accept the composite curve; the gap is reported.
    setVar(doc, "G", 2);
    doc.rebuild();
    EXPECT_EQ(info(doc, "AB").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "AB")).find("gap"), std::string::npos) << messages(info(doc, "AB"));
}

TEST(DocumentCurves2, EquationCurveReadsDocumentVariables) {
    PartDocument doc{partRegistry()};
    setVar(doc, "R", 10);
    FeatureSpec e;
    e.type = "EquationCurve";
    e.id = "Circle";
    e.options = {{"x", "$R*cos(t)"}, {"y", "R*sin(t)"}, {"z", "0"}, {"closed", "true"}};
    e.parameters = {{"tMin", "0"}, {"tMax", "360"}, {"samples", "64"}, {"tolerance", "0.001"}};
    add(doc, e);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Circle").state, FeatureState::Ok) << messages(info(doc, "Circle"));
    EXPECT_NEAR(curveOf(doc, "Circle")->length, 2 * kPi * 10, 1e-3 * 2 * kPi * 10);
    EXPECT_LE(curveOf(doc, "Circle")->deviation, 0.001);
    EXPECT_TRUE(curveOf(doc, "Circle")->closed);
    // The variable changes: the node is rebuilt (the hash holds the variable values).
    setVar(doc, "R", 25);
    doc.rebuild();
    EXPECT_NEAR(curveOf(doc, "Circle")->length, 2 * kPi * 25, 1e-3 * 2 * kPi * 25);
    EXPECT_LE(curveOf(doc, "Circle")->deviation, 0.001);
    // A helix by the equation: the length n*sqrt((2 pi r)^2 + p^2).
    // Trigonometric functions of the expressions work in degrees: three turns are t in [0, 1080].
    ASSERT_TRUE(doc.setOption("Circle", "z", "5*t/360").ok());
    ASSERT_TRUE(doc.setOption("Circle", "closed", "false").ok());
    ASSERT_TRUE(doc.setParameter("Circle", "tMax", "1080").ok());
    ASSERT_TRUE(doc.setParameter("Circle", "samples", "200").ok());
    doc.rebuild();
    ASSERT_NE(info(doc, "Circle").state, FeatureState::Error) << messages(info(doc, "Circle"));
    EXPECT_NEAR(curveOf(doc, "Circle")->length, helixLength(25, 5, 3), 1e-3 * helixLength(25, 5, 3));
    // Errors: unknown variable, syntax, division.
    ASSERT_TRUE(doc.setOption("Circle", "x", "Q*cos(t)").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Circle").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Circle")).find("Q"), std::string::npos) << messages(info(doc, "Circle"));
    ASSERT_TRUE(doc.setOption("Circle", "x", "cos(t").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Circle").state, FeatureState::Error);
    // Defining Q makes the equation valid again.
    ASSERT_TRUE(doc.setOption("Circle", "x", "Q*cos(t)").ok());
    setVar(doc, "Q", 3);
    doc.rebuild();
    EXPECT_NE(info(doc, "Circle").state, FeatureState::Error) << messages(info(doc, "Circle"));
}

TEST(DocumentCurves2, SpringVolumeAndResize) {
    PartDocument doc{partRegistry()};
    setVar(doc, "D", 12);
    setVar(doc, "N", 5);
    FeatureSpec sp;
    sp.type = "Spring";
    sp.id = "Coil";
    sp.parameters = {{"wireDiameter", "2"}, {"meanDiameter", "D"}, {"pitch", "4"}, {"turns", "N"}};
    sp.options = {{"mode", "newBody"}};
    add(doc, sp);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Coil").state, FeatureState::Ok) << messages(info(doc, "Coil"));
    auto expected = [](double d, double n) { return kPi * 1.0 * helixLength(d / 2, 4, n); };
    EXPECT_NEAR(volume(doc.finalShape().shape()), expected(12, 5), 3e-3 * expected(12, 5));
    setVar(doc, "D", 16);
    setVar(doc, "N", 7);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Coil").state, FeatureState::Ok) << messages(info(doc, "Coil"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), expected(16, 7), 3e-3 * expected(16, 7));
    // Coils that touch: diagnosed.
    ASSERT_TRUE(doc.setParameter("Coil", "pitch", "1.5").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Coil").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Coil")).find("overlap"), std::string::npos) << messages(info(doc, "Coil"));
}

TEST(DocumentCurves2, ModeledThreadFollowsTheShaftAndTheTable) {
    PartDocument doc{partRegistry()};
    setVar(doc, "L", 6);
    add(doc, {"Cylinder", "Bolt", "", {{"radius", "3"}, {"height", "L"}}, {}, {}, false});
    NamedShape s = built(doc);
    FeatureSpec th;
    th.type = "ModeledThread";
    th.id = "M6";
    th.options = {{"ends", "runOut"}};
    th.references["face"] = {refTo(s, lateralFace(s.shape()))};
    add(doc, th);
    doc.rebuild();
    ASSERT_EQ(info(doc, "M6").state, FeatureState::Ok) << messages(info(doc, "M6"));
    // M6x1 (coarse pitch from the table): groove of the basic profile ГОСТ 9150.
    auto expected = [](double d, double P, double L) {
        const double H = 0.866025404 * P, H1 = 5.0 / 8.0 * H;
        const double wBase = P / 4.0, wMouth = 7.0 * P / 8.0;
        const double A = 0.5 * (wBase + wMouth) * H1;
        const double rc = d / 2 - H1 + H1 * (wBase + 2 * wMouth) / (3 * (wBase + wMouth));
        return kPi * d * d / 4 * L - (L / P) * 2 * kPi * A * rc;
    };
    EXPECT_NEAR(volume(doc.finalShape().shape()), expected(6, 1.0, 6), 2e-3 * expected(6, 1.0, 6));
    // The shaft is longer: the thread takes the whole face; the reference is found again.
    setVar(doc, "L", 8);
    doc.rebuild();
    ASSERT_EQ(info(doc, "M6").state, FeatureState::Ok) << messages(info(doc, "M6"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), expected(6, 1.0, 8), 2e-3 * expected(6, 1.0, 8));
    // A size that does not fit the face is diagnosed.
    ASSERT_TRUE(doc.setParameter("M6", "thread", "10").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "M6").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "M6")).find("diameter"), std::string::npos) << messages(info(doc, "M6"));
    ASSERT_TRUE(doc.setParameter("M6", "thread", "6").ok());
    ASSERT_TRUE(doc.setParameter("M6", "pitch", "0.75").ok());  // fine pitch from ISO 261
    doc.rebuild();
    ASSERT_EQ(info(doc, "M6").state, FeatureState::Ok) << messages(info(doc, "M6"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), expected(6, 0.75, 8), 2e-3 * expected(6, 0.75, 8));
}

TEST(DocumentCurves2, CurvePatternAlongACurveNode) {
    PartDocument doc{partRegistry()};
    add(doc, {"Box", "Body", "", {{"length", "100"}, {"width", "60"}, {"height", "10"}}, {}, {}, false});
    NamedShape s = built(doc);
    const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 10));
    add(doc, {"HoleWizard", "Seed", "", {{"diameter", "6"}, {"x", "10"}, {"y", "10"}, {"z", "10"}}, {{"face", {top}}},
              {{"kind", "plain"}, {"source", "free"}, {"end", "through"}}, false});
    FeatureSpec line;
    line.type = "CurveThroughPoints";
    line.id = "Path";
    line.tables["curvePoints"] = table({"x", "y", "z"}, {{"10", "10", "10"}, {"90", "10", "10"}});
    add(doc, line);
    FeatureSpec pat;
    pat.type = "CurvePattern";
    pat.id = "Row";
    pat.parameters = {{"count", "3"}, {"distance", "10"}, {"offset", "0"}};
    pat.options = {{"path", "curve"}, {"spacing", "count"}};
    pat.links = {{"feature", "Seed"}, {"pathCurve", "Path"}};
    add(doc, pat);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Row").state, FeatureState::Ok) << messages(info(doc, "Row"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), 100 * 60 * 10 - 3 * kPi * 9 * 10, 1e-4);
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    EXPECT_EQ(json::parse(text.value()).at("version"), 15);
}

TEST(DocumentCurves2, FormatVersionAndOldFiles) {
    PartDocument plain{partRegistry()};
    add(plain, {"Box", "Body", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    plain.rebuild();
    EXPECT_EQ(json::parse(plain.toJson().value()).at("version"), 3) << "without curves the file stays readable by old versions";
    EXPECT_GE(PartDocument::kFormatVersion, 15);
    PartDocument doc{partRegistry()};
    add(doc, helixSpec("H", {}));
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 15);
    json newer = j;
    newer["version"] = PartDocument::kFormatVersion + 1;
    EXPECT_EQ(PartDocument::fromJson(newer.dump(), partRegistry()).error().code, ErrorCode::Unsupported);
    // A curve node is rebuilt on loading (the curve is not stored).
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    loaded.value().rebuild();
    EXPECT_NEAR(curveOf(loaded.value(), "H")->length, helixLength(10, 5, 5), 1e-6 * helixLength(10, 5, 5));
    // Undo and redo of a curve node.
    ASSERT_TRUE(doc.setParameter("H", "turns", "2").ok());
    doc.rebuild();
    EXPECT_NEAR(curveOf(doc, "H")->length, helixLength(10, 5, 2), 1e-6 * helixLength(10, 5, 2));
    ASSERT_TRUE(doc.undo().ok());
    doc.rebuild();
    EXPECT_NEAR(curveOf(doc, "H")->length, helixLength(10, 5, 5), 1e-6 * helixLength(10, 5, 5));
}
