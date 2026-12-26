// Комплекты чертежей эталонных деталей №14–26 (docs/modeling/REFERENCE_PARTS.md, фаза 2) —
// продолжение комплектов №1–13 (test_drawing_document_parts.cpp, test_drawing_document_reference_kits.cpp).
// Деталь строится документом детали теми же построителями, что и в тесте модели
// (tests/modeling/reference_parts_phase2.cpp — одна копия на оба теста), объём сверяется с
// аналитической формулой. Чертёж и проверки — как у комплектов №4–13 (reference_kit_support.cpp,
// runKit): главный вид, вид сверху, вид слева (ГОСТ 2.305, п. 5.1), изометрия (ГОСТ 2.317), у
// деталей с внутренними полостями или каналами — разрез (ГОСТ 2.305, разд. 6); 4–9 размеров
// (ГОСТ 2.307) — параметры модели или выражения из параметров; шероховатость обработанных
// поверхностей и «остальное» (ГОСТ 2.309); основная надпись (ГОСТ 2.104, форма 1), технические
// требования (ГОСТ 2.316); масса = объём · плотность; экспорт PDF/DXF/SVG; изменение параметра
// → новые значения размеров.

#include "reference_kit_support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

using namespace kittest;

namespace {

const double kRad = kPiKit / 180.0;

const char* const kSteel = "Сталь 20 ГОСТ 1050-2013";
const char* const kAluminium = "Алюминиевый сплав АК12 ГОСТ 1583-93";
const char* const kCopper = "Медь М1 ГОСТ 859-2014";
const char* const kCastIron = "СЧ 20 ГОСТ 1412-85";

// Шероховатость по ребру-отрезку между двумя вершинами и по ребру-окружности.
Rough onLine(const std::string& id, const std::string& view, Vec3 a, Vec3 b, const std::string& ra, double at = 0.5,
             double tol = 1e-6) {
    return {id, view, [=](const ModelSnapshot& m) { return lineEdge(m, a, b, tol); }, ra, at};
}
Rough onCircle(const std::string& id, const std::string& view, Vec3 c, double r, const std::string& ra, double at = 0.5,
               double tol = 1e-6) {
    return {id, view, [=](const ModelSnapshot& m) { return circleEdge(m, c, r, tol); }, ra, at};
}

// Свойства модели: плотность — материала детали эталонного набора.
ModelProperties props(const ReferencePart& p, const char* designation, const char* name, const char* material) {
    return {designation, name, material, p.density};
}

// ---- №14 литой корпус: L × W × H, уклон al боковых граней от нижней грани, оболочка t без верха,
// отверстие d в дне в точке (hx, W/2).
KitCase castHousingKit() {
    KitCase c;
    c.base = "cast_housing";
    c.part = referencePart("cast housing with drafts and shell");
    c.props = props(c.part, "РД.10.014", "Корпус литой", kAluminium);
    c.size = {80, 60, 35};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("H")}; };
    // Разрез А–А плоскостью y = W/2 через отверстие в дне (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 30, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        const double k = 35 * std::tan(3 * kRad);  // смещение верхних кромок наружной стенки
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {80, 0, 0})}, -12));
        s.dimensions.push_back(dimension("H", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {k, k, 35}, 1e-4)}, 12));
        // Ширина по верхней кромке — размер, заданный моделью через уклон: L − 2·H·tg α.
        s.dimensions.push_back(dimension("a2", "T", DimensionType::Horizontal,
                                         {vtx(m, {k, k, 35}, 1e-4), vtx(m, {80 - k, k, 35}, 1e-4)}, 10));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {80, 0, 0}), vtx(m, {80, 60, 0})}, -12));
        s.dimensions.push_back(dimension("hx", "T", DimensionType::Horizontal, {vtx(m, {0, 60, 0}), circ(m, {30, 30, 4}, 4)}, -12));
        diameter(s, "d", "T", circ(m, {30, 30, 4}, 4), 45);
        // Толщина дна на разрезе: внутренняя грань дна z = t и наружная z = 0 (вид разреза: x = x, y = z).
        const auto floorIn = planeFace(m, {60, 30, 4}, {0, 0, 1});
        const auto floorOut = planeFace(m, {60, 30, 0}, {0, 0, 1});
        s.dimensions.push_back(dimension("t", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, floorIn, {60, 4}),
                                          onSection(m, ElementKind::Face, floorOut, {60, 0})},
                                         -10));
    };
    c.rough = {onLine("Ra1", "F", {1.8343, 1.8343, 35}, {78.1657, 1.8343, 35}, "1,6", 0.5, 1e-3),
               onLine("Ra2", "F", {0, 0, 0}, {80, 0, 0}, "3,2")};
    c.expected = {param("L", "L", true, true), param("H", "H", true, false),
                  {"a2", [](const Values& v) { return v.at("L") - 2 * 35 * std::tan(v.at("al") * kRad); }, true, true},
                  param("W", "W", true, false), param("hx", "hx", true, true), param("d", "d"), param("t", "t", true, false)};
    c.change = {{"L", 100}};
    c.changedIds = {"L"};
    return c;
}

