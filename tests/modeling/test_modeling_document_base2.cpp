// Базовые операции уровня 2 в дереве построения (PART_LEVEL2_PLAN, A3): выдавливание с уклоном
// в обе стороны, начало от смещения/вершины/поверхности, конец до вершины/тела/со смещением от
// грани, вращение до вершины и до поверхности, кинематическая операция со скручиванием.
// Объёмы сверяются с формулами (усечённая пирамида, теорема Паппа, интеграл по асин, объём
// скрученной ленты = площадь сечения × длина), не с реализацией. Устойчивость имён: ссылки на
// вершину и грань тела переживают смену размеров. Файл: v10 только при режимах A3.

#include "modeling_document_test_util.hpp"

#include <BRepCheck_Analyzer.hxx>
#include <BRep_Tool.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

#include <nlohmann/json.hpp>

#include <functional>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

double simpson(const std::function<double(double)>& f, double lo, double hi, int n = 4000) {
    double s = f(lo) + f(hi);
    for (int i = 1; i < n; ++i) s += (i % 2 ? 4 : 2) * f(lo + (hi - lo) * i / n);
    return s * (hi - lo) / (3 * n);
}

double finalVolume(const PartDocument& doc) {
    const NamedShape s = doc.finalShape();
    return s.isNull() ? 0.0 : volume(s.shape());
}

bool valid(const PartDocument& doc) {
    const NamedShape s = doc.finalShape();
    return !s.isNull() && BRepCheck_Analyzer(s.shape()).IsValid();
}

TopoDS_Shape vertexAt(const TopoDS_Shape& shape, double x, double y, double z) {
    TopTools_IndexedMapOfShape vs;
    TopExp::MapShapes(shape, TopAbs_VERTEX, vs);
    for (int i = 1; i <= vs.Extent(); ++i)
        if (BRep_Tool::Pnt(TopoDS::Vertex(vs(i))).Distance(gp_Pnt(x, y, z)) < 1e-6) return vs(i);
    ADD_FAILURE() << "no vertex at (" << x << ", " << y << ", " << z << ")";
    return {};
}

bool hasVertexNear(const TopoDS_Shape& shape, double x, double y, double z, double tol) {
    TopTools_IndexedMapOfShape vs;
    TopExp::MapShapes(shape, TopAbs_VERTEX, vs);
    for (int i = 1; i <= vs.Extent(); ++i)
        if (BRep_Tool::Pnt(TopoDS::Vertex(vs(i))).Distance(gp_Pnt(x, y, z)) < tol) return true;
    return false;
}

// Операция построена (несвязные тела дают предупреждение «несколько тел», не ошибку).
bool built(const PartDocument& doc, const std::string& id) {
    const FeatureState st = info(doc, id).state;
    return st == FeatureState::Ok || st == FeatureState::Warning;
}

// Усечённая пирамида: квадрат со стороной a, сужающийся под углом t к оси на высоте h.
double frustum(double a, double h, double tanA) {
    const double A0 = a * a, s = a - 2 * h * tanA, A1 = s * s;
    return h / 3.0 * (A0 + A1 + std::sqrt(A0 * A1));
}

FeatureSpec sketchSpec(const std::string& id, const std::string& plane, SketchData data, bool open = false,
                       const std::string& offset = "0") {
    FeatureSpec s;
    s.type = "Sketch";
    s.id = id;
    s.options = {{"plane", plane}, {"contour", open ? "open" : "closed"}};
    s.parameters = {{"offset", offset}};
    s.sketch = std::move(data);
    return s;
}

