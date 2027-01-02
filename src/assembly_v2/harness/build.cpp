// Connectors in the assembly and the subassembly of a harness: a part per branch (the bundle swept along
// its route) and a clamp at every support (docs/assembly/HARNESS.md).

#include <bendcore/assembly_v2/harness.hpp>

#include <nlohmann/json.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Builder.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Circ.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace bendcore::assembly_v2::harness {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using nlohmann::json;

namespace {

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

TopoDS_Shape checked(const TopoDS_Shape& shape, const char* what) {
    if (shape.IsNull() || !BRepCheck_Analyzer(shape).IsValid()) throw Error{ErrorCode::InvalidShape, std::string("harness: the model is not valid: ") + what};
    return shape;
}

// Body from the cable entry (z = 0) to the mating face (z = -depth), pins at the contacts.
TopoDS_Shape connectorModel(const ConnectorType& t) {
    TopoDS_Shape body = t.round
        ? BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -t.depth), gp_Dir(0, 0, 1)), t.width / 2, t.depth).Shape()
        : BRepPrimAPI_MakeBox(gp_Pnt(-t.width / 2, -t.height / 2, -t.depth), gp_Pnt(t.width / 2, t.height / 2, 0)).Shape();
    for (const Contact& c : t.contacts) {
        const gp_Ax2 axes(gp_Pnt(c.position.x(), c.position.y(), c.position.z() - 4), gp_Dir(0, 0, 1));
        body = BRepAlgoAPI_Fuse(body, BRepPrimAPI_MakeCylinder(axes, 0.8, 4.0).Shape()).Shape();
    }
    return checked(body, "connector");
}

// The bundle along its route; where a corner is tighter than the bundle radius, cylinders and spheres.
TopoDS_Shape bundleModel(const BranchPlan& b) {
    const std::vector<Vec3>& p = b.trace.points;
    const double r = b.diameter / 2;
    bool sweep = true;
    for (std::size_t i = 1; i + 1 < p.size(); ++i) sweep = sweep && b.trace.corners[i].radius > 1.05 * r;
    if (sweep) {
        const gp_Ax2 axes(pnt(p.front()), dir((p[1] - p[0]).normalized()));
        const TopoDS_Wire circle = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(axes, r)).Edge()).Wire();
        const TopoDS_Face face = BRepBuilderAPI_MakeFace(circle, true).Face();
        return checked(BRepOffsetAPI_MakePipe(trace::traceWire(b.trace), face).Shape(), "harness branch");
    }
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    for (std::size_t i = 0; i + 1 < p.size(); ++i) {
        const Vec3 d = p[i + 1] - p[i];
        builder.Add(compound, BRepPrimAPI_MakeCylinder(gp_Ax2(pnt(p[i]), dir(d.normalized())), r, d.norm()).Shape());
        if (i > 0) builder.Add(compound, BRepPrimAPI_MakeSphere(pnt(p[i]), r).Shape());
    }
    return checked(compound, "harness branch");
}

// Ring around the bundle, its axis along +Z.
TopoDS_Shape clampModel(double D) {
    const gp_Ax2 axes(gp_Pnt(0, 0, -4), gp_Dir(0, 0, 1));
    return checked(BRepAlgoAPI_Cut(BRepPrimAPI_MakeCylinder(axes, D / 2 + 2, 8).Shape(), BRepPrimAPI_MakeCylinder(axes, D / 2, 8).Shape()).Shape(),
                   "clamp");
}

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", v);
    return buf;
}

// ---------------------------------------------------------------- document

Vec3 pointOf(const AssemblyDocument& document, const PointSpec& p) {
    if (p.point) return *p.point;
    trace::PortSpec port;
    port.component = p.component;
    port.face = p.face;
    const auto [centre, normal] = take(trace::resolvePort(document, port));
    return centre + normal * p.offset;
}

Geometry geometryOf(const AssemblyDocument& document, const HarnessSpec& spec) {
    Geometry g;
    for (const ConnectorInfo& c : connectorsOf(document)) {
        Geometry::Connector x{c.entry, c.exit, {}};
        for (const Contact& contact : c.contacts) x.contacts.push_back(contact.name);
        g.connectors.push_back({c.name, std::move(x)});
    }
    for (const NodeSpec& n : spec.nodes) g.nodes.push_back({n.name, pointOf(document, n.at)});
    for (const BranchSpec& b : spec.branches) {
        g.via.emplace_back();
        for (const PointSpec& v : b.via) g.via.back().push_back(pointOf(document, v));
    }
    return g;
}

HarnessPlan planOf(const AssemblyDocument& document, const HarnessSpec& spec) {
    return take(planHarness(spec, geometryOf(document, spec)));
}

