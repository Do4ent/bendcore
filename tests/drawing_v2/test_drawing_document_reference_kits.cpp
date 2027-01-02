// Комплекты чертежей эталонных деталей №4–13 (docs/modeling/REFERENCE_PARTS.md) — продолжение
// test_drawing_document_parts.cpp (№1–3). Деталь строится документом детали теми же построителями,
// что и в тесте модели (tests/modeling/reference_parts_phase1.cpp), объём сверяется с
// аналитической формулой. Чертёж: главный вид, вид сверху, вид слева (ГОСТ 2.305, п. 5.1),
// изометрия (ГОСТ 2.317), у деталей с внутренними полостями — разрез (ГОСТ 2.305, разд. 6);
// размеры (ГОСТ 2.307), шероховатость обработанных поверхностей и «остальное» (ГОСТ 2.309),
// основная надпись (ГОСТ 2.104, форма 1), технические требования (ГОСТ 2.316).
// Проверки комплекта (reference_kit_support.cpp, runKit):
//   * каждый вид не пуст, габарит главного вида, вида сверху и вида слева (мм модели) равен
//     габариту детали по соответствующим осям;
//   * значение и текст каждого размера равны параметру модели (или выражению из параметров),
//     размерная линия линейного размера в DXF = значение · масштаб листа;
//   * знаки шероховатости построены, их вершина лежит на изображении ребра модели — видимой линии
//     вида, линии и тексты «Ra …» знаков и знака «остальное» есть в DXF;
//   * основная надпись — обозначение, наименование, материал, масштаб, масса = объём · плотность;
//   * экспорт (PDF, DXF, SVG): ezdxf — AC1015, audit без ошибок, $INSUNITS = 4, все тексты
//     размеров и обозначение, отрезки слоя VISIBLE в габарите каждого вида; pdfinfo — 1 страница
//     нужного формата; pdftotext — обозначение, наименование, масса, Ra;
//   * изменение параметра модели → новое значение размера и отчёт об устаревших размерах.

#include "reference_kit_support.hpp"

#include <gtest/gtest.h>

#include <cmath>

using namespace kittest;

namespace {

// ---- №4 крышка: L × W × H, скругления r вертикальных рёбер, 4 отверстия dh с отступом e.
KitCase coverKit() {
    KitCase c;
    c.base = "cover";
    c.part = referencePart("cover with rounded corners");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return lineEdge(m, {8, 0, 12}, {92, 0, 12}); }, "1,6", 0.5},
               {"Ra2", "F", [](const ModelSnapshot& m) { return lineEdge(m, {8, 0, 0}, {92, 0, 0}); }, "3,2", 0.5}};
    c.props = {"РД.10.004", "Крышка", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {100, 60, 12};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("H")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        // Вершины плоских боковых граней между скруглениями: (0, r, z), (L, r, z), (r, 0, z), (r, W, z).
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 8, 0}), vtx(m, {100, 8, 0})}, -12));
        s.dimensions.push_back(dimension("H", "F", DimensionType::Vertical, {vtx(m, {0, 8, 0}), vtx(m, {0, 8, 12})}, 10));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {8, 0, 12}), vtx(m, {8, 60, 12})}, 14));
        s.dimensions.push_back(dimension("e", "T", DimensionType::Horizontal, {vtx(m, {0, 8, 12}), circ(m, {10, 10, 12}, 3)}, -14));
        diameter(s, "dh", "T", circ(m, {90, 50, 12}, 3), 45);
        DimensionItem r = dimension("r", "T", DimensionType::Radius, {circ(m, {92, 8, 12}, 8)});
        r.def.leaderAngleDeg = -45;
        s.dimensions.push_back(r);
    };
    c.expected = {param("L", "L", true, true), param("H", "H", true, false), param("W", "W", true, false),
                  param("e", "e", true, true), {"dh", [](const Values& v) { return v.at("dh"); }}, param("r", "r")};
    c.change = {{"L", 120}};
    c.changedIds = {"L"};
    return c;
}

