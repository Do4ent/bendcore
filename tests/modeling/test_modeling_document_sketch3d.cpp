// 3D-эскиз в документе детали (этап B2b, docs/modeling/SKETCH3D.md): параллелепипед из 12 отрезков,
// правильный тетраэдр, ломаная с прямыми углами, привязка к вершине, ребру и цилиндрической грани,
// диагностика переопределённости, кинематика по ломаной со скруглёнными углами, направляющие
// «по сечениям», файл v17. Эталоны — формулы (размеры, объём тетраэдра, объём трубки πr²L, усечённый конус).

#include "modeling_document_test_util.hpp"
#include "reference_parts.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRep_Tool.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <nlohmann/json.hpp>

#include <cmath>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using namespace bendcore::modeling::refparts;
using nlohmann::json;

namespace {

Sketch3DConstraintDef con(const std::string& type, int a, int b = -1, const std::string& value = "0", const std::string& name = {}) {
    Sketch3DConstraintDef c;
    c.type = type;
    c.a = a;
    c.b = b;
    c.value = value;
    c.name = name;
    return c;
}

Sketch3DPointDef pt(const std::string& x, const std::string& y, const std::string& z) {
    Sketch3DPointDef p;
    p.x = x;
    p.y = y;
    p.z = z;
    return p;
}

Sketch3DGeometryDef geo(const std::string& type, std::vector<int> points, bool large = false) {
    Sketch3DGeometryDef g;
    g.type = type;
    g.points = std::move(points);
    g.large = large;
    return g;
}

FeatureSpec sketch3dSpec(const std::string& id, Sketch3DData data) {
    FeatureSpec s;
    s.type = "Sketch3D";
    s.id = id;
    s.sketch3d = std::move(data);
    return s;
}

std::shared_ptr<const Sketch3DResult> resultOf(const PartDocument& doc, const std::string& id) {
    auto i = info(doc, id);
    EXPECT_TRUE(i.curve && i.curve->sketch3d) << id << ": " << messages(i);
    return i.curve ? i.curve->sketch3d : nullptr;
}

bool ok(const PartDocument& doc, const std::string& id) {
    const auto s = info(doc, id).state;
    return s == FeatureState::Ok || s == FeatureState::Warning;
}

// Параллелепипед a x b x c из 12 отрезков с выражениями-размерами.
Sketch3DData boxData() {
    Sketch3DData d;
    const char* X[8][3] = {{"0", "0", "0"}, {"1", "0", "0"}, {"1", "1", "0"}, {"0", "1", "0"},
                           {"0", "0", "1"}, {"1", "0", "1"}, {"1", "1", "1"}, {"0", "1", "1"}};
    for (auto& v : X) d.points.push_back(pt(v[0][0] == '1' ? "a*0.9" : "0.2", v[1][0] == '1' ? "b*1.1" : "-0.3", v[2][0] == '1' ? "c*0.8" : "0.4"));
    const int E[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    const int axis[12] = {0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2};
    for (auto& e : E) d.geometry.push_back(geo("line", {e[0], e[1]}));
    d.points[0] = pt("0", "0", "0");
    d.constraints.push_back(con("fix", 0, -1, "0", "origin"));
    for (int i = 0; i < 12; ++i) d.constraints.push_back(con("parallelAxis", i, axis[i], "0", "axis " + std::to_string(i)));
    d.constraints.push_back(con("length", 0, -1, "a", "length a"));
    d.constraints.push_back(con("length", 1, -1, "b", "length b"));
    d.constraints.push_back(con("length", 8, -1, "c", "length c"));
    return d;
}

}  // namespace

TEST(DocumentSketch3D, BoxOfTwelveSegmentsFollowsVariables) {
    PartDocument doc{partRegistry()};
    setVar(doc, "a", 40);
    setVar(doc, "b", 25);
    setVar(doc, "c", 15);
    add(doc, sketch3dSpec("S3", boxData()));
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "S3")) << messages(info(doc, "S3"));
    auto r = resultOf(doc, "S3");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->dof, 0);
    EXPECT_EQ(r->definition, "fully-defined");
    const double X[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
    auto check = [&](double a, double b, double c) {
        auto q = resultOf(doc, "S3");
        for (int i = 0; i < 8; ++i) {
            EXPECT_NEAR(q->points[i][0], X[i][0] * a, 1e-6);
            EXPECT_NEAR(q->points[i][1], X[i][1] * b, 1e-6);
            EXPECT_NEAR(q->points[i][2], X[i][2] * c, 1e-6);
        }
        EXPECT_NEAR(info(doc, "S3").curve->length, 4 * (a + b + c), 1e-6);
    };
    check(40, 25, 15);
    EXPECT_EQ(info(doc, "S3").curve->named->count(ElementKind::Edge), 12u);
    EXPECT_FALSE(r->redundant.empty());
    // Размеры изменились — эскиз перестроен.
    setVar(doc, "a", 55);
    setVar(doc, "c", 9);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "S3")) << messages(info(doc, "S3"));
    check(55, 25, 9);
}

