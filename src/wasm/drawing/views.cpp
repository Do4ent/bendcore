// Drawing WebAssembly module: views (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

void flatApply(dd::ViewDef& v, const json& j) {
    if (j.contains("flatRotation")) {
        const int deg = static_cast<int>(std::lround(numOr(j, "flatRotation", 0.0)));
        if (deg % 90 != 0) throw InputError("flatRotation must be a multiple of 90 degrees");
        v.flatRotation = ((deg % 360) + 360) % 360;
    }
    if (j.contains("flatFlip")) v.flatFlip = boolOr(j, "flatFlip", false);
    if (j.contains("bendLines")) v.bendLines = boolOr(j, "bendLines", true);
}

// A1c: the cutting line of a section in the coordinates of its marking view ([x, y] points, mm of the model) and the flip of
// the sight; validated by the document (two or more points, no coincident neighbours).
void sectionPathApply(dd::ViewDef& v, const json& j) {
    if (j.contains("sectionPath")) {
        if (!j.at("sectionPath").is_array()) throw InputError("sectionPath must be an array of [x, y] points");
        v.sectionPath.clear();
        for (const json& p : j.at("sectionPath")) v.sectionPath.push_back(point2From(p, "sectionPath[]"));
        if (v.sectionPath.size() < 2) throw InputError("sectionPath needs at least two points");
    }
    if (j.contains("sectionFlip")) v.sectionFlip = boolOr(j, "sectionFlip", false);
}

// A1d: an overlaid section (drawn on the marking view at the trace of the plane) and the turn of a section picture, degrees
// counter-clockwise; both belong to a slice (sectionKind "slice") and are validated by the document.
void sectionSliceApply(dd::ViewDef& v, const json& j) {
    if (j.contains("sectionOverlay")) v.sectionOverlay = boolOr(j, "sectionOverlay", false);
    if (j.contains("sectionRotation")) v.sectionRotation = numOr(j, "sectionRotation", 0.0);
}

// A1e: half view and half section of a base or a projected view: {point: [x, y, z], horizontal?, flip?} or null (off); the point is
// a point of the axis of symmetry in mm of the model, the plane through it parallel to the view is the cutting plane.
void halfSectionApply(dd::ViewDef& v, const json& j) {
    if (v.kind != dd::ViewKind::Base && v.kind != dd::ViewKind::Projected)
        throw InputError("a half section belongs to a base or a projected view");
    const json& h = j.at("halfSection");
    if (h.is_null()) {
        v.halfSection.reset();
        return;
    }
    if (!h.is_object()) throw InputError("halfSection must be an object {point, horizontal, flip} or null");
    vw::HalfSection half;
    half.point = vec3From(need(h, "point"), "halfSection.point");
    half.horizontal = boolOr(h, "horizontal", false);
    half.flip = boolOr(h, "flip", false);
    v.halfSection = half;
}

// A1f: cutaway of a quarter of a base, a projected or an axonometric view: {point: [x, y, z], a: [x, y, z], b: [x, y, z]} or null
// (off); the wedge {p : (p - point).a >= 0 and (p - point).b >= 0} is cut out, both faces are hatched.
void cutawayApply(dd::ViewDef& v, const json& j) {
    if (v.kind != dd::ViewKind::Base && v.kind != dd::ViewKind::Projected && v.kind != dd::ViewKind::Axonometric)
        throw InputError("a cutaway belongs to a base, a projected or an axonometric view");
    const json& q = j.at("cutaway");
    if (q.is_null()) {
        v.cutaway.reset();
        return;
    }
    if (!q.is_object()) throw InputError("cutaway must be an object {point, a, b} or null");
    vw::Cutaway c;
    c.point = vec3From(need(q, "point"), "cutaway.point");
    c.a = vec3From(need(q, "a"), "cutaway.a");
    c.b = vec3From(need(q, "b"), "cutaway.b");
    v.cutaway = c;
}

