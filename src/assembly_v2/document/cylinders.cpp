// Cylindrical faces grouped into holes and shafts (docs/assembly/ANALYSIS.md, section 3).

#include "cylinders.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepTools.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopExp.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::assembly_v2::detail {

double distanceToLine(const Vec3& p, const Vec3& point, const Vec3& direction) {
    const Vec3 d = p - point;
    return (d - direction * d.dot(direction)).norm();
}

std::vector<CylinderGroup> findCylinderGroups(const TopoDS_Shape& shape, bool internal, double minCoverage) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(shape, TopAbs_FACE, faces);
    std::vector<CylinderGroup> groups;
    for (int i = 1; i <= faces.Extent(); ++i) {
        const TopoDS_Face face = TopoDS::Face(faces.FindKey(i));
        const BRepAdaptor_Surface surface(face);
        if (surface.GetType() != GeomAbs_Cylinder) continue;
        const gp_Cylinder cyl = surface.Cylinder();
        double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
        BRepTools::UVBounds(face, u0, u1, v0, v1);
        if (!(v1 > v0) || !(u1 > u0)) continue;
        gp_Pnt p;
        gp_Vec n;
        BRepGProp_Face(face).Normal(0.5 * (u0 + u1), 0.5 * (v0 + v1), p, n);
        const gp_Pnt c = cyl.Location();
        const gp_Dir ad = cyl.Axis().Direction();
        const Vec3 axisPoint(c.X(), c.Y(), c.Z());
        const Vec3 axisDir(ad.X(), ad.Y(), ad.Z());
        const Vec3 radial = Vec3(p.X(), p.Y(), p.Z()) - axisPoint;
        const Vec3 radialOut = radial - axisDir * radial.dot(axisDir);
        const bool towardAxis = Vec3(n.X(), n.Y(), n.Z()).dot(radialOut) < 0.0;
        if (towardAxis != internal) continue;

        const double r = cyl.Radius();
        const double scale = std::max(1.0, r);
        CylinderGroup* hit = nullptr;
        for (CylinderGroup& g : groups) {
            if (std::abs(g.radius - r) > 1e-7 * scale) continue;
            if (std::abs(std::abs(g.direction.dot(axisDir)) - 1.0) > 1e-9) continue;
            if (distanceToLine(axisPoint, g.point, g.direction) > 1e-7 * scale) continue;
            hit = &g;
            break;
        }
        const double span = u1 - u0;
        if (!hit) {
            CylinderGroup g;
            g.point = axisPoint;
            g.direction = axisDir;
            g.radius = r;
            g.tMin = v0;
            g.tMax = v1;
            g.coverage = span;
            g.faces.push_back(static_cast<std::uint32_t>(i - 1));
            groups.push_back(std::move(g));
            continue;
        }
        // Same line: shift the parameter range of this face to the reference point of the group.
        const double shift = (axisPoint - hit->point).dot(hit->direction);
        const bool same = axisDir.dot(hit->direction) > 0.0;
        const double lo = same ? shift + v0 : shift - v1;
        const double hi = same ? shift + v1 : shift - v0;
        hit->tMin = std::min(hit->tMin, lo);
        hit->tMax = std::max(hit->tMax, hi);
        hit->coverage += span;
        hit->faces.push_back(static_cast<std::uint32_t>(i - 1));
    }
    groups.erase(std::remove_if(groups.begin(), groups.end(),
                                [&](const CylinderGroup& g) { return g.coverage < minCoverage; }),
                 groups.end());
    return groups;
}

}  // namespace bendcore::assembly_v2::detail
