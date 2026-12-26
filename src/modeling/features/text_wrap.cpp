// Wrapping of sketch contours onto a face and embossing (docs/modeling/TEXT_WRAP.md).

#include <bendcore/modeling/text_wrap.hpp>
#include <bendcore/modeling/surfaces.hpp>

#include "feature_common.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepLib.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Geom2dAPI_PointsToBSpline.hxx>
#include <Geom2dConvert.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom2d_BezierCurve.hxx>
#include <Geom2d_Line.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <GeomAPI_IntCS.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <Geom_Line.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_List.hxx>
#include <ShapeFix_Shape.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir2d.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>

namespace bendcore::modeling {

using namespace detail;

const char* toString(WrapKind kind) noexcept {
    switch (kind) {
        case WrapKind::Plane: return "plane";
        case WrapKind::Cylinder: return "cylinder";
        case WrapKind::Cone: return "cone";
        case WrapKind::Extrusion: return "extrusion";
        case WrapKind::Projected: return "projected";
    }
    return "plane";
}

namespace {

constexpr double kPi = std::numbers::pi;

template <typename T>
Result<T> failure(const std::string& m, ErrorCode code = ErrorCode::InvalidInput) {
    return Result<T>::failure(code, m);
}

const char* surfaceName(GeomAbs_SurfaceType t) {
    switch (t) {
        case GeomAbs_Plane: return "plane";
        case GeomAbs_Cylinder: return "cylinder";
        case GeomAbs_Cone: return "cone";
        case GeomAbs_Sphere: return "sphere";
        case GeomAbs_Torus: return "torus";
        case GeomAbs_BezierSurface: return "Bezier surface";
        case GeomAbs_BSplineSurface: return "B-spline surface";
        case GeomAbs_SurfaceOfRevolution: return "surface of revolution";
        case GeomAbs_SurfaceOfExtrusion: return "surface of extrusion";
        case GeomAbs_OffsetSurface: return "offset surface";
        default: return "surface";
    }
}

}  // namespace

struct SurfaceWrapper::Impl {
    TopoDS_Face face;
    opencascade::handle<Geom_Surface> surf;
    WrapKind kind = WrapKind::Plane;
    bool developable = true;
    double radius = 0.0;
    std::vector<std::string> warnings;
    std::function<std::optional<gp_Pnt2d>(double, double)> map;
    // Affine map u = a x + b y + c, v = d x + e y + f (plane and cylinder): exact for B-splines.
    std::optional<std::array<double, 6>> affine;
    double uPeriod = 0.0;
};

WrapKind SurfaceWrapper::kind() const { return impl_->kind; }
bool SurfaceWrapper::developable() const { return impl_->developable; }
const TopoDS_Face& SurfaceWrapper::target() const { return impl_->face; }
double SurfaceWrapper::radius() const { return impl_->radius; }
const std::vector<std::string>& SurfaceWrapper::warnings() const { return impl_->warnings; }

std::optional<gp_Pnt2d> SurfaceWrapper::uv(double x, double y) const { return impl_->map(x, y); }

Result<SurfaceWrapper> SurfaceWrapper::create(const TopoDS_Face& target, const WrapParams& p) {
    using R = Result<SurfaceWrapper>;
    if (target.IsNull()) return failure<SurfaceWrapper>("wrap: no face to wrap onto");
    auto impl = std::make_shared<Impl>();
    impl->face = target;
    impl->surf = BRep_Tool::Surface(target);
    if (impl->surf.IsNull()) return failure<SurfaceWrapper>("wrap: the face has no surface");
    BRepAdaptor_Surface ad(target, false);
    double u0, u1, v0, v1;
    BRepTools::UVBounds(target, u0, u1, v0, v1);
    if (!(std::isfinite(u0) && std::isfinite(u1) && std::isfinite(v0) && std::isfinite(v1)))
        return failure<SurfaceWrapper>("wrap: the face has no finite parameter range");
    const double uc = 0.5 * (u0 + u1), vc = 0.5 * (v0 + v1);
    // x -> +u and y -> +v read correctly seen from outside when (u, v, outward normal) is right-handed.
    double sgn = 1.0;
    {
        gp_Pnt pt;
        gp_Vec du, dv;
        ad.D1(uc, vc, pt, du, dv);
        const gp_Vec n = du.Crossed(dv);
        if (n.Magnitude() > 1e-14) {
            const double orient = target.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0;
            sgn = (orient > 0 ? 1.0 : -1.0);
        }
    }
    const double cr = std::cos(p.rotation), sr = std::sin(p.rotation);
    const double sx = p.shiftX, sy = p.shiftY;
    auto rot = [=](double x, double y) { return std::pair<double, double>{cr * x - sr * y + sx, sr * x + cr * y + sy}; };

    const GeomAbs_SurfaceType type = ad.GetType();
    bool dev = !p.forceProjection;
    if (dev && type == GeomAbs_Plane) {
        impl->kind = WrapKind::Plane;
        impl->affine = std::array<double, 6>{sgn * cr, -sgn * sr, uc + sgn * sx, sr, cr, vc + sy};
    } else if (dev && type == GeomAbs_Cylinder) {
        impl->kind = WrapKind::Cylinder;
        const double r = ad.Cylinder().Radius();
        impl->radius = r;
        impl->affine = std::array<double, 6>{sgn * cr / r, -sgn * sr / r, uc + sgn * sx / r, sr, cr, vc + sy};
        impl->uPeriod = 2.0 * kPi;
    } else if (dev && type == GeomAbs_Cone) {
        impl->kind = WrapKind::Cone;
        const gp_Cone cone = ad.Cone();
        const double sinA = std::sin(cone.SemiAngle()), asin = std::abs(sinA), R0 = cone.RefRadius();
        impl->radius = R0 + vc * sinA;
        const double rhoc = (R0 + vc * sinA) / asin;
        if (!(rhoc > 1e-9)) return failure<SurfaceWrapper>("wrap: the centre of the cone face is at its apex");
        const double sg = sinA > 0 ? 1.0 : -1.0;
        impl->uPeriod = 2.0 * kPi;
        impl->map = [=](double x, double y) -> std::optional<gp_Pnt2d> {
            const auto [xs, ys] = rot(x, y);
            const double w2 = sg * ys + rhoc;
            const double rho = std::hypot(xs, w2);
            if (!(rho > 1e-9)) return std::nullopt;
            const double phi = std::atan2(xs, w2);
            return gp_Pnt2d(uc + sgn * phi / asin, (rho * asin - R0) / sinA);
        };
        impl->warnings.clear();
    } else if (dev && type == GeomAbs_SurfaceOfExtrusion) {
        impl->kind = WrapKind::Extrusion;
        const opencascade::handle<Adaptor3d_Curve> basis = ad.BasisCurve();
        const gp_Dir dir = ad.Direction();
        const double ulo = u0, uhi = u1;
        const int N = 4096;
        auto speed = [basis, dir](double u) {
            gp_Pnt pt;
            gp_Vec d;
            basis->D1(u, pt, d);
            const gp_Vec perp = d - gp_Vec(dir) * d.Dot(gp_Vec(dir));
            return perp.Magnitude();
        };
        auto table = std::make_shared<std::vector<double>>(static_cast<std::size_t>(N) + 1, 0.0);
        auto w = std::make_shared<std::vector<double>>(static_cast<std::size_t>(N) + 1, 0.0);
        const double h = (uhi - ulo) / N;
        static const double gx[3] = {-0.7745966692414834, 0.0, 0.7745966692414834};
        static const double gw[3] = {5.0 / 9.0, 8.0 / 9.0, 5.0 / 9.0};
        for (int i = 0; i <= N; ++i) (*w)[static_cast<std::size_t>(i)] = speed(ulo + i * h);
        for (int i = 0; i < N; ++i) {
            double s = 0;
            for (int k = 0; k < 3; ++k) s += gw[k] * speed(ulo + (i + 0.5) * h + gx[k] * 0.5 * h);
            (*table)[static_cast<std::size_t>(i) + 1] = (*table)[static_cast<std::size_t>(i)] + s * 0.5 * h;
        }
        // s(u): Hermite cubic through the nodes (the derivative is the speed).
        auto sOf = [=](double u) {
            double t = (u - ulo) / h;
            int i = std::clamp(static_cast<int>(std::floor(t)), 0, N - 1);
            const double a = t - i;
            const double s0 = (*table)[static_cast<std::size_t>(i)], s1 = (*table)[static_cast<std::size_t>(i) + 1];
            const double d0 = (*w)[static_cast<std::size_t>(i)] * h, d1 = (*w)[static_cast<std::size_t>(i) + 1] * h;
            const double a2 = a * a, a3 = a2 * a;
            return (2 * a3 - 3 * a2 + 1) * s0 + (a3 - 2 * a2 + a) * d0 + (-2 * a3 + 3 * a2) * s1 + (a3 - a2) * d1;
        };
        const double sc = sOf(uc);
        const double stotal = (*table)[static_cast<std::size_t>(N)];
        auto uOf = [=](double s) -> std::optional<double> {
            if (s < -1e-9 || s > stotal + 1e-9) return std::nullopt;
            double lo = ulo, hi = uhi;
            for (int it = 0; it < 80; ++it) {
                const double mid = 0.5 * (lo + hi);
                (sOf(mid) < s ? lo : hi) = mid;
            }
            return 0.5 * (lo + hi);
        };
        gp_Pnt cpt;
        basis->D0(uc, cpt);
        impl->map = [=](double x, double y) -> std::optional<gp_Pnt2d> {
            const auto [xs, ys] = rot(x, y);
            const auto u = uOf(sc + sgn * xs);
            if (!u) return std::nullopt;
            gp_Pnt pt;
            basis->D0(*u, pt);
            return gp_Pnt2d(*u, vc + ys - gp_Vec(cpt, pt).Dot(gp_Vec(dir)));
        };
        if (basis->IsClosed() && basis->IsPeriodic()) impl->uPeriod = basis->Period();
    } else {
        impl->kind = WrapKind::Projected;
        impl->developable = false;
        impl->warnings.push_back(p.forceProjection
                                     ? std::string("the sketch is projected onto the face along its normal as requested; lengths and areas are not preserved")
                                     : std::string("the face is a ") + surfaceName(type) +
                                           " and cannot be developed: the sketch is projected onto it along its normal; lengths and areas are not preserved");
        const gp_Ax3 frame = p.frame;
        const auto surf = impl->surf;
        impl->map = [=](double x, double y) -> std::optional<gp_Pnt2d> {
            const auto [xs, ys] = rot(x, y);
            const gp_Pnt origin = frame.Location().Translated(gp_Vec(frame.XDirection()) * xs + gp_Vec(frame.YDirection()) * ys);
            opencascade::handle<Geom_Line> line = new Geom_Line(gp_Lin(origin, frame.Direction()));
            GeomAPI_IntCS inter(line, surf);
            if (!inter.IsDone() || inter.NbPoints() < 1) return std::nullopt;
            int best = 0;
            double bw = 1e300;
            for (int i = 1; i <= inter.NbPoints(); ++i) {
                double u, v, wv;
                inter.Parameters(i, u, v, wv);
                // The hit inside the face parameter range, nearest to the sketch plane.
                if (std::abs(wv) < bw) {
                    bw = std::abs(wv);
                    best = i;
                }
            }
            double u, v, wv;
            inter.Parameters(best, u, v, wv);
            return gp_Pnt2d(u, v);
        };
        if (surf->IsUPeriodic()) impl->uPeriod = surf->UPeriod();
    }
    if (impl->affine) {
        const auto m = *impl->affine;
        impl->map = [m](double x, double y) -> std::optional<gp_Pnt2d> {
            return gp_Pnt2d(m[0] * x + m[1] * y + m[2], m[3] * x + m[4] * y + m[5]);
        };
    }
    impl->developable = impl->kind != WrapKind::Projected;
    SurfaceWrapper w;
    w.impl_ = impl;
    (void)sgn;
    return R(std::move(w));
}

namespace {

// 3D tolerance of the edges built from the pcurves.
constexpr double kEdgeTol = 1e-7;

}  // namespace

Result<TopoDS_Edge> SurfaceWrapper::wrapCurve(const opencascade::handle<Geom2d_Curve>& flat, double first, double last) const {
    using R = Result<TopoDS_Edge>;
    const Impl& I = *impl_;
    if (flat.IsNull()) return failure<TopoDS_Edge>("wrap: no curve");
    opencascade::handle<Geom2d_Curve> basis = flat;
    while (auto t = opencascade::handle<Geom2d_TrimmedCurve>::DownCast(basis)) basis = t->BasisCurve();
    opencascade::handle<Geom2d_Curve> mapped;
    double mf = first, ml = last;
    try {
        if (I.affine) {
            const auto m = *I.affine;
            auto F = [&](const gp_Pnt2d& q) { return gp_Pnt2d(m[0] * q.X() + m[1] * q.Y() + m[2], m[3] * q.X() + m[4] * q.Y() + m[5]); };
            if (auto line = opencascade::handle<Geom2d_Line>::DownCast(basis)) {
                const gp_Pnt2d o = F(line->Location());
                const gp_Dir2d d0 = line->Direction();
                const gp_Vec2d dv(m[0] * d0.X() + m[1] * d0.Y(), m[3] * d0.X() + m[4] * d0.Y());
                const double k = dv.Magnitude();
                if (k > 1e-14) {
                    mapped = new Geom2d_Line(o, gp_Dir2d(dv));
                    mf = first * k;
                    ml = last * k;
                }
            } else {
                opencascade::handle<Geom2d_BSplineCurve> bs = opencascade::handle<Geom2d_BSplineCurve>::DownCast(basis);
                if (bs.IsNull() && !opencascade::handle<Geom2d_BezierCurve>::DownCast(basis).IsNull()) {
                    bs = Geom2dConvert::CurveToBSplineCurve(basis);
                }
                if (!bs.IsNull()) {
                    opencascade::handle<Geom2d_BSplineCurve> c = opencascade::handle<Geom2d_BSplineCurve>::DownCast(bs->Copy());
                    if (first > c->FirstParameter() + 1e-12 || last < c->LastParameter() - 1e-12) c->Segment(first, last);
                    for (int i = 1; i <= c->NbPoles(); ++i) c->SetPole(i, F(c->Pole(i)));
                    mapped = c;
                    mf = c->FirstParameter();
                    ml = c->LastParameter();
                }
            }
        }
        if (mapped.IsNull()) {
            // Fit: samples of the map through a B-spline, refined until the midpoints agree.
            const double span = last - first;
            const double len = std::max(1e-9, span);
            for (int n = 32; n <= 1024; n *= 2) {
                NCollection_Array1<gp_Pnt2d> pts(1, n + 1);
                NCollection_Array1<double> par(1, n + 1);
                double prevU = 0;
                for (int i = 0; i <= n; ++i) {
                    const double t = first + span * i / n;
                    const gp_Pnt2d q = basis->Value(t);
                    auto uv = I.map(q.X(), q.Y());
                    if (!uv) return failure<TopoDS_Edge>("wrap: the curve leaves the surface (the projection misses it or the point is at the apex)");
                    double u = uv->X();
                    if (i > 0 && I.uPeriod > 0) {
                        while (u - prevU > 0.5 * I.uPeriod) u -= I.uPeriod;
                        while (u - prevU < -0.5 * I.uPeriod) u += I.uPeriod;
                    }
                    prevU = u;
                    pts.SetValue(i + 1, gp_Pnt2d(u, uv->Y()));
                    par.SetValue(i + 1, t);
                }
                Geom2dAPI_PointsToBSpline fit(pts, par, 3, 8, GeomAbs_C2, 1e-9);
                if (!fit.IsDone()) continue;
                opencascade::handle<Geom2d_BSplineCurve> c = fit.Curve();
                double dev = 0, size = 1.0;
                for (int i = 0; i < n; ++i) {
                    const double t = first + span * (i + 0.5) / n;
                    const gp_Pnt2d q = basis->Value(t);
                    auto uv = I.map(q.X(), q.Y());
                    if (!uv) continue;
                    gp_Pnt2d a = c->Value(c->FirstParameter() + (c->LastParameter() - c->FirstParameter()) * (t - first) / span);
                    double du = a.X() - uv->X();
                    if (I.uPeriod > 0) du -= I.uPeriod * std::round(du / I.uPeriod);
                    dev = std::max(dev, std::hypot(du, a.Y() - uv->Y()));
                    size = std::max({size, std::abs(uv->X()), std::abs(uv->Y())});
                }
                (void)len;
                mapped = c;
                mf = c->FirstParameter();
                ml = c->LastParameter();
                if (dev <= 1e-8 * size) break;
                if (n == 1024) {
                    if (dev > 1e-5 * size)
                        return failure<TopoDS_Edge>("wrap: a curve could not be fitted on the surface (deviation " + std::to_string(dev) + ")", ErrorCode::OperationFailed);
                }
            }
            if (mapped.IsNull()) return failure<TopoDS_Edge>("wrap: the curve could not be fitted on the surface", ErrorCode::OperationFailed);
        }
        BRepBuilderAPI_MakeEdge me(mapped, I.surf, mf, ml);
        if (!me.IsDone()) return failure<TopoDS_Edge>("wrap: cannot make an edge on the surface", ErrorCode::OperationFailed);
        TopoDS_Edge e = me.Edge();
        if (!BRepLib::BuildCurves3d(e, kEdgeTol, GeomAbs_C1, 14, 30)) {
            return failure<TopoDS_Edge>("wrap: cannot build the 3D curve of a wrapped edge", ErrorCode::OperationFailed);
        }
        return R(e);
    } catch (const Standard_Failure& f) {
        return failure<TopoDS_Edge>(std::string("wrap: ") + f.what(), ErrorCode::OperationFailed);
    }
}

namespace {

// Signed area of a wire in the parameter space of its surface (counter-clockwise > 0).
double uvArea(const TopoDS_Wire& wire, const opencascade::handle<Geom_Surface>& surf) {
    std::vector<gp_Pnt2d> poly;
    for (BRepTools_WireExplorer ex(wire); ex.More(); ex.Next()) {
        const TopoDS_Edge& e = ex.Current();
        TopLoc_Location loc;
        double f, l;
        opencascade::handle<Geom2d_Curve> pc = BRep_Tool::CurveOnSurface(e, surf, loc, f, l);
        if (pc.IsNull()) continue;
        const int n = 24;
        std::vector<gp_Pnt2d> seg;
        for (int i = 0; i < n; ++i) seg.push_back(pc->Value(f + (l - f) * i / n));
        if (e.Orientation() == TopAbs_REVERSED) std::reverse(seg.begin(), seg.end());
        poly.insert(poly.end(), seg.begin(), seg.end());
    }
    double a = 0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const gp_Pnt2d& p = poly[i];
        const gp_Pnt2d& q = poly[(i + 1) % poly.size()];
        a += p.X() * q.Y() - q.X() * p.Y();
    }
    return a / 2.0;
}

}  // namespace

