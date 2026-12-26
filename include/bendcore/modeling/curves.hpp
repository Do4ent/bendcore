#pragma once

// Пространственные кривые детали (docs/modeling/CURVES_LEVEL2.md, этап B2a): винтовая линия и
// спираль, кривая через точки, проекционная кривая, кривая пересечения, составная кривая, линия
// разделения грани и кривая по уравнению. Функции чистые (геометрия OCCT), эталоны в тестах —
// формулы; узлы дерева построения - src/modeling/document/curve_features.cpp.
//
// Кривая в документе — проволока TopoDS_Wire (одна связная цепочка рёбер) или составное из
// проволок; ею пользуются кинематика (Sweep), массив по кривой (CurvePattern) и сами кривые.

#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/naming.hpp>

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling {

struct Sketch3DResult;

// Результат узла-кривой (PartDocument: FeatureOutput::curve, LinkedFeature::curve).
struct CurveResult {
    // TopoDS_Wire (одна связная цепочка) или TopoDS_Compound из проволок (несколько связных
    // частей: пересечение плоскости с телом из нескольких граней, проекция на несколько граней).
    TopoDS_Shape shape;
    // Рёбра кривой с именами "<узел>:E<k>" (k — порядок обхода); null, если именование не удалось.
    std::shared_ptr<const NamedShape> named;
    std::string kind;        // "helix", "spiral", "points", "projection", "intersection", "composite", "equation", "sketch3d"
    double length = 0.0;     // длина всех рёбер, мм
    bool closed = false;     // каждая связная часть замкнута
    int components = 1;      // число связных частей
    std::optional<gp_Ax1> axis;  // helix axis (direction and start point); for PartingLine it carries the pull direction
    std::shared_ptr<const Sketch3DResult> sketch3d;  // узел Sketch3D: решённые точки и диагностика связей
    double deviation = 0.0;  // кривая по уравнению: наибольшее отклонение от аналитической, мм
    // Wrap node (C1, docs/modeling/TEXT_WRAP.md): the wrapped regions of the sketch (faces of the surface,
    // normal outward, holes inside), the face they lie on, the kind of the mapping ("plane", "cylinder",
    // "cone", "extrusion", "projected") and their total area. `shape` holds the boundary edges.
    std::vector<TopoDS_Face> faces;
    TopoDS_Face support;
    std::string surface;
    double faceArea = 0.0;
};

// Длина всех рёбер формы, мм.
double curveLength(const TopoDS_Shape& shape);

// Проволоки формы-кривой в порядке обхода (одна проволока или составное).
std::vector<TopoDS_Wire> curveWires(const TopoDS_Shape& shape);

// Рёбра формы-кривой в порядке обхода проволок и вдоль обхода (ориентация ребра учтена).
std::vector<TopoDS_Edge> curveEdges(const TopoDS_Shape& shape);

// Единственная связная проволока кривой. InvalidInput, если у кривой несколько связных частей.
Result<TopoDS_Wire> singleWire(const TopoDS_Shape& shape);

// Цепочки рёбер: рёбра, концы которых совпадают в пределах tolerance (мм), собираются в
// проволоки (ShapeAnalysis_FreeBounds::ConnectEdgesToWires). Одна проволока — TopoDS_Wire,
// несколько — составное. InvalidInput: нет рёбер.
Result<TopoDS_Shape> connectEdges(const std::vector<TopoDS_Edge>& edges, double tolerance);

// Каждая связная часть кривой замкнута (концы цепочки совпадают в пределах 1e-6 габарита).
bool curveClosed(const TopoDS_Shape& shape);

// Кривая из готовой формы: проверка, цепочки, длина, замкнутость, именованные рёбра. Реализация —
// библиотека документа (curve_features.cpp): имена строит buildNamedShape.
Result<CurveResult> makeCurveResult(const std::string& featureId, const std::string& kind, const TopoDS_Shape& shape,
                                    double connectTolerance = 1e-6);

// ---------------------------------------------------------------- спираль и винтовая линия

enum class HelixDefinition {
    PitchTurns,   // шаг и число витков
    HeightPitch,  // высота и шаг
    HeightTurns,  // высота и число витков
    Spiral,       // плоская спираль Архимеда: шаг — приращение радиуса за виток, витки
};

struct HelixParams {
    HelixDefinition definition = HelixDefinition::PitchTurns;
    double radius = 10.0;   // радиус в начале (мм); Spiral: начальный радиус, 0 — от центра
    double pitch = 5.0;     // шаг вдоль оси за виток (Spiral — приращение радиуса за виток), мм
    double turns = 5.0;     // число витков
    double height = 25.0;   // высота вдоль оси, мм
    double taperAngle = 0.0;  // половина угла конуса, рад (>0 — расширяется вдоль оси); 0 — цилиндр
    bool leftHand = false;  // левая спираль
    double startAngle = 0.0;  // угол начала от оси X системы frame, рад
    gp_Ax3 frame;           // Z — ось винтовой линии, X — направление начала, начало — точка оси
    bool reversed = false;  // обход кривой от конца к началу (Spiral: от внешнего радиуса к внутреннему)
};

// Предельное число витков.
inline constexpr double kMaxHelixTurns = 1000.0;

// Точная винтовая линия: отрезок параметров цилиндра или конуса (BRepBuilderAPI_MakeEdge(Geom2d,
// Surface) и BRepLib::BuildCurves3d), для Spiral — сплайн Эрмита по точкам спирали Архимеда.
// Длина цилиндрической винтовой линии L = n * sqrt((2 pi r)^2 + p^2). InvalidInput: радиус <= 0,
// шаг <= 0, витков или высоты <= 0 или не конечные, больше kMaxHelixTurns витков, угол конуса
// вне (-80, 80) градусов, радиус конуса обращается в 0 до конца.
Result<TopoDS_Edge> helixEdge(const HelixParams& params);

// Число витков и высота, которые следуют из определения.
struct HelixSize {
    double turns = 0.0;
    double height = 0.0;
    double pitch = 0.0;
};
Result<HelixSize> helixSize(const HelixParams& params);

// ---------------------------------------------------------------- кривая через точки

// Кривая, проходящая через точки (GeomAPI_Interpolate). closed — периодическая, замкнутая. Не менее
// двух точек (трёх у замкнутой); соседние точки не совпадают (1e-7 мм); у замкнутой последняя точка
// не совпадает с первой.
Result<TopoDS_Edge> curveThroughPoints(const std::vector<gp_Pnt>& points, bool closed);

// ---------------------------------------------------------------- проекция

// Направление проекции на форму target (грани, оболочка).
struct ProjectionDirection {
    std::optional<gp_Dir> along;  // вдоль заданного направления; nullopt — по нормали к поверхности
};

// Проекция проволоки или ребра source на грани target. Вдоль направления — BRepProj_Projection (в
// обе стороны вдоль линии), по нормали — BRepOffsetAPI_NormalProjection. Результат — цепочки
// рёбер на гранях. InvalidInput: нет проекции (линия не пересекает грани).
Result<TopoDS_Shape> projectCurve(const TopoDS_Shape& source, const TopoDS_Shape& target,
                                  const ProjectionDirection& direction, double connectTolerance = 1e-5);

// Плоская неограниченная грань (квадрат со стороной 2*half вокруг origin) — цель проекции на плоскость.
TopoDS_Face planeFace(const gp_Pln& plane, const gp_Pnt& origin, double half);

// ---------------------------------------------------------------- пересечение

// Линия пересечения двух граней (BRepAlgoAPI_Section; в обеих гранях строятся pcurve).
Result<TopoDS_Shape> intersectFaces(const TopoDS_Shape& a, const TopoDS_Shape& b, double connectTolerance = 1e-6);
// Пересечение тела (граней оболочки) с плоскостью.
Result<TopoDS_Shape> intersectBodyPlane(const TopoDS_Shape& body, const gp_Pln& plane, double connectTolerance = 1e-6);

// ---------------------------------------------------------------- составная кривая

// Цепочка рёбер и кривых с проверкой связности: концы соседних рёбер совпадают в пределах
// tolerance. InvalidInput с наибольшим зазором, если цепочка разорвана или ветвится.
Result<TopoDS_Shape> compositeCurve(const std::vector<TopoDS_Edge>& edges, double tolerance);

// ---------------------------------------------------------------- линия разделения грани

// Разделение граней тела кривой (BRepFeat_SplitShape): рёбра curve, лежащие на грани (в пределах
// tolerance), делят её; замкнутый контур внутри грани вырезает новую грань. История: Modified —
// грань и её части, Generated — рёбра разделения; FeatureResult::roles — части граней "Piece<k>".
// InvalidInput: грань не из тела, кривая не лежит ни на одной из граней, грань не разделилась.
Result<FeatureResult> splitFacesByCurve(const TopoDS_Shape& body, const std::vector<TopoDS_Face>& faces,
                                        const TopoDS_Shape& curve, double tolerance = 1e-4);

// ---------------------------------------------------------------- кривая по уравнению

// Параметрическая кривая P(t), t в [tMin, tMax]; функция возвращает точку или текст ошибки.
using CurveFunction = std::function<Result<gp_Pnt>(double t)>;

struct EquationCurveParams {
    double tMin = 0.0;
    double tMax = 1.0;
    int samples = 100;        // число отрезков параметра для первого приближения
    double tolerance = 0.01;  // допустимое отклонение от аналитической кривой, мм
    bool closed = false;
};

struct EquationCurveResult {
    TopoDS_Edge edge;
    double deviation = 0.0;  // наибольшее проверенное отклонение сплайна от P(t), мм
    int samples = 0;         // число отрезков в итоговом приближении
};

// Кривая по уравнению: P(t) в samples + 1 точках, кубический сплайн через точки (GeomAPI_Interpolate); отклонение
// проверяется в четвертях и серединах отрезков; при превышении tolerance число
// отрезков удваивается до 1024. InvalidInput: tMax <= tMin, не конечные значения, функция вернула
// ошибку или не конечную точку, отклонение осталось больше tolerance.
Result<EquationCurveResult> equationCurve(const CurveFunction& function, const EquationCurveParams& params);

}  // namespace bendcore::modeling
