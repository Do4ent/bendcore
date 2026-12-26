// Surface modelling, the operations on existing surface bodies: extension, knit and thicken
// (docs/modeling/SURFACES.md).

#include "surface_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepFill.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <GeomConvert.hxx>
#include <GeomLib.hxx>
#include <Geom2d_Curve.hxx>
#include <Geom_BoundedSurface.hxx>
#include <Geom_BSplineSurface.hxx>
#include <Geom_ConicalSurface.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_Plane.hxx>
#include <Geom_RectangularTrimmedSurface.hxx>
#include <Geom_SphericalSurface.hxx>
#include <Geom_ToroidalSurface.hxx>
#include <Standard_Failure.hxx>
#include <TopAbs.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>

#include <cmath>

namespace bendcore::modeling {

using namespace detail;

namespace {

std::string numberText(double v) {
    std::ostringstream os;
    os << v;
    return os.str();
}

// The surface bodies of `target` that hold the faces; error for a face of a solid or unknown.
Result<std::vector<TopoDS_Shape>> bodiesHolding(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, const char* what) {
    using R = Result<std::vector<TopoDS_Shape>>;
    const PartBodies pb = partBodiesOf(target);
    std::vector<TopoDS_Shape> out;
    for (const auto& f : faces) {
        bool found = false;
        for (const auto& s : pb.surfaces) {
            ShapeMap m;
            TopExp::MapShapes(s, TopAbs_FACE, m);
            if (!m.Contains(f)) continue;
            found = true;
            if (!indexIn(out, s)) out.push_back(s);
            break;
        }
        if (!found) return R::failure(ErrorCode::InvalidInput, "a chosen face belongs to a solid, not to a surface body");
    }
    if (out.empty()) return R::failure(ErrorCode::InvalidInput, "choose the faces of surface bodies");
    return out;
}

TopoDS_Shape facesOf(const std::vector<TopoDS_Shape>& bodies) {
    std::vector<TopoDS_Shape> faces;
    for (const auto& b : bodies)
        for (TopExp_Explorer ex(b, TopAbs_FACE); ex.More(); ex.Next()) faces.push_back(ex.Current());
    return compoundOf(faces);
}


// Solid between a shell and its offset by `offset`: the two skins and ruled walls along their free edges (a
// closed shell gives a hollow solid). `images` receives (face of `shell`, face of the solid) pairs.
Result<TopoDS_Shape> thickenShell(const TopoDS_Shape& shell, double offset, History& history, const TopoDS_Shape& historySource) {
    BRepOffsetAPI_MakeOffsetShape mk;
    mk.PerformByJoin(shell, offset, 1e-6, BRepOffset_Skin, false, false, GeomAbs_Intersection);
    if (!mk.IsDone())
        return Error{ErrorCode::OperationFailed, "thicken: the offset of the surface failed (the thickness exceeds the radius of curvature, or the surface is self-intersecting)"};
    const TopoDS_Shape off = mk.Shape();
    const double diag = std::max(1.0, boundingDiagonal({shell, off}));
    const double tol = 1e-6 * diag;
    BRepBuilderAPI_Sewing sew(tol);
    for (TopExp_Explorer ex(shell, TopAbs_FACE); ex.More(); ex.Next()) sew.Add(ex.Current());
    for (TopExp_Explorer ex(off, TopAbs_FACE); ex.More(); ex.Next()) sew.Add(ex.Current());
    const std::vector<TopoDS_Edge> freeB = freeEdgesOf(shell);
    std::vector<TopoDS_Edge> freeO = freeEdgesOf(off);
    for (const auto& e1 : freeB) {
        BRepAdaptor_Curve c1(e1);
        const gp_Pnt m1 = c1.Value(0.5 * (c1.FirstParameter() + c1.LastParameter()));
        std::size_t best = freeO.size();
        double bd = 1e300;
        for (std::size_t k = 0; k < freeO.size(); ++k) {
            BRepAdaptor_Curve c2(freeO[k]);
            const double d = m1.Distance(c2.Value(0.5 * (c2.FirstParameter() + c2.LastParameter())));
            if (d < bd) { bd = d; best = k; }
        }
        if (best == freeO.size()) return Error{ErrorCode::OperationFailed, "thicken: a boundary edge of the surface has no offset edge"};
        TopoDS_Edge e2 = freeO[best];
        BRepAdaptor_Curve c2(e2);
        const gp_Pnt a1 = c1.Value(c1.FirstParameter());
        if (a1.Distance(c2.Value(c2.FirstParameter())) > a1.Distance(c2.Value(c2.LastParameter()))) e2.Reverse();
        TopoDS_Face wall = BRepFill::Face(e1, e2);
        sew.Add(wall);
    }
    sew.Perform();
    const TopoDS_Shape sewn = sew.SewedShape();
    std::vector<TopoDS_Shape> shells;
    for (TopExp_Explorer ex(sewn, TopAbs_SHELL); ex.More(); ex.Next()) shells.push_back(ex.Current());
    if (shells.empty()) return Error{ErrorCode::OperationFailed, "thicken: the skins and walls do not sew into a shell"};
    TopoDS_Solid solid;
    {
        BRepBuilderAPI_MakeSolid ms;
        std::sort(shells.begin(), shells.end(), [](const TopoDS_Shape& a, const TopoDS_Shape& b) { return std::abs(volumeOf(BRepBuilderAPI_MakeSolid(TopoDS::Shell(a)).Solid())) > std::abs(volumeOf(BRepBuilderAPI_MakeSolid(TopoDS::Shell(b)).Solid())); });
        ms.Add(TopoDS::Shell(shells.front()));
        for (std::size_t i = 1; i < shells.size(); ++i) ms.Add(TopoDS::Shell(shells[i].Reversed()));
        if (!ms.IsDone()) return Error{ErrorCode::OperationFailed, "thicken: cannot make a solid from the shells"};
        solid = ms.Solid();
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(solid, props);
    if (props.Mass() < 0.0) solid.Reverse();
    if (shells.size() > 1) {
        // A hollow solid: the inner shell must point inwards; flip it when the volume got larger instead of smaller.
        GProp_GProps outer;
        BRepGProp::VolumeProperties(BRepBuilderAPI_MakeSolid(TopoDS::Shell(shells.front())).Solid(), outer);
        GProp_GProps now;
        BRepGProp::VolumeProperties(solid, now);
        if (std::abs(now.Mass()) > std::abs(outer.Mass()) + tol) {
            BRepBuilderAPI_MakeSolid ms2;
            ms2.Add(TopoDS::Shell(shells.front()));
            for (std::size_t i = 1; i < shells.size(); ++i) ms2.Add(TopoDS::Shell(shells[i]));
            solid = ms2.Solid();
            BRepGProp::VolumeProperties(solid, props);
            if (props.Mass() < 0.0) solid.Reverse();
        }
    }
    ShapeMap resMap;
    TopExp::MapShapes(solid, resMap);
    for (TopExp_Explorer ex(historySource, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Shape& f = ex.Current();
        if (sew.IsModified(f)) {
            const TopoDS_Shape img = sew.Modified(f);
            if (!img.IsNull() && resMap.Contains(img)) history->AddModified(f, img);
        } else if (resMap.Contains(f)) {
            // unchanged
        }
        for (const TopoDS_Shape& m : mk.Modified(f)) {
            const TopoDS_Shape img = sew.IsModified(m) ? sew.Modified(m) : m;
            if (resMap.Contains(img)) history->AddGenerated(f, img);
        }
        for (const TopoDS_Shape& g : mk.Generated(f)) {
            const TopoDS_Shape img = sew.IsModified(g) ? sew.Modified(g) : g;
            if (resMap.Contains(img) && img.ShapeType() == TopAbs_FACE) history->AddGenerated(f, img);
        }
    }
    return TopoDS_Shape(solid);
}

}  // namespace

Result<TopoDS_Shape> thickenFacesToSolid(const std::vector<TopoDS_Face>& faces, double offset) {
    if (faces.empty()) return Error{ErrorCode::InvalidInput, "thicken: no faces"};
    if (!(std::isfinite(offset) && offset != 0.0)) return Error{ErrorCode::InvalidInput, "thicken: the thickness must be a non-zero number"};
    std::vector<TopoDS_Shape> list(faces.begin(), faces.end());
    const TopoDS_Shape all = compoundOf(list);
    History h = newHistory();
    try {
        return thickenShell(all, offset, h, all);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("thicken: ") + e.what()};
    }
}

// ---------------------------------------------------------------- knit

Result<FeatureResult> knitSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double tolerance, bool makeSolid,
                                  FeatureMode mode, KnitReport* report) {
    if (!(std::isfinite(tolerance) && tolerance > 0.0)) return Error{ErrorCode::InvalidInput, "knit tolerance must be > 0"};
    auto held = bodiesHolding(target, faces, "knit");
    if (!held) return held.error();
    try {
        const std::vector<TopoDS_Shape>& bodies = held.value();
        BRepBuilderAPI_Sewing sew(tolerance);
        for (TopExp_Explorer ex(facesOf(bodies), TopAbs_FACE); ex.More(); ex.Next()) sew.Add(ex.Current());
        sew.Perform();
        const TopoDS_Shape sewn = sew.SewedShape();
        if (sewn.IsNull()) return Error{ErrorCode::OperationFailed, "sewing gave no shape"};
        // Free edges of the result, traced back to the edges of the input.
        const std::vector<TopoDS_Edge> freeAfter = freeEdgesOf(sewn);
        ShapeMap freeMap;
        for (const auto& e : freeAfter) freeMap.Add(e);
        std::vector<TopoDS_Edge> freeOriginal;
        {
            ShapeMap seen;
            for (const auto& b : bodies)
                for (TopExp_Explorer ex(b, TopAbs_EDGE); ex.More(); ex.Next()) {
                    if (seen.Contains(ex.Current())) continue;
                    seen.Add(ex.Current());
                    TopoDS_Shape img = ex.Current();
                    if (sew.IsModifiedSubShape(img)) img = sew.ModifiedSubShape(img);
                    if (freeMap.Contains(img)) freeOriginal.push_back(TopoDS::Edge(ex.Current()));
                }
        }
        if (report) report->freeEdges = freeOriginal;
        History history = newHistory();
        ShapeMap resMap;
        TopExp::MapShapes(sewn, resMap);
        for (TopExp_Explorer ex(facesOf(bodies), TopAbs_FACE); ex.More(); ex.Next()) {
            const TopoDS_Shape& f = ex.Current();
            if (sew.IsModified(f)) {
                const TopoDS_Shape img = sew.Modified(f);
                if (!img.IsNull() && resMap.Contains(img)) history->AddModified(f, img);
            }
        }
        if (!makeSolid) {
            auto out = checkedBodies(sewn, "knit");
            if (!out) return out.error();
            FeatureResult r = partResult(target, bodies, out.value(), history);
            if (!freeOriginal.empty())
                r.warnings.push_back("the knitted surface has " + std::to_string(freeOriginal.size()) + " free edge(s)");
            return r;
        }
        if (!freeOriginal.empty())
            return Error{ErrorCode::OperationFailed, "the surfaces are not a closed set: " + std::to_string(freeOriginal.size()) + " free edge(s) after sewing with the tolerance " +
                                                         numberText(tolerance) + " mm"};
        std::vector<TopoDS_Shape> shells;
        for (TopExp_Explorer ex(sewn, TopAbs_SHELL); ex.More(); ex.Next()) shells.push_back(ex.Current());
        if (shells.empty()) return Error{ErrorCode::OperationFailed, "sewing gave no shell"};
        std::vector<TopoDS_Shape> solids;
        for (const auto& sh : shells) {
            BRepBuilderAPI_MakeSolid ms(TopoDS::Shell(sh));
            if (!ms.IsDone()) return Error{ErrorCode::OperationFailed, "cannot make a solid from the shell"};
            TopoDS_Solid solid = ms.Solid();
            GProp_GProps props;
            BRepGProp::VolumeProperties(solid, props);
            if (props.Mass() < 0.0) solid.Reverse();
            if (!isValidShape(solid)) return Error{ErrorCode::OperationFailed, "the solid made from the knitted shell is invalid"};
            if (!(std::abs(props.Mass()) > 1e-12)) return Error{ErrorCode::OperationFailed, "the knitted shell encloses no volume"};
            solids.push_back(solid);
        }
        // The solid joins the solids of the part by the mode; the surface bodies that were not knitted stay.
        const TopoDS_Shape solidTarget = solidsOnlyShape(target);
        const TopoDS_Shape tool = compoundOf(solids);
        auto res = applyTool(mode, solidTarget, solids.size() == 1 ? solids.front() : tool, history, {});
        if (!res) return res.error();
        std::vector<TopoDS_Shape> parts;
        for (TopoDS_Iterator it(res.value().shape); it.More(); it.Next()) parts.push_back(it.Value());
        if (res.value().shape.ShapeType() == TopAbs_SOLID) parts = {res.value().shape};
        for (const auto& s : partBodiesOf(target).surfaces)
            if (!indexIn(bodies, s)) parts.push_back(s);
        res.value().shape = compoundOf(parts);
        return res;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("knit", e.what())};
    }
}

