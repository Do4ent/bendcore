// Drawing WebAssembly module: annotations (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

an::Anchor anchorTo(const Session& s, an::RefKind kind, std::uint32_t index, an::AnchorKind ak) {
    an::Anchor a;
    a.kind = ak;
    a.ref.kind = kind;
    a.ref.index = index;
    const m::ElementKind ek = kind == an::RefKind::Face ? m::ElementKind::Face
                              : kind == an::RefKind::Edge ? m::ElementKind::Edge : m::ElementKind::Vertex;
    a.ref.persistent = take(dd::elementReference(*s.shown, ek, index));
    return a;
}

const vw::ViewEdge& pickedEdge(const dd::ComputedView& cv, const json& pick) {
    if (!pick.is_number_integer()) throw InputError("a picked edge is the integer index of a view edge");
    const long long i = pick.get<long long>();
    if (i < 0 || i >= (long long)cv.sheetView.view.edges.size())
        throw InputError("view '" + cv.id + "' has no edge " + std::to_string(i));
    return cv.sheetView.view.edges[std::size_t(i)];
}

// Direction of a straight view edge in sheet coordinates (unit), nullopt for curves.
std::optional<dv::Point2> lineDirection(const vw::ViewEdge& e) {
    dv::Point2 a, b;
    if (const auto* l = std::get_if<dv::LineSeg>(&e.curve)) {
        a = l->a;
        b = l->b;
    } else if (const auto* p = std::get_if<dv::Polyline>(&e.curve)) {
        // A polyline is straight when all its points lie on the chord.
        if (p->points.size() < 2) return std::nullopt;
        a = p->points.front();
        b = p->points.back();
        const double L = std::hypot(b.x - a.x, b.y - a.y);
        if (L < 1e-9) return std::nullopt;
        for (const dv::Point2& q : p->points)
            if (std::abs((b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x)) / L > 1e-6) return std::nullopt;
    } else {
        return std::nullopt;
    }
    const double L = std::hypot(b.x - a.x, b.y - a.y);
    if (L < 1e-12) return std::nullopt;
    return dv::Point2{(b.x - a.x) / L, (b.y - a.y) / L};
}

// Point of a picked edge for a linear dimension: a vertex of a straight edge, the centre of a
// circle or arc. Returns the anchor and its position in view coordinates.
std::pair<an::Anchor, dv::Point2> featurePoint(const Session& s, const vw::ViewEdge& e) {
    // A line of a section figure made by a model face (GOST 2.305, sections 6, 7): a point of the
    // section contour of that face - the middle of a line, the middle of an arc.
    if (!e.edgeIndex && e.faceIndex && e.cls == vw::EdgeClass::SectionCut) {
        dv::Point2 at;
        if (const auto* l = std::get_if<dv::LineSeg>(&e.curve)) {
            at = {0.5 * (l->a.x + l->b.x), 0.5 * (l->a.y + l->b.y)};
        } else if (const auto* a = std::get_if<dv::Arc>(&e.curve)) {
            double sweep = a->endDeg - a->startDeg;
            while (sweep <= 0) sweep += 360.0;
            const double mid = (a->startDeg + sweep / 2.0) * 3.14159265358979323846 / 180.0;
            at = {a->center.x + a->radius * std::cos(mid), a->center.y + a->radius * std::sin(mid)};
        } else if (const auto* c = std::get_if<dv::Circle>(&e.curve)) {
            at = {c->center.x, c->center.y - c->radius};
        } else if (const auto* p = std::get_if<dv::Polyline>(&e.curve)) {
            if (p->points.empty()) throw InputError("empty section line");
            at = p->points[p->points.size() / 2];
        }
        an::Anchor anchor = anchorTo(s, an::RefKind::Face, *e.faceIndex, an::AnchorKind::Section);
        anchor.at = at;
        return {anchor, at};
    }
    if (!e.edgeIndex) throw InputError("the picked line is a silhouette of a curved face, not a model edge: pick an edge or a circle");
    if (const auto* c = std::get_if<dv::Circle>(&e.curve))
        return {anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Center), c->center};
    if (const auto* a = std::get_if<dv::Arc>(&e.curve))
        return {anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Center), a->center};
    if (const auto* l = std::get_if<dv::LineSeg>(&e.curve))
        return {anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Start), l->a};
    if (const auto* p = std::get_if<dv::Polyline>(&e.curve))
        return {anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Start), p->points.front()};
    throw InputError("unsupported edge curve");
}