// W2-3: breaks of a view - an array [{axis: "x"|"y", from, to, style?: "straight"|"wavy"|"zigzag", gap?}] (mm of the model in view
// coordinates, gap in mm of the sheet); null or [] removes them. The crop contour - an array of [x, y] points in view coordinates
// (mm of the model) or, with cropSheet, of points of the sheet; null removes it. The kinds of view and the bounds are checked by
// the document.
void viewCutsApply(dd::ViewDef& v, const json& j, const dd::ComputedView* cv) {
    if (j.contains("breaks")) {
        const json& bs = j.at("breaks");
        std::vector<vw::ViewBreak> out;
        if (!bs.is_null()) {
            if (!bs.is_array()) throw InputError("breaks must be an array or null");
            for (const json& jb : bs) {
                if (!jb.is_object()) throw InputError("a break must be an object {axis, from, to, style, gap}");
                vw::ViewBreak b;
                const std::string axis = strOr(jb, "axis");
                if (axis == "x") b.axis = vw::BreakAxis::X;
                else if (axis == "y") b.axis = vw::BreakAxis::Y;
                else throw InputError("the axis of a break must be 'x' or 'y'");
                b.from = numOr(jb, "from", 0.0);
                b.to = numOr(jb, "to", 0.0);
                const std::string style = strOr(jb, "style");
                if (style == "straight") b.style = vw::ViewBreakStyle::Straight;
                else if (style == "zigzag") b.style = vw::ViewBreakStyle::Zigzag;
                else if (style.empty() || style == "wavy") b.style = vw::ViewBreakStyle::Wavy;
                else throw InputError("the style of a break must be 'straight', 'wavy' or 'zigzag'");
                if (jb.contains("gap") && !jb.at("gap").is_null()) b.gap = numOr(jb, "gap", 0.0);
                out.push_back(b);
            }
        }
        v.breaks = std::move(out);
    }
    if (j.contains("crop") || j.contains("cropSheet")) {
        const bool onSheet = j.contains("cropSheet");
        const json& pts = j.at(onSheet ? "cropSheet" : "crop");
        std::vector<dv::Point2> out;
        if (!pts.is_null()) {
            if (!pts.is_array() || pts.size() < 3) throw InputError("the crop contour needs at least 3 points");
            for (const json& p : pts) {
                const dv::Point2 q = point2From(p, "crop[]");
                if (onSheet && !cv) throw InputError("cropSheet needs a computed view");
                out.push_back(onSheet ? cv->sheetView.fromSheet(q) : q);
            }
        }
        v.crop = std::move(out);
    }
}

// Orientation of a base view from a standard view name relative to the default front view.
void orientBase(dd::ViewDef& v, const json& j) {
    if (j.contains("toward") || j.contains("right")) {
        v.toward = vec3From(need(j, "toward"), "toward");
        v.right = vec3From(need(j, "right"), "right");
        return;
    }
    const vw::StandardView sv = j.contains("standard") ? enumFrom(j.at("standard"), kStandard, "standard view") : vw::StandardView::Front;
    const vw::ViewFrame f = vw::standardFrame(vw::defaultFrontFrame(), sv);
    v.toward = f.toward;
    v.right = f.right;
}

