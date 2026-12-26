// Placement of a sign on the image of an edge (roughness, tolerances, datums). Internal header.
#pragma once

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {

struct EdgePlacement {
    Point2 a, b, tip, outward;  // outward is the unit normal pointing out of the view
    double angleDeg = 0.0;
};

// The longest visible straight piece of the image of `edge` in the view `cv`, its ends ordered so that
// the left side of a->b is outside the view (from the view centre), and the point at `at` (0..1) on it.
// A broken reference or a missing piece: nullopt and the reason; a re-bound reference is written back.
std::optional<EdgePlacement> placeOnEdge(const ModelBinding& binding, const ComputedView& cv, modeling::TopoReference& edge,
                                         double at, std::string& reason);

}  // namespace bendcore::drawing_v2::document::items
