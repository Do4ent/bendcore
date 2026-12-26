// Размеры уровня 2 (формат чертежа v5): фаска, длина дуги, расстояние между окружностями,
// координатные размеры и таблица координат, конусность, уклон, половинный размер, вынос стрелок и
// числа, знаки сферы/квадрата/толщины/глубины, упрощённое обозначение отверстий, общие допуски.
// Эталоны — размеры построения моделей, записанные в тесте (катеты фасок, радиусы и углы дуг, диаметры и
// длина конуса, координаты центров), а не результат измерения тем же кодом. Вывод разбирается по файлам:
// DXF — сущности и координаты, PDF — операторы потока и текст, SVG — элементы line и data-text.

#include "test_annotations_support.hpp"
#include "test_support.hpp"

#include <bendcore/drawing_v2/annotations.hpp>
#include <bendcore/drawing_v2/coordinate_table.hpp>
#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/general_tolerances.hpp>
#include <bendcore/drawing_v2/holes.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <sstream>
#include <stdexcept>

using namespace annot_test;

namespace {

constexpr double kPi = std::numbers::pi;

SheetView sheetView(const ModelBinding& m, const ViewFrame& f, double scale = 2.0, Point2 anchorPt = {100, 100}) {
    auto v = projectShape(m.shape(), f);
    if (!v) throw std::runtime_error(v.error().message);
    return SheetView{v.value(), scale, anchorPt};
}

ViewFrame frontFrame() { return defaultFrontFrame(); }
ViewFrame topFrame() { return standardFrame(defaultFrontFrame(), StandardView::Top); }
ViewFrame rightFrame() { return standardFrame(defaultFrontFrame(), StandardView::Right); }

ModelBinding plain(const TopoDS_Shape& s) {
    auto m = ModelBinding::fromShape(bendcore::kernel::Shape(s));
    if (!m) throw std::runtime_error(m.error().message);
    return m.value();
}

std::optional<std::uint32_t> faceOfType(const ModelBinding& m, GeomAbs_SurfaceType t) {
    const auto& faces = m.topology().faces();
    for (std::uint32_t i = 0; i < faces.size(); ++i) {
        if (BRepAdaptor_Surface(faces[i].face, false).GetType() == t) return i;
    }
    return std::nullopt;
}

DimensionResult eval(const DimensionDef& d, const ModelBinding& m, const SheetView& sv) {
    auto r = evaluateDimension(d, m, sv);
    if (!r) throw std::runtime_error(r.error().message);
    return r.value();
}

bool hasLabel(const DimensionResult& r, const std::string& s) {
    for (const auto& l : r.geometry.labels)
        if (l.text == s) return true;
    return false;
}

// Призма вдоль +x от многоугольника в плоскости x = 0 (точки — (y, z)).
TopoDS_Shape prismX(const std::vector<std::pair<double, double>>& yz, double length) {
    BRepBuilderAPI_MakePolygon poly;
    for (auto [y, z] : yz) poly.Add(gp_Pnt(0, y, z));
    poly.Close();
    return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(poly.Wire()).Face(), gp_Vec(length, 0, 0)).Shape();
}

// Фаска на призме: профиль 20 × 10, фаска от (y = 0, z = zc) до (y = yc, z = 10), длина по x — 40.
struct ChamferPart {
    ModelBinding m;
    std::uint32_t chamferEdge = 0, sideEdge = 0;
    ChamferPart(double yc, double zc)
        : m(plain(prismX({{0, 0}, {20, 0}, {20, 10}, {yc, 10}, {0, zc}}, 40))) {
        // Видимый торец — со стороны наблюдателя вида справа (toward вдоль +x — торец x = 40, иначе x = 0).
        const double x = rightFrame().toward.x > 0 ? 40.0 : 0.0;
        const auto c = lineEdge(m, {x, 0, zc}, {x, yc, 10});
        const auto s = lineEdge(m, {x, 0, 0}, {x, 0, zc});
        if (!c || !s) throw std::runtime_error("chamfer edges not found");
        chamferEdge = *c;
        sideEdge = *s;
    }
    DimensionDef def() const {
        DimensionDef d;
        d.type = DimensionType::Chamfer;
        d.anchors = {anchor(m, RefKind::Edge, chamferEdge, AnchorKind::Start), anchor(m, RefKind::Edge, sideEdge, AnchorKind::Start)};
        return d;
    }
};

// Вал R = 10, высота 40 по оси z с фаской 2 × 45° сверху, телом вращения.
ModelBinding chamferedShaft() {
    BRepBuilderAPI_MakePolygon poly;
    for (auto [x, z] : std::vector<std::pair<double, double>>{{0, 0}, {10, 0}, {10, 38}, {8, 40}, {0, 40}}) poly.Add(gp_Pnt(x, 0, z));
    poly.Close();
    return plain(BRepPrimAPI_MakeRevol(BRepBuilderAPI_MakeFace(poly.Wire()).Face(), gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1))).Shape());
}

// Клин: треугольник (0,0), (100,0), (100,10) в плоскости y = 0, толщина 20 вдоль y.
ModelBinding wedge() {
    BRepBuilderAPI_MakePolygon poly;
    for (auto [x, z] : std::vector<std::pair<double, double>>{{0, 0}, {100, 0}, {100, 10}}) poly.Add(gp_Pnt(x, 0, z));
    poly.Close();
    return plain(BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(poly.Wire()).Face(), gp_Vec(0, 20, 0)).Shape());
}

ModelBinding cone(double r1, double r2, double h) {
    return plain(BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), r1, r2, h).Shape());
}

// Плита 60 × 40 × 10 с отверстиями ⌀10 в (15, 20) и ⌀6 в (45, 20) — сквозными.
ModelBinding twoHoles(double d1 = 10, double d2 = 6) {
    TopoDS_Shape box = BRepPrimAPI_MakeBox(60, 40, 10).Shape();
    const TopoDS_Shape h1 = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(15, 20, -1), gp_Dir(0, 0, 1)), d1 / 2, 12).Shape();
    const TopoDS_Shape h2 = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(45, 20, -1), gp_Dir(0, 0, 1)), d2 / 2, 12).Shape();
    return plain(BRepAlgoAPI_Cut(BRepAlgoAPI_Cut(box, h1).Shape(), h2).Shape());
}

// Сектор цилиндра R = 20, высота 5, угол sweep.
ModelBinding sector(double sweepRad) {
    return plain(BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 20, 5, sweepRad).Shape());
}

}  // namespace

// --- Фаска ---