std::string addView(std::uint32_t handle, std::string sheetId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "view");
        return transaction(s, "addView", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::ViewDef v;
            v.kind = enumFrom(need(j, "kind"), kViewKinds, "view kind");
            v.id = strOr(j, "id");
            if (v.id.empty()) v.id = freshId(s.doc, "V");
            v.parent = strOr(j, "parent");
            v.hidden = boolOr(j, "hidden", true);
            v.centerLines = boolOr(j, "centerLines", true);
            v.welds = boolOr(j, "welds", true);
            v.autoBalloons = boolOr(j, "autoBalloons", false);
            v.fasteners = boolOr(j, "fasteners", false);
            v.springs = boolOr(j, "springs", false);
            if (j.contains("scale")) v.scale = scaleFrom(j.at("scale"));
            if (j.contains("position") && !j.at("position").is_null()) v.position = point2From(j.at("position"), "position");
            if (v.parent.empty() && v.kind != dd::ViewKind::Base && v.kind != dd::ViewKind::Flat) {
                // Default parent: the base view of the sheet.
                for (const auto& o : sd.views)
                    if (o.kind == dd::ViewKind::Base) v.parent = o.id;
                if (v.parent.empty()) throw InputError("add a base view first");
            }
            if (j.contains("halfSection")) halfSectionApply(v, j);
            if (j.contains("cutaway")) cutawayApply(v, j);
            viewCutsApply(v, j, nullptr);
            switch (v.kind) {
                case dd::ViewKind::Base:
                    for (const auto& o : sd.views)
                        if (o.kind == dd::ViewKind::Base) throw InputError("sheet '" + sd.id + "' already has a base view");
                    orientBase(v, j);
                    break;
                case dd::ViewKind::Projected:
                    if (j.contains("standard")) {
                        // Standard view relative to the base view: side by GOST 2.305 placement.
                        const vw::StandardView st = enumFrom(j.at("standard"), kStandard, "standard view");
                        auto side = vw::standardPlacement(st, s.doc.settings().projection);
                        if (!side) throw InputError("the front view is the base view, not a projected one");
                        std::string base;
                        for (const auto& o : sd.views)
                            if (o.kind == dd::ViewKind::Base) base = o.id;
                        if (base.empty()) throw InputError("add a base view first");
                        if (st == vw::StandardView::Rear) {
                            // Beside the left (first angle) or right (third angle) view.
                            const vw::StandardView next = s.doc.settings().projection == vw::ProjectionMethod::FirstAngle
                                                              ? vw::StandardView::Left : vw::StandardView::Right;
                            const vw::SheetSide ns = *vw::standardPlacement(next, s.doc.settings().projection);
                            std::string neighbour;
                            for (const auto& o : sd.views)
                                if (o.kind == dd::ViewKind::Projected && o.parent == base && o.side && *o.side == ns) neighbour = o.id;
                            if (neighbour.empty()) throw InputError("the rear view is placed beside the " + enumName(next, kStandard) + " view: add it first");
                            v.parent = neighbour;
                        } else {
                            v.parent = base;
                        }
                        v.side = *side;
                    } else {
                        v.side = enumFrom(need(j, "side"), kSides, "side");
                    }
                    for (const auto& o : sd.views)
                        if (o.parent == v.parent && o.side && *o.side == *v.side && inGroup(o))
                            throw InputError("view '" + o.id + "' already stands " + enumName(*v.side, kSides) + " '" + v.parent + "'");
                    break;
                case dd::ViewKind::Axonometric:
                    if (j.contains("axonometry")) v.axonometry = enumFrom(j.at("axonometry"), kAxo, "axonometry");
                    break;
                case dd::ViewKind::Section: {
                    sectionSliceApply(v, j);
                    if (j.contains("sectionPath")) {
                        // A1c: a broken section or a plane at an angle; the orientation comes from the path.
                        if (j.contains("stepPoints") && !j.at("stepPoints").empty()) throw InputError("sectionPath excludes stepPoints");
                        if (j.contains("side") && !j.at("side").is_null()) throw InputError("a section by a path stands outside the projection relation");
                        sectionPathApply(v, j);
                        if (j.contains("sectionKind")) v.sectionKind = enumFrom(j.at("sectionKind"), kSecKinds, "section kind");
                        v.markView = strOr(j, "markView", v.parent);
                        v.ribsUnhatched = boolOr(j, "ribsUnhatched", false);
                        break;
                    }
                    v.planePoint = vec3From(need(j, "planePoint"), "planePoint");
                    if (j.contains("sectionKind")) v.sectionKind = enumFrom(j.at("sectionKind"), kSecKinds, "section kind");
                    v.markView = strOr(j, "markView", v.parent);
                    v.ribsUnhatched = boolOr(j, "ribsUnhatched", false);
                    if (j.contains("stepPoints")) {
                        if (!j.at("stepPoints").is_array()) throw InputError("stepPoints must be an array of [x, y, z]");
                        for (const json& p : j.at("stepPoints")) v.stepPoints.push_back(vec3From(p, "stepPoints[]"));
                    }
                    if (j.contains("side") && !j.at("side").is_null()) v.side = enumFrom(j.at("side"), kSides, "side");
                    else orientBase(v, j);
                    break;
                }
                case dd::ViewKind::Detail:
                    v.detailCenter = point2From(need(j, "detailCenter"), "detailCenter");
                    v.detailRadius = numOr(j, "detailRadius", 0.0);
                    if (v.detailRadius <= 0) throw InputError("detailRadius must be > 0");
                    break;
                case dd::ViewKind::Flat:
                    // A flat pattern of a sheet metal part: no parent, no projection relation.
                    flatApply(v, j);
                    break;
                case dd::ViewKind::Auxiliary: {
                    // Direction: toward (model, to the viewer) or the arrow angle on the parent view
                    // (degrees counter-clockwise from the parent's x axis; the sight lies in its plane).
                    v.rotated = boolOr(j, "rotated", false);
                    if (j.contains("toward")) {
                        v.toward = vec3From(j.at("toward"), "toward");
                    } else {
                        const double deg = numOr(j, "arrowAngle", std::nan(""));
                        if (!std::isfinite(deg)) throw InputError("an auxiliary view needs toward or arrowAngle");
                        const dd::ComputedView* parent = nullptr;
                        for (const auto& cs : s.doc.computedSheets())
                            if (cs.id == sd.id)
                                for (const auto& cv : cs.views)
                                    if (cv.id == v.parent) parent = &cv;
                        if (!parent) throw InputError("view '" + v.parent + "' is not computed yet");
                        const vw::ViewFrame& pf = parent->sheetView.view.frame;
                        const double a = deg * 3.14159265358979323846 / 180.0;
                        const vw::Vec3 sight = std::cos(a) * pf.right + std::sin(a) * pf.up();
                        v.toward = -1.0 * sight;
                    }
                    break;
                }
            }
            const std::string id = v.id;
            sd.views.push_back(std::move(v));
            return {{"id", id}};
        });
    });
}

