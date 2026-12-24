// OCCT models of the pipeline items and the subassembly of a route in the assembly document
// (docs/assembly/PIPING.md). Every item is a part in its own frame (z along the flow), identical items
// share a definition; bent tubes are modelled in the frame of the route.

#include <bendcore/assembly_v2/piping.hpp>

#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GProp_GProps.hxx>
#include <Geom_Ellipse.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>

namespace bendcore::assembly_v2::piping {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kPi = std::numbers::pi;

// Thrown inside the module and returned at its public functions.
Error bad(const std::string& message) { return Error{ErrorCode::InvalidInput, message}; }
template <class T>
T take(Result<T> r) {
    if (!r) throw r.error();
    return std::move(r).value();
}
void check(const Status& s) {
    if (!s) throw s.error();
}

gp_Pnt pnt(const Vec3& v) { return {v.x(), v.y(), v.z()}; }
gp_Dir dir(const Vec3& v) { return {v.x(), v.y(), v.z()}; }

// ---------------------------------------------------------------- models

TopoDS_Wire circleWire(const gp_Ax2& axes, double r) {
    return BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(axes, r)).Edge()).Wire();
}

TopoDS_Face annulus(const Vec3& centre, const Vec3& normal, double D, double s) {
    const gp_Ax2 axes(pnt(centre), dir(normal));
    BRepBuilderAPI_MakeFace face(circleWire(axes, D / 2), true);
    face.Add(TopoDS::Wire(circleWire(axes, D / 2 - s).Reversed()));
    return face.Face();
}

TopoDS_Shape straightTube(double D, double s, double length) {
    return BRepPrimAPI_MakePrism(annulus(Vec3::Zero(), Vec3::UnitZ(), D, s), gp_Vec(0, 0, length)).Shape();
}

TopoDS_Shape bentTube(const std::vector<Vec3>& t, double R, double D, double s) {
    BRepBuilderAPI_MakeWire wire;
    Vec3 pos = t.front();
    auto line = [&](const Vec3& to) {
        if ((to - pos).norm() > 1e-6) wire.Add(BRepBuilderAPI_MakeEdge(pnt(pos), pnt(to)).Edge());
        pos = to;
    };
    for (std::size_t i = 1; i + 1 < t.size(); ++i) {
        const Vec3 a = (t[i] - t[i - 1]).normalized(), b = (t[i + 1] - t[i]).normalized();
        const double angle = std::atan2(a.cross(b).norm(), a.dot(b));
        const double tangent = R * std::tan(angle / 2);
        const Vec3 from = t[i] - a * tangent, to = t[i] + b * tangent;
        const Vec3 centre = t[i] + (b - a).normalized() * (R / std::cos(angle / 2));
        const Vec3 mid = centre + (t[i] - centre).normalized() * R;
        line(from);
        wire.Add(BRepBuilderAPI_MakeEdge(GC_MakeArcOfCircle(pnt(from), pnt(mid), pnt(to)).Value()).Edge());
        pos = to;
    }
    line(t.back());
    return BRepOffsetAPI_MakePipe(wire.Wire(), annulus(t.front(), (t[1] - t[0]).normalized(), D, s)).Shape();
}

TopoDS_Shape elbowModel(double D, double s, double R, double degrees) {
    // Starts at the origin heading +Z and turns towards +X.
    const gp_Ax1 axis(gp_Pnt(R, 0, 0), gp_Dir(0, 1, 0));
    return BRepPrimAPI_MakeRevol(annulus(Vec3::Zero(), Vec3::UnitZ(), D, s), axis, degrees * kPi / 180).Shape();
}

TopoDS_Shape teeModel(const RouteItem& t) {
    const gp_Ax2 run(gp_Pnt(0, 0, -t.C), gp_Dir(0, 0, 1)), branch(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0));
    const gp_Ax2 runIn(gp_Pnt(0, 0, -t.C - 1), gp_Dir(0, 0, 1));
    const TopoDS_Shape outer = BRepAlgoAPI_Fuse(BRepPrimAPI_MakeCylinder(run, t.D / 2, 2 * t.C).Shape(),
                                                BRepPrimAPI_MakeCylinder(branch, t.D2 / 2, t.M).Shape())
                                   .Shape();
    const TopoDS_Shape inner = BRepAlgoAPI_Fuse(BRepPrimAPI_MakeCylinder(runIn, t.D / 2 - t.s, 2 * t.C + 2).Shape(),
                                                BRepPrimAPI_MakeCylinder(branch, t.D2 / 2 - t.s2, t.M + 1).Shape())
                                   .Shape();
    return BRepAlgoAPI_Cut(outer, inner).Shape();
}

