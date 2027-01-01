// Cutaway of a quarter (A1f, format v9; GOST 2.305-2008, sect. 6 and GOST 2.317 - the clauses are not verified, see
// docs/STANDARDS_VERIFICATION.md; docs/drawing/SECTIONS_LEVEL2.md, section 12).
//
// The wedge {p : (p - point).a >= 0 and (p - point).b >= 0} is cut out of the body by the tool of the half section
// (section_cuts.cpp, quarterSection); both faces of the wedge are sections: their images are hatched and their edges drawn.
// The two directions lie outside the plane of the view (or one of them in it): an axonometric view sees both faces at an angle.

#include <bendcore/drawing_v2/sections.hpp>

#include "views_internal.hpp"

#include <cmath>

namespace bendcore::drawing_v2::views {

namespace {

Vec3 unitOf(Vec3 v) {
    const double l = length(v);
    return {v.x / l, v.y / l, v.z / l};
}

}  // namespace

Result<SectionView> cutawayShape(const kernel::Shape& shape, const ViewFrame& frame, const Cutaway& cutaway, bool diagonalHatch,
                                 const HlrOptions& options, const SectionParts& parts) {
    using R = Result<SectionView>;
    if (shape.isNull()) return R::failure(ErrorCode::InvalidInput, "cutaway: shape is null");
    for (const Vec3& v : {cutaway.point, cutaway.a, cutaway.b})
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
            return R::failure(ErrorCode::InvalidInput, "cutaway: the point and the directions must be finite");
    if (!(length(cutaway.a) > 1e-12) || !(length(cutaway.b) > 1e-12))
        return R::failure(ErrorCode::InvalidInput, "cutaway: a direction has zero length");
    const Vec3 a = unitOf(cutaway.a), b = unitOf(cutaway.b);
    if (std::abs(dot(a, b)) > 1e-6) return R::failure(ErrorCode::InvalidInput, "cutaway: the two directions must be perpendicular");
    // A face whose exposed side looks away from the viewer would hide behind the body: the wedge must open toward the viewer.
    const double da = dot(a, frame.toward), db = dot(b, frame.toward);
    if (da < -1e-6 || db < -1e-6 || (std::abs(da) <= 1e-6 && std::abs(db) <= 1e-6))
        return R::failure(ErrorCode::InvalidInput, "cutaway: the wedge must open toward the viewer");
    HlrOptions ho = options;
    QuarterCut quarter{cutaway.point, a, b, true, diagonalHatch};
    auto sv = quarterSection(shape, frame, quarter, SectionKind::Cut, ho, parts);
    if (!sv) {
        if (sv.error().message.find("does not intersect") != std::string::npos)
            return R::failure(ErrorCode::InvalidInput, "cutaway: the wedge does not meet the model");
        return sv.error();
    }
    return sv;
}

}  // namespace bendcore::drawing_v2::views