// Прямоугольник [x0,x1]×[y0,y1] (жёсткие точки-размеры).
SketchData rect(const std::string& x0, const std::string& y0, const std::string& x1, const std::string& y1) {
    SketchBuilder sb;
    sb.fixedPolygon({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
    return sb.build();
}

FeatureSpec extrudeSpec(const std::string& id, const std::string& sketch, std::map<std::string, std::string> params,
                        std::map<std::string, std::string> options,
                        std::map<std::string, std::vector<TopoReference>> refs = {}) {
    FeatureSpec s;
    s.type = "Extrude";
    s.id = id;
    s.parameters = std::move(params);
    s.options = std::move(options);
    s.references = std::move(refs);
    s.links = {{"sketch", sketch}};
    return s;
}

struct Block {
    PartDocument doc{partRegistry()};
    NamedShape base;
    explicit Block(double L = 80, double W = 50, double H = 30) {
        setVar(doc, "L", L);
        setVar(doc, "W", W);
        setVar(doc, "H", H);
        add(doc, {"Box", "Body", "", {{"length", "L"}, {"width", "W"}, {"height", "H"}}, {}, {}, false});
        doc.rebuild();
        base = doc.finalShape();
    }
};

}  // namespace

// ---------------------------------------------------------------- выдавливание

TEST(BaseLevel2Document, TwoSidedDraftFollowsVariables) {
    PartDocument doc(partRegistry());
    setVar(doc, "a", 40);
    setVar(doc, "d1", 20);
    setVar(doc, "d2", 12);
    setVar(doc, "al", 5);
    setVar(doc, "be", 3);
    add(doc, sketchSpec("S", "XY", centredRectangle("a", "a")));
    add(doc, extrudeSpec("E", "S", {{"distance", "d1"}, {"distance2", "d2"}, {"draftAngle", "al"}, {"draftAngle2", "be"}},
                         {{"extent", "twoSided"}}));
    doc.rebuild();
    ASSERT_TRUE(built(doc, "E")) << messages(info(doc, "E"));
    const double deg = kPi / 180;
    auto expected = [&](double a, double d1, double d2, double al, double be) {
        return frustum(a, d1, std::tan(al * deg)) + frustum(a, d2, std::tan(be * deg));
    };
    EXPECT_NEAR(finalVolume(doc), expected(40, 20, 12, 5, 3), 1e-6 * expected(40, 20, 12, 5, 3));
    EXPECT_TRUE(valid(doc));
    setVar(doc, "a", 50);
    setVar(doc, "d1", 25);
    setVar(doc, "be", 6);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "E")) << messages(info(doc, "E"));
    EXPECT_NEAR(finalVolume(doc), expected(50, 25, 12, 5, 6), 1e-6 * expected(50, 25, 12, 5, 6));
    // Выражение в параметре: угол стороны 2 через переменную и формулу.
    ASSERT_TRUE(doc.setParameter("E", "draftAngle2", "al / 2").ok());
    doc.rebuild();
    EXPECT_NEAR(finalVolume(doc), expected(50, 25, 12, 5, 2.5), 1e-6 * expected(50, 25, 12, 5, 2.5));
}

TEST(BaseLevel2Document, StartOffsetAndVertexMoveWithReferences) {
    Block m;
    // Столб в стороне от бруска: начало со смещением от плоскости эскиза.
    add(m.doc, sketchSpec("P", "XY", rect("100", "0", "110", "10")));
    add(m.doc, extrudeSpec("Off", "P", {{"distance", "15"}, {"startOffset", "so"}}, {{"start", "offset"}}));
    setVar(m.doc, "so", 6);
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "Off")) << messages(info(m.doc, "Off"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30 + 100.0 * 15, 1e-6);
    NamedShape s = m.doc.finalShape();
    EXPECT_NO_FATAL_FAILURE(planarFace(s.shape(), gp::DZ().Reversed(), -6));
    EXPECT_NO_FATAL_FAILURE(planarFace(s.shape(), gp::DZ(), 21));
    // Начало от вершины бруска (80, 50, H): высота столба 15 от z = H.
    add(m.doc, sketchSpec("Q", "XY", rect("100", "20", "110", "30")));
    add(m.doc, extrudeSpec("FromV", "Q", {{"distance", "9"}}, {{"start", "vertex"}},
                           {{"startVertex", {refTo(m.base, vertexAt(m.base.shape(), 80, 50, 30))}}}));
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "FromV")) << messages(info(m.doc, "FromV"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30 + 100.0 * 15 + 100.0 * 9, 1e-6);
    s = m.doc.finalShape();
    EXPECT_NO_FATAL_FAILURE(planarFace(s.shape(), gp::DZ(), 39));
    // Размеры бруска и смещение изменены: вершина-ссылка и смещение следуют за параметрами.
    setVar(m.doc, "H", 44);
    setVar(m.doc, "so", 2);
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "FromV")) << messages(info(m.doc, "FromV"));
    ASSERT_TRUE(built(m.doc, "Off"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 44 + 100.0 * 15 + 100.0 * 9, 1e-6);
    s = m.doc.finalShape();
    EXPECT_NO_FATAL_FAILURE(planarFace(s.shape(), gp::DZ(), 53));
    EXPECT_NO_FATAL_FAILURE(planarFace(s.shape(), gp::DZ(), 17));
}