// ---- №15 угольник с рёбрами: основание A × W × T, стенка T × W × B, два ребра t до (Lr, Hr),
// отверстие d в основании в точке (hx, W/2).
KitCase stiffenedBracketKit() {
    KitCase c;
    c.base = "stiffened_bracket";
    c.part = referencePart("bracket with stiffening ribs");
    c.props = props(c.part, "РД.10.015", "Угольник с рёбрами", kSteel);
    c.size = {60, 40, 50};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("A"), v.at("W"), v.at("B")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("A", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {60, 0, 0})}, -12));
        s.dimensions.push_back(dimension("B", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {0, 0, 50})}, 12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {60, 0, 0}), vtx(m, {60, 0, 6})}, -10));
        s.dimensions.push_back(dimension("Lr", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {35, 4, 6})}, -26));
        s.dimensions.push_back(dimension("Hr", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {6, 4, 30})}, 26));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {60, 0, 0}), vtx(m, {60, 40, 0})}, -12));
        s.dimensions.push_back(dimension("t", "T", DimensionType::Vertical, {vtx(m, {35, 4, 6}), vtx(m, {35, 8, 6})}, -14));
        s.dimensions.push_back(dimension("hx", "T", DimensionType::Horizontal, {vtx(m, {0, 40, 0}), circ(m, {45, 20, 6}, 4.5)}, 12));
        diameter(s, "d", "T", circ(m, {45, 20, 6}, 4.5), 45);
    };
    c.rough = {onLine("Ra1", "F", {0, 0, 0}, {60, 0, 0}, "3,2"), onLine("Ra2", "F", {0, 0, 50}, {6, 0, 50}, "1,6")};
    c.expected = {param("A", "A", true, true),  param("B", "B", true, false), param("T", "T", true, false),
                  param("Lr", "Lr", true, true), param("Hr", "Hr", true, false), param("W", "W", true, false),
                  param("t", "t", true, false), param("hx", "hx", true, true), param("d", "d")};
    c.change = {{"Lr", 40}};
    c.changedIds = {"Lr"};
    return c;
}

// ---- №16 патрубок на фланце: кольцо R/r по траектории — вверх L1, четверть дуги Rb, вдоль X L2;
// фланец Rf × hf под ним, сверление r на глубину hf.
KitCase bentTubeKit() {
    KitCase c;
    c.base = "bent_tube";
    c.part = referencePart("bent tube on flange");
    c.props = props(c.part, "РД.10.016", "Патрубок", kCopper);
    c.size = {80, 30, 66};
    c.sizeOf = [](const Values& v) {
        return Vec3{v.at("Rf") + v.at("Rb") + v.at("L2"), 2 * v.at("Rf"), v.at("hf") + v.at("L1") + v.at("Rb") + v.at("R")};
    };
    // Разрез А–А плоскостью y = 0 через ось патрубка (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 0, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        diameter(s, "Df", "T", circ(m, {0, 0, 0}, 15), 45);
        // Диаметр трубы — цилиндр сбоку на главном виде, диаметр отверстия — по линиям разреза.
        diameter(s, "D", "F", anchorOn(m, ElementKind::Face, cylinderFace(m, 6, {0, 0, 0}, {0, 0, 1}), AnchorKind::Center), 45);
        const auto bore = cylinderFaceAt(m, 4, {4, 0, 10});
        s.dimensions.push_back(dimension("d", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, bore, {-4, 10}), onSection(m, ElementKind::Face, bore, {4, 10})}, -12));
        s.dimensions.push_back(dimension("hf", "F", DimensionType::Vertical, {vtx(m, {15, 0, -5}), vtx(m, {15, 0, 0})}, -12));
        s.dimensions.push_back(dimension("L1", "F", DimensionType::Vertical, {vtx(m, {6, 0, 0}), vtx(m, {6, 0, 30})}, 12));
        // Внутренний радиус изгиба Rb − R (дуга в натуральную величину на главном виде).
        DimensionItem rin = dimension("Rin", "F", DimensionType::Radius, {circ(m, {25, 0, 30}, 19)});
        rin.def.leaderAngleDeg = 225;
        s.dimensions.push_back(rin);
        s.dimensions.push_back(dimension("L2", "F", DimensionType::Horizontal, {vtx(m, {25, 0, 49}), vtx(m, {65, 0, 49})}, -16));
    };
    c.rough = {onCircle("Ra1", "F", {0, 0, -5}, 15, "3,2"), onCircle("Ra2", "F", {65, 0, 55}, 6, "1,6")};
    c.expected = {{"Df", [](const Values& v) { return 2 * v.at("Rf"); }}, {"D", [](const Values& v) { return 2 * v.at("R"); }},
                  {"d", [](const Values& v) { return 2 * v.at("r"); }, true, true}, param("hf", "hf", true, false),
                  param("L1", "L1", true, false), {"Rin", [](const Values& v) { return v.at("Rb") - v.at("R"); }},
                  param("L2", "L2", true, true)};
    c.change = {{"L1", 40}};
    c.changedIds = {"L1"};
    return c;
}

