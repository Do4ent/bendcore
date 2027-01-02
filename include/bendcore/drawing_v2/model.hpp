#pragma once

// 2D-модель чертежа: лист, слои, примитивы. Единицы — мм листа.

#include <bendcore/drawing_v2/common.hpp>
#include <bendcore/drawing_v2/line_types.hpp>
#include <bendcore/drawing_v2/sheet.hpp>
#include <bendcore/drawing_v2/text_font.hpp>

#include <array>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace bendcore::drawing_v2 {

struct LineSeg {
    Point2 a;
    Point2 b;
};

// Дуга окружности против часовой стрелки от startDeg до endDeg (градусы, от оси X).
struct Arc {
    Point2 center;
    double radius = 0.0;
    double startDeg = 0.0;
    double endDeg = 90.0;
};

struct Circle {
    Point2 center;
    double radius = 0.0;
};

struct Polyline {
    std::vector<Point2> points;
    bool closed = false;
};

enum class HAlign { Left, Center, Right };
// Baseline — по линии основания строки; Middle — середина высоты прописных; Top — верх
// прописных букв.
enum class VAlign { Baseline, Middle, Top };

// Высоты шрифта по ГОСТ 2.304-81 (размер шрифта h — высота прописных букв, мм).
inline constexpr std::array<double, 7> kGostTextHeights = {2.5, 3.5, 5.0, 7.0, 10.0, 14.0, 20.0};

// Угол наклона букв шрифта с наклоном к основанию строки (ГОСТ 2.304).
inline constexpr double kGostTextSlantDeg = 75.0;

struct Text {
    Point2 position;  // точка привязки (по h/v выравниванию)
    std::string utf8;
    double height = 3.5;       // h из kGostTextHeights
    double rotationDeg = 0.0;  // поворот строки против часовой стрелки
    bool slanted = true;       // наклон 75° к основанию строки
    // Коэффициент ширины букв 0,5…1,0 (сжатие по горизонтали; DXF — группа 41,
    // PDF — масштаб в Tm, SVG — scale). Наклон 75° при сжатии сохраняется.
    double widthFactor = 1.0;
    HAlign hAlign = HAlign::Left;
    VAlign vAlign = VAlign::Baseline;
};

// Штриховка замкнутого контура (ГОСТ 2.306-68): параллельные линии под углом angleDeg
// с шагом spacing. Контуры обрабатываются по правилу чётности (вложенный контур — отверстие).
struct Hatch {
    std::vector<std::vector<Point2>> loops;
    double angleDeg = 45.0;
    double spacing = 2.0;  // 1…10 мм (ГОСТ 2.306)
    // Shift of the lines along their normal, mm (format v9, manual hatching shift): the lines lie at
    // v = (k + 1/2) * spacing + phase from the sheet origin; 0 - as before.
    double phase = 0.0;
};

// Залитый выпуклый многоугольник: стрелки размерных линий (ГОСТ 2.307), треугольник
// обозначения базы (ГОСТ 2.308), точка на конце линии-выноски (ГОСТ 2.316). 3…64 вершины,
// выпуклый, ненулевой площади. DXF — SOLID (веером треугольников), SVG — polygon с заливкой,
// PDF — оператор f.
struct SolidFill {
    std::vector<Point2> points;
};

using Geometry = std::variant<LineSeg, Arc, Circle, Polyline, Text, Hatch, SolidFill>;

struct Entity {
    Geometry geometry;
    std::string layer = "0";
    LineType lineType = LineType::SolidThick;
};

// Слой чертежа. Поля после aciColor имеют значения по умолчанию, которые воспроизводят вывод
// прежних писателей: Layer{name, aci} видим, печатается, толщина — по умолчанию (DXF 370 = -3).
struct Layer {
    std::string name;  // ASCII: буквы, цифры, '_', '-' (кириллица — в title; в файлы не пишется)
    int aciColor = 7;  // цвет AutoCAD Color Index 1…255 (для DXF)
    // Невидимый слой: DXF — слой заморожен (группа 70, бит 1) и цвет отрицателен (62); PDF и SVG
    // сущности слоя не выводят.
    bool visible = true;
    // Непечатаемый слой: DXF — группа 290 = 0; PDF и SVG (печатные формы) сущности не выводят.
    bool printable = true;
    // Толщина линий слоя по умолчанию, мм (DXF — группа 370 записи слоя; сущности несут свою
    // толщину явно, PDF и SVG берут её из типа линии).
    std::optional<double> lineWeight = std::nullopt;
    // Подпись для интерфейса (UTF-8, любые символы); в файлы чертежа не пишется.
    std::string title = "";
};

// Значение атрибута вставки (DXF ATTRIB): текст в абсолютных координатах листа (не масштабируется
// вставкой), выравнивание по левому краю и базовой линии.
struct InsertAttribute {
    std::string tag;   // ASCII: буквы, цифры, '_', '-'; уникален в пределах вставки
    std::string value; // UTF-8, без управляющих символов; пустое значение не рисуется
    Point2 position;
    double height = 3.5;       // из kGostTextHeights
    double rotationDeg = 0.0;
};

