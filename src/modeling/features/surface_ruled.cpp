// Surface modelling, part 2 (B4b): the ruled surface on edges and the deletion of faces with a patch
// (docs/modeling/SURFACES.md).

#include "surface_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepFill.hxx>
#include <BRepGProp.hxx>
#include <BRepLib_FindSurface.hxx>
#include <BRepOffsetAPI_MakeFilling.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <Geom_Plane.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <Standard_Failure.hxx>
#include <TColStd_HArray1OfReal.hxx>
#include <TColgp_HArray1OfPnt.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace detail;

// ---------------------------------------------------------------- ruled surface

namespace {

struct EdgeFrame {
    TopoDS_Face face;
    double sign = 1.0;  // the direction of the edge in the face against the direction of its curve
};

// The ruling direction at the parameter t of the edge.
std::optional<gp_Vec> rulingAt(const BRepAdaptor_Curve& c, const EdgeFrame& frame, double t, const RuledParams& p) {
    gp_Pnt pt;
    gp_Vec d1;
    c.D1(t, pt, d1);
    if (d1.Magnitude() < 1e-12) return std::nullopt;
    const gp_Vec tau = d1.Normalized() * frame.sign;
    const auto n = outwardNormal(frame.face, pt);
    if (!n) return std::nullopt;
    // The face lies to the left of the edge as the face runs round it: away from the face is tau x n.
    gp_Vec w = tau.Crossed(gp_Vec(*n));
    if (w.Magnitude() < 1e-12) return std::nullopt;
    w.Normalize();
    const double a = p.type == RuledType::Tangent ? 0.0 : p.type == RuledType::Normal ? M_PI / 2 : p.angle;
    gp_Vec d = w * std::cos(a) + gp_Vec(*n) * std::sin(a);
    if (p.flip) d.Reverse();
    return d;
}

}  // namespace

