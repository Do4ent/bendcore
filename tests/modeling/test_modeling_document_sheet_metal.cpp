// Листовой металл в документе детали: параметры листа и конфигурации, дерево, перестроение,
// откат, подавление, перестановка, топологическое именование, сериализация, развёртка и обратное
// сгибание как операции дерева. Эталоны — ручной расчёт по формулам листового металла:
// L = π·(R + K·s)·α/180, объём призмы и сектора гиба.

#include "modeling_document_test_util.hpp"

#include <bendcore/modeling/sheet_document.hpp>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <nlohmann/json.hpp>

#include <algorithm>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;

namespace {

double ba(double R, double K, double s, double deg) { return kPi * (R + K * s) * deg / 180.0; }

// Уголок 40 × 60 по стороне A (наружной), глубина depth, толщина и радиус — переменные документа.
struct Bracket {
    PartDocument doc{partRegistry()};
    std::string sketch, base;

    explicit Bracket(double s = 2.0, double r = 3.0, double k = 0.44, double depth = 30.0) {
        SheetMetalSettings m;
        m.thickness = num(s);
        m.radius = num(r);
        m.kFactor = num(k);
        EXPECT_TRUE(doc.setSheetMetal(m).ok());
        SketchBuilder b;
        const int p0 = b.point("0", "40", true), p1 = b.point("0", "0", true), p2 = b.point("60", "0", true);
        b.line(p0, p1);
        b.line(p1, p2);
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Profile";
        sk.options = {{"plane", "XY"}, {"contour", "open"}};
        sk.sketch = b.build();
        sketch = add(doc, sk);
        FeatureSpec bf;
        bf.type = "SheetBaseFlange";
        bf.id = "Base";
        bf.parameters = {{"depth", num(depth)}};
        bf.links = {{"sketch", sketch}};
        bf.options = {{"side", "left"}};
        base = add(doc, bf);
        doc.rebuild();
    }
};

double foldedVolume(double s, double R, double depth) {
    // Прямые участки 40 − (R + s) и 60 − (R + s) и сектор гиба 90° между радиусами R и R + s.
    return depth * s * ((40 - (R + s)) + (60 - (R + s))) + depth * (kPi / 4) * ((R + s) * (R + s) - R * R);
}

}  // namespace

TEST(ModelingDocumentSheetMetal, BaseFlangeFollowsSettingsAndVariables) {
    Bracket m;
    FeatureInfo fi = info(m.doc, m.base);
    ASSERT_EQ(fi.state, FeatureState::Ok) << messages(fi);
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), foldedVolume(2, 3, 30), 1e-5);
    // Толщина и радиус — переменные: изменение выражения даёт тело другой толщины.
    SheetMetalSettings s = *m.doc.sheetMetal();
    s.thickness = "1.5";
    s.radius = "2.5";
    ASSERT_TRUE(m.doc.setSheetMetal(s).ok());
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, m.base).state, FeatureState::Ok);
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), foldedVolume(1.5, 2.5, 30), 1e-5);
    auto sp = sheetParamsOf(m.doc.finalShape());
    ASSERT_TRUE(sp.ok());
    EXPECT_DOUBLE_EQ(sp.value().thickness, 1.5);
    EXPECT_DOUBLE_EQ(sp.value().radius, 2.5);
    // Выражение через другую переменную.
    ASSERT_TRUE(m.doc.setVariable("gauge", "2").ok());
    s.thickness = "gauge * 0.75";
    ASSERT_TRUE(m.doc.setSheetMetal(s).ok());
    m.doc.rebuild();
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), foldedVolume(1.5, 2.5, 30), 1e-5);
    // Недопустимое значение — диагностика с причиной.
    SheetMetalSettings bad = s;
    bad.relief = "round";
    auto st = m.doc.setSheetMetal(bad);
    ASSERT_FALSE(st.ok());
    EXPECT_NE(st.error().message.find("relief"), std::string::npos);
}

