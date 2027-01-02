// Ports, corner rounding and wires of traces (bendcore/assembly_v2/trace.hpp).

#include <bendcore/assembly_v2/trace.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepGProp.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GProp_GProps.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bendcore::assembly_v2::trace {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Error bad(const std::string& message) { return Error{ErrorCode::InvalidInput, message}; }
gp_Pnt pnt(const Vec3& v) { return {v.x(), v.y(), v.z()}; }

}  // namespace

Result<std::pair<Vec3, Vec3>> resolvePort(const AssemblyDocument& document, const PortSpec& port) {
    if (port.component.empty()) {
        if (!port.point || !port.direction) return bad("a port needs a point and a direction or a component face");
        if (!(port.direction->norm() > 1e-9)) return bad("the direction of a port is zero");
        return std::pair<Vec3, Vec3>{*port.point, port.direction->normalized()};
    }
    // worldPlacement takes any occurrence for the first id of a path: a path that no longer starts at the
    // top level must be refused here.
    if (document.parentOf(port.component.front()) != document.root())
        return bad("the component of a port was moved to another level or removed: choose it again");
    const auto world = document.worldPlacement(port.component);
    if (!world) return world.error();
    const Occurrence* o = document.findOccurrence(port.component.front());
    for (std::size_t i = 1; o && i < port.component.size(); ++i) {
        const Definition& parent = document.definition(o->definition);
        o = nullptr;
        for (const Occurrence& child : parent.occurrences)
            if (child.id == port.component[i]) o = &child;
    }
    if (!o) return bad("the component of a port does not exist");
    const Definition& def = document.definition(o->definition);
    if (def.kind != DefinitionKind::Part || !def.topology) return bad("a port needs a face of a part with loaded geometry");
    std::optional<std::size_t> index;
    if (port.face) index = *port.face;
    else if (def.elementMap) index = def.elementMap->find(ElementKind::Face, port.faceName);
    if (!index || *index >= def.topology->faces().size()) return bad("the face of a port does not exist");
    const TopoDS_Face& face = def.topology->faces()[*index].face;
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() != GeomAbs_Plane) return bad("a port needs a planar face");
    gp_Dir normal = surface.Plane().Axis().Direction();
    if (!surface.Plane().Position().Direct()) normal.Reverse();
    if (face.Orientation() == TopAbs_REVERSED) normal.Reverse();
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    const gp_Pnt c = props.CentreOfMass();
    return std::pair<Vec3, Vec3>{world.value().applyToPoint({c.X(), c.Y(), c.Z()}),
                                 world.value().applyToDirection({normal.X(), normal.Y(), normal.Z()})};
}

Result<Rounded> roundTrace(const std::vector<Vec3>& input, double radius) {
    std::vector<Vec3> p;
    for (const Vec3& q : input) {
        if (!q.allFinite()) return bad("a point of the trace is not finite");
        if (p.empty() || (q - p.back()).norm() > 1e-6) p.push_back(q);
    }
    Rounded out;
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (i > 0 && i + 1 < p.size()) {
            const Vec3 a = (p[i] - out.points.back()).normalized(), b = (p[i + 1] - p[i]).normalized();
            if (a.cross(b).norm() < 1e-9) {
                if (a.dot(b) < 0) return bad("the trace turns back by 180 degrees");
                continue;
            }
        }
        out.points.push_back(p[i]);
    }
    const std::size_t n = out.points.size();
    if (n < 2) return bad("the trace needs two different points");
    out.corners.resize(n);
    for (std::size_t i = 1; i + 1 < n; ++i) {
        const Vec3 a = (out.points[i] - out.points[i - 1]).normalized(), b = (out.points[i + 1] - out.points[i]).normalized();
        Corner& c = out.corners[i];
        c.angle = std::atan2(a.cross(b).norm(), a.dot(b));
        if (c.angle > std::numbers::pi - 1e-6) return bad("the trace turns back by 180 degrees");
        c.radius = std::max(radius, 0.0);
        c.tangent = c.radius * std::tan(c.angle / 2);
    }
    std::vector<double> factor(n, 1.0);
    for (std::size_t j = 0; j + 1 < n; ++j) {
        const double need = out.corners[j].tangent + out.corners[j + 1].tangent;
        const double length = (out.points[j + 1] - out.points[j]).norm();
        if (need > length) {
            factor[j] = std::min(factor[j], length / need);
            factor[j + 1] = std::min(factor[j + 1], length / need);
        }
    }
    for (std::size_t j = 0; j + 1 < n; ++j) out.length += (out.points[j + 1] - out.points[j]).norm();
    for (std::size_t i = 1; i + 1 < n; ++i) {
        Corner& c = out.corners[i];
        c.radius *= factor[i];
        c.tangent *= factor[i];
        out.length += c.radius * c.angle - 2 * c.tangent;
    }
    return out;
}

TopoDS_Wire traceWire(const Rounded& r) {
    BRepBuilderAPI_MakeWire wire;
    Vec3 pos = r.points.front();
    auto line = [&](const Vec3& to) {
        if ((to - pos).norm() > 1e-6) wire.Add(BRepBuilderAPI_MakeEdge(pnt(pos), pnt(to)).Edge());
        pos = to;
    };
    for (std::size_t i = 1; i + 1 < r.points.size(); ++i) {
        const Corner& c = r.corners[i];
        const Vec3 a = (r.points[i] - r.points[i - 1]).normalized(), b = (r.points[i + 1] - r.points[i]).normalized();
        if (c.tangent <= 1e-6) {
            line(r.points[i]);
            continue;
        }
        const Vec3 from = r.points[i] - a * c.tangent, to = r.points[i] + b * c.tangent;
        const Vec3 centre = r.points[i] + (b - a).normalized() * (c.radius / std::cos(c.angle / 2));
        const Vec3 mid = centre + (r.points[i] - centre).normalized() * c.radius;
        line(from);
        wire.Add(BRepBuilderAPI_MakeEdge(GC_MakeArcOfCircle(pnt(from), pnt(mid), pnt(to)).Value()).Edge());
        pos = to;
    }
    line(r.points.back());
    return wire.Wire();
}

}  // namespace bendcore::assembly_v2::trace