// ---- №17 переходник: фланец Rf × hf, лофт по окружностям R1, R2, R3 на высотах h1, h2 (два
// усечённых конуса), сквозное отверстие d по оси.
KitCase loftedReducerKit() {
    KitCase c;
    c.base = "lofted_reducer";
    c.part = referencePart("lofted reducer");
    c.props = props(c.part, "РД.10.017", "Переходник", kSteel);
    c.size = {60, 60, 46};
    c.sizeOf = [](const Values& v) { return Vec3{2 * v.at("Rf"), 2 * v.at("Rf"), v.at("hf") + v.at("h1") + v.at("h2")}; };
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 0, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        diameter(s, "Df", "T", circ(m, {0, 0, 6}, 30), 45);
        diameter(s, "D1", "T", circ(m, {0, 0, 6}, 20), 135);
        diameter(s, "D2", "T", circ(m, {0, 0, 31}, 14), 90);
        diameter(s, "D3", "T", circ(m, {0, 0, 46}, 10), 225);
        diameter(s, "d", "T", circ(m, {0, 0, 46}, 5), 315);
        s.dimensions.push_back(dimension("hf", "F", DimensionType::Vertical, {vtx(m, {30, 0, 0}), vtx(m, {30, 0, 6})}, -12));
        s.dimensions.push_back(dimension("h1", "F", DimensionType::Vertical, {vtx(m, {20, 0, 6}), vtx(m, {14, 0, 31})}, -24));
        s.dimensions.push_back(dimension("h2", "F", DimensionType::Vertical, {vtx(m, {14, 0, 31}), vtx(m, {10, 0, 46})}, -24));
    };
    c.rough = {onCircle("Ra1", "F", {0, 0, 46}, 10, "1,6"), onCircle("Ra2", "F", {0, 0, 0}, 30, "3,2")};
    c.expected = {{"Df", [](const Values& v) { return 2 * v.at("Rf"); }}, {"D1", [](const Values& v) { return 2 * v.at("R1"); }},
                  {"D2", [](const Values& v) { return 2 * v.at("R2"); }}, {"D3", [](const Values& v) { return 2 * v.at("R3"); }},
                  param("d", "d"), param("hf", "hf", true, false), param("h1", "h1", true, false), param("h2", "h2", true, false)};
    c.change = {{"h1", 35}};
    c.changedIds = {"h1"};
    return c;
}