TEST(BaseLevel2Document, EndUpToVertexOffsetFromFaceAndUpToBody) {
    Block m;
    const TopoReference top = refTo(m.base, planarFace(m.base.shape(), gp::DZ(), 30));
    const TopoReference vtx = refTo(m.base, vertexAt(m.base.shape(), 0, 0, 30));
    // До вершины (0,0,H): плоскость эскиза z = −5, высота H + 5.
    add(m.doc, sketchSpec("A", "XY", rect("100", "0", "110", "10"), false, "-5"));
    add(m.doc, extrudeSpec("ToV", "A", {}, {{"extent", "upToVertex"}}, {{"endVertex", {vtx}}}));
    // Со смещением 7 от верхней грани: от z = 0 до H + 7.
    add(m.doc, sketchSpec("B", "XY", rect("100", "20", "110", "30")));
    add(m.doc, extrudeSpec("Off", "B", {{"endOffset", "7"}}, {{"extent", "offsetFromFace"}}, {{"limit", {top}}}));
    // До тела: сверху над бруском, вниз до его верхней грани.
    add(m.doc, sketchSpec("C", "XY", rect("10", "10", "20", "20"), false, "H + 20"));
    add(m.doc, extrudeSpec("ToBody", "C", {}, {{"extent", "upToBody"}, {"reversed", "true"}}, {{"limit", {top}}}));
    m.doc.rebuild();
    for (const char* id : {"ToV", "Off", "ToBody"})
        ASSERT_TRUE(built(m.doc, id)) << id << ": " << messages(info(m.doc, id));
    auto expected = [&](double H) { return 80.0 * 50 * H + 100.0 * (H + 5) + 100.0 * (H + 7) + 100.0 * 20; };
    EXPECT_NEAR(finalVolume(m.doc), expected(30), 1e-6);
    EXPECT_TRUE(valid(m.doc));
    // Смена высоты: все три ограничителя ссылаются на элементы бруска и следуют за ним.
    for (double H : {44.0, 18.0}) {
        setVar(m.doc, "H", H);
        m.doc.rebuild();
        for (const char* id : {"ToV", "Off", "ToBody"})
            ASSERT_TRUE(built(m.doc, id)) << "H=" << H << " " << id << ": " << messages(info(m.doc, id));
        EXPECT_NEAR(finalVolume(m.doc), expected(H), 1e-6) << "H=" << H;
    }
    // Подавление, откат: объём возвращается к предыдущему шагу.
    ASSERT_TRUE(m.doc.setSuppressed("Off", true).ok());
    m.doc.rebuild();
    EXPECT_NEAR(finalVolume(m.doc), expected(18) - 100.0 * (18 + 7), 1e-6);
    ASSERT_TRUE(m.doc.setSuppressed("Off", false).ok());
    ASSERT_TRUE(m.doc.setRollback(1).ok());
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, "ToV").state, FeatureState::RolledBack);
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 18, 1e-9);
    ASSERT_TRUE(m.doc.setRollback(std::nullopt).ok());
    m.doc.rebuild();
    EXPECT_NEAR(finalVolume(m.doc), expected(18) , 1e-6);
}

TEST(BaseLevel2Document, ConfigurationTableSwitchesEndCondition) {
    Block m;
    add(m.doc, sketchSpec("A", "XY", rect("100", "0", "110", "10"), false, "-5"));
    add(m.doc, extrudeSpec("ToV", "A", {}, {{"extent", "upToVertex"}},
                           {{"endVertex", {refTo(m.base, vertexAt(m.base.shape(), 0, 0, 30))}}}));
    ConfigurationTable t;
    t.columns = {{ConfigurationColumnKind::Variable, "H"}, {ConfigurationColumnKind::Suppression, "ToV"}};
    t.rows = {{"A-00", "Базовое", {"30", "0"}}, {"-01", "Высокое", {"50", "0"}}, {"-02", "Без столба", {"30", "1"}}};
    ASSERT_TRUE(m.doc.setConfigurationTable(t).ok());
    m.doc.rebuild();
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30 + 100.0 * 35, 1e-6);
    ASSERT_TRUE(m.doc.activateConfiguration("-01").ok());
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "ToV")) << messages(info(m.doc, "ToV"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 50 + 100.0 * 55, 1e-6);
    ASSERT_TRUE(m.doc.activateConfiguration("-02").ok());
    m.doc.rebuild();
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30, 1e-9);
    for (const auto& c : m.doc.checkConfigurations()) EXPECT_TRUE(c.ok) << c.designation;
}

