// Surface modelling, part 2 (B4b): trim a surface (mutually and by a tool), cut a solid with a surface, replace
// the face of a solid with a surface. All three divide a shape with BRepAlgoAPI_Splitter and keep the parts
// on the chosen side (docs/modeling/SURFACES.md).

#include "surface_common.hpp"

#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <GeomAPI_IntCS.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Geom_Line.hxx>
#include <Geom_Surface.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace detail;

namespace {

double toleranceFor(const std::vector<TopoDS_Shape>& shapes) {
    return std::max(1e-9, 1e-7 * std::max(1.0, boundingDiagonal(shapes)));
}

TopoDS_Shape compoundOfFaces(const std::vector<TopoDS_Face>& faces) {
    return compoundOf(std::vector<TopoDS_Shape>(faces.begin(), faces.end()));
}

// Splitter run: the history of the split and the result shape.
struct SplitRun {
    History raw;
    TopoDS_Shape shape;
};
Result<SplitRun> runSplitter(const std::vector<TopoDS_Shape>& args, const std::vector<TopoDS_Face>& tools, const char* what) {
    BRepAlgoAPI_Splitter splitter;
    ShapeList a, t;
    for (const auto& s : args) a.Append(s);
    for (const auto& f : tools) t.Append(f);
    splitter.SetArguments(a);
    splitter.SetTools(t);
    splitter.SetToFillHistory(true);
    splitter.Build();
    if (!splitter.IsDone() || splitter.HasErrors())
        return Error{ErrorCode::OperationFailed, std::string(what) + ": BRepAlgoAPI_Splitter failed (the tool does not split the shape)"};
    SplitRun run;
    run.raw = splitter.History();
    if (run.raw.IsNull()) return Error{ErrorCode::OperationFailed, std::string(what) + ": BRepAlgoAPI_Splitter returned no history"};
    run.shape = splitter.Shape();
    return run;
}

// One side of a trim: the surface bodies split by the tool faces, the pieces on the chosen side regrouped.
struct TrimSide {
    std::vector<TopoDS_Shape> kept;
    History history;
    bool touched = false;
};
// The tool faces grown past the bodies (the faces themselves when `extend` is off).
Result<std::vector<TopoDS_Face>> toolFor(const std::vector<TopoDS_Shape>& bodies, const std::vector<TopoDS_Face>& tool, bool extend) {
    using R = Result<std::vector<TopoDS_Face>>;
    if (!extend) return tool;
    std::vector<TopoDS_Shape> all = bodies;
    all.insert(all.end(), tool.begin(), tool.end());
    GProp_GProps props;
    BRepGProp::SurfaceProperties(compoundOf(bodies), props);
    const double size = 2.0 * std::max(1.0, boundingDiagonal(all));
    std::vector<TopoDS_Face> grown;
    for (const TopoDS_Face& f : tool) {
        auto g = grownToolFace(f, size, props.CentreOfMass());
        if (!g) return R::failure(g.error().code, g.error().message);
        grown.push_back(g.value());
    }
    return grown;
}

Result<TrimSide> trimOneSide(const std::vector<TopoDS_Shape>& bodiesIn, const std::vector<TopoDS_Face>& toolIn, SurfaceSide keep, double tol, bool extend) {
    const std::vector<TopoDS_Shape>& bodies = bodiesIn;
    auto grownTool = toolFor(bodies, toolIn, extend);
    if (!grownTool) return grownTool.error();
    const std::vector<TopoDS_Face>& tool = grownTool.value();
    auto run = runSplitter(bodies, tool, "trim");
    if (!run) return run.error();
    const std::vector<TopoDS_Face> pieces = uniqueFacesOf(run.value().shape);
    ShapeMap resMap;
    TopExp::MapShapes(run.value().shape, TopAbs_FACE, resMap);
    std::size_t original = 0;
    TrimSide side;
    for (const auto& b : bodies)
        for (const TopoDS_Face& f : uniqueFacesOf(b)) {
            ++original;
            if (!resMap.Contains(f)) side.touched = true;
        }
    if (pieces.size() != original) side.touched = true;
    if (!side.touched) {
        // The tool misses the bodies: they stay as they are.
        side.kept = bodies;
        side.history = newHistory();
        return side;
    }
    std::vector<TopoDS_Face> kept;
    for (const TopoDS_Face& f : pieces) {
        if (keep != SurfaceSide::All) {
            const double s = pieceSide(f, tool, tol);
            if (s == 0.0) return Error{ErrorCode::OperationFailed, "trim: a part of the surface lies on the tool, its side is undefined"};
            if ((s > 0.0) != (keep == SurfaceSide::Positive)) continue;
        }
        kept.push_back(f);
    }
    if (kept.empty()) return Error{ErrorCode::OperationFailed, "trim: nothing is left of the surface, every part is on the removed side"};
    side.kept = groupFacesIntoBodies(kept);
    side.history = normalizeHistory(compoundOf(bodies), compoundOf(side.kept), run.value().raw);
    return side;
}

}  // namespace