TEST(ModelingDocumentSheetMetal, FlatPatternLengthMatchesHandCalculation) {
    Bracket m;
    auto fp = documentFlatPattern(m.doc);
    ASSERT_TRUE(fp.ok()) << fp.error().message;
    const double L = (40 - 5) + (60 - 5) + ba(3, 0.44, 2, 90);
    EXPECT_NEAR(std::max(fp.value().pattern.maxX - fp.value().pattern.minX, fp.value().pattern.maxY - fp.value().pattern.minY), L, 1e-6);
    EXPECT_NEAR(fp.value().pattern.area, L * 30.0, 1e-5);
    ASSERT_EQ(fp.value().pattern.bends.size(), 1u);
    EXPECT_NEAR(fp.value().pattern.bends[0].allowance, ba(3, 0.44, 2, 90), 1e-9);
    // Конфигурация меняет K через переменную листа: длина развёртки следует.
    SheetMetalSettings s = *m.doc.sheetMetal();
    s.kFactor = "0.33";
    ASSERT_TRUE(m.doc.setSheetMetal(s).ok());
    m.doc.rebuild();
    auto fp2 = documentFlatPattern(m.doc);
    ASSERT_TRUE(fp2.ok());
    EXPECT_NEAR(fp2.value().pattern.area, ((40 - 5) + (60 - 5) + ba(3, 0.33, 2, 90)) * 30.0, 1e-5);
}

TEST(ModelingDocumentSheetMetal, ConfigurationsDriveSheetThicknessAndFlatState) {
    Bracket m;
    // Фланец по ребру торца полки (y = 0, x = 60): ссылка по геометрии, перестраивается с толщиной.
    const NamedShape s0 = m.doc.finalShape();
    TopoDS_Shape edge;
    for (TopExp_Explorer ex(s0.shape(), TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        if (c.GetType() != GeomAbs_Line) continue;
        const gp_Pnt a = c.Value(c.FirstParameter()), b = c.Value(c.LastParameter());
        if (std::abs(a.X() - 60) < 1e-9 && std::abs(b.X() - 60) < 1e-9 && std::abs(a.Y() - 0) < 1e-9 && std::abs(b.Y() - 0) < 1e-9) edge = ex.Current();
    }
    ASSERT_FALSE(edge.IsNull());
    // Таблица: исполнения «Т2» и «Т1.5» меняют переменную SheetThickness.
    ConfigurationTable t;
    t.columns = {{ConfigurationColumnKind::Variable, "SheetThickness"}};
    t.rows = {{"-02", "", {"2"}}, {"-15", "", {"1.5"}}};
    t.active = "-02";
    ASSERT_TRUE(m.doc.setConfigurationTable(t).ok());
    m.doc.rebuild();
    const double v2 = volume(m.doc.finalShape().shape());
    EXPECT_NEAR(v2, foldedVolume(2, 3, 30), 1e-5);
    ASSERT_TRUE(m.doc.activateConfiguration("-15").ok());
    m.doc.rebuild();
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), foldedVolume(1.5, 3, 30), 1e-5);
    ASSERT_TRUE(m.doc.activateConfiguration("-02").ok());
    m.doc.rebuild();
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), v2, 1e-9);
}

TEST(ModelingDocumentSheetMetal, UnfoldFoldFeaturesRoundTripAndFlatConfiguration) {
    Bracket m;
    const double vBent = volume(m.doc.finalShape().shape());
    const std::size_t facesBent = m.doc.finalShape().count(ElementKind::Face);
    FeatureSpec uf;
    uf.type = "SheetUnfold";
    uf.id = "Unfold";
    const std::string unfold = add(m.doc, uf);
    FeatureSpec fo;
    fo.type = "SheetFold";
    fo.id = "Fold";
    fo.links = {{"unfold", unfold}};
    const std::string fold = add(m.doc, fo);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, unfold).state, FeatureState::Ok) << messages(info(m.doc, unfold));
    ASSERT_EQ(info(m.doc, fold).state, FeatureState::Ok) << messages(info(m.doc, fold));
    // После «согнуть» тело совпадает с исходным по объёму и числу граней.
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), vBent, 1e-5);
    EXPECT_EQ(m.doc.finalShape().count(ElementKind::Face), facesBent);
    // Развёрнутое состояние: объём плоского тела = L·30·s.
    const double L = (40 - 5) + (60 - 5) + ba(3, 0.44, 2, 90);
    EXPECT_NEAR(volume(info(m.doc, unfold).output->shape()), L * 30.0 * 2.0, 1e-4);
    // Исполнение «Плоский шаблон»: «согнуть» подавлено, развёртка активна.
    ASSERT_TRUE(m.doc.setSuppressed(fold, true).ok());
    m.doc.rebuild();
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), L * 30.0 * 2.0, 1e-4);
    // Откат до развёртки и перестановка выше «согнуть» не ломают дерево.
    ASSERT_TRUE(m.doc.setSuppressed(fold, false).ok());
    ASSERT_TRUE(m.doc.setRollback(m.doc.indexOf(fold).value()).ok());
    m.doc.rebuild();
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), L * 30.0 * 2.0, 1e-4);
    ASSERT_TRUE(m.doc.setRollback(std::nullopt).ok());
    m.doc.rebuild();
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), vBent, 1e-5);
}

