// Зацеп листового металла: добавление материала листа по контуру заподлицо с плоской стороной
// (docs/modeling/SHEET_METAL.md, раздел «Зацеп»).

#include "sheet_common.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <gp_Pln.hxx>

#include <cmath>

namespace bendcore::modeling {

using namespace sheet;

namespace {

// Total area of the non-planar faces: the bend zones of the sheet.
double curvedArea(const TopoDS_Shape& shape) {
    double sum = 0.0;
    for (const TopoDS_Face& f : facesOf(shape)) {
        BRepAdaptor_Surface s(f, false);
        if (s.GetType() != GeomAbs_Plane) sum += areaOf(f);
    }
    return sum;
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
        const double curvedBefore = curvedArea(body);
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
        if (std::abs(curvedArea(out.shape) - curvedBefore) > 1e-6 * std::max(1.0, curvedBefore))
            return R::failure(ErrorCode::InvalidInput, "sheet tab: the tab reaches a bend zone: keep the region on the flat part of the sheet");
        if (std::string p = detail::checkSolidResult(out.shape); !p.empty()) return R::failure(ErrorCode::OperationFailed, "sheet tab: " + p);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("sheet tab", e.GetMessageString()));
    }
}

}  // namespace bendcore::modeling