TEST(DimensionsLevel2, ChamferEdgesGiveLegAndAngleFromConstruction) {
    // Фаска 3 × 45°: катет вдоль бокового ребра — 3 по построению (точки (0,0,7)–(0,3,10)).
    ChamferPart p(3, 7);
    const SheetView sv = sheetView(p.m, rightFrame());
    const DimensionResult r = eval(p.def(), p.m, sv);
    ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
    EXPECT_NEAR(r.value, 3.0, 1e-9);
    EXPECT_EQ(r.text, "3×45°");
    EXPECT_TRUE(hasLabel(r, "3×45°"));
    // Остриё стрелки — в середине ребра фаски: проекция середины (0, 1.5, 8.5) на лист.
    ASSERT_EQ(r.geometry.arrows.size(), 1u);
    const Point2 mid = sv.toSheet(sv.view.frame.project({0, 1.5, 8.5}));
    EXPECT_NEAR(r.geometry.arrows[0].points[0].x, mid.x, 1e-9);
    EXPECT_NEAR(r.geometry.arrows[0].points[0].y, mid.y, 1e-9);
    // Выноска: линия под leaderAngleDeg (45°) длиной offset (10 мм), затем полка.
    ASSERT_EQ(r.geometry.dimensionLines.size(), 2u);
    const LineSeg leader = r.geometry.dimensionLines[0];
    EXPECT_NEAR(std::hypot(leader.b.x - leader.a.x, leader.b.y - leader.a.y), 10.0, 1e-9);
}

TEST(DimensionsLevel2, ChamferWithAngleOtherThan45) {
    // Катет вдоль ребра 5 (z от 0 до 5), поперёк 2: α = atan(2/5) = 21,8014° = 21°48′.
    ChamferPart p(2, 5);
    const DimensionResult r = eval(p.def(), p.m, sheetView(p.m, rightFrame()));
    ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
    EXPECT_NEAR(r.value, 5.0, 1e-9);
    EXPECT_EQ(r.text, "5×21°48′");
}

TEST(DimensionsLevel2, ChamferOnShaftByConeAndCylinderFaces) {
    const ModelBinding m = chamferedShaft();
    const auto cn = faceOfType(m, GeomAbs_Cone), cy = faceOfType(m, GeomAbs_Cylinder);
    ASSERT_TRUE(cn && cy);
    DimensionDef d;
    d.type = DimensionType::Chamfer;
    d.anchors = {anchor(m, RefKind::Face, *cn, AnchorKind::Center), anchor(m, RefKind::Face, *cy, AnchorKind::Center)};
    const DimensionResult r = eval(d, m, sheetView(m, frontFrame()));
    ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
    EXPECT_NEAR(r.value, 2.0, 1e-9);
    EXPECT_EQ(r.text, "2×45°");
}

TEST(DimensionsLevel2, ChamferRejectsToleranceAndParallelLines) {
    ChamferPart p(3, 7);
    DimensionDef d = p.def();
    d.tolerance = parseToleranceClass("H7").value();
    EXPECT_FALSE(evaluateDimension(d, p.m, sheetView(p.m, rightFrame())).ok());
    // Ребро фаски с самим собой — параллельные прямые: висячий размер с причиной.
    d = p.def();
    d.anchors[1] = d.anchors[0];
    auto r = evaluateDimension(d, p.m, sheetView(p.m, rightFrame()));
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().state, DimensionState::Dangling);
    EXPECT_NE(r.value().reason.find("parallel"), std::string::npos) << r.value().reason;
}

TEST(DimensionsLevel2, ChamferMoveSetsLeaderToTarget) {
    ChamferPart p(3, 7);
    const SheetView sv = sheetView(p.m, rightFrame());
    const DimensionDef d = p.def();
    const DimensionResult r0 = eval(d, p.m, sv);
    const Point2 tip = r0.geometry.arrows[0].points[0];
    const Point2 target{tip.x - 12, tip.y + 9};  // 15 мм по направлению 143,13°
    auto moved = moveDimensionTo(d, p.m, sv, target);
    ASSERT_TRUE(moved.ok()) << moved.error().message;
    EXPECT_NEAR(moved.value().offset, 15.0, 1e-9);
    EXPECT_NEAR(moved.value().leaderAngleDeg, std::atan2(9.0, -12.0) * 180.0 / kPi, 1e-9);
    const DimensionResult r1 = eval(moved.value(), p.m, sv);
    EXPECT_NEAR(r1.geometry.dimensionLines[0].b.x, target.x, 1e-9);
    EXPECT_NEAR(r1.geometry.dimensionLines[0].b.y, target.y, 1e-9);
}

// --- Конусность и уклон ---

TEST(DimensionsLevel2, TaperIsDiameterDifferenceOverLength) {
    // Конус ⌀20 → ⌀10 длиной 40: K = (D − d)/L = 10/40 = 1:4. Острие знака — к вершине (вверх).
    const ModelBinding m = cone(10, 5, 40);
    const auto f = faceOfType(m, GeomAbs_Cone);
    ASSERT_TRUE(f);
    DimensionDef d;
    d.type = DimensionType::Taper;
    d.anchors = {anchor(m, RefKind::Face, *f, AnchorKind::Center)};
    const DimensionResult r = eval(d, m, sheetView(m, frontFrame()));
    ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
    EXPECT_NEAR(r.value, (20.0 - 10.0) / 40.0, 1e-12);
    EXPECT_EQ(r.text, "▷1:4");
    ASSERT_EQ(r.geometry.arrows.size(), 1u);
    // Конус ⌀24 → ⌀20 длиной 40: 1:10.
    const ModelBinding m2 = cone(12, 10, 40);
    d.anchors = {anchor(m2, RefKind::Face, *faceOfType(m2, GeomAbs_Cone), AnchorKind::Center)};
    const DimensionResult r2 = eval(d, m2, sheetView(m2, frontFrame()));
    EXPECT_NEAR(r2.value, 4.0 / 40.0, 1e-12);
    EXPECT_EQ(r2.text, "▷1:10");
}

TEST(DimensionsLevel2, TaperPointsToApexAndRejectsNonCone) {
    // Конус с узким концом внизу: в системе вида острие вниз — знак ◁ (по ближайшей оси листа — y вниз → ◁).
    BRepBuilderAPI_MakePolygon poly;
    for (auto [x, z] : std::vector<std::pair<double, double>>{{0, 0}, {5, 0}, {10, 40}, {0, 40}}) poly.Add(gp_Pnt(x, 0, z));
    poly.Close();
    const ModelBinding m = plain(BRepPrimAPI_MakeRevol(BRepBuilderAPI_MakeFace(poly.Wire()).Face(), gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1))).Shape());
    DimensionDef d;
    d.type = DimensionType::Taper;
    d.anchors = {anchor(m, RefKind::Face, *faceOfType(m, GeomAbs_Cone), AnchorKind::Center)};
    const DimensionResult r = eval(d, m, sheetView(m, frontFrame()));
    ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
    EXPECT_NEAR(r.value, 10.0 / 40.0, 1e-12);
    EXPECT_EQ(r.text, "◁1:4");
    // Грань, не являющаяся конусом, — висячий размер; ссылка не на грань — ошибка определения.
    const ModelBinding blk = plain(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    d.anchors = {anchor(blk, RefKind::Face, 0, AnchorKind::Center)};
    auto bad = evaluateDimension(d, blk, sheetView(blk, frontFrame()));
    ASSERT_TRUE(bad.ok());
    EXPECT_EQ(bad.value().state, DimensionState::Dangling);
    d.anchors = {anchor(blk, RefKind::Edge, 0, AnchorKind::Start)};
    EXPECT_FALSE(evaluateDimension(d, blk, sheetView(blk, frontFrame())).ok());
}