// Dimension definition from one or two picked view edges:
//   circle -> diameter, arc -> radius; two silhouettes of one cylinder -> diameter;
//   two straight edges: parallel and vertical on the sheet -> horizontal distance, parallel and
//   horizontal -> vertical distance, not parallel -> angle; a line and a circle / two circles ->
//   distance across the line (centre to centre along the larger offset).
// Anchor of a picked line for a level-2 dimension: a model edge, or - for a silhouette of a curved face - that face.
an::Anchor edgeOrFaceAnchor(const Session& s, const vw::ViewEdge& e, an::AnchorKind ak) {
    if (e.edgeIndex) return anchorTo(s, an::RefKind::Edge, *e.edgeIndex, ak);
    if (e.faceIndex) return anchorTo(s, an::RefKind::Face, *e.faceIndex, ak);
    throw InputError("the picked line has no model element: pick an edge or a silhouette of a face");
}

// Level-2 dimensions (format v5): options.kind names the type; the picks are the edges it needs.
an::DimensionDef levelTwoDimension(const Session& s, const dd::ComputedView& cv, const json& picks, const json& opts, const std::string& kind) {
    an::DimensionDef def;
    const std::size_t need = (kind == "arcLength" || kind == "taper") ? 1 : 2;
    if (!picks.is_array() || picks.size() != need)
        throw InputError(need == 1 ? "this dimension needs one picked edge" : "this dimension needs two picked edges");
    const vw::ViewEdge& e1 = pickedEdge(cv, picks[0]);
    const double offset = numOr(opts, "offset", 10.0);
    def.offset = offset;
    if (kind == "arcLength") {
        def.type = an::DimensionType::ArcLength;
        if (!e1.edgeIndex || !std::holds_alternative<dv::Arc>(e1.curve)) throw InputError("an arc length needs an arc edge");
        def.anchors.push_back(anchorTo(s, an::RefKind::Edge, *e1.edgeIndex, an::AnchorKind::Center));
        return def;
    }
    if (kind == "taper") {
        def.type = an::DimensionType::Taper;
        if (e1.edgeIndex || !e1.faceIndex) throw InputError("a taper is dimensioned on the silhouette of a conical face");
        def.anchors.push_back(anchorTo(s, an::RefKind::Face, *e1.faceIndex, an::AnchorKind::Center));
        def.leaderAngleDeg = numOr(opts, "leaderAngle", 45.0);
        return def;
    }
    const vw::ViewEdge& e2 = pickedEdge(cv, picks[1]);
    if (&e1 == &e2) throw InputError("the two picked edges are the same");
    if (kind == "chamfer" || kind == "slope") {
        def.type = kind == "chamfer" ? an::DimensionType::Chamfer : an::DimensionType::Slope;
        def.anchors = {edgeOrFaceAnchor(s, e1, an::AnchorKind::Start), edgeOrFaceAnchor(s, e2, an::AnchorKind::Start)};
        def.leaderAngleDeg = numOr(opts, "leaderAngle", 45.0);
        def.offset = std::max(std::abs(offset), 5.0);
        return def;
    }
    if (kind == "circleDistance") {
        def.type = an::DimensionType::CircleDistance;
        const auto round = [](const vw::ViewEdge& e) {
            return std::holds_alternative<dv::Circle>(e.curve) || std::holds_alternative<dv::Arc>(e.curve);
        };
        for (const vw::ViewEdge* e : {&e1, &e2})
            if (!round(*e) && !(e->faceIndex && !e->edgeIndex))
                throw InputError("a distance between circles needs two circles, arcs or cylinder silhouettes");
        def.anchors = {edgeOrFaceAnchor(s, e1, an::AnchorKind::Center), edgeOrFaceAnchor(s, e2, an::AnchorKind::Center)};
        def.circleMode = enumFrom(json(strOr(opts, "mode", "centers")), kCircleModes, "circle distance mode");
        return def;
    }
    if (kind == "ordinate") {
        def.type = an::DimensionType::Ordinate;
        def.anchors = {featurePoint(s, e1).first, featurePoint(s, e2).first};
        def.ordinateY = opts.contains("ordinateY") && opts.at("ordinateY").is_boolean() && opts.at("ordinateY").get<bool>();
        return def;
    }
    throw InputError("unknown dimension kind '" + kind + "'");
}

