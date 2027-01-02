// Зацеп листового металла: добавление материала листа по контуру заподлицо с плоской стороной
// (docs/modeling/SHEET_METAL.md, раздел «Зацеп»).

#include "sheet_common.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Pln.hxx>

#include <cmath>

namespace bendcore::modeling {

using namespace sheet;

namespace {

// Margin along the axis by which a bend zone is extended: material adjoining the end of a bend counts
// as reaching it.
constexpr double kZoneMargin = 1e-3;

// Bend faces of a sheet of thickness t seen from the side face with the point `onFace` and the outward
// normal n: cylinders whose axis is not along n (a bend lies in the plane of the sheet), and cylinders
// along n that leave the slab of the sheet (bends of walls standing on it). Cylinders along n inside the
// slab are holes and rounded corners of the outline.
std::vector<TopoDS_Face> bendFaces(const TopoDS_Shape& body, const gp_Pnt& onFace, const gp_Dir& n, double t) {
    std::vector<TopoDS_Face> out;
    const double tol = 1e-6 * std::max(1.0, t);
    for (const TopoDS_Face& f : facesOf(body)) {
        BRepAdaptor_Surface s(f, false);
        if (s.GetType() != GeomAbs_Cylinder) continue;
        bool bend = !s.Cylinder().Axis().Direction().IsParallel(n, 1e-7);
        for (TopExp_Explorer ex(f, TopAbs_VERTEX); ex.More() && !bend; ex.Next()) {
            const double h = gp_Vec(onFace, BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()))).Dot(gp_Vec(n));
            bend = h > tol || h < -t - tol;
        }
        if (bend) out.push_back(f);
    }
    return out;
}

// The material of the bend behind a bend face: the sector of the ring of thickness t over the angular
// range of the face, extended along the axis by kZoneMargin.
TopoDS_Shape bendZone(const TopoDS_Face& face, double t) {
    BRepAdaptor_Surface s(face, false);
    const gp_Cylinder c = s.Cylinder();
    const gp_Vec X(c.Position().XDirection()), Y(c.Position().YDirection()), Z(c.Axis().Direction());
    double u0, u1, v0, v1;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    const double um = 0.5 * (u0 + u1);
    const bool outer = gp_Vec(faceNormal(face, um, 0.5 * (v0 + v1))).Dot(X * std::cos(um) + Y * std::sin(um)) > 0;
    const double rOut = outer ? c.Radius() : c.Radius() + t;
    const double rIn = outer ? std::max(0.0, c.Radius() - t) : c.Radius();
    const gp_Vec radial = X * std::cos(u0) + Y * std::sin(u0);
    const gp_Vec tangent = Y * std::cos(u0) - X * std::sin(u0);
    const gp_Vec axis = radial.Crossed(tangent);  // right-handed sweep from u0 towards u1
    const double start = axis.Dot(Z) > 0 ? v0 - kZoneMargin : v1 + kZoneMargin;
    const double height = v1 - v0 + 2 * kZoneMargin;
    const gp_Ax2 frame(c.Location().Translated(Z * start), gp_Dir(axis), gp_Dir(radial));
    const double angle = std::min(u1 - u0, 2 * M_PI);
    TopoDS_Shape zone = BRepPrimAPI_MakeCylinder(frame, rOut, height, angle).Shape();
    if (rIn > 1e-9) zone = BRepAlgoAPI_Cut(zone, BRepPrimAPI_MakeCylinder(frame, rIn, height, angle).Shape()).Shape();
    return zone;
}

bool overlapsBend(const TopoDS_Shape& tool, const TopoDS_Shape& body, const gp_Pnt& onFace, const gp_Dir& n, double t) {
    for (const TopoDS_Face& f : bendFaces(body, onFace, n, t)) {
        BRepAlgoAPI_Common common(tool, bendZone(f, t));
        if (!common.IsDone()) throw Standard_Failure("intersection of the tab with a bend zone failed");
        if (volumeOf(common.Shape()) > 1e-6) return true;
    }
    return false;
}

bool inside(const TopoDS_Shape& body, const gp_Pnt& p) {
    BRepClass3d_SolidClassifier c(body, p, 1e-7);
    return c.State() == TopAbs_IN;
}

}  // namespace

Result<FeatureResult> sheetTab(const TopoDS_Shape& body, const TopoDS_Face& face, const Profile& profile, double thickness) {
    using R = Result<FeatureResult>;
    if (!(thickness > 0.0) || !std::isfinite(thickness))
        return R::failure(ErrorCode::InvalidInput, "sheet tab: the sheet thickness must be > 0");
    try {
        BRepAdaptor_Surface surf(face, false);
        if (surf.GetType() != GeomAbs_Plane)
            return R::failure(ErrorCode::InvalidInput,
                              "sheet tab: the selected face is not planar: a tab is flush with a flat side of the sheet, not with a bend");
        auto ip = interiorPoint(face);
        if (!ip) return R::failure(ErrorCode::OperationFailed, "sheet tab: the selected face has no interior point");
        const gp_Vec n(ip->normal);
        // Сторона листа: материал на глубине s/2 под гранью, а на глубине чуть больше s уже нет.
        // Торец (узкая грань) даёт материал и глубже, поэтому отклоняется.
        const gp_Pnt mid = ip->point.Translated(-n * (0.5 * thickness));
        const gp_Pnt beyond = ip->point.Translated(-n * (1.001 * thickness));
        if (!inside(body, mid) || inside(body, beyond))
            return R::failure(ErrorCode::InvalidInput,
                              "sheet tab: the selected face is not a flat side of a sheet of thickness " + num(thickness) +
                                  " mm (an end face or a face of another thickness)");
        const gp_Dir profileNormal = profile.placement.Direction();
        if (!gp_Dir(n).IsParallel(profileNormal, 1e-7))
            return R::failure(ErrorCode::InvalidInput, "sheet tab: the sketch plane is not parallel to the selected face");

        // Выдавливание против внешней нормали грани от плоскости грани на толщину листа.
        ExtrudeParams ep;
        ep.mode = FeatureMode::Boss;
        ep.distance = thickness;
        const gp_Dir dir = gp_Dir(-n);
        ep.reversed = profileNormal.Dot(dir) < 0.0;
        ep.start = StartType::Offset;
        ep.startOffset = gp_Vec(profile.placement.Location(), ip->point).Dot(gp_Vec(dir));
        const double volBefore = volumeOf(body);
        const int solidsBefore = detail::countSolids(body);
        auto res = extrude(profile, body, ep);
        if (!res) return R::failure(res.error().code, "sheet tab: " + res.error().message);
        FeatureResult out = std::move(res).value();
        const double gained = volumeOf(out.shape) - volBefore;
        if (gained <= 1e-9 * std::max(1.0, volBefore))
            return R::failure(ErrorCode::InvalidInput, "sheet tab: the tab adds no material: the region lies inside the sheet");
        if (detail::countSolids(out.shape) > solidsBefore)
            return R::failure(ErrorCode::InvalidInput,
                              "sheet tab: the tab does not touch the sheet: the region must overlap the sheet or adjoin its edge");
        if (overlapsBend(out.tool, body, ip->point, ip->normal, thickness))
            return R::failure(ErrorCode::InvalidInput, "sheet tab: the tab reaches a bend zone: keep the region on the flat part of the sheet");
        if (std::string p = detail::checkSolidResult(out.shape); !p.empty()) return R::failure(ErrorCode::OperationFailed, "sheet tab: " + p);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("sheet tab", e.GetMessageString()));
    }
}

}  // namespace bendcore::modeling