TEST(DimensionsLevel2, SlopeIsTangentOfAngle) {
    // Гипотенуза от (0,0) до (100,10) к основанию: i = tg α = 10/100 = 1:10.
    const ModelBinding m = wedge();
    const auto hyp = lineEdge(m, {0, 0, 0}, {100, 0, 10});
    const auto base = lineEdge(m, {0, 0, 0}, {100, 0, 0});
    ASSERT_TRUE(hyp && base);
    DimensionDef d;
    d.type = DimensionType::Slope;
    d.anchors = {anchor(m, RefKind::Edge, *hyp, AnchorKind::Start), anchor(m, RefKind::Edge, *base, AnchorKind::Start)};
    const DimensionResult r = eval(d, m, sheetView(m, frontFrame(), 1.0));
    ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
    EXPECT_NEAR(r.value, 10.0 / 100.0, 1e-12);
    EXPECT_EQ(r.text, "∠1:10");
    // Параллельные прямые — висячий; вертикальное ребро — уклон не определён.
    DimensionDef par = d;
    par.anchors[1] = par.anchors[0];
    EXPECT_EQ(eval(par, m, sheetView(m, frontFrame(), 1.0)).state, DimensionState::Dangling);
    const auto vert = lineEdge(m, {100, 0, 0}, {100, 0, 10});
    ASSERT_TRUE(vert);
    d.anchors[1] = anchor(m, RefKind::Edge, *vert, AnchorKind::Start);
    // Гипотенуза к вертикали: угол между ними 90° − atan(0,1) = 84,29°, tg 84,29° = 10 (1/0,1); число больше 1 — десятичная запись.
    const DimensionResult rv = eval(d, m, sheetView(m, frontFrame(), 1.0));
    ASSERT_EQ(rv.state, DimensionState::Ok) << rv.reason;
    EXPECT_NEAR(rv.value, 10.0, 1e-9);
    EXPECT_EQ(rv.text, "∠10");
}

// --- Длина дуги ---

TEST(DimensionsLevel2, ArcLengthIsRadiusTimesSweep) {
    for (double deg : {90.0, 60.0}) {
        const double alpha = deg * kPi / 180.0;
        const ModelBinding m = sector(alpha);
        const auto e = circleEdge(m, {0, 0, 5}, 20);
        ASSERT_TRUE(e) << deg;
        DimensionDef d;
        d.type = DimensionType::ArcLength;
        d.anchors = {anchor(m, RefKind::Edge, *e, AnchorKind::Center)};
        const SheetView sv = sheetView(m, topFrame());
        const DimensionResult r = eval(d, m, sv);
        ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
        EXPECT_NEAR(r.value, 20.0 * alpha, 1e-9);
        char want[32];
        std::snprintf(want, sizeof want, "%.2f", 20.0 * alpha);
        std::string w = std::string("∩") + want;
        std::replace(w.begin(), w.end(), '.', ',');
        EXPECT_EQ(r.text, w);
        // Размерная дуга: R·2 + 10 мм листа, раскрытие дуги — α.
        ASSERT_EQ(r.geometry.dimensionArcs.size(), 1u);
        const Arc a = r.geometry.dimensionArcs[0];
        EXPECT_NEAR(a.radius, 2.0 * 20.0 + 10.0, 1e-9);
        EXPECT_NEAR(std::fmod(a.endDeg - a.startDeg + 720.0, 360.0), deg, 1e-6);
        EXPECT_EQ(r.geometry.extensionLines.size(), 2u);
        EXPECT_EQ(r.geometry.arrows.size(), 2u);
    }
}

TEST(DimensionsLevel2, ArcLengthOfFullCircleIsDangling) {
    BlockPart part;
    const ModelBinding m = part.binding();
    const auto c = circleEdge(m, {30, 20, 20}, 5);
    ASSERT_TRUE(c);
    DimensionDef d;
    d.type = DimensionType::ArcLength;
    d.anchors = {anchor(m, RefKind::Edge, *c, AnchorKind::Center)};
    const DimensionResult r = eval(d, m, sheetView(m, topFrame()));
    EXPECT_EQ(r.state, DimensionState::Dangling);
    EXPECT_NE(r.reason.find("full circle"), std::string::npos) << r.reason;
}

// --- Расстояние между окружностями ---

TEST(DimensionsLevel2, CircleDistanceCentersNearestFarthest) {
    // Центры (15,20) и (45,20), радиусы 5 и 3: между центрами 30, кратчайшее 30 − 5 − 3 = 22, наибольшее 38.
    const ModelBinding m = twoHoles();
    const auto c1 = circleEdge(m, {15, 20, 10}, 5), c2 = circleEdge(m, {45, 20, 10}, 3);
    ASSERT_TRUE(c1 && c2);
    const SheetView sv = sheetView(m, topFrame());
    struct Row {
        CircleDistanceMode mode;
        double value, xa, xb;  // концы по x вида (мм модели)
    };
    for (const Row& row : {Row{CircleDistanceMode::Centers, 30, 15, 45}, Row{CircleDistanceMode::Nearest, 22, 20, 42},
                           Row{CircleDistanceMode::Farthest, 38, 10, 48}}) {
        DimensionDef d;
        d.type = DimensionType::CircleDistance;
        d.circleMode = row.mode;
        d.anchors = {anchor(m, RefKind::Edge, *c1, AnchorKind::Center), anchor(m, RefKind::Edge, *c2, AnchorKind::Center)};
        const DimensionResult r = eval(d, m, sv);
        ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
        EXPECT_NEAR(r.value, row.value, 1e-9);
        ASSERT_FALSE(r.geometry.dimensionLines.empty());
        const LineSeg dl = r.geometry.dimensionLines[0];
        EXPECT_NEAR(std::min(dl.a.x, dl.b.x), 100 + 2 * row.xa, 1e-9);
        EXPECT_NEAR(std::max(dl.a.x, dl.b.x), 100 + 2 * row.xb, 1e-9);
    }
    // Пересекающиеся окружности (⌀10 в (15, 20) и ⌀6 в (22, 20)): кратчайшего расстояния нет.
    TopoDS_Compound comp;
    BRep_Builder bb;
    bb.MakeCompound(comp);
    bb.Add(comp, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(15, 20, 0), gp_Dir(0, 0, 1)), 5, 10).Shape());
    bb.Add(comp, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(22, 20, 0), gp_Dir(0, 0, 1)), 3, 10).Shape());
    const ModelBinding mo = plain(comp);
    const auto o1 = circleEdge(mo, {15, 20, 10}, 5), o2 = circleEdge(mo, {22, 20, 10}, 3);
    ASSERT_TRUE(o1 && o2);
    DimensionDef d;
    d.type = DimensionType::CircleDistance;
    d.circleMode = CircleDistanceMode::Nearest;
    d.anchors = {anchor(mo, RefKind::Edge, *o1, AnchorKind::Center), anchor(mo, RefKind::Edge, *o2, AnchorKind::Center)};
    const DimensionResult ro = eval(d, mo, sheetView(mo, topFrame()));
    EXPECT_EQ(ro.state, DimensionState::Dangling);
    EXPECT_NE(ro.reason.find("overlap"), std::string::npos) << ro.reason;
    // Наибольшее расстояние у пересекающихся определено: 7 + 5 + 3 = 15.
    d.circleMode = CircleDistanceMode::Farthest;
    EXPECT_NEAR(eval(d, mo, sheetView(mo, topFrame())).value, 15.0, 1e-9);
}