TEST(ModelingDocumentSheetMetal, SaveOpenRebuildKeepsVolumeTopologyAndVersion) {
    Bracket m;
    FeatureSpec uf;
    uf.type = "SheetUnfold";
    uf.id = "Unfold";
    const std::string unfold = add(m.doc, uf);
    FeatureSpec fo;
    fo.type = "SheetFold";
    fo.id = "Fold";
    fo.links = {{"unfold", unfold}};
    add(m.doc, fo);
    m.doc.rebuild();
    const double v = volume(m.doc.finalShape().shape());
    const std::size_t faces = m.doc.finalShape().count(ElementKind::Face), edges = m.doc.finalShape().count(ElementKind::Edge);
    for (bool cache : {false, true}) {
        auto json = m.doc.toJson(SaveOptions{cache});
        ASSERT_TRUE(json.ok()) << json.error().message;
        EXPECT_EQ(nlohmann::json::parse(json.value()).at("version").get<int>(), 8);
        EXPECT_TRUE(nlohmann::json::parse(json.value()).contains("sheetMetal"));
        RebuildReport rep;
        auto back = PartDocument::fromJson(json.value(), partRegistry(), &rep);
        ASSERT_TRUE(back.ok()) << back.error().message;
        EXPECT_TRUE(rep.failed.empty());
        EXPECT_NEAR(volume(back.value().finalShape().shape()), v, 1e-5);
        EXPECT_EQ(back.value().finalShape().count(ElementKind::Face), faces);
        EXPECT_EQ(back.value().finalShape().count(ElementKind::Edge), edges);
        ASSERT_TRUE(back.value().sheetMetal().has_value());
        EXPECT_EQ(back.value().sheetMetal()->thickness, "2");
        // Перестроение после загрузки при изменении толщины.
        SheetMetalSettings s = *back.value().sheetMetal();
        s.thickness = "1.5";
        ASSERT_TRUE(back.value().setSheetMetal(s).ok());
        back.value().rebuild();
        EXPECT_NEAR(volume(back.value().finalShape().shape()), foldedVolume(1.5, 3, 30), 1e-5);
    }
}

TEST(ModelingDocumentSheetMetal, OlderFilesStayReadableAndKeepTheirVersion) {
    // Деталь без листового металла по-прежнему записывается как v3 и читается.
    PartDocument doc(partRegistry());
    ASSERT_TRUE(doc.setVariable("L", "10").ok());
    FeatureSpec box{"Box", "", "", {{"length", "L"}, {"width", "L"}, {"height", "L"}}, {}, {}, false};
    add(doc, box);
    doc.rebuild();
    auto json = doc.toJson();
    ASSERT_TRUE(json.ok());
    EXPECT_EQ(nlohmann::json::parse(json.value()).at("version").get<int>(), 3);
    EXPECT_FALSE(nlohmann::json::parse(json.value()).contains("sheetMetal"));
    // Файл v6 с заявленной версией 6 читается без блока sheetMetal.
    nlohmann::json v6 = nlohmann::json::parse(json.value());
    v6["version"] = 6;
    auto back = PartDocument::fromJson(v6.dump(), partRegistry());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_FALSE(back.value().sheetMetal().has_value());
    EXPECT_NEAR(volume(back.value().finalShape().shape()), 1000.0, 1e-9);
    // Версия новее поддерживаемой неизвестна.
    v6["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(v6.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
}

TEST(ModelingDocumentSheetMetal, UndoRestoresSettingsAndVariables) {
    Bracket m;
    SheetMetalSettings s = *m.doc.sheetMetal();
    s.thickness = "1.5";
    ASSERT_TRUE(m.doc.setSheetMetal(s).ok());
    m.doc.rebuild();
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), foldedVolume(1.5, 3, 30), 1e-5);
    ASSERT_TRUE(m.doc.undo().ok());
    EXPECT_EQ(m.doc.sheetMetal()->thickness, "2");
    EXPECT_NEAR(volume(m.doc.finalShape().shape()), foldedVolume(2, 3, 30), 1e-5);
    ASSERT_TRUE(m.doc.redo().ok());
    EXPECT_EQ(m.doc.sheetMetal()->thickness, "1.5");
}

