// Справочные размеры из сохранённых измерений модели (docs/drawing/ANNOTATIONS.md, «Справочные
// размеры из измерений модели»; ГОСТ 2.307 — знак «*», ISO 129-1 — скобки). Детали строятся
// документом детали, измерения сохраняются в нём (docs/modeling/PART_DOCUMENT.md), чертёж ставит
// справочный размер по геометрии вида HLR. Эталоны — аналитика: брусок 60 × 40 × 20 (расстояния
// между гранями, длина ребра), цилиндр R = 10 (радиус, диаметр), клин с катетами 40 и 30 (угол
// arctg(30/40)); непроецируемые измерения (площадь, ребро вдоль взгляда, расстояние вдоль
// взгляда, радиус цилиндра сбоку) — ошибка с причиной. Экспорт PDF/DXF/SVG разбирается: текст
// «60*», размерная линия 60 · масштаб; ISO — «(60)»; файл туда и обратно; сборка — расстояние
// между гранями двух вхождений.

#include "test_drawing_document_support.hpp"

#include "../modeling/modeling_document_test_util.hpp"

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <TopExp.hxx>
#include <TopoDS.hxx>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>

using namespace ddtest;
namespace m = bendcore::modeling;
namespace tu = bendcore::modeling::testutil;
namespace asmv = bendcore::assembly_v2;
using bendcore::kernel::ErrorCode;

namespace {

constexpr double kPi = 3.14159265358979323846;

void built(m::PartDocument& doc) {
    const m::RebuildReport r = doc.rebuild();
    ASSERT_TRUE(r.failed.empty()) << r.failed.front();
}

// Брусок 60 (X) × 40 (Y) × 20 (Z) от начала координат.
std::unique_ptr<m::PartDocument> block() {
    auto doc = std::make_unique<m::PartDocument>(m::partRegistry());
    tu::add(*doc, {"Box", "Body", "", {{"length", "60"}, {"width", "40"}, {"height", "20"}}, {}, {}, false});
    built(*doc);
    return doc;
}

// Клин: прямоугольный треугольник (0,0)–(40,0)–(0,30) в плоскости XZ, выдавлен на 20 симметрично.
std::unique_ptr<m::PartDocument> wedge() {
    auto doc = std::make_unique<m::PartDocument>(m::partRegistry());
    m::SketchBuilder b;
    b.fixedPolygon({{"0", "0"}, {"40", "0"}, {"0", "30"}});
    m::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XZ"}};
    sk.sketch = b.build();
    tu::add(*doc, sk);
    m::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.options = {{"extent", "symmetric"}};
    ex.parameters = {{"distance", "20"}};
    ex.links = {{"sketch", "Profile"}};
    tu::add(*doc, ex);
    built(*doc);
    return doc;
}

std::string addMeasure(m::PartDocument& doc, m::MeasurementType type, const TopoDS_Shape& a, const TopoDS_Shape& b = {},
                       const std::string& label = {}) {
    const m::NamedShape s = doc.finalShape();
    EXPECT_FALSE(a.IsNull());
    std::optional<m::TopoReference> rb;
    if (!b.IsNull()) rb = tu::refTo(s, b);
    auto id = doc.addMeasurement(type, tu::refTo(s, a), rb, label);
    EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
    return id.ok() ? id.value() : std::string();
}

// Лист A3 с главным видом F (взгляд вдоль +Y: x — вправо, z — вверх) и видом сверху T.
DrawingDocument frontAndTop(SheetStyle style = SheetStyle::Eskd) {
    DrawingDocument d;
    d.settings().sheetStyle = style;
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    s.views.push_back(f);
    ViewDef t;
    t.id = "T";
    t.kind = ViewKind::Projected;
    t.parent = "F";
    t.side = views::SheetSide::Below;
    s.views.push_back(t);
    d.sheets().push_back(std::move(s));
    return d;
}

const ModelMeasurement& measurementOf(const ModelSnapshot& s, const std::string& id) {
    for (const ModelMeasurement& m : s.measurements)
        if (m.id == id) return m;
    ADD_FAILURE() << "no measurement " << id;
    return s.measurements.front();
}

DrawingDocument::ReferenceDimensionRequest request(const std::string& view, const std::string& measurement,
                                                   bool diameter = false) {
    DrawingDocument::ReferenceDimensionRequest r;
    r.sheet = "S1";
    r.view = view;
    r.measurement = measurement;
    r.diameter = diameter;
    return r;
}

const DimensionItem* itemOf(const DrawingDocument& d, const std::string& id) {
    for (const DimensionItem& i : d.sheets()[0].dimensions)
        if (i.id == id) return &i;
    return nullptr;
}

}  // namespace