// Solid of revolution about Z of a closed polygon given as (r, z).
TopoDS_Shape revolved(const std::vector<std::pair<double, double>>& profile) {
    BRepBuilderAPI_MakePolygon polygon;
    for (const auto& [r, z] : profile) polygon.Add(gp_Pnt(r, 0, z));
    polygon.Close();
    return BRepPrimAPI_MakeRevol(BRepBuilderAPI_MakeFace(polygon.Wire(), true).Face(),
                                 gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)))
        .Shape();
}

TopoDS_Shape reducerModel(const RouteItem& t) {
    const double R1 = t.D / 2, R2 = t.D2 / 2, H = t.length;
    return revolved({{R1, 0}, {R1, 0.1 * H}, {R2, 0.9 * H}, {R2, H}, {R2 - t.s2, H}, {R2 - t.s2, 0.9 * H},
                     {R1 - t.s, 0.1 * H}, {R1 - t.s, 0}});
}

// Elliptical cap: a short collar and a dome of depth min(H, D/4), crown at z = H.
TopoDS_Shape capModel(const RouteItem& t) {
    const double R = t.D / 2, H = t.length, depth = std::min(H, t.D / 4), h0 = H - depth, s = t.s;
    if (depth <= s) throw bad("the cap is shallower than its wall");
    BRepBuilderAPI_MakeWire wire;
    auto line = [&](double r1, double z1, double r2, double z2) {
        if (std::hypot(r2 - r1, z2 - z1) > 1e-7)
            wire.Add(BRepBuilderAPI_MakeEdge(gp_Pnt(r1, 0, z1), gp_Pnt(r2, 0, z2)).Edge());
    };
    // Ellipse in the XZ plane: major axis X (radial), minor axis Z (the normal is -Y).
    auto quarter = [&](double a, double b, bool toCrown) {
        const Handle(Geom_Ellipse) e = new Geom_Ellipse(gp_Ax2(gp_Pnt(0, 0, h0), gp_Dir(0, -1, 0), gp_Dir(1, 0, 0)), a, b);
        TopoDS_Edge edge = BRepBuilderAPI_MakeEdge(e, 0.0, kPi / 2).Edge();
        if (!toCrown) edge.Reverse();
        wire.Add(edge);
    };
    line(R, 0, R, h0);
    quarter(R, depth, true);
    line(0, H, 0, H - s);
    quarter(R - s, depth - s, false);
    line(R - s, h0, R - s, 0);
    line(R - s, 0, R, 0);
    return BRepPrimAPI_MakeRevol(BRepBuilderAPI_MakeFace(wire.Wire(), true).Face(),
                                 gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)))
        .Shape();
}

TopoDS_Shape flangeModel(const RouteItem& t) {
    const FlangeRow& f = t.flange;
    TopoDS_Shape shape = BRepPrimAPI_MakeCylinder(f.D / 2, f.b).Shape();
    const gp_Ax2 through(gp_Pnt(0, 0, -1), gp_Dir(0, 0, 1));
    shape = BRepAlgoAPI_Cut(shape, BRepPrimAPI_MakeCylinder(through, (t.D + 1) / 2, f.b + 2).Shape()).Shape();
    for (int i = 0; i < f.n; ++i) {
        const double a = 2 * kPi * (i + 0.5) / f.n;
        const gp_Ax2 hole(gp_Pnt(f.D1 / 2 * std::cos(a), f.D1 / 2 * std::sin(a), -1), gp_Dir(0, 0, 1));
        shape = BRepAlgoAPI_Cut(shape, BRepPrimAPI_MakeCylinder(hole, f.d / 2, f.b + 2).Shape()).Shape();
    }
    return shape;
}

TopoDS_Shape model(const RouteItem& item) {
    TopoDS_Shape shape;
    try {
        switch (item.kind) {
            case ItemKind::Pipe: shape = straightTube(item.D, item.s, item.length); break;
            case ItemKind::BentPipe: shape = bentTube(item.trace, item.R, item.D, item.s); break;
            case ItemKind::Elbow: shape = elbowModel(item.D, item.s, item.R, item.angle); break;
            case ItemKind::Tee: shape = teeModel(item); break;
            case ItemKind::Reducer: shape = reducerModel(item); break;
            case ItemKind::Cap: shape = capModel(item); break;
            case ItemKind::Flange: shape = flangeModel(item); break;
        }
    } catch (const Standard_Failure& e) {
        throw Error{ErrorCode::OperationFailed, "'" + item.name + "' does not build: " + e.what()};
    }
    if (shape.IsNull() || !BRepCheck_Analyzer(shape).IsValid())
        throw Error{ErrorCode::OperationFailed, "'" + item.name + "' does not build"};
    return shape;
}