TEST(DocumentSketch3D, RegularTetrahedron) {
    PartDocument doc{partRegistry()};
    setVar(doc, "s", 12);
    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("10", "1", "0"), pt("4", "9", "1"), pt("5", "3", "8")};
    int k = 0;
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j) d.geometry.push_back(geo("line", {i, j}));
    (void)k;
    d.constraints.push_back(con("fix", 0));
    d.constraints.push_back(con("length", 0, -1, "s", "edge 0-1"));
    for (int e = 1; e < 6; ++e) d.constraints.push_back(con("equalLength", 0, e, "0", "equal " + std::to_string(e)));
    add(doc, sketch3dSpec("Tet", d));
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "Tet")) << messages(info(doc, "Tet"));
    auto r = resultOf(doc, "Tet");
    auto P = [&](int i) { return gp_Pnt(r->points[i][0], r->points[i][1], r->points[i][2]); };
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j) EXPECT_NEAR(P(i).Distance(P(j)), 12.0, 1e-7);
    const gp_Vec a(P(0), P(1)), b(P(0), P(2)), c(P(0), P(3));
    EXPECT_NEAR(std::abs(a.Dot(b.Crossed(c))) / 6.0, 12.0 * 12.0 * 12.0 / (6.0 * std::sqrt(2.0)), 1e-6);
    EXPECT_NEAR(info(doc, "Tet").curve->length, 6 * 12.0, 1e-6);
    setVar(doc, "s", 20);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "Tet")) << messages(info(doc, "Tet"));
    EXPECT_NEAR(info(doc, "Tet").curve->length, 6 * 20.0, 1e-6);
}

TEST(DocumentSketch3D, PolylineWithRightAnglesEndsAtFormula) {
    PartDocument doc{partRegistry()};
    setVar(doc, "L1", 10);
    setVar(doc, "L2", 7);
    setVar(doc, "L3", 4);
    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("9", "1", "0.5"), pt("9.5", "6", "1"), pt("8", "7", "3")};
    for (int i = 0; i < 3; ++i) d.geometry.push_back(geo("line", {i, i + 1}));
    d.constraints = {con("fix", 0),
                     con("parallelAxis", 0, 0),
                     con("angle", 0, 1, "90", "L1 vs L2"),
                     con("angle", 1, 2, "90", "L2 vs L3"),
                     con("perpendicular", 0, 2),
                     con("length", 0, -1, "L1"),
                     con("length", 1, -1, "L2"),
                     con("length", 2, -1, "L3")};
    add(doc, sketch3dSpec("Poly", d));
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "Poly")) << messages(info(doc, "Poly"));
    auto r = resultOf(doc, "Poly");
    const gp_Pnt e(r->points[3][0], r->points[3][1], r->points[3][2]);
    EXPECT_NEAR(e.Distance(gp_Pnt(0, 0, 0)), std::sqrt(100.0 + 49.0 + 16.0), 1e-7);
    EXPECT_NEAR(info(doc, "Poly").curve->length, 21.0, 1e-7);
    EXPECT_FALSE(info(doc, "Poly").curve->closed);
}