an::DimensionDef dimensionFromPicks(const Session& s, const dd::ComputedView& cv, const json& picks, const json& opts) {
    if (const std::string kind = strOr(opts, "kind"); !kind.empty()) return levelTwoDimension(s, cv, picks, opts, kind);
    if (!picks.is_array() || picks.empty() || picks.size() > 2) throw InputError("pick one or two edges of the view");
    an::DimensionDef def;
    const vw::Box2 vb = cv.sheetView.view.bounds;
    const dv::Point2 centre{0.5 * (vb.minX + vb.maxX), 0.5 * (vb.minY + vb.maxY)};
    const double offset = numOr(opts, "offset", 10.0);
    if (picks.size() == 1) {
        const vw::ViewEdge& e = pickedEdge(cv, picks[0]);
        if (!e.edgeIndex && e.faceIndex && e.cls == vw::EdgeClass::SectionCut &&
            (std::holds_alternative<dv::Circle>(e.curve) || std::holds_alternative<dv::Arc>(e.curve))) {
            // A circle or an arc of a section figure: the cylinder face that made it.
            def.type = std::holds_alternative<dv::Circle>(e.curve) ? an::DimensionType::Diameter : an::DimensionType::Radius;
            def.anchors.push_back(anchorTo(s, an::RefKind::Face, *e.faceIndex, an::AnchorKind::Center));
            def.leaderAngleDeg = numOr(opts, "leaderAngle", 45.0);
            return def;
        }
        if (!e.edgeIndex) throw InputError("the picked line is a silhouette: pick both silhouettes of the cylinder for its diameter");
        if (std::holds_alternative<dv::Circle>(e.curve)) {
            def.type = an::DimensionType::Diameter;
        } else if (std::holds_alternative<dv::Arc>(e.curve)) {
            def.type = an::DimensionType::Radius;
        } else {
            throw InputError("one picked edge gives a dimension only for a circle (diameter) or an arc (radius); pick two lines for a distance");
        }
        def.anchors.push_back(anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Center));
        def.leaderAngleDeg = numOr(opts, "leaderAngle", 45.0);
        return def;
    }
    const vw::ViewEdge& e1 = pickedEdge(cv, picks[0]);
    const vw::ViewEdge& e2 = pickedEdge(cv, picks[1]);
    if (&e1 == &e2) throw InputError("the two picked edges are the same");
    if (!e1.edgeIndex && !e2.edgeIndex && e1.faceIndex && e2.faceIndex && *e1.faceIndex == *e2.faceIndex) {
        def.type = an::DimensionType::Diameter;
        def.anchors.push_back(anchorTo(s, an::RefKind::Face, *e1.faceIndex, an::AnchorKind::Center));
        def.offset = 8.0;  // overshoot of the dimension line past the end of the silhouettes, sheet mm
        return def;
    }
    const auto d1 = lineDirection(e1), d2 = lineDirection(e2);
    if (d1 && d2) {
        const double cr = d1->x * d2->y - d1->y * d2->x;
        if (std::abs(cr) > 1e-6) {
            if (!e1.edgeIndex || !e2.edgeIndex) throw InputError("an angle is measured between model edges, not silhouettes");
            def.type = an::DimensionType::Angle;
            def.anchors.push_back(anchorTo(s, an::RefKind::Edge, *e1.edgeIndex, an::AnchorKind::Start));
            def.anchors.push_back(anchorTo(s, an::RefKind::Edge, *e2.edgeIndex, an::AnchorKind::Start));
            def.offset = std::max(std::abs(offset), 15.0);
            return def;
        }
    }
    // Distance: the measuring axis is across the lines.
    const auto [a1, p1] = featurePoint(s, e1);
    const auto [a2, p2] = featurePoint(s, e2);
    const auto dir = d1 ? d1 : d2;
    bool horizontal;  // measure along x of the sheet
    if (dir) {
        if (std::abs(dir->x) < 1e-6) horizontal = true;
        else if (std::abs(dir->y) < 1e-6) horizontal = false;
        else throw InputError("the picked lines are inclined: distances are measured between vertical or horizontal lines of the view");
    } else {
        horizontal = std::abs(p2.x - p1.x) >= std::abs(p2.y - p1.y);
    }
    def.type = horizontal ? an::DimensionType::Horizontal : an::DimensionType::Vertical;
    def.anchors = {a1, a2};
    // Outside the view: above/below (horizontal) or left/right (vertical) of the nearer side.
    if (horizontal) {
        const double my = 0.5 * (p1.y + p2.y);
        def.offset = my >= centre.y ? std::abs(offset) : -std::abs(offset);
    } else {
        const double mx = 0.5 * (p1.x + p2.x);
        def.offset = mx <= centre.x ? std::abs(offset) : -std::abs(offset);
    }
    return def;
}

