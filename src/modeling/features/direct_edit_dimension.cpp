// Dimension between faces with a change (a synchronous dimension, docs/modeling/DIRECT_EDIT.md).

#include "direct_edit_internal.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Sphere.hxx>

#include <algorithm>
#include <cmath>
#include <deque>

namespace bendcore::modeling {

using namespace direct;

namespace {

constexpr double kPi = 3.14159265358979323846;

// What a face contributes to a measure: a plane, an axis (cylinder, cone) or a point (sphere).
struct Datum {
    enum class Type { Plane, Axis, Point } type = Type::Plane;
    gp_Pnt origin;
    gp_Dir dir = gp_Dir(0, 0, 1);  // plane normal (unoriented) or axis direction
};

std::optional<Datum> datumOf(const TopoDS_Face& f) {
    BRepAdaptor_Surface s(f, false);
    Datum d;
    switch (s.GetType()) {
        case GeomAbs_Plane:
            d.type = Datum::Type::Plane;
            d.origin = s.Plane().Location();
            d.dir = s.Plane().Axis().Direction();
            return d;
        case GeomAbs_Cylinder:
            d.type = Datum::Type::Axis;
            d.origin = s.Cylinder().Location();
            d.dir = s.Cylinder().Axis().Direction();
            return d;
        case GeomAbs_Cone:
            d.type = Datum::Type::Axis;
            d.origin = s.Cone().Apex();
            d.dir = s.Cone().Axis().Direction();
            return d;
        case GeomAbs_Sphere:
            d.type = Datum::Type::Point;
            d.origin = s.Sphere().Location();
            return d;
        default: return std::nullopt;
    }
}

double offsetAlong(const gp_Pnt& from, const gp_Pnt& to, const gp_Dir& d) { return gp_Vec(from, to).Dot(gp_Vec(d)); }

// Unit vector from the datum `a` to the datum `b` along which their distance is measured, and the distance.
Result<std::pair<gp_Vec, double>> distanceBetween(const Datum& a, const Datum& b) {
    using R = Result<std::pair<gp_Vec, double>>;
    using T = Datum::Type;
    auto perpendicular = [](const gp_Pnt& p, const Datum& axis) {
        const gp_Vec v(axis.origin, p);
        return v - gp_Vec(axis.dir) * v.Dot(gp_Vec(axis.dir));
    };
    if (a.type == T::Plane && b.type == T::Plane) {
        if (!a.dir.IsParallel(b.dir, 1e-6)) return R::failure(ErrorCode::InvalidInput, "the planes are not parallel: measure an angle");
        const double w = offsetAlong(a.origin, b.origin, a.dir);
        const double s = w >= 0 ? 1.0 : -1.0;
        return std::make_pair(gp_Vec(a.dir) * s, std::abs(w));
    }
    if (a.type == T::Plane && b.type != T::Plane) {
        if (b.type == T::Axis && std::abs(a.dir.Dot(b.dir)) > 1e-6) return R::failure(ErrorCode::Unsupported, "the axis is not parallel to the plane");
        const double w = offsetAlong(a.origin, b.origin, a.dir);
        return std::make_pair(gp_Vec(a.dir) * (w >= 0 ? 1.0 : -1.0), std::abs(w));
    }
    if (a.type != T::Plane && b.type == T::Plane) {
        if (a.type == T::Axis && std::abs(a.dir.Dot(b.dir)) > 1e-6) return R::failure(ErrorCode::Unsupported, "the axis is not parallel to the plane");
        const double w = offsetAlong(a.origin, b.origin, b.dir);
        // From the axis toward the plane.
        return std::make_pair(gp_Vec(b.dir) * (w >= 0 ? 1.0 : -1.0), std::abs(w));
    }
    if (a.type == T::Axis && b.type == T::Axis) {
        if (!a.dir.IsParallel(b.dir, 1e-6)) return R::failure(ErrorCode::Unsupported, "the axes are not parallel");
        const gp_Vec v = perpendicular(b.origin, a);
        if (v.Magnitude() < 1e-9) return R::failure(ErrorCode::InvalidInput, "the axes coincide: the distance is zero");
        return std::make_pair(v.Normalized(), v.Magnitude());
    }
    if (a.type == T::Axis && b.type == T::Point) {
        const gp_Vec v = perpendicular(b.origin, a);
        if (v.Magnitude() < 1e-9) return R::failure(ErrorCode::InvalidInput, "the centre lies on the axis: the distance is zero");
        return std::make_pair(v.Normalized(), v.Magnitude());
    }
    if (a.type == T::Point && b.type == T::Axis) {
        const gp_Vec v = perpendicular(a.origin, b);
        if (v.Magnitude() < 1e-9) return R::failure(ErrorCode::InvalidInput, "the centre lies on the axis: the distance is zero");
        return std::make_pair(v.Normalized() * -1.0, v.Magnitude());
    }
    const gp_Vec v(a.origin, b.origin);
    if (v.Magnitude() < 1e-9) return R::failure(ErrorCode::InvalidInput, "the centres coincide: the distance is zero");
    return std::make_pair(v.Normalized(), v.Magnitude());
}

// Interior angle of two planar faces and the line where the planes meet.
struct AngleInfo {
    double interior = 0.0;
    gp_Ax1 line;
    gp_Dir nA, nB;  // outward normals
};

Result<AngleInfo> angleBetween(const TopoDS_Face& a, const TopoDS_Face& b) {
    using R = Result<AngleInfo>;
    auto pa = planeOf(a), pb = planeOf(b);
    if (!pa || !pb) return R::failure(ErrorCode::Unsupported, "an angle is measured between planar faces");
    auto na = normalOf(a), nb = normalOf(b);
    if (!na || !nb) return R::failure(ErrorCode::InvalidInput, "the face has no defined normal");
    const gp_Dir ua = pa->Axis().Direction(), ub = pb->Axis().Direction();
    if (ua.IsParallel(ub, 1e-7)) return R::failure(ErrorCode::InvalidInput, "the planes are parallel: measure a distance");
    AngleInfo out;
    out.nA = *na;
    out.nB = *nb;
    out.interior = kPi - std::acos(std::max(-1.0, std::min(1.0, na->Dot(*nb))));
    const gp_Vec d = gp_Vec(ua).Crossed(gp_Vec(ub));
    const double c = ua.Dot(ub);
    const double ha = gp_Vec(gp_Pnt(0, 0, 0), pa->Location()).Dot(gp_Vec(ua));
    const double hb = gp_Vec(gp_Pnt(0, 0, 0), pb->Location()).Dot(gp_Vec(ub));
    const double den = 1.0 - c * c;
    const gp_Vec p = gp_Vec(ua) * ((ha - hb * c) / den) + gp_Vec(ub) * ((hb - ha * c) / den);
    out.line = gp_Ax1(gp_Pnt(p.X(), p.Y(), p.Z()), gp_Dir(d));
    return out;
}

bool smoothEdge(const TopoDS_Edge& e, const TopoDS_Face& a, const TopoDS_Face& b) {
    try {
        BRepAdaptor_Curve c(e);
        const gp_Pnt p = c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
        auto na = detail::outwardNormal(a, p), nb = detail::outwardNormal(b, p);
        return na && nb && na->Dot(*nb) > 1.0 - 1e-6;
    } catch (const Standard_Failure&) {
        return false;
    }
}

}  // namespace

Result<double> measureFaces(const TopoDS_Face& a, const TopoDS_Face& b, DimensionKind kind) {
    if (a.IsNull() || b.IsNull()) return Error{ErrorCode::InvalidInput, "two faces are needed"};
    try {
        if (kind == DimensionKind::Angle) {
            auto ang = angleBetween(a, b);
            if (!ang) return ang.error();
            return ang.value().interior;
        }
        auto da = datumOf(a), db = datumOf(b);
        if (!da || !db) return Error{ErrorCode::Unsupported, "a distance is measured between planes, cylinders, cones and spheres"};
        auto d = distanceBetween(*da, *db);
        if (!d) return d.error();
        return d.value().second;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, detail::occtMessage("measure of faces", e.what())};
    }
}

