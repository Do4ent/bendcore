// Массивы уровня 2: по кривой, заполнение области, по таблице (docs/modeling/PATTERNS_LEVEL2.md).
// Выбор экземпляров и применение к телу — pattern.cpp.

#include <bendcore/modeling/pattern_level2.hpp>

#include "feature_common.hpp"

#include <BRepAdaptor_CompCurve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GCPnts_UniformAbscissa.hxx>
#include <GProp_GProps.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Standard_Failure.hxx>
#include <TopAbs.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Mat.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace detail;

namespace {

constexpr double kPi = 3.14159265358979323846;

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

struct Frame {
    gp_Vec x, y, z;
};

// Поворот, переводящий рамку from в рамку to: R = To * From^T.
gp_Quaternion rotationBetween(const Frame& from, const Frame& to) {
    const gp_Mat f(from.x.XYZ(), from.y.XYZ(), from.z.XYZ());
    const gp_Mat t(to.x.XYZ(), to.y.XYZ(), to.z.XYZ());
    gp_Mat r = t.Multiplied(f.Transposed());
    gp_Quaternion q;
    q.SetMatrix(r);
    return q;
}

gp_Vec reflect(const gp_Vec& v, const gp_Vec& axis, double axisSquared) {
    return v - axis * (2.0 / axisSquared * v.Dot(axis));
}

// Рамки минимального вращения вдоль точек (двойное отражение): t[i] — касательные, r0 — начальный
// вектор, перпендикулярный t[0].
std::vector<gp_Vec> transportedNormals(const std::vector<gp_Pnt>& pts, const std::vector<gp_Vec>& tangents, gp_Vec r0) {
    std::vector<gp_Vec> r(pts.size());
    r[0] = r0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const gp_Vec v1(pts[i], pts[i + 1]);
        const double c1 = v1.SquareMagnitude();
        if (c1 < 1e-24) {
            r[i + 1] = r[i];
            continue;
        }
        const gp_Vec rL = reflect(r[i], v1, c1);
        const gp_Vec tL = reflect(tangents[i], v1, c1);
        const gp_Vec v2 = tangents[i + 1] - tL;
        const double c2 = v2.SquareMagnitude();
        r[i + 1] = c2 < 1e-24 ? rL : reflect(rL, v2, c2);
    }
    return r;
}

// Внешняя нормаль грани в точке, ближайшей к p; dist — расстояние от p до поверхности.
bool faceNormalAt(const TopoDS_Face& face, const gp_Pnt& p, gp_Vec& normal, double& dist) {
    const opencascade::handle<Geom_Surface> surf = BRep_Tool::Surface(face);
    if (surf.IsNull()) return false;
    GeomAPI_ProjectPointOnSurf proj(p, surf);
    if (proj.NbPoints() < 1) return false;
    double u = 0, v = 0;
    proj.LowerDistanceParameters(u, v);
    dist = proj.LowerDistance();
    GeomLProp_SLProps props(surf, u, v, 1, 1e-9);
    if (!props.IsNormalDefined()) return false;
    gp_Dir n = props.Normal();
    if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
    normal = gp_Vec(n);
    return true;
}

}  // namespace

Result<double> pathLength(const std::vector<TopoDS_Edge>& path) {
    if (path.empty()) return invalid("path has no edges");
    try {
        BRepBuilderAPI_MakeWire mw;
        for (const TopoDS_Edge& e : path) mw.Add(e);
        if (!mw.IsDone()) return invalid("path edges do not form a connected chain");
        BRepAdaptor_CompCurve curve(mw.Wire());
        return GCPnts_AbscissaPoint::Length(curve);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("pathLength", e.what())};
    }
}