// --- Координатные размеры и таблица координат ---

TEST(DimensionsLevel2, OrdinateIsCoordinateFromOrigin) {
    BlockPart part;  // отверстие (30, 20) на верхней грани z = 20
    const ModelBinding m = part.binding();
    const SheetView sv = sheetView(m, topFrame());
    const auto c = circleEdge(m, {30, 20, 20}, 5);
    const auto v0 = vertexAt(m, {0, 0, 20});
    ASSERT_TRUE(c && v0);
    const Anchor origin = anchor(m, RefKind::Vertex, *v0, AnchorKind::Point);
    const Anchor hole = anchor(m, RefKind::Edge, *c, AnchorKind::Center);
    DimensionDef dx;
    dx.type = DimensionType::Ordinate;
    dx.anchors = {origin, hole};
    dx.offset = 10;
    const DimensionResult rx = eval(dx, m, sv);
    ASSERT_EQ(rx.state, DimensionState::Ok) << rx.reason;
    EXPECT_NEAR(rx.value, 30.0, 1e-9);
    EXPECT_EQ(rx.text, "30");
    EXPECT_TRUE(rx.geometry.arrows.empty());  // ISO 129-1: без стрелок
    // Выносная линия вертикальная от центра отверстия (160, 140) до уровня 10 мм выше самой высокой точки (y = 150).
    ASSERT_EQ(rx.geometry.extensionLines.size(), 1u);
    const LineSeg e = rx.geometry.extensionLines[0];
    EXPECT_NEAR(e.a.x, 160.0, 1e-9);
    EXPECT_NEAR(e.b.x, 160.0, 1e-9);
    EXPECT_NEAR(e.b.y, 150.0, 1e-9);
    // Координата по y: 20, линия горизонтальная влево.
    DimensionDef dy = dx;
    dy.ordinateY = true;
    const DimensionResult ry = eval(dy, m, sv);
    EXPECT_NEAR(ry.value, 20.0, 1e-9);
    EXPECT_EQ(ry.text, "20");
    EXPECT_NEAR(ry.geometry.extensionLines[0].a.y, 140.0, 1e-9);
    EXPECT_NEAR(ry.geometry.extensionLines[0].b.y, 140.0, 1e-9);
    // От центра отверстия до вершины: −30 (вершина левее начала).
    DimensionDef neg;
    neg.type = DimensionType::Ordinate;
    neg.anchors = {hole, origin};
    EXPECT_NEAR(eval(neg, m, sv).value, -30.0, 1e-9);
    EXPECT_EQ(eval(neg, m, sv).text, "-30");
}

TEST(DimensionsLevel2, OrdinateSetSharesLevelAndFollowsModel) {
    BlockPart part;
    ModelBinding m = part.binding();
    const auto c = circleEdge(m, {30, 20, 20}, 5);
    const auto v0 = vertexAt(m, {0, 0, 20});
    const auto vFar = vertexAt(m, {60, 40, 20});
    ASSERT_TRUE(c && v0 && vFar);
    const Anchor origin = anchor(m, RefKind::Vertex, *v0, AnchorKind::Point);
    auto defs = ordinateDimensions(false, origin,
                                   {anchor(m, RefKind::Vertex, *vFar, AnchorKind::Point), anchor(m, RefKind::Edge, *c, AnchorKind::Center)},
                                   m, sheetView(m, topFrame()), 8);
    ASSERT_TRUE(defs.ok()) << defs.error().message;
    ASSERT_EQ(defs.value().size(), 2u);
    // По возрастанию координаты: сначала отверстие (30), затем вершина (60).
    DimensionSet set;
    for (const auto& d : defs.value()) set.add(d);
    ASSERT_TRUE(set.evaluate(m, sheetView(m, topFrame())).ok());
    EXPECT_NEAR(set.results()[0].value, 30.0, 1e-9);
    EXPECT_NEAR(set.results()[1].value, 60.0, 1e-9);
    // Общий уровень: концы линий на одной высоте.
    EXPECT_NEAR(set.results()[0].geometry.extensionLines[0].b.y, set.results()[1].geometry.extensionLines[0].b.y, 1e-9);
    // Параметр модели hx 30 → 41: значение пересчитано.
    part.set("hx", 41);
    m = part.binding();
    auto rep = set.update(m, sheetView(m, topFrame()));
    ASSERT_TRUE(rep.ok());
    ASSERT_EQ(rep.value()[0].state, DimensionState::Ok) << rep.value()[0].reason;
    EXPECT_NEAR(rep.value()[0].newValue, 41.0, 1e-9);
    // Отверстие подавлено: висячий размер с причиной.
    ASSERT_TRUE(part.doc.setSuppressed("Hole", true).ok());
    part.doc.rebuild();
    m = part.binding();
    rep = set.update(m, sheetView(m, topFrame()));
    ASSERT_TRUE(rep.ok());
    EXPECT_EQ(rep.value()[0].state, DimensionState::Dangling);
    EXPECT_FALSE(rep.value()[0].reason.empty());
    // Общий уровень надписей задан всеми точками группы (как у цепочки): висячая точка делает висячей группу.
    EXPECT_EQ(rep.value()[1].state, DimensionState::Dangling);
    EXPECT_FALSE(ordinateDimensions(false, origin, {}, m, sheetView(m, topFrame()), 8).ok());
}