Result<TopoDS_Face> SurfaceWrapper::wrapFace(const TopoDS_Face& flat) const {
    const Impl& I = *impl_;
    try {
        const opencascade::handle<Geom_Surface> flatSurf = BRep_Tool::Surface(flat);
        std::vector<TopoDS_Wire> wires;
        std::vector<TopoDS_Vertex> verts;
        std::vector<gp_Pnt> vpts;
        auto vertexAt = [&](const gp_Pnt& p) {
            for (std::size_t i = 0; i < verts.size(); ++i)
                if (vpts[i].Distance(p) < 1e-6) return verts[i];
            verts.push_back(BRepBuilderAPI_MakeVertex(p));
            vpts.push_back(p);
            return verts.back();
        };
        for (TopExp_Explorer wx(flat, TopAbs_WIRE); wx.More(); wx.Next()) {
            NCollection_List<TopoDS_Shape> edges;
            for (TopExp_Explorer ex(wx.Current(), TopAbs_EDGE); ex.More(); ex.Next()) {
                const TopoDS_Edge& fe = TopoDS::Edge(ex.Current());
                double f, l;
                opencascade::handle<Geom2d_Curve> pc = BRep_Tool::CurveOnSurface(fe, flat, f, l);
                if (pc.IsNull()) return failure<TopoDS_Face>("wrap: an edge of the sketch region has no 2D curve");
                auto we = wrapCurve(pc, f, l);
                if (!we) return failure<TopoDS_Face>(we.error().message, we.error().code);
                // Rebuild the edge on the shared vertices of the wire.
                double mf, ml;
                TopLoc_Location loc;
                opencascade::handle<Geom2d_Curve> mc = BRep_Tool::CurveOnSurface(we.value(), I.surf, loc, mf, ml);
                const gp_Pnt a = I.surf->Value(mc->Value(mf).X(), mc->Value(mf).Y());
                const gp_Pnt b = I.surf->Value(mc->Value(ml).X(), mc->Value(ml).Y());
                BRepBuilderAPI_MakeEdge me(mc, I.surf, vertexAt(a), vertexAt(b), mf, ml);
                if (!me.IsDone()) return failure<TopoDS_Face>("wrap: cannot make an edge on the surface", ErrorCode::OperationFailed);
                TopoDS_Edge e = me.Edge();
                if (!BRepLib::BuildCurves3d(e, kEdgeTol, GeomAbs_C1, 14, 30))
                    return failure<TopoDS_Face>("wrap: cannot build the 3D curve of a wrapped edge", ErrorCode::OperationFailed);
                edges.Append(e);
            }
            BRepBuilderAPI_MakeWire mw;
            mw.Add(edges);
            if (!mw.IsDone()) return failure<TopoDS_Face>("wrap: the wrapped edges do not form a wire", ErrorCode::OperationFailed);
            wires.push_back(mw.Wire());
        }
        if (wires.empty()) return failure<TopoDS_Face>("wrap: the sketch region has no boundary");
        // Outer wire: the largest area, counter-clockwise in the parameter space; holes clockwise.
        std::size_t outer = 0;
        std::vector<double> areas;
        for (std::size_t i = 0; i < wires.size(); ++i) {
            areas.push_back(uvArea(wires[i], I.surf));
            if (std::abs(areas[i]) > std::abs(areas[outer])) outer = i;
        }
        for (std::size_t i = 0; i < wires.size(); ++i) {
            const bool wantPositive = i == outer;
            if ((areas[i] > 0) != wantPositive) wires[i] = TopoDS::Wire(wires[i].Reversed());
        }
        BRepBuilderAPI_MakeFace mk(I.surf, wires[outer], true);
        for (std::size_t i = 0; i < wires.size(); ++i)
            if (i != outer) mk.Add(wires[i]);
        if (!mk.IsDone()) return failure<TopoDS_Face>("wrap: cannot make a face on the surface", ErrorCode::OperationFailed);
        TopoDS_Face face = mk.Face();
        BRepLib::SameParameter(face, kEdgeTol);
        if (!BRepCheck_Analyzer(face).IsValid()) {
            ShapeFix_Shape fix(face);
            fix.Perform();
            face = TopoDS::Face(fix.Shape());
            if (!BRepCheck_Analyzer(face).IsValid())
                return failure<TopoDS_Face>("wrap: the wrapped region is not a valid face (the sketch is wider than the surface or touches itself)", ErrorCode::OperationFailed);
        }
        if (I.face.Orientation() == TopAbs_REVERSED) face.Reverse();
        return face;
    } catch (const Standard_Failure& f) {
        return failure<TopoDS_Face>(std::string("wrap: ") + f.what(), ErrorCode::OperationFailed);
    }
}