Transform placement(const RouteItem& item) {
    if (item.kind == ItemKind::BentPipe) return Transform::identity();
    Mat3 r;
    r.col(0) = item.x;
    r.col(1) = item.z.cross(item.x);
    r.col(2) = item.z;
    return {item.origin, Quat(r).normalized()};
}

// The stock piece of a pipe: the designation without the length, kg/m of the section.
std::vector<StockPiece> stockOf(const RouteItem& item) {
    if (item.kind != ItemKind::Pipe && item.kind != ItemKind::BentPipe) return {};
    return {{item.name.substr(0, item.name.find(", L = ")), item.length, 1, pipeMass(item.D, item.s, 1000.0)}};
}

std::string definitionKey(const RouteItem& item) {
    // A bent tube is unique; other items with one name and diameter are identical.
    if (item.kind == ItemKind::BentPipe) return item.role + ": " + item.name;
    // The designation of a flange does not name the pipe, but its bore depends on the pipe diameter.
    if (item.kind == ItemKind::Flange) return item.name + " (труба " + std::to_string(std::lround(item.D * 10)) + "/10)";
    return item.name;
}

double volumeOf(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return std::abs(props.Mass());
}

PipelineSpec specificationOf(const RoutePlan& plan) {
    PipelineSpec out;
    std::map<std::string, std::size_t> rows;
    std::map<std::string, double> masses;
    std::vector<const RouteItem*> ordered;
    for (const RouteItem& i : plan.items)
        if (i.kind == ItemKind::Pipe || i.kind == ItemKind::BentPipe) ordered.push_back(&i);
    for (const RouteItem& i : plan.items)
        if (i.kind != ItemKind::Pipe && i.kind != ItemKind::BentPipe) ordered.push_back(&i);
    for (const RouteItem* i : ordered) {
        const std::string key = definitionKey(*i);
        if (!masses.count(key)) masses[key] = volumeOf(model(*i)) * kSteelDensity * 1e-9;
        const auto found = rows.find(key);
        const bool pipe = i->kind == ItemKind::Pipe || i->kind == ItemKind::BentPipe;
        if (found == rows.end()) {
            rows[key] = out.rows.size();
            out.rows.push_back({i->name, 1, pipe ? i->length : 0.0, masses[key]});
        } else {
            SpecRow& row = out.rows[found->second];
            ++row.quantity;
            row.length += pipe ? i->length : 0.0;
            row.mass += masses[key];
        }
        if (pipe) out.pipeLength += i->length;
        out.mass += masses[key];
    }
    return out;
}

// ---------------------------------------------------------------- sources

// World point and outward direction of a connection port.
std::pair<Vec3, Vec3> resolvePort(const AssemblyDocument& document, const PortSpec& port) {
    if (port.component.empty()) {
        if (!(port.direction->norm() > 1e-9)) throw bad("the direction of a port is zero");
        return {*port.point, port.direction->normalized()};
    }
    const Transform world = take(document.worldPlacement(port.component));
    const Occurrence* o = document.findOccurrence(port.component.front());
    for (std::size_t i = 1; o && i < port.component.size(); ++i) {
        const Definition& parent = document.definition(o->definition);
        o = nullptr;
        for (const Occurrence& child : parent.occurrences)
            if (child.id == port.component[i]) o = &child;
    }
    if (!o) throw bad("the component of a port does not exist");
    const Definition& def = document.definition(o->definition);
    if (def.kind != DefinitionKind::Part || !def.topology) throw bad("a port needs a face of a part with loaded geometry");
    std::optional<std::size_t> index;
    if (port.face) index = *port.face;
    else if (def.elementMap) index = def.elementMap->find(ElementKind::Face, port.faceName);
    if (!index || *index >= def.topology->faces().size()) throw bad("the face of a port does not exist");
    const TopoDS_Face& face = def.topology->faces()[*index].face;
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() != GeomAbs_Plane) throw bad("a port needs a planar face");
    gp_Dir normal = surface.Plane().Axis().Direction();
    if (!surface.Plane().Position().Direct()) normal.Reverse();
    if (face.Orientation() == TopAbs_REVERSED) normal.Reverse();
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    const gp_Pnt c = props.CentreOfMass();
    return {world.applyToPoint({c.X(), c.Y(), c.Z()}), world.applyToDirection({normal.X(), normal.Y(), normal.Z()})};
}

