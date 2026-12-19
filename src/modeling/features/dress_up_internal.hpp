#pragma once

// Внутренние части скруглений уровня 2 (dress_up.cpp, fillet_shapes.cpp).

#include "feature_common.hpp"

#include <bendcore/modeling/dress_up.hpp>

#include <TopoDS_Edge.hxx>

#include <vector>

namespace bendcore::modeling::detail {

// Добавляет s в map; true — s раньше не было (NCollection_IndexedMap::Add возвращает индекс).
inline bool addNew(ShapeMap& map, const TopoDS_Shape& s) {
    if (map.Contains(s)) return false;
    map.Add(s);
    return true;
}

// Скругление рёбер с сечением коники или G2 (FilletProfile::Conic / CurvatureContinuous):
// инструмент — область между гранями и кривой сечения, вытянутая вдоль прямого ребра или
// повёрнутая вокруг оси кругового ребра; вычитается (выпуклое ребро) или добавляется (вогнутое).
Result<FeatureResult> profiledFillet(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges,
                                     const FilletParams& params);

// Отступы в вершинах: result — скругление (круговое, постоянный радиус) рёбер edges тела
// target; углы vertices перестраиваются заплаткой BRepFill_Filling.
Result<FeatureResult> applySetbacks(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges,
                                    const FilletParams& params, const FeatureResult& filleted);

}  // namespace bendcore::modeling::detail
