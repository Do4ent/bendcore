// Отверстие: простое, цековка, зенковка; глухое и сквозное (docs/modeling/FEATURES.md, раздел 4).
// Все отверстия строятся профилем вращения profiledHole (docs/modeling/HOLES.md).

#include "feature_common.hpp"
#include "hole_internal.hpp"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Tool.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLib_IsPlanarSurface.hxx>
#include <Geom_Surface.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Ax2.hxx>
#include <gp_Pln.hxx>

#include <cmath>
#include <utility>
#include <vector>

namespace bendcore::modeling {

using namespace detail;

namespace {

bool pos(double v) { return std::isfinite(v) && v > 0.0; }

// Внешняя (из материала) нормаль грани тела в точке на ней.
Result<gp_Dir> surfaceOutwardNormal(const TopoDS_Face& placed, const gp_Pnt& point) {
    const opencascade::handle<Geom_Surface> surf = BRep_Tool::Surface(placed);
    if (surf.IsNull()) return Error{ErrorCode::InvalidInput, "hole face has no surface"};
    GeomAPI_ProjectPointOnSurf proj(point, surf);
    if (proj.NbPoints() == 0) return Error{ErrorCode::OperationFailed, "hole point cannot be projected on the face surface"};
    double u = 0.0, v = 0.0;
    proj.LowerDistanceParameters(u, v);
    gp_Pnt p;
    gp_Vec du, dv;
    surf->D1(u, v, p, du, dv);
    const gp_Vec n = du.Crossed(dv);
    if (n.Magnitude() < 1e-12) return Error{ErrorCode::InvalidInput, "hole face surface is singular at the point"};
    gp_Dir out(n);
    if (placed.Orientation() == TopAbs_REVERSED) out.Reverse();
    return out;
}

}  // namespace

Result<FeatureResult> profiledHole(const TopoDS_Shape& target, const TopoDS_Face& face, const gp_Pnt& point,
                                   const HoleProfileBuilder& profile, const std::optional<gp_Dir>& direction) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (face.IsNull()) return Error{ErrorCode::InvalidInput, "hole face is null"};
    try {
        // Грань в составе тела (с её ориентацией).
        TopoDS_Face placed;
        for (TopExp_Explorer ex(target, TopAbs_FACE); ex.More(); ex.Next())
            if (ex.Current().IsSame(face)) { placed = TopoDS::Face(ex.Current()); break; }
        if (placed.IsNull()) return Error{ErrorCode::InvalidInput, "hole face does not belong to the target body"};
        GeomLib_IsPlanarSurface planar(BRep_Tool::Surface(placed), 1e-7);
        if (!planar.IsPlanar()) return Error{ErrorCode::InvalidInput, "hole face is not planar"};
        const gp_Pln pln = planar.Plan();
        if (pln.Distance(point) > 1e-6) return Error{ErrorCode::InvalidInput, "hole point is not on the face plane"};
        BRepClass_FaceClassifier cls(placed, point, 1e-6);
        if (cls.State() != TopAbs_IN) return Error{ErrorCode::InvalidInput, "hole point is outside the face"};

        // Внешняя нормаль — параметрическая нормаль поверхности Du x Dv в точке с учётом
        // ориентации грани в теле. Ось gp_Pln с ней не совпадает у левой СК плоскости
        // (Du x Dv = -ось): торцы тел вращения, зеркальные грани, грани после булевых операций.
        auto outwardAt = surfaceOutwardNormal(placed, point);
        if (!outwardAt) return outwardAt.error();
        const gp_Dir outward = outwardAt.value();
        const gp_Dir dir = direction ? *direction : outward.Reversed();
        if (!(dir.Dot(outward) < -1e-6)) return Error{ErrorCode::InvalidInput, "hole direction must point into the material"};

        double lo, hi;
        projectionRange(target, point, dir, lo, hi);
        const double throughDepth = hi + 1.0 + 0.01 * boundingDiagonal({target});

        auto built = profile(throughDepth);
        if (!built) return built.error();
        std::vector<HoleProfilePoint> pts;
        for (const HoleProfilePoint& q : built.value()) {
            if (!std::isfinite(q.radius) || !std::isfinite(q.depth) || q.radius < 0.0)
                return Error{ErrorCode::InvalidInput, "hole profile point is not finite or has a negative radius"};
            if (!pts.empty() && std::abs(q.radius - pts.back().radius) < 1e-9 && std::abs(q.depth - pts.back().depth) < 1e-9) continue;
            if (!pts.empty() && q.depth < pts.back().depth - 1e-9)
                return Error{ErrorCode::InvalidInput, "hole profile must not go back towards the face"};
            pts.push_back(q);
        }
        if (pts.size() < 3 || pts.front().radius != 0.0 || pts.front().depth != 0.0 || pts.back().radius != 0.0)
            return Error{ErrorCode::InvalidInput, "hole profile must start on the axis at the face and end on the axis"};

        const gp_Ax2 frame(point, dir);
        const gp_Vec x(frame.XDirection()), z(dir);
        BRepBuilderAPI_MakePolygon poly;
        std::vector<std::pair<TopoDS_Edge, std::string>> segments;  // ребро профиля и роль его грани вращения
        poly.Add(point.Translated(x * pts.front().radius + z * pts.front().depth));
        for (std::size_t i = 1; i < pts.size(); ++i) {
            poly.Add(point.Translated(x * pts[i].radius + z * pts[i].depth));
            if (!poly.Added()) return Error{ErrorCode::InvalidInput, "hole profile has coincident points"};
            if (pts[i].radius > 0.0 || pts[i - 1].radius > 0.0) segments.emplace_back(poly.Edge(), pts[i].role);
        }
        poly.Close();
        if (!poly.IsDone()) return Error{ErrorCode::OperationFailed, "hole profile polygon failed"};
        BRepBuilderAPI_MakeFace mf(poly.Wire(), true);
        if (!mf.IsDone()) return Error{ErrorCode::OperationFailed, "hole profile face failed"};
        BRepPrimAPI_MakeRevol rev(mf.Face(), gp_Ax1(point, dir), false);
        if (!rev.IsDone()) return Error{ErrorCode::OperationFailed, "hole tool revolve failed"};
        const TopoDS_Shape tool = rev.Shape();

        auto applied = detail::applyTool(FeatureMode::Cut, target, tool, History(), {});
        if (!applied) return applied.error();
        FeatureResult out = std::move(applied).value();
        // Грани отверстия построены «из» грани размещения.
        ShapeMap resFaces;
        TopExp::MapShapes(out.shape, TopAbs_FACE, resFaces);
        ShapeMap toolFaces;
        TopExp::MapShapes(tool, TopAbs_FACE, toolFaces);
        for (int i = 1; i <= toolFaces.Extent(); ++i) {
            if (resFaces.Contains(toolFaces(i))) {
                out.history->AddGenerated(placed, toolFaces(i));
                continue;
            }
            for (const TopoDS_Shape& img : out.history->Modified(toolFaces(i)))
                if (resFaces.Contains(img)) out.history->AddGenerated(placed, img);
        }
        // Роли граней инструмента. Цилиндры и конусы - образы отрезков профиля при вращении; кольца и
        // круги (отрезок перпендикулярен оси) OCCT образом ребра не отдаёт - они опознаются по
        // глубине плоскости и площади pi*|r1^2 - r2^2|.
        for (std::size_t i = 1; i < pts.size(); ++i) {
            const HoleProfilePoint& a = pts[i - 1];
            const HoleProfilePoint& b = pts[i];
            if (b.role.empty() || (a.radius == 0.0 && b.radius == 0.0)) continue;
            if (std::abs(a.depth - b.depth) > 1e-9) continue;
            const double want = M_PI * std::abs(a.radius * a.radius - b.radius * b.radius);
            for (int f = 1; f <= toolFaces.Extent(); ++f) {
                const TopoDS_Face& tf = TopoDS::Face(toolFaces(f));
                BRepAdaptor_Surface sa(tf, false);
                if (sa.GetType() != GeomAbs_Plane) continue;
                GProp_GProps g;
                BRepGProp::SurfaceProperties(tf, g);
                const double along = gp_Vec(point, g.CentreOfMass()).Dot(z);
                if (std::abs(along - a.depth) > 1e-6 || std::abs(g.Mass() - want) > 1e-6 * std::max(1.0, want)) continue;
                out.roles.emplace_back(tf, b.role);
                break;
            }
        }
        for (const auto& [edge, role] : segments) {
            if (role.empty()) continue;
            for (const TopoDS_Shape& g : rev.Generated(edge))
                if (g.ShapeType() == TopAbs_FACE && toolFaces.Contains(g)) out.roles.emplace_back(g, role);
        }
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("hole", e.what())};
    }
}