// ---- №18 корпус с резьбовыми отверстиями: блок L × W × H, оболочка t без дна, четыре отверстия
// M5 в верхней стенке с отступом e (сверление ⌀4,2 = 5 − 0,8, ГОСТ 24705).
KitCase tappedHousingKit() {
    KitCase c;
    c.base = "tapped_housing";
    c.part = referencePart("housing with tapped holes");
    c.props = props(c.part, "РД.10.018", "Корпус с резьбой", kAluminium);
    c.size = {90, 60, 30};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("H")}; };
    // Разрез А–А плоскостью y = e через оси двух отверстий (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 10, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {90, 0, 0})}, -12));
        s.dimensions.push_back(dimension("H", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {0, 0, 30})}, 12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {90, 0, 0}), vtx(m, {90, 60, 0})}, -12));
        s.dimensions.push_back(dimension("e", "T", DimensionType::Horizontal, {vtx(m, {0, 60, 30}), circ(m, {10, 50, 30}, 2.1)}, 12));
        s.dimensions.push_back(dimension("pl", "T", DimensionType::Horizontal, {circ(m, {10, 10, 30}, 2.1), circ(m, {80, 10, 30}, 2.1)}, -12));
        diameter(s, "dm", "T", circ(m, {10, 10, 30}, 2.1), 225);
        // Толщина верхней стенки на разрезе: внутренняя грань z = H − t и наружная z = H.
        const auto inner = planeFace(m, {45, 10, 25}, {0, 0, 1});
        const auto outer = planeFace(m, {45, 10, 30}, {0, 0, 1});
        s.dimensions.push_back(dimension("t", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, inner, {45, 25}),
                                          onSection(m, ElementKind::Face, outer, {45, 30})},
                                         -10));
        // Обозначение резьбы M5 (ГОСТ 2.311, п. 5) по стенке резьбового отверстия на виде сверху.
        const auto& faces = m.named->records(ElementKind::Face);
        const auto wall = std::find_if(faces.begin(), faces.end(), [](const bendcore::modeling::ElementRecord& r) {
            return r.name == "Taps:H1.Wall";  // стенка первого из четырёх резьбовых отверстий
        });
        if (wall != faces.end()) {
            ThreadNoteItem note;
            note.id = "TH1";
            note.view = "T";
            note.face = elementReference(m, ElementKind::Face, static_cast<std::uint32_t>(wall - faces.begin())).value();
            s.threadNotes.push_back(note);
        }
    };
    c.extra = [](const ComputedSheet& cs, const DxfContent& dxf) {
        ASSERT_EQ(cs.threadNotes.size(), 1u) << "thread note of the tapped holes (M5)";
        EXPECT_EQ(cs.threadNotes[0].state, annotations::DimensionState::Ok) << cs.threadNotes[0].reason;
        EXPECT_NEAR(cs.threadNotes[0].value, 5.0, 1e-9);
        EXPECT_EQ(cs.threadNotes[0].text.rfind("M5", 0), 0u) << cs.threadNotes[0].text;
        EXPECT_TRUE(hasText(dxf, cs.threadNotes[0].text)) << cs.threadNotes[0].text;
    };
    c.rough = {onLine("Ra1", "F", {0, 0, 30}, {90, 0, 30}, "3,2"), onLine("Ra2", "F", {0, 0, 0}, {90, 0, 0}, "1,6")};
    c.expected = {param("L", "L", true, true), param("H", "H", true, false), param("W", "W", true, false),
                  param("e", "e", true, true), {"pl", [](const Values& v) { return v.at("L") - 2 * v.at("e"); }, true, true},
                  {"dm", [](const Values&) { return 5.0 - 0.8; }},  // сверление под M5: D − P (ISO 261, крупный шаг)
                  param("t", "t", true, false)};
    c.change = {{"L", 110}};
    c.changedIds = {"L", "pl"};
    return c;
}

// ---- №19 составная плита (два тела): плита L × W × T, стойка r высотой T + h в (px, W/2),
// вырез c × c у угла x = L; второе тело — блок (c + 5)² × (T + 4) в вырезе.
KitCase multibodyPlateKit() {
    KitCase c;
    c.base = "multibody_plate";
    c.part = referencePart("multibody plate with body booleans");
    c.props = props(c.part, "РД.10.019", "Плита составная", kSteel);
    c.size = {85, 55, 30};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L") + 5, v.at("W") + 5, v.at("T") + v.at("h") + 2}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {80, 15, 0})}, -12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {0, 0, 8})}, 12));
        s.dimensions.push_back(dimension("h", "F", DimensionType::Vertical, {vtx(m, {0, 0, 8}), vtx(m, {31, 25, 28})}, 26));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {0, 50, 0})}, 12));
        s.dimensions.push_back(dimension("px", "T", DimensionType::Horizontal, {vtx(m, {0, 50, 0}), circ(m, {25, 25, 28}, 6)}, 12));
        diameter(s, "dr", "T", circ(m, {25, 25, 28}, 6), 135);
        s.dimensions.push_back(dimension("c", "T", DimensionType::Horizontal, {vtx(m, {65, 15, 8}), vtx(m, {80, 15, 8})}, -14));
    };
    c.rough = {onLine("Ra1", "F", {0, 0, 0}, {65, 0, 0}, "3,2"), onCircle("Ra2", "F", {25, 25, 28}, 6, "1,6")};
    c.expected = {param("L", "L", true, true), param("T", "T", true, false), param("h", "h", true, false),
                  param("W", "W", true, false), param("px", "px", true, true), {"dr", [](const Values& v) { return 2 * v.at("r"); }},
                  param("c", "c", true, true)};
    c.change = {{"h", 30}};
    c.changedIds = {"h"};
    return c;
}

