#pragma once

// Направляющая геометрия механических сопряжений на OCCT (docs/assembly/SOLVER.md, раздел 2.2):
// цепочка граней кулачка и цепочка рёбер паза/пути. Координаты — в системе координат формы
// детали (положение TopLoc_Location элементов учтено), как у сущностей occt_entities.hpp.

#include <bendcore/assembly_v2/mate.hpp>
#include <bendcore/kernel/result.hpp>

#include <TopoDS_Shape.hxx>

#include <memory>
#include <vector>

namespace bendcore::assembly_v2 {

// Цепочка граней кулачка. Ближайшая точка — GeomAPI_ProjectPointOnSurf по поверхности каждой грани
// с отбором экстремумов внутри грани (BRepClass_FaceClassifier); если ни один не попал в грань, берётся
// ближайшая точка границы (BRepExtrema_DistShapeShape). Нормаль — внешняя (с учётом ориентации грани).
// Ошибка InvalidInput — пустой список или не грань; Unsupported — грань без поверхности.
kernel::Result<std::shared_ptr<const SurfaceGuide>> makeSurfaceGuide(const std::vector<TopoDS_Shape>& faces);

// Цепочка рёбер: ближайшая точка — GeomAPI_ProjectPointOnCurve по каждому ребру (внутренние
// экстремумы и концы). Концы незамкнутой цепочки помечаются clamped. Ошибка — пустой список,
// не ребро или ребро без кривой (вырожденное).
kernel::Result<std::shared_ptr<const CurveGuide>> makeCurveGuide(const std::vector<TopoDS_Shape>& edges);

}  // namespace bendcore::assembly_v2
