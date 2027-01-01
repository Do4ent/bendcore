// Drawing WebAssembly module: free geometry of the sheet (format v10, W2-2; docs/drawing/SHEET_GEOMETRY.md): a line, a circle, an arc
// and a contour with a line type and a layer; a point is free or bound to the model.

#include "drawing_internal.hpp"

namespace dw {

namespace {

const Table<dd::SheetShapeKind> kShapeKinds = {{dd::SheetShapeKind::Line, "line"},
                                               {dd::SheetShapeKind::Circle, "circle"},
                                               {dd::SheetShapeKind::Arc, "arc"},
                                               {dd::SheetShapeKind::Polyline, "polyline"}};

const Table<dv::LineType> kShapeLineTypes = {{dv::LineType::SolidThick, "solidThick"},
                                             {dv::LineType::SolidThin, "solidThin"},
                                             {dv::LineType::Dashed, "dashed"},
                                             {dv::LineType::DashDotThin, "dashDotThin"},
                                             {dv::LineType::DashDotThick, "dashDotThick"},
                                             {dv::LineType::DashDotDot, "dashDotDot"}};

// First and last point of the image of a view edge (view coordinates).
std::pair<dv::Point2, dv::Point2> edgeEnds(const vw::ViewEdge& e) {
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    if (const auto* l = std::get_if<dv::LineSeg>(&e.curve)) return {l->a, l->b};
    if (const auto* p = std::get_if<dv::Polyline>(&e.curve)) return {p->points.front(), p->points.back()};
    if (const auto* a = std::get_if<dv::Arc>(&e.curve))
        return {{a->center.x + a->radius * std::cos(a->startDeg * kDeg), a->center.y + a->radius * std::sin(a->startDeg * kDeg)},
                {a->center.x + a->radius * std::cos(a->endDeg * kDeg), a->center.y + a->radius * std::sin(a->endDeg * kDeg)}};
    throw InputError("a circle has no ends: bind the point to its centre");
}

// A point of a shape: {at: [x, y]} (mm of the sheet) or {edge: view edge index, end: 'start' | 'end' | 'center', offset?: [dx, dy]}
// (a point of the model plus an offset in mm of the model in the view plane). `cv` is the view of the shape (null: fixed on the sheet).
dd::ShapePoint shapePointFrom(const Session& s, const dd::ComputedView* cv, const json& j) {
    if (!j.is_object()) throw InputError("a point of a shape is {at: [x, y]} or {edge, end, offset?}");
    dd::ShapePoint p;
    if (!j.contains("edge")) {
        const dv::Point2 at = point2From(need(j, "at"), "at");
        p.at = cv ? viewPointOf(*cv, at) : at;
        return p;
    }
    if (!cv) throw InputError("a point bound to the model needs a view");
    const vw::ViewEdge& e = pickedEdge(*cv, j.at("edge"));
    if (!e.edgeIndex) throw InputError("the picked line is not a model edge: pick an edge or a circle");
    const std::string end = strOr(j, "end");
    const bool circular = std::holds_alternative<dv::Circle>(e.curve) || std::holds_alternative<dv::Arc>(e.curve);
    if (end == "center") {
        if (!circular) throw InputError("the centre of a point needs a circle or an arc");
        p.anchor = anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Center);
    } else if (end == "start" || end == "end") {
        // The end of the picture is matched to the end of the model edge that is drawn there (the picture may run against the edge).
        const auto [first, last] = edgeEnds(e);
        const dv::Point2 want = end == "start" ? first : last;
        an::Anchor start = anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Start);
        an::Anchor stop = anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::End);
        const an::ModelBinding binding = shownBinding(s);
        auto a = an::anchorPoint(start, binding, cv->sheetView.view);
        auto b = an::anchorPoint(stop, binding, cv->sheetView.view);
        auto distTo = [&](const auto& q) { return std::hypot(q.value().x - want.x, q.value().y - want.y); };
        const bool startIsWanted = a && (!b || distTo(a) <= distTo(b));
        p.anchor = startIsWanted ? start : stop;
    } else {
        throw InputError("end of a point is 'start', 'end' or 'center'");
    }
    if (j.contains("offset") && !j.at("offset").is_null()) p.at = point2From(j.at("offset"), "offset");
    return p;
}

void applyLayer(std::string& layer, const json& j) {
    if (!j.contains("layer")) return;
    layer = j.at("layer").is_null() ? std::string() : strOr(j, "layer");
}

dd::SheetShapeItem& shapeOf(dd::SheetDef& sd, const std::string& id) {
    for (dd::SheetShapeItem& h : sd.sheetShapes)
        if (h.id == id) return h;
    throw InputError("unknown sheet shape '" + id + "'");
}

}  // namespace

const char* shapeLineTypeName(dv::LineType t) {
    for (const auto& [type, name] : kShapeLineTypes)
        if (type == t) return name;
    return kShapeLineTypes[1].second;  // solidThin
}

// A free shape of the sheet: {id?, kind: line | circle | arc | polyline, view?, points: [point, ...], closed?, lineType?, layer?}; the
// point is {at: [x, y]} in mm of the sheet or {edge, end, offset?} bound to the model (the view is then required). Returns {id}.
std::string addSheetShape(std::uint32_t handle, std::string sheetId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "sheet shape");
        return transaction(s, "addSheetShape", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::SheetShapeItem item;
            item.id = strOr(j, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "SG");
            item.view = strOr(j, "view");
            item.kind = enumFrom(need(j, "kind"), kShapeKinds, "sheet shape kind");
            if (j.contains("lineType") && !j.at("lineType").is_null()) item.lineType = enumFrom(j.at("lineType"), kShapeLineTypes, "line type");
            item.closed = boolOr(j, "closed", false);
            applyLayer(item.layer, j);
            const dd::ComputedView* cv = item.view.empty() ? nullptr : &computedViewOf(computedSheetOf(s, sheetId), item.view);
            const json& pts = need(j, "points");
            if (!pts.is_array()) throw InputError("points must be an array of points");
            for (const json& p : pts) item.points.push_back(shapePointFrom(s, cv, p));
            const std::string id = item.id;
            sd.sheetShapes.push_back(std::move(item));
            return {{"id", id}};
        });
    });
}

// Changes a shape: {lineType?, layer?, closed?, points? | point: {index, at: [x, y]}}; only a free point is moved (mm of the sheet).
std::string setSheetShape(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "sheet shape");
        return transaction(s, "setSheetShape", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::SheetShapeItem& h = shapeOf(sd, id);
            if (j.contains("lineType") && !j.at("lineType").is_null()) h.lineType = enumFrom(j.at("lineType"), kShapeLineTypes, "line type");
            if (j.contains("closed")) h.closed = boolOr(j, "closed", false);
            applyLayer(h.layer, j);
            if (j.contains("point")) {
                const json& pj = j.at("point");
                const long long index = static_cast<long long>(std::lround(numOr(pj, "index", -1)));
                if (index < 0 || index >= static_cast<long long>(h.points.size())) throw InputError("point.index is outside the shape");
                dd::ShapePoint& p = h.points[static_cast<std::size_t>(index)];
                if (p.anchor) throw InputError("only a free point is moved by points (the others follow the model)");
                const dv::Point2 at = point2From(need(pj, "at"), "at");
                p.at = h.view.empty() ? at : viewPointOf(computedViewOf(computedSheetOf(s, sheetId), h.view), at);
            }
            return nullptr;
        });
    });
}

void register_sheet_shapes() {
    emscripten::function("addSheetShape", &addSheetShape);
    emscripten::function("setSheetShape", &setSheetShape);
}

}  // namespace dw