// ---- №20 плита с каналом охлаждения (вырез по траектории): L × W × T, канал r от грани x = 0 на
// высоте T/2 — вдоль X на L1, дуга Rc, вдоль Y до грани y = W.
KitCase cooledPlateKit() {
    KitCase c;
    c.base = "cooled_plate";
    c.part = referencePart("plate with swept cooling channel");
    c.props = props(c.part, "РД.10.020", "Плита охлаждения", kAluminium);
    c.size = {100, 70, 16};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T")}; };
    // Разрез А–А горизонтальной плоскостью z = T/2 по оси канала (обозначение на главном виде);
    // вид разреза: x = x, y = y.
    c.section = KitCase::Section{{0, 0, 1}, {1, 0, 0}, {0, 0, 8}, "F"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {100, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {0, 0, 16})}, 12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {100, 0, 0}), vtx(m, {100, 70, 0})}, -12));
        diameter(s, "dr", "L", circ(m, {0, 20, 8}, 4), 45);
        s.dimensions.push_back(dimension("y0", "L", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), circ(m, {0, 20, 8}, 4)}, -12));
        // На разрезе: прямой участок канала (стенка y = y0 + r) от грани до начала дуги и радиус внутренней стенки дуги Rc − r.
        s.dimensions.push_back(dimension("L1", "S", DimensionType::Horizontal, {vtx(m, {0, 24, 8}), vtx(m, {50, 24, 8})}, -12));
        DimensionItem rc = dimension("Rc", "S", DimensionType::Radius, {circ(m, {50, 40, 8}, 16)});
        rc.def.leaderAngleDeg = 225;
        s.dimensions.push_back(rc);
    };
    c.rough = {onLine("Ra1", "F", {0, 0, 16}, {100, 0, 16}, "1,6"), onLine("Ra2", "F", {0, 0, 0}, {100, 0, 0}, "3,2")};
    c.expected = {param("L", "L", true, true), param("T", "T", true, false), param("W", "W", true, false),
                  {"dr", [](const Values& v) { return 2 * v.at("r"); }}, param("y0", "y0", true, true),
                  param("L1", "L1", true, true), {"Rc", [](const Values& v) { return v.at("Rc") - v.at("r"); }}};
    c.change = {{"L1", 60}};
    c.changedIds = {"L1"};
    return c;
}

// ---- №21 лоток: основание L × W × T и тонкостенный выступ (стенка t, высота h) по контуру,
// скругления r внешних вертикальных рёбер.
KitCase thinTrayKit() {
    KitCase c;
    c.base = "thin_tray";
    c.part = referencePart("thin-walled tray");
    c.props = props(c.part, "РД.10.021", "Лоток", kSteel);
    c.size = {90, 60, 24};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T") + v.at("h")}; };
    // Разрез А–А плоскостью y = W/2 (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 30, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 5, 0}), vtx(m, {90, 5, 0})}, -12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {5, 0, 24}), vtx(m, {5, 60, 24})}, 12));
        DimensionItem r = dimension("r", "T", DimensionType::Radius, {circ(m, {85, 5, 24}, 5)});
        r.def.leaderAngleDeg = -45;
        s.dimensions.push_back(r);
        // Размеры по разрезу (вид разреза: x = x, y = z): толщина основания, стенки и высота стенки.
        const auto floorIn = planeFace(m, {45, 30, 4}, {0, 0, 1});
        const auto floorOut = planeFace(m, {45, 30, 0}, {0, 0, 1});
        const auto rim = planeFace(m, {1.25, 30, 24}, {0, 0, 1});
        const auto wallOut = planeFace(m, {0, 30, 12}, {1, 0, 0});
        const auto wallIn = planeFace(m, {2.5, 30, 12}, {1, 0, 0});
        s.dimensions.push_back(dimension("T", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, floorOut, {45, 0}),
                                          onSection(m, ElementKind::Face, floorIn, {45, 4})},
                                         -12));
        s.dimensions.push_back(dimension("h", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, floorIn, {45, 4}),
                                          onSection(m, ElementKind::Face, rim, {1.25, 24})},
                                         12));
        s.dimensions.push_back(dimension("t", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, wallOut, {0, 12}),
                                          onSection(m, ElementKind::Face, wallIn, {2.5, 12})},
                                         14));
    };
    c.rough = {onLine("Ra1", "F", {5, 0, 24}, {85, 0, 24}, "1,6"), onLine("Ra2", "F", {5, 0, 0}, {85, 0, 0}, "3,2")};
    c.expected = {param("L", "L", true, true), param("W", "W", true, false), param("r", "r"), param("T", "T", true, false),
                  param("h", "h", true, false), param("t", "t", true, true)};
    c.change = {{"h", 30}};
    c.changedIds = {"h"};
    return c;
}