TEST(DocumentSketch3D, PointsAttachToVertexEdgeAndCylindricalFace) {
    PartDocument doc{partRegistry()};
    setVar(doc, "R", 8);
    setVar(doc, "H", 30);
    add(doc, sketchSpec("Base", "XY", centredCircle("R")));
    add(doc, extrudeSpec("Cyl", "Base", {{"mode", "newBody"}}, {{"distance", "H"}}));
    doc.rebuild();
    const NamedShape body = doc.finalShape();
    TopoDS_Face lateral;
    for (TopExp_Explorer ex(body.shape(), TopAbs_FACE); ex.More(); ex.Next())
        if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == GeomAbs_Cylinder) lateral = TopoDS::Face(ex.Current());
    ASSERT_FALSE(lateral.IsNull());
    // Вершина верхнего торца и ребро-окружность.
    TopoDS_Shape vertexTop, circleTop;
    for (TopExp_Explorer ex(body.shape(), TopAbs_VERTEX); ex.More(); ex.Next())
        if (BRep_Tool::Pnt(TopoDS::Vertex(ex.Current())).Z() > 1.0) vertexTop = ex.Current();
    ASSERT_FALSE(vertexTop.IsNull());
    const TopoReference faceRef = refTo(body, lateral), vertexRef = refTo(body, vertexTop);

    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("3", "0", "11"), pt("20", "20", "17")};
    d.points[0].attach = "vertex";
    d.points[0].ref = 0;
    d.points[2].attach = "face";
    d.points[2].ref = 0;
    d.geometry = {geo("line", {0, 1}), geo("line", {1, 2})};
    d.constraints = {con("length", 0, -1, "12", "first"), con("parallelAxis", 0, 2, "0", "first || Z"),
                     con("distance", 1, 2, "15", "second")};
    FeatureSpec s = sketch3dSpec("S3", d);
    s.references["vertices"] = {vertexRef};
    s.references["faces"] = {faceRef};
    add(doc, s);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "S3")) << messages(info(doc, "S3"));
    auto r = resultOf(doc, "S3");
    const gp_Pnt v = BRep_Tool::Pnt(TopoDS::Vertex(vertexTop));
    EXPECT_NEAR(r->points[0][0], v.X(), 1e-7);
    EXPECT_NEAR(r->points[0][1], v.Y(), 1e-7);
    EXPECT_NEAR(r->points[0][2], v.Z(), 1e-7);
    // Точка на цилиндрической грани: расстояние до оси Z равно R.
    EXPECT_NEAR(std::hypot(r->points[2][0], r->points[2][1]), 8.0, 1e-7);
    EXPECT_NEAR(std::sqrt(std::pow(r->points[2][0] - r->points[1][0], 2) + std::pow(r->points[2][1] - r->points[1][1], 2) +
                          std::pow(r->points[2][2] - r->points[1][2], 2)),
                15.0, 1e-7);
    // Ссылки переживают перестроение: радиус и высота изменились.
    setVar(doc, "R", 11);
    setVar(doc, "H", 41);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "S3")) << messages(info(doc, "S3"));
    r = resultOf(doc, "S3");
    EXPECT_NEAR(std::hypot(r->points[2][0], r->points[2][1]), 11.0, 1e-7);
    EXPECT_NEAR(r->points[0][2], 41.0, 1e-7);
    EXPECT_NEAR(r->points[1][2] - r->points[0][2], -12.0, 1e-7) << "first segment is parallel to Z with length 12";
}

TEST(DocumentSketch3D, PointOnEdgeAtFractionAndSliding) {
    PartDocument doc{partRegistry()};
    add(doc, sketchSpec("Base", "XY", centredRectangle("40", "20")));
    add(doc, extrudeSpec("Box", "Base", {{"mode", "newBody"}}, {{"distance", "10"}}));
    doc.rebuild();
    const NamedShape body = doc.finalShape();
    // Ребро вдоль X на y = -10, z = 0.
    TopoDS_Shape edge;
    for (TopExp_Explorer ex(body.shape(), TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        if (c.GetType() == GeomAbs_Line && std::abs(c.Value(c.FirstParameter()).Y() + 10) < 1e-6 &&
            std::abs(c.Value(c.FirstParameter()).Z()) < 1e-6 && std::abs(c.Value(c.LastParameter()).Y() + 10) < 1e-6)
            edge = ex.Current();
    }
    ASSERT_FALSE(edge.IsNull());
    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("1", "1", "1"), pt("3", "-9", "1")};
    d.points[0].attach = "edge";
    d.points[0].ref = 0;
    d.points[0].param = "0.25";
    d.points[2].attach = "edge";
    d.points[2].ref = 0;
    d.points[2].slide = true;
    d.geometry = {geo("line", {0, 1}), geo("line", {1, 2})};
    d.constraints = {con("parallelAxis", 0, 2), con("length", 0, -1, "5")};
    FeatureSpec s = sketch3dSpec("S3", d);
    s.references["edges"] = {refTo(body, edge)};
    add(doc, s);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "S3")) << messages(info(doc, "S3"));
    auto r = resultOf(doc, "S3");
    // Доля 0.25 длины ребра 40 от его начала (обход ребра зависит от ориентации): x = -10 или +10.
    EXPECT_NEAR(std::abs(r->points[0][0]), 10.0, 1e-7);
    EXPECT_NEAR(r->points[0][1], -10.0, 1e-7);
    EXPECT_NEAR(r->points[0][2], 0.0, 1e-7);
    // Скользящая точка осталась на ребре.
    EXPECT_NEAR(r->points[2][1], -10.0, 1e-7);
    EXPECT_NEAR(r->points[2][2], 0.0, 1e-7);
    EXPECT_FALSE(r->pointDefined[2]);
}