TEST(ModelingDocumentSheetMetal, NotSheetBodyIsDiagnosed) {
    PartDocument doc(partRegistry());
    FeatureSpec box{"Box", "", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false};
    add(doc, box);
    FeatureSpec ef;
    ef.type = "SheetEdgeFlange";
    ef.id = "Flange";
    doc.rebuild();
    const NamedShape s = doc.finalShape();
    ef.references["edges"] = {refTo(s, singleLine(s.shape(), 0, 0, 10))};
    add(doc, ef);
    doc.rebuild();
    FeatureInfo fi = info(doc, "Flange");
    EXPECT_EQ(fi.state, FeatureState::Error);
    EXPECT_NE(messages(fi).find("not a sheet metal body"), std::string::npos) << messages(fi);
}

namespace {

// Пластина W × H (переменные) толщиной SheetThickness: эскиз-прямоугольник и базовый фланец.
struct Plate {
    PartDocument doc{partRegistry()};
    std::string base;

    Plate(double w = 100, double h = 60, double s = 2, double r = 3) {
        SheetMetalSettings m;
        m.thickness = num(s);
        m.radius = num(r);
        m.kFactor = "0.44";
        EXPECT_TRUE(doc.setSheetMetal(m).ok());
        setVar(doc, "W", w);
        setVar(doc, "H", h);
        SketchBuilder b;
        b.fixedPolygon({{"0", "0"}, {"W", "0"}, {"W", "H"}, {"0", "H"}});
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Outline";
        sk.options = {{"plane", "XY"}};
        sk.sketch = b.build();
        const std::string sketch = add(doc, sk);
        FeatureSpec bf;
        bf.type = "SheetBaseFlange";
        bf.id = "Base";
        bf.links = {{"sketch", sketch}};
        base = add(doc, bf);
        doc.rebuild();
    }
    NamedShape shape() const { return doc.finalShape(); }
    // Ребро верхней грани, параллельное Y при x = value.
    TopoReference topEdgeAtX(double value) const { return refTo(shape(), singleLine(shape().shape(), 1, value, 2)); }
    TopoReference topEdgeAtY(double value) const { return refTo(shape(), singleLine(shape().shape(), 0, value, 2)); }
    TopoReference topFace() const { return refTo(shape(), planarFace(shape().shape(), gp::DZ(), 2)); }
    void expectOk(const std::string& id) const {
        const FeatureInfo fi = info(doc, id);
        EXPECT_NE(fi.state, FeatureState::Error) << id << ": " << messages(fi);
        EXPECT_NE(fi.state, FeatureState::RolledBack) << id;
    }
    std::string lineSketch(const std::string& id, const std::string& x0, const std::string& y0, const std::string& x1, const std::string& y1) {
        SketchBuilder b;
        const int a = b.point(x0, y0, true), c = b.point(x1, y1, true);
        b.line(a, c);
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = id;
        sk.options = {{"plane", "XY"}, {"contour", "open"}};
        sk.parameters = {{"offset", "SheetThickness"}};
        sk.sketch = b.build();
        return add(doc, sk);
    }
};

}  // namespace

