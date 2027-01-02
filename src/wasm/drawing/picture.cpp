// Drawing WebAssembly module: picture (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

json curveJson(const vw::Curve2& c, const vw::SheetView& sv) {
    auto P = [&](dv::Point2 p) { return pointJson(sv.toSheet(p)); };
    if (const auto* l = std::get_if<dv::LineSeg>(&c)) return {{"type", "line"}, {"points", json::array({P(l->a), P(l->b)})}};
    if (const auto* a = std::get_if<dv::Arc>(&c))
        return {{"type", "arc"}, {"center", P(a->center)}, {"radius", a->radius * sv.scale},
                {"startDeg", a->startDeg}, {"endDeg", a->endDeg}};
    if (const auto* ci = std::get_if<dv::Circle>(&c))
        return {{"type", "circle"}, {"center", P(ci->center)}, {"radius", ci->radius * sv.scale}};
    const auto& pl = std::get<dv::Polyline>(c);
    json pts = json::array();
    for (const dv::Point2& p : pl.points) pts.push_back(P(p));
    return {{"type", "polyline"}, {"points", pts}, {"closed", pl.closed}};
}

std::vector<dv::Drawing> renderAll(Session& s) { return take(s.doc.render(&requireFont())); }

std::size_t sheetIndex(Session& s, const std::string& id) {
    for (std::size_t i = 0; i < s.doc.sheets().size(); ++i)
        if (s.doc.sheets()[i].id == id) return i;
    throw InputError("unknown sheet '" + id + "'");
}

// Sheet as SVG text (the export writer) plus the view edges in sheet coordinates for picking.
std::string sheetPicture(std::uint32_t handle, std::string sheetId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const std::size_t si = sheetIndex(s, sheetId);
        std::vector<dv::Drawing> drawings = renderAll(s);
        dv::SvgOptions so;
        so.font = &requireFont();
        so.title = s.doc.computedSheets()[si].title.designation;
        const std::string svg = take(dv::writeSvg(drawings[si], so));
        const dd::ComputedSheet& cs = s.doc.computedSheets()[si];
        json views = json::array();
        for (const dd::ComputedView& cv : cs.views) {
            json edges = json::array();
            for (std::size_t i = 0; i < cv.sheetView.view.edges.size(); ++i) {
                const vw::ViewEdge& e = cv.sheetView.view.edges[i];
                // A broken or cropped view: only the drawn pieces can be picked (an edge divided by a break has several).
                for (const vw::Curve2& piece : vw::shownCurves(cv.sheetView, e.curve)) {
                    json je = curveJson(piece, cv.sheetView);
                    je["index"] = i;
                    je["visible"] = e.visibility == vw::Visibility::Visible;
                    je["class"] = enumName(e.cls, kEdgeClasses);
                    je["edgeIndex"] = e.edgeIndex ? json(*e.edgeIndex) : json(nullptr);
                    je["faceIndex"] = e.faceIndex ? json(*e.faceIndex) : json(nullptr);
                    edges.push_back(std::move(je));
                }
            }
            json breaks = json::array();
            for (const vw::ViewBreak& br : cv.sheetView.breaks)
                breaks.push_back({{"axis", br.axis == vw::BreakAxis::X ? "x" : "y"}, {"from", br.from}, {"to", br.to}, {"gap", br.gapMm()}});
            const vw::Box2 b = cv.sheetView.sheetBounds();
            views.push_back({{"id", cv.id},
                             {"kind", enumName(cv.kind, kViewKinds)},
                             {"inGroup", inGroup(cv.def)},
                             // W2-4: the view has a figure of a section (manual hatching is possible).
                             {"sectionFigure", bool(cv.section)},
                             {"label", cv.label},
                             {"scale", cv.scale.label()},
                             {"bounds", {{"minX", b.minX}, {"minY", b.minY}, {"maxX", b.maxX}, {"maxY", b.maxY}}},
                             // Sheet point = anchor + factor · (view point); view point = (P·right, P·up).
                             {"anchor", pointJson(cv.sheetView.anchor)},
                             {"factor", cv.sheetView.scale},
                             {"breaks", breaks},
                             {"frame", {{"toward", vec3Json(cv.sheetView.view.frame.toward)},
                                        {"right", vec3Json(cv.sheetView.view.frame.right)},
                                        {"up", vec3Json(cv.sheetView.view.frame.up())}}},
                             {"edges", edges}});
        }
        return {{"sheet", sheetId}, {"width", cs.sheet.widthMm}, {"height", cs.sheet.heightMm}, {"svg", svg}, {"views", views}};
    });
}

void register_picture() {
    emscripten::function("sheetPicture", &sheetPicture);
}

}  // namespace dw