// ---------------------------------------------------------------------------------------------
// Relief
// ---------------------------------------------------------------------------------------------

namespace {

bool isPlanar(const TopoDS_Face& f) { return BRepAdaptor_Surface(f, false).GetType() == GeomAbs_Plane; }

// Outward unit normal of a planar face (orientation honoured).
gp_Dir planeNormal(const TopoDS_Face& f) {
    BRepAdaptor_Surface a(f, false);
    gp_Dir n = a.Plane().Axis().Direction();
    if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
    return n;
}

Result<TopoDS_Shape> oneRelief(const TopoDS_Face& f, double signedDepth) {
    if (isPlanar(f)) {
        const gp_Vec v(planeNormal(f).XYZ() * signedDepth);
        BRepPrimAPI_MakePrism prism(f, v);
        if (!prism.IsDone()) return failure<TopoDS_Shape>("emboss: cannot extrude a region", ErrorCode::OperationFailed);
        return prism.Shape();
    }
    return thickenFacesToSolid({f}, signedDepth);
}

}  // namespace

Result<TopoDS_Shape> reliefTool(const std::vector<TopoDS_Face>& faces, double signedDepth) {
    if (faces.empty()) return failure<TopoDS_Shape>("emboss: no regions");
    std::vector<TopoDS_Shape> solids;
    for (std::size_t i = 0; i < faces.size(); ++i) {
        auto s = oneRelief(faces[i], signedDepth);
        if (!s) return failure<TopoDS_Shape>("emboss (region " + std::to_string(i + 1) + "): " + s.error().message, s.error().code);
        solids.push_back(s.value());
    }
    return compoundOf(solids);
}