// ---- №5 корпус: L × W × H, оболочка t без верхней грани, отверстие d в передней стенке.
KitCase housingKit() {
    KitCase c;
    c.base = "housing";
    c.part = referencePart("housing with shell");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 0, 40}, {80, 0, 40}); }, "1,6", 0.5},
               {"Ra2", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 0, 0}, {80, 0, 0}); }, "3,2", 0.5}};
    c.props = {"РД.10.005", "Корпус", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {80, 50, 40};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("H")}; };
    // Разрез А–А плоскостью x = L/2 через отверстие (обозначение на главном виде).
    c.section = KitCase::Section{{-1, 0, 0}, {0, -1, 0}, {40, 0, 0}, "F"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {80, 0, 0})}, -12));
        s.dimensions.push_back(dimension("H", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {0, 0, 40})}, 12));
        diameter(s, "d", "F", circ(m, {40, 0, 20}, 5), 45);
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {80, 0, 40}), vtx(m, {80, 50, 40})}, -12));
        s.dimensions.push_back(dimension("t", "T", DimensionType::Horizontal, {vtx(m, {0, 50, 40}), vtx(m, {3, 47, 40})}, 12));
        // Толщина дна на разрезе: внутренняя грань дна z = t и наружная z = 0 (вид разреза: x = −y, y = z).
        const auto floorIn = planeFace(m, {40, 25, 3}, {0, 0, 1});
        const auto floorOut = planeFace(m, {40, 25, 0}, {0, 0, 1});
        s.dimensions.push_back(dimension("tb", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, floorIn, {-25, 3}),
                                          onSection(m, ElementKind::Face, floorOut, {-25, 0})},
                                         -10));
    };
    c.expected = {param("L", "L", true, true), param("H", "H", true, false), {"d", [](const Values& v) { return v.at("d"); }},
                  param("W", "W", true, false), param("t", "t", true, true), param("tb", "t", true, false)};
    c.change = {{"H", 50}};
    c.changedIds = {"H"};
    return c;
}

// ---- №6 плита с цековками: L × W × T, два отверстия d с цековкой D глубиной k, фаска c.
KitCase counterboredPlateKit() {
    KitCase c;
    c.base = "counterbored_plate";
    c.part = referencePart("plate with counterbores");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 2, 20}, {120, 2, 20}); }, "1,6", 0.5},
               {"Ra2", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 0, 0}, {120, 0, 0}); }, "3,2", 0.5}};
    c.props = {"РД.10.006", "Плита", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {120, 80, 20};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T")}; };
    // Разрез А–А плоскостью y = W/2 через оси отверстий (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 40, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {120, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "L", DimensionType::Vertical, {vtx(m, {0, 80, 0}), vtx(m, {0, 80, 20})}, 12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {120, 0, 0}), vtx(m, {120, 80, 0})}, -12));
        s.dimensions.push_back(dimension("p1", "T", DimensionType::Horizontal, {vtx(m, {0, 80, 20}), circ(m, {30, 40, 20}, 7.5)}, 12));
        diameter(s, "D", "T", circ(m, {90, 40, 20}, 7.5), 45);
        diameter(s, "d", "T", circ(m, {30, 40, 11}, 4.5), 135);
        // Глубина цековки на разрезе (x вида = x, y вида = z): верхняя грань и дно цековки.
        const auto top = planeFace(m, {60, 40, 20}, {0, 0, 1});
        const auto floor = planeFace(m, {36.5, 40, 11}, {0, 0, 1});
        s.dimensions.push_back(dimension("k", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, top, {50, 20}),
                                          onSection(m, ElementKind::Face, floor, {36.5, 11})},
                                         -40));
    };
    c.expected = {param("L", "L", true, true),  param("T", "T", true, false), param("W", "W", true, false),
                  param("p1", "p1", true, true), {"D", [](const Values& v) { return v.at("D"); }},
                  {"d", [](const Values& v) { return v.at("d"); }}, param("k", "k", true, false)};
    c.change = {{"L", 140}};
    c.changedIds = {"L"};
    return c;
}

