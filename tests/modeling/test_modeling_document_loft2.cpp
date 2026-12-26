// Операция «по сечениям» уровня 2 и граничная операция в дереве построения (PART_LEVEL2_PLAN, B3):
// направляющие, условия на концах, таблица сопоставления вершин, граничная поверхность и тело.
// Эталоны — формулы: усечённый конус, цилиндр, скрученная призма, площадь прямоугольника. Сценарий
// «изменили размер → перестроение сохранило зависимые операции»: резьбовое отверстие на торце.
// Файл: v16 только при возможностях B3.

#include "modeling_document_test_util.hpp"

#include <BRepCheck_Analyzer.hxx>

#include <nlohmann/json.hpp>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

// Объём адаптивным интегрированием: стандартная квадратура OCCT даёт ошибку до процента на гранях
// высокой степени.
double finalVolume(const PartDocument& doc) {
    const NamedShape s = doc.finalShape();
    if (s.isNull()) return 0.0;
    double total = 0.0;
    for (TopExp_Explorer ex(s.shape(), TopAbs_SOLID); ex.More(); ex.Next()) {
        GProp_GProps p;
        BRepGProp::VolumeProperties(ex.Current(), p, 1e-9, false, false);
        total += p.Mass();
    }
    return total;
}

double finalArea(const PartDocument& doc) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(doc.finalShape().shape(), p);
    return p.Mass();
}

bool built(const PartDocument& doc, const std::string& id) {
    const FeatureState st = info(doc, id).state;
    return st == FeatureState::Ok || st == FeatureState::Warning;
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

SketchData segment(const std::string& x0, const std::string& y0, const std::string& x1, const std::string& y1) {
    SketchBuilder sb;
    sb.line(sb.point(x0, y0, true), sb.point(x1, y1, true));
    return sb.build();
}

// Усечённый конус: круги радиусов r1 (z = 0) и r2 (z = h), две прямые направляющие в плоскости XZ.
void addCone(PartDocument& doc, std::map<std::string, std::string> loftOptions = {}) {
    add(doc, sketchSpec("S1", "XY", centredCircle("r1")));
    add(doc, sketchSpec("S2", "XY", centredCircle("r2"), false, "h"));
    add(doc, sketchSpec("G1", "XZ", segment("r1", "0", "r2", "h"), true));
    add(doc, sketchSpec("G2", "XZ", segment("-r1", "0", "-r2", "h"), true));
    std::map<std::string, std::string> options = {{"guides", "sketch"}};
    for (auto& [k, v] : loftOptions) options[k] = v;
    add(doc, {"Loft", "Cone", "", {}, {}, options, false, {{"section1", "S1"}, {"section2", "S2"}, {"guide1", "G1"}, {"guide2", "G2"}}});
}

double coneVolume(double r1, double r2, double h) { return kPi * h / 3 * (r1 * r1 + r1 * r2 + r2 * r2); }

}  // namespace

