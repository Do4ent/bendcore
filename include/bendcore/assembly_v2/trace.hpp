#pragma once

// Traces through points and connection ports, shared by the pipelines (docs/assembly/PIPING.md) and the
// harnesses (docs/assembly/HARNESS.md): ports on planar faces, corner rounding and the OCCT wire of a
// rounded polyline.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <TopoDS_Wire.hxx>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2::trace {

// A connection point: an explicit point and outward direction, or a planar face of a component
// (centre of the face and its outward normal).
struct PortSpec {
    std::optional<Vec3> point, direction;
    OccurrencePath component;
    std::optional<std::uint32_t> face;
    std::string faceName;
};

// World point and outward direction of a port. InvalidInput: no component, no face, not planar.
kernel::Result<std::pair<Vec3, Vec3>> resolvePort(const AssemblyDocument& document, const PortSpec& port);

struct Corner {
    double angle = 0.0;    // turn angle, rad (0 - straight)
    double radius = 0.0;   // achieved radius, mm (the requested one unless the straights are too short)
    double tangent = 0.0;  // radius * tan(angle / 2)
};

struct Rounded {
    std::vector<Vec3> points;   // without duplicate and collinear points
    std::vector<Corner> corners;  // one per point, the ends are zero
    double length = 0.0;        // sum of the straights + sum radius * angle
};

// Rounds every corner of a polyline with the radius; where two tangents do not fit a straight both radii
// shrink in proportion. InvalidInput: fewer than two points, a turn back by 180 degrees.
kernel::Result<Rounded> roundTrace(const std::vector<Vec3>& points, double radius);

// Lines and arcs of the rounded trace (corners of zero radius stay sharp).
TopoDS_Wire traceWire(const Rounded& rounded);

}  // namespace bendcore::assembly_v2::trace
