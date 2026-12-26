// OCCT models of the pipeline items and the subassembly of a route in the assembly document
// (docs/assembly/PIPING.md). Every item is a part in its own frame (z along the flow), identical items
// share a definition; bent tubes are modelled in the frame of the route.

#include <bendcore/assembly_v2/piping.hpp>

#include <bendcore/assembly_v2/collision.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <GProp_GProps.hxx>
#include <Geom_Ellipse.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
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

TopoDS_Shape largestSolid(const TopoDS_Shape& shape) {
    TopoDS_Shape best;
    double volume = 0.0;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        GProp_GProps props;
        BRepGProp::VolumeProperties(it.Current(), props);
        if (std::abs(props.Mass()) > volume) {
            volume = std::abs(props.Mass());
            best = it.Current();
        }
    }
    return best;
}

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

// Straight pipe with the holes of set-on branches.
TopoDS_Shape pipeModel(const RouteItem& t) {
    TopoDS_Shape shape = straightTube(t.D, t.s, t.length);
    for (const Hole& h : t.holes) {
        const gp_Ax2 axes(gp_Pnt(0, 0, h.z), dir(h.direction));
        const double sine = std::hypot(h.direction.x(), h.direction.y());
        const TopoDS_Shape tool = BRepPrimAPI_MakeCylinder(axes, h.radius, t.D / 2 / sine + h.radius / sine + 1).Shape();
        shape = largestSolid(BRepAlgoAPI_Cut(shape, tool).Shape());
    }
    return shape;
}

// Branch of a set-on branch: the tube from the crossing of the axes, cut by the outer cylinder of the run.
TopoDS_Shape saddleModel(const RouteItem& t) {
    const double phi = t.branchAngle * kPi / 180, exit = t.runD / 2 / std::sin(phi);
    const gp_Vec back(0, 0, -exit);
    gp_Trsf shift;
    shift.SetTranslation(back);
    const TopoDS_Shape tube = straightTube(t.D, t.s, t.length + exit).Moved(TopLoc_Location(shift));
    const gp_Vec run(std::sin(phi), 0, std::cos(phi));
    const double reach = t.length + exit + t.runD + t.D;
    const gp_Ax2 axes(gp_Pnt(0, 0, -exit).Translated(run * -reach), gp_Dir(run));
    return largestSolid(BRepAlgoAPI_Cut(tube, BRepPrimAPI_MakeCylinder(axes, t.runD / 2, 2 * reach).Shape()).Shape());
}

// Pipe clamp with a foot along +X (no standard: the model is schematic, docs/assembly/PIPING.md).
TopoDS_Shape supportModel(const RouteItem& t) {
    const double R = t.D / 2, wall = std::max(3.0, 0.05 * t.D), w = t.length, foot = std::max(30.0, R);
    const gp_Ax2 ring(gp_Pnt(0, 0, -w / 2), gp_Dir(0, 0, 1)), bore(gp_Pnt(0, 0, -w / 2 - 1), gp_Dir(0, 0, 1));
    const TopoDS_Shape body = BRepAlgoAPI_Fuse(BRepPrimAPI_MakeCylinder(ring, R + wall, w).Shape(),
                                               BRepPrimAPI_MakeBox(gp_Pnt(R + wall / 2, -R / 2, -w / 2),
                                                                   gp_Pnt(R + wall + foot, R / 2, w / 2)).Shape())
                                  .Shape();
    return largestSolid(BRepAlgoAPI_Cut(body, BRepPrimAPI_MakeCylinder(bore, R, w + 2).Shape()).Shape());
}