TEST(ReferenceDimensions, BlockDistancesAndLength) {
    auto part = block();
    const TopoDS_Shape shape = part->finalShape().shape();
    const std::string width = addMeasure(*part, m::MeasurementType::Distance, tu::planarFace(shape, gp::DX().Reversed(), 0),
                                         tu::planarFace(shape, gp::DX(), 60), "Ширина");
    const std::string height = addMeasure(*part, m::MeasurementType::Distance, tu::planarFace(shape, gp::DZ().Reversed(), 0),
                                          tu::planarFace(shape, gp::DZ(), 20));
    const std::string depth = addMeasure(*part, m::MeasurementType::Distance, tu::planarFace(shape, gp::DY().Reversed(), 0),
                                         tu::planarFace(shape, gp::DY(), 40));
    // Ребро вдоль Y (x = 60, z = 20) и вдоль X (y = 0, z = 20); площадь верхней грани.
    const std::string alongY = addMeasure(*part, m::MeasurementType::Length, tu::singleLine(shape, 1, 60, 20));
    const std::string alongX = addMeasure(*part, m::MeasurementType::Length, tu::singleLine(shape, 0, 0, 20));
    const std::string area = addMeasure(*part, m::MeasurementType::Area, tu::planarFace(shape, gp::DZ(), 20));

    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    ASSERT_EQ(snap.value().measurements.size(), 6u);
    EXPECT_NEAR(measurementOf(snap.value(), width).value, 60.0, 1e-9);
    EXPECT_EQ(measurementOf(snap.value(), width).label, "Ширина");
    EXPECT_EQ(measurementOf(snap.value(), width).elements.size(), 2u);

    DrawingDocument d = frontAndTop();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    // Без обновления — ошибка документа.
    {
        DrawingDocument fresh = frontAndTop();
        auto r = fresh.addReferenceDimension(snap.value(), request("F", width));
        ASSERT_FALSE(r.ok());
        EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
    }

    auto w = d.addReferenceDimension(snap.value(), request("F", width));
    ASSERT_TRUE(w.ok()) << w.error().message;
    auto h = d.addReferenceDimension(snap.value(), request("F", height));
    ASSERT_TRUE(h.ok()) << h.error().message;
    auto lx = d.addReferenceDimension(snap.value(), request("F", alongX));
    ASSERT_TRUE(lx.ok()) << lx.error().message;
    auto dt = d.addReferenceDimension(snap.value(), request("T", depth));  // на виде сверху Y — по вертикали листа
    ASSERT_TRUE(dt.ok()) << dt.error().message;
    auto ly = d.addReferenceDimension(snap.value(), request("T", alongY));
    ASSERT_TRUE(ly.ok()) << ly.error().message;

    // Непроецируемые: расстояние вдоль взгляда, ребро, видимое точкой, площадь — ошибка с причиной.
    auto e1 = d.addReferenceDimension(snap.value(), request("F", depth));
    ASSERT_FALSE(e1.ok());
    EXPECT_EQ(e1.error().code, ErrorCode::Unsupported);
    EXPECT_NE(e1.error().message.find("not parallel to the view plane"), std::string::npos) << e1.error().message;
    auto e2 = d.addReferenceDimension(snap.value(), request("F", alongY));
    ASSERT_FALSE(e2.ok());
    EXPECT_EQ(e2.error().code, ErrorCode::Unsupported);
    EXPECT_NE(e2.error().message.find("perpendicular to the view plane"), std::string::npos) << e2.error().message;
    auto e3 = d.addReferenceDimension(snap.value(), request("F", area));
    ASSERT_FALSE(e3.ok());
    EXPECT_EQ(e3.error().code, ErrorCode::Unsupported);
    EXPECT_NE(e3.error().message.find("an area is not a dimension"), std::string::npos) << e3.error().message;
    // Размер с занятым ID и несуществующее измерение.
    auto dup = request("F", width);
    dup.id = w.value();
    EXPECT_EQ(d.addReferenceDimension(snap.value(), dup).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(d.addReferenceDimension(snap.value(), request("F", "Measure999")).error().code, ErrorCode::InvalidInput);
    ASSERT_EQ(d.sheets()[0].dimensions.size(), 5u);  // отказы ничего не добавили

    const DimensionItem* wi = itemOf(d, w.value());
    ASSERT_NE(wi, nullptr);
    EXPECT_TRUE(wi->def.reference);
    EXPECT_EQ(wi->measurement, width);
    EXPECT_EQ(wi->def.type, annotations::DimensionType::Horizontal);
    EXPECT_EQ(itemOf(d, h.value())->def.type, annotations::DimensionType::Vertical);
    EXPECT_EQ(itemOf(d, dt.value())->def.type, annotations::DimensionType::Vertical);
    // ЕСКД: пункт технических требований (ГОСТ 2.307) добавлен один раз.
    ASSERT_EQ(d.sheets()[0].technicalRequirements.size(), 1u);
    EXPECT_EQ(d.sheets()[0].technicalRequirements[0], "* Размеры для справок.");

    auto rep = d.update(snap.value(), cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_TRUE(rep.value().dangling.empty()) << rep.value().dangling.front();
    struct Want {
        std::string id;
        double value;
        bool horizontal;
    };
    const std::vector<Want> wants{{w.value(), 60, true}, {h.value(), 20, false}, {lx.value(), 60, true},
                                  {dt.value(), 40, false}, {ly.value(), 40, false}};
    for (const Want& want : wants) {
        const annotations::DimensionResult* r = dimensionResult(d, "S1", want.id);
        ASSERT_NE(r, nullptr) << want.id;
        ASSERT_EQ(r->state, annotations::DimensionState::Ok) << want.id << ": " << r->reason;
        EXPECT_NEAR(r->value, want.value, 1e-9) << want.id;
        EXPECT_EQ(r->text, annotations::formatNumber(want.value) + "*") << want.id;
    }

    // Экспорт: текст «60*» в DXF, PDF и SVG, размерная линия 60 · масштаб листа.
    const TrueTypeFont* font = dv2test::systemFont();
    const std::string dir = dv2test::outPath("reference_dims_block");
    ExportKitOptions ko;
    ko.directory = dir;
    ko.baseName = "block";
    ko.font = font;
    auto kit = exportKit(d, nullptr, ko);
    ASSERT_TRUE(kit.ok()) << kit.error().message;
    const double scale = d.computedSheets()[0].scale.value();
    const DxfContent dxf = readDxf(dir + "/block_S1.dxf");
    EXPECT_TRUE(hasText(dxf, "60*"));
    EXPECT_TRUE(hasText(dxf, "20*"));
    EXPECT_TRUE(hasText(dxf, "40*"));
    EXPECT_TRUE(hasText(dxf, "* Размеры для справок.") || hasText(dxf, "1. * Размеры для справок."));
    EXPECT_TRUE(hasDimLine(dxf, 60 * scale, true)) << "no DIM line of " << 60 * scale;
    EXPECT_TRUE(hasDimLine(dxf, 20 * scale, false)) << "no DIM line of " << 20 * scale;
    if (std::string err = ezdxfCheck(dir + "/block_S1.dxf", "60*"); !err.empty()) ADD_FAILURE() << err;
    const std::string svg = dv2test::readFile(dir + "/block_S1.svg");
    EXPECT_NE(svg.find("data-text=\"60*\""), std::string::npos);
    const dv2test::PdfFile pdf = dv2test::parsePdf(dv2test::readFile(dir + "/block.pdf"));
    EXPECT_FALSE(pdf.objects.empty());
#ifdef BENDCORE_PDFTOTEXT
    {
        int code = 0;
        const std::string t = dv2test::runCommand(std::string(BENDCORE_PDFTOTEXT) + " '" + dir + "/block.pdf' -", &code);
        EXPECT_EQ(code, 0);
        EXPECT_NE(t.find("60*"), std::string::npos) << t;
        EXPECT_NE(t.find("Размеры для справок"), std::string::npos);
    }
#endif

    // Файл туда и обратно: признак и ID измерения сохраняются, значения те же.
    auto json = d.toJson();
    ASSERT_TRUE(json.ok());
    const nlohmann::json saved = nlohmann::json::parse(json.value());
    EXPECT_EQ(saved["sheets"][0]["dimensions"][0]["reference"], true);
    EXPECT_EQ(saved["sheets"][0]["dimensions"][0]["measurement"], width);
    auto loaded = DrawingDocument::fromJson(json.value());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().toJson().value(), json.value());
    ASSERT_TRUE(loaded.value().update(snap.value(), cache).ok());
    EXPECT_EQ(dimensionResult(loaded.value(), "S1", w.value())->text, "60*");
}

TEST(ReferenceDimensions, OldFileAndToleranceRefusal) {
    // Файл без полей справочного размера читается обычным размером; допуск у справочного — ошибка.
    auto block = snapshotPart(*[] {
        auto p = std::make_unique<m::PartDocument>(m::partRegistry());
        tu::add(*p, {"Box", "Body", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
        EXPECT_TRUE(p->rebuild().failed.empty());
        return p;
    }(), {});
    ASSERT_TRUE(block.ok());
    DrawingDocument d = frontAndTop();
    DimensionItem di = dimension("D1", "F", annotations::DimensionType::Horizontal,
                                 {anchorOn(block.value(), m::ElementKind::Vertex, 0, annotations::AnchorKind::Point),
                                  anchorOn(block.value(), m::ElementKind::Vertex, 1, annotations::AnchorKind::Point)});
    d.sheets()[0].dimensions.push_back(di);
    const std::string text = d.toJson().value();
    nlohmann::json j = nlohmann::json::parse(text);
    nlohmann::json& jd = j["sheets"][0]["dimensions"][0];
    EXPECT_FALSE(jd.contains("reference"));
    EXPECT_FALSE(jd.contains("measurement"));
    auto plain = DrawingDocument::fromJson(text);
    ASSERT_TRUE(plain.ok()) << plain.error().message;
    EXPECT_FALSE(plain.value().sheets()[0].dimensions[0].def.reference);
    EXPECT_TRUE(plain.value().sheets()[0].dimensions[0].measurement.empty());
    jd["reference"] = true;
    jd["tolerance"] = "h14";
    auto refused = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("reference dimension has no tolerance"), std::string::npos) << refused.error().message;
    jd["tolerance"] = nullptr;
    jd["supplementary"] = true;  // дополнительный угол — только у углового размера
    EXPECT_FALSE(DrawingDocument::fromJson(j.dump()).ok());
    // Справочный размер с допуском при вычислении — InvalidInput (ГОСТ 2.307: без отклонений).
    annotations::DimensionDef def = di.def;
    def.reference = true;
    def.tolerance = annotations::parseToleranceClass("h14").value();
    auto binding = annotations::ModelBinding::fromNamedShape(*block.value().named);
    ASSERT_TRUE(binding.ok());
    views::SheetView sv;
    auto ev = annotations::evaluateDimension(def, binding.value(), sv);
    ASSERT_FALSE(ev.ok());
    EXPECT_EQ(ev.error().code, ErrorCode::InvalidInput);
}

TEST(ReferenceDimensions, CylinderRadiusAndDiameter) {
    auto part = makeRod(10, 50);  // вал R = 10 вдоль Z, z = 0…50
    const TopoDS_Shape shape = part->finalShape().shape();
    TopoDS_Shape side, rim;
    for (TopExp_Explorer e(shape, TopAbs_FACE); e.More(); e.Next())
        if (BRepAdaptor_Surface(TopoDS::Face(e.Current()), false).GetType() == GeomAbs_Cylinder) side = e.Current();
    for (TopExp_Explorer e(shape, TopAbs_EDGE); e.More(); e.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(e.Current()));
        if (c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().Z() - 50) < 1e-9) rim = e.Current();
    }
    const std::string rFace = addMeasure(*part, m::MeasurementType::Radius, side);
    const std::string rEdge = addMeasure(*part, m::MeasurementType::Radius, rim);
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    EXPECT_NEAR(measurementOf(snap.value(), rFace).diameter, 20.0, 1e-9);

    DrawingDocument d = frontAndTop();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    // Сбоку (главный вид): радиус цилиндра не ставится, диаметр — между очерковыми линиями.
    auto side1 = d.addReferenceDimension(snap.value(), request("F", rFace));
    ASSERT_FALSE(side1.ok());
    EXPECT_EQ(side1.error().code, ErrorCode::Unsupported);
    EXPECT_NE(side1.error().message.find("use a diameter"), std::string::npos) << side1.error().message;
    auto dia = d.addReferenceDimension(snap.value(), request("F", rFace, true));
    ASSERT_TRUE(dia.ok()) << dia.error().message;
    // Окружность торца на главном виде видна отрезком — не в натуральную величину.
    auto edgeOn = d.addReferenceDimension(snap.value(), request("F", rEdge));
    ASSERT_FALSE(edgeOn.ok());
    EXPECT_EQ(edgeOn.error().code, ErrorCode::Unsupported);
    EXPECT_NE(edgeOn.error().message.find("true shape"), std::string::npos) << edgeOn.error().message;
    // Вид сверху: окружность в натуральную величину.
    auto rTop = d.addReferenceDimension(snap.value(), request("T", rEdge));
    ASSERT_TRUE(rTop.ok()) << rTop.error().message;
    auto dTop = d.addReferenceDimension(snap.value(), request("T", rFace, true));
    ASSERT_TRUE(dTop.ok()) << dTop.error().message;
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    const auto* r1 = dimensionResult(d, "S1", dia.value());
    ASSERT_EQ(r1->state, annotations::DimensionState::Ok) << r1->reason;
    EXPECT_NEAR(r1->value, 20.0, 1e-9);
    EXPECT_EQ(r1->text, "⌀20*");
    const auto* r2 = dimensionResult(d, "S1", rTop.value());
    EXPECT_NEAR(r2->value, 10.0, 1e-9);
    EXPECT_EQ(r2->text, "R10*");
    EXPECT_EQ(dimensionResult(d, "S1", dTop.value())->text, "⌀20*");
    // Окружность радиуса 10 на листе: стрелка радиуса на расстоянии 10 · масштаб от центра.
    const double scale = d.computedSheets()[0].scale.value();
    const auto& g = r2->geometry;
    ASSERT_FALSE(g.dimensionLines.empty());
    const ComputedView& top = d.computedSheets()[0].views[1];
    const Point2 c = top.sheetView.toSheet(top.sheetView.view.frame.project({0, 0, 0}));
    double far = 0;
    for (const LineSeg& l : g.dimensionLines)
        for (Point2 p : {l.a, l.b}) far = std::max(far, std::hypot(p.x - c.x, p.y - c.y));
    EXPECT_GE(far, 10 * scale - 1e-6);
}

