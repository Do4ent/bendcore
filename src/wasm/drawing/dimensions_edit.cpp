// Drawing WebAssembly module: dimensions edit (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

// Automatic arrangement of the dimensions of one view (GOST 2.307: 10 mm from the contour, 7 mm
// between parallel dimension lines, no overlapping texts; DrawingDocument::arrangeDimensions).
std::string arrangeDimensions(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "arrangeDimensions", [&]() -> json {
            computedViewOf(computedSheetOf(s, sheetId), viewId);
            const an::ArrangeResult r = take(s.doc.arrangeDimensions(*s.shown, sheetId, viewId));
            return {{"arranged", r.arranged}, {"crossings", r.crossings}, {"collisions", r.collisions}};
        });
    });
}

// Arranges the positions of a sheet (or of one view if viewId is not empty, GOST 2.109): the manual
// positions join the automatic ones of their view on one line of shelves, leaders not crossing,
// numbers in order (DrawingDocument::arrangeBalloons). Returns the number of manual positions and,
// per view, the line, whether the numbers are in order and the crossings left.
std::string arrangeBalloons(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        json out = transaction(s, "arrangeBalloons", [&]() -> json {
            const std::size_t n = take(s.doc.arrangeBalloons(sheetId, viewId));
            return {{"arranged", n}};
        });
        json views = json::array();
        for (const dd::BalloonReport& b : s.lastReport.balloons) {
            if (b.sheet != sheetId || (!viewId.empty() && b.view != viewId)) continue;
            views.push_back({{"view", b.view}, {"line", an::toString(b.line)}, {"ordered", b.ordered}, {"crossings", b.crossings},
                             {"shelfHits", b.shelfHits}, {"lineCount", b.lineCount}, {"outOfOrder", b.outOfOrder}});
        }
        out["views"] = views;
        return out;
    });
}