TEST(DimensionsLevel2, CoordinateTableRowsMatchConstruction) {
    const ModelBinding m = twoHoles();
    const SheetView sv = sheetView(m, topFrame());
    const auto c1 = circleEdge(m, {15, 20, 10}, 5), c2 = circleEdge(m, {45, 20, 10}, 3);
    const auto v0 = vertexAt(m, {0, 0, 10});
    ASSERT_TRUE(c1 && c2 && v0);
    CoordinateTableDef def;
    def.origin = anchor(m, RefKind::Vertex, *v0, AnchorKind::Point);
    def.points = {anchor(m, RefKind::Edge, *c1, AnchorKind::Center), anchor(m, RefKind::Edge, *c2, AnchorKind::Center)};
    auto t = buildCoordinateTable(def, m, sv);
    ASSERT_TRUE(t.ok()) << t.error().message;
    ASSERT_EQ(t.value().rows.size(), 2u);
    EXPECT_NEAR(t.value().rows[0].x, 15.0, 1e-9);
    EXPECT_NEAR(t.value().rows[0].y, 20.0, 1e-9);
    EXPECT_NEAR(t.value().rows[1].x, 45.0, 1e-9);
    EXPECT_EQ(t.value().spec.header, (std::vector<std::string>{"№", "X", "Y"}));
    EXPECT_EQ(t.value().spec.rows[0], (std::vector<std::string>{"1", "15", "20"}));
    EXPECT_EQ(t.value().spec.rows[1], (std::vector<std::string>{"2", "45", "20"}));
    // Метки на виде: «1», «2» правее и выше центров (130, 140) и (190, 140).
    Drawing d = Drawing::create(gostSheet(GostFormat::A3, 1, Orientation::Landscape).value()).value();
    ASSERT_TRUE(renderCoordinateMarks(d, sv, t.value()).ok());
    std::vector<std::pair<std::string, Point2>> marks;
    for (const auto& e : d.entities())
        if (const auto* tx = std::get_if<Text>(&e.geometry)) marks.emplace_back(tx->utf8, tx->position);
    ASSERT_EQ(marks.size(), 2u);
    EXPECT_EQ(marks[0].first, "1");
    EXPECT_NEAR(marks[0].second.x, 132.0, 1e-9);
    EXPECT_NEAR(marks[1].second.x, 192.0, 1e-9);
    EXPECT_NEAR(marks[0].second.y, 142.0, 1e-9);
    // Таблица рисуется как лист-таблица.
    auto layout = addTable(d, Rect{0, 0, 400, 290}, 280, t.value().spec);
    EXPECT_TRUE(layout.ok()) << (layout.ok() ? "" : layout.error().message);
    CoordinateTableDef none = def;
    none.points.clear();
    EXPECT_FALSE(buildCoordinateTable(none, m, sv).ok());
}

// --- Половинный размер, вынос стрелок и числа, знаки ---

TEST(DimensionsLevel2, HalfDimensionHasOneArrowAndDoubledValue) {
    BlockPart part;
    const ModelBinding m = part.binding();
    const SheetView sv = sheetView(m, topFrame());
    const auto c = circleEdge(m, {30, 20, 20}, 5);
    const auto v0 = vertexAt(m, {0, 0, 20});
    ASSERT_TRUE(c && v0);
    DimensionDef d;
    d.type = DimensionType::Horizontal;
    d.half = true;
    d.anchors = {anchor(m, RefKind::Edge, *c, AnchorKind::Center), anchor(m, RefKind::Vertex, *v0, AnchorKind::Point)};
    d.offset = -10;
    const DimensionResult r = eval(d, m, sv);
    ASSERT_EQ(r.state, DimensionState::Ok) << r.reason;
    EXPECT_NEAR(r.value, 60.0, 1e-9);  // 2 × 30 от оси отверстия до левой кромки
    EXPECT_EQ(r.text, "60");
    ASSERT_EQ(r.geometry.arrows.size(), 1u);
    EXPECT_NEAR(r.geometry.arrows[0].points[0].x, 100.0, 1e-9);  // остриё — на выносной линии контура
    ASSERT_EQ(r.geometry.dimensionLines.size(), 1u);
    // Линия идёт от контура (x = 100) за ось (x = 160) на arrowLength + 2 = 6 мм.
    const LineSeg dl = r.geometry.dimensionLines[0];
    EXPECT_NEAR(std::min(dl.a.x, dl.b.x), 100.0, 1e-9);
    EXPECT_NEAR(std::max(dl.a.x, dl.b.x), 166.0, 1e-9);
    EXPECT_EQ(r.geometry.extensionLines.size(), 1u);  // выносная линия только от контура
    // Полуразмер только у линейных.
    DimensionDef bad;
    bad.type = DimensionType::Diameter;
    bad.half = true;
    bad.anchors = {anchor(m, RefKind::Edge, *c, AnchorKind::Center)};
    EXPECT_FALSE(evaluateDimension(bad, m, sv).ok());
}

TEST(DimensionsLevel2, ArrowAndTextPlacementOverrides) {
    BlockPart part;
    const ModelBinding m = part.binding();
    const SheetView sv = sheetView(m, topFrame());
    const auto eL = lineEdge(m, {0, 0, 20}, {60, 0, 20});
    ASSERT_TRUE(eL);
    DimensionDef d;
    d.type = DimensionType::Horizontal;
    d.anchors = {anchor(m, RefKind::Edge, *eL, AnchorKind::Start), anchor(m, RefKind::Edge, *eL, AnchorKind::End)};
    d.offset = -10;
    // Стрелки снаружи при просторе: основания стрелок — за выносными линиями (x < 100 и x > 220).
    d.arrows = ArrowPlacement::Outside;
    DimensionResult r = eval(d, m, sv);
    ASSERT_EQ(r.geometry.arrows.size(), 2u);
    for (const auto& a : r.geometry.arrows) {
        const double baseX = (a.points[1].x + a.points[2].x) / 2;
        const double tipX = a.points[0].x;
        EXPECT_TRUE((tipX < 110 && baseX < tipX) || (tipX > 210 && baseX > tipX));
    }
    // Число на продолжении: правее правой выносной линии (x = 220).
    d.arrows = ArrowPlacement::Auto;
    d.textPlacement = TextPlacement::Extension;
    r = eval(d, m, sv);
    ASSERT_EQ(r.geometry.labels.size(), 1u);
    EXPECT_GT(r.geometry.labels[0].position.x, 220.0);
    // Полка: выноска от середины размерной линии и горизонтальная полка с числом.
    d.textPlacement = TextPlacement::Shelf;
    r = eval(d, m, sv);
    EXPECT_EQ(r.geometry.dimensionLines.size(), 3u);
    ASSERT_EQ(r.geometry.labels.size(), 1u);
    EXPECT_NEAR(r.geometry.labels[0].rotationDeg, 0.0, 1e-9);
    EXPECT_GT(r.geometry.labels[0].position.y, 90.0 + 4.0);
    // Between — число над размерной линией даже на тесном размере.
    d.textPlacement = TextPlacement::Between;
    r = eval(d, m, sv);
    EXPECT_NEAR(r.geometry.labels[0].position.x, 160.0 - estimateTextWidth("60", 3.5, nullptr) / 2.0, 0.5);
}