void apply(AssemblyDocument& document, DefinitionId subassembly, const HarnessSpec& spec, const HarnessPlan& plan, const Geometry& g) {
    AssemblyDocument sub = take(document.subassemblyDocument(subassembly));
    // Components with the same role keep their ids (and their definition gets the new geometry).
    std::map<std::string, OccurrenceId> existing;
    for (const Occurrence& o : sub.definition(sub.root()).occurrences) existing[o.name] = o.id;
    auto part = [&](const std::string& role, const std::string& name, const TopoDS_Shape& shape, const Transform& placement) {
        PartData data;
        data.shape = shape;
        PartProperties properties;
        properties.name = name;
        if (const auto old = existing.find(role); old != existing.end()) {
            const OccurrenceId id = old->second;
            const DefinitionId def = sub.findOccurrence(id)->definition;
            take(sub.replacePartGeometry(def, std::move(data)));
            check(sub.setProperties(def, std::move(properties)));
            check(sub.setFixed(id, false));
            check(sub.setPlacement(id, placement));
            check(sub.setFixed(id, true));
            existing.erase(old);
            return;
        }
        const DefinitionId def = take(sub.addPart(role, std::move(data), std::move(properties)));
        const OccurrenceId id = take(sub.addOccurrence(def, placement, role));
        check(sub.setFixed(id, true));
    };
    for (const BranchPlan& b : plan.branches) {
        if (b.wires.empty()) continue;
        const std::string role = "Ветвь " + b.from + "–" + b.to;
        part(role, "Жгут, " + role + ", Ø" + num(b.diameter) + ", L=" + num(b.trace.length), bundleModel(b), Transform::identity());
    }
    int clamp = 0;
    for (std::size_t i = 0; i < spec.branches.size(); ++i) {
        const BranchPlan& b = plan.branches[i];
        if (b.wires.empty()) continue;
        for (const Vec3& at : g.via[i]) {
            // Axis of the clamp: along the route at the support.
            Vec3 axis = Vec3::UnitZ();
            const std::vector<Vec3>& p = b.trace.points;
            double best = 1e300;
            for (std::size_t k = 0; k + 1 < p.size(); ++k) {
                const Vec3 d = p[k + 1] - p[k];
                const double s = std::clamp((at - p[k]).dot(d) / d.squaredNorm(), 0.0, 1.0);
                const double distance = (at - p[k] - d * s).norm();
                if (distance < best) best = distance, axis = d.normalized();
            }
            const std::string role = "Хомут " + std::to_string(++clamp);
            part(role, "Хомут жгута Ø" + num(b.diameter), clampModel(b.diameter),
                 Transform{at, Quat::FromTwoVectors(Vec3::UnitZ(), axis).normalized()});
        }
    }
    for (const auto& [role, id] : existing) check(sub.removeOccurrence(id));
    take(document.commitSubassembly(subassembly, sub));
}

template <class F>
auto guarded(AssemblyDocument& document, F&& body) -> Result<decltype(body())> {
    AssemblyDocument backup = document;
    try {
        return body();
    } catch (const Error& e) {
        document = std::move(backup);
        return e;
    } catch (const Standard_Failure& e) {
        document = std::move(backup);
        return Error{ErrorCode::OperationFailed, std::string("harness model: ") + e.GetMessageString()};
    }
}

std::optional<HarnessRecord> recordOf(const AssemblyDocument& document, HarnessId id) {
    for (const HarnessRecord& r : document.harnesses())
        if (r.id == id) return r;
    return std::nullopt;
}

Vec3 vector(const json& j, const char* what) {
    if (!j.is_array() || j.size() != 3 || !j[0].is_number() || !j[1].is_number() || !j[2].is_number())
        throw bad("connector: " + std::string(what) + " must be [x, y, z]");
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}

}  // namespace

std::vector<ConnectorInfo> connectorsOf(const AssemblyDocument& document) {
    std::vector<ConnectorInfo> out;
    for (const ConnectorRecord& r : document.connectors()) {
        const auto type = findConnectorType(r.type);
        const auto world = document.worldPlacement({r.occurrence});
        if (!type || !world) continue;
        const Transform& t = world.value();
        ConnectorInfo info{r.id, r.name, r.type, r.occurrence, t.position, t.applyToDirection(Vec3::UnitZ())};
        for (const Contact& c : type->contacts) info.contacts.push_back({c.name, t.applyToPoint(c.position), t.applyToDirection(c.direction)});
        out.push_back(std::move(info));
    }
    return out;
}