// ---- №7 шкив: тело вращения вокруг Z (R, ri, w), канавка глубиной g шириной gw, скругления rf.
KitCase pulleyKit() {
    KitCase c;
    c.base = "pulley";
    c.part = referencePart("pulley with groove");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return circleEdge(m, {0, 0, 30}, 50); }, "3,2", 0.5}};
    c.props = {"РД.10.007", "Шкив", "Сталь 45 ГОСТ 1050-2013", 7850.0};
    c.size = {100, 100, 30};
    c.sizeOf = [](const Values& v) { return Vec3{2 * v.at("R"), 2 * v.at("R"), v.at("w")}; };
    // Разрез А–А плоскостью y = 0 через ось (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 0, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        diameter(s, "D", "T", circ(m, {0, 0, 30}, 50), 45);
        diameter(s, "di", "T", circ(m, {0, 0, 30}, 15), 135);
        // Ширина обода и канавки на главном виде (y вида = z): окружности рёбер, точка начала.
        s.dimensions.push_back(dimension("w", "F", DimensionType::Vertical,
                                         {circ(m, {0, 0, 0}, 50, AnchorKind::Start), circ(m, {0, 0, 30}, 50, AnchorKind::Start)}, 14));
        s.dimensions.push_back(dimension("gw", "F", DimensionType::Vertical,
                                         {circ(m, {0, 0, 10}, 50, AnchorKind::Start), circ(m, {0, 0, 20}, 50, AnchorKind::Start)}, 24));
        // Глубина канавки на разрезе: наружный цилиндр R и дно канавки R − g.
        const auto outer = cylinderFaceAt(m, 50, {50, 0, 5});
        const auto bottom = cylinderFaceAt(m, 42, {42, 0, 15});
        s.dimensions.push_back(dimension("g", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, bottom, {42, 15}),
                                          onSection(m, ElementKind::Face, outer, {50, 5})},
                                         -40));
    };
    c.expected = {{"D", [](const Values& v) { return 2 * v.at("R"); }}, {"di", [](const Values& v) { return 2 * v.at("ri"); }},
                  param("w", "w", true, false), param("gw", "gw", true, false), param("g", "g", true, true)};
    c.change = {{"R", 60}};
    c.changedIds = {"D"};
    return c;
}

// ---- №8 втулка: R, r, h, фаски c1 (наружная) и c2 (внутренняя) верхнего торца.
KitCase bushingKit() {
    KitCase c;
    c.base = "bushing";
    c.part = referencePart("bushing with chamfers");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return circleEdge(m, {0, 0, 0}, 25); }, "1,6", 0.5}};
    c.props = {"РД.10.008", "Втулка", "БрО5Ц5С5 ГОСТ 613-79", 8800.0};
    c.size = {50, 50, 40};
    c.sizeOf = [](const Values& v) { return Vec3{2 * v.at("R"), 2 * v.at("R"), v.at("h")}; };
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 0, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        diameter(s, "D", "T", circ(m, {0, 0, 38}, 25), 45);  // кромка фаски — видимый очерк
        diameter(s, "d", "T", circ(m, {0, 0, 38.5}, 15), 135);
        s.dimensions.push_back(dimension("h", "F", DimensionType::Vertical,
                                         {circ(m, {0, 0, 0}, 25, AnchorKind::Start), circ(m, {0, 0, 40}, 23, AnchorKind::Start)}, 14));
        s.dimensions.push_back(dimension("c1", "F", DimensionType::Vertical,
                                         {circ(m, {0, 0, 38}, 25, AnchorKind::Start), circ(m, {0, 0, 40}, 23, AnchorKind::Start)}, -10));
        // Фаска отверстия на разрезе: ширина по радиусу между цилиндром r и кромкой r + c2 на торце.
        const auto bore = cylinderFace(m, 15, {0, 0, 0}, {0, 0, 1});
        const auto top = planeFace(m, {20, 0, 40}, {0, 0, 1});
        s.dimensions.push_back(dimension("c2", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, bore, {15, 20}),
                                          onSection(m, ElementKind::Face, top, {16.5, 40})},
                                         12));
    };
    c.expected = {{"D", [](const Values& v) { return 2 * v.at("R"); }}, {"d", [](const Values& v) { return 2 * v.at("r"); }},
                  param("h", "h", true, false), param("c1", "c1", true, false), param("c2", "c2", true, true)};
    c.change = {{"h", 50}};
    c.changedIds = {"h"};
    return c;
}