TEST(BaseLevel2Document, InvalidInputGivesDiagnosedError) {
    Block m;
    add(m.doc, sketchSpec("A", "XY", rect("100", "0", "110", "10")));
    // Вершина не задана.
    add(m.doc, extrudeSpec("NoV", "A", {}, {{"extent", "upToVertex"}}));
    // Уклон второй стороны без выдавливания в обе стороны.
    add(m.doc, extrudeSpec("Bad2", "A", {{"distance", "5"}, {"draftAngle2", "3"}}, {{"extent", "blind"}}));
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, "NoV").state, FeatureState::Error);
    EXPECT_NE(messages(info(m.doc, "NoV")).find("endVertex"), std::string::npos) << messages(info(m.doc, "NoV"));
    EXPECT_EQ(info(m.doc, "Bad2").state, FeatureState::Error);
    EXPECT_FALSE(messages(info(m.doc, "Bad2")).empty());
}

// ---------------------------------------------------------------- вращение

TEST(BaseLevel2Document, RevolveToVertexAndSurfaceFollowBody) {
    Block m;  // брусок 80×50×30 у начала координат; кольцо r ∈ [120, 130] его не касается
    add(m.doc, sketchSpec("R", "XZ", rect("120", "0", "130", "10")));
    FeatureSpec rv;
    rv.type = "Revolve";
    rv.id = "ToV";
    rv.options = {{"extent", "upToVertex"}, {"axis", "Z"}};
    rv.links = {{"sketch", "R"}};
    rv.references["vertex"] = {refTo(m.base, vertexAt(m.base.shape(), 80, 50, 0))};
    add(m.doc, rv);
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "ToV")) << messages(info(m.doc, "ToV"));
    auto pappus = [&](double th) { return th * 100.0 * 125.0; };
    const double base = 80.0 * 50 * 30;
    EXPECT_NEAR(finalVolume(m.doc), base + pappus(std::atan2(50.0, 80.0)), 1e-5 * pappus(1));
    // Брусок шире: вершина (80, 70, 0) — угол пересчитан.
    setVar(m.doc, "W", 70);
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "ToV")) << messages(info(m.doc, "ToV"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 70 * 30 + pappus(std::atan2(70.0, 80.0)), 1e-5 * pappus(1));
    EXPECT_TRUE(valid(m.doc));

    // До поверхности: плоскость грани y = W продолжается, сегмент кольца от 0 до asin(W/r).
    setVar(m.doc, "W", 50);
    m.doc.rebuild();
    FeatureSpec rs = rv;
    rs.id = "ToS";
    rs.options = {{"extent", "upToSurface"}, {"axis", "Z"}};
    rs.references.clear();
    NamedShape cur = m.doc.finalShape();
    rs.references["limit"] = {refTo(cur, planarFace(cur.shape(), gp::DY(), 50))};
    ASSERT_TRUE(m.doc.setSuppressed("ToV", true).ok());
    add(m.doc, rs);
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "ToS")) << messages(info(m.doc, "ToS"));
    auto ring = [&](double W) {
        return 10.0 * simpson([&](double r) { return r * std::asin(W / r); }, 120, 130);
    };
    EXPECT_NEAR(finalVolume(m.doc), base + ring(50), 2e-5 * ring(50));
    setVar(m.doc, "W", 64);
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "ToS")) << messages(info(m.doc, "ToS"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 64 * 30 + ring(64), 2e-5 * ring(64));
}