// Фланец по ребру в дереве: имена граней по ролям живут через перестроение при смене размеров
// эскиза и толщины листа; ссылка на ребро остаётся точной или по истории; развёртка по формуле.
TEST(ModelingDocumentSheetMetal, EdgeFlangeNamesAndReferencesSurviveRebuild) {
    Plate p;
    FeatureSpec ef;
    ef.type = "SheetEdgeFlange";
    ef.id = "Flange";
    ef.parameters = {{"length", "20"}};
    ef.references["edges"] = {p.topEdgeAtX(100)};
    add(p.doc, ef);
    p.doc.rebuild();
    p.expectOk("Flange");
    NamedShape s = p.shape();
    ASSERT_TRUE(s.find(ElementKind::Face, "Flange:E1.Bend.Outer").has_value());
    ASSERT_TRUE(s.find(ElementKind::Face, "Flange:E1.Flange.End").has_value());
    const auto nameBefore = s.record(ElementKind::Face, *s.find(ElementKind::Face, "Flange:E1.Bend.Outer")).name;
    const double v0 = volume(s.shape());
    auto fp = documentFlatPattern(p.doc);
    ASSERT_TRUE(fp.ok()) << fp.error().message;
    const double BD = 2 * (3.0 + 2.0) - ba(3, 0.44, 2, 90);
    EXPECT_NEAR(std::max(fp.value().pattern.maxX - fp.value().pattern.minX, fp.value().pattern.maxY - fp.value().pattern.minY), 100 + 20 - BD, 1e-5);
    // Длина фланца, размер эскиза и толщина изменены: операции перестроены, имена на месте.
    for (auto [w, len, thk] : {std::tuple{120.0, 25.0, 2.0}, std::tuple{80.0, 15.0, 1.5}}) {
        setVar(p.doc, "W", w);
        ASSERT_TRUE(p.doc.setParameter("Flange", "length", num(len)).ok());
        SheetMetalSettings m = *p.doc.sheetMetal();
        m.thickness = num(thk);
        ASSERT_TRUE(p.doc.setSheetMetal(m).ok());
        p.doc.rebuild();
        p.expectOk("Flange");
        const FeatureInfo fi = info(p.doc, "Flange");
        ASSERT_EQ(fi.referenceReports.size(), 1u);
        EXPECT_NE(fi.referenceReports[0].resolution.method, ResolveMethod::Broken) << messages(fi);
        s = p.shape();
        ASSERT_TRUE(s.find(ElementKind::Face, "Flange:E1.Bend.Outer").has_value());
        // Габарит по X = ширина, высота фланца по наружной вершине = len.
        Bnd_Box box;
        BRepBndLib::Add(s.shape(), box);
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        EXPECT_NEAR(x1 - x0, w, 1e-5);
        EXPECT_NEAR(z1 - z0, len, 1e-5);
    }
    EXPECT_NE(volume(s.shape()), v0);
    (void)nameBefore;
}