Result<FeatureResult> ruledSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges, const RuledParams& p) {
    if (edges.empty()) return Error{ErrorCode::InvalidInput, "ruled surface needs at least one edge"};
    if (!(std::isfinite(p.length) && p.length > 0.0)) return Error{ErrorCode::InvalidInput, "ruled surface length must be > 0"};
    if (!std::isfinite(p.angle)) return Error{ErrorCode::InvalidInput, "ruled surface angle must be a finite number"};
    try {
        TopTools_IndexedDataMapOfShapeListOfShape ancestors;
        TopExp::MapShapesAndAncestors(target, TopAbs_EDGE, TopAbs_FACE, ancestors);
        History history = newHistory();
        std::vector<std::pair<TopoDS_Edge, TopoDS_Face>> strips;
        for (const TopoDS_Edge& e : edges) {
            EdgeFrame frame;
            for (const auto& s : p.supports)
                if (containsSubShape(s, e)) {
                    frame.face = s;
                    break;
                }
            if (frame.face.IsNull()) {
                if (!ancestors.Contains(e)) return Error{ErrorCode::InvalidInput, "ruled surface: an edge belongs to no face, so it has no normal"};
                std::vector<TopoDS_Shape> owners;
                for (const TopoDS_Shape& f : ancestors.FindFromKey(e))
                    if (!indexIn(owners, f)) owners.push_back(f);
                if (owners.size() != 1)
                    return Error{ErrorCode::InvalidInput, "ruled surface: an edge is shared by two faces, choose the face it follows in 'supports'"};
                frame.face = TopoDS::Face(owners.front());
            }
            int seen = 0;
            for (TopExp_Explorer ex(frame.face, TopAbs_EDGE); ex.More(); ex.Next())
                if (ex.Current().IsSame(e)) {
                    ++seen;
                    frame.sign = ex.Current().Orientation() == TopAbs_REVERSED ? -1.0 : 1.0;
                }
            if (seen != 1) return Error{ErrorCode::Unsupported, "ruled surface: an edge that the face meets twice (a seam) is not supported"};
            BRepAdaptor_Curve c(e);
            const double t0 = c.FirstParameter(), t1 = c.LastParameter();
            constexpr int kSamples = 128;
            std::vector<gp_Vec> dirs;
            bool constant = true;
            for (int i = 0; i <= kSamples; ++i) {
                const auto d = rulingAt(c, frame, t0 + (t1 - t0) * i / kSamples, p);
                if (!d) return Error{ErrorCode::OperationFailed, "ruled surface: the direction of the rulings is undefined on the edge"};
                if (!dirs.empty() && (*d - dirs.front()).Magnitude() > 1e-9) constant = false;
                dirs.push_back(*d);
            }
            // A copy of the edge, so that the part keeps its edges untouched.
            const TopoDS_Edge base = TopoDS::Edge(BRepBuilderAPI_Copy(e).Shape());
            TopoDS_Face strip;
            if (constant) {
                strip = TopoDS::Face(BRepPrimAPI_MakePrism(base, dirs.front() * p.length).Shape());
            } else {
                opencascade::handle<TColgp_HArray1OfPnt> pts = new TColgp_HArray1OfPnt(1, kSamples + 1);
                opencascade::handle<TColStd_HArray1OfReal> par = new TColStd_HArray1OfReal(1, kSamples + 1);
                for (int i = 0; i <= kSamples; ++i) {
                    const double t = t0 + (t1 - t0) * i / kSamples;
                    pts->SetValue(i + 1, c.Value(t).Translated(dirs[static_cast<std::size_t>(i)] * p.length));
                    par->SetValue(i + 1, t);
                }
                GeomAPI_Interpolate interp(pts, par, false, 1e-9);
                interp.Perform();
                if (!interp.IsDone()) return Error{ErrorCode::OperationFailed, "ruled surface: the far edge of the strip cannot be built"};
                const TopoDS_Edge far = BRepBuilderAPI_MakeEdge(interp.Curve(), t0, t1);
                strip = BRepFill::Face(base, far);
            }
            if (strip.IsNull()) return Error{ErrorCode::OperationFailed, "ruled surface: cannot build the strip"};
            strips.emplace_back(e, strip);
        }
        std::vector<TopoDS_Shape> parts;
        for (const auto& s : strips) parts.push_back(s.second);
        const double diag = std::max(1.0, boundingDiagonal(parts) + p.length);
        BRepBuilderAPI_Sewing sew(1e-6 * diag);
        for (const auto& s : strips) sew.Add(s.second);
        sew.Perform();
        const TopoDS_Shape sewn = sew.SewedShape();
        auto bodies = checkedBodies(sewn, "ruled surface");
        if (!bodies) return bodies.error();
        ShapeMap resMap;
        TopExp::MapShapes(sewn, resMap);
        FeatureResult out = partResult(target, {}, bodies.value(), history);
        for (std::size_t i = 0; i < strips.size(); ++i) {
            TopoDS_Shape img = strips[i].second;
            if (sew.IsModified(img)) img = sew.Modified(img);
            if (!resMap.Contains(img)) continue;
            out.history->AddGenerated(strips[i].first, img);
            out.roles.emplace_back(img, "Strip" + std::to_string(i + 1));
        }
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("ruled surface", e.what())};
    }
}

// ---------------------------------------------------------------- delete face