// Chain or baseline dimensions (GOST 2.307) from picked edges of one view: {mode: 'chain' |
// 'baseline', direction?: 'horizontal' | 'vertical', offset?, spacing?}. Points: a vertex of a
// straight edge, the centre of a circle or arc; the first pick is the base of a baseline group.
std::string addDimensionGroup(std::uint32_t handle, std::string sheetId, std::string viewId, std::string picksText, std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json picks = parseArg(picksText, "picks");
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "addDimensionGroup", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            if (!picks.is_array() || picks.size() < 2) throw InputError("pick at least two edges for a chain or baseline");
            const std::string mode = strOr(opts, "mode", "chain");
            if (mode != "chain" && mode != "baseline" && mode != "ordinate")
                throw InputError("mode must be 'chain', 'baseline' or 'ordinate'");
            std::vector<an::Anchor> anchors;
            std::vector<dv::Point2> points;
            std::optional<dv::Point2> dir;
            for (const json& p : picks) {
                const vw::ViewEdge& e = pickedEdge(cv, p);
                const auto [a, q] = featurePoint(s, e);
                anchors.push_back(a);
                points.push_back(q);
                if (!dir) dir = lineDirection(e);
            }
            bool horizontal;
            if (mode == "ordinate") {
                // Ordinates (ISO 129-1): the first pick is the common origin; axis 'x' (default) or 'y' of the view.
                const std::string axis = strOr(opts, "axis", "x");
                if (axis != "x" && axis != "y") throw InputError("axis must be 'x' or 'y'");
                horizontal = axis == "x";
            } else if (opts.contains("direction")) {
                const std::string d = strOr(opts, "direction");
                if (d != "horizontal" && d != "vertical") throw InputError("direction must be 'horizontal' or 'vertical'");
                horizontal = d == "horizontal";
            } else if (dir && std::abs(dir->x) < 1e-6) {
                horizontal = true;
            } else if (dir && std::abs(dir->y) < 1e-6) {
                horizontal = false;
            } else {
                horizontal = std::abs(points.back().x - points.front().x) >= std::abs(points.back().y - points.front().y);
            }
            const an::DimensionType type = horizontal ? an::DimensionType::Horizontal : an::DimensionType::Vertical;
            const vw::Box2 vb = cv.sheetView.view.bounds;
            double my = 0, mx = 0;
            for (const dv::Point2& q : points) {
                my += q.y / double(points.size());
                mx += q.x / double(points.size());
            }
            const double magnitude = std::abs(numOr(opts, "offset", 10.0));
            const double offset = horizontal ? (my >= 0.5 * (vb.minY + vb.maxY) ? magnitude : -magnitude)
                                             : (mx <= 0.5 * (vb.minX + vb.maxX) ? magnitude : -magnitude);
            const an::ModelBinding binding = shownBinding(s);
            std::vector<an::DimensionDef> defs;
            if (mode == "ordinate") {
                const std::vector<an::Anchor> rest(anchors.begin() + 1, anchors.end());
                defs = take(an::ordinateDimensions(!horizontal, anchors.front(), rest, binding, cv.sheetView, offset));
            } else if (mode == "chain") {
                defs = take(an::chainDimensions(type, anchors, binding, cv.sheetView, offset));
            } else {
                const std::vector<an::Anchor> rest(anchors.begin() + 1, anchors.end());
                defs = take(an::baselineDimensions(type, anchors.front(), rest, binding, cv.sheetView, offset,
                                                   numOr(opts, "spacing", 7.0)));
            }
            // Group id: unused among the dimension groups of the document.
            std::set<std::string> groups;
            for (const dd::SheetDef& sh : s.doc.sheets())
                for (const auto& d : sh.dimensions) groups.insert(d.group);
            std::string group;
            for (int i = 1; group.empty() || groups.count(group); ++i) group = "G" + std::to_string(i);
            json ids = json::array();
            for (an::DimensionDef& def : defs) {
                dd::DimensionItem item;
                item.id = freshId(s.doc, "D");
                item.view = viewId;
                item.def = std::move(def);
                item.group = group;
                item.groupMode = mode == "chain"      ? dd::DimensionGroupMode::Chain
                                 : mode == "ordinate" ? dd::DimensionGroupMode::Ordinate
                                                      : dd::DimensionGroupMode::Baseline;
                item.groupSpacing = numOr(opts, "spacing", 7.0);
                ids.push_back(item.id);
                sd.dimensions.push_back(std::move(item));
            }
            return {{"ids", ids}, {"group", group}};
        });
    });
}

double segmentDistance(dv::Point2 p, dv::Point2 a, dv::Point2 b) {
    const double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    const double t = l2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0.0, 1.0) : 0.0;
    return std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dy);
}

void threadDefApply(an::ThreadDimensionDef& def, const json& j) {
    if (j.contains("toleranceField")) {
        def.toleranceField = strOr(j, "toleranceField");
        for (char c : def.toleranceField)
            if (!std::isalnum(static_cast<unsigned char>(c))) throw InputError("tolerance field: letters and digits only (6H, 6g)");
    }
    if (j.contains("offset")) def.offset = numOr(j, "offset", def.offset);
    if (j.contains("leaderAngle")) def.leaderAngleDeg = numOr(j, "leaderAngle", def.leaderAngleDeg);
    if (j.contains("textShift")) def.textShift = numOr(j, "textShift", def.textShift);
    if (j.contains("leader")) def.leader = boolOr(j, "leader", false);
    if (j.contains("leaderLength")) {
        def.leaderLength = numOr(j, "leaderLength", def.leaderLength);
        if (!(def.leaderLength > 0)) throw InputError("leaderLength must be > 0");
    }
}

void register_dimensions_edit() {
    emscripten::function("arrangeDimensions", &arrangeDimensions);
    emscripten::function("arrangeBalloons", &arrangeBalloons);
    emscripten::function("addDimensionGroup", &addDimensionGroup);
}

}  // namespace dw
