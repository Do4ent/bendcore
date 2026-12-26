// Drawing WebAssembly module: tables (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>

namespace dw {

// The bend table of a sheet: view = id of a flat pattern view; an empty id removes the table.
std::string setBendTable(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "setBendTable", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            if (viewId.empty()) {
                sd.bendTable.reset();
                return nullptr;
            }
            bool flat = false;
            for (const auto& v : sd.views) flat = flat || (v.id == viewId && v.kind == dd::ViewKind::Flat);
            if (!flat) throw InputError("the bend table belongs to a flat pattern view: '" + viewId + "' is not one");
            sd.bendTable = dd::BendTableDef{viewId};
            return nullptr;
        });
    });
}

// The entry face of holes picked by an edge of the view: the face of a silhouette line, or - for a model edge - the
// planar face that contains the edge and turns towards the viewer (the largest normal . toward; the face of the
// hole's rim). A model edge with no planar face on it is refused.
std::uint32_t entryFaceOfEdge(const Session& s, const vw::ProjectedView& view, const vw::ViewEdge& e) {
    if (!e.edgeIndex) {
        if (e.faceIndex) return *e.faceIndex;
        throw InputError("the picked line has no model face");
    }
    const an::ModelBinding binding = shownBinding(s);  // keeps the topology alive
    const bendcore::kernel::TopologyIndex& topo = binding.topology();
    const TopoDS_Edge& edge = topo.edges().at(*e.edgeIndex).edge;
    std::optional<std::uint32_t> best;
    double bestDot = -2.0;
    for (std::uint32_t fi = 0; fi < topo.faces().size(); ++fi) {
        const bendcore::kernel::FaceInfo& f = topo.faces()[fi];
        if (f.surface != bendcore::kernel::SurfaceType::Plane) continue;
        bool contains = false;
        for (TopExp_Explorer ex(f.face, TopAbs_EDGE); ex.More() && !contains; ex.Next()) contains = ex.Current().IsSame(edge);
        if (!contains) continue;
        gp_Dir n = BRepAdaptor_Surface(f.face).Plane().Axis().Direction();
        if (f.face.Orientation() == TopAbs_REVERSED) n.Reverse();
        const double dot = n.X() * view.frame.toward.x + n.Y() * view.frame.toward.y + n.Z() * view.frame.toward.z;
        if (dot > bestDot) {
            bestDot = dot;
            best = fi;
        }
    }
    if (!best) throw InputError("the picked line has no model face");
    return *best;
}

void holeTableApply(an::HoleTableDef& def, const json& j) {
    if (j.contains("marking")) def.marking = enumFrom(j.at("marking"), kHoleMarkings, "hole marking");
    if (j.contains("marks")) def.marks = boolOr(j, "marks", true);
    if (j.contains("decimals")) {
        const int d = static_cast<int>(std::lround(numOr(j, "decimals", 2.0)));
        if (d < 0 || d > 4) throw InputError("decimals must be 0..4");
        def.decimals = d;
    }
    if (j.contains("threadTolerance")) {
        def.threadTolerance = strOr(j, "threadTolerance");
        for (char c : def.threadTolerance)
            if (!std::isalnum(static_cast<unsigned char>(c))) throw InputError("tolerance field: letters and digits only (6H, 6g)");
    }
    if (j.contains("originShift")) def.originShift = point2From(j.at("originShift"), "originShift");
}

// Hole table on a view: {id?, marking?, marks?, decimals?, threadTolerance?, originShift?,
// faceEdge? (index of a view edge of the entry face's picked line: the face of the edge),
// originEdge? (index of a view edge: its centre or start is the origin of the coordinates)}.
std::string addHoleTable(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "hole table");
        return transaction(s, "addHoleTable", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            an::HoleTableDef def;
            def.id = strOr(j, "id");
            if (def.id.empty()) def.id = freshId(s.doc, "HT");
            def.view = viewId;
            holeTableApply(def, j);
            if (j.contains("faceEdge") && !j.at("faceEdge").is_null()) {
                const std::size_t i = static_cast<std::size_t>(numOr(j, "faceEdge", -1.0));
                if (i >= cv.sheetView.view.edges.size()) throw InputError("faceEdge is not an edge of view '" + viewId + "'");
                def.face = take(dd::elementReference(*s.shown, m::ElementKind::Face, entryFaceOfEdge(s, cv.sheetView.view, cv.sheetView.view.edges[i])));
            }
            if (j.contains("originEdge") && !j.at("originEdge").is_null()) {
                const std::size_t i = static_cast<std::size_t>(numOr(j, "originEdge", -1.0));
                if (i >= cv.sheetView.view.edges.size()) throw InputError("originEdge is not an edge of view '" + viewId + "'");
                def.origin = featurePoint(s, cv.sheetView.view.edges[i]).first;
            }
            const std::string id = def.id;
            sd.holeTables.push_back(std::move(def));
            return {{"id", id}};
        });
    });
}