// ---- №22 плита с литой стойкой: плита L × W × T, стойка из круга R высотой h с уклоном al,
// сквозное отверстие d, фаска c передней верхней кромки плиты.
KitCase draftedPostKit() {
    KitCase c;
    c.base = "drafted_post";
    c.part = referencePart("plate with drafted post");
    c.props = props(c.part, "РД.10.022", "Плита со стойкой", kCastIron);
    c.size = {80, 60, 40};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T") + v.at("h")}; };
    // Разрез А–А плоскостью y = W/2 через ось стойки (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 30, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        const double top = 15 - 30 * std::tan(4 * kRad);  // радиус верхнего торца стойки
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {80, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {0, 60, 0}), vtx(m, {0, 60, 10})}, 12));
        s.dimensions.push_back(dimension("h", "F", DimensionType::Vertical, {vtx(m, {80, 60, 10}), vtx(m, {36, 30, 40})}, -12));
        s.dimensions.push_back(dimension("c", "F", DimensionType::Vertical, {vtx(m, {80, 0, 8}), vtx(m, {80, 2, 10})}, -26));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {80, 0, 0}), vtx(m, {80, 60, 0})}, -12));
        diameter(s, "D", "T", circ(m, {40, 30, 10}, 15), 45);
        diameter(s, "Dt", "T", circ(m, {40, 30, 40}, top, AnchorKind::Center), 135);
        diameter(s, "d", "T", circ(m, {40, 30, 40}, 4), 225);
    };
    c.rough = {onCircle("Ra1", "F", {40, 30, 40}, 15 - 30 * std::tan(4 * kRad), "1,6", 0.5, 1e-4),
               onLine("Ra2", "F", {0, 0, 0}, {80, 0, 0}, "3,2")};
    c.expected = {param("L", "L", true, true), param("T", "T", true, false), param("h", "h", true, false),
                  param("c", "c", true, false), param("W", "W", true, false), {"D", [](const Values& v) { return 2 * v.at("R"); }},
                  {"Dt", [](const Values& v) { return 2 * (v.at("R") - v.at("h") * std::tan(v.at("al") * kRad)); }},
                  param("d", "d")};
    c.change = {{"R", 18}};
    c.changedIds = {"D", "Dt"};
    return c;
}

// ---- №23 колпак: тело вращения (юбка R × Hs и полусфера), оболочка t без дна, фланец шириной wf
// и толщиной hfl.
KitCase revolvedCapKit() {
    KitCase c;
    c.base = "revolved_cap";
    c.part = referencePart("revolved cap with shell");
    c.props = props(c.part, "РД.10.023", "Колпак", kSteel);
    c.size = {66, 66, 45};
    c.sizeOf = [](const Values& v) {
        return Vec3{2 * (v.at("R") + v.at("wf")), 2 * (v.at("R") + v.at("wf")), v.at("Hs") + v.at("R")};
    };
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 0, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        diameter(s, "Df", "T", circ(m, {0, 0, 4}, 33), 135);
        s.dimensions.push_back(dimension("Hs", "F", DimensionType::Vertical, {vtx(m, {22, 0, 0}), vtx(m, {22, 0, 20})}, 14));
        s.dimensions.push_back(dimension("hfl", "F", DimensionType::Vertical, {vtx(m, {33, 0, 0}), vtx(m, {33, 0, 4})}, -12));
        // Размеры по разрезу (вид разреза: x = x, y = z): ширина фланца и толщина стенки колпака.
        const auto r25 = cylinderFaceAt(m, 25, {25, 0, 12});
        const auto r33 = cylinderFaceAt(m, 33, {33, 0, 2});
        const auto r22 = cylinderFaceAt(m, 22, {22, 0, 12});
        s.dimensions.push_back(dimension("D", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, r25, {-25, 12}), onSection(m, ElementKind::Face, r25, {25, 12})}, 30));
        s.dimensions.push_back(dimension("wf", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, r25, {25, 12}), onSection(m, ElementKind::Face, r33, {33, 2})},
                                         -12));
        s.dimensions.push_back(dimension("t", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, r22, {22, 12}), onSection(m, ElementKind::Face, r25, {25, 12})},
                                         14));
    };
    c.rough = {onCircle("Ra1", "F", {0, 0, 0}, 33, "3,2", 0.15), onCircle("Ra2", "F", {0, 0, 4}, 33, "1,6", 0.85)};
    c.expected = {{"D", [](const Values& v) { return 2 * v.at("R"); }, true, true},
                  {"Df", [](const Values& v) { return 2 * (v.at("R") + v.at("wf")); }}, param("Hs", "Hs", true, false), param("hfl", "hfl", true, false),
                  param("wf", "wf", true, true), param("t", "t", true, true)};
    c.change = {{"Hs", 30}};
    c.changedIds = {"Hs"};
    return c;
}

