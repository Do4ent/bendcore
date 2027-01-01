// Half view and half section of a symmetric part (A1e, format v9; GOST 2.305-2008, sect. 6 - the clause number is not verified,
// see docs/STANDARDS_VERIFICATION.md; docs/drawing/SECTIONS_LEVEL2.md, section 10).
//
// The picture is one view of the whole model in which a quarter of the body is cut out: the part that lies on the chosen side of
// the axis of symmetry and in front of the plane through the axis parallel to the view. The quarter tool is shared with the
// cutaway (section_cuts.cpp, quarterSection). The plane of the tool through the axis gives the figure of the section
// (hatched); the plane of the tool across the view at the axis is a wall seen edge on - it is not drawn, the axis line takes its place.

#include <bendcore/drawing_v2/sections.hpp>

#include "views_internal.hpp"

#include <cmath>

namespace bendcore::drawing_v2::views {

Vec3 halfSectionSide(const ViewFrame& frame, const HalfSection& half) {
    if (half.horizontal) return (half.flip ? 1.0 : -1.0) * frame.up();
    return (half.flip ? -1.0 : 1.0) * frame.right;
}

std::pair<Point2, Point2> halfSectionAxis(const ViewFrame& frame, const HalfSection& half, const Box2& bounds) {
    const Point2 p = frame.project(half.point);
    if (half.horizontal) return {{bounds.minX, p.y}, {bounds.maxX, p.y}};
    return {{p.x, bounds.minY}, {p.x, bounds.maxY}};
}

Result<SectionView> halfSectionShape(const kernel::Shape& shape, const ViewFrame& frame, const HalfSection& half,
                                     const HlrOptions& options, const SectionParts& parts) {
    using R = Result<SectionView>;
    if (shape.isNull()) return R::failure(ErrorCode::InvalidInput, "half section: shape is null");
    if (!std::isfinite(length(half.point))) return R::failure(ErrorCode::InvalidInput, "half section: the axis point is not finite");
    HlrOptions ho = options;
    ho.hidden = false;  // hidden lines are not drawn on either half
    QuarterCut quarter{half.point, halfSectionSide(frame, half), frame.toward, false};
    auto sv = quarterSection(shape, frame, quarter, SectionKind::Cut, ho, parts);
    if (!sv) {
        if (sv.error().message.find("does not intersect") != std::string::npos)
            return R::failure(ErrorCode::InvalidInput, "half section: the plane through the axis does not cut the model on that side");
        return sv.error();
    }
    return sv;
}

}  // namespace bendcore::drawing_v2::views