TEST(Loft2Document, GuideCurvesBuildConeAndFollowSizes) {
    PartDocument doc(partRegistry());
    for (const auto& [n, v] : std::map<std::string, double>{{"r1", 20}, {"r2", 10}, {"h", 30}}) setVar(doc, n, v);
    addCone(doc);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cone")) << messages(info(doc, "Cone"));
    EXPECT_NEAR(finalVolume(doc), coneVolume(20, 10, 30), 1e-5 * coneVolume(20, 10, 30));
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape top = planarFace(s.shape(), gp::DZ(), 30);
    ASSERT_FALSE(top.IsNull());
    add(doc, {"ThreadedHole", "Tap", "", {{"nominal", "4"}, {"threadLength", "6"}, {"drillDepth", "8"}},
              {{"face", {refTo(s, top)}}}, {{"drillPoint", "false"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tap")) << messages(info(doc, "Tap"));
    for (const auto& v : {std::map<std::string, double>{{"r1", 25}, {"r2", 12}, {"h", 36}},
                          std::map<std::string, double>{{"r1", 18}, {"r2", 14}, {"h", 20}},
                          std::map<std::string, double>{{"r1", 20}, {"r2", 10}, {"h", 30}}}) {
        for (const auto& [n, x] : v) setVar(doc, n, x);
        doc.rebuild();
        ASSERT_TRUE(built(doc, "Cone")) << messages(info(doc, "Cone"));
        ASSERT_TRUE(built(doc, "Tap")) << messages(info(doc, "Tap"));
        const double r1 = v.at("r1"), r2 = v.at("r2"), h = v.at("h");
        // Снято отверстие под резьбу M4 глубиной 8: диаметр сверла между 3 и 4 мм.
        const double removed = coneVolume(r1, r2, h) - finalVolume(doc);
        EXPECT_GT(removed, kPi * 1.5 * 1.5 * 8);
        EXPECT_LT(removed, kPi * 2.0 * 2.0 * 8);
        EXPECT_TRUE(BRepCheck_Analyzer(doc.finalShape().shape()).IsValid());
    }
}

TEST(Loft2Document, NormalEndConditionsGiveCylinderOfEqualCircles) {
    PartDocument doc(partRegistry());
    add(doc, sketchSpec("S1", "XY", centredCircle("10")));
    add(doc, sketchSpec("S2", "XY", centredCircle("10"), false, "25"));
    add(doc, {"Loft", "L", "", {{"startWeight", "1"}, {"endWeight", "1"}}, {},
              {{"startCondition", "normal"}, {"endCondition", "normal"}}, false, {{"section1", "S1"}, {"section2", "S2"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "L")) << messages(info(doc, "L"));
    EXPECT_NEAR(finalVolume(doc), kPi * 100 * 25, 1e-4 * kPi * 100 * 25);
    // Тангенциальное условие без грани — диагностированная ошибка.
    ASSERT_TRUE(doc.setOption("L", "startCondition", "tangentFace").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "L").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "L")).find("startSupport"), std::string::npos) << messages(info(doc, "L"));
}

TEST(Loft2Document, SyncTableTwistsPrismByQuarterTurn) {
    PartDocument doc(partRegistry());
    setVar(doc, "a", 30);
    setVar(doc, "h", 40);
    add(doc, sketchSpec("S1", "XY", centredRectangle("a", "a")));
    add(doc, sketchSpec("S2", "XY", centredRectangle("a", "a"), false, "h"));
    add(doc, {"Loft", "L", "", {}, {}, {{"surface", "ruled"}}, false, {{"section1", "S1"}, {"section2", "S2"}}});
    ASSERT_TRUE(doc.setTable("L", "sync", FeatureTable{{"section", "vertex"},
                                                          {{"1", "1"}, {"1", "2"}, {"1", "3"}, {"1", "4"},
                                                           {"2", "2"}, {"2", "3"}, {"2", "4"}, {"2", "1"}}}).ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "L")) << messages(info(doc, "L"));
    // Поворот на 90 градусов: a^2 h (2/3 + cos(90)/3).
    EXPECT_NEAR(finalVolume(doc), 30.0 * 30 * 40 * 2.0 / 3.0, 1e-5 * 30 * 30 * 40);
    setVar(doc, "a", 20);
    setVar(doc, "h", 50);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "L")) << messages(info(doc, "L"));
    EXPECT_NEAR(finalVolume(doc), 20.0 * 20 * 50 * 2.0 / 3.0, 1e-5 * 20 * 20 * 50);
    // Строки только для одного сечения — ошибка.
    ASSERT_TRUE(doc.setTable("L", "sync", FeatureTable{{"section", "vertex"}, {{"1", "1"}, {"1", "2"}}}).ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "L").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "L")).find("section 2"), std::string::npos) << messages(info(doc, "L"));
}