// The points of a 3D sketch of a component: its lines must form one open chain.
std::vector<Vec3> resolveSketch(const AssemblyDocument& document, const RouteSpec& spec) {
    const Transform world = take(document.worldPlacement(spec.sketchComponent));
    if (spec.sketchComponent.size() != 1) throw bad("the 3D sketch must belong to a component of the top level");
    const Occurrence* o = document.findOccurrence(spec.sketchComponent.front());
    if (!o) throw bad("the component of the 3D sketch does not exist");
    const Definition& def = document.definition(o->definition);
    if (def.kind != DefinitionKind::Part || !def.partDocument) throw bad("the component has no part document with a 3D sketch");
    auto part = take(modeling::PartDocument::fromJson(*def.partDocument, modeling::partRegistry()));
    part.rebuild();
    const auto info = take(part.feature(spec.sketchFeature));
    if (!info.sketch3d || !info.curve || !info.curve->sketch3d)
        throw bad("'" + spec.sketchFeature + "' is not a solved 3D sketch");
    const auto& points = info.curve->sketch3d->points;
    std::map<int, std::vector<int>> next;
    std::size_t lines = 0;
    for (const modeling::Sketch3DGeometryDef& g : info.sketch3d->geometry) {
        if (g.construction) continue;
        if (g.type != "line" || g.points.size() != 2) throw bad("a pipeline route takes a 3D sketch of straight lines only");
        next[g.points[0]].push_back(g.points[1]);
        next[g.points[1]].push_back(g.points[0]);
        ++lines;
    }
    int start = -1;
    for (const auto& [point, others] : next) {
        if (others.size() > 2) throw bad("the lines of the 3D sketch branch: add branches as tees of the route");
        if (others.size() == 1 && start < 0) start = point;
    }
    if (start < 0) throw bad("the lines of the 3D sketch must form an open chain");
    std::vector<Vec3> out;
    int previous = -1, current = start;
    while (current >= 0) {
        const auto& p = points.at(static_cast<std::size_t>(current));
        out.push_back(world.applyToPoint({p[0], p[1], p[2]}));
        int following = -1;
        for (const int other : next[current])
            if (other != previous) following = other;
        previous = current;
        current = following;
        if (out.size() > lines + 1) throw bad("the lines of the 3D sketch must form an open chain");
    }
    if (out.size() != lines + 1) throw bad("the lines of the 3D sketch must form one chain");
    return out;
}

std::vector<Vec3> traceOf(const AssemblyDocument& document, const RouteSpec& spec) {
    switch (spec.source) {
        case SourceKind::Points: return spec.points;
        case SourceKind::Sketch3D: return resolveSketch(document, spec);
        default: {
            const auto [a, da] = resolvePort(document, spec.from);
            const auto [b, db] = resolvePort(document, spec.to);
            return routeBetweenPorts(a, da, b, db, spec.lead, spec.points);
        }
    }
}

// ---------------------------------------------------------------- document