Result<ConnectorId> insertConnector(AssemblyDocument& document, const std::string& text) {
    return guarded(document, [&]() -> ConnectorId {
        const json j = json::parse(text, nullptr, false);
        if (!j.is_object()) throw bad("connector parameters must be a JSON object");
        for (const auto& [key, value] : j.items())
            if (key != "type" && key != "name" && key != "position" && key != "direction" && key != "component" && key != "face")
                throw bad("connector: unknown key '" + key + "'");
        if (!j.contains("type") || !j.at("type").is_string()) throw bad("connector needs a type");
        const auto type = findConnectorType(j.at("type").get<std::string>());
        if (!type) throw bad("unknown connector type " + j.at("type").get<std::string>());
        std::string name;
        if (j.contains("name")) {
            if (!j.at("name").is_string()) throw bad("the connector name must be a string");
            name = j.at("name").get<std::string>();
        }
        std::set<std::string> taken;
        for (const ConnectorRecord& r : document.connectors()) taken.insert(r.name);
        for (int i = 1; name.empty(); ++i)
            if (!taken.count("X" + std::to_string(i))) name = "X" + std::to_string(i);
        if (name.find(':') != std::string::npos || taken.count(name)) throw bad("the connector name '" + name + "' is taken or contains ':'");

        Vec3 position = j.contains("position") ? vector(j.at("position"), "position") : Vec3::Zero();
        Vec3 direction = j.contains("direction") ? vector(j.at("direction"), "direction") : Vec3::UnitX();
        if (j.contains("component")) {
            trace::PortSpec port;
            if (!j.at("component").is_array() || !j.contains("face") || !j.at("face").is_number_unsigned())
                throw bad("a connector on a face needs a component and a face");
            for (const json& id : j.at("component")) {
                if (!id.is_number_unsigned()) throw bad("component ids are positive integers");
                port.component.push_back(id.get<OccurrenceId>());
            }
            port.face = j.at("face").get<std::uint32_t>();
            const auto [centre, normal] = take(trace::resolvePort(document, port));
            direction = normal;
            position = centre + normal * type->depth;  // the mating face lies on the face
        }
        if (!(direction.norm() > 1e-9)) throw bad("the direction of the connector is zero");

        const std::string definitionName = "Соединитель " + type->nameRu;
        DefinitionId def = 0;
        for (const Definition& d : document.definitions())
            if (d.kind == DefinitionKind::Part && d.name == definitionName) def = d.id;
        if (def == 0) {
            PartData data;
            data.shape = connectorModel(*type);
            PartProperties properties;
            properties.name = definitionName;
            def = take(document.addPart(definitionName, std::move(data), std::move(properties)));
        }
        const Transform placement{position, Quat::FromTwoVectors(Vec3::UnitZ(), direction.normalized()).normalized()};
        const OccurrenceId occurrence = take(document.addOccurrence(def, placement, name));
        check(document.setFixed(occurrence, true));
        return take(document.setConnector({0, name, type->key, occurrence}));
    });
}

Result<Geometry> resolveGeometry(const AssemblyDocument& document, const HarnessSpec& spec) {
    try {
        return geometryOf(document, spec);
    } catch (const Error& e) {
        return e;
    }
}

Result<HarnessId> createHarness(AssemblyDocument& document, const std::string& text, const std::string& name) {
    return guarded(document, [&]() -> HarnessId {
        const HarnessSpec spec = take(parseHarness(text));
        const Geometry g = geometryOf(document, spec);
        const HarnessPlan plan = take(planHarness(spec, g));
        const std::string title = name.empty() ? "Жгут " + std::to_string(document.harnesses().size() + 1) : name;
        const DefinitionId def = take(document.addSubassembly(title));
        const OccurrenceId occurrence = take(document.addOccurrence(def, Transform::identity(), title));
        check(document.setFixed(occurrence, true));
        apply(document, def, spec, plan, g);
        return take(document.setHarness({0, title, occurrence, harnessToJson(spec)}));
    });
}

Status updateHarness(AssemblyDocument& document, HarnessId id, const std::string& text) {
    auto done = guarded(document, [&]() -> bool {
        std::optional<HarnessRecord> record = recordOf(document, id);
        if (!record) throw bad("unknown harness " + std::to_string(id));
        const HarnessSpec spec = take(parseHarness(text.empty() ? record->params : text));
        const Geometry g = geometryOf(document, spec);
        const HarnessPlan plan = take(planHarness(spec, g));
        const Occurrence* o = document.findOccurrence(record->occurrence);
        if (document.definition(o->definition).kind != DefinitionKind::Assembly) throw bad("the harness component is not a subassembly any more");
        apply(document, o->definition, spec, plan, g);
        record->params = harnessToJson(spec);
        take(document.setHarness(*record));
        return true;
    });
    if (!done) return done.error();
    return std::monostate{};
}

Result<HarnessPlan> harnessReport(const AssemblyDocument& document, HarnessId id) {
    try {
        const auto record = recordOf(document, id);
        if (!record) throw bad("unknown harness " + std::to_string(id));
        return planOf(document, take(parseHarness(record->params)));
    } catch (const Error& e) {
        return e;
    }
}

}  // namespace bendcore::assembly_v2::harness