TEST(DimensionsLevel2, NotationPrefixes) {
    BlockPart part;
    const ModelBinding m = part.binding();
    const SheetView sv = sheetView(m, topFrame());
    const auto eL = lineEdge(m, {0, 0, 20}, {60, 0, 20});
    const auto c = circleEdge(m, {30, 20, 20}, 5);
    ASSERT_TRUE(eL && c);
    DimensionDef lin;
    lin.type = DimensionType::Horizontal;
    lin.anchors = {anchor(m, RefKind::Edge, *eL, AnchorKind::Start), anchor(m, RefKind::Edge, *eL, AnchorKind::End)};
    struct Row {
        DimensionNotation n;
        const char* want;
    };
    for (const Row& row : {Row{DimensionNotation::Square, "□60"}, Row{DimensionNotation::Thickness, "s60"},
                           Row{DimensionNotation::Depth, "глуб. 60"}}) {
        lin.notation = row.n;
        EXPECT_EQ(eval(lin, m, sv).text, row.want);
    }
    DimensionDef dia;
    dia.type = DimensionType::Diameter;
    dia.anchors = {anchor(m, RefKind::Edge, *c, AnchorKind::Center)};
    dia.notation = DimensionNotation::Sphere;
    EXPECT_EQ(eval(dia, m, sv).text, "Сфера ⌀10");
    // С пользовательским префиксом: он стоит первым.
    dia.prefix = "2 отв. ";
    EXPECT_EQ(eval(dia, m, sv).text, "2 отв. Сфера ⌀10");
}

// --- Упрощённое обозначение отверстий ---

TEST(DimensionsLevel2, SimplifiedHoleNotesGroupIdenticalHoles) {
    // Две сквозных ⌀6,6 и одна ⌀10: «2 отв. ⌀6,6» и «⌀10» (одно отверстие — без числа).
    TopoDS_Shape box = BRepPrimAPI_MakeBox(60, 40, 10).Shape();
    auto cut = [&](double x, double y, double d) {
        box = BRepAlgoAPI_Cut(box, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, -1), gp_Dir(0, 0, 1)), d / 2, 12).Shape()).Shape();
    };
    cut(10, 10, 6.6);
    cut(50, 10, 6.6);
    cut(30, 30, 10);
    const ModelBinding m = plain(box);
    const ViewFrame top = topFrame();
    auto rec = recognizeHoles(m.topology(), {}, top);
    ASSERT_TRUE(rec.ok()) << rec.error().message;
    ASSERT_EQ(rec.value().holes.size(), 3u);
    const auto notes = simplifiedHoleNotes(rec.value());
    ASSERT_EQ(notes.size(), 2u);
    std::vector<std::string> texts;
    for (const auto& n : notes) texts.push_back(n.text);
    EXPECT_NE(std::find(texts.begin(), texts.end(), "2 отв. ⌀6,6"), texts.end());
    EXPECT_NE(std::find(texts.begin(), texts.end(), "⌀10"), texts.end());
    std::size_t total = 0;
    for (const auto& n : notes) total += n.count;
    EXPECT_EQ(total, 3u);
    // Вывод: выноска и полка на группу, надписи на слое SYMBOLS.
    Drawing d = Drawing::create(gostSheet(GostFormat::A3, 1, Orientation::Landscape).value()).value();
    const SheetView sv{projectShape(m.shape(), top).value(), 2.0, {100, 100}};
    auto centers = renderSimplifiedHoleNotes(d, sv, rec.value());
    ASSERT_TRUE(centers.ok()) << centers.error().message;
    EXPECT_EQ(centers.value().size(), 2u);
    std::size_t found = 0;
    for (const auto& e : d.entities())
        if (const auto* tx = std::get_if<Text>(&e.geometry))
            if (tx->utf8 == "2 отв. ⌀6,6" || tx->utf8 == "⌀10") ++found;
    EXPECT_EQ(found, 2u);
    EXPECT_TRUE(simplifiedHoleNotes(HoleRecognition{}).empty());
}

// --- Общие допуски ---

TEST(DimensionsLevel2, GeneralTolerancesTableAndLine) {
    // ГОСТ 30893.1-2002, табл. 1 (ISO 2768-1): значения таблицы, записанные независимо от кода.
    struct Row {
        LinearToleranceClass c;
        double nominal, dev;
    };
    for (const Row& r : {Row{LinearToleranceClass::F, 0.5, 0.05}, Row{LinearToleranceClass::F, 3, 0.05},
                         Row{LinearToleranceClass::F, 3.01, 0.05}, Row{LinearToleranceClass::F, 30, 0.1},
                         Row{LinearToleranceClass::F, 100, 0.15}, Row{LinearToleranceClass::M, 2, 0.1},
                         Row{LinearToleranceClass::M, 20, 0.2}, Row{LinearToleranceClass::M, 100, 0.3},
                         Row{LinearToleranceClass::M, 300, 0.5}, Row{LinearToleranceClass::M, 900, 0.8},
                         Row{LinearToleranceClass::M, 1500, 1.2}, Row{LinearToleranceClass::M, 4000, 2.0},
                         Row{LinearToleranceClass::C, 1, 0.2}, Row{LinearToleranceClass::C, 5, 0.3},
                         Row{LinearToleranceClass::C, 4000, 4.0}, Row{LinearToleranceClass::V, 4, 0.5},
                         Row{LinearToleranceClass::V, 4000, 8.0}}) {
        auto d = linearDeviation(r.c, r.nominal);
        ASSERT_TRUE(d.ok()) << r.nominal << ": " << d.error().message;
        EXPECT_DOUBLE_EQ(d.value(), r.dev) << classLetter(r.c) << " " << r.nominal;
    }
    EXPECT_FALSE(linearDeviation(LinearToleranceClass::M, 0.4).ok());
    EXPECT_FALSE(linearDeviation(LinearToleranceClass::M, 4001).ok());
    EXPECT_FALSE(linearDeviation(LinearToleranceClass::V, 2).ok());  // для v до 3 мм значения нет
    EXPECT_FALSE(linearDeviation(LinearToleranceClass::F, 3000).ok());  // для f свыше 2000 нет
    GeneralTolerances t;
    EXPECT_EQ(generalTolerancesLine(t), "Общие допуски по ГОСТ 30893.1-m");
    t.linear = LinearToleranceClass::C;
    t.withGeometric = true;
    t.geometric = GeometricToleranceClass::L;
    EXPECT_EQ(generalTolerancesLine(t), "Общие допуски по ГОСТ 30893.2-cL");
    t.includeIt14Line = true;
    EXPECT_NE(generalTolerancesLine(t).find("±IT14/2"), std::string::npos);
    // Строка проходит проверку текста технических требований.
    auto lines = technicalRequirementsLines({generalTolerancesLine(t)});
    EXPECT_TRUE(lines.ok());
}