TEST(DocumentSketch3D, OverdefinedSetIsDiagnosedByConstraintNames) {
    PartDocument doc{partRegistry()};
    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("10", "0", "0")};
    d.geometry = {geo("line", {0, 1})};
    d.constraints = {con("fix", 0, -1, "0", "anchor"), con("length", 0, -1, "10", "length ten"), con("distance", 0, 1, "15", "distance fifteen")};
    add(doc, sketch3dSpec("S3", d));
    doc.rebuild();
    const auto i = info(doc, "S3");
    EXPECT_EQ(i.state, FeatureState::Error);
    const std::string m = messages(i);
    EXPECT_NE(m.find("length ten"), std::string::npos) << m;
    EXPECT_NE(m.find("distance fifteen"), std::string::npos) << m;
    EXPECT_EQ(m.find("anchor"), std::string::npos) << m;
    // Диагностика для редактора: без ошибки узла, определённость и имена.
    auto draft = doc.solveSketch3DDraft(d, {});
    ASSERT_TRUE(draft.ok()) << draft.error().message;
    EXPECT_EQ(draft.value().result->definition, "over-defined");
    EXPECT_EQ(draft.value().result->conflicting.size(), 2u);
    // Исправили размер — узел заработал.
    d.constraints[2].value = "10";
    ASSERT_TRUE(doc.setSketch3D("S3", d).ok());
    doc.rebuild();
    EXPECT_TRUE(ok(doc, "S3")) << messages(info(doc, "S3"));
    // Редактор: недоопределённость и цвет точек.
    d.constraints.pop_back();
    d.constraints.pop_back();
    auto under = doc.solveSketch3DDraft(d, {});
    ASSERT_TRUE(under.ok());
    EXPECT_EQ(under.value().result->definition, "under-defined");
    EXPECT_EQ(under.value().result->dof, 3);
    EXPECT_TRUE(under.value().result->pointDefined[0]);
    EXPECT_FALSE(under.value().result->pointDefined[1]);
}

TEST(DocumentSketch3D, InvalidDataIsDiagnosed) {
    PartDocument doc{partRegistry()};
    Sketch3DData d;
    d.points = {pt("0", "0", "0")};
    d.geometry = {geo("line", {0, 3})};
    FeatureSpec s = sketch3dSpec("S3", d);
    EXPECT_FALSE(doc.addFeature(s).ok());
    d.geometry = {geo("line", {0, 0})};
    d.geometry[0].points = {0, 0};
    add(doc, sketch3dSpec("S4", d));
    doc.rebuild();
    EXPECT_EQ(info(doc, "S4").state, FeatureState::Error);
    // Привязка к несуществующему элементу.
    Sketch3DData e;
    e.points = {pt("0", "0", "0"), pt("1", "0", "0")};
    e.points[0].attach = "vertex";
    e.points[0].ref = 0;
    e.geometry = {geo("line", {0, 1})};
    add(doc, sketch3dSpec("S5", e));
    doc.rebuild();
    EXPECT_EQ(info(doc, "S5").state, FeatureState::Error);
    // Выражение не разбирается.
    Sketch3DData f;
    f.points = {pt("0", "0", "0"), pt("1+", "0", "0")};
    f.geometry = {geo("line", {0, 1})};
    EXPECT_FALSE(doc.addFeature(sketch3dSpec("S6", f)).ok());
}