std::string addDimension(std::uint32_t handle, std::string sheetId, std::string viewId, std::string picksText, std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json picks = parseArg(picksText, "picks");
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "addDimension", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            dd::DimensionItem item;
            item.id = strOr(opts, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "D");
            item.view = viewId;
            if (cv.kind == dd::ViewKind::Flat && !strOr(opts, "kind").empty())
                throw InputError("dimensions of this type are not placed on a flat pattern view (its size is in the title and the bend table)");
            item.def = dimensionFromPicks(s, cv, picks, opts);
            // Optional properties at creation: half dimension, notation, placement of arrows and number.
            if (opts.contains("half") && opts.at("half").is_boolean()) item.def.half = opts.at("half").get<bool>();
            if (opts.contains("notation")) item.def.notation = enumFrom(opts.at("notation"), kNotations, "dimension notation");
            if (opts.contains("arrows")) item.def.arrows = enumFrom(opts.at("arrows"), kArrowPlacements, "arrow placement");
            if (opts.contains("textPlacement")) item.def.textPlacement = enumFrom(opts.at("textPlacement"), kTextPlacements, "text placement");
            if (opts.contains("tolerance") && !opts.at("tolerance").is_null())
                item.def.tolerance = take(an::parseToleranceClass(strOr(opts, "tolerance")));
            const std::string id = item.id;
            sd.dimensions.push_back(std::move(item));
            return {{"id", id}};
        });
    });
}

// Reference dimension on a view from a saved measurement of the model (DrawingDocument::
// addReferenceDimension): options {id?, diameter?, offset?}. A measurement that cannot be shown on
// the view is refused with the kernel's reason (Unsupported), the drawing is unchanged.
std::string addReferenceDimension(std::uint32_t handle, std::string sheetId, std::string viewId, std::string measurementId,
                                  std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "addReferenceDimension", [&]() -> json {
            dd::DrawingDocument::ReferenceDimensionRequest rq;
            rq.sheet = sheetId;
            rq.view = viewId;
            rq.measurement = measurementId;
            rq.id = strOr(opts, "id");
            if (rq.id.empty()) rq.id = freshId(s.doc, "D");
            rq.diameter = opts.contains("diameter") && opts.at("diameter").is_boolean() && opts.at("diameter").get<bool>();
            rq.offset = numOr(opts, "offset", 10.0);
            return {{"id", take(s.doc.addReferenceDimension(*s.shown, rq))}};
        });
    });
}