namespace detail {

std::vector<TopoDS_Face> toolFaceImages(const FeatureResult& result, const TopoDS_Shape& toolFace) {
    std::vector<TopoDS_Face> out;
    ShapeMap resFaces;
    TopExp::MapShapes(result.shape, TopAbs_FACE, resFaces);
    if (resFaces.Contains(toolFace)) {
        out.push_back(TopoDS::Face(resFaces(resFaces.FindIndex(toolFace))));
        return out;
    }
    for (const TopoDS_Shape& img : result.history->Modified(toolFace))
        if (img.ShapeType() == TopAbs_FACE && resFaces.Contains(img)) out.push_back(TopoDS::Face(img));
    return out;
}

}  // namespace detail

Result<FeatureResult> hole(const TopoDS_Shape& target, const TopoDS_Face& face, const gp_Pnt& point,
                           const HoleParams& p, const std::optional<gp_Dir>& direction) {
    if (!pos(p.diameter)) return Error{ErrorCode::InvalidInput, "hole diameter must be > 0"};
    if (p.end == HoleEnd::Blind && !pos(p.depth)) return Error{ErrorCode::InvalidInput, "hole depth must be > 0"};
    const bool point118 = p.end == HoleEnd::Blind && p.drillPoint;
    if (point118 && !(std::isfinite(p.drillPointAngle) && p.drillPointAngle > 0.0 && p.drillPointAngle < M_PI))
        return Error{ErrorCode::InvalidInput, "drill point angle must be in (0, pi)"};
    const double r = p.diameter / 2;
    if (p.type == HoleType::Counterbore) {
        if (!(pos(p.counterboreDiameter) && p.counterboreDiameter > p.diameter))
            return Error{ErrorCode::InvalidInput, "counterbore diameter must exceed the hole diameter"};
        if (!pos(p.counterboreDepth)) return Error{ErrorCode::InvalidInput, "counterbore depth must be > 0"};
        if (p.end == HoleEnd::Blind && p.counterboreDepth >= p.depth)
            return Error{ErrorCode::InvalidInput, "counterbore depth must be less than the hole depth"};
    }
    double csinkDepth = 0.0;
    if (p.type == HoleType::Countersink) {
        if (!(pos(p.countersinkDiameter) && p.countersinkDiameter > p.diameter))
            return Error{ErrorCode::InvalidInput, "countersink diameter must exceed the hole diameter"};
        if (!(std::isfinite(p.countersinkAngle) && p.countersinkAngle > 0.0 && p.countersinkAngle < M_PI))
            return Error{ErrorCode::InvalidInput, "countersink angle must be in (0, pi)"};
        csinkDepth = (p.countersinkDiameter - p.diameter) / 2 / std::tan(p.countersinkAngle / 2);
        if (p.end == HoleEnd::Blind && csinkDepth >= p.depth)
            return Error{ErrorCode::InvalidInput, "countersink is deeper than the hole"};
    }
    auto builder = [&](double throughDepth) -> Result<std::vector<HoleProfilePoint>> {
        const double depth = p.end == HoleEnd::Through ? throughDepth : p.depth;
        // Полупрофиль (радиус, глубина) по ходу сверления.
        std::vector<HoleProfilePoint> rz;
        rz.push_back({0.0, 0.0, ""});
        switch (p.type) {
            case HoleType::Simple: rz.push_back({r, 0.0, "Top"}); break;
            case HoleType::Counterbore:
                rz.push_back({p.counterboreDiameter / 2, 0.0, "Top"});
                rz.push_back({p.counterboreDiameter / 2, p.counterboreDepth, "CounterboreWall"});
                rz.push_back({r, p.counterboreDepth, "CounterboreFloor"});
                break;
            case HoleType::Countersink:
                rz.push_back({p.countersinkDiameter / 2, 0.0, "Top"});
                rz.push_back({r, csinkDepth, "Countersink"});
                break;
        }
        rz.push_back({r, depth, "Wall"});
        if (point118) rz.push_back({0.0, depth + r / std::tan(p.drillPointAngle / 2), "Tip"});
        else rz.push_back({0.0, depth, "Bottom"});
        return rz;
    };
    return profiledHole(target, face, point, builder, direction);
}

}  // namespace bendcore::modeling