namespace {

// Ломаная со скруглёнными углами: прямые вдоль X, Y, Z и две дуги радиуса rho.
Sketch3DData roundedPolyline() {
    Sketch3DData d;
    d.points = {pt("0", "0", "0"),   pt("34", "0", "0"),   pt("34", "6", "0"), pt("40", "6", "0"),
                pt("40", "36", "0"), pt("40", "36", "6"),  pt("40", "42", "6"), pt("40", "42", "50")};
    d.geometry = {geo("line", {0, 1}), geo("arcCenter", {2, 1, 3}), geo("line", {3, 4}), geo("arcCenter", {5, 4, 6}), geo("line", {6, 7})};
    d.constraints = {con("fix", 0),
                     con("parallelAxis", 0, 0),
                     con("length", 0, -1, "34", "L1"),
                     con("radius", 1, -1, "rho", "R1"),
                     con("tangent", 0, 1),
                     con("tangent", 1, 2),
                     con("parallelAxis", 2, 1),
                     con("length", 2, -1, "30", "L2"),
                     con("radius", 3, -1, "rho", "R2"),
                     con("tangent", 2, 3),
                     con("tangent", 3, 4),
                     con("parallelAxis", 4, 2),
                     con("length", 4, -1, "44", "L3")};
    return d;
}

}  // namespace

TEST(DocumentSketch3D, SweepOfACircleAlongRoundedPolylineGivesPiRSquaredL) {
    PartDocument doc{partRegistry()};
    setVar(doc, "rho", 6);
    setVar(doc, "r", 2);
    add(doc, sketch3dSpec("Path", roundedPolyline()));
    add(doc, sketchSpec("Prof", "YZ", centredCircle("r")));
    FeatureSpec sw;
    sw.type = "Sweep";
    sw.id = "Tube";
    sw.options = {{"mode", "newBody"}, {"path", "curve"}};
    sw.links = {{"sketch", "Prof"}, {"pathCurve", "Path"}};
    add(doc, sw);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "Path")) << messages(info(doc, "Path"));
    ASSERT_TRUE(ok(doc, "Tube")) << messages(info(doc, "Tube"));
    auto length = [](double rho) { return 34.0 + 30.0 + 44.0 + 2 * (kPi / 2) * rho; };
    EXPECT_NEAR(info(doc, "Path").curve->length, length(6), 1e-6);
    EXPECT_NEAR(volume(doc.finalShape().shape()), kPi * 4 * length(6), 2e-3 * kPi * 4 * length(6));
    // Радиус скругления изменился — путь и тело перестроены.
    setVar(doc, "rho", 8);
    setVar(doc, "r", 3);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "Tube")) << messages(info(doc, "Tube")) << messages(info(doc, "Path"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), kPi * 9 * length(8), 2e-3 * kPi * 9 * length(8));
}

TEST(DocumentSketch3D, SplineSketchIsACurveThroughItsPoints) {
    PartDocument doc{partRegistry()};
    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("10", "6", "2"), pt("20", "0", "4"), pt("30", "-6", "6")};
    d.geometry = {geo("spline", {0, 1, 2, 3})};
    d.constraints = {con("fix", 0), con("fix", 1), con("fix", 2), con("fix", 3)};
    add(doc, sketch3dSpec("Sp", d));
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "Sp")) << messages(info(doc, "Sp"));
    const TopoDS_Shape shape = info(doc, "Sp").curve->shape;
    for (const auto& p : d.points) {
        double best = 1e300;
        for (TopExp_Explorer ex(shape, TopAbs_EDGE); ex.More(); ex.Next()) {
            double f, l;
            auto c = BRep_Tool::Curve(TopoDS::Edge(ex.Current()), f, l);
            GeomAPI_ProjectPointOnCurve proj(gp_Pnt(std::stod(p.x), std::stod(p.y), std::stod(p.z)), c, f, l);
            if (proj.NbPoints() > 0) best = std::min(best, proj.LowerDistance());
        }
        EXPECT_LT(best, 1e-7);
    }
}