// ---- №9 опора: плита L × W × T (x от −L/2), бобышки rb высотой hb на x = ±bx.
KitCase supportKit() {
    KitCase c;
    c.base = "support";
    c.part = referencePart("support with mirrored boss");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return lineEdge(m, {-60, 0, 0}, {60, 0, 0}); }, "3,2", 0.5}};
    c.props = {"РД.10.009", "Опора", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {120, 40, 35};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T") + v.at("hb")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {-60, 0, 0}), vtx(m, {60, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {-60, 0, 0}), vtx(m, {-60, 0, 10})}, 10));
        s.dimensions.push_back(dimension("hb", "F", DimensionType::Vertical,
                                         {vtx(m, {60, 0, 10}), circ(m, {35, 20, 35}, 8, AnchorKind::Start)}, -12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {60, 0, 10}), vtx(m, {60, 40, 10})}, -12));
        s.dimensions.push_back(dimension("B", "T", DimensionType::Horizontal,
                                         {circ(m, {-35, 20, 35}, 8), circ(m, {35, 20, 35}, 8)}, 22));
        diameter(s, "db", "T", circ(m, {35, 20, 35}, 8), 45);
    };
    c.expected = {param("L", "L", true, true), param("T", "T", true, false), param("hb", "hb", true, false),
                  param("W", "W", true, false), {"B", [](const Values& v) { return 2 * v.at("bx"); }, true, true},
                  {"db", [](const Values& v) { return 2 * v.at("rb"); }}};
    c.change = {{"hb", 30}};
    c.changedIds = {"hb"};
    return c;
}

// ---- №10 решётка: плита L × W × T, пазы a × b от (x0, y0), шаги s1, s2, фаска c.
KitCase gridPlateKit() {
    KitCase c;
    c.base = "grid_plate";
    c.part = referencePart("grid plate with slot pattern");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 0, 8}, {150, 0, 8}); }, "1,6", 0.5},
               {"Ra2", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 1, 0}, {150, 1, 0}); }, "3,2", 0.5}};
    c.props = {"РД.10.010", "Решётка", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {150, 100, 8};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {0, 100, 0}), vtx(m, {0, 100, 8})}, 10));
        s.dimensions.push_back(dimension("L", "T", DimensionType::Horizontal, {vtx(m, {0, 100, 8}), vtx(m, {150, 100, 8})}, 12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {150, 0, 8}), vtx(m, {150, 100, 8})}, -12));
        s.dimensions.push_back(dimension("x0", "T", DimensionType::Horizontal, {vtx(m, {0, 0, 8}), vtx(m, {20, 20, 8})}, -10));
        s.dimensions.push_back(dimension("a", "T", DimensionType::Horizontal, {vtx(m, {20, 20, 8}), vtx(m, {40, 20, 8})}, -10));
        s.dimensions.push_back(dimension("s1", "T", DimensionType::Horizontal, {vtx(m, {20, 70, 8}), vtx(m, {50, 70, 8})}, 30));
        s.dimensions.push_back(dimension("y0", "T", DimensionType::Vertical, {vtx(m, {0, 0, 8}), vtx(m, {20, 20, 8})}, 10));
        s.dimensions.push_back(dimension("b", "T", DimensionType::Vertical, {vtx(m, {110, 20, 8}), vtx(m, {110, 30, 8})}, -20));
        s.dimensions.push_back(dimension("s2", "T", DimensionType::Vertical, {vtx(m, {110, 20, 8}), vtx(m, {110, 45, 8})}, -30));
    };
    c.expected = {param("T", "T", true, false),  param("L", "L", true, true),   param("W", "W", true, false),
                  param("x0", "x0", true, true), param("a", "a", true, true),   param("s1", "s1", true, true),
                  param("y0", "y0", true, false), param("b", "b", true, false), param("s2", "s2", true, false)};
    c.change = {{"L", 170}};
    c.changedIds = {"L"};
    return c;
}

