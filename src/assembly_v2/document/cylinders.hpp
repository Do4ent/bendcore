#pragma once

// Cylindrical faces of a placed part grouped into holes (material outside the cylinder) and
// shafts (material inside): the input of the hole coaxiality check and of the fastener filter of
// the interference check (docs/assembly/ANALYSIS.md, sections 3 and 4).

#include <bendcore/assembly_v2/geometry.hpp>

#include <TopoDS_Shape.hxx>

#include <cstdint>
#include <vector>

namespace bendcore::assembly_v2::detail {

struct CylinderGroup {
    std::vector<std::uint32_t> faces;  // indices of the faces in TopExp::MapShapes order of the shape
    Vec3 point = Vec3::Zero();         // point of the axis (world), the reference of tMin and tMax
    Vec3 direction = Vec3::UnitZ();    // unit
    double radius = 0.0;
    double tMin = 0.0;                 // extent along the axis from `point`, mm
    double tMax = 0.0;
    double coverage = 0.0;             // sum of the angular spans of the faces, rad
};

// Cylindrical faces with the same axis and radius form one group (a hole split into halves is one
// hole). internal — holes (the face normal points to the axis), otherwise shafts. Groups with the
// angular coverage below minCoverage (rad; fillets, slot ends) are dropped. Reads the shape only.
std::vector<CylinderGroup> findCylinderGroups(const TopoDS_Shape& shape, bool internal, double minCoverage);

// Distance of the point p from the axis line (point, direction).
double distanceToLine(const Vec3& p, const Vec3& point, const Vec3& direction);

}  // namespace bendcore::assembly_v2::detail