// --- Вывод в DXF, PDF, SVG: по каждому типу ---

namespace {

struct Case {
    std::string name;
    DimensionResult result;
};

// Все новые типы на своих моделях; результат — геометрия на листе (масштаб 2, привязка (100, 100)).
std::vector<Case> allCases() {
    std::vector<Case> out;
    auto add = [&](const std::string& name, const DimensionDef& d, const ModelBinding& m, const ViewFrame& f) {
        DimensionResult r = eval(d, m, sheetView(m, f));
        if (r.state != DimensionState::Ok) throw std::runtime_error(name + ": " + r.reason);
        out.push_back({name, std::move(r)});
    };
    {
        ChamferPart p(3, 7);
        add("chamfer", p.def(), p.m, rightFrame());
    }
    {
        const ModelBinding m = sector(kPi / 2);
        DimensionDef d;
        d.type = DimensionType::ArcLength;
        d.anchors = {anchor(m, RefKind::Edge, *circleEdge(m, {0, 0, 5}, 20), AnchorKind::Center)};
        add("arc_length", d, m, topFrame());
    }
    {
        const ModelBinding m = twoHoles();
        DimensionDef d;
        d.type = DimensionType::CircleDistance;
        d.circleMode = CircleDistanceMode::Nearest;
        d.anchors = {anchor(m, RefKind::Edge, *circleEdge(m, {15, 20, 10}, 5), AnchorKind::Center),
                     anchor(m, RefKind::Edge, *circleEdge(m, {45, 20, 10}, 3), AnchorKind::Center)};
        add("circle_distance", d, m, topFrame());
    }
    {
        BlockPart part;
        const ModelBinding m = part.binding();
        DimensionDef d;
        d.type = DimensionType::Ordinate;
        d.anchors = {anchor(m, RefKind::Vertex, *vertexAt(m, {0, 0, 20}), AnchorKind::Point),
                     anchor(m, RefKind::Edge, *circleEdge(m, {30, 20, 20}, 5), AnchorKind::Center)};
        d.offset = 10;
        add("ordinate", d, m, topFrame());
        DimensionDef h;
        h.type = DimensionType::Horizontal;
        h.half = true;
        h.anchors = {anchor(m, RefKind::Edge, *circleEdge(m, {30, 20, 20}, 5), AnchorKind::Center),
                     anchor(m, RefKind::Vertex, *vertexAt(m, {0, 0, 20}), AnchorKind::Point)};
        h.offset = -10;
        add("half", h, m, topFrame());
        DimensionDef s;
        s.type = DimensionType::Horizontal;
        const auto eL = lineEdge(m, {0, 0, 20}, {60, 0, 20});
        s.anchors = {anchor(m, RefKind::Edge, *eL, AnchorKind::Start), anchor(m, RefKind::Edge, *eL, AnchorKind::End)};
        s.offset = -10;
        s.textPlacement = TextPlacement::Shelf;
        s.arrows = ArrowPlacement::Outside;
        s.notation = DimensionNotation::Square;
        add("shelf_outside_square", s, m, topFrame());
    }
    {
        const ModelBinding m = cone(10, 5, 40);
        DimensionDef d;
        d.type = DimensionType::Taper;
        d.anchors = {anchor(m, RefKind::Face, *faceOfType(m, GeomAbs_Cone), AnchorKind::Center)};
        add("taper", d, m, frontFrame());
    }
    {
        const ModelBinding m = wedge();
        DimensionDef d;
        d.type = DimensionType::Slope;
        d.anchors = {anchor(m, RefKind::Edge, *lineEdge(m, {0, 0, 0}, {100, 0, 10}), AnchorKind::Start),
                     anchor(m, RefKind::Edge, *lineEdge(m, {0, 0, 0}, {100, 0, 0}), AnchorKind::Start)};
        add("slope", d, m, frontFrame());
    }
    return out;
}

Drawing renderCase(const Case& c) {
    Drawing d = Drawing::create(gostSheet(GostFormat::A3, 1, Orientation::Landscape).value()).value();
    EXPECT_TRUE(renderDimension(d, c.result).ok()) << c.name;
    return d;
}

bool near4(double a, double b, double c, double d, const LineSeg& l, double tol) {
    return (std::abs(a - l.a.x) + std::abs(b - l.a.y) + std::abs(c - l.b.x) + std::abs(d - l.b.y) < tol) ||
           (std::abs(a - l.b.x) + std::abs(b - l.b.y) + std::abs(c - l.a.x) + std::abs(d - l.a.y) < tol);
}

std::vector<LineSeg> straightLines(const DimensionGeometry& g) {
    std::vector<LineSeg> v = g.extensionLines;
    v.insert(v.end(), g.dimensionLines.begin(), g.dimensionLines.end());
    return v;
}

}  // namespace