// ---------------------------------------------------------------- trim

Result<FeatureResult> trimSurface(const TopoDS_Shape& target, const TrimParams& p) {
    if (p.faces.empty()) return Error{ErrorCode::InvalidInput, "trim needs the faces of the surface to trim: choose them in 'faces'"};
    if (p.tools.empty()) return Error{ErrorCode::InvalidInput, "trim needs a tool: a surface, a plane or a sketch"};
    try {
        auto a = surfaceBodiesHolding(target, p.faces);
        if (!a) return a.error();
        const std::vector<TopoDS_Shape> bodiesA = a.value();
        std::vector<TopoDS_Shape> bodiesB;
        std::vector<TopoDS_Face> toolFaces = p.tools;
        if (p.mutual) {
            auto b = surfaceBodiesHolding(target, p.tools);
            if (!b) return b.error();
            bodiesB = b.value();
            for (const auto& x : bodiesB)
                if (indexIn(bodiesA, x)) return Error{ErrorCode::InvalidInput, "mutual trim needs two different surface bodies"};
            toolFaces = uniqueFacesOf(compoundOf(bodiesB));
        } else {
            for (const auto& t : p.tools)
                for (const auto& body : bodiesA)
                    if (containsSubShape(body, t)) return Error{ErrorCode::InvalidInput, "a surface cannot be trimmed by one of its own faces"};
        }
        std::vector<TopoDS_Shape> all = bodiesA;
        all.insert(all.end(), bodiesB.begin(), bodiesB.end());
        const double tol = toleranceFor(all);
        auto sideA = trimOneSide(bodiesA, toolFaces, p.keep, tol, p.extend);
        if (!sideA) return sideA.error();
        std::vector<TopoDS_Shape> added = sideA.value().kept;
        History history = copyHistory(sideA.value().history);
        bool touched = sideA.value().touched;
        if (p.mutual) {
            auto sideB = trimOneSide(bodiesB, uniqueFacesOf(compoundOf(bodiesA)), p.keepTool, tol, p.extend);
            if (!sideB) return sideB.error();
            added.insert(added.end(), sideB.value().kept.begin(), sideB.value().kept.end());
            mergeInto(history, sideB.value().history);
            touched = touched || sideB.value().touched;
        }
        if (!touched) return Error{ErrorCode::OperationFailed, "trim: the tool does not cross the surface, they do not intersect"};
        for (const auto& b : added)
            if (!isValidShape(b)) return Error{ErrorCode::OperationFailed, "trim built an invalid surface"};
        return partResult(target, all, added, history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("trim", e.what())};
    }
}

// ---------------------------------------------------------------- cut with a surface