Result<std::vector<PointPlacement>> curvePlacements(const std::vector<TopoDS_Edge>& path, const CurvePatternParams& p) {
    using R = Result<std::vector<PointPlacement>>;
    if (path.empty()) return R::failure(ErrorCode::InvalidInput, "path has no edges");
    try {
        BRepBuilderAPI_MakeWire mw;
        for (const TopoDS_Edge& e : path) mw.Add(e);
        if (!mw.IsDone()) return R::failure(ErrorCode::InvalidInput, "path edges do not form a connected chain");
        const TopoDS_Wire wire = mw.Wire();
        BRepAdaptor_CompCurve curve(wire);
        const double u0 = curve.FirstParameter(), u1 = curve.LastParameter();
        const double length = GCPnts_AbscissaPoint::Length(curve);
        if (!(length > 1e-9)) return R::failure(ErrorCode::InvalidInput, "path has zero length");
        const bool closed = curve.Value(u0).Distance(curve.Value(u1)) < 1e-6 * std::max(1.0, length);
        if (!std::isfinite(p.offset) || p.offset < 0.0 || p.offset >= length)
            return R::failure(ErrorCode::InvalidInput, "offset " + std::to_string(p.offset) + " must be in [0, path length " +
                                                           std::to_string(length) + ")");

        // Параметры точек.
        std::vector<double> params;
        const double tol = 1e-9;
        double uStart = u0;
        if (p.offset > 0.0) {
            GCPnts_AbscissaPoint ap(curve, p.offset, u0);
            if (!ap.IsDone()) return R::failure(ErrorCode::OperationFailed, "offset along the path failed");
            uStart = ap.Parameter();
        }
        const double span = length - p.offset;  // длина от первой точки до конца
        if (p.spacing == CurveSpacing::Count) {
            if (p.count < (closed ? 1 : 2))
                return R::failure(ErrorCode::InvalidInput, closed ? "path pattern count must be >= 1" : "path pattern count must be >= 2");
            if (static_cast<std::size_t>(p.count) > kMaxPatternInstances)
                return R::failure(ErrorCode::InvalidInput, "path pattern has " + std::to_string(p.count) + " points, the limit is " +
                                                               std::to_string(kMaxPatternInstances));
            if (!closed || p.offset == 0.0) {
                // Весь отрезок [uStart, u1]: у замкнутой кривой точка конца совпадает с началом и отбрасывается.
                const int nb = closed ? p.count + 1 : p.count;
                GCPnts_UniformAbscissa ua;
                ua.Initialize(curve, nb, uStart, u1, tol);
                if (!ua.IsDone() || ua.NbPoints() != nb) return R::failure(ErrorCode::OperationFailed, "uniform points along the path failed");
                for (int i = 1; i <= p.count; ++i) params.push_back(ua.Parameter(i));
            } else {
                // Замкнутая кривая с отступом: шаг L / n, точки переходят через конец кривой.
                const double step = length / p.count;
                for (int i = 0; i < p.count; ++i) {
                    GCPnts_AbscissaPoint ap(curve, std::fmod(p.offset + step * i, length), u0);
                    if (!ap.IsDone()) return R::failure(ErrorCode::OperationFailed, "uniform points along the path failed");
                    params.push_back(ap.Parameter());
                }
            }
        } else {
            if (!(p.distance > 0.0) || !std::isfinite(p.distance))
                return R::failure(ErrorCode::InvalidInput, "path pattern distance must be positive");
            const double estimate = span / p.distance;
            if (estimate > static_cast<double>(kMaxPatternInstances))
                return R::failure(ErrorCode::InvalidInput, "path pattern would have about " + std::to_string(static_cast<long>(estimate)) +
                                                               " points, the limit is " + std::to_string(kMaxPatternInstances));
            if (!closed || p.offset == 0.0) {
                // OCCT adds the end of the range as a last point even when it is closer than the step
                // (and may move the last regular point onto it): keep the points that are a step apart.
                const int n = closed ? static_cast<int>(std::ceil(span / p.distance - 1e-9))
                                     : static_cast<int>(std::floor(span / p.distance + 1e-9)) + 1;
                GCPnts_UniformAbscissa ua;
                ua.Initialize(curve, p.distance, uStart, u1, tol);
                if (!ua.IsDone()) return R::failure(ErrorCode::OperationFailed, "uniform points along the path failed");
                for (int i = 1; i <= ua.NbPoints() && static_cast<int>(params.size()) < n; ++i) params.push_back(ua.Parameter(i));
                const double paramTol = 1e-9 * std::max(1.0, std::abs(u1 - u0));
                for (std::size_t i = 1; i < params.size(); ++i) {
                    GCPnts_AbscissaPoint ap(curve, p.distance, params[i - 1]);
                    if (ap.IsDone() && std::abs(ap.Parameter() - params[i]) > paramTol) params[i] = ap.Parameter();
                }
                while (static_cast<int>(params.size()) < n) {
                    GCPnts_AbscissaPoint ap(curve, p.distance, params.back());
                    if (!ap.IsDone()) return R::failure(ErrorCode::OperationFailed, "uniform points along the path failed");
                    params.push_back(ap.Parameter());
                }
            } else {
                const int n = static_cast<int>(std::floor(length / p.distance + 1e-9));
                for (int i = 0; i < n; ++i) {
                    GCPnts_AbscissaPoint ap(curve, std::fmod(p.offset + p.distance * i, length), u0);
                    if (!ap.IsDone()) return R::failure(ErrorCode::OperationFailed, "uniform points along the path failed");
                    params.push_back(ap.Parameter());
                }
            }
        }
        if (params.empty()) return R::failure(ErrorCode::InvalidInput, "path pattern has no points");

        std::vector<gp_Pnt> pts;
        std::vector<gp_Vec> tangents;
        for (double u : params) {
            gp_Pnt pt;
            gp_Vec d1;
            curve.D1(u, pt, d1);
            if (d1.Magnitude() < 1e-12) return R::failure(ErrorCode::InvalidInput, "path has a point with zero tangent");
            d1.Normalize();
            pts.push_back(pt);
            tangents.push_back(d1);
        }

        std::vector<PointPlacement> out(pts.size());
        for (std::size_t i = 0; i < pts.size(); ++i) out[i].point = pts[i];
        if (p.orientation == CurveOrientation::Translate) return out;

        std::vector<Frame> frames(pts.size());
        if (p.orientation == CurveOrientation::Tangent) {
            // Начальный вектор: нормаль кривой (вторая производная), иначе любой перпендикуляр.
            gp_Pnt pt;
            gp_Vec d1, d2;
            curve.D2(params.front(), pt, d1, d2);
            gp_Vec r0 = d2 - tangents[0] * d2.Dot(tangents[0]);
            if (r0.Magnitude() < 1e-9) {
                r0 = tangents[0].Crossed(gp_Vec(0, 0, 1));
                if (r0.Magnitude() < 1e-6) r0 = tangents[0].Crossed(gp_Vec(1, 0, 0));
            }
            r0.Normalize();
            const std::vector<gp_Vec> r = transportedNormals(pts, tangents, r0);
            for (std::size_t i = 0; i < pts.size(); ++i) {
                gp_Vec ri = r[i] - tangents[i] * r[i].Dot(tangents[i]);
                ri.Normalize();
                frames[i] = {tangents[i], ri, tangents[i].Crossed(ri)};
            }
        } else {
            if (p.normalFace.IsNull()) return R::failure(ErrorCode::InvalidInput, "orientation by the face normal needs a face");
            for (std::size_t i = 0; i < pts.size(); ++i) {
                gp_Vec n;
                double dist = 0.0;
                if (!faceNormalAt(p.normalFace, pts[i], n, dist))
                    return R::failure(ErrorCode::InvalidInput, "the face has no normal at path point " + std::to_string(i));
                if (dist > 1e-3)
                    return R::failure(ErrorCode::InvalidInput, "path point " + std::to_string(i) + " is " + std::to_string(dist) +
                                                                   " mm away from the face: the path must lie on it");
                gp_Vec x = tangents[i] - n * tangents[i].Dot(n);
                if (x.Magnitude() < 1e-6)
                    return R::failure(ErrorCode::InvalidInput, "the path is perpendicular to the face at point " + std::to_string(i));
                x.Normalize();
                frames[i] = {x, n.Crossed(x), n};
            }
        }
        for (std::size_t i = 0; i < pts.size(); ++i) out[i].rotation = rotationBetween(frames[0], frames[i]);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("curve pattern", e.what()));
    }
}

