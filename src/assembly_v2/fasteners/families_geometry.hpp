#pragma once

// Small OCCT helpers shared by the D1b family models.

#include "families_internal.hpp"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <TopExp_Explorer.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>

namespace bendcore::assembly_v2::fasteners::detail {

inline constexpr double kPiD = std::numbers::pi;

inline bool nearly(double a, double b) { return std::abs(a - b) <= 1e-6 * std::max(1.0, std::abs(b)); }

// The single solid of a boolean result with coplanar and co-cylindrical faces merged.
inline TopoDS_Shape singleSolid(const TopoDS_Shape& shape, const std::string& what) {
    ShapeUpgrade_UnifySameDomain unify(shape, true, true, false);
    unify.Build();
    TopoDS_Shape solid;
    int count = 0;
    for (TopExp_Explorer e(unify.Shape(), TopAbs_SOLID); e.More(); e.Next(), ++count) solid = e.Current();
    if (count != 1) partFail(kernel::ErrorCode::OperationFailed, what + ": the body is not one solid");
    return solid;
}

inline TopoDS_Shape cutShape(const TopoDS_Shape& a, const TopoDS_Shape& b, const std::string& what) {
    BRepAlgoAPI_Cut op(a, b);
    if (!op.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": boolean cut failed");
    return op.Shape();
}

inline TopoDS_Shape fuseShapes(const TopoDS_Shape& a, const TopoDS_Shape& b, const std::string& what) {
    BRepAlgoAPI_Fuse op(a, b);
    if (!op.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": boolean fuse failed");
    return op.Shape();
}

inline TopoDS_Shape boxShape(double x0, double y0, double z0, double x1, double y1, double z1) {
    return BRepPrimAPI_MakeBox(gp_Pnt(x0, y0, z0), gp_Pnt(x1, y1, z1)).Shape();
}

inline TopoDS_Shape cylinderShape(double radius, double z0, double height) {
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, z0), gp::DZ()), radius, height).Shape();
}

inline TopoDS_Shape rotatedZ(const TopoDS_Shape& s, double angle) {
    gp_Trsf t;
    t.SetRotation(gp_Ax1(gp::Origin(), gp::DZ()), angle);
    return BRepBuilderAPI_Transform(s, t, true).Shape();
}

// Mate references: the face with role `face` of feature `feature`.
inline void setReferences(StandardPart& p, const std::string& feature, const std::string& axisRole, const std::string& seatRole) {
    p.mateReferences.clear();
    if (!axisRole.empty()) p.mateReferences.push_back(faceReference(*p.elementMap, kAxisReference, feature + ":" + axisRole));
    if (!seatRole.empty()) p.mateReferences.push_back(faceReference(*p.elementMap, kSeatReference, feature + ":" + seatRole));
}

}  // namespace bendcore::assembly_v2::fasteners::detail