TEST(Loft2Document, BoundarySurfaceIsKeptAsFreeFaceAndFollowsSizes) {
    PartDocument doc(partRegistry());
    setVar(doc, "w", 30);
    setVar(doc, "d", 20);
    add(doc, sketchSpec("A", "XY", segment("0", "0", "w", "0"), true));
    add(doc, sketchSpec("B", "XY", segment("0", "d", "w", "d"), true));
    add(doc, sketchSpec("C", "XY", segment("0", "0", "0", "d"), true));
    add(doc, sketchSpec("D", "XY", segment("w", "0", "w", "d"), true));
    add(doc, {"Boundary", "Skin", "", {}, {},
              {{"curve1Direction", "1"}, {"curve2Direction", "1"}, {"curve3Direction", "2"}, {"curve4Direction", "2"}},
              false, {{"curve1", "A"}, {"curve2", "B"}, {"curve3", "C"}, {"curve4", "D"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Skin")) << messages(info(doc, "Skin"));
    const NamedShape s = doc.finalShape();
    ASSERT_FALSE(s.isNull());
    EXPECT_EQ(s.count(ElementKind::Face), 1u);
    EXPECT_EQ(doc.bodies().size(), 0u) << "поверхность не тело";
    EXPECT_NEAR(finalArea(doc), 600.0, 1e-6);
    setVar(doc, "w", 50);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Skin")) << messages(info(doc, "Skin"));
    EXPECT_NEAR(finalArea(doc), 1000.0, 1e-6);
    // Тело из незамкнутой поверхности — диагностированная ошибка.
    ASSERT_TRUE(doc.setOption("Skin", "result", "solid").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Skin").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Skin")).find("not closed"), std::string::npos) << messages(info(doc, "Skin"));
    // Операция твёрдого тела над частью без тела — диагностированная ошибка, не падение.
    ASSERT_TRUE(doc.setOption("Skin", "result", "surface").ok());
    add(doc, {"Fillet", "F", "", {{"radius", "1"}}, {}, {}, false});
    doc.rebuild();
    EXPECT_NE(info(doc, "F").state, FeatureState::Ok);
}

TEST(Loft2Document, BoundarySolidTubeCapsIntoCylinder) {
    PartDocument doc(partRegistry());
    setVar(doc, "R", 8);
    setVar(doc, "H", 20);
    add(doc, sketchSpec("C0", "XY", centredCircle("R")));
    add(doc, sketchSpec("C1", "XY", centredCircle("R"), false, "H"));
    add(doc, sketchSpec("L1", "XZ", segment("R", "0", "R", "H"), true));
    add(doc, sketchSpec("L2", "XZ", segment("-R", "0", "-R", "H"), true));
    add(doc, {"Boundary", "Tube", "", {}, {},
              {{"result", "solid"}, {"curve3Direction", "2"}, {"curve4Direction", "2"}}, false,
              {{"curve1", "C0"}, {"curve2", "C1"}, {"curve3", "L1"}, {"curve4", "L2"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tube")) << messages(info(doc, "Tube"));
    EXPECT_NEAR(finalVolume(doc), kPi * 64 * 20, 1e-4 * kPi * 64 * 20);
    EXPECT_EQ(doc.bodies().size(), 1u);
    setVar(doc, "R", 6);
    setVar(doc, "H", 30);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tube")) << messages(info(doc, "Tube"));
    EXPECT_NEAR(finalVolume(doc), kPi * 36 * 30, 1e-4 * kPi * 36 * 30);
}

TEST(Loft2Document, SaveOpenRebuildAndFormatVersion) {
    PartDocument doc(partRegistry());
    for (const auto& [n, v] : std::map<std::string, double>{{"r1", 20}, {"r2", 10}, {"h", 30}}) setVar(doc, n, v);
    addCone(doc);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cone")) << messages(info(doc, "Cone"));
    const double v = finalVolume(doc);
    const std::size_t faces = doc.finalShape().count(ElementKind::Face);
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 16) << "направляющие B3: формат v16";
    EXPECT_GE(PartDocument::kFormatVersion, 16);
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_NEAR(finalVolume(loaded.value()), v, 1e-9);
    EXPECT_EQ(loaded.value().finalShape().count(ElementKind::Face), faces);
    auto cached = doc.toJson({.includeCache = true});
    ASSERT_TRUE(cached.ok());
    auto fromCache = PartDocument::fromJson(cached.value(), partRegistry());
    ASSERT_TRUE(fromCache.ok()) << fromCache.error().message;
    EXPECT_NEAR(finalVolume(fromCache.value()), v, 1e-9);
    // Файл новее поддерживаемого отклоняется.
    json n = j;
    n["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(n.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
}

TEST(Loft2Document, FilesWithoutB3FeaturesKeepOldVersionAndOpenWithDefaults) {
    PartDocument doc(partRegistry());
    add(doc, sketchSpec("S1", "XY", centredRectangle("20", "20")));
    add(doc, sketchSpec("S2", "XY", centredRectangle("10", "10"), false, "15"));
    add(doc, {"Loft", "L", "", {}, {}, {{"surface", "ruled"}}, false, {{"section1", "S1"}, {"section2", "S2"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "L")) << messages(info(doc, "L"));
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 3) << "обычная операция по сечениям читается прежними версиями";
    // Файл прежней версии без новых параметров, опций и таблиц открывается: значения по умолчанию.
    j["version"] = 9;
    for (auto& f : j.at("features")) {
        f["options"] = json::object();
        if (f.at("type") == "Loft") f["options"] = json{{"surface", "ruled"}};
        if (f.at("type") == "Loft") f["parameters"] = json::object();
    }
    auto old = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_TRUE(old.ok()) << old.error().message;
    EXPECT_TRUE(built(old.value(), "L")) << messages(info(old.value(), "L"));
    EXPECT_NEAR(finalVolume(old.value()), 15.0 / 3 * (400 + 100 + 200), 1e-6);
    // Условие на конце поднимает версию.
    ASSERT_TRUE(doc.setOption("L", "endCondition", "normal").ok());
    auto t2 = doc.toJson();
    ASSERT_TRUE(t2.ok());
    EXPECT_EQ(json::parse(t2.value()).at("version"), 16);
}

TEST(Loft2Document, SurfaceBesideSolidSurvivesLaterSolidFeatures) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Block", "", {{"length", "40"}, {"width", "30"}, {"height", "20"}}, {}, {}, false});
    add(doc, sketchSpec("A", "XY", segment("60", "0", "80", "0"), true));
    add(doc, sketchSpec("B", "XY", segment("60", "10", "80", "10"), true));
    add(doc, sketchSpec("C", "XY", segment("60", "0", "60", "10"), true));
    add(doc, sketchSpec("D", "XY", segment("80", "0", "80", "10"), true));
    add(doc, {"Boundary", "Skin", "", {}, {},
              {{"curve3Direction", "2"}, {"curve4Direction", "2"}}, false,
              {{"curve1", "A"}, {"curve2", "B"}, {"curve3", "C"}, {"curve4", "D"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Skin")) << messages(info(doc, "Skin"));
    NamedShape s = doc.finalShape();
    EXPECT_EQ(doc.bodies().size(), 1u);
    EXPECT_EQ(s.count(ElementKind::Face), 7u) << "шесть граней бруска и свободная грань";
    const TopoDS_Shape top = planarFace(s.shape(), gp::DZ(), 20);
    ASSERT_FALSE(top.IsNull());
    add(doc, {"ThreadedHole", "Tap", "", {{"nominal", "6"}, {"threadLength", "8"}, {"drillDepth", "10"}, {"x", "20"}, {"y", "15"}},
              {{"face", {refTo(s, top)}}}, {{"drillPoint", "false"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tap")) << messages(info(doc, "Tap"));
    EXPECT_EQ(doc.finalShape().count(ElementKind::Face), 9u) << "отверстие добавило стенку и дно; свободная грань сохранена";
    EXPECT_NEAR(finalVolume(doc), 40.0 * 30 * 20 - 196.0, 40.0);  // отверстие под M6: сверло около 5 мм, глубина 10
}