TopoDS_Shape bentTube(const std::vector<Vec3>& t, double R, double D, double s) {
    const trace::Rounded rounded = take(trace::roundTrace(t, R));
    return BRepOffsetAPI_MakePipe(trace::traceWire(rounded), annulus(t.front(), (t[1] - t[0]).normalized(), D, s)).Shape();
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
            case ItemKind::Pipe: shape = item.runD > 0 ? saddleModel(item) : pipeModel(item); break;
            case ItemKind::BentPipe: shape = bentTube(item.trace, item.R, item.D, item.s); break;
            case ItemKind::Elbow: shape = elbowModel(item.D, item.s, item.R, item.angle); break;
            case ItemKind::Tee: shape = teeModel(item); break;
            case ItemKind::Reducer: shape = reducerModel(item); break;
            case ItemKind::Cap: shape = capModel(item); break;
            case ItemKind::Flange: shape = flangeModel(item); break;
            case ItemKind::Support: shape = supportModel(item); break;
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
    auto tenths = [](double v) { return std::to_string(std::llround(v * 1000)); };
    // An elbow adjusted to the slope is named by its standard angle but modelled with the actual one.
    if (item.kind == ItemKind::Elbow && std::abs(item.angle - item.nominalAngle) > 1e-6)
        return item.name + " (угол " + tenths(item.angle) + "/1000)";
    if (item.runD > 0) return item.name + " (на " + tenths(item.runD) + "/1000)";
    std::string key = item.name;
    for (const Hole& h : item.holes)
        key += " (отв. " + tenths(h.z) + " " + tenths(h.direction.x()) + " " + tenths(h.direction.y()) + " " +
               tenths(h.direction.z()) + " " + tenths(h.radius) + ")";
    return key;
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
        const auto found = rows.find(i->name);
        const bool pipe = i->kind == ItemKind::Pipe || i->kind == ItemKind::BentPipe;
        if (found == rows.end()) {
            rows[i->name] = out.rows.size();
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
    for (const auto& [name, quantity] : plan.setOns) out.rows.push_back({name, quantity, 0.0, 0.0});
    return out;
}

// ---------------------------------------------------------------- sources

// The corner points of a 3D sketch in the frame of its part: its lines must form one open chain.
std::vector<Vec3> sketchPoints(const Definition& def, const std::string& sketchFeature) {
    auto part = take(modeling::PartDocument::fromJson(*def.partDocument, modeling::partRegistry()));
    part.rebuild();
    const auto info = take(part.feature(sketchFeature));
    if (!info.sketch3d || !info.curve || !info.curve->sketch3d)
        throw bad("'" + sketchFeature + "' is not a solved 3D sketch");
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
        out.emplace_back(p[0], p[1], p[2]);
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

// resolveSketch rebuilds the part document, and the state of the page asks after every edit: the points
// are kept for the document text they were read from.
std::vector<Vec3> resolveSketch(const AssemblyDocument& document, const RouteSpec& spec) {
    const Transform world = take(document.worldPlacement(spec.sketchComponent));
    if (spec.sketchComponent.size() != 1) throw bad("the 3D sketch must belong to a component of the top level");
    const Occurrence* o = document.findOccurrence(spec.sketchComponent.front());
    if (!o) throw bad("the component of the 3D sketch does not exist");
    const Definition& def = document.definition(o->definition);
    if (def.kind != DefinitionKind::Part || !def.partDocument) throw bad("the component has no part document with a 3D sketch");
    struct Cached {
        std::shared_ptr<const std::string> text;
        std::string feature;
        std::vector<Vec3> points;
    };
    static std::vector<Cached> cache;
    std::vector<Vec3> local;
    for (const Cached& c : cache)
        if (c.text == def.partDocument && c.feature == spec.sketchFeature) local = c.points;
    if (local.empty()) {
        local = sketchPoints(def, spec.sketchFeature);
        if (cache.size() >= 16) cache.erase(cache.begin());
        cache.push_back({def.partDocument, spec.sketchFeature, local});
    }
    for (Vec3& p : local) p = world.applyToPoint(p);
    return local;
}

// ---- ports

std::pair<Vec3, Vec3> portOf(const AssemblyDocument& document, const PortSpec& port) {
    // worldPlacement takes any occurrence for the first id of a path: a component moved into a subassembly
    // must be refused here.
    if (!port.component.empty() &&
        (document.parentOf(port.component.front()) != document.root() || !document.worldPlacement(port.component)))
        throw bad("a port component of the route was moved to another level or removed: choose the port again");
    return take(trace::resolvePort(document, port));
}

bool samePoints(const std::vector<Vec3>& a, const std::vector<Vec3>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if ((a[i] - b[i]).norm() > 1e-6) return false;
    return true;
}

// What the route is built from: the trace, or for avoidance the two ports and the ends of their straights.
std::vector<Vec3> sourceOf(const AssemblyDocument& document, const RouteSpec& spec) {
    switch (spec.source) {
        case SourceKind::Points: return spec.points;
        case SourceKind::Sketch3D: return resolveSketch(document, spec);
        default: {
            const auto [a, da] = portOf(document, spec.from);
            const auto [b, db] = portOf(document, spec.to);
            if (spec.avoid) return {a, Vec3(a + da * spec.lead), Vec3(b + db * spec.lead), b};
            return routeBetweenPorts(a, da, b, db, spec.lead, spec.points);
        }
    }
}

// ---- obstacle avoidance

Box3 boxOf(const TopoDS_Shape& shape) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    Box3 out;
    if (!box.IsVoid()) box.Get(out.lo.x(), out.lo.y(), out.lo.z(), out.hi.x(), out.hi.y(), out.hi.z());
    return out;
}

double bendRadiusOf(const RouteSpec& spec, const PipeSize& size) {
    if (spec.mode == RouteMode::Bent) return std::max(spec.bendRadius, 0.0);
    const auto row = elbowFor(size.D);
    if (!row) throw bad("GOST 17375 has no elbow for this diameter: use the bent mode");
    return row->R;
}

// The path of a route with avoidance. `own`: the subassembly of the route, not an obstacle.
std::vector<Vec3> avoidPath(const AssemblyDocument& document, const RouteSpec& spec, const std::vector<Vec3>& ends,
                            std::optional<OccurrenceId> own) {
    const auto size = findPipeSize(spec.pipe.standard, spec.pipe.size);
    if (!size) throw bad("unknown pipe size of the route");
    const auto placed = take(document.placedParts());
    std::vector<Box3> boxes;
    for (const PlacedOccurrence& p : placed)
        if (!own || p.path.front() != *own) boxes.push_back(boxOf(p.shape));
    PathQuery q;
    q.from = ends[1];
    q.fromDirection = (ends[1] - ends[0]).normalized();
    q.to = ends[2];
    q.toDirection = (ends[3] - ends[2]).normalized();
    q.lead = spec.lead;
    q.margin = size->D / 2 + spec.avoid->clearance;
    q.bendRadius = bendRadiusOf(spec, *size);
    q.step = spec.avoid->step;
    std::vector<Vec3> out{ends[0]};
    const std::vector<Vec3> found = take(findPath(q, boxes));
    out.insert(out.end(), found.begin(), found.end());
    out.push_back(ends[3]);
    return out;
}

// Exact check of the built items against the components (the search works with their boxes).
void checkClearance(const AssemblyDocument& document, const RouteSpec& spec, const RoutePlan& plan,
                    const std::vector<Vec3>& ends, std::optional<OccurrenceId> own) {
    CollisionOptions options;
    options.deflection = 0.05;
    options.clearance = spec.avoid->clearance > 0.2 ? spec.avoid->clearance - 0.1 : 0.0;  // tessellation error
    const CollisionScene scene = take(CollisionScene::build(document, options));
    std::set<OccurrenceId> ports;
    for (const PortSpec* p : {&spec.from, &spec.to})
        if (!p->component.empty()) ports.insert(p->component.front());
    for (const RouteItem& item : plan.items) {
        const Transform world = placement(item);
        gp_Trsf trsf;
        const Mat3 r = world.rotation.toRotationMatrix();
        const Vec3& t = world.position;
        trsf.SetValues(r(0, 0), r(0, 1), r(0, 2), t.x(), r(1, 0), r(1, 1), r(1, 2), t.y(), r(2, 0), r(2, 1), r(2, 2), t.z());
        const TopoDS_Shape shape = model(item).Moved(TopLoc_Location(trsf));
        BRepMesh_IncrementalMesh mesh(shape, options.deflection, false, options.angularDeflection, false);
        const Box3 box = boxOf(shape);
        auto atPort = [&](const Vec3& a) {
            return (a.array() >= box.lo.array() - 1).all() && (a.array() <= box.hi.array() + 1).all();
        };
        const bool touchesPort = atPort(ends.front()) || atPort(ends.back());
        for (std::size_t i = 0; i < scene.partCount(); ++i) {
            const OccurrenceId top = scene.part(i).path.front();
            if ((own && top == *own) || (touchesPort && ports.count(top))) continue;
            const Box3 other = boxOf(scene.part(i).shape);
            const double margin = spec.avoid->clearance;
            if ((other.lo.array() > box.hi.array() + margin).any() || (other.hi.array() < box.lo.array() - margin).any())
                continue;
            if (take(scene.shapesOverlap(shape, scene.part(i).shape, nullptr, false)))
                throw bad("'" + item.name + "' comes closer to '" + scene.part(i).pathName + "' than the clearance");
        }
    }
}

struct Resolved {
    std::vector<Vec3> ends, trace;
};

Resolved resolve(const AssemblyDocument& document, const RouteSpec& spec, std::optional<OccurrenceId> own) {
    Resolved out;
    out.ends = sourceOf(document, spec);
    if (!spec.avoid || spec.source != SourceKind::Ports) out.trace = out.ends;
    else if (spec.built && !spec.built->path.empty() && samePoints(spec.built->ends, out.ends)) out.trace = spec.built->path;
    else out.trace = avoidPath(document, spec, out.ends, own);
    return out;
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

// Plan of a new build: the found path is searched again, and the state the route is built from is
// recorded in the spec.
RoutePlan buildPlan(const AssemblyDocument& document, RouteSpec& spec, std::optional<OccurrenceId> own) {
    spec.built.reset();
    const Resolved r = resolve(document, spec, own);
    RoutePlan plan = take(planRoute(spec, r.trace));
    if (spec.source != SourceKind::Points) {
        BuiltState built;
        built.ends = r.ends;
        if (spec.avoid) {
            checkClearance(document, spec, plan, r.ends, own);
            built.path = r.trace;
        }
        spec.built = std::move(built);
    }
    return plan;
}

}  // namespace

Result<std::vector<Vec3>> resolveTrace(const AssemblyDocument& document, const RouteSpec& spec) {
    try {
        return resolve(document, spec, std::nullopt).trace;
    } catch (const Error& e) {
        return e;
    }
}

Result<PipeRouteId> createRoute(AssemblyDocument& document, const std::string& json, const std::string& name) {
    return guarded(document, [&]() -> PipeRouteId {
        RouteSpec spec = take(parseRoute(json));
        if (!spec.autoUpdate) spec.autoUpdate = true;  // new routes follow their ports and sketches
        const RoutePlan plan = buildPlan(document, spec, std::nullopt);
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
        RouteSpec spec = take(parseRoute(json.empty() ? record->params : json));
        if (!spec.autoUpdate) spec.autoUpdate = take(parseRoute(record->params)).autoUpdate;
        const RoutePlan plan = buildPlan(document, spec, record->occurrence);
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
        // What was built, when it is recorded; a stale route keeps its geometry until it is rebuilt.
        std::vector<Vec3> trace;
        if (spec.built) trace = spec.built->path.empty() ? spec.built->ends : spec.built->path;
        else trace = resolve(document, spec, record->occurrence).trace;
        out.plan = take(planRoute(spec, trace));
        out.specification = specificationOf(out.plan);
        return out;
    } catch (const Error& e) {
        return e;
    }
}

RouteStatus routeStatus(const AssemblyDocument& document, PipeRouteId id) {
    RouteStatus out;
    const auto record = recordOf(document, id);
    if (!record) return out;
    const auto spec = parseRoute(record->params);
    if (!spec || !spec.value().built) return out;
    out.error = spec.value().built->error;
    try {
        out.stale = !samePoints(spec.value().built->ends, sourceOf(document, spec.value()));
    } catch (const Error& e) {
        out.stale = true;
        out.error = e.message;
    }
    return out;
}

bool refreshStaleRoutes(AssemblyDocument& document) {
    bool changed = false;
    for (const PipeRouteRecord& record : document.pipeRoutes()) {
        auto parsed = parseRoute(record.params);
        if (!parsed) continue;
        RouteSpec spec = std::move(parsed).value();
        if (!spec.autoUpdate.value_or(false) || !spec.built) continue;
        std::string error;
        try {
            if (!samePoints(spec.built->ends, sourceOf(document, spec))) {
                if (const Status s = updateRoute(document, record.id); !s) error = s.error().message;
                else {
                    changed = true;
                    continue;
                }
            }
        } catch (const Error& e) {
            error = e.message;
        }
        if (error == spec.built->error) continue;
        spec.built->error = error;
        PipeRouteRecord marked = record;
        marked.params = routeToJson(spec);
        // The record only gets a message; a refusal of the document leaves it as it was.
        (void)document.setPipeRoute(std::move(marked));
    }
    return changed;
}

}  // namespace bendcore::assembly_v2::piping