// ---------------------------------------------------------------- заполнение области

Result<FillResult> fillPlacements(const TopoDS_Face& face, const gp_Pnt& anchor, const FillPatternParams& p) {
    using R = Result<FillResult>;
    if (face.IsNull()) return R::failure(ErrorCode::InvalidInput, "fill pattern needs a face");
    if (!(p.pitch1 > 0.0) || !std::isfinite(p.pitch1)) return R::failure(ErrorCode::InvalidInput, "fill pitch must be positive");
    if (!(p.pitch2 >= 0.0) || !std::isfinite(p.pitch2)) return R::failure(ErrorCode::InvalidInput, "fill second pitch must not be negative");
    if (!(p.margin >= 0.0) || !std::isfinite(p.margin)) return R::failure(ErrorCode::InvalidInput, "fill margin must not be negative");
    try {
        BRepAdaptor_Surface surf(face, false);
        if (surf.GetType() != GeomAbs_Plane)
            return R::failure(ErrorCode::Unsupported, "fill pattern needs a planar face");
        const gp_Pln pln = surf.Plane();
        gp_Dir normal = pln.Axis().Direction();
        if (!pln.Position().Direct()) normal.Reverse();
        if (face.Orientation() == TopAbs_REVERSED) normal.Reverse();
        const gp_Pnt O3 = pln.Location();
        const gp_Dir ex = pln.Position().XDirection();
        const gp_Dir ey = normal.Crossed(ex);

        // Начало сетки в плоскости: проекция опорной точки или центр масс грани.
        gp_Pnt origin;
        if (p.originAtFaceCenter) {
            GProp_GProps props;
            BRepGProp::SurfaceProperties(face, props);
            origin = props.CentreOfMass();
        } else {
            origin = anchor.Translated(gp_Vec(normal) * gp_Vec(anchor, O3).Dot(gp_Vec(normal)));
        }
        const double ca = std::cos(p.angle), sa = std::sin(p.angle);
        const gp_Vec e1 = gp_Vec(ex) * ca + gp_Vec(ey) * sa;
        const gp_Vec e2 = gp_Vec(normal).Crossed(e1);

        // Радиус круга вокруг origin, покрывающего грань.
        double umin, umax, vmin, vmax;
        BRepTools::UVBounds(face, umin, umax, vmin, vmax);
        double reach = 0.0;
        const gp_Vec uAxis(pln.XAxis().Direction()), vAxis(pln.YAxis().Direction());
        for (double u : {umin, umax})
            for (double v : {vmin, vmax}) reach = std::max(reach, origin.Distance(O3.Translated(uAxis * u + vAxis * v)));

        const double pitch2 = p.pitch2 > 0.0 ? p.pitch2
                              : p.layout == FillLayout::Diamond ? p.pitch1 * std::sqrt(3.0) / 2.0
                                                                 : p.pitch1;
        std::vector<gp_Pnt> candidates;
        std::vector<double> candidateAngles;
        const double cap = static_cast<double>(kMaxPatternInstances) * 400.0;
        if (p.layout == FillLayout::Concentric) {
            const int rings = static_cast<int>(std::ceil(reach / p.pitch1)) + 1;
            double total = 1.0;
            for (int k = 1; k <= rings; ++k) total += 2.0 * kPi * k * p.pitch1 / pitch2;
            if (total > cap) return R::failure(ErrorCode::InvalidInput, "fill pitch is too small for the face");
            candidates.push_back(origin);
            candidateAngles.push_back(p.angle);
            for (int k = 1; k <= rings; ++k) {
                const double r = k * p.pitch1;
                const int n = static_cast<int>(std::floor(2.0 * kPi * r / pitch2 + 1e-9));
                for (int j = 0; j < n; ++j) {
                    const double a = p.angle + 2.0 * kPi * j / n;
                    candidates.push_back(origin.Translated(gp_Vec(ex) * (r * std::cos(a)) + gp_Vec(ey) * (r * std::sin(a))));
                    candidateAngles.push_back(a);
                }
            }
        } else {
            const int ni = static_cast<int>(std::ceil(reach / p.pitch1)) + 1;
            const int nj = static_cast<int>(std::ceil(reach / pitch2)) + 1;
            if ((2.0 * ni + 1.0) * (2.0 * nj + 1.0) > cap) return R::failure(ErrorCode::InvalidInput, "fill pitch is too small for the face");
            for (int j = -nj; j <= nj; ++j) {
                const double shift = p.layout == FillLayout::Diamond && (std::abs(j) % 2 == 1) ? 0.5 * p.pitch1 : 0.0;
                for (int i = -ni; i <= ni; ++i) {
                    candidates.push_back(origin.Translated(e1 * (i * p.pitch1 + shift) + e2 * (j * pitch2)));
                    candidateAngles.push_back(p.angle);
                }
            }
        }

        // Границы грани для расстояния до края.
        BRep_Builder bb;
        TopoDS_Compound edges;
        bb.MakeCompound(edges);
        for (TopExp_Explorer ex2(face, TopAbs_EDGE); ex2.More(); ex2.Next()) bb.Add(edges, ex2.Current());
        const double classTol = 1e-7;
        FillResult res;
        res.origin = origin;
        res.normal = normal;
        for (std::size_t k = 0; k < candidates.size(); ++k) {
            const gp_Pnt& c = candidates[k];
            BRepClass_FaceClassifier cls(face, c, classTol);
            const TopAbs_State st = cls.State();
            if (st == TopAbs_OUT || st == TopAbs_UNKNOWN) continue;
            if (st == TopAbs_ON && p.margin > classTol) continue;
            if (p.margin > classTol) {
                BRepExtrema_DistShapeShape dss(BRepBuilderAPI_MakeVertex(c).Vertex(), edges);
                if (!dss.IsDone() || dss.Value() < p.margin - 1e-9) continue;
            }
            PointPlacement pp;
            pp.point = c;
            if (p.layout == FillLayout::Concentric && p.radial) {
                pp.rotation = gp_Quaternion(gp_Vec(normal), candidateAngles[k] - p.angle);
            }
            res.points.push_back(pp);
            if (res.points.size() > kMaxPatternInstances)
                return R::failure(ErrorCode::InvalidInput, "fill pattern has more than " + std::to_string(kMaxPatternInstances) +
                                                               " instances: increase the pitch");
        }
        if (res.points.empty()) return R::failure(ErrorCode::InvalidInput, "no fill point lies inside the face with margin " +
                                                                              std::to_string(p.margin) + " mm");
        return res;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("fill pattern", e.what()));
    }
}

// ---------------------------------------------------------------- таблица

Result<std::vector<PointPlacement>> tablePlacements(const std::vector<std::array<double, 6>>& rows, bool relative,
                                                    const gp_Pnt& anchor) {
    using R = Result<std::vector<PointPlacement>>;
    if (rows.empty()) return R::failure(ErrorCode::InvalidInput, "point table has no rows");
    if (rows.size() > kMaxPatternInstances)
        return R::failure(ErrorCode::InvalidInput, "point table has " + std::to_string(rows.size()) + " rows, the limit is " +
                                                       std::to_string(kMaxPatternInstances));
    std::vector<PointPlacement> out;
    for (const auto& r : rows) {
        PointPlacement pp;
        pp.point = relative ? gp_Pnt(anchor.X() + r[0], anchor.Y() + r[1], anchor.Z() + r[2]) : gp_Pnt(r[0], r[1], r[2]);
        constexpr double kDeg = kPi / 180.0;
        gp_Quaternion q;
        q.SetEulerAngles(gp_Extrinsic_XYZ, r[3] * kDeg, r[4] * kDeg, r[5] * kDeg);
        pp.rotation = q;
        out.push_back(pp);
    }
    return out;
}

}  // namespace bendcore::modeling