std::string setHoleTable(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "hole table");
        return transaction(s, "setHoleTable", [&]() -> json {
            for (auto& t : sheetOf(s, sheetId).holeTables) {
                if (t.id != id) continue;
                holeTableApply(t, j);
                if (j.contains("resetOrigin") && boolOr(j, "resetOrigin", false)) t.origin.reset();
                if (j.contains("resetFace") && boolOr(j, "resetFace", false)) t.face.reset();
                return nullptr;
            }
            throw InputError("unknown hole table '" + id + "'");
        });
    });
}

// Coordinate table (ISO 129-1, clause 7) on a view: picks = view edges, the first is the origin (its centre or
// start), the others are the numbered points (centres of circles, ends of lines); {id?, caption?, decimals?}.
std::string addCoordinateTable(std::uint32_t handle, std::string sheetId, std::string viewId, std::string picksText, std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json picks = parseArg(picksText, "picks");
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "addCoordinateTable", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            if (cv.kind == dd::ViewKind::Flat) throw InputError("a coordinate table is not placed on a flat pattern view (its holes have the hole table)");
            if (!picks.is_array() || picks.size() < 2) throw InputError("pick the origin and at least one point for a coordinate table");
            dd::CoordinateTableItem item;
            item.id = strOr(opts, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "CT");
            item.view = viewId;
            if (opts.contains("caption")) item.def.caption = strOr(opts, "caption");
            if (opts.contains("decimals")) {
                const int d = static_cast<int>(std::lround(numOr(opts, "decimals", 2.0)));
                if (d < 0 || d > 4) throw InputError("decimals must be 0..4");
                item.def.decimals = d;
            }
            for (std::size_t i = 0; i < picks.size(); ++i) {
                const an::Anchor a = featurePoint(s, pickedEdge(cv, picks[i])).first;
                if (i == 0) item.def.origin = a;
                else item.def.points.push_back(a);
            }
            const std::string id = item.id;
            sd.coordinateTables.push_back(std::move(item));
            return {{"id", id}};
        });
    });
}

// Short notes of identical holes (one note per group) (GOST 2.318) on a view: {id?, faceEdge? (a view edge of the entry face),
// decimals?, threadTolerance?}.
std::string addHoleNotes(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = text.empty() ? json::object() : parseArg(text, "hole notes");
        return transaction(s, "addHoleNotes", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            if (cv.kind == dd::ViewKind::Flat) throw InputError("simplified hole notes are not placed on a flat pattern view (its holes have the hole table)");
            dd::HoleNotesItem item;
            item.id = strOr(j, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "HN");
            item.view = viewId;
            if (j.contains("decimals")) {
                const int d = static_cast<int>(std::lround(numOr(j, "decimals", 2.0)));
                if (d < 0 || d > 4) throw InputError("decimals must be 0..4");
                item.decimals = d;
            }
            if (j.contains("threadTolerance")) {
                item.threadTolerance = strOr(j, "threadTolerance");
                for (char c : item.threadTolerance)
                    if (!std::isalnum(static_cast<unsigned char>(c))) throw InputError("tolerance field: letters and digits only (6H, 6g)");
            }
            if (j.contains("faceEdge") && !j.at("faceEdge").is_null()) {
                const vw::ViewEdge& e = pickedEdge(cv, j.at("faceEdge"));
                item.face = take(dd::elementReference(*s.shown, m::ElementKind::Face, entryFaceOfEdge(s, cv.sheetView.view, e)));
            }
            const std::string id = item.id;
            sd.holeNotes.push_back(std::move(item));
            return {{"id", id}};
        });
    });
}

