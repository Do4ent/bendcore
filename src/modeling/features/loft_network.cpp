// Общие построения «по сечениям» уровня 2 и граничной операции (docs/modeling/LOFT_BOUNDARY.md).

#include "loft_network.hpp"

#include <Adaptor3d_CurveOnSurface.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <Geom2d_Curve.hxx>
#include <GeomAPI_ExtremaCurveCurve.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomAdaptor_Curve.hxx>
#include <GeomAdaptor_Surface.hxx>
#include <GeomConvert.hxx>
#include <GeomConvert_CompCurveToBSplineCurve.hxx>
#include <GeomFill_BoundWithSurf.hxx>
#include <GeomFill_ConstrainedFilling.hxx>
#include <GeomFill_SimpleBound.hxx>
#include <GeomProjLib.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling::detail {

Result<Handle(Geom_BSplineCurve)> chainCurve(const TopoDS_Shape& s, double tol) {
    using R = Result<Handle(Geom_BSplineCurve)>;
    if (s.IsNull()) return R::failure(ErrorCode::InvalidInput, "curve is empty");
    try {
        std::vector<TopoDS_Edge> edges;
        if (s.ShapeType() == TopAbs_EDGE) {
            edges.push_back(TopoDS::Edge(s));
        } else if (s.ShapeType() == TopAbs_WIRE) {
            for (BRepTools_WireExplorer ex(TopoDS::Wire(s)); ex.More(); ex.Next()) edges.push_back(ex.Current());
        } else {
            return R::failure(ErrorCode::InvalidInput, "curve must be an edge or a wire");
        }
        std::vector<TopoDS_Edge> real;
        for (const auto& e : edges)
            if (!BRep_Tool::Degenerated(e)) real.push_back(e);
        if (real.empty()) return R::failure(ErrorCode::InvalidInput, "curve has no edges");
        std::optional<GeomConvert_CompCurveToBSplineCurve> joined;
        for (const auto& e : real) {
            double f = 0.0, l = 0.0;
            Handle(Geom_Curve) c = BRep_Tool::Curve(e, f, l);
            if (c.IsNull()) return R::failure(ErrorCode::InvalidInput, "an edge of the curve has no 3D curve");
            Handle(Geom_TrimmedCurve) t = new Geom_TrimmedCurve(c, f, l);
            if (e.Orientation() == TopAbs_REVERSED) t->Reverse();
            if (!joined) {
                joined.emplace(t);
            } else if (!joined->Add(t, tol, true, false, 0)) {
                return R::failure(ErrorCode::InvalidInput, "edges of the curve are not connected end to end");
            }
        }
        Handle(Geom_BSplineCurve) out = joined->BSplineCurve();
        if (out.IsNull()) return R::failure(ErrorCode::OperationFailed, "cannot join the edges of the curve");
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, std::string("chainCurve: ") + e.what());
    }
}

Handle(Geom_BSplineCurve) trimmedCopy(const Handle(Geom_BSplineCurve)& curve, double a, double b) {
    Handle(Geom_BSplineCurve) c = Handle(Geom_BSplineCurve)::DownCast(curve->Copy());
    c->Segment(a, b);
    return c;
}

// Излом кривой: касательные по обе стороны внутреннего узла расходятся (кривая с разрывом по
// параметру, но гладкая геометрически — окружность, — изломом не считается).
bool hasCorner(const Handle(Geom_BSplineCurve)& c) {
    for (int i = 2; i < c->NbKnots(); ++i) {
        if (c->Multiplicity(i) < c->Degree()) continue;
        const double span = c->LastParameter() - c->FirstParameter();
        gp_Pnt a, b;
        gp_Vec ta, tb;
        c->D1(c->Knot(i) - 1e-7 * span, a, ta);
        c->D1(c->Knot(i) + 1e-7 * span, b, tb);
        if (ta.Magnitude() > 1e-12 && tb.Magnitude() > 1e-12 && ta.Angle(tb) > 1e-3) return true;
    }
    return false;
}

// Часть замкнутого контура от параметра ua до ub в сторону возрастания параметра (через стык).
Handle(Geom_BSplineCurve) contourArc(const Handle(Geom_BSplineCurve)& contour, double ua, double ub, double tol) {
    const double eps = 1e-9 * (contour->LastParameter() - contour->FirstParameter());
    if (ub > ua + eps) return trimmedCopy(contour, ua, ub);
    if (ub <= contour->FirstParameter() + eps) return trimmedCopy(contour, ua, contour->LastParameter());
    Handle(Geom_BSplineCurve) head = trimmedCopy(contour, ua, contour->LastParameter());
    Handle(Geom_BSplineCurve) tail = trimmedCopy(contour, contour->FirstParameter(), ub);
    GeomConvert_CompCurveToBSplineCurve cc(head);
    if (!cc.Add(tail, tol, true, false, 0)) return Handle(Geom_BSplineCurve)();
    return cc.BSplineCurve();
}