// Views and annotations that depend on view id (children, section marks, annotations).
void collectDependents(const dd::SheetDef& sd, const std::string& id, std::set<std::string>& out) {
    out.insert(id);
    for (const auto& v : sd.views)
        if (!out.count(v.id) && (v.parent == id || v.markView == id)) collectDependents(sd, v.id, out);
}

std::string removeView(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeView", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            bool found = false;
            for (const auto& v : sd.views) found = found || v.id == viewId;
            if (!found) throw InputError("unknown view '" + viewId + "'");
            std::set<std::string> gone;
            collectDependents(sd, viewId, gone);
            std::erase_if(sd.views, [&](const dd::ViewDef& v) { return gone.count(v.id) > 0; });
            dd::eraseSheetItemsOfViews(sd, gone);
            return {{"removed", std::vector<std::string>(gone.begin(), gone.end())}};
        });
    });
}

// Moves a view so that the centre of its sheet bounds lands at (x, y). A view in projection
// relation moves its whole group (the base view position): the relation is kept by construction.
std::string moveView(std::uint32_t handle, std::string sheetId, std::string viewId, double x, double y) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!std::isfinite(x) || !std::isfinite(y)) throw InputError("view position must be finite");
        return transaction(s, "moveView", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedSheet& cs = computedSheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(cs, viewId);
            const vw::Box2 b = cv.sheetView.sheetBounds();
            const double dx = x - 0.5 * (b.minX + b.maxX), dy = y - 0.5 * (b.minY + b.maxY);
            dd::ViewDef* target = nullptr;
            for (auto& v : sd.views)
                if (v.id == viewId) target = &v;
            std::string moved = viewId;
            if (inGroup(*target)) {
                // Centre of the group (base position): the current centre of all group views.
                vw::Box2 all;
                for (const dd::ComputedView& o : cs.views) {
                    if (!inGroup(o.def)) continue;
                    const vw::Box2 ob = o.sheetView.sheetBounds();
                    all.add({ob.minX, ob.minY});
                    all.add({ob.maxX, ob.maxY});
                }
                for (auto& v : sd.views) {
                    if (v.kind != dd::ViewKind::Base) continue;
                    const dv::Point2 c = v.position ? *v.position : dv::Point2{0.5 * (all.minX + all.maxX), 0.5 * (all.minY + all.maxY)};
                    v.position = dv::Point2{c.x + dx, c.y + dy};
                    moved = v.id;
                }
            } else {
                // A view outside the projection link goes where it is dropped, not limited by its
                // auto-layout cell; the position is the centre of the picture with the room of its
                // label ("A-A") above, so the picture's centre lands at (x, y).
                const double room = target->kind == dd::ViewKind::Axonometric ? 0.0 : dd::kViewLabelRoom;
                target->position = dv::Point2{x, y + room / 2.0};
            }
            return {{"moved", moved}, {"group", inGroup(*target)}};
        });
    });
}

