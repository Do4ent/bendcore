// Drawing WebAssembly module: manual centre lines and area hatching (format v8; docs/ui/DRAWING_UI.md, "Centre lines and
// hatching").

#include "drawing_internal.hpp"

namespace dw {

namespace {

const Table<dd::CenterKind> kCenterKinds = {{dd::CenterKind::Mark, "mark"},
                                            {dd::CenterKind::AxisEdges, "axisEdges"},
                                            {dd::CenterKind::AxisPoints, "axisPoints"},
                                            {dd::CenterKind::PitchCircle, "pitchCircle"},
                                            {dd::CenterKind::Free, "free"}};

bool isCircular(const vw::ViewEdge& e) { return std::holds_alternative<dv::Circle>(e.curve) || std::holds_alternative<dv::Arc>(e.curve); }

}  // namespace

// Point of the view (mm of the model in the view plane) of a point of the sheet (mm).
dv::Point2 viewPointOf(const dd::ComputedView& cv, dv::Point2 p) {
    return {(p.x - cv.sheetView.anchor.x) / cv.sheetView.scale, (p.y - cv.sheetView.anchor.y) / cv.sheetView.scale};
}

dv::Point2 representativePoint(const vw::ViewEdge& e) {
    if (const auto* l = std::get_if<dv::LineSeg>(&e.curve)) return l->a;
    if (const auto* a = std::get_if<dv::Arc>(&e.curve)) return a->center;
    if (const auto* c = std::get_if<dv::Circle>(&e.curve)) return c->center;
    const auto& p = std::get<dv::Polyline>(e.curve);
    return p.points.empty() ? dv::Point2{0, 0} : p.points.front();
}

void applyLayer(std::string& layer, const json& j) {
    if (!j.contains("layer")) return;
    layer = j.at("layer").is_null() ? std::string() : strOr(j, "layer");
}

// A manual centre line of a view: {id?, kind: mark | axisEdges | axisPoints | pitchCircle | free, picks: [view edge indices]
// (mark: a circle or an arc; axisEdges: two straight edges; axisPoints: two edges, the point is the end of a line or the centre of a
// circle; pitchCircle: three or more circles or arcs), points: [[x, y], [x, y]] (free: sheet mm), radius?, layer?}.
std::string addCenterItem(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "centre line");
        return transaction(s, "addCenterItem", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            dd::CenterItem item;
            item.id = strOr(j, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "CL");
            item.view = viewId;
            item.kind = enumFrom(need(j, "kind"), kCenterKinds, "centre line kind");
            const json picks = j.contains("picks") ? j.at("picks") : json::array();
            if (!picks.is_array()) throw InputError("picks must be an array of view edge indices");
            auto circular = [&](const json& pick) -> const vw::ViewEdge& {
                const vw::ViewEdge& e = pickedEdge(cv, pick);
                if (!isCircular(e)) throw InputError("pick a circle or an arc");
                return e;
            };
            switch (item.kind) {
                case dd::CenterKind::Mark:
                    if (picks.size() != 1) throw InputError("a centre mark needs one circle or arc");
                    item.refs.push_back(featurePoint(s, circular(picks[0])).first);
                    break;
                case dd::CenterKind::AxisEdges:
                    if (picks.size() != 2) throw InputError("an axis between edges needs two straight edges");
                    for (const json& p : picks) {
                        const vw::ViewEdge& e = pickedEdge(cv, p);
                        if (!e.edgeIndex || !lineDirection(e)) throw InputError("pick straight model edges");
                        item.refs.push_back(anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Start));
                    }
                    break;
                case dd::CenterKind::AxisPoints:
                    if (picks.size() != 2) throw InputError("an axis through points needs two picks");
                    for (const json& p : picks) item.refs.push_back(featurePoint(s, pickedEdge(cv, p)).first);
                    break;
                case dd::CenterKind::PitchCircle:
                    if (picks.size() < 3) throw InputError("a centre circle needs at least three circles or arcs");
                    for (const json& p : picks) item.refs.push_back(featurePoint(s, circular(p)).first);
                    break;
                case dd::CenterKind::Free: {
                    const json pts = need(j, "points");
                    if (!pts.is_array() || pts.size() != 2) throw InputError("a free axis needs two points [[x, y], [x, y]]");
                    for (const json& p : pts) item.free.push_back(viewPointOf(cv, point2From(p, "point")));
                    break;
                }
            }
            if (j.contains("radius") && !j.at("radius").is_null()) item.radiusOverride = numOr(j, "radius", 0.0);
            applyLayer(item.layer, j);
            const std::string id = item.id;
            sd.centerItems.push_back(std::move(item));
            return {{"id", id}};
        });
    });
}