// ---- №24 вилка (зеркало тела, объединение тел): плита L × W × T, две стойки pw × (W − 10) × hp
// на расстоянии g друг от друга, отверстие d в плите на оси.
KitCase forkKit() {
    KitCase c;
    c.base = "fork";
    c.part = referencePart("fork with mirrored prong");
    c.props = props(c.part, "РД.10.024", "Вилка", kSteel);
    c.size = {70, 30, 43};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T") + v.at("hp")}; };
    // Разрез А–А плоскостью y = W/2 через ось отверстия (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 15, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {-35, 0, 0}), vtx(m, {35, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {35, 0, 0}), vtx(m, {35, 0, 8})}, -10));
        s.dimensions.push_back(dimension("hp", "F", DimensionType::Vertical, {vtx(m, {25, 5, 8}), vtx(m, {25, 5, 43})}, -12));
        s.dimensions.push_back(dimension("g", "F", DimensionType::Horizontal, {vtx(m, {-15, 5, 43}), vtx(m, {15, 5, 43})}, 10));
        s.dimensions.push_back(dimension("pw", "F", DimensionType::Horizontal, {vtx(m, {15, 5, 43}), vtx(m, {25, 5, 43})}, 24));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {35, 0, 0}), vtx(m, {35, 30, 0})}, -12));
        diameter(s, "d", "T", circ(m, {0, 15, 8}, 5), 45);
    };
    c.rough = {onLine("Ra1", "F", {-35, 0, 0}, {35, 0, 0}, "3,2"), onLine("Ra2", "F", {15, 5, 8}, {15, 5, 43}, "1,6")};
    c.expected = {param("L", "L", true, true), param("T", "T", true, false), param("hp", "hp", true, false),
                  param("g", "g", true, true), param("pw", "pw", true, true), param("W", "W", true, false), param("d", "d")};
    c.change = {{"hp", 45}};
    c.changedIds = {"hp"};
    return c;
}

// ---- №25 бункер (вырез лофтом): блок L × W × H, карман от прямоугольника a1 × b1 на верхней грани
// до a2 × b2 на глубине dp, сквозное отверстие d из дна кармана.
KitCase hopperBlockKit() {
    KitCase c;
    c.base = "hopper_block";
    c.part = referencePart("hopper block with lofted pocket");
    c.props = props(c.part, "РД.10.025", "Бункер", kSteel);
    c.size = {80, 60, 40};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("H")}; };
    // Разрез А–А плоскостью x = L/2 через ось отверстия (обозначение на главном виде); вид
    // разреза: x = −y, y = z.
    c.section = KitCase::Section{{-1, 0, 0}, {0, -1, 0}, {40, 0, 0}, "F"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {80, 0, 0})}, -12));
        s.dimensions.push_back(dimension("H", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {0, 0, 40})}, 12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {80, 0, 0}), vtx(m, {80, 60, 0})}, -12));
        s.dimensions.push_back(dimension("a1", "T", DimensionType::Horizontal, {vtx(m, {15, 12, 40}), vtx(m, {65, 12, 40})}, -10));
        s.dimensions.push_back(dimension("b1", "T", DimensionType::Vertical, {vtx(m, {15, 12, 40}), vtx(m, {15, 48, 40})}, 10));
        s.dimensions.push_back(dimension("a2", "T", DimensionType::Horizontal, {vtx(m, {28, 38, 15}), vtx(m, {52, 38, 15})}, 24));
        s.dimensions.push_back(dimension("b2", "T", DimensionType::Vertical, {vtx(m, {52, 22, 15}), vtx(m, {52, 38, 15})}, -24));
        diameter(s, "d", "T", circ(m, {40, 30, 15}, 4), 45);
        // Глубина кармана на разрезе: верхняя грань блока и дно кармана.
        const auto top = planeFace(m, {5, 5, 40}, {0, 0, 1});
        const auto floor = planeFace(m, {40, 24, 15}, {0, 0, 1});
        s.dimensions.push_back(dimension("dp", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, floor, {-24, 15}),
                                          onSection(m, ElementKind::Face, top, {-5, 40})},
                                         -12));
    };
    c.rough = {onLine("Ra1", "F", {0, 0, 40}, {80, 0, 40}, "3,2"), onLine("Ra2", "F", {0, 0, 0}, {80, 0, 0}, "1,6")};
    c.expected = {param("L", "L", true, true), param("H", "H", true, false), param("W", "W", true, false),
                  param("a1", "a1", true, true), param("b1", "b1", true, false), param("a2", "a2", true, true),
                  param("b2", "b2", true, false), param("d", "d"), param("dp", "dp", true, false)};
    c.change = {{"a1", 56}};
    c.changedIds = {"a1"};
    return c;
}