namespace {

// The face that closes the hole bounded by `wire`: a plane for a planar loop with G0, else a fill.
Result<TopoDS_Face> patchOf(const TopoDS_Wire& wire, const std::vector<TopoDS_Face>& around, BoundaryContinuity continuity) {
    const double scale = std::max(1.0, boundingDiagonal({wire}));
    if (continuity == BoundaryContinuity::G0) {
        BRepLib_FindSurface fs(wire, 1e-6 * scale, true);
        if (fs.Found()) {
            const opencascade::handle<Geom_Plane> plane = opencascade::handle<Geom_Plane>::DownCast(fs.Surface());
            if (!plane.IsNull()) {
                const TopoDS_Wire copy = TopoDS::Wire(BRepBuilderAPI_Copy(wire).Shape());
                BRepBuilderAPI_MakeFace mf(plane->Pln(), copy, true);
                if (mf.IsDone()) return mf.Face();
            }
        }
    }
    // A fill (BRepOffsetAPI_MakeFilling) on the edges of the loop, each following the face it borders; the order of
    // curvature is passed as GeomAbs_C1 (see boundary.cpp).
    BRepOffsetAPI_MakeFilling fill(3, 15, 3, false, 1e-5, std::max(1e-5, 1e-6 * scale), 1e-3, 0.01 / scale, 8, 9);
    for (TopExp_Explorer ex(wire, TopAbs_EDGE); ex.More(); ex.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(ex.Current());
        if (continuity == BoundaryContinuity::G0) {
            fill.Add(edge, GeomAbs_C0, true);
            continue;
        }
        TopoDS_Face support;
        for (const auto& f : around)
            if (containsSubShape(f, edge)) {
                support = f;
                break;
            }
        if (support.IsNull()) return Error{ErrorCode::InvalidInput, "delete face: an edge of the hole has no face to follow for the continuity"};
        fill.Add(edge, support, continuity == BoundaryContinuity::G1 ? GeomAbs_G1 : GeomAbs_C1, true);
    }
    fill.Build();
    if (!fill.IsDone() || fill.Shape().IsNull()) return Error{ErrorCode::OperationFailed, "delete face: BRepOffsetAPI_MakeFilling could not patch the hole"};
    const std::vector<TopoDS_Face> made = uniqueFacesOf(fill.Shape());
    if (made.size() != 1) return Error{ErrorCode::OperationFailed, "delete face: the patch is not one face"};
    return made.front();
}

}  // namespace