TEST(DocumentSketch3D, LoftGuidesAndCentreLineMayBe3DSketchCurves) {
    PartDocument doc{partRegistry()};
    for (const auto& [n, v] : std::map<std::string, double>{{"r1", 20}, {"r2", 10}, {"h", 30}}) setVar(doc, n, v);
    add(doc, sketchSpec("S1", "XY", centredCircle("r1")));
    FeatureSpec top = sketchSpec("S2", "XY", centredCircle("r2"));
    top.parameters = {{"offset", "h"}};
    add(doc, top);
    for (int side : {1, -1}) {
        Sketch3DData g;
        const std::string s = side > 0 ? "" : "-";
        g.points = {pt(s + "r1", "0", "0"), pt(s + "r2", "0", "h")};
        g.points[0].x = s + "r1";
        g.geometry = {geo("line", {0, 1})};
        g.constraints = {con("fix", 0), con("fix", 1)};
        add(doc, sketch3dSpec(side > 0 ? "G1" : "G2", g));
    }
    FeatureSpec loft;
    loft.type = "Loft";
    loft.id = "Cone";
    loft.options = {{"guides", "curve"}};
    loft.links = {{"section1", "S1"}, {"section2", "S2"}, {"guideCurve1", "G1"}, {"guideCurve2", "G2"}};
    add(doc, loft);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "Cone")) << messages(info(doc, "Cone")) << messages(info(doc, "G1"));
    auto cone = [](double r1, double r2, double h) { return kPi * h / 3 * (r1 * r1 + r1 * r2 + r2 * r2); };
    EXPECT_NEAR(volume(doc.finalShape().shape()), cone(20, 10, 30), 5e-3 * cone(20, 10, 30));
    setVar(doc, "h", 45);
    setVar(doc, "r2", 6);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "Cone")) << messages(info(doc, "Cone"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), cone(20, 6, 45), 5e-3 * cone(20, 6, 45));
}

TEST(DocumentSketch3D, FileFormatIsV17AndRoundTrips) {
    PartDocument doc{partRegistry()};
    EXPECT_GE(PartDocument::kFormatVersion, 17);
    setVar(doc, "a", 40);
    setVar(doc, "b", 25);
    setVar(doc, "c", 15);
    add(doc, sketch3dSpec("S3", boxData()));
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_EQ(json::parse(text.value()).at("version").get<int>(), 17);
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    PartDocument& again = loaded.value();
    again.rebuild();
    ASSERT_TRUE(ok(again, "S3")) << messages(info(again, "S3"));
    EXPECT_NEAR(info(again, "S3").curve->length, 4 * 80.0, 1e-6);
    EXPECT_EQ(info(again, "S3").sketch3d->points.size(), 8u);
    EXPECT_EQ(info(again, "S3").sketch3d->constraints[0].name, "origin");
    // Документ без 3D-эскиза остаётся прежней версии.
    PartDocument plain{partRegistry()};
    add(plain, sketchSpec("A", "XY", centredRectangle("10", "10")));
    auto t2 = plain.toJson();
    ASSERT_TRUE(t2.ok());
    EXPECT_LT(json::parse(t2.value()).at("version").get<int>(), 17);
    // Более новый файл отклоняется.
    json newer = json::parse(text.value());
    newer["version"] = PartDocument::kFormatVersion + 1;
    auto bad = PartDocument::fromJson(newer.dump(), partRegistry());
    EXPECT_FALSE(bad.ok());
}

TEST(DocumentSketch3D, UndoRedoAndSuppression) {
    PartDocument doc{partRegistry()};
    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("10", "0", "0")};
    d.geometry = {geo("line", {0, 1})};
    d.constraints = {con("fix", 0), con("length", 0, -1, "10")};
    add(doc, sketch3dSpec("S3", d));
    doc.rebuild();
    d.constraints[1].value = "25";
    ASSERT_TRUE(doc.setSketch3D("S3", d).ok());
    doc.rebuild();
    EXPECT_NEAR(info(doc, "S3").curve->length, 25.0, 1e-7);
    ASSERT_TRUE(doc.undo().ok());
    doc.rebuild();
    EXPECT_NEAR(info(doc, "S3").curve->length, 10.0, 1e-7);
    ASSERT_TRUE(doc.redo().ok());
    doc.rebuild();
    EXPECT_NEAR(info(doc, "S3").curve->length, 25.0, 1e-7);
    ASSERT_TRUE(doc.setSuppressed("S3", true).ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "S3").state, FeatureState::Suppressed);
    EXPECT_FALSE(doc.setSketch3D("Nope", d).ok());
}