// ---------------------------------------------------------------- thicken

Result<FeatureResult> thickenSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double thickness, ThickenSide side,
                                     FeatureMode mode) {
    if (!(std::isfinite(thickness) && thickness > 0.0)) return Error{ErrorCode::InvalidInput, "thickness must be > 0"};
    auto held = bodiesHolding(target, faces, "thicken");
    if (!held) return held.error();
    try {
        const std::vector<TopoDS_Shape>& bodies = held.value();
        std::vector<TopoDS_Shape> solids;
        History history = newHistory();
        for (const auto& body : bodies) {
            TopoDS_Shape shell = body;
            if (body.ShapeType() == TopAbs_FACE) {
                TopoDS_Shell sh;
                BRep_Builder bb;
                bb.MakeShell(sh);
                bb.Add(sh, body);
                shell = sh;
            }
            TopoDS_Shape base = shell;
            double offset = thickness;
            if (side == ThickenSide::Inside) offset = -thickness;
            if (side == ThickenSide::Both) {
                BRepOffsetAPI_MakeOffsetShape back;
                back.PerformByJoin(shell, -thickness, 1e-6, BRepOffset_Skin, false, false, GeomAbs_Intersection);
                if (!back.IsDone()) return Error{ErrorCode::OperationFailed, "thicken: the offset of the surface to the other side failed"};
                base = back.Shape();
                offset = 2.0 * thickness;
            }
            auto made = thickenShell(base, offset, history, side == ThickenSide::Both ? TopoDS_Shape() : shell);
            if (!made) return made.error();
            TopoDS_Shape result = made.value();
            if (!isValidShape(result)) return Error{ErrorCode::OperationFailed, "thicken: the solid is invalid"};
            if (!(volumeOf(result) > 0.0)) return Error{ErrorCode::OperationFailed, "thicken: the solid has no volume"};
            solids.push_back(result);
        }
        const TopoDS_Shape solidTarget = solidsOnlyShape(target);
        std::vector<TopoDS_Shape> parts;
        FeatureResult out;
        bool first = true;
        TopoDS_Shape current = solidTarget;
        for (const auto& s : solids) {
            auto res = applyTool(first ? mode : (mode == FeatureMode::Cut ? FeatureMode::Cut : FeatureMode::NewBody), current, s, history, {});
            if (!res) return res.error();
            history = res.value().history;
            current = res.value().shape;
            out = std::move(res).value();
            first = false;
        }
        for (TopoDS_Iterator it(current); it.More(); it.Next()) parts.push_back(it.Value());
        if (current.ShapeType() == TopAbs_SOLID) parts = {current};
        for (const auto& s : partBodiesOf(target).surfaces)
            if (!indexIn(bodies, s)) parts.push_back(s);
        out.shape = compoundOf(parts);
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("thicken", e.what())};
    }
}