// ---- №11 литая бобышка: квадрат a, высота h, уклон α боковых граней от нижней грани.
double draftTop(const Values& v) { return v.at("a") - 2 * v.at("h") * std::tan(v.at("al") * kPiKit / 180); }

KitCase draftedBossKit() {
    KitCase c;
    c.base = "drafted_boss";
    c.part = referencePart("cast boss with draft");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) {
                   const double k = 20 * std::tan(5 * kPiKit / 180);  // смещение верхних кромок
                   return lineEdge(m, {k, k, 20}, {40 - k, k, 20}, 1e-5);
               }, "1,6", 0.5},
               {"Ra2", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 0, 0}, {40, 0, 0}); }, "3,2", 0.5}};
    c.props = {"РД.10.011", "Бобышка", "СЧ 20 ГОСТ 1412-85", 7100.0};
    c.size = {40, 40, 20};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("a"), v.at("a"), v.at("h")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        const double k = 20 * std::tan(5 * kPiKit / 180);  // смещение верхних кромок
        s.dimensions.push_back(dimension("a", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {40, 0, 0})}, -12));
        s.dimensions.push_back(dimension("h", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {k, k, 20}, 1e-5)}, 12));
        // Размер верхней грани a' = a − 2h·tg α (ГОСТ 2.307, п. 2.18 — размер по уклону задан моделью).
        s.dimensions.push_back(dimension("a2", "T", DimensionType::Horizontal,
                                         {vtx(m, {k, 40 - k, 20}, 1e-5), vtx(m, {40 - k, 40 - k, 20}, 1e-5)}, 10));
        s.dimensions.push_back(dimension("b", "T", DimensionType::Vertical, {vtx(m, {40, 0, 0}), vtx(m, {40, 40, 0})}, -12));
    };
    c.expected = {param("a", "a", true, true), param("h", "h", true, false), {"a2", draftTop, true, true},
                  param("b", "a", true, false)};
    c.change = {{"al", 8}};
    c.changedIds = {"a2"};
    return c;
}

// ---- №12 плита с ручкой: плита L × W × T, ручка-труба r (вверх Hg, четверть дуги Rb), M8.
KitCase sweptGripKit() {
    KitCase c;
    c.base = "swept_grip";
    c.part = referencePart("plate with swept grip");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 0, 0}, {80, 0, 0}); }, "3,2", 0.5}};
    c.props = {"РД.10.012", "Плита с ручкой", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {80, 40, 59};
    c.sizeOf = [](const Values& v) {
        return Vec3{v.at("L"), v.at("W"), v.at("T") + v.at("Hg") + v.at("Rb") + v.at("r")};
    };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {80, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {80, 0, 0}), vtx(m, {80, 0, 10})}, -10));
        // Ось прямого участка ручки — ось цилиндрической грани (ГОСТ 2.307, привязка к оси).
        const auto grip = anchorOn(m, ElementKind::Face, cylinderFace(m, 4, {20, 20, 0}, {0, 0, 1}), AnchorKind::Center);
        s.dimensions.push_back(dimension("gx", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 10}), grip}, 8));
        // Вынос Rb: от оси прямого участка до торца ручки (на главном виде торец — отрезок x = gx + Rb,
        // любая точка окружности торца). Высота оси торца T + Hg + Rb — на виде слева, где торец —
        // окружность в натуральную величину.
        s.dimensions.push_back(dimension("Rb", "F", DimensionType::Horizontal,
                                         {grip, circ(m, {40, 20, 55}, 4, AnchorKind::Start)}, 10));
        s.dimensions.push_back(dimension("Hz", "L", DimensionType::Vertical, {vtx(m, {80, 40, 0}), circ(m, {40, 20, 55}, 4)}, 14));
        diameter(s, "dr", "L", circ(m, {40, 20, 55}, 4), 45);
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {80, 0, 10}), vtx(m, {80, 40, 10})}, -12));
        s.dimensions.push_back(dimension("hx", "T", DimensionType::Horizontal, {vtx(m, {0, 0, 10}), circ(m, {60, 20, 10}, 3.375)}, -12));
    };
    c.expected = {param("L", "L", true, true),
                  param("T", "T", true, false),
                  param("gx", "gx", true, true),
                  {"Hz", [](const Values& v) { return v.at("T") + v.at("Hg") + v.at("Rb"); }, true, false},
                  param("Rb", "Rb", true, true),
                  {"dr", [](const Values& v) { return 2 * v.at("r"); }},
                  param("W", "W", true, false),
                  param("hx", "hx", true, true)};
    c.change = {{"Hg", 35}};
    c.changedIds = {"Hz"};
    return c;
}