std::optional<CurveHit> closestPoints(const Handle(Geom_Curve)& c1, const Handle(Geom_Curve)& c2) {
    try {
        GeomAPI_ExtremaCurveCurve ex(c1, c2);
        if (ex.NbExtrema() == 0) return std::nullopt;
        CurveHit hit;
        ex.LowerDistanceParameters(hit.u1, hit.u2);
        hit.distance = ex.LowerDistance();
        return hit;
    } catch (const Standard_Failure&) {
        return std::nullopt;
    }
}

Result<Handle(Geom_BSplineSurface)> fillCell(const std::vector<Handle(Geom_BSplineCurve)>& curves,
                                             const std::vector<CellSupport>& supports, double tol, double tolAngle) {
    using R = Result<Handle(Geom_BSplineSurface)>;
    if (curves.size() != 3 && curves.size() != 4) return R::failure(ErrorCode::InvalidInput, "a cell needs three or four curves");
    try {
        std::vector<Handle(GeomFill_Boundary)> bounds;
        for (std::size_t i = 0; i < curves.size(); ++i) {
            const CellSupport* sup = nullptr;
            for (const auto& s : supports)
                if (s.side == static_cast<int>(i) && !s.face.IsNull()) sup = &s;
            Handle(GeomAdaptor_Curve) ac = new GeomAdaptor_Curve(curves[i]);
            if (!sup) {
                bounds.push_back(new GeomFill_SimpleBound(ac, tol, tolAngle));
                continue;
            }
            Handle(Geom_Surface) surface = BRep_Tool::Surface(sup->face);
            if (surface.IsNull()) return R::failure(ErrorCode::InvalidInput, "support face has no surface");
            Handle(Geom2d_Curve) pc = GeomProjLib::Curve2d(curves[i], curves[i]->FirstParameter(), curves[i]->LastParameter(), surface);
            if (pc.IsNull()) return R::failure(ErrorCode::OperationFailed, "the curve cannot be projected onto the support face");
            Handle(Geom2dAdaptor_Curve) a2 = new Geom2dAdaptor_Curve(pc);
            Handle(GeomAdaptor_Surface) as = new GeomAdaptor_Surface(surface);
            Adaptor3d_CurveOnSurface cos(a2, as);
            bounds.push_back(new GeomFill_BoundWithSurf(cos, tol, tolAngle));
        }
        GeomFill_ConstrainedFilling fill(8, 24);
        if (bounds.size() == 4)
            fill.Init(bounds[0], bounds[1], bounds[2], bounds[3], false);
        else
            fill.Init(bounds[0], bounds[1], bounds[2], false);
        Handle(Geom_BSplineSurface) surf = fill.Surface();
        if (surf.IsNull()) return R::failure(ErrorCode::OperationFailed, "GeomFill_ConstrainedFilling built no surface");
        return surf;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, std::string("GeomFill_ConstrainedFilling: ") + e.what());
    }
}

double normalDeviationAlong(const Handle(Geom_Surface)& surface, int side, const TopoDS_Face& face, int samples) {
    double u1, u2, v1, v2;
    surface->Bounds(u1, u2, v1, v2);
    Handle(Geom_Surface) fs = BRep_Tool::Surface(face);
    double worst = 0.0;
    for (int i = 0; i <= samples; ++i) {
        const double t = static_cast<double>(i) / samples;
        double u, v;
        switch (side) {
            case 0: u = u1 + t * (u2 - u1); v = v1; break;
            case 1: u = u2; v = v1 + t * (v2 - v1); break;
            case 2: u = u1 + t * (u2 - u1); v = v2; break;
            default: u = u1; v = v1 + t * (v2 - v1); break;
        }
        gp_Pnt p;
        gp_Vec su, sv;
        surface->D1(u, v, p, su, sv);
        gp_Vec n = su.Crossed(sv);
        if (n.Magnitude() < 1e-14) continue;
        GeomAPI_ProjectPointOnSurf proj(p, fs);
        if (proj.NbPoints() == 0) continue;
        double fu, fv;
        proj.LowerDistanceParameters(fu, fv);
        gp_Pnt q;
        gp_Vec fsu, fsv;
        fs->D1(fu, fv, q, fsu, fsv);
        gp_Vec m = fsu.Crossed(fsv);
        if (m.Magnitude() < 1e-14) continue;
        const double c = std::min(1.0, std::abs(n.Normalized().Dot(m.Normalized())));
        worst = std::max(worst, std::acos(c));
    }
    return worst;
}

}  // namespace bendcore::modeling::detail