Result<FeatureResult> deleteFace(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, PatchMode mode,
                                 BoundaryContinuity continuity) {
    if (faces.empty()) return Error{ErrorCode::InvalidInput, "delete face needs at least one face"};
    try {
        const PartBodies pb = partBodiesOf(target);
        std::vector<TopoDS_Shape> bodies = pb.solids;
        bodies.insert(bodies.end(), pb.surfaces.begin(), pb.surfaces.end());
        struct Job {
            TopoDS_Shape body;
            std::vector<TopoDS_Face> deleted;
        };
        std::vector<Job> jobs;
        for (const auto& f : faces) {
            const TopoDS_Shape* owner = nullptr;
            for (const auto& b : bodies)
                if (containsSubShape(b, f)) {
                    owner = &b;
                    break;
                }
            if (!owner) return Error{ErrorCode::InvalidInput, "delete face: a chosen face belongs to no body of the part"};
            auto it = std::find_if(jobs.begin(), jobs.end(), [&](const Job& j) { return j.body.IsSame(*owner); });
            if (it == jobs.end()) {
                jobs.push_back(Job{*owner, {}});
                it = jobs.end() - 1;
            }
            if (std::none_of(it->deleted.begin(), it->deleted.end(), [&](const TopoDS_Face& x) { return x.IsSame(f); })) it->deleted.push_back(f);
        }
        std::vector<TopoDS_Shape> removed, added;
        History history = newHistory();
        for (const Job& job : jobs) {
            const bool wasSolid = job.body.ShapeType() == TopAbs_SOLID;
            std::vector<TopoDS_Face> remain;
            for (const TopoDS_Face& f : uniqueFacesOf(job.body))
                if (std::none_of(job.deleted.begin(), job.deleted.end(), [&](const TopoDS_Face& d) { return d.IsSame(f); })) remain.push_back(f);
            if (remain.empty()) return Error{ErrorCode::InvalidInput, "delete face: every face of the body is chosen"};
            removed.push_back(job.body);
            History raw = newHistory();
            std::vector<TopoDS_Shape> result;
            if (mode == PatchMode::Open) {
                result = groupFacesIntoBodies(remain);
            } else {
                // The hole: the edges that are free after the deletion and were not free before.
                ShapeMap before;
                for (const auto& e : freeEdgesOf(job.body)) before.Add(e);
                const TopoDS_Shape rest = compoundOf(std::vector<TopoDS_Shape>(remain.begin(), remain.end()));
                std::vector<TopoDS_Shape> holeEdges;
                for (const auto& e : freeEdgesOf(rest))
                    if (!before.Contains(e)) holeEdges.push_back(e);
                std::vector<TopoDS_Face> patches;
                std::vector<std::vector<TopoDS_Shape>> patchEdges;
                if (!holeEdges.empty()) {
                    const double scale = std::max(1.0, boundingDiagonal({job.body}));
                    opencascade::handle<TopTools_HSequenceOfShape> in = new TopTools_HSequenceOfShape, out;
                    for (const auto& e : holeEdges) in->Append(e);
                    ShapeAnalysis_FreeBounds::ConnectEdgesToWires(in, 1e-6 * scale, true, out);
                    for (int i = 1; i <= out->Length(); ++i) {
                        const TopoDS_Wire w = TopoDS::Wire(out->Value(i));
                        if (!BRep_Tool::IsClosed(w)) return Error{ErrorCode::OperationFailed, "delete face: the boundary of the hole is not closed, it cannot be patched"};
                        auto patch = patchOf(w, remain, continuity);
                        if (!patch) return patch.error();
                        patches.push_back(patch.value());
                        std::vector<TopoDS_Shape> es;
                        for (TopExp_Explorer ex(w, TopAbs_EDGE); ex.More(); ex.Next()) es.push_back(ex.Current());
                        patchEdges.push_back(std::move(es));
                    }
                }
                const double scale = std::max(1.0, boundingDiagonal({job.body}));
                BRepBuilderAPI_Sewing sew(1e-6 * scale);
                for (const auto& f : remain) sew.Add(f);
                for (const auto& f : patches) sew.Add(f);
                sew.Perform();
                const TopoDS_Shape sewn = sew.SewedShape();
                if (sewn.IsNull()) return Error{ErrorCode::OperationFailed, "sewing gave no shape"};
                for (const auto& f : remain)
                    if (sew.IsModified(f)) raw->AddModified(f, sew.Modified(f));
                for (std::size_t k = 0; k < patches.size(); ++k) {
                    const TopoDS_Shape img = sew.IsModified(patches[k]) ? sew.Modified(patches[k]) : TopoDS_Shape(patches[k]);
                    for (const auto& d : job.deleted)
                        for (const auto& e : patchEdges[k])
                            if (containsSubShape(d, e)) {
                                raw->AddGenerated(d, img);
                                break;
                            }
                }
                result = groupFacesIntoBodies(uniqueFacesOf(sewn));
                if (wasSolid)
                    for (auto& b : result) {
                        if (b.ShapeType() != TopAbs_SHELL || !freeEdgesOf(b).empty()) continue;
                        BRepBuilderAPI_MakeSolid ms(TopoDS::Shell(b));
                        if (!ms.IsDone()) return Error{ErrorCode::OperationFailed, "cannot make a solid from the shell"};
                        TopoDS_Solid solid = ms.Solid();
                        GProp_GProps props;
                        BRepGProp::VolumeProperties(solid, props);
                        if (props.Mass() < 0.0) solid.Reverse();
                        b = solid;
                    }
            }
            for (const auto& b : result)
                if (!isValidShape(b)) return Error{ErrorCode::OperationFailed, "delete face built an invalid shape"};
            mergeInto(history, normalizeHistory(job.body, compoundOf(result), raw));
            added.insert(added.end(), result.begin(), result.end());
        }
        return assembleParts(target, removed, added, history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("delete face", e.what())};
    }
}

}  // namespace bendcore::modeling
