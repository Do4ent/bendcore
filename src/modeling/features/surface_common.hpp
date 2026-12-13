#pragma once

// Helpers shared by surface.cpp and surface_edit.cpp (docs/modeling/SURFACES.md).

#include "feature_common.hpp"

#include <bendcore/modeling/surfaces.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <TopoDS_Iterator.hxx>

#include <algorithm>
#include <functional>

namespace bendcore::modeling::detail {}

namespace bendcore::modeling {

// The solids of the part as one shape (null: none).
TopoDS_Shape solidsOnlyShape(const TopoDS_Shape& target);
// The part after an operation: the solids, the surface bodies except `removed`, and `added`.
FeatureResult partResult(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& removed,
                         const std::vector<TopoDS_Shape>& added, detail::History history);
// The free shells and faces of a shape.
std::vector<TopoDS_Shape> newSurfaceBodies(const TopoDS_Shape& shape);
// Those bodies, each checked valid; error "<what> built no surface".
Result<std::vector<TopoDS_Shape>> checkedBodies(const TopoDS_Shape& shape, const char* what);

}  // namespace bendcore::modeling