// ---- №13 уголок: основание 40 × 20 × T, стенка T × 20 × 40, ребро t до (Lr, Hr), бобышка a → b
// высотой hb на x = bx, M6.
KitCase ribbedBracketKit() {
    KitCase c;
    c.base = "ribbed_bracket";
    c.part = referencePart("ribbed bracket with lofted boss");
    c.rough = {{"Ra1", "F", [](const ModelSnapshot& m) { return lineEdge(m, {0, 0, 0}, {40, 0, 0}); }, "3,2", 0.5}};
    c.props = {"РД.10.013", "Уголок", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {40, 20, 40};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {40, 0, 0}), vtx(m, {40, 0, 5})}, -10));
        s.dimensions.push_back(dimension("hb", "F", DimensionType::Vertical, {vtx(m, {40, 0, 5}), vtx(m, {35.5, 6.5, 13})}, -20));
        s.dimensions.push_back(dimension("Lr", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {22, 9, 5})}, -12));
        s.dimensions.push_back(dimension("Hr", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {5, 9, 25})}, 12));
        s.dimensions.push_back(dimension("a", "T", DimensionType::Horizontal, {vtx(m, {27, 5, 5}), vtx(m, {37, 5, 5})}, -10));
        s.dimensions.push_back(dimension("b", "T", DimensionType::Horizontal, {vtx(m, {28.5, 13.5, 13}), vtx(m, {35.5, 13.5, 13})}, 12));
        s.dimensions.push_back(dimension("bx", "T", DimensionType::Horizontal, {vtx(m, {0, 20, 40}), circ(m, {32, 10, 13}, 2.5)}, 22));
        s.dimensions.push_back(dimension("t", "T", DimensionType::Vertical, {vtx(m, {22, 9, 5}), vtx(m, {22, 11, 5})}, 14));
    };
    c.expected = {param("T", "T", true, false), param("hb", "hb", true, false), param("Lr", "Lr", true, true),
                  param("Hr", "Hr", true, false), param("a", "a", true, true),  param("b", "b", true, true),
                  param("bx", "bx", true, true), param("t", "t", true, false)};
    c.change = {{"Lr", 26}};
    c.changedIds = {"Lr"};
    return c;
}

// Деталь комплекта найдена среди эталонных деталей модели (иначе построитель — пустой), затем
// полный комплект.
void run(KitCase c) {
    ASSERT_FALSE(c.part.name.empty()) << c.base << ": reference part not found";
    ASSERT_TRUE(c.part.build && c.part.volume) << c.base;
    runKit(std::move(c));
}

}  // namespace

TEST(DrawingReferenceKits, Cover) { run(coverKit()); }
TEST(DrawingReferenceKits, Housing) { run(housingKit()); }
TEST(DrawingReferenceKits, CounterboredPlate) { run(counterboredPlateKit()); }
TEST(DrawingReferenceKits, Pulley) { run(pulleyKit()); }
TEST(DrawingReferenceKits, Bushing) { run(bushingKit()); }
TEST(DrawingReferenceKits, Support) { run(supportKit()); }
TEST(DrawingReferenceKits, GridPlate) { run(gridPlateKit()); }
TEST(DrawingReferenceKits, DraftedBoss) { run(draftedBossKit()); }
TEST(DrawingReferenceKits, SweptGrip) { run(sweptGripKit()); }
TEST(DrawingReferenceKits, RibbedBracket) { run(ribbedBracketKit()); }