// Changes a manual centre line: {radius: number | null, layer, points: [[x, y], [x, y]] or point: {index: 0 | 1, at: [x, y]} (free
// axis, sheet mm)}.
std::string setCenterItem(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "centre line");
        return transaction(s, "setCenterItem", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (dd::CenterItem& c : sd.centerItems) {
                if (c.id != id) continue;
                if (j.contains("radius")) {
                    if (j.at("radius").is_null()) c.radiusOverride.reset();
                    else c.radiusOverride = numOr(j, "radius", 0.0);
                }
                applyLayer(c.layer, j);
                if (j.contains("points") || j.contains("point")) {
                    if (c.kind != dd::CenterKind::Free) throw InputError("only a free axis is moved by points (the others follow the model)");
                    const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), c.view);
                    if (j.contains("points")) {
                        if (!j.at("points").is_array() || j.at("points").size() != 2) throw InputError("a free axis needs two points");
                        for (std::size_t i = 0; i < 2; ++i) c.free[i] = viewPointOf(cv, point2From(j.at("points")[i], "point"));
                    } else {
                        const json& pj = j.at("point");
                        const long long index = static_cast<long long>(std::lround(numOr(pj, "index", -1)));
                        if (index < 0 || index > 1) throw InputError("point.index must be 0 or 1");
                        c.free[std::size_t(index)] = viewPointOf(cv, point2From(need(pj, "at"), "at"));
                    }
                }
                return nullptr;
            }
            throw InputError("unknown centre line '" + id + "'");
        });
    });
}

// Hides the automatic centre mark or axis of the view nearest to the sheet point {at: [x, y]} (within 3 mm of the sheet):
// the face or edge that made it goes to ViewDef::centerSuppressed.
std::string hideCenter(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "centre line");
        return transaction(s, "hideCenter", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::ViewDef& vd = viewDefOf(sd, viewId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            const dv::Point2 at = viewPointOf(cv, point2From(need(j, "at"), "at"));
            const double k = 1.0 / cv.sheetView.scale;
            const auto hit = vw::nearestCenter(cv.centers, at, 3.0 * k, 5.0 * k);
            if (!hit) throw InputError("no automatic centre line near the point");
            m::ElementKind kind = m::ElementKind::Face;
            std::uint32_t index = 0;
            if (hit->first) {
                const vw::CenterMark& mark = cv.centers.marks[hit->second];
                if (mark.edgeIndex) {
                    kind = m::ElementKind::Edge;
                    index = *mark.edgeIndex;
                } else {
                    index = mark.faceIndex;
                }
            } else {
                index = cv.centers.axes[hit->second].faceIndex;
            }
            vd.centerSuppressed.push_back(take(dd::elementReference(*s.shown, kind, index)));
            return {{"hidden", hit->first ? "mark" : "axis"}};
        });
    });
}

// Brings the hidden automatic centre lines of the view back (an empty view id: of every view of the sheet).
std::string showCenters(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "showCenters", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            if (!viewId.empty()) viewDefOf(sd, viewId);  // unknown view: an error
            std::size_t n = 0;
            for (dd::ViewDef& v : sd.views) {
                if (!viewId.empty() && v.id != viewId) continue;
                n += v.centerSuppressed.size();
                v.centerSuppressed.clear();
            }
            if (n == 0) throw InputError(viewId.empty() ? "no centre line of the sheet is hidden" : "no centre line of view '" + viewId + "' is hidden");
            return {{"restored", n}};
        });
    });
}