Result<FeatureResult> cutWithSurface(const TopoDS_Shape& target, const CutParams& p) {
    const PartBodies pb = partBodiesOf(target);
    if (pb.solids.empty()) return Error{ErrorCode::InvalidInput, "cut with a surface needs a solid body"};
    if (p.tools.empty()) return Error{ErrorCode::InvalidInput, "cut with a surface needs the surface: choose its faces in 'tools'"};
    try {
        std::vector<TopoDS_Shape> selected;
        if (p.bodies.empty()) {
            selected = pb.solids;
        } else {
            for (const auto& b : p.bodies) {
                if (!indexIn(pb.solids, b)) return Error{ErrorCode::InvalidInput, "a chosen body is not a solid of the part"};
                if (!indexIn(selected, b)) selected.push_back(b);
            }
        }
        // The tool: the surface bodies of the faces, and the faces of the part that are no surface body.
        std::vector<TopoDS_Shape> toolBodies;
        std::vector<TopoDS_Face> tool;
        for (const auto& f : p.tools) {
            bool inSolid = false;
            for (const auto& s : selected) inSolid = inSolid || containsSubShape(s, f);
            if (inSolid) return Error{ErrorCode::InvalidInput, "a face of a body being cut cannot be its own tool"};
            bool found = false;
            for (const auto& s : pb.surfaces)
                if (containsSubShape(s, f)) {
                    found = true;
                    if (!indexIn(toolBodies, s)) toolBodies.push_back(s);
                    break;
                }
            if (!found) tool.push_back(f);
        }
        for (const auto& b : toolBodies)
            for (const TopoDS_Face& f : uniqueFacesOf(b)) tool.push_back(f);
        std::vector<TopoDS_Shape> extent = selected;
        extent.insert(extent.end(), tool.begin(), tool.end());
        const double tol = toleranceFor(extent);
        if (p.extend) {
            const double size = 2.0 * std::max(1.0, boundingDiagonal(extent));
            const gp_Pnt centre = volumeCentre(compoundOf(selected));
            for (TopoDS_Face& f : tool) {
                auto g = grownToolFace(f, size, centre);
                if (!g) return g.error();
                f = g.value();
            }
        }
        auto run = runSplitter(selected, tool, "cut with a surface");
        if (!run) return run.error();
        std::vector<TopoDS_Shape> divided, kept;
        for (const auto& solid : selected) {
            const std::vector<TopoDS_Shape> pieces = solidPiecesOf(solid, run.value().raw, run.value().shape);
            if (pieces.size() == 1 && pieces.front().IsSame(solid)) continue;  // the tool misses this solid
            if (pieces.size() < 2)
                return Error{ErrorCode::OperationFailed, "the surface does not divide the body: it does not cut it through, extend the surface"};
            divided.push_back(solid);
            std::size_t before = kept.size();
            for (const auto& piece : pieces) {
                const double s = pieceSide(piece, tool, tol);
                if (s == 0.0) return Error{ErrorCode::OperationFailed, "a part of the body lies on the surface, its side is undefined"};
                // The material on the side of the normal goes; the flag keeps that side instead.
                if ((s > 0.0) == p.flip) kept.push_back(piece);
            }
            if (kept.size() == before) return Error{ErrorCode::OperationFailed, "the cut removes the whole body"};
        }
        if (divided.empty())
            return Error{ErrorCode::OperationFailed, "the surface does not divide the body: it misses the body, extend the surface"};
        for (const auto& s : kept) {
            if (!isValidShape(s)) return Error{ErrorCode::OperationFailed, "the cut built an invalid solid"};
            if (!(volumeOf(s) > 0.0)) return Error{ErrorCode::OperationFailed, "the cut built a body without volume"};
        }
        std::vector<TopoDS_Shape> removed = divided;
        if (!p.keepSurface) removed.insert(removed.end(), toolBodies.begin(), toolBodies.end());
        History history = normalizeHistory(compoundOf(divided), compoundOf(kept), run.value().raw);
        FeatureResult out = assembleParts(target, removed, kept, history);
        addToolRoles(out, tool, run.value().raw, out.shape, "Cut");
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("cut with a surface", e.what())};
    }
}

// ---------------------------------------------------------------- replace face