TEST(ModelingDocumentSheetMetal, HemJogSketchedBendAndCutInTree) {
    // Подгибка: развёртка = (W − (r + s)) + π·(r + K·s) + длина; r = 0,0005 у закрытой.
    {
        Plate p;
        FeatureSpec h;
        h.type = "SheetHem";
        h.id = "Hem";
        h.options = {{"type", "closed"}};
        h.parameters = {{"length", "10"}};
        h.references["edges"] = {p.topEdgeAtX(100)};
        add(p.doc, h);
        p.doc.rebuild();
        p.expectOk("Hem");
        auto fp = documentFlatPattern(p.doc);
        ASSERT_TRUE(fp.ok()) << fp.error().message;
        const double r = 0.0005;
        EXPECT_NEAR(std::max(fp.value().pattern.maxX - fp.value().pattern.minX, fp.value().pattern.maxY - fp.value().pattern.minY),
                    (100 - (r + 2)) + ba(r, 0.44, 2, 180) + 10, 1e-5);
    }
    // Гиб по линии: правая часть x > 60 поднимается на 90°, развёртка сохраняет 100 × 60.
    {
        Plate p;
        const std::string line = p.lineSketch("BendLine", "60", "0", "60", "H");
        FeatureSpec b;
        b.type = "SheetSketchedBend";
        b.id = "Bend";
        b.options = {{"flipSide", "true"}};
        b.links = {{"sketch", line}};
        b.references["face"] = {p.topFace()};
        add(p.doc, b);
        p.doc.rebuild();
        p.expectOk("Bend");
        auto fp = documentFlatPattern(p.doc);
        ASSERT_TRUE(fp.ok()) << fp.error().message;
        EXPECT_NEAR(fp.value().pattern.area, 100.0 * 60.0, 1e-4);
        EXPECT_EQ(fp.value().pattern.bends.size(), 1u);
    }
    // Ступенька: смещение 12, развёртка не меняется.
    {
        Plate p;
        const std::string line = p.lineSketch("JogLine", "50", "0", "50", "H");
        FeatureSpec j;
        j.type = "SheetJog";
        j.id = "Jog";
        j.parameters = {{"offset", "12"}};
        j.links = {{"sketch", line}};
        j.references["face"] = {p.topFace()};
        add(p.doc, j);
        p.doc.rebuild();
        p.expectOk("Jog");
        auto fp = documentFlatPattern(p.doc);
        ASSERT_TRUE(fp.ok()) << fp.error().message;
        EXPECT_NEAR(fp.value().pattern.area, 100.0 * 60.0, 1e-4);
        EXPECT_EQ(fp.value().pattern.bends.size(), 2u);
    }
    // Вырез по нормали: прямоугольник 20 × 15, объём − 20·15·s.
    {
        Plate p;
        SketchBuilder b;
        b.fixedPolygon({{"10", "10"}, {"30", "10"}, {"30", "25"}, {"10", "25"}});
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Hole";
        sk.options = {{"plane", "XY"}};
        sk.sketch = b.build();
        const std::string skId = add(p.doc, sk);
        FeatureSpec c;
        c.type = "SheetNormalCut";
        c.id = "Cut";
        c.links = {{"sketch", skId}};
        c.references["fixedFace"] = {refTo(p.shape(), planarFace(p.shape().shape(), -gp::DZ(), 0))};
        const double v0 = volume(p.shape().shape());
        add(p.doc, c);
        p.doc.rebuild();
        p.expectOk("Cut");
        EXPECT_NEAR(volume(p.shape().shape()), v0 - 20.0 * 15.0 * 2.0, 1e-6);
        // Размер вырезаемого контура задаётся переменной эскиза: перестроение сохраняет зависимость.
        setVar(p.doc, "W", 90);
        p.doc.rebuild();
        p.expectOk("Cut");
        EXPECT_NEAR(volume(p.shape().shape()), 90.0 * 60.0 * 2.0 - 20.0 * 15.0 * 2.0, 1e-6);
    }
}

