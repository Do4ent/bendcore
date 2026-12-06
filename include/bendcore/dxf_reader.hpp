#pragma once

// Чтение DXF (ASCII): заголовок ($ACADVER, $INSUNITS, $DWGCODEPAGE), таблица слоёв и
// примитивы LINE, ARC, CIRCLE, LWPOLYLINE (с выпуклостью), POLYLINE/VERTEX (2D), SPLINE
// (B-сплайн/NURBS по управляющим точкам или по определяющим точкам), TEXT, MTEXT раздела ENTITIES. Координаты возвращаются в единицах файла; перевод в мм —
// scaleToMillimeters. Описание, ограничения и правила: docs/drawing/DXF_IMPORT.md.

#include <bendcore/kernel/result.hpp>

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::dxf {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

struct Point2D {
    double x = 0.0;
    double y = 0.0;
};

// Общие свойства примитива. color — ACI: 256 = BYLAYER, 0 = BYBLOCK.
struct EntityProps {
    std::string layer = "0";
    int color = 256;
    std::string linetype = "BYLAYER";
    bool paper_space = false;  // группа 67 = 1
    std::string handle;        // группа 5
};

struct Line {
    EntityProps props;
    Point2D start;
    Point2D end;
};

struct Circle {
    EntityProps props;
    Point2D center;
    double radius = 0.0;
};

// Дуга против часовой стрелки (в мировой СК, вид сверху) от start_deg до end_deg.
struct Arc {
    EntityProps props;
    Point2D center;
    double radius = 0.0;
    double start_deg = 0.0;
    double end_deg = 0.0;
};

// Вершина полилинии. bulge — выпуклость сегмента от этой вершины к следующей:
// tg(θ/4), θ — центральный угол дуги, знак «+» — против часовой стрелки; 0 — отрезок.
struct PolylineVertex {
    Point2D point;
    double bulge = 0.0;
};

struct Polyline {
    EntityProps props;
    std::vector<PolylineVertex> vertices;
    bool closed = false;
    bool lightweight = true;  // LWPOLYLINE (true) или POLYLINE/VERTEX (false)
};

struct Text {
    EntityProps props;
    bool multiline = false;  // MTEXT
    // Текст в UTF-8: \U+XXXX и коды %%c/%%d/%%p раскрыты; в MTEXT абзацы \P → '\n',
    // коды форматирования удалены.
    std::string value;
    Point2D insertion;            // группа 10
    std::optional<Point2D> alignment;  // TEXT: группа 11 (только при выравнивании ≠ влево/по базе)
    double height = 0.0;          // группа 40
    double rotation_deg = 0.0;    // TEXT: 50; MTEXT: 50 или направление 11/21
    double width_factor = 1.0;    // TEXT: 41
    double oblique_deg = 0.0;     // TEXT: 51
    int h_justify = 0;            // TEXT: 72
    int v_justify = 0;            // TEXT: 73
    int attachment = 1;           // MTEXT: 71 (1 — верх-лево … 9 — низ-право)
    std::string style = "STANDARD";
};

// SPLINE: B-сплайн или NURBS в мировой СК (Z отбрасывается). Задан управляющими точками
// (10/20) с узлами (40) и весами (41) или только определяющими точками (11/21) с
// необязательными касательными на концах (12/22, 13/23). Кривая — splineCurve.
struct Spline {
    EntityProps props;
    int flags = 0;   // 70: 1 — замкнутый, 2 — периодический, 4 — рациональный, 8 — плоский, 16 — линейный
    int degree = 3;  // 71
    std::vector<double> knots;            // 40
    std::vector<double> weights;          // 41; пусто — все веса 1
    std::vector<Point2D> control_points;  // 10/20
    std::vector<Point2D> fit_points;      // 11/21
    std::optional<Point2D> start_tangent;  // 12/22 (направление)
    std::optional<Point2D> end_tangent;    // 13/23 (направление)
    double knot_tolerance = 1e-10;     // 42
    double control_tolerance = 1e-10;  // 43
    double fit_tolerance = 1e-10;      // 44

    bool closed() const { return (flags & 1) != 0; }
    bool periodic() const { return (flags & 2) != 0; }
    bool rational() const { return (flags & 4) != 0; }
};

// NURBS-кривая в зажатом виде: кратность крайних узлов degree + 1, концы кривой — первый и
// последний полюса; knots.size() == poles.size() + degree + 1. Область параметра —
// [knots[degree], knots[poles.size()]].
struct NurbsCurve {
    int degree = 3;
    std::vector<double> knots;
    std::vector<Point2D> poles;
    std::vector<double> weights;  // пусто — нерациональная (все веса 1)

    double first() const { return knots[std::size_t(degree)]; }
    double last() const { return knots[poles.size()]; }
};

struct Layer {
    std::string name;
    int color = 7;  // ACI; отрицательный — слой выключен
    std::string linetype = "CONTINUOUS";
    bool frozen = false;  // флаг 70 & 1
    bool locked = false;  // флаг 70 & 4
};

struct Document {
    std::string version;   // $ACADVER, например "AC1015"
    std::string codepage;  // $DWGCODEPAGE
    int insunits = 0;      // $INSUNITS (0 — без единиц, если переменной нет)
    std::vector<Layer> layers;
    std::vector<Line> lines;
    std::vector<Circle> circles;
    std::vector<Arc> arcs;
    std::vector<Polyline> polylines;
    std::vector<Spline> splines;  // только сплайны, для которых splineCurve успешна
    std::vector<Text> texts;
    // Примитивы раздела ENTITIES, которые не читаются: тип → число (например
    // "INSERT", "ARC (OCS)" — дуга в наклонной плоскости, "SPLINE (invalid)" — сплайн с
    // несогласованными данными, причина — в warnings).
    std::map<std::string, int> skipped;
    // Отклонения, при которых данные прочитаны с потерей (например, Z ≠ 0 отброшена).
    std::vector<std::string> warnings;

    std::size_t entity_count() const {
        return lines.size() + circles.size() + arcs.size() + polylines.size() + splines.size() + texts.size();
    }
    const Layer* find_layer(const std::string& name) const;
};

// Разбор текста DXF. Ошибки: ParseError (нечётное число строк, нечисловое значение
// числовой группы, незакрытая секция, нет SECTION), Unsupported (двоичный DXF).
Result<Document> parseDxf(std::string_view text);

// Чтение файла: IoError, если файл не открывается; затем parseDxf.
Result<Document> readDxfFile(const std::string& path);

// Расширение .dxf (без учёта регистра).
bool isDxfPath(const std::string& path);

// Миллиметров в одной единице $INSUNITS; пусто для 0 (без единиц) и неизвестных кодов.
std::optional<double> millimetersPerUnit(int insunits);

// Копия документа в мм: координаты (в том числе управляющие и определяющие точки сплайнов),
// радиусы, высоты текста умножены на коэффициент
// millimetersPerUnit; insunits = 4. Ошибка InvalidInput, если единицы не заданы.
Result<Document> scaleToMillimeters(const Document& doc);

// Дуга сегмента полилинии p1 → p2 с выпуклостью bulge ≠ 0.
struct BulgeArc {
    Point2D center;
    double radius = 0.0;
    double start_deg = 0.0;  // угол точки p1 от центра, [0, 360)
    double sweep_deg = 0.0;  // > 0 — против часовой стрелки, < 0 — по часовой
};
// Ошибка InvalidInput: bulge = 0 или p1 совпадает с p2.
Result<BulgeArc> bulgeToArc(Point2D p1, Point2D p2, double bulge);

// Кривая сплайна в зажатом виде (docs/drawing/DXF_IMPORT.md, «SPLINE»):
// * по управляющим точкам — узлы из файла (без узлов — равномерный зажатый вектор), веса,
//   если заданы; незажатый (в том числе периодический) узловой вектор приводится к зажатому
//   вставкой узлов (алгоритм Бёма) на границах области [U_p, U_{m−p}] — кривая не меняется;
// * по определяющим точкам — кубическая интерполяция как в AutoCAD/BricsCAD (и в ezdxf
//   fit_points_to_cad_cv): параметры по длинам хорд, «естественные» узлы, на концах —
//   касательные 12/13 (если заданы обе; модуль — суммарная длина хорд) или C''=0.
// Ошибка InvalidInput: степень < 1, мало точек, число узлов ≠ полюсы + степень + 1, узлы
// убывают, веса не положительны или их число ≠ числу полюсов, совпадающие определяющие точки.
Result<NurbsCurve> splineCurve(const Spline& spline);

// Точка кривой при параметре u (вне области — ближайший конец). Алгоритм де Бура в
// однородных координатах.
Point2D evaluate(const NurbsCurve& curve, double u);

// Ломаная по кривой: каждый ненулевой интервал узлов делится пополам, пока отклонение
// середины дуги от хорды больше tolerance (не меньше 4 отрезков на интервал, глубина ≤ 16).
// Первая и последняя точки — концы кривой.
std::vector<Point2D> flatten(const NurbsCurve& curve, double tolerance);

}  // namespace bendcore::dxf