// Hatching of an area of a view: {id?, at: [x, y] (a point of the sheet inside the closed area) | loop: [[x, y], ...] (a free
// contour, sheet mm), angle?, spacing? (mm, 1...10), material?, layer?}.
std::string addAreaHatch(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "area hatching");
        return transaction(s, "addAreaHatch", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            dd::AreaHatchItem item;
            item.id = strOr(j, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "AH");
            item.view = viewId;
            if (j.contains("angle")) item.angleDeg = numOr(j, "angle", 45.0);
            if (j.contains("spacing") && !j.at("spacing").is_null()) item.spacing = numOr(j, "spacing", 0.0);
            if (j.contains("shift") && !j.at("shift").is_null()) item.shift = numOr(j, "shift", 0.0);
            if (j.contains("material") && !j.at("material").is_null()) {
                const auto mat = vw::hatchMaterialFromString(strOr(j, "material"));
                if (!mat) throw InputError("unknown hatch material (metal, nonmetal, wood, glass, concrete, liquid, stone, ceramic, soil)");
                item.material = *mat;
            }
            applyLayer(item.layer, j);
            if (j.contains("loop") && !j.at("loop").is_null()) {
                if (!j.at("loop").is_array() || j.at("loop").size() < 3) throw InputError("a contour needs at least three points");
                for (const json& p : j.at("loop")) item.loop.push_back(viewPointOf(cv, point2From(p, "point")));
            } else {
                const dv::Point2 seed = viewPointOf(cv, point2From(need(j, "at"), "at"));
                // The area must exist now: the seed is checked before the element is made.
                auto region = vw::regionAtPoint(cv.sheetView.view.edges, seed, 0.01 / cv.sheetView.scale);
                if (!region) throw InputError(region.error().message);
                // The anchor of the seed: the model point of the view edge nearest to it that has a model edge.
                std::vector<std::pair<double, const vw::ViewEdge*>> order;
                for (const vw::ViewEdge& e : cv.sheetView.view.edges) {
                    if (e.visibility != vw::Visibility::Visible || (!e.edgeIndex && !e.faceIndex)) continue;
                    const dv::Point2 q = representativePoint(e);
                    order.emplace_back(std::hypot(q.x - seed.x, q.y - seed.y), &e);
                }
                std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                std::optional<std::pair<an::Anchor, dv::Point2>> anchored;
                for (std::size_t i = 0; i < order.size() && i < 40 && !anchored; ++i) {
                    try {
                        anchored = featurePoint(s, *order[i].second);
                    } catch (const InputError&) {
                    }
                }
                if (!anchored) throw InputError("the view has no model edge to hold the seed: draw a free contour");
                item.seed = dd::AreaHatchSeed{anchored->first, {seed.x - anchored->second.x, seed.y - anchored->second.y}};
            }
            const std::string id = item.id;
            sd.areaHatches.push_back(std::move(item));
            return {{"id", id}};
        });
    });
}

// Changes a hatching: {angle, spacing: number | null, material: name | null, layer, point: {index, at: [x, y]} (a vertex of a free
// contour, sheet mm)}.
std::string setAreaHatch(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "area hatching");
        return transaction(s, "setAreaHatch", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (dd::AreaHatchItem& h : sd.areaHatches) {
                if (h.id != id) continue;
                if (j.contains("angle")) h.angleDeg = numOr(j, "angle", 45.0);
                if (j.contains("spacing")) {
                    if (j.at("spacing").is_null()) h.spacing.reset();
                    else h.spacing = numOr(j, "spacing", 0.0);
                }
                if (j.contains("shift")) {
                    if (j.at("shift").is_null()) h.shift.reset();
                    else h.shift = numOr(j, "shift", 0.0);
                }
                if (j.contains("material")) {
                    if (j.at("material").is_null()) {
                        h.material.reset();
                    } else {
                        const auto mat = vw::hatchMaterialFromString(strOr(j, "material"));
                        if (!mat) throw InputError("unknown hatch material (metal, nonmetal, wood, glass, concrete, liquid, stone, ceramic, soil)");
                        h.material = *mat;
                    }
                }
                applyLayer(h.layer, j);
                if (j.contains("point")) {
                    if (h.seed) throw InputError("the area of a seed follows the model: only a free contour is moved by points");
                    const json& pj = j.at("point");
                    const long long index = static_cast<long long>(std::lround(numOr(pj, "index", -1)));
                    if (index < 0 || index >= static_cast<long long>(h.loop.size())) throw InputError("point.index is outside the contour");
                    const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), h.view);
                    h.loop[std::size_t(index)] = viewPointOf(cv, point2From(need(pj, "at"), "at"));
                }
                return nullptr;
            }
            throw InputError("unknown area hatching '" + id + "'");
        });
    });
}

void register_center_items() {
    emscripten::function("addCenterItem", &addCenterItem);
    emscripten::function("setCenterItem", &setCenterItem);
    emscripten::function("hideCenter", &hideCenter);
    emscripten::function("showCenters", &showCenters);
    emscripten::function("addAreaHatch", &addAreaHatch);
    emscripten::function("setAreaHatch", &setAreaHatch);
}

}  // namespace dw
