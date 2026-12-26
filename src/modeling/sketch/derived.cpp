// Sketch curves derived from the model: silhouette, section, offset of face edges
// (docs/modeling/SKETCH.md, "Эскиз уровня 2").

#include <bendcore/modeling/sketch_derived.hpp>

#include "sketch_internal.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRep_Tool.hxx>
#include <Geom2d_Curve.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepLib.hxx>
#include <BRepOffsetAPI_MakeOffset.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <GeomAPI.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <HLRAlgo_Projector.hxx>
#include <HLRBRep_Algo.hxx>
#include <HLRBRep_HLRToShape.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax2.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

namespace {

struct Keyed {
    Curve2d curve;
    Point2 start, mid, end;
};

Result<Keyed> keyed(const Curve2d& c, double tol) {
    auto seg = detail::toGeom2d(c, tol);
    if (!seg) return seg.error();
    const auto& g = seg.value();
    Keyed k{c, detail::toPoint2(g.basis->Value(g.first)), detail::toPoint2(g.basis->Value(0.5 * (g.first + g.last))),
            detail::toPoint2(g.basis->Value(g.last))};
    return k;
}

bool near(Point2 a, Point2 b, double tol) { return std::hypot(a.x - b.x, a.y - b.y) <= tol; }

bool same(const Keyed& a, const Keyed& b, double tol) {
    return near(a.mid, b.mid, tol) && ((near(a.start, b.start, tol) && near(a.end, b.end, tol)) ||
                                       (near(a.start, b.end, tol) && near(a.end, b.start, tol)));
}

bool byMidpoint(const Keyed& a, const Keyed& b) {
    if (std::abs(a.mid.x - b.mid.x) > 1e-7) return a.mid.x < b.mid.x;
    return a.mid.y < b.mid.y;
}

// Curves of the edges of a shape (projected on `placement`), skipping edges seen end-on.
Result<std::vector<Keyed>> curvesOf(const SketchPlacement& placement, const TopoDS_Shape& shape, double tol) {
    std::vector<Keyed> out;
    for (TopExp_Explorer ex(shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        auto pe = projectEdge(placement, TopoDS::Edge(ex.Current()), tol);
        if (!pe) return pe.error();
        if (!pe.value().curve) continue;
        auto k = keyed(*pe.value().curve, tol);
        if (!k) continue;  // degenerate piece (shorter than the tolerance)
        if (std::none_of(out.begin(), out.end(), [&](const Keyed& o) { return same(o, k.value(), 10 * tol); })) {
            out.push_back(std::move(k).value());
        }
    }
    return out;
}

// Edges of curved faces along which the face is seen edge-on (normal ⟂ view direction at every
// sample): seams and smooth edges lying on the contour, which HLR reports as smooth (Rg1) edges
// rather than as outlines.
std::vector<TopoDS_Edge> contourEdges(const std::vector<TopoDS_Face>& faces, const gp_Dir& view) {
    std::vector<TopoDS_Edge> out;
    for (const TopoDS_Face& face : faces) {
        BRepAdaptor_Surface surf(face);
        if (surf.GetType() == GeomAbs_Plane) continue;
        for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
            const TopoDS_Edge e = TopoDS::Edge(ex.Current());
            if (BRep_Tool::Degenerated(e)) continue;
            double f = 0, l = 0;
            occ::handle<Geom2d_Curve> pc = BRep_Tool::CurveOnSurface(e, face, f, l);
            if (pc.IsNull()) continue;
            bool onContour = true;
            for (double t : {0.1, 0.5, 0.9}) {
                const gp_Pnt2d uv = pc->Value(f + t * (l - f));
                BRepLProp_SLProps props(surf, uv.X(), uv.Y(), 1, 1e-9);
                if (!props.IsNormalDefined() || std::abs(props.Normal().Dot(view)) > 1e-7) {
                    onContour = false;
                    break;
                }
            }
            if (onContour) out.push_back(e);
        }
    }
    return out;
}

TopoDS_Compound compoundOf(const std::vector<TopoDS_Face>& faces) {
    BRep_Builder b;
    TopoDS_Compound c;
    b.MakeCompound(c);
    for (const auto& f : faces) b.Add(c, f);
    return c;
}

std::vector<Curve2d> curvesOnly(const std::vector<Keyed>& k) {
    std::vector<Curve2d> out;
    for (const auto& x : k) out.push_back(x.curve);
    return out;
}

}  // namespace

Result<std::vector<Curve2d>> silhouetteCurves(const SketchPlacement& placement, const std::vector<TopoDS_Face>& faces,
                                              double tol) {
    using R = Result<std::vector<Curve2d>>;
    if (faces.empty()) return R::failure(ErrorCode::InvalidInput, "silhouette: no faces");
    try {
        occ::handle<HLRBRep_Algo> algo = new HLRBRep_Algo();
        algo->Add(compoundOf(faces));
        const gp_Ax2 ax(placement.origin(), placement.normal(), placement.xDirection());
        algo->Projector(HLRAlgo_Projector(ax));
        algo->Update();
        algo->Hide();
        HLRBRep_HLRToShape hlr(algo);
        // HLR edges are in the projector frame (= sketch frame), as curves on its XY plane.
        const SketchPlacement local = SketchPlacement::fromPlane(gp_Pln());
        std::vector<Keyed> all;
        for (TopoDS_Shape s : {hlr.OutLineVCompound(), hlr.OutLineHCompound()}) {
            if (s.IsNull()) continue;
            BRepLib::BuildCurves3d(s);
            auto c = curvesOf(local, s, tol);
            if (!c) return c.error();
            for (auto& k : c.value()) {
                if (std::none_of(all.begin(), all.end(), [&](const Keyed& o) { return same(o, k, 10 * tol); })) all.push_back(k);
            }
        }
        {
            BRep_Builder bb;
            TopoDS_Compound seams;
            bb.MakeCompound(seams);
            for (const auto& e : contourEdges(faces, placement.normal())) bb.Add(seams, e);
            auto c = curvesOf(placement, seams, tol);
            if (!c) return c.error();
            for (auto& k : c.value()) {
                if (std::none_of(all.begin(), all.end(), [&](const Keyed& o) { return same(o, k, 10 * tol); })) all.push_back(k);
            }
        }
        if (all.empty()) {
            return R::failure(ErrorCode::InvalidInput,
                              "silhouette: the faces have no contour lines seen along the sketch normal (project their edges instead)");
        }
        std::sort(all.begin(), all.end(), byMidpoint);
        return curvesOnly(all);
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, "silhouette: " + detail::failureText(f));
    }
}