// Thread dimension (GOST 2.311, p. 5) on a view: the thread nearest to the sheet point `at`
// ([x, y]); {at, toleranceField?, offset?, leaderAngle?, textShift?, id?}.
std::string addThreadNote(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "thread dimension");
        return transaction(s, "addThreadNote", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            // Thread dimensions are placed on side and end views only (not on axonometry, GOST 2.317).
            const bool any = std::any_of(cv.threads.begin(), cv.threads.end(),
                                         [](const an::ThreadImage& t) { return t.aspect != an::ThreadAspect::Oblique; });
            if (!any) throw InputError("view '" + viewId + "' shows no thread to dimension");
            const dv::Point2 at = point2From(need(j, "at"), "at");
            const an::ThreadImage* best = nullptr;
            double bestD = 1e300;
            for (const an::ThreadImage& t : cv.threads) {
                if (t.aspect == an::ThreadAspect::Oblique) continue;
                double d;
                if (t.aspect == an::ThreadAspect::End) {
                    const dv::Point2 c = cv.sheetView.toSheet(t.majorArc.center);
                    d = std::abs(std::hypot(at.x - c.x, at.y - c.y) - t.majorArc.radius * cv.sheetView.scale);
                } else {
                    d = std::min(segmentDistance(at, cv.sheetView.toSheet(t.majorLines[0].a), cv.sheetView.toSheet(t.majorLines[0].b)),
                                 segmentDistance(at, cv.sheetView.toSheet(t.majorLines[1].a), cv.sheetView.toSheet(t.majorLines[1].b)));
                }
                if (d < bestD) {
                    bestD = d;
                    best = &t;
                }
            }
            if (best->faces.empty()) throw InputError("the thread has no face");
            dd::ThreadNoteItem item;
            item.id = strOr(j, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "TH");
            item.view = viewId;
            item.face = take(dd::elementReference(*s.shown, m::ElementKind::Face, best->faces.front()));
            threadDefApply(item.def, j);
            const std::string id = item.id;
            sd.threadNotes.push_back(std::move(item));
            return {{"id", id}, {"thread", an::threadDesignationText(best->thread)}};
        });
    });
}

std::string setThreadNote(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "thread dimension");
        return transaction(s, "setThreadNote", [&]() -> json {
            for (auto& t : sheetOf(s, sheetId).threadNotes) {
                if (t.id != id) continue;
                threadDefApply(t.def, j);
                return nullptr;
            }
            throw InputError("unknown thread dimension '" + id + "'");
        });
    });
}

// Undo/redo of the drawing edits: the definitions are restored and the drawing is updated
// against the shown model snapshot; if the update fails, the step is reverted.
std::string undoRedo(std::uint32_t handle, bool undo) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
        const std::string entry = take(undo ? s.history.undo(s.doc) : s.history.redo(s.doc));
        std::uint64_t serial = 0;
        const std::string label = splitStepLabel(entry, serial);
        const auto step = s.modelSteps.find(serial);
        const bool hasStep = serial != 0 && step != s.modelSteps.end();
        // The model before the step, to put back when the step cannot be applied.
        const std::string partNow = hasStep && s.kind == dd::ModelKind::Part && !step->second.partBefore.empty() ? take(s.part->toJson()) : std::string();
        const std::optional<dd::ModelSnapshot> shownNow = s.shown;
        const dd::AssemblySnapshotOptions explodeNow = s.explode;
        const auto revert = [&] {
            (void)(undo ? s.history.redo(s.doc) : s.history.undo(s.doc));
            s.explode = explodeNow;
            if (!partNow.empty()) replacePart(s, partNow);
            s.shown = shownNow;
            if (auto r = s.doc.update(*s.shown, *s.cache, s.spec ? s.spec->specification() : nullptr); r) s.lastReport = r.value();
        };
        try {
            if (hasStep) applyModelStep(s, step->second, !undo);
            // Undo and redo restore the exploded view of the drawing together with its settings.
            if (label == "setAssemblyExplode" && s.assembly) {
                std::vector<std::string> ignored;  // the same setting was applied when the step was made
                s.explode = dd::assemblyExplodeOptions(*s.assembly, s.doc.settings().assemblyExplode, ignored);
                s.shown = currentSnapshot(s);
            }
            dd::UpdateReport rep = runUpdate(s, *s.shown);
            return {{"label", label}, {"warnings", rep.warnings}, {"dangling", rep.dangling}, {"history", historyJson(s)}};
        } catch (...) {
            revert();
            throw;
        }
    });
}

void register_tables() {
    emscripten::function("addThreadNote", &addThreadNote);
    emscripten::function("setThreadNote", &setThreadNote);
    emscripten::function("setBendTable", &setBendTable);
    emscripten::function("addHoleTable", &addHoleTable);
    emscripten::function("setHoleTable", &setHoleTable);
    emscripten::function("addCoordinateTable", &addCoordinateTable);
    emscripten::function("addHoleNotes", &addHoleNotes);
}

}  // namespace dw