TEST(ReferenceDimensions, WedgeAngleFromFacesAndEdges) {
    auto part = wedge();
    const TopoDS_Shape shape = part->finalShape().shape();
    // Наклонная грань: нормаль (3, 0, 4)/5, проходит через (40, 0, 0): n · p = 24.
    const TopoDS_Shape slope = tu::planarFace(shape, gp_Dir(3, 0, 4), 24);
    const TopoDS_Shape bottom = tu::planarFace(shape, gp::DZ().Reversed(), 0);
    ASSERT_FALSE(slope.IsNull());
    const std::string faces = addMeasure(*part, m::MeasurementType::Angle, bottom, slope);
    // Рёбра переднего торца (y < 0) с общей вершиной (40, y, 0): угол клина.
    TopoDS_Shape eBottom, eSlope;
    for (TopExp_Explorer e(shape, TopAbs_EDGE); e.More(); e.Next()) {
        const TopoDS_Edge& ed = TopoDS::Edge(e.Current());
        const gp_Pnt p0 = BRep_Tool::Pnt(TopExp::FirstVertex(ed)), p1 = BRep_Tool::Pnt(TopExp::LastVertex(ed));
        if (p0.Y() > -1e-9 || std::abs(p0.Y() - p1.Y()) > 1e-9) continue;
        const bool hasCorner = std::abs(p0.X() - 40) < 1e-9 || std::abs(p1.X() - 40) < 1e-9;
        if (!hasCorner) continue;
        if (std::abs(p0.Z()) < 1e-9 && std::abs(p1.Z()) < 1e-9) eBottom = ed;
        else eSlope = ed;
    }
    ASSERT_FALSE(eBottom.IsNull());
    ASSERT_FALSE(eSlope.IsNull());
    const std::string edges = addMeasure(*part, m::MeasurementType::Angle, eBottom, eSlope);
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    const double alpha = std::atan2(30.0, 40.0) * 180.0 / kPi;  // 36,8699°
    // Угол граней — между внешними нормалями: 180° − α; угол рёбер — угол клина α.
    EXPECT_NEAR(measurementOf(snap.value(), faces).value, 180.0 - alpha, 1e-9);
    EXPECT_NEAR(measurementOf(snap.value(), edges).value, alpha, 1e-9);

    DrawingDocument d = frontAndTop();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    auto af = d.addReferenceDimension(snap.value(), request("F", faces));
    ASSERT_TRUE(af.ok()) << af.error().message;
    auto ae = d.addReferenceDimension(snap.value(), request("F", edges));
    ASSERT_TRUE(ae.ok()) << ae.error().message;
    EXPECT_TRUE(itemOf(d, af.value())->def.supplementary);
    EXPECT_FALSE(itemOf(d, ae.value())->def.supplementary);
    // Вид сверху: наклонная грань не перпендикулярна плоскости вида — угол искажён.
    auto distorted = d.addReferenceDimension(snap.value(), request("T", faces));
    ASSERT_FALSE(distorted.ok());
    EXPECT_EQ(distorted.error().code, ErrorCode::Unsupported);
    EXPECT_NE(distorted.error().message.find("not perpendicular to the view plane"), std::string::npos)
        << distorted.error().message;
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    const auto* rf = dimensionResult(d, "S1", af.value());
    ASSERT_EQ(rf->state, annotations::DimensionState::Ok) << rf->reason;
    EXPECT_NEAR(rf->value, 180.0 - alpha, 1e-6);
    EXPECT_EQ(rf->text, annotations::formatAngle(180.0 - alpha) + "*");  // «143°8′*»
    const auto* re = dimensionResult(d, "S1", ae.value());
    EXPECT_NEAR(re->value, alpha, 1e-6);
    EXPECT_EQ(re->text, annotations::formatAngle(alpha) + "*");  // «36°52′*»
    ASSERT_EQ(rf->geometry.dimensionArcs.size(), 1u);
    // Дуга дополнительного угла охватывает 180° − α.
    const Arc& arc = rf->geometry.dimensionArcs[0];
    const double sweep = std::fmod(arc.endDeg - arc.startDeg + 720.0, 360.0);
    EXPECT_NEAR(sweep, 180.0 - alpha, 1e-6);
}