TEST(BaseLevel2Document, RevolveTwoDirectionsAngleAndVertex) {
    Block m;
    add(m.doc, sketchSpec("R", "XZ", rect("120", "0", "130", "10")));
    FeatureSpec rv;
    rv.type = "Revolve";
    rv.id = "Two";
    rv.parameters = {{"angle2", "30"}};
    rv.options = {{"extent", "upToVertex"}, {"extent2", "angle"}, {"axis", "Z"}};
    rv.links = {{"sketch", "R"}};
    rv.references["vertex"] = {refTo(m.base, vertexAt(m.base.shape(), 80, 50, 0))};
    add(m.doc, rv);
    m.doc.rebuild();
    ASSERT_TRUE(built(m.doc, "Two")) << messages(info(m.doc, "Two"));
    const double deg = kPi / 180;
    // Одно направление — до вершины (угол atan2(50, 80)), второе — 30° в обратную сторону.
    const double v = finalVolume(m.doc) - 80.0 * 50 * 30;
    const double total = v / (100.0 * 125.0);
    EXPECT_NEAR(total, 30 * deg + std::atan2(50.0, 80.0), 2e-4) << "полный угол кольца";
}

// ---------------------------------------------------------------- кинематическая операция

TEST(BaseLevel2Document, SweepTwistPerLengthAndTotal) {
    PartDocument doc(partRegistry());
    setVar(doc, "a", 12);
    setVar(doc, "b", 6);
    setVar(doc, "L", 50);
    add(doc, sketchSpec("Profile", "XY", rect("-a / 2", "-b / 2", "a / 2", "b / 2")));
    SketchBuilder path;
    const int p0 = path.point("0", "0", true), p1 = path.point("0", "L", true);
    path.line(p0, p1);
    add(doc, sketchSpec("Path", "XZ", path.build(), true));
    FeatureSpec sw;
    sw.type = "Sweep";
    sw.id = "Tw";
    sw.parameters = {{"twistAngle", "60"}, {"twistLength", "20"}};
    sw.options = {{"path", "sketch"}, {"twist", "perLength"}};
    sw.links = {{"sketch", "Profile"}, {"pathSketch", "Path"}};
    add(doc, sw);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tw")) << messages(info(doc, "Tw"));
    EXPECT_NEAR(finalVolume(doc), 12.0 * 6 * 50, 1e-4 * 12 * 6 * 50);
    EXPECT_TRUE(valid(doc));
    // Торцевое сечение повёрнуто на 60° · 50 / 20 = 150°: угол прямоугольника на z = L.
    const double th = 150.0 * kPi / 180;
    auto corner = [&](double x, double y, double& rx, double& ry) {
        rx = x * std::cos(th) - y * std::sin(th);
        ry = x * std::sin(th) + y * std::cos(th);
    };
    NamedShape s = doc.finalShape();
    double rx, ry;
    corner(6, 3, rx, ry);
    EXPECT_TRUE(hasVertexNear(s.shape(), rx, ry, 50, 0.05)) << rx << " " << ry;
    corner(-6, 3, rx, ry);
    EXPECT_TRUE(hasVertexNear(s.shape(), rx, ry, 50, 0.05)) << rx << " " << ry;
    // Параметры-выражения: размеры сечения и длина пути меняются, объём = a·b·L.
    setVar(doc, "a", 10);
    setVar(doc, "L", 35);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tw")) << messages(info(doc, "Tw"));
    EXPECT_NEAR(finalVolume(doc), 10.0 * 6 * 35, 1e-4 * 10 * 6 * 35);
    // Угол на весь путь: 90° на длине пути, торец повёрнут ровно на 90°.
    ASSERT_TRUE(doc.setOption("Tw", "twist", "total").ok());
    ASSERT_TRUE(doc.setParameter("Tw", "twistAngle", "90").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tw")) << messages(info(doc, "Tw"));
    EXPECT_NEAR(finalVolume(doc), 10.0 * 6 * 35, 1e-4 * 10 * 6 * 35);
    s = doc.finalShape();
    EXPECT_TRUE(hasVertexNear(s.shape(), -3, 5, 35, 0.05));  // (5,3) → (−3,5)
    EXPECT_TRUE(hasVertexNear(s.shape(), 3, 5, 35, 0.05));   // (5,−3) → (3,5)
}

TEST(BaseLevel2Document, SweepTwistUnsupportedHasDiagnostics) {
    PartDocument doc(partRegistry());
    add(doc, sketchSpec("Profile", "XY", rect("-5", "-3", "5", "3")));
    SketchBuilder path;  // с изломом: скручивание не поддерживается
    const int p0 = path.point("0", "0", true), p1 = path.point("0", "20", true), p2 = path.point("15", "20", true);
    path.line(p0, p1);
    path.line(p1, p2);
    add(doc, sketchSpec("Path", "XZ", path.build(), true));
    FeatureSpec sw;
    sw.type = "Sweep";
    sw.id = "Tw";
    sw.parameters = {{"twistAngle", "30"}, {"twistLength", "20"}};
    sw.options = {{"path", "sketch"}, {"twist", "perLength"}};
    sw.links = {{"sketch", "Profile"}, {"pathSketch", "Path"}};
    add(doc, sw);
    doc.rebuild();
    EXPECT_EQ(info(doc, "Tw").state, FeatureState::Error);
    EXPECT_FALSE(messages(info(doc, "Tw")).empty());
}

// ---------------------------------------------------------------- файл

TEST(BaseLevel2Document, SaveOpenRebuildAndFormatVersion) {
    Block m;
    add(m.doc, sketchSpec("A", "XY", rect("100", "0", "110", "10"), false, "-5"));
    add(m.doc, extrudeSpec("ToV", "A", {{"draftAngle", "2"}}, {{"extent", "upToVertex"}},
                           {{"endVertex", {refTo(m.base, vertexAt(m.base.shape(), 0, 0, 30))}}}));
    add(m.doc, sketchSpec("S", "XY", centredRectangle("30", "30"), false, "40"));
    add(m.doc, extrudeSpec("Two", "S", {{"distance", "10"}, {"distance2", "6"}, {"draftAngle", "4"}, {"draftAngle2", "2"}},
                           {{"extent", "twoSided"}}));
    m.doc.rebuild();
    for (const char* id : {"ToV", "Two"})
        ASSERT_TRUE(built(m.doc, id)) << id << ": " << messages(info(m.doc, id));
    const double v = finalVolume(m.doc);
    const std::size_t faces = m.doc.finalShape().count(ElementKind::Face);
    auto text = m.doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 10) << "режимы A3: формат v10";
    EXPECT_GE(PartDocument::kFormatVersion, 10);
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_NEAR(finalVolume(loaded.value()), v, 1e-9);
    EXPECT_EQ(loaded.value().finalShape().count(ElementKind::Face), faces);
    auto cached = m.doc.toJson({.includeCache = true});
    ASSERT_TRUE(cached.ok());
    RebuildReport rep;
    auto fromCache = PartDocument::fromJson(cached.value(), partRegistry(), &rep);
    ASSERT_TRUE(fromCache.ok()) << fromCache.error().message;
    EXPECT_NEAR(finalVolume(fromCache.value()), v, 1e-9);
    // Открытый документ остаётся параметрическим.
    setVar(loaded.value(), "H", 36);
    loaded.value().rebuild();
    EXPECT_TRUE(built(loaded.value(), "ToV")) << messages(info(loaded.value(), "ToV"));
    EXPECT_GT(finalVolume(loaded.value()), v);
    // Файл новее поддерживаемого отклоняется.
    json n = j;
    n["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(n.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
}

TEST(BaseLevel2Document, FilesWithoutA3ModesKeepOldVersion) {
    PartDocument doc(partRegistry());
    add(doc, sketchSpec("S", "XY", centredRectangle("20", "20")));
    add(doc, extrudeSpec("E", "S", {{"distance", "10"}, {"draftAngle", "3"}}, {{"extent", "blind"}}));
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 3) << "без режимов A3 файл остаётся читаемым прежними версиями";
    // Файл прежней версии без новых параметров и опций открывается: значения по умолчанию.
    j["version"] = 9;
    for (auto& f : j.at("features")) f["options"] = json::object();
    auto old = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_TRUE(old.ok()) << old.error().message;
    EXPECT_TRUE(built(old.value(), "E")) << messages(info(old.value(), "E"));
    // Режим двухстороннего уклона поднимает версию, обычный уклон в обе стороны — нет.
    ASSERT_TRUE(doc.setParameter("E", "draftAngle2", "2").ok());
    ASSERT_TRUE(doc.setOption("E", "extent", "twoSided").ok());
    auto t2 = doc.toJson();
    ASSERT_TRUE(t2.ok());
    EXPECT_EQ(json::parse(t2.value()).at("version"), 10);
}
