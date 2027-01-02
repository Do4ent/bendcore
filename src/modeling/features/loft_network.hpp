#pragma once

// Общие построения «по сечениям» уровня 2 и граничной операции (B3, docs/modeling/LOFT_BOUNDARY.md):
// кривая из цепочки рёбер, участок сети кривых (поверхность Кунса, при необходимости с касанием к
// смежной грани), точки пересечения кривых сети.

#include <bendcore/kernel/result.hpp>

#include <Geom_BSplineCurve.hxx>
#include <Geom_BSplineSurface.hxx>
#include <Geom_Curve.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>

#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling::detail {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

// Кривая цепочки рёбер (проволоки или одного ребра) в порядке обхода как одна B-сплайн кривая
// (стыки C0). Ошибка: пустая цепочка, разрыв больше tol.
Result<Handle(Geom_BSplineCurve)> chainCurve(const TopoDS_Shape& edgesOrWire, double tol);

// Часть кривой между параметрами a и b (a < b), копия.
Handle(Geom_BSplineCurve) trimmedCopy(const Handle(Geom_BSplineCurve)& curve, double a, double b);

// Точка пересечения двух кривых: параметры на первой и второй кривой и расстояние между точками
// (минимальное расстояние между кривыми). nullopt — расчёт не удался.
struct CurveHit {
    double u1 = 0.0, u2 = 0.0;
    double distance = 0.0;
};
std::optional<CurveHit> closestPoints(const Handle(Geom_Curve)& c1, const Handle(Geom_Curve)& c2);

// Излом кривой: касательные по обе стороны внутреннего узла расходятся (кривая с разрывом по
// параметру, но гладкая геометрически — окружность, — изломом не считается).
bool hasCorner(const Handle(Geom_BSplineCurve)& curve);

// Часть замкнутого контура от параметра ua до ub в сторону возрастания параметра (через стык);
// ub у начала контура означает его конец. Нулевой указатель — не удалось.
Handle(Geom_BSplineCurve) contourArc(const Handle(Geom_BSplineCurve)& contour, double ua, double ub, double tol);

// Касание участка к смежной грани: кривая на границе участка (одна из четырёх сторон, с индексом
// side в порядке сторон участка) лежит на грани face.
struct CellSupport {
    int side = -1;  // 0..3: индекс стороны среди четырёх кривых участка; -1 — нет
    TopoDS_Face face;
};

// Участок сети: поверхность по четырём кривым, концы которых образуют замкнутый контур (порядок и
// направление кривых любые, они классифицируются). Без касаний — GeomFill_ConstrainedFilling без
// ограничений (поверхность Кунса); с касанием (support.side >= 0) — тангенциальное ограничение
// GeomFill_BoundWithSurf на этой стороне (G1). Три кривые — участок с вырожденной четвёртой
// стороной. tol — допуск 3D, tolAngle — угловой допуск (рад). Ошибка OperationFailed.
Result<Handle(Geom_BSplineSurface)> fillCell(const std::vector<Handle(Geom_BSplineCurve)>& curves,
                                             const std::vector<CellSupport>& supports, double tol, double tolAngle);

// Наибольшее отклонение (рад) нормалей поверхности surface вдоль её граничной изолинии от нормалей
// грани face в точках кривой: проверка касания G1. side: 0 — v = 0, 1 — u = 1, 2 — v = 1, 3 — u = 0.
double normalDeviationAlong(const Handle(Geom_Surface)& surface, int side, const TopoDS_Face& face, int samples);

}  // namespace bendcore::modeling::detail