Result<FeatureResult> emboss(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, const TopoDS_Face& support,
                             const EmbossParams& params) {
    using R = Result<FeatureResult>;
    if (target.IsNull()) return failure<FeatureResult>("emboss needs an existing body");
    if (!(params.depth > 0.0) || !std::isfinite(params.depth)) return failure<FeatureResult>("emboss: the depth must be a positive number");
    if (faces.empty()) return failure<FeatureResult>("emboss: the source has no regions");
    const double sign = (params.engrave ? -1.0 : 1.0) * (params.reversed ? -1.0 : 1.0);
    const double signedDepth = sign * params.depth;
    // Flat regions: onto the plane of the planar support face, normals outward.
    std::vector<TopoDS_Face> use;
    for (const TopoDS_Face& f : faces) {
        if (!support.IsNull() && isPlanar(support) && isPlanar(f)) {
            const gp_Dir n = planeNormal(support);
            const gp_Dir fn = planeNormal(f);
            if (std::abs(n.Dot(fn)) < 1.0 - 1e-9)
                return failure<FeatureResult>("emboss: the plane of the sketch is not parallel to the planar face; sketch on the face or wrap the sketch");
            BRepAdaptor_Surface sa(support, false), fa(f, false);
            const double d = gp_Vec(fa.Plane().Location(), sa.Plane().Location()).Dot(gp_Vec(n));
            TopoDS_Shape moved = f;
            if (std::abs(d) > 1e-9) {
                gp_Trsf t;
                t.SetTranslation(gp_Vec(n) * d);
                moved = BRepBuilderAPI_Transform(f, t, true).Shape();
            }
            TopoDS_Face mf = TopoDS::Face(moved);
            if (fn.Dot(n) < 0) mf.Reverse();
            use.push_back(mf);
        } else {
            use.push_back(f);
        }
    }
    std::vector<TopoDS_Shape> solids;
    for (std::size_t i = 0; i < use.size(); ++i) {
        auto s = oneRelief(use[i], signedDepth);
        if (!s) return failure<FeatureResult>("emboss (region " + std::to_string(i + 1) + "): " + s.error().message, s.error().code);
        solids.push_back(s.value());
    }
    const TopoDS_Shape tool = compoundOf(solids);
    const FeatureMode mode = signedDepth > 0 ? FeatureMode::Boss : FeatureMode::Cut;
    auto applied = applyTool(mode, target, tool, newHistory(), {});
    if (!applied) return applied.error();
    FeatureResult res = std::move(applied).value();
    // Roles: the face of every region's tool that is away from the part.
    for (std::size_t i = 0; i < solids.size(); ++i) {
        for (TopExp_Explorer fx(solids[i], TopAbs_FACE); fx.More(); fx.Next()) {
            GProp_GProps g;
            BRepGProp::SurfaceProperties(fx.Current(), g);
            const gp_Pnt c = g.CentreOfMass();
            double dist = 0.0;
            if (!support.IsNull()) {
                GeomAPI_ProjectPointOnSurf pr(c, BRep_Tool::Surface(support));
                if (pr.NbPoints() > 0) dist = pr.LowerDistance();
            }
            if (dist > 0.75 * params.depth) res.roles.emplace_back(fx.Current(), (params.engrave ? "Floor.R" : "Top.R") + std::to_string(i + 1));
        }
    }
    return res;
}

}  // namespace bendcore::modeling