Result<FeatureResult> setFaceDimension(const TopoDS_Shape& target, const TopoDS_Face& fixed, const TopoDS_Face& moved,
                                       const FaceDimensionParams& params, DirectEditReport* report) {
    using R = Result<FeatureResult>;
    if (!std::isfinite(params.value)) return R::failure(ErrorCode::InvalidInput, "the dimension value must be a number");
    if (params.kind == DimensionKind::Distance && !(params.value > 0.0))
        return R::failure(ErrorCode::InvalidInput, "the distance must be positive");
    if (params.kind == DimensionKind::Angle && !(params.value > 1e-6 && params.value < kPi - 1e-6))
        return R::failure(ErrorCode::InvalidInput, "the angle must lie between 0 and 180 degrees");
    if (fixed.IsSame(moved)) return R::failure(ErrorCode::InvalidInput, "choose two different faces");
    auto scope = scopeOf(target, {fixed, moved});
    if (!scope) return scope.error();
    const TopoDS_Shape& body = scope.value().body;
    try {
        auto current = measureFaces(fixed, moved, params.kind);
        if (!current) return R::failure(current.error().code, current.error().message);
        const double delta = params.value - current.value();
        if (std::abs(delta) < 1e-9) return R::failure(ErrorCode::InvalidInput, "the dimension already has this value");
        // The faces that move: the second face and what the rules add.
        std::vector<TopoDS_Face> group{moved};
        const EdgeFaces map = edgeFaces(body);
        if (params.keepParallel && planeOf(moved)) {
            auto nm = normalOf(moved);
            for (const auto& f : facesOf(body))
                if (!f.IsSame(fixed) && sameSurface(f, moved)) {
                    auto nf = normalOf(f);
                    if (nm && nf && nf->Dot(*nm) > 0.5) addUnique(group, f);
                }
        }
        if (params.keepCoaxial) {
            if (auto ax = axisOf(moved))
                for (const auto& f : facesOf(body))
                    if (!f.IsSame(fixed))
                        if (auto fa = axisOf(f); fa && sameAxis(*fa, *ax)) addUnique(group, f);
        }
        if (params.keepTangent) {
            std::deque<TopoDS_Face> queue(group.begin(), group.end());
            while (!queue.empty() && group.size() < 64) {
                const TopoDS_Face f = queue.front();
                queue.pop_front();
                for (TopExp_Explorer ex(f, TopAbs_EDGE); ex.More(); ex.Next()) {
                    if (!map.Contains(ex.Current())) continue;
                    for (const auto& g : map.FindFromKey(ex.Current())) {
                        const TopoDS_Face gf = TopoDS::Face(g);
                        if (gf.IsSame(f) || gf.IsSame(fixed) || inList(group, gf)) continue;
                        if (smoothEdge(TopoDS::Edge(ex.Current()), f, gf)) {
                            group.push_back(gf);
                            queue.push_back(gf);
                        }
                    }
                }
            }
        }
        // A hole or a boss moves with its floor or cap: the elements that share a face with the group join it.
        for (const auto& el : recognizeElements(body)) {
            if (el.kind != RecognizedKind::Hole && el.kind != RecognizedKind::Boss) continue;
            const bool touches = std::any_of(el.faces.begin(), el.faces.end(), [&](const TopoDS_Face& f) { return inList(group, f); });
            if (touches)
                for (const auto& f : el.faces) addUnique(group, f);
        }
        if (inList(group, fixed)) return R::failure(ErrorCode::InvalidInput, "the rules would move the fixed face");
        gp_Trsf motion;
        if (params.kind == DimensionKind::Distance) {
            auto da = datumOf(fixed), db = datumOf(moved);
            auto d = distanceBetween(*da, *db);
            // The measure direction runs from the fixed datum to the moved one: a longer distance moves away.
            const gp_Vec dir = d.value().first;
            motion.SetTranslation(dir * delta);
        } else {
            auto ang = angleBetween(fixed, moved);
            if (!ang) return R::failure(ang.error().code, ang.error().message);
            const AngleInfo& ai = ang.value();
            // The sign that gives the wanted interior angle.
            double sign = 1.0;
            for (double s : {1.0, -1.0}) {
                gp_Trsf t;
                t.SetRotation(ai.line, s * delta);
                const gp_Dir nb = ai.nB.Transformed(t);
                const double interior = kPi - std::acos(std::max(-1.0, std::min(1.0, ai.nA.Dot(nb))));
                if (std::abs(interior - params.value) < 1e-7) {
                    sign = s;
                    break;
                }
            }
            motion.SetRotation(ai.line, sign * delta);
        }
        auto res = moveFaces(target, group, motion, report);
        if (!res) return res;
        // Check the new value on the images of the two faces.
        auto image = [&](const TopoDS_Face& f) -> TopoDS_Face {
            const auto& mod = res.value().history->Modified(f);
            if (!mod.IsEmpty()) return TopoDS::Face(mod.First());
            return f;
        };
        auto after = measureFaces(image(fixed), image(moved), params.kind);
        const double tol = params.kind == DimensionKind::Angle ? 1e-6 : 1e-5 * std::max(1.0, params.value);
        if (!after || std::abs(after.value() - params.value) > tol) {
            if (report) report->faces = {fixed, moved};
            return R::failure(ErrorCode::OperationFailed, "the new dimension value was not reached");
        }
        return res;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("dimension between faces", e.what()));
    }
}

}  // namespace bendcore::modeling