// ---- №26 ступица со штифтами (круговой массив тела, объединение): диск R0 × h, шесть штифтов rp
// высотой hp на радиусе Rp, сквозное отверстие d.
KitCase pinnedHubKit() {
    KitCase c;
    c.base = "pinned_hub";
    c.part = referencePart("hub with patterned pins");
    c.props = props(c.part, "РД.10.026", "Ступица со штифтами", kSteel);
    c.size = {80, 80, 25};
    c.sizeOf = [](const Values& v) { return Vec3{2 * v.at("R0"), 2 * v.at("R0"), v.at("h") + v.at("hp")}; };
    // Разрез А–А плоскостью y = 0 через ось и два штифта (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 0, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        diameter(s, "D0", "T", circ(m, {0, 0, 10}, 40), 45);
        diameter(s, "d", "T", circ(m, {0, 0, 10}, 8), 225);
        diameter(s, "dp", "T", circ(m, {28, 0, 25}, 4), 315);
        s.dimensions.push_back(dimension("Rp", "T", DimensionType::Horizontal, {circ(m, {0, 0, 10}, 8), circ(m, {28, 0, 25}, 4)}, 52));
        s.dimensions.push_back(dimension("h", "F", DimensionType::Vertical, {vtx(m, {40, 0, 0}), vtx(m, {40, 0, 10})}, -12));
        s.dimensions.push_back(dimension("hp", "F", DimensionType::Vertical, {vtx(m, {32, 0, 10}), vtx(m, {32, 0, 25})}, -12));
    };
    c.rough = {onCircle("Ra1", "F", {0, 0, 0}, 40, "3,2"), onCircle("Ra2", "F", {28, 0, 25}, 4, "1,6")};
    c.expected = {{"D0", [](const Values& v) { return 2 * v.at("R0"); }}, param("d", "d"),
                  {"dp", [](const Values& v) { return 2 * v.at("rp"); }}, param("Rp", "Rp", true, true),
                  param("h", "h", true, false), param("hp", "hp", true, false)};
    c.change = {{"hp", 20}};
    c.changedIds = {"hp"};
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

TEST(DrawingReferenceKits, CastHousing) { run(castHousingKit()); }
TEST(DrawingReferenceKits, StiffenedBracket) { run(stiffenedBracketKit()); }
TEST(DrawingReferenceKits, BentTube) { run(bentTubeKit()); }
TEST(DrawingReferenceKits, LoftedReducer) { run(loftedReducerKit()); }
TEST(DrawingReferenceKits, TappedHousing) { run(tappedHousingKit()); }
TEST(DrawingReferenceKits, MultibodyPlate) { run(multibodyPlateKit()); }
TEST(DrawingReferenceKits, CooledPlate) { run(cooledPlateKit()); }
TEST(DrawingReferenceKits, ThinTray) { run(thinTrayKit()); }
TEST(DrawingReferenceKits, DraftedPost) { run(draftedPostKit()); }
TEST(DrawingReferenceKits, RevolvedCap) { run(revolvedCapKit()); }
TEST(DrawingReferenceKits, Fork) { run(forkKit()); }
TEST(DrawingReferenceKits, HopperBlock) { run(hopperBlockKit()); }
TEST(DrawingReferenceKits, PinnedHub) { run(pinnedHubKit()); }
