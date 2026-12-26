// Drawing WebAssembly module: sections (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

an::ModelBinding shownBinding(const Session& s) {
    if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
    return take(s.shown->historyNames ? an::ModelBinding::fromNamedShape(*s.shown->named)
                                      : an::ModelBinding::fromShape(s.shown->shape));
}

dd::ViewDef& viewDefOf(dd::SheetDef& sd, const std::string& id) {
    for (auto& v : sd.views)
        if (v.id == id) return v;
    throw InputError("unknown view '" + id + "' on sheet '" + sd.id + "'");
}

// Local section (GOST 2.305) on a base or projected view: {points: [[x, y], ...] in sheet mm,
// spline?: bool, depth: mm from the nearest point of the model}. The points are converted to
// the coordinates of the view (model mm).
std::string addLocalSection(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "local section");
        return transaction(s, "addLocalSection", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            dd::ViewDef& v = viewDefOf(sd, viewId);
            if (v.kind != dd::ViewKind::Base && v.kind != dd::ViewKind::Projected)
                throw InputError("a local section is made on the base view or a projected view");
            const json& pts = need(j, "points");
            if (!pts.is_array() || pts.size() < 3) throw InputError("a local section needs at least 3 boundary points");
            vw::LocalSection c;
            for (const json& p : pts) {
                const dv::Point2 q = point2From(p, "points[]");
                c.boundary.points.push_back({(q.x - cv.sheetView.anchor.x) / cv.sheetView.scale,
                                             (q.y - cv.sheetView.anchor.y) / cv.sheetView.scale});
            }
            c.boundary.spline = boolOr(j, "spline", false);
            c.depth = numOr(j, "depth", 0.0);
            if (!(c.depth > 0)) throw InputError("depth must be > 0 (mm from the nearest point of the model)");
            take(vw::localBoundaryLoop(c.boundary));  // self-intersection and degenerate outlines
            v.localSections.push_back(std::move(c));
            return {{"view", viewId}, {"index", v.localSections.size() - 1}};
        });
    });
}

std::string removeLocalSection(std::uint32_t handle, std::string sheetId, std::string viewId, int index) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeLocalSection", [&]() -> json {
            dd::ViewDef& v = viewDefOf(sheetOf(s, sheetId), viewId);
            if (index < 0 || std::size_t(index) >= v.localSections.size())
                throw InputError("view '" + viewId + "' has no local section " + std::to_string(index));
            v.localSections.erase(v.localSections.begin() + index);
            return nullptr;
        });
    });
}

void register_sections() {
    emscripten::function("addLocalSection", &addLocalSection);
    emscripten::function("removeLocalSection", &removeLocalSection);
}

}  // namespace dw