Result<std::vector<Curve2d>> sectionCurves(const SketchPlacement& placement, const std::vector<TopoDS_Face>& faces,
                                           double tol) {
    using R = Result<std::vector<Curve2d>>;
    if (faces.empty()) return R::failure(ErrorCode::InvalidInput, "section: no faces");
    std::vector<Keyed> all;
    try {
        for (const TopoDS_Face& face : faces) {
            BRepAlgoAPI_Section sec(face, placement.plane(), false);
            sec.Approximation(true);
            sec.Build();
            if (!sec.IsDone()) return R::failure(ErrorCode::OperationFailed, "section: BRepAlgoAPI_Section failed");
            auto c = curvesOf(placement, sec.Shape(), tol);
            if (!c) return c.error();
            std::sort(c.value().begin(), c.value().end(), byMidpoint);
            for (auto& k : c.value()) {
                if (std::none_of(all.begin(), all.end(), [&](const Keyed& o) { return same(o, k, 10 * tol); })) all.push_back(k);
            }
        }
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, "section: " + detail::failureText(f));
    }
    if (all.empty()) return R::failure(ErrorCode::InvalidInput, "section: the sketch plane does not cut the faces");
    return curvesOnly(all);
}

Result<std::vector<Curve2d>> offsetFaceCurves(const SketchPlacement& placement, const TopoDS_Face& face, double distance,
                                              double tol) {
    using R = Result<std::vector<Curve2d>>;
    if (face.IsNull()) return R::failure(ErrorCode::InvalidInput, "offset: face is null");
    if (!(std::abs(distance) > tol)) return R::failure(ErrorCode::InvalidInput, "offset: distance must not be zero");
    try {
        const TopoDS_Wire outer = BRepTools::OuterWire(face);
        if (outer.IsNull()) return R::failure(ErrorCode::InvalidInput, "offset: the face has no outer wire");
        BRepBuilderAPI_MakeWire mw;
        const gp_Pln xy;
        for (BRepTools_WireExplorer ex(outer); ex.More(); ex.Next()) {
            auto pe = projectEdge(placement, ex.Current(), tol);
            if (!pe) return pe.error();
            if (!pe.value().curve) continue;
            auto seg = detail::toGeom2d(*pe.value().curve, tol);
            if (!seg) return seg.error();
            occ::handle<Geom2d_Curve> c2 = seg.value().closed
                                               ? seg.value().basis
                                               : occ::handle<Geom2d_Curve>(new Geom2d_TrimmedCurve(seg.value().basis, seg.value().first, seg.value().last));
            mw.Add(BRepBuilderAPI_MakeEdge(GeomAPI::To3d(c2, xy)).Edge());
            if (!mw.IsDone()) {
                return R::failure(ErrorCode::InvalidInput, "offset: the projected boundary of the face is not a connected wire "
                                                           "(the face is seen edge-on or folds over itself)");
            }
        }
        BRepBuilderAPI_MakeFace mf(mw.Wire(), true);
        if (!mf.IsDone()) return R::failure(ErrorCode::InvalidInput, "offset: the projected boundary does not bound a face");
        BRepOffsetAPI_MakeOffset off(mf.Face(), GeomAbs_Arc);
        off.Perform(distance);
        if (!off.IsDone()) return R::failure(ErrorCode::OperationFailed, "offset: BRepOffsetAPI_MakeOffset failed for distance " + std::to_string(distance));
        const SketchPlacement local = SketchPlacement::fromPlane(xy);
        std::vector<Keyed> all;
        for (TopExp_Explorer w(off.Shape(), TopAbs_WIRE); w.More(); w.Next()) {
            for (BRepTools_WireExplorer ex(TopoDS::Wire(w.Current())); ex.More(); ex.Next()) {
                auto pe = projectEdge(local, ex.Current(), tol);
                if (!pe) return pe.error();
                if (!pe.value().curve) continue;
                auto k = keyed(*pe.value().curve, tol);
                if (k) all.push_back(std::move(k).value());
            }
        }
        if (all.empty()) return R::failure(ErrorCode::InvalidInput, "offset: the offset of the face vanishes (distance too large inward)");
        const auto lowest = std::min_element(all.begin(), all.end(), [](const Keyed& a, const Keyed& b) {
            if (std::abs(a.start.y - b.start.y) > 1e-7) return a.start.y < b.start.y;
            return a.start.x < b.start.x;
        });
        std::rotate(all.begin(), lowest, all.end());
        return curvesOnly(all);
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, "offset: " + detail::failureText(f));
    }
}

}  // namespace bendcore::modeling