TEST(ReferenceDimensions, IsoParenthesesAndAssemblyDistance) {
    // Сборка: два бруска 60 × 40 × 20, второй сдвинут на 100 по X; зазор между гранями 40.
    auto plate = block();
    auto doc = std::make_shared<asmv::AssemblyDocument>("Зазор");
    ASSERT_TRUE(doc->setProperties(doc->root(), {"ЗЗ.01.000", "Зазор", "", std::nullopt}).ok());
    const auto def = doc->addPart("Брусок", asmv::partDataFromDocument(*plate).value(), {"ЗЗ.01.001", "Брусок", "", std::nullopt}).value();
    const auto a = doc->addOccurrence(def, asmv::Transform::identity(), "A").value();
    const auto b = doc->addOccurrence(def, asmv::Transform::fromTranslation(asmv::Vec3(100, 0, 0)), "B").value();
    const TopoDS_Shape& ds = doc->definition(def).shape;
    auto topo = bendcore::kernel::TopologyIndex::build(bendcore::kernel::Shape(ds));
    ASSERT_TRUE(topo.ok());
    const auto fa = topo.value().faceIndex(tu::planarFace(ds, gp::DX(), 60));
    const auto fb = topo.value().faceIndex(tu::planarFace(ds, gp::DX().Reversed(), 0));
    ASSERT_TRUE(fa && fb);
    auto mid = doc->addMeasurement(m::MeasurementType::Distance, {{a}, asmv::ElementRef::face(*fa), asmv::EntityUse::Auto},
                                   asmv::GeometryRef{{b}, asmv::ElementRef::face(*fb), asmv::EntityUse::Auto}, "Зазор");
    ASSERT_TRUE(mid.ok()) << mid.error().message;
    auto snap = snapshotAssembly(doc);
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    ASSERT_EQ(snap.value().measurements.size(), 1u);
    EXPECT_NEAR(snap.value().measurements[0].value, 40.0, 1e-9);
    ASSERT_EQ(snap.value().measurements[0].elements.size(), 2u) << snap.value().measurements[0].unresolved;

    DrawingDocument d = frontAndTop(SheetStyle::Iso7200);
    d.model().kind = ModelKind::Assembly;
    views::ViewCache cache(8, 0);
    {
        auto up = d.update(snap.value(), cache);
        ASSERT_TRUE(up.ok()) << up.error().message;
    }
    auto r = d.addReferenceDimension(snap.value(), request("F", mid.value()));
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(d.sheets()[0].technicalRequirements.empty());  // ISO: скобки, без пункта требований
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    const auto* res = dimensionResult(d, "S1", r.value());
    ASSERT_EQ(res->state, annotations::DimensionState::Ok) << res->reason;
    EXPECT_NEAR(res->value, 40.0, 1e-9);
    EXPECT_EQ(res->text, "(40)");
    // Горизонтальная размерная линия: выносные линии на x = 60 и x = 100 модели (в масштабе листа).
    const ComputedView& f = d.computedSheets()[0].views[0];
    const double x60 = f.sheetView.toSheet(f.sheetView.view.frame.project({60, 0, 0})).x;
    const double x100 = f.sheetView.toSheet(f.sheetView.view.frame.project({100, 0, 0})).x;
    ASSERT_EQ(res->geometry.extensionLines.size(), 2u);
    std::vector<double> xs{res->geometry.extensionLines[0].a.x, res->geometry.extensionLines[1].a.x};
    std::sort(xs.begin(), xs.end());
    EXPECT_NEAR(xs[0], std::min(x60, x100), 1e-9);
    EXPECT_NEAR(xs[1], std::max(x60, x100), 1e-9);

    const std::string dir = dv2test::outPath("reference_dims_iso");
    ExportKitOptions ko;
    ko.directory = dir;
    ko.baseName = "gap";
    ko.font = dv2test::systemFont();
    ASSERT_TRUE(exportKit(d, nullptr, ko).ok());
    EXPECT_TRUE(hasText(readDxf(dir + "/gap_S1.dxf"), "(40)"));
    EXPECT_NE(dv2test::readFile(dir + "/gap_S1.svg").find("data-text=\"(40)\""), std::string::npos);

    // Удалённый компонент: измерение висячее — справочный размер не ставится.
    ASSERT_TRUE(doc->removeOccurrence(b).ok());
    auto snap2 = snapshotAssembly(doc);
    ASSERT_TRUE(snap2.ok());
    ASSERT_TRUE(snap2.value().measurements[0].dangling);
    auto refused = d.addReferenceDimension(snap2.value(), request("F", mid.value()));
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("dangling"), std::string::npos) << refused.error().message;
}