// ---------------------------------------------------------------- extend

namespace {

struct EdgeSide {
    bool inU = true;    // the edge is an iso-line u = const
    bool atMin = true;  // at the minimum of the parameter range
};

}  // namespace

Result<FeatureResult> extendSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges, double distance, ExtendMode mode) {
    if (edges.empty()) return Error{ErrorCode::InvalidInput, "extend needs at least one edge"};
    if (!(std::isfinite(distance) && distance > 0.0)) return Error{ErrorCode::InvalidInput, "extension distance must be > 0"};
    try {
        const PartBodies pb = partBodiesOf(target);
        struct Job { TopoDS_Face face; TopoDS_Shape body; std::vector<std::pair<TopoDS_Edge, EdgeSide>> sides; };
        std::vector<Job> jobs;
        for (const auto& e : edges) {
            bool found = false;
            for (const auto& body : pb.surfaces) {
                TopTools_IndexedDataMapOfShapeListOfShape anc;
                TopExp::MapShapesAndAncestors(body, TopAbs_EDGE, TopAbs_FACE, anc);
                const int at = anc.FindIndex(e);
                if (at == 0) continue;
                found = true;
                if (anc.FindFromIndex(at).Extent() != 1)
                    return Error{ErrorCode::InvalidInput, "extend: the edge is shared by two faces: choose a free boundary edge of a surface"};
                const TopoDS_Face f = TopoDS::Face(anc.FindFromIndex(at).First());
                auto it = std::find_if(jobs.begin(), jobs.end(), [&](const Job& j) { return j.face.IsSame(f); });
                if (it == jobs.end()) {
                    jobs.push_back(Job{f, body, {}});
                    it = jobs.end() - 1;
                }
                // Side of the parameter domain.
                double u0, u1, v0, v1;
                BRepTools::UVBounds(f, u0, u1, v0, v1);
                double a, b;
                const opencascade::handle<Geom2d_Curve> pc = BRep_Tool::CurveOnSurface(e, f, a, b);
                if (pc.IsNull()) return Error{ErrorCode::InvalidInput, "extend: the edge has no curve on its face"};
                const gp_Pnt2d p0 = pc->Value(a), pm = pc->Value(0.5 * (a + b)), p1 = pc->Value(b);
                const double tu = 1e-7 * std::max(1.0, u1 - u0), tv = 1e-7 * std::max(1.0, v1 - v0);
                EdgeSide s;
                const bool isoU = std::abs(p0.X() - p1.X()) < tu && std::abs(pm.X() - p0.X()) < tu;
                const bool isoV = std::abs(p0.Y() - p1.Y()) < tv && std::abs(pm.Y() - p0.Y()) < tv;
                if (isoU && !isoV) {
                    s.inU = true;
                    if (std::abs(p0.X() - u0) < tu) s.atMin = true;
                    else if (std::abs(p0.X() - u1) < tu) s.atMin = false;
                    else return Error{ErrorCode::Unsupported, "extend: the edge is not at the border of the parameter range of its face"};
                    if (std::min(p0.Y(), p1.Y()) > v0 + tv || std::max(p0.Y(), p1.Y()) < v1 - tv)
                        return Error{ErrorCode::Unsupported, "extend: the edge does not span the whole parameter range of its face (a trimmed outline)"};
                } else if (isoV && !isoU) {
                    s.inU = false;
                    if (std::abs(p0.Y() - v0) < tv) s.atMin = true;
                    else if (std::abs(p0.Y() - v1) < tv) s.atMin = false;
                    else return Error{ErrorCode::Unsupported, "extend: the edge is not at the border of the parameter range of its face"};
                    if (std::min(p0.X(), p1.X()) > u0 + tu || std::max(p0.X(), p1.X()) < u1 - tu)
                        return Error{ErrorCode::Unsupported, "extend: the edge does not span the whole parameter range of its face (a trimmed outline)"};
                } else {
                    return Error{ErrorCode::Unsupported, "extend: the edge is not an iso-parametric border of its face (a trimmed outline)"};
                }
                it->sides.emplace_back(e, s);
                break;
            }
            if (!found) return Error{ErrorCode::InvalidInput, "extend: an edge does not belong to a surface body"};
        }
        History history = newHistory();
        std::vector<TopoDS_Shape> removed, added;
        // One job: the strips of the extended face; all faces of the body and the strips are sewn.
        std::vector<std::pair<TopoDS_Shape, std::vector<TopoDS_Shape>>> bodyParts;  // body -> extra faces
        for (const Job& job : jobs) {
            double u0, u1, v0, v1;
            BRepTools::UVBounds(job.face, u0, u1, v0, v1);
            opencascade::handle<Geom_Surface> surf = BRep_Tool::Surface(job.face);
            while (surf->IsKind(STANDARD_TYPE(Geom_RectangularTrimmedSurface)))
                surf = opencascade::handle<Geom_RectangularTrimmedSurface>::DownCast(surf)->BasisSurface();
            std::vector<TopoDS_Shape> strips;
            for (const auto& [edge, s] : job.sides) {
                double ua = u0, ub = u1, va = v0, vb = v1;
                // Parameter length that corresponds to `distance` at the middle of the edge.
                const double um = 0.5 * (u0 + u1), vm = 0.5 * (v0 + v1);
                gp_Pnt pt;
                gp_Vec du, dv;
                surf->D1(s.inU ? (s.atMin ? u0 : u1) : um, s.inU ? vm : (s.atMin ? v0 : v1), pt, du, dv);
                const double speed = (s.inU ? du : dv).Magnitude();
                if (!(speed > 1e-12)) return Error{ErrorCode::OperationFailed, "extend: the surface is degenerate at the edge"};
                const double dp = distance / speed;
                opencascade::handle<Geom_Surface> use = surf;
                if (mode == ExtendMode::Linear || surf->IsKind(STANDARD_TYPE(Geom_BSplineSurface)) ||
                    surf->IsKind(STANDARD_TYPE(Geom_BoundedSurface))) {
                    opencascade::handle<Geom_Surface> patch = new Geom_RectangularTrimmedSurface(surf, u0, u1, v0, v1);
                    if (!surf->IsKind(STANDARD_TYPE(Geom_BSplineSurface))) {
                        opencascade::handle<Geom_BSplineSurface> bs = GeomConvert::SurfaceToBSplineSurface(patch);
                        if (bs.IsNull()) return Error{ErrorCode::OperationFailed, "extend: the surface cannot be converted for the extension"};
                        use = bs;
                    }
                    opencascade::handle<Geom_BoundedSurface> bounded = opencascade::handle<Geom_BoundedSurface>::DownCast(use);
                    if (bounded.IsNull()) return Error{ErrorCode::OperationFailed, "extend: the surface is not bounded"};
                    GeomLib::ExtendSurfByLength(bounded, distance, mode == ExtendMode::Linear ? 1 : 2, s.inU, !s.atMin);
                    use = bounded;
                    double a, b, c, d;
                    use->Bounds(a, b, c, d);
                    // Only the new part: from the old border outwards.
                    if (s.inU) { if (s.atMin) { ua = a; ub = u0; } else { ua = u1; ub = b; } va = v0; vb = v1; }
                    else { if (s.atMin) { va = c; vb = v0; } else { va = v1; vb = d; } ua = u0; ub = u1; }
                } else {
                    // An analytic surface keeps its type: its parameter range grows.
                    if (s.inU) { if (s.atMin) { ua = u0 - dp; ub = u0; } else { ua = u1; ub = u1 + dp; } }
                    else { if (s.atMin) { va = v0 - dp; vb = v0; } else { va = v1; vb = v1 + dp; } }
                    if ((surf->IsKind(STANDARD_TYPE(Geom_SphericalSurface)) || surf->IsKind(STANDARD_TYPE(Geom_ToroidalSurface))) && !s.inU &&
                        (va < -M_PI / 2 || vb > M_PI / 2) && surf->IsKind(STANDARD_TYPE(Geom_SphericalSurface)))
                        return Error{ErrorCode::InvalidInput, "extend: the sphere does not continue beyond its pole"};
                    if (surf->IsUPeriodic() && s.inU && (ub - ua) + (u1 - u0) > surf->UPeriod() + 1e-9)
                        return Error{ErrorCode::InvalidInput, "extend: the extension would go round the whole periodic surface"};
                    if (surf->IsVPeriodic() && !s.inU && (vb - va) + (v1 - v0) > surf->VPeriod() + 1e-9)
                        return Error{ErrorCode::InvalidInput, "extend: the extension would go round the whole periodic surface"};
                }
                BRepBuilderAPI_MakeFace mf(use, ua, ub, va, vb, 1e-7);
                if (!mf.IsDone()) return Error{ErrorCode::OperationFailed, "extend: cannot build the extension face"};
                TopoDS_Face strip = mf.Face();
                if (job.face.Orientation() == TopAbs_REVERSED) strip.Reverse();
                strips.push_back(strip);
                history->AddGenerated(edge, strip);
            }
            auto it = std::find_if(bodyParts.begin(), bodyParts.end(), [&](const auto& bp) { return bp.first.IsSame(job.body); });
            if (it == bodyParts.end()) {
                bodyParts.emplace_back(job.body, strips);
            } else {
                it->second.insert(it->second.end(), strips.begin(), strips.end());
            }
        }
        for (const auto& [body, strips] : bodyParts) {
            const double tol = 1e-6 * std::max(1.0, boundingDiagonal({body}) + distance);
            BRepBuilderAPI_Sewing sew(tol);
            for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next()) sew.Add(ex.Current());
            for (const auto& s : strips) sew.Add(s);
            sew.Perform();
            const TopoDS_Shape sewn = sew.SewedShape();
            auto out = checkedBodies(sewn, "extend");
            if (!out) return out.error();
            ShapeMap resMap;
            TopExp::MapShapes(sewn, resMap);
            for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next())
                if (sew.IsModified(ex.Current())) {
                    const TopoDS_Shape img = sew.Modified(ex.Current());
                    if (!img.IsNull() && resMap.Contains(img)) history->AddModified(ex.Current(), img);
                }
            removed.push_back(body);
            for (const auto& b : out.value()) added.push_back(b);
        }
        return partResult(target, removed, added, history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("extend", e.what())};
    }
}

}  // namespace bendcore::modeling