// Вставка блока: преобразование p' = position + R(rotationDeg)·(scaleX·x, scaleY·y).
struct Insert {
    std::string blockName;
    Point2 position;
    double rotationDeg = 0.0;
    double scaleX = 1.0;  // ≠ 0; отрицательный — зеркало по оси X блока
    double scaleY = 1.0;  // ≠ 0
    std::string layer = "0";
    std::vector<InsertAttribute> attributes;
};

// Блок: именованный набор примитивов и вставок ранее определённых блоков в собственной системе
// координат (начало блока — (0, 0)). Слой "0" примитива блока при вставке берётся от вставки
// (как в AutoCAD), остальные слои сохраняются.
struct BlockDef {
    std::string name;  // ASCII: буквы, цифры, '_', '-'; уникально без учёта регистра
    std::vector<Entity> entities;
    // Вложенные вставки блоков, определённых ранее (рекурсия невозможна по построению: блок
    // может ссылаться только на уже добавленные блоки, на себя — нет). Атрибутов во вложенных
    // вставках нет.
    std::vector<Insert> inserts;
};

class Drawing {
public:
    // s — толщина сплошной толстой основной линии, 0,5…1,4 мм (ГОСТ 2.303).
    static Result<Drawing> create(Sheet sheet, double s = 0.5);

    const Sheet& sheet() const { return sheet_; }
    double mainThickness() const { return s_; }

    // Слой "0" существует всегда. Повторное имя — ошибка.
    Status addLayer(Layer layer);
    const std::vector<Layer>& layers() const { return layers_; }
    const Layer* findLayer(const std::string& name) const;
    // Замена свойств существующего слоя (имя и существование проверяются как в addLayer).
    Status setLayer(const Layer& layer);

    // Блоки и вставки. Блок: имя уникально (без учёта регистра), слои примитивов существуют,
    // примитивы проходят те же проверки, что и add; вложенные вставки — только блоков, добавленных
    // ранее. Вставка: блок существует, слой существует, конечные значения, масштаб ≠ 0; блок с
    // дугами, окружностями или текстом — только равномерный масштаб (|scaleX| = |scaleY|), с текстом
    // — без зеркала (scaleX·scaleY > 0), иначе PDF и SVG не могли бы развернуть вставку точно так,
    // как её читает CAD. Вставки выводятся после примитивов листа в порядке добавления.
    Status addBlock(BlockDef block);
    const std::vector<BlockDef>& blocks() const { return blocks_; }
    const BlockDef* findBlock(const std::string& name) const;
    Status addInsert(Insert insert);
    const std::vector<Insert>& inserts() const { return inserts_; }

    // Замена параметров типа линии; проверяется на диапазоны ГОСТ 2.303.
    Status setLineTypeSpec(const LineTypeSpec& spec);
    const LineTypeSpec& lineTypeSpec(LineType type) const;
    // Толщина линии данного типа в мм.
    double lineWidth(LineType type) const;

    // Проверяет и добавляет примитив. Проверки: конечные координаты, слой существует,
    // радиусы > 0, полилиния ≥ 2 точек (замкнутая ≥ 3), текст — корректный UTF-8 без
    // управляющих символов, высотой из ряда ГОСТ 2.304 и коэффициентом ширины 0,5…1,0, штриховка — тонкой линией,
    // шаг 1…10 мм, контуры ≥ 3 точек; разомкнутая линия — только отрезок длиной 8…20 мм.
    Status add(Entity entity);
    const std::vector<Entity>& entities() const { return entities_; }
    // Removes the primitives from index `first` on and returns them (to be changed and added again with add()).
    std::vector<Entity> takeEntities(std::size_t first);

    // Шрифт текста при экспорте: TrueType (по умолчанию у листа, созданного напрямую) или
    // однолинейный шрифт типа Б ГОСТ 2.304 (документ чертежа — по умолчанию,
    // DrawingSettings::textFont). Метрики для раскладки задаются отдельно (TextMetrics).
    TextFont textFont() const { return textFont_; }
    void setTextFont(TextFont font) { textFont_ = font; }

private:
    Drawing(Sheet sheet, double s);

    Sheet sheet_;
    double s_;
    std::vector<Layer> layers_;
    std::map<LineType, LineTypeSpec> specs_;
    std::vector<Entity> entities_;
    std::vector<BlockDef> blocks_;
    std::vector<Insert> inserts_;
    TextFont textFont_ = TextFont::TrueType;
};

// Сплошная волнистая линия от a до b: синусоида с амплитудой amplitude и длиной волны
// wavelength, аппроксимированная ломаной (32 точки на волну; число волн округляется до
// целого, чтобы концы лежали точно в a и b).
Result<Polyline> makeWavyLine(Point2 a, Point2 b, double amplitude = 1.0,
                              double wavelength = 8.0);

// Сплошная тонкая линия с изломами от a до b: count изломов, равномерно расположенных
// по длине; каждый излом — зигзаг шириной zigWidth вдоль линии и высотой ±zigHeight/2.
Result<Polyline> makeZigzagLine(Point2 a, Point2 b, int count = 1, double zigHeight = 5.0,
                                double zigWidth = 4.0);

// Отрезки штриховки после отсечения контурами (правило чётности). Линии проходят через
// точки (k + 1/2)·spacing по нормали к направлению штриховки от начала координат листа,
// поэтому соседние области одной детали штрихуются согласованно.
Result<std::vector<LineSeg>> hatchSegments(const Hatch& hatch);

}  // namespace bendcore::drawing_v2