namespace {

struct ToolHit {
    double t = 0.0;   // along the direction of the line from the start point
    gp_Dir normal;    // normal of the tool face (with the orientation of the face) at the hit
    TopoDS_Face tool;
};

// The nearest intersection of the line with the tool faces that lies on a face (inside its outline).
std::optional<ToolHit> nearestToolHit(const gp_Pnt& p, const gp_Dir& dir, const std::vector<TopoDS_Face>& tool) {
    std::optional<ToolHit> best;
    opencascade::handle<Geom_Line> line = new Geom_Line(p, dir);
    for (const TopoDS_Face& f : tool) {
        const opencascade::handle<Geom_Surface> surf = BRep_Tool::Surface(f);
        if (surf.IsNull()) continue;
        GeomAPI_IntCS ics(line, surf);
        if (!ics.IsDone()) continue;
        for (int i = 1; i <= ics.NbPoints(); ++i) {
            double u, v, w;
            ics.Parameters(i, u, v, w);
            BRepClass_FaceClassifier fc(f, gp_Pnt2d(u, v), 1e-7);
            if (fc.State() != TopAbs_IN && fc.State() != TopAbs_ON) continue;
            GeomLProp_SLProps props(surf, u, v, 1, 1e-9);
            if (!props.IsNormalDefined()) continue;
            gp_Dir n = props.Normal();
            if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
            if (!best || std::abs(w) < std::abs(best->t)) best = ToolHit{w, n, f};
        }
    }
    return best;
}

struct FaceGroup {
    TopoDS_Shape solid;
    std::vector<TopoDS_Face> faces;
    std::vector<bool> grows;  // the surface lies beyond the face (material is added up to it)
    double vote = 0.0;        // > 0: the kept side is the side of the normal of the tool
};

}  // namespace