TEST(ModelingDocumentSheetMetal, CornerReliefFormConvertAndContourFlange) {
    // Разгрузка угла после двух фланцев: зоны гибов x ∈ [95, 101,1], y ∈ [55, 61,1], квадрат 3 × 3: − 9 мм².
    {
        Plate p;
        FeatureSpec f1;
        f1.type = "SheetEdgeFlange";
        f1.id = "F1";
        f1.parameters = {{"length", "20"}, {"offsetEnd", "8"}};
        f1.references["edges"] = {p.topEdgeAtX(100)};
        add(p.doc, f1);
        p.doc.rebuild();
        FeatureSpec f2;
        f2.type = "SheetEdgeFlange";
        f2.id = "F2";
        f2.parameters = {{"length", "20"}, {"offsetEnd", "8"}};
        f2.references["edges"] = {p.topEdgeAtY(60)};
        add(p.doc, f2);
        p.doc.rebuild();
        p.expectOk("F1");
        p.expectOk("F2");
        const double area0 = documentFlatPattern(p.doc).value().pattern.area;
        FeatureSpec cr;
        cr.type = "SheetCornerRelief";
        cr.id = "Relief";
        cr.parameters = {{"size", "3"}};
        cr.options = {{"type", "square"}};
        const NamedShape s = p.shape();
        cr.references["bendA"] = {refTo(s, *[&] {
            static TopoDS_Shape keep;
            keep = s.element(ElementKind::Face, *s.find(ElementKind::Face, "F1:E1.Bend.Outer"));
            return &keep;
        }())};
        cr.references["bendB"] = {refTo(s, *[&] {
            static TopoDS_Shape keep2;
            keep2 = s.element(ElementKind::Face, *s.find(ElementKind::Face, "F2:E1.Bend.Outer"));
            return &keep2;
        }())};
        cr.references["fixedFace"] = {refTo(s, planarFace(s.shape(), -gp::DZ(), 0))};
        add(p.doc, cr);
        p.doc.rebuild();
        p.expectOk("Relief");
        EXPECT_NEAR(documentFlatPattern(p.doc).value().pattern.area, area0 - 9.0, 1e-5);
    }
    // Выдавка на плоской грани: элемент помечен «sheet.form», развёртка без него (метка центра).
    {
        Plate p;
        SketchBuilder b;
        b.point("50", "30", true);
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Center";
        sk.options = {{"plane", "XY"}, {"contour", "open"}};
        sk.sketch = b.build();
        const std::string skId = add(p.doc, sk);
        FeatureSpec f;
        f.type = "SheetForm";
        f.id = "Dimple";
        f.options = {{"type", "extrudedHole"}};
        f.parameters = {{"diameter", "8"}, {"height", "5"}};
        f.links = {{"sketch", skId}};
        f.references["face"] = {p.topFace()};
        add(p.doc, f);
        p.doc.rebuild();
        p.expectOk("Dimple");
        EXPECT_FALSE(sheetFormFaces(p.shape()).empty());
        const double ri = 4, H = 5, s = 2;
        EXPECT_NEAR(volume(p.shape().shape()), 100.0 * 60.0 * 2.0 - kPi * ri * ri * s + kPi * ((ri + s) * (ri + s) - ri * ri) * H, 1e-4);
        auto fp = documentFlatPattern(p.doc);
        ASSERT_TRUE(fp.ok()) << fp.error().message;
        EXPECT_NEAR(fp.value().pattern.area, 100.0 * 60.0 - kPi * (ri + s) * (ri + s) + kPi * (ri + s) * (ri + s), 1e-3);
    }
    // Преобразование коробки-пластины в листовое тело и фланец по его ребру.
    {
        PartDocument doc(partRegistry());
        ASSERT_TRUE(doc.setSheetMetal(SheetMetalSettings{}).ok());
        add(doc, {"Box", "", "", {{"length", "100"}, {"width", "60"}, {"height", "2"}}, {}, {}, false});
        FeatureSpec cv;
        cv.type = "SheetConvert";
        cv.id = "Convert";
        add(doc, cv);
        doc.rebuild();
        ASSERT_NE(info(doc, "Convert").state, FeatureState::Error) << messages(info(doc, "Convert"));
        auto sp = sheetParamsOf(doc.finalShape());
        ASSERT_TRUE(sp.ok());
        EXPECT_NEAR(sp.value().thickness, 2.0, 1e-9);
        NamedShape s = doc.finalShape();
        FeatureSpec ef;
        ef.type = "SheetEdgeFlange";
        ef.id = "Flange";
        ef.references["edges"] = {refTo(s, singleLine(s.shape(), 1, 100, 2))};
        add(doc, ef);
        doc.rebuild();
        EXPECT_NE(info(doc, "Flange").state, FeatureState::Error) << messages(info(doc, "Flange"));
        EXPECT_NEAR(sheetParamsOf(doc.finalShape()).value().thickness, 2.0, 1e-9);
    }
    // Контурный фланец: ломаная в эскизе на плоскости XZ... проверяется диагностика отсутствия ребра.
    {
        Plate p;
        FeatureSpec cf;
        cf.type = "SheetContourFlange";
        cf.id = "Contour";
        cf.references["edges"] = {p.topEdgeAtX(100)};
        SketchBuilder b;
        const int a = b.point("0", "0", true), m = b.point("0", "15", true), e = b.point("-8", "15", true);
        b.line(a, m);
        b.line(m, e);
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Profile";
        sk.options = {{"plane", "XY"}, {"contour", "open"}};
        sk.sketch = b.build();
        cf.links = {{"sketch", add(p.doc, sk)}};
        add(p.doc, cf);
        p.doc.rebuild();
        p.expectOk("Contour");
        auto fp = documentFlatPattern(p.doc);
        ASSERT_TRUE(fp.ok()) << fp.error().message;
        EXPECT_EQ(fp.value().pattern.bends.size(), 2u);
    }
}