std::string setView(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "view");
        return transaction(s, "setView", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::ViewDef* v = nullptr;
            for (auto& o : sd.views)
                if (o.id == viewId) v = &o;
            if (!v) throw InputError("unknown view '" + viewId + "'");
            if (j.contains("scale")) {
                if (inGroup(*v) && !j.at("scale").is_null())
                    throw InputError("view '" + viewId + "' is in projection relation: its scale is the sheet scale (change the sheet scale)");
                v->scale = scaleFrom(j.at("scale"));
            }
            if (v->kind == dd::ViewKind::Flat) flatApply(*v, j);
            if (j.contains("hidden")) v->hidden = boolOr(j, "hidden", true);
            if (j.contains("centerLines")) v->centerLines = boolOr(j, "centerLines", true);
            if (j.contains("welds")) v->welds = boolOr(j, "welds", true);
            if (j.contains("autoBalloons")) v->autoBalloons = boolOr(j, "autoBalloons", false);
            if (j.contains("bearings")) v->bearings = boolOr(j, "bearings", true);
            if (j.contains("fasteners")) v->fasteners = boolOr(j, "fasteners", false);
            if (j.contains("springs")) v->springs = boolOr(j, "springs", false);
            if (j.contains("hatchMaterial")) {
                // null - by the material of the part; otherwise one of the GOST 2.306 symbols.
                if (j.at("hatchMaterial").is_null()) {
                    v->hatchMaterial.reset();
                } else {
                    const std::string name = strOr(j, "hatchMaterial");
                    const auto m = vw::hatchMaterialFromString(name);
                    if (!m) throw InputError("unknown hatch material '" + name + "'");
                    v->hatchMaterial = *m;
                }
            }
            if (j.contains("blackenBelow")) {
                // null - off; otherwise the width on the sheet (mm) below which a figure of a section is filled (format v9).
                if (j.at("blackenBelow").is_null()) v->blackenBelow.reset();
                else v->blackenBelow = numOr(j, "blackenBelow", 2.0);
            }
            if (j.contains("sectionPath") || j.contains("sectionFlip")) {
                if (v->kind != dd::ViewKind::Section) throw InputError("a section path belongs to a section view");
                sectionPathApply(*v, j);
            }
            if (j.contains("sectionOverlay") || j.contains("sectionRotation")) {
                if (v->kind != dd::ViewKind::Section) throw InputError("an overlaid or turned section belongs to a section view");
                sectionSliceApply(*v, j);
            }
            if (j.contains("halfSection")) halfSectionApply(*v, j);
            if (j.contains("cutaway")) cutawayApply(*v, j);
            if (j.contains("breaks") || j.contains("crop") || j.contains("cropSheet")) {
                const dd::ComputedView* computed = nullptr;
                if (j.contains("cropSheet"))
                    for (const dd::ComputedSheet& cs : s.doc.computedSheets())
                        for (const dd::ComputedView& c : cs.views)
                            if (cs.id == sheetId && c.id == viewId) computed = &c;
                viewCutsApply(*v, j, computed);
            }
            // W2-4: manual hatching goes with the half section or the cutaway that is switched off (one undo step).
            if (j.contains("halfSection") || j.contains("cutaway")) dd::eraseSectionHatchesWithoutFigure(sd);
            if (j.contains("ribsUnhatched")) {
                if (v->kind != dd::ViewKind::Section) throw InputError("ribs left unhatched belong to a section view");
                v->ribsUnhatched = boolOr(j, "ribsUnhatched", false);
            }
            if (j.contains("bearingSymbol")) {
                const std::string sym = strOr(j, "bearingSymbol");
                if (sym == "diagonals") v->bearingSymbol = an::BearingSymbol::Diagonals;
                else if (sym == "rollingElement") v->bearingSymbol = an::BearingSymbol::RollingElement;
                else throw InputError("unknown bearing symbol '" + sym + "'");
            }
            if (j.contains("balloonLine")) {
                const std::string line = strOr(j, "balloonLine");
                bool known = false;
                for (an::BalloonLine l : {an::BalloonLine::Auto, an::BalloonLine::Right, an::BalloonLine::Left, an::BalloonLine::Above,
                                          an::BalloonLine::Below})
                    if (line == an::toString(l)) {
                        v->balloonLine = l;
                        known = true;
                    }
                if (!known) throw InputError("unknown balloon line '" + line + "'");
            }
            if (j.contains("position")) {
                if (j.at("position").is_null()) v->position.reset();
                else v->position = point2From(j.at("position"), "position");
            }
            if (j.contains("detailRadius") && v->kind == dd::ViewKind::Detail) v->detailRadius = numOr(j, "detailRadius", v->detailRadius);
            if (j.contains("rotated")) {
                if (v->kind != dd::ViewKind::Auxiliary) throw InputError("only an auxiliary view can be rotated");
                v->rotated = boolOr(j, "rotated", false);
            }
            return nullptr;
        });
    });
}

void register_views() {
    emscripten::function("addView", &addView);
    emscripten::function("removeView", &removeView);
    emscripten::function("moveView", &moveView);
    emscripten::function("setView", &setView);
}

}  // namespace dw
