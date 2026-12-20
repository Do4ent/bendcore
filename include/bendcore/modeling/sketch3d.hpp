#pragma once

// 3D-эскиз детали (узел Sketch3D, docs/modeling/SKETCH3D.md, этап B2b): точки в пространстве, отрезки,
// дуги и сплайны через точки, привязка точек к вершинам, рёбрам и граням модели, связи и размеры с
// выражениями документа. Решатель — sketch3d_solver.hpp; результат узла — кривая (CurveResult).

#include <bendcore/modeling/naming.hpp>
#include <bendcore/modeling/sketch3d_solver.hpp>

#include <TopoDS_Edge.hxx>
#include <TopoDS_Shape.hxx>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling {

// Точка 3D-эскиза: начальное положение (выражения, мм). Привязка к модели:
//   attach = "vertex": точка лежит в вершине — ссылка vertices[ref];
//   attach = "edge":   точка на ребре edges[ref]; slide = false — в доле `param` длины ребра (0..1),
//                      slide = true — скользит по ребру (связь «точка на ребре»);
//   attach = "face":   точка на грани faces[ref] (скользит по её поверхности).
struct Sketch3DPointDef {
    std::string x = "0";
    std::string y = "0";
    std::string z = "0";
    std::string attach;
    int ref = -1;
    std::string param = "0.5";
    bool slide = false;
};

// type: "line" (2 точки), "arc3" (начало, точка дуги, конец), "arcCenter" (центр, начало, конец; плоскость
// проходит через эти три точки), "spline" (через точки, не менее 2).
struct Sketch3DGeometryDef {
    std::string type = "line";
    std::vector<int> points;
    bool construction = false;
    bool large = false;  // arcCenter: дуга больше половины окружности
};

// type — как sketch3d::toString(ConstraintType) без "external": coincident, fix, parallelAxis, parallel,
// perpendicular, pointOnCurve, tangent, equalLength, distance, length, angle, radius. Операнды: номера
// точек (0-based) или кривых (0-based, по порядку geometry), у parallelAxis b — ось 0, 1, 2 (X, Y, Z).
// value — выражение (размеры), driven — справочный размер (измеряется, не управляет).
// name — имя в диагностике; пусто: «<тип> #<номер>».
struct Sketch3DConstraintDef {
    std::string type = "coincident";
    int a = -1;
    int b = -1;
    std::string value = "0";
    bool driven = false;
    std::string name;
};

struct Sketch3DData {
    std::vector<Sketch3DPointDef> points;
    std::vector<Sketch3DGeometryDef> geometry;
    std::vector<Sketch3DConstraintDef> constraints;
};

// Выражения в порядке вычисления: у каждой точки x, y, z, param; у каждой связи value.
std::vector<const std::string*> sketch3dExpressions(const Sketch3DData& data);

// Проверка структуры: индексы в допустимых пределах, известные типы.
Result<std::monostate> checkSketch3D(const Sketch3DData& data);

// JSON данных (формат файла детали v17).
std::string sketch3dToJson(const Sketch3DData& data);
Result<Sketch3DData> sketch3dFromJson(const std::string& text);

// Результат решения, который видит интерфейс.
struct Sketch3DResult {
    sketch3d::Status status = sketch3d::Status::Solved;
    std::string definition;             // fully-defined | under-defined | over-defined
    int dof = 0;
    std::vector<std::array<double, 3>> points;       // решённые точки
    std::vector<bool> pointDefined;
    std::vector<bool> geometryDefined;
    std::vector<std::string> constraintNames;        // имена связей по порядку constraints
    std::vector<int> conflicting;                    // номера связей (0-based)
    std::vector<int> redundant;
    std::vector<double> constraintValues;            // размеры: значение в решении (справочные — измеренное)
    std::vector<double> constraintResiduals;
    std::string message;
};

// Элементы модели, на которые ссылается 3D-эскиз (разрешены по ссылкам слотов vertices, edges, faces).
struct Sketch3DModel {
    std::vector<TopoDS_Shape> vertices;
    std::vector<TopoDS_Shape> edges;
    std::vector<TopoDS_Shape> faces;
};

struct Sketch3DSolved {
    sketch3d::Report report;
    std::vector<TopoDS_Edge> edges;  // по одному ребру на кривую (по порядку geometry)
    std::shared_ptr<const Sketch3DResult> result;
};

// Решает 3D-эскиз: values — значения sketch3dExpressions. Ошибка: неверные данные, ссылка на элемент
// модели вне списков, вырожденная геометрия, противоречивые связи (текст называет связи по именам).
// Если conflictsAreErrors = false, противоречие не ошибка: результат с диагностикой (редактор).
Result<Sketch3DSolved> solveSketch3D(const Sketch3DData& data, const std::vector<double>& values,
                                     const Sketch3DModel& model, bool conflictsAreErrors = true);

// Ребро кривой по решённым точкам: отрезок, дуга (окружность через GC_MakeArcOfCircle / по центру),
// сплайн (GeomAPI_Interpolate с концевыми касательными естественного сплайна решателя).
Result<TopoDS_Edge> sketch3dEdge(const sketch3d::Geometry& geometry, const std::vector<sketch3d::Vec3>& points);

}  // namespace bendcore::modeling