TEST(DimensionsLevel2Export, DxfCarriesEveryTypeGeometry) {
    for (const Case& c : allCases()) {
        SCOPED_TRACE(c.name);
        const Drawing d = renderCase(c);
        auto dxf = writeDxf(d);
        ASSERT_TRUE(dxf.ok()) << dxf.error().message;
        ASSERT_TRUE(saveToFile(dv2test::outPath("dimensions_level2_" + c.name + ".dxf"), dxf.value()).ok());
        const auto file = dv2test::parseDxf(dxf.value());
        const auto* ents = file.section("ENTITIES");
        ASSERT_NE(ents, nullptr);
        std::size_t solids = 0, arcs = 0;
        std::vector<std::string> texts;
        std::vector<const dv2test::DxfObject*> lines;
        for (const auto& e : *ents) {
            if (e.type == "SOLID") ++solids;
            if (e.type == "ARC") ++arcs;
            if (e.type == "TEXT") texts.push_back(dv2test::decodeDxfUnicode(e.first(1).value_or("")));
            if (e.type == "LINE") lines.push_back(&e);
        }
        for (const LineSeg& l : straightLines(c.result.geometry)) {
            bool found = false;
            for (const auto* e : lines)
                found = found || near4(e->real(10), e->real(20), e->real(11), e->real(21), l, 1e-4);
            EXPECT_TRUE(found) << l.a.x << "," << l.a.y << " - " << l.b.x << "," << l.b.y;
        }
        std::size_t triangles = 0;
        for (const auto& a : c.result.geometry.arrows) triangles += a.points.size() - 2;
        EXPECT_EQ(solids, triangles);
        EXPECT_EQ(arcs, c.result.geometry.dimensionArcs.size());
        for (const auto& l : c.result.geometry.labels)
            EXPECT_NE(std::find(texts.begin(), texts.end(), l.text), texts.end()) << l.text;
        // Независимый разбор ezdxf: аудит без ошибок, число линий слоя DIM и залитых треугольников.
        if (const char* py = std::getenv("BENDCORE_PYTHON_EZDXF"); py && *py) {
            const std::string script =
                "import sys, ezdxf\n"
                "doc = ezdxf.readfile(sys.argv[1])\n"
                "a = doc.audit()\n"
                "msp = doc.modelspace()\n"
                "print(len(a.errors), len(msp.query('SOLID')), len([e for e in msp.query('LINE') if e.dxf.layer == 'DIM']))\n";
            ASSERT_TRUE(saveToFile(dv2test::outPath("dimensions_level2_check_ezdxf.py"), script).ok());
            int code = 0;
            const std::string out = dv2test::runCommand(std::string(py) + " " + dv2test::outPath("dimensions_level2_check_ezdxf.py") + " " +
                                                        dv2test::outPath("dimensions_level2_" + c.name + ".dxf"), &code);
            ASSERT_EQ(code, 0) << out;
            const std::size_t nLines = c.result.geometry.extensionLines.size() + c.result.geometry.dimensionLines.size();
            EXPECT_EQ(out, "0 " + std::to_string(triangles) + " " + std::to_string(nLines) + "\n");
        }
        for (const Arc& a : c.result.geometry.dimensionArcs) {
            bool found = false;
            for (const auto& e : *ents)
                if (e.type == "ARC")
                    found = found || (std::abs(e.real(10) - a.center.x) < 1e-6 && std::abs(e.real(20) - a.center.y) < 1e-6 &&
                                      std::abs(e.real(40) - a.radius) < 1e-6);
            EXPECT_TRUE(found);
        }
    }
}

TEST(DimensionsLevel2Export, PdfCarriesEveryTypeGeometry) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    const double pt = 72.0 / 25.4;
    for (const Case& c : allCases()) {
        SCOPED_TRACE(c.name);
        const Drawing d = renderCase(c);
        PdfOptions po;
        po.font = font;
        auto pdf = writePdf(d, po);
        ASSERT_TRUE(pdf.ok()) << pdf.error().message;
        ASSERT_TRUE(saveToFile(dv2test::outPath("dimensions_level2_" + c.name + ".pdf"), pdf.value()).ok());
        const auto f = dv2test::parsePdf(pdf.value());
        std::size_t fills = 0;
        std::vector<std::array<double, 4>> segs;
        for (const auto& o : f.objects) {
            for (std::size_t p = o.stream.find("h f\n"); p != std::string::npos; p = o.stream.find("h f\n", p + 1)) ++fills;
            std::istringstream is(o.stream);
            std::string ln;
            while (std::getline(is, ln)) {
                double a, b, cc, dd;
                char m1[4], l1[4], s1[4];
                if (std::sscanf(ln.c_str(), "%lf %lf %3s %lf %lf %3s %3s", &a, &b, m1, &cc, &dd, l1, s1) == 7 &&
                    std::string(m1) == "m" && std::string(l1) == "l")
                    segs.push_back({a, b, cc, dd});
            }
        }
        EXPECT_EQ(fills, c.result.geometry.arrows.size());
        for (const LineSeg& l : straightLines(c.result.geometry)) {
            bool found = false;
            for (const auto& s : segs) found = found || near4(s[0], s[1], s[2], s[3], LineSeg{{l.a.x * pt, l.a.y * pt}, {l.b.x * pt, l.b.y * pt}}, 2e-3);
            EXPECT_TRUE(found) << l.a.x << "," << l.a.y;
        }
#ifdef BENDCORE_PDFTOTEXT
        int code = 0;
        const std::string out = dv2test::runCommand(std::string(BENDCORE_PDFTOTEXT) + " -enc UTF-8 " +
                                                    dv2test::outPath("dimensions_level2_" + c.name + ".pdf") + " - 2>&1", &code);
        EXPECT_EQ(code, 0) << out;
        for (const auto& l : c.result.geometry.labels) {
            // Знаки □ ∠ ∩ ▷ ◁ могут отсутствовать в системном шрифте: проверяем цифровую часть надписи.
            std::string digits;
            for (char ch : l.text)
                if ((ch >= '0' && ch <= '9') || ch == ',' || ch == '-') digits += ch;
            if (digits.size() == l.text.size() && !digits.empty()) EXPECT_NE(out.find(digits), std::string::npos) << l.text;
        }
#endif
    }
}

TEST(DimensionsLevel2Export, SvgCarriesEveryTypeGeometry) {
    for (const Case& c : allCases()) {
        SCOPED_TRACE(c.name);
        const Drawing d = renderCase(c);
        auto svg = writeSvg(d, SvgOptions{});
        ASSERT_TRUE(svg.ok()) << svg.error().message;
        ASSERT_TRUE(saveToFile(dv2test::outPath("dimensions_level2_" + c.name + ".svg"), svg.value()).ok());
        const std::string& s = svg.value();
        const double H = 297.0;  // A3 альбомный
        std::vector<LineSeg> segs;
        for (std::size_t p = s.find("<line x1=\""); p != std::string::npos; p = s.find("<line x1=\"", p + 1)) {
            double x1, y1, x2, y2;
            if (std::sscanf(s.c_str() + p, "<line x1=\"%lf\" y1=\"%lf\" x2=\"%lf\" y2=\"%lf\"", &x1, &y1, &x2, &y2) == 4)
                segs.push_back({{x1, H - y1}, {x2, H - y2}});
        }
        for (const LineSeg& l : straightLines(c.result.geometry)) {
            bool found = false;
            for (const LineSeg& q : segs) found = found || near4(q.a.x, q.a.y, q.b.x, q.b.y, l, 1e-3);
            EXPECT_TRUE(found) << l.a.x << "," << l.a.y;
        }
        std::size_t polys = 0;
        for (std::size_t p = s.find("data-linetype=\"fill\""); p != std::string::npos; p = s.find("data-linetype=\"fill\"", p + 1)) ++polys;
        EXPECT_EQ(polys, c.result.geometry.arrows.size());
        for (const auto& l : c.result.geometry.labels)
            EXPECT_NE(s.find(">" + l.text + "</text>"), std::string::npos) << l.text;
    }
}