std::string setDimension(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "dimension");
        return transaction(s, "setDimension", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (auto& d : sd.dimensions) {
                if (d.id != id) continue;
                if (j.contains("offset")) d.def.offset = numOr(j, "offset", d.def.offset);
                if (j.contains("textShift")) d.def.textShift = numOr(j, "textShift", d.def.textShift);
                if (j.contains("decimals")) d.def.decimals = int(numOr(j, "decimals", d.def.decimals));
                if (j.contains("tolerance"))
                    d.def.tolerance = j.at("tolerance").is_null() || strOr(j, "tolerance").empty()
                                          ? std::nullopt
                                          : std::optional(take(an::parseToleranceClass(strOr(j, "tolerance"))));
                if (j.contains("toleranceDisplay")) d.def.toleranceDisplay = enumFrom(j.at("toleranceDisplay"), kTolDisp, "tolerance display");
                if (j.contains("textOverride"))
                    d.def.textOverride = j.at("textOverride").is_null() || strOr(j, "textOverride").empty()
                                             ? std::nullopt : std::optional(strOr(j, "textOverride"));
                if (j.contains("prefix")) d.def.prefix = strOr(j, "prefix");
                if (j.contains("suffix")) d.def.suffix = strOr(j, "suffix");
                // Level-2 properties (format v5).
                if (j.contains("half")) {
                    const bool half = j.at("half").get<bool>();
                    const an::DimensionType t = d.def.type;
                    if (half && t != an::DimensionType::Horizontal && t != an::DimensionType::Vertical && t != an::DimensionType::Aligned)
                        throw InputError("only a linear dimension can be a half dimension");
                    d.def.half = half;
                }
                if (j.contains("circleMode")) d.def.circleMode = enumFrom(j.at("circleMode"), kCircleModes, "circle distance mode");
                if (j.contains("arrows")) d.def.arrows = enumFrom(j.at("arrows"), kArrowPlacements, "arrow placement");
                if (j.contains("textPlacement")) d.def.textPlacement = enumFrom(j.at("textPlacement"), kTextPlacements, "text placement");
                if (j.contains("notation")) d.def.notation = enumFrom(j.at("notation"), kNotations, "dimension notation");
                // Group drawing (GOST 2.113): letter of a dimension that differs between configurations.
                if (j.contains("groupLetter")) d.groupLetter = strOr(j, "groupLetter");
                return nullptr;
            }
            throw InputError("unknown dimension '" + id + "'");
        });
    });
}

// Edge reference of a picked straight model edge (roughness, tolerance, datum).
m::TopoReference edgeReferenceOfPick(const Session& s, const dd::ComputedView& cv, const json& pick) {
    const vw::ViewEdge& e = pickedEdge(cv, pick);
    if (!e.edgeIndex) throw InputError("the picked line is a silhouette: pick a model edge");
    if (!lineDirection(e)) throw InputError("pick a straight edge: the symbol stands on the line of a surface");
    return take(dd::elementReference(*s.shown, m::ElementKind::Edge, *e.edgeIndex));
}

std::string addSymbol(std::uint32_t handle, std::string sheetId, std::string viewId, std::string kind, std::string pickText,
                      std::string specText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json pick = parseArg(pickText, "pick");
        const json spec = specText.empty() ? json::object() : parseArg(specText, "symbol");
        return transaction(s, "addSymbol", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            const double at = numOr(spec, "at", 0.5);
            if (at < 0 || at > 1) throw InputError("at must be within 0..1");
            std::string id = strOr(spec, "id");
            if (kind == "roughness") {
                dd::RoughnessItem r;
                r.id = id.empty() ? freshId(s.doc, "R") : id;
                r.view = viewId;
                r.edge = edgeReferenceOfPick(s, cv, pick);
                r.at = at;
                r.spec = roughFrom(spec);
                id = r.id;
                sd.roughness.push_back(std::move(r));
            } else if (kind == "tolerance") {
                dd::ToleranceItem t;
                t.id = id.empty() ? freshId(s.doc, "T") : id;
                t.view = viewId;
                t.edge = edgeReferenceOfPick(s, cv, pick);
                t.at = at;
                t.frame.characteristic = enumFrom(need(spec, "characteristic"), kGeomChars, "geometric characteristic");
                t.frame.tolerance = strOr(spec, "tolerance");
                t.frame.diameterZone = boolOr(spec, "diameterZone", false);
                if (spec.contains("datums"))
                    for (const json& d : spec.at("datums"))
                        if (d.is_string() && !d.get<std::string>().empty()) t.frame.datums.push_back(d.get<std::string>());
                id = t.id;
                sd.tolerances.push_back(std::move(t));
            } else if (kind == "datum") {
                dd::DatumItem d;
                d.id = id.empty() ? freshId(s.doc, "B") : id;
                d.view = viewId;
                d.edge = edgeReferenceOfPick(s, cv, pick);
                d.at = at;
                d.letter = strOr(spec, "letter");
                id = d.id;
                sd.datums.push_back(std::move(d));
            } else {
                throw InputError("symbol kind must be 'roughness', 'tolerance' or 'datum'");
            }
            return {{"id", id}};
        });
    });
}