Result<FeatureResult> replaceFace(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, const std::vector<TopoDS_Face>& tools,
                                  bool keepSurface, FaceReport* report) {
    if (faces.empty()) return Error{ErrorCode::InvalidInput, "replace face needs the faces to replace: choose them in 'faces'"};
    if (tools.empty()) return Error{ErrorCode::InvalidInput, "replace face needs the surface: choose its faces in 'tools'"};
    const PartBodies pb = partBodiesOf(target);
    try {
        std::vector<FaceGroup> groups;
        for (const TopoDS_Face& f : faces) {
            const TopoDS_Shape* owner = nullptr;
            for (const auto& s : pb.solids)
                if (containsSubShape(s, f)) {
                    owner = &s;
                    break;
                }
            if (!owner) return Error{ErrorCode::InvalidInput, "a chosen face belongs to a surface body, not to a solid"};
            auto it = std::find_if(groups.begin(), groups.end(), [&](const FaceGroup& g) { return g.solid.IsSame(*owner); });
            if (it == groups.end()) {
                groups.push_back(FaceGroup{*owner, {}, {}, 0.0});
                it = groups.end() - 1;
            }
            if (std::none_of(it->faces.begin(), it->faces.end(), [&](const TopoDS_Face& x) { return x.IsSame(f); })) {
                it->faces.push_back(f);
                it->grows.push_back(false);
            }
        }
        auto held = surfaceBodiesHolding(target, tools);
        if (!held) return held.error();
        const std::vector<TopoDS_Shape> toolBodies = held.value();
        const std::vector<TopoDS_Face> tool0 = uniqueFacesOf(compoundOf(toolBodies));
        std::vector<TopoDS_Shape> extent = toolBodies;
        for (const auto& g : groups) extent.push_back(g.solid);
        const double tol = toleranceFor(extent);

        // The surface must overlap every face: some point of the face has the surface on the line along its normal.
        std::vector<TopoDS_Face> uncovered;
        for (FaceGroup& g : groups)
            for (std::size_t k = 0; k < g.faces.size(); ++k) {
                bool covered = false;
                for (const gp_Pnt& pt : pointsInsideFace(g.faces[k], 64)) {
                    const auto n = outwardNormal(g.faces[k], pt);
                    if (!n) continue;
                    const auto hit = nearestToolHit(pt, *n, tool0);
                    if (!hit) continue;
                    covered = true;
                    // The kept side is the one the inside of the body (against the normal of the face) is on.
                    g.vote += -gp_Vec(*n).Dot(gp_Vec(hit->normal));
                    if (hit->t > 1e3 * tol) g.grows[k] = true;
                }
                if (!covered) uncovered.push_back(g.faces[k]);
            }
        if (!uncovered.empty()) {
            if (report) report->faces = uncovered;
            return Error{ErrorCode::InvalidInput, "replace face: the surface does not overlap the faces"};
        }

        std::vector<TopoDS_Shape> removed, kept;
        History history = newHistory();
        std::vector<TopoDS_Face> allUsedTools;
        for (FaceGroup& g : groups) {
            if (std::abs(g.vote) < 1e-6) {
                if (report) report->faces = g.faces;
                return Error{ErrorCode::InvalidInput, "replace face: the surface is perpendicular to the faces, the side to keep is undefined"};
            }
            const double keepSign = g.vote > 0.0 ? 1.0 : -1.0;
            const double size = 2.0 * std::max(1.0, boundingDiagonal(extent));
            const gp_Pnt centre = volumeCentre(g.solid);
            std::vector<TopoDS_Face> grown;
            for (const TopoDS_Face& t : tool0) {
                auto ext = grownToolFace(t, size, centre);
                grown.push_back(ext ? ext.value() : t);
            }
            // The material up to a surface that lies above a planar face: the face swept along its normal.
            TopoDS_Shape body = g.solid;
            History step = newHistory();
            std::vector<TopoDS_Shape> prisms;
            for (std::size_t k = 0; k < g.faces.size(); ++k) {
                if (!g.grows[k]) continue;
                BRepAdaptor_Surface a(g.faces[k]);
                if (a.GetType() != GeomAbs_Plane) {
                    if (report) report->faces = {g.faces[k]};
                    return Error{ErrorCode::Unsupported, "replace face: a surface above a face adds material only over a planar face"};
                }
                const auto pt = pointInsideFace(g.faces[k]);
                const auto n = pt ? outwardNormal(g.faces[k], *pt) : std::nullopt;
                if (!n) return Error{ErrorCode::OperationFailed, "replace face: the normal of the face is undefined"};
                prisms.push_back(BRepPrimAPI_MakePrism(g.faces[k], gp_Vec(*n) * size).Shape());
            }
            if (!prisms.empty()) {
                auto fused = booleanWithHistory(kernel::BooleanType::Fuse, {g.solid}, prisms, true, true);
                if (!fused) return fused.error();
                const std::vector<TopoDS_Shape> solids = solidsOf(fused.value().shape);
                if (solids.size() != 1) return Error{ErrorCode::OperationFailed, "replace face: the material up to the surface does not join the body"};
                body = solids.front();
                step = copyHistory(fused.value().history);
            }
            auto run = runSplitter({body}, grown, "replace face");
            if (!run) return run.error();
            const std::vector<TopoDS_Shape> pieces = solidPiecesOf(body, run.value().raw, run.value().shape);
            if (pieces.size() < 2) {
                if (report) report->faces = g.faces;
                return Error{ErrorCode::OperationFailed, "replace face: the surface does not divide the body, it does not reach through it"};
            }
            std::vector<TopoDS_Shape> own;
            for (const auto& piece : pieces) {
                const double s = pieceSide(piece, grown, tol);
                if (s == 0.0) return Error{ErrorCode::OperationFailed, "replace face: a part of the body lies on the surface, its side is undefined"};
                if ((s > 0.0) == (keepSign > 0.0)) own.push_back(piece);
            }
            if (own.empty()) return Error{ErrorCode::OperationFailed, "replace face: nothing is left of the body on the kept side of the surface"};
            for (const auto& s : own) {
                if (!isValidShape(s)) return Error{ErrorCode::OperationFailed, "replace face built an invalid solid"};
                if (!(volumeOf(s) > 0.0)) return Error{ErrorCode::OperationFailed, "replace face built a body without volume"};
            }
            History split = normalizeHistory(body, compoundOf(own), run.value().raw);
            mergeInto(step, split);
            // The new face of the surface continues the replaced face and the surface it comes from.
            ShapeMap resFaces;
            TopExp::MapShapes(compoundOf(own), TopAbs_FACE, resFaces);
            for (std::size_t i = 0; i < tool0.size(); ++i) {
                std::vector<TopoDS_Shape> images;
                for (const ShapeList* list : {&run.value().raw->Modified(grown[i]), &run.value().raw->Generated(grown[i])})
                    for (const TopoDS_Shape& f : *list)
                        if (f.ShapeType() == TopAbs_FACE && resFaces.Contains(f)) images.push_back(f);
                for (const auto& img : images) {
                    step->AddGenerated(tool0[i], img);
                    for (const auto& f : g.faces) step->AddGenerated(f, img);
                }
            }
            mergeInto(history, step);
            removed.push_back(g.solid);
            kept.insert(kept.end(), own.begin(), own.end());
        }
        if (!keepSurface) removed.insert(removed.end(), toolBodies.begin(), toolBodies.end());
        return assembleParts(target, removed, kept, history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("replace face", e.what())};
    }
}

}  // namespace bendcore::modeling