void apply(AssemblyDocument& document, DefinitionId subassembly, const RoutePlan& plan, const std::string& material) {
    std::vector<DefinitionId> previous;
    for (const Occurrence& o : document.definition(subassembly).occurrences) previous.push_back(o.definition);
    AssemblyDocument sub = take(document.subassemblyDocument(subassembly));
    std::set<std::string> wanted;
    for (const RouteItem& i : plan.items) wanted.insert(i.role);
    std::map<std::string, OccurrenceId> existing;
    std::vector<OccurrenceId> obsolete;
    std::map<std::string, DefinitionId> definitions;  // by name, kept from the previous build
    for (const Occurrence& o : sub.definition(sub.root()).occurrences) {
        if (wanted.count(o.name) && !existing.count(o.name)) existing[o.name] = o.id;
        else obsolete.push_back(o.id);
        const Definition& d = sub.definition(o.definition);
        if (d.properties.material == material) definitions.emplace(d.name, o.definition);
    }
    for (const OccurrenceId id : obsolete) check(sub.removeOccurrence(id));
    for (const RouteItem& item : plan.items) {
        const std::string key = definitionKey(item);
        const bool bent = item.kind == ItemKind::BentPipe;
        if (bent || !definitions.count(key)) {
            PartData data;
            data.shape = model(item);
            data.stock = stockOf(item);
            PartProperties properties;
            properties.name = item.name;
            properties.material = material;
            properties.density = kSteelDensity;
            definitions[key] = take(sub.addPart(key, std::move(data), std::move(properties)));
        }
        const DefinitionId def = definitions[key];
        const auto old = existing.find(item.role);
        if (old == existing.end()) {
            const OccurrenceId id = take(sub.addOccurrence(def, placement(item), item.role));
            check(sub.setFixed(id, true));
        } else {
            if (sub.findOccurrence(old->second)->definition != def) take(sub.replaceOccurrenceDefinition(old->second, def));
            check(sub.setFixed(old->second, false));
            check(sub.setPlacement(old->second, placement(item)));
            check(sub.setFixed(old->second, true));
        }
    }
    take(document.commitSubassembly(subassembly, sub));
    document.removeUnusedDefinitions(std::move(previous));
    // Parts kept from the previous build are not rewritten by the commit: give them their stock (files before v31).
    for (const RouteItem& item : plan.items)
        for (const Occurrence& o : document.definition(subassembly).occurrences)
            if (o.name == item.role && document.definition(o.definition).stock != stockOf(item))
                check(document.setStock(o.definition, stockOf(item)));
}

template <class F>
auto guarded(AssemblyDocument& document, F&& body) -> Result<decltype(body())> {
    AssemblyDocument backup = document;
    try {
        return body();
    } catch (const Error& e) {
        document = std::move(backup);
        return e;
    }
}

std::optional<PipeRouteRecord> recordOf(const AssemblyDocument& document, PipeRouteId id) {
    for (const PipeRouteRecord& r : document.pipeRoutes())
        if (r.id == id) return r;
    return std::nullopt;
}

RoutePlan planOf(const AssemblyDocument& document, const RouteSpec& spec) {
    return take(planRoute(spec, traceOf(document, spec)));
}

}  // namespace

Result<std::vector<Vec3>> resolveTrace(const AssemblyDocument& document, const RouteSpec& spec) {
    try {
        return traceOf(document, spec);
    } catch (const Error& e) {
        return e;
    }
}

Result<PipeRouteId> createRoute(AssemblyDocument& document, const std::string& json, const std::string& name) {
    return guarded(document, [&]() -> PipeRouteId {
        const RouteSpec spec = take(parseRoute(json));
        const RoutePlan plan = planOf(document, spec);
        std::string title = name.empty() ? "Трубопровод " + std::to_string(document.pipeRoutes().size() + 1) : name;
        const DefinitionId def = take(document.addSubassembly(title));
        const OccurrenceId occurrence = take(document.addOccurrence(def, Transform::identity(), title));
        check(document.setFixed(occurrence, true));
        apply(document, def, plan, spec.material);
        return take(document.setPipeRoute({0, title, occurrence, routeToJson(spec)}));
    });
}

Status updateRoute(AssemblyDocument& document, PipeRouteId id, const std::string& json) {
    auto done = guarded(document, [&]() -> bool {
        std::optional<PipeRouteRecord> record = recordOf(document, id);
        if (!record) throw bad("unknown pipeline route " + std::to_string(id));
        const RouteSpec spec = take(parseRoute(json.empty() ? record->params : json));
        const RoutePlan plan = planOf(document, spec);
        const Occurrence* o = document.findOccurrence(record->occurrence);
        if (document.definition(o->definition).kind != DefinitionKind::Assembly)
            throw bad("the pipeline component is not a subassembly any more");
        apply(document, o->definition, plan, spec.material);
        record->params = routeToJson(spec);
        take(document.setPipeRoute(*record));
        return true;
    });
    if (!done) return done.error();
    return std::monostate{};
}

Result<RouteBuildResult> routeReport(const AssemblyDocument& document, PipeRouteId id) {
    try {
        const auto record = recordOf(document, id);
        if (!record) throw bad("unknown pipeline route " + std::to_string(id));
        const RouteSpec spec = take(parseRoute(record->params));
        RouteBuildResult out;
        out.plan = planOf(document, spec);
        out.specification = specificationOf(out.plan);
        return out;
    } catch (const Error& e) {
        return e;
    }
}

}  // namespace bendcore::assembly_v2::piping