// Manual position (ГОСТ 2.109) on a picked model edge of an assembly view; spec: { id?, at?: [x, y]
// sheet point of the shelf }. The number comes from the specification at every update.
std::string addBalloon(std::uint32_t handle, std::string sheetId, std::string viewId, std::string pickText, std::string specText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json pick = parseArg(pickText, "pick");
        const json spec = specText.empty() ? json::object() : parseArg(specText, "position");
        return transaction(s, "addBalloon", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            const vw::ViewEdge& e = pickedEdge(cv, pick);
            if (!e.edgeIndex) throw InputError("the picked line is a silhouette: pick a model edge of a part");
            dd::BalloonItem b;
            b.id = strOr(spec, "id");
            if (b.id.empty()) b.id = freshId(s.doc, "P");
            b.view = viewId;
            b.edge = take(dd::elementReference(*s.shown, m::ElementKind::Edge, *e.edgeIndex));
            if (spec.contains("at") && !spec.at("at").is_null()) b.at = point2From(spec.at("at"), "at");
            const std::string id = b.id;
            sd.balloons.push_back(std::move(b));
            return {{"id", id}};
        });
    });
}

// Moves the shelf of a manual position (at: [x, y]) or puts it back to the default place (null).
std::string setBalloon(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "position");
        return transaction(s, "setBalloon", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (auto& b : sd.balloons) {
                if (b.id != id) continue;
                if (j.contains("at")) {
                    b.at = j.at("at").is_null() ? std::nullopt : std::optional(point2From(j.at("at"), "at"));
                    b.arranged = false;  // the shelf is placed by hand again
                }
                return nullptr;
            }
            throw InputError("unknown position '" + id + "'");
        });
    });
}

// Moves the shelf of an automatic position (part definition on view viewId) to at: [x, y] — it
// leaves the line of shelves — or puts it back on the line (null); DrawingDocument::setAutoBalloon.
std::string setAutoBalloon(std::uint32_t handle, std::string sheetId, std::string viewId, std::uint32_t definition, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "position");
        return transaction(s, "setAutoBalloon", [&]() -> json {
            std::optional<dv::Point2> at;
            if (j.contains("at") && !j.at("at").is_null()) at = point2From(j.at("at"), "at");
            take(s.doc.setAutoBalloon(sheetId, viewId, definition, at));
            return nullptr;
        });
    });
}

std::string removeAnnotation(std::uint32_t handle, std::string sheetId, std::string id) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeAnnotation", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const std::size_t n = dd::eraseSheetItem(sd, id);
            if (n == 0) throw InputError("unknown annotation '" + id + "'");
            return nullptr;
        });
    });
}

void register_annotations() {
    emscripten::function("addDimension", &addDimension);
    emscripten::function("setDimension", &setDimension);
    emscripten::function("addReferenceDimension", &addReferenceDimension);
    emscripten::function("addSymbol", &addSymbol);
    emscripten::function("removeAnnotation", &removeAnnotation);
    emscripten::function("addBalloon", &addBalloon);
    emscripten::function("setBalloon", &setBalloon);
    emscripten::function("setAutoBalloon", &setAutoBalloon);
}

}  // namespace dw
