// WebAssembly module of the assembly document (bendcore_assembly_wasm, docs/ui/ASSEMBLY_UI.md).
//
// Assembly documents (bendcore::assembly_v2::AssemblyDocument wrapped in AssemblyHistory for
// undo/redo) live in a registry inside the module and are addressed from JS by an integer
// handle; JS releases them with asmDispose(handle). Every entry point returns a plain JS object:
// {ok: true, value} or {ok: false, code, message} with the kernel ErrorCode, so no C++
// exception crosses into JS. The ES wrapper (bendcore_assembly_api.mjs) turns failures into
// KernelError exceptions.
//
// Every edit is one history transaction that ends with solving the mates (AssemblyHistory::apply
// with solve = true). Dragging works on a working copy of the document: asmDragMove solves the
// copy with the drag goal, asmDragEnd commits the copy as one history step, asmDragCancel drops it.
//
// Geometry: each part definition is tessellated once in its own coordinate system (cache keyed by
// the OCCT shape); every placed occurrence carries the key of its definition mesh and its world
// matrix. Face and edge indices of a mesh are kernel::TopologyIndex indices of the definition
// shape, i.e. the indices of ElementRef::face / ElementRef::edge in mates.

#include <bendcore/modeling/part_sketch.hpp>
#include <bendcore/assembly_v2/frames.hpp>
#include <bendcore/assembly_v2/project.hpp>
#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/compare.hpp>
#include <bendcore/assembly_v2/sensors.hpp>
#include <bendcore/assembly_v2/visualization.hpp>
#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/collision.hpp>
#include <bendcore/assembly_v2/fasteners.hpp>
#include <bendcore/assembly_v2/generators.hpp>
#include <bendcore/assembly_v2/harness.hpp>
#include <bendcore/assembly_v2/piping.hpp>
#include <bendcore/assembly_v2/tolerance_chains.hpp>
#include <bendcore/assembly_v2/standard_data.hpp>
#include <bendcore/assembly_v2/library_table.hpp>
#include <bendcore/assembly_v2/standard_parts.hpp>
#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/interference.hpp>
#include <bendcore/assembly_v2/motion.hpp>
#include <bendcore/assembly_v2/simplify.hpp>
#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/step_io.hpp>
#include <bendcore/kernel/tessellation.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include "analysis_common.hpp"
#include "exchange_common.hpp"

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <Standard_Failure.hxx>
#include <Standard_Version.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_TShape.hxx>

#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "wasm_threads.hpp"

using emscripten::val;
namespace k = bendcore::kernel;
namespace a = bendcore::assembly_v2;
namespace f = bendcore::assembly_v2::fasteners;
namespace m = bendcore::modeling;

namespace {

constexpr double kPi = 3.14159265358979323846;

// Malformed argument from JS (wrong type, missing field); reported as InvalidInput.
struct InputError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Kernel error raised inside a body; reported with its own code.
struct KernelFailure : std::runtime_error {
    k::Error error;
    explicit KernelFailure(k::Error e) : std::runtime_error(e.message), error(std::move(e)) {}
};

template <typename T>
T take(k::Result<T> r) {
    if (!r) throw KernelFailure(r.error());
    return std::move(r).value();
}

void check(const a::Status& s) {
    if (!s) throw KernelFailure(s.error());
}

struct MeshEntry {
    TopoDS_Shape keep;  // keeps the TShape alive so that its address stays a unique key
    std::string key;
};

// A document (or subassembly) left while a subassembly is edited in place: its history and the
// definition being edited (docs/assembly/ASSEMBLY_DOCUMENT.md, section 18).
struct SavedLevel {
    a::AssemblyHistory parent;
    a::DefinitionId definition = 0;
    std::string name;
};

// The part opened for editing in the context of the assembly (docs/assembly/IN_CONTEXT.md): its own document
// with its own undo; one history step of the assembly is written when the editing is finished.
struct ContextEdit {
    a::DefinitionId definition = 0;
    a::OccurrenceId occurrence = 0;
    std::string name;
    m::PartDocument part;
    bool dirty = false;
};

struct Session {
    // The part being edited in context (asmContextOpen).
    std::optional<ContextEdit> context;
    // The document being edited: the assembly, or the subassembly opened by asmEditSubassembly
    // (levels.back() holds the document it was opened from).
    a::AssemblyHistory history;
    std::vector<SavedLevel> levels;
    std::optional<a::AssemblyDocument> drag;  // working copy while dragging
    a::OccurrenceId dragOccurrence = 0;
    a::OccurrencePath dragPath;  // [occurrence] or the part of a flexible subassembly
    a::Vec3 dragLocal = a::Vec3::Zero();
    // World placements the page already has (dragMove with changedOnly), by occurrence path.
    std::map<a::OccurrencePath, a::Transform> dragShown;
    // Collision detection while dragging (docs/assembly/COLLISION.md): built by dragBegin when the
    // collision settings of the document ask for detection or physical movement.
    std::optional<a::CollisionScene> collisionScene;
    std::vector<a::CollisionContact> collisionBaseline;

    explicit Session(a::AssemblyDocument doc) : history(std::move(doc), historyOptions()) {}

    static a::HistoryOptions historyOptions() {
        a::HistoryOptions o;
        o.solveAfterEdit = true;
        o.afterEdit = [](a::AssemblyDocument& d) {
            // Both run on every edit: a short-circuit would leave the routes behind a changed series.
            const bool series = a::fasteners::refreshStaleSeries(d);
            const bool routes = a::piping::refreshStaleRoutes(d);
            return series || routes;
        };
        return o;
    }
    const a::AssemblyDocument& active() const { return drag ? *drag : history.document(); }
};

std::map<std::uint32_t, std::unique_ptr<Session>>& sessions() {
    static std::map<std::uint32_t, std::unique_ptr<Session>> s;
    return s;
}

std::uint32_t& nextHandle() {
    static std::uint32_t next = 1;
    return next;
}

// Texts of external subassembly documents by source name (asmRegisterSource).
std::map<std::string, std::string>& sources() {
    static std::map<std::string, std::string> s;
    return s;
}

// Configurations of registered subassembly documents {designation, full designation, name}
// (read on first use; registering the source again clears the entry).
struct ConfigurationEntry {
    std::string designation, fullDesignation, name;
};
std::map<std::string, std::vector<ConfigurationEntry>>& assemblyConfigurations() {
    static std::map<std::string, std::vector<ConfigurationEntry>> s;
    return s;
}

// Part documents with a configuration table by source name (asmRegisterPartSource, insertPart of
// such a document): configurations of components are built from them (setOccurrence
// {configuration}).
struct PartSource {
    std::string text;
    std::vector<std::pair<std::string, std::string>> configurations;  // {designation, full designation}
    std::vector<std::string> names;
};

std::map<std::string, PartSource>& partSources() {
    static std::map<std::string, PartSource> s;
    return s;
}

std::map<const TopoDS_TShape*, MeshEntry>& meshKeys() {
    static std::map<const TopoDS_TShape*, MeshEntry> keys;
    return keys;
}

// Keys of the cached meshes; the cache is held so that the address stays unique.
std::map<const a::GeometryCache*, std::pair<std::shared_ptr<const a::GeometryCache>, std::string>>& cacheKeys() {
    static std::map<const a::GeometryCache*, std::pair<std::shared_ptr<const a::GeometryCache>, std::string>> keys;
    return keys;
}

std::uint32_t& nextMeshKey() {
    static std::uint32_t next = 1;
    return next;
}

const std::shared_ptr<const m::FeatureRegistry>& registry() {
    static const std::shared_ptr<const m::FeatureRegistry> r = m::partRegistry();
    return r;
}

val success(val value) {
    val out = val::object();
    out.set("ok", true);
    out.set("value", std::move(value));
    return out;
}

val failure(const std::string& code, const std::string& message) {
    val out = val::object();
    out.set("ok", false);
    out.set("code", code);
    out.set("message", message);
    return out;
}

val failure(const k::Error& error) { return failure(k::toString(error.code), error.message); }

template <typename Body>
val guarded(Body&& body) {
    try {
        return body();
    } catch (const InputError& e) {
        return failure("InvalidInput", e.what());
    } catch (const KernelFailure& e) {
        return failure(e.error);
    } catch (const Standard_Failure& e) {
        return failure("OperationFailed", std::string("OCCT: ") + e.what());
    } catch (const std::exception& e) {
        return failure("OperationFailed", e.what());
    }
}

template <typename Body>
val withSession(std::uint32_t handle, Body&& body) {
    auto it = sessions().find(handle);
    if (it == sessions().end()) {
        return failure("InvalidInput", "unknown assembly handle " + std::to_string(handle) +
                                           " (never created or already disposed)");
    }
    Session& s = *it->second;
    return guarded([&] { return body(s); });
}

// Edits are refused while a drag is open: the drag copy would silently discard them.
void requireNoDrag(const Session& s) {
    if (s.drag) throw InputError("a drag is in progress: call dragEnd() or dragCancel() first");
}

// One history step; the edit runs on the document and the mates are solved afterwards.
void edit(Session& s, const std::string& label, const std::function<void(a::AssemblyDocument&)>& body,
          bool solve = true) {
    requireNoDrag(s);
    check(s.history.apply(
        label,
        [&](a::AssemblyDocument& d) -> a::Status {
            try {
                body(d);
            } catch (const KernelFailure& e) {
                return e.error;
            } catch (const InputError& e) {
                return k::Error{k::ErrorCode::InvalidInput, e.what()};
            }
            return std::monostate{};
        },
        solve));
}

// ------------------------------------------------------------------ JS value helpers

bool present(const val& v) { return !v.isUndefined() && !v.isNull(); }

bool isObject(const val& v) { return present(v) && v.typeOf().as<std::string>() == "object"; }

bool isArray(const val& v) { return present(v) && val::global("Array").call<bool>("isArray", v); }

std::string requireString(const val& v, const std::string& what) {
    if (!v.isString()) throw InputError(what + " must be a string");
    return v.as<std::string>();
}

std::string optionalString(const val& obj, const char* field, const std::string& fallback, const std::string& what) {
    const val v = obj[field];
    return present(v) ? requireString(v, what + "." + field) : fallback;
}

double requireNumber(const val& v, const std::string& what) {
    if (!v.isNumber()) throw InputError(what + " must be a number");
    const double d = v.as<double>();
    if (!std::isfinite(d)) throw InputError(what + " must be finite");
    return d;
}

double optionalNumber(const val& obj, const char* field, double fallback, const std::string& what) {
    const val v = obj[field];
    return present(v) ? requireNumber(v, what + "." + field) : fallback;
}

int requireInt(const val& v, const std::string& what) {
    const double d = requireNumber(v, what);
    if (d != std::floor(d) || std::abs(d) > 1e9) throw InputError(what + " must be an integer");
    return static_cast<int>(d);
}

std::uint32_t requireId(const val& v, const std::string& what) {
    const int i = requireInt(v, what);
    if (i < 0) throw InputError(what + " must be a non-negative integer");
    return static_cast<std::uint32_t>(i);
}

bool optionalBool(const val& obj, const char* field, bool fallback, const std::string& what) {
    const val v = obj[field];
    if (!present(v)) return fallback;
    if (v.isTrue()) return true;
    if (v.isFalse()) return false;
    throw InputError(what + "." + field + " must be a boolean");
}

std::vector<val> arrayItems(const val& v, const std::string& what) {
    if (!isArray(v)) throw InputError(what + " must be an array");
    const auto n = v["length"].as<std::size_t>();
    std::vector<val> out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) out.push_back(v[i]);
    return out;
}

a::Vec3 vec3(const val& v, const std::string& what) {
    const auto items = arrayItems(v, what);
    if (items.size() != 3) throw InputError(what + " must be [x, y, z]");
    return {requireNumber(items[0], what + "[0]"), requireNumber(items[1], what + "[1]"),
            requireNumber(items[2], what + "[2]")};
}

a::Vec3 optionalVec3(const val& obj, const char* field, const a::Vec3& fallback, const std::string& what) {
    const val v = obj[field];
    return present(v) ? vec3(v, what + "." + field) : fallback;
}

val jsVec(const a::Vec3& p) {
    val out = val::array();
    out.call<void>("push", p.x());
    out.call<void>("push", p.y());
    out.call<void>("push", p.z());
    return out;
}

template <typename T>
val idArray(const std::vector<T>& ids) {
    val out = val::array();
    for (const T& id : ids) out.call<void>("push", static_cast<double>(id));
    return out;
}

std::vector<std::uint32_t> idList(const val& v, const std::string& what) {
    std::vector<std::uint32_t> out;
    for (const val& x : arrayItems(v, what)) out.push_back(requireId(x, what + "[]"));
    return out;
}

template <typename T>
val typedArray(const char* constructor, const std::vector<T>& data) {
    return val::global(constructor).new_(emscripten::typed_memory_view(data.size(), data.data()));
}

// Placement {position: [x, y, z], rotation: [x, y, z, w]} (unit quaternion) or
// {position, axis: [x, y, z], angle: degrees}. Missing fields: identity.
a::Transform transformFromJs(const val& v, const std::string& what) {
    a::Transform t;
    if (!present(v)) return t;
    if (!isObject(v)) throw InputError(what + " must be an object");
    t.position = optionalVec3(v, "position", a::Vec3::Zero(), what);
    if (present(v["rotation"])) {
        const auto q = arrayItems(v["rotation"], what + ".rotation");
        if (q.size() != 4) throw InputError(what + ".rotation must be a quaternion [x, y, z, w]");
        a::Quat quat(requireNumber(q[3], what + ".rotation[3]"), requireNumber(q[0], what + ".rotation[0]"),
                     requireNumber(q[1], what + ".rotation[1]"), requireNumber(q[2], what + ".rotation[2]"));
        if (!(quat.norm() > 1e-12)) throw InputError(what + ".rotation must not be zero");
        t.rotation = quat.normalized();
    } else if (present(v["axis"])) {
        const a::Vec3 axis = vec3(v["axis"], what + ".axis");
        if (!(axis.norm() > 1e-12)) throw InputError(what + ".axis must not be zero");
        t.rotation = a::Transform::fromAxisAngle(axis, optionalNumber(v, "angle", 0.0, what) * kPi / 180.0).rotation;
    }
    return t;
}

val transformToJs(const a::Transform& t) {
    val out = val::object();
    out.set("position", jsVec(t.position));
    val q = val::array();
    q.call<void>("push", t.rotation.x());
    q.call<void>("push", t.rotation.y());
    q.call<void>("push", t.rotation.z());
    q.call<void>("push", t.rotation.w());
    out.set("rotation", q);
    // Column-major 4×4 (three.js Matrix4.fromArray).
    const a::Mat3 r = t.rotationMatrix();
    val mtx = val::array();
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            double x;
            if (c < 3) x = row < 3 ? r(row, c) : 0.0;
            else x = row < 3 ? t.position[row] : 1.0;
            mtx.call<void>("push", x);
        }
    }
    out.set("matrix", mtx);
    return out;
}

a::OccurrencePath pathFromJs(const val& v, const std::string& what) {
    a::OccurrencePath p = idList(v, what);
    if (p.empty()) throw InputError(what + " must not be empty");
    return p;
}

m::ElementKind kindFromString(const std::string& s, const std::string& what) {
    if (s == "face") return m::ElementKind::Face;
    if (s == "edge") return m::ElementKind::Edge;
    if (s == "vertex") return m::ElementKind::Vertex;
    throw InputError(what + ": unknown element kind '" + s + "' (face, edge, vertex)");
}

const char* importedDimensionName(k::PmiDimensionType type) {
    switch (type) {
        case k::PmiDimensionType::LinearDistance: return "distance";
        case k::PmiDimensionType::Angle: return "angle";
        case k::PmiDimensionType::Diameter: return "diameter";
        case k::PmiDimensionType::Radius: return "radius";
        case k::PmiDimensionType::Length: return "length";
    }
    return "distance";
}

const char* kindName(m::ElementKind k) {
    switch (k) {
        case m::ElementKind::Face: return "face";
        case m::ElementKind::Edge: return "edge";
        case m::ElementKind::Vertex: return "vertex";
    }
    return "face";
}

a::EntityUse useFromString(const std::string& s, const std::string& what) {
    if (s == "auto") return a::EntityUse::Auto;
    if (s == "axis") return a::EntityUse::Axis;
    if (s == "point") return a::EntityUse::Point;
    throw InputError(what + ": unknown use '" + s + "' (auto, axis, point)");
}

const char* useName(a::EntityUse u) {
    switch (u) {
        case a::EntityUse::Auto: return "auto";
        case a::EntityUse::Axis: return "axis";
        case a::EntityUse::Point: return "point";
    }
    return "auto";
}

// Reference {path: [occurrence ids], kind, index | name, use}.
a::GeometryRef refFromJs(const val& v, const std::string& what, bool requireElement = true,
                         const a::AssemblyDocument* doc = nullptr) {
    if (!isObject(v)) throw InputError(what + " must be an object");
    a::GeometryRef r;
    // {path, reference}: the mate reference of the part by name (docs/assembly/ASSEMBLY_DOCUMENT.md, section 18).
    if (present(v["reference"])) {
        if (!doc) throw InputError(what + ".reference is not supported here");
        const std::string name = requireString(v["reference"], what + ".reference");
        const a::OccurrencePath path = pathFromJs(v["path"], what + ".path");
        return take(doc->referenceGeometry(path, name));
    }
    // A side through a pattern instance by its key (docs/assembly/ASSEMBLY_DOCUMENT.md, section 5);
    // the path may then be empty.
    if (present(v["instance"])) {
        const val i = v["instance"];
        if (!isObject(i)) throw InputError(what + ".instance must be {pattern, key}");
        r.instance = a::PatternInstanceRef{requireId(i["pattern"], what + ".instance.pattern"),
                                           requireString(i["key"], what + ".instance.key")};
        if (present(v["path"])) r.path = pathFromJs(v["path"], what + ".path");
    } else {
        r.path = pathFromJs(v["path"], what + ".path");
    }
    if (!requireElement && !present(v["kind"])) return r;
    r.element.kind = kindFromString(optionalString(v, "kind", "face", what), what + ".kind");
    if (present(v["index"])) r.element.index = requireId(v["index"], what + ".index");
    else if (present(v["name"])) r.element.name = requireString(v["name"], what + ".name");
    else if (requireElement) throw InputError(what + " needs index or name");
    r.use = useFromString(optionalString(v, "use", "auto", what), what + ".use");
    return r;
}

val refToJs(const a::GeometryRef& r) {
    val out = val::object();
    out.set("path", idArray(r.path));
    out.set("kind", std::string(kindName(r.element.kind)));
    if (r.element.index) out.set("index", static_cast<double>(*r.element.index));
    if (!r.element.name.empty()) out.set("name", r.element.name);
    out.set("use", std::string(useName(r.use)));
    if (r.instance) {
        val i = val::object();
        i.set("pattern", static_cast<double>(r.instance->pattern));
        i.set("key", r.instance->key);
        out.set("instance", i);
    }
    return out;
}

a::MateType mateTypeFromString(const std::string& s, const std::string& what) {
    static const std::map<std::string, a::MateType> types = {
        {"coincident", a::MateType::Coincident}, {"concentric", a::MateType::Concentric},
        {"distance", a::MateType::Distance},     {"angle", a::MateType::Angle},
        {"parallel", a::MateType::Parallel},     {"perpendicular", a::MateType::Perpendicular},
        {"tangent", a::MateType::Tangent},       {"rigid", a::MateType::Rigid},
        {"limit-distance", a::MateType::LimitDistance}, {"limit-angle", a::MateType::LimitAngle},
        {"symmetric", a::MateType::Symmetric},   {"width", a::MateType::Width},
        {"cam", a::MateType::Cam},               {"slot", a::MateType::Slot},
        {"path", a::MateType::Path},             {"screw", a::MateType::Screw},
        {"rack-pinion", a::MateType::RackPinion}, {"hinge", a::MateType::Hinge},
        {"universal", a::MateType::Universal},   {"linear-coupling", a::MateType::LinearCoupling},
    };
    auto it = types.find(s);
    if (it == types.end()) {
        throw InputError(what + ": unknown mate type '" + s +
                         "' (coincident, concentric, distance, angle, parallel, perpendicular, tangent, rigid, "
                         "limit-distance, limit-angle, symmetric, width, cam, slot, path, screw, rack-pinion, hinge, "
                         "universal, linear-coupling)");
    }
    return it->second;
}

std::string mateTypeName(a::MateType t) {
    if (t == a::MateType::LimitDistance) return "limit-distance";
    if (t == a::MateType::LimitAngle) return "limit-angle";
    if (t == a::MateType::RackPinion) return "rack-pinion";
    if (t == a::MateType::LinearCoupling) return "linear-coupling";
    std::string s = a::toString(t);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

a::Alignment alignmentFromString(const std::string& s, const std::string& what) {
    if (s == "closest") return a::Alignment::Closest;
    if (s == "aligned") return a::Alignment::Aligned;
    if (s == "anti-aligned") return a::Alignment::AntiAligned;
    throw InputError(what + ": unknown alignment '" + s + "' (closest, aligned, anti-aligned)");
}

const char* alignmentName(a::Alignment al) {
    switch (al) {
        case a::Alignment::Closest: return "closest";
        case a::Alignment::Aligned: return "aligned";
        case a::Alignment::AntiAligned: return "anti-aligned";
    }
    return "closest";
}

// Angular values (degrees in JS, radians in the kernel): angle and limit-angle mates.
// A2: hinge (limits), path (yaw, pitch) and universal (input fork angle) are angular as well.
bool angularMate(a::MateType t) {
    return t == a::MateType::Angle || t == a::MateType::LimitAngle || t == a::MateType::Hinge ||
           t == a::MateType::Path || t == a::MateType::Universal;
}

// Mate {type, a, b, value (mm; angle: degrees; width: fraction), max (limit mates), alignment,
// internal, lockRotation, extra: [GeometryRef] (symmetric: plane; width: second faces; angle:
// reference direction), name}.
a::MateSpec mateFromJs(const val& v, const a::AssemblyDocument* doc = nullptr) {
    if (!isObject(v)) throw InputError("mate must be an object");
    a::MateSpec spec;
    spec.type = mateTypeFromString(requireString(v["type"], "mate.type"), "mate.type");
    const bool rigid = spec.type == a::MateType::Rigid;
    spec.a = refFromJs(v["a"], "mate.a", !rigid, doc);
    spec.b = refFromJs(v["b"], "mate.b", !rigid, doc);
    const double value = optionalNumber(v, "value", 0.0, "mate");
    spec.value = angularMate(spec.type) ? value * kPi / 180.0 : value;
    const double max = optionalNumber(v, "max", 0.0, "mate");
    spec.valueMax = angularMate(spec.type) ? max * kPi / 180.0 : max;
    spec.alignment = alignmentFromString(optionalString(v, "alignment", "closest", "mate"), "mate.alignment");
    spec.internalTangency = optionalBool(v, "internal", false, "mate");
    spec.lockRotation = optionalBool(v, "lockRotation", false, "mate");
    spec.leftHanded = optionalBool(v, "leftHanded", false, "mate");
    spec.followTangent = optionalBool(v, "followTangent", false, "mate");
    if (present(v["extra"])) {
        int k = 0;
        for (const val& e : arrayItems(v["extra"], "mate.extra")) spec.extra.push_back(refFromJs(e, "mate.extra[" + std::to_string(k++) + "]", true, doc));
    }
    spec.name = optionalString(v, "name", "", "mate");
    return spec;
}

const char* limitStateName(a::LimitState s) {
    switch (s) {
        case a::LimitState::Inactive: return "inactive";
        case a::LimitState::AtMin: return "min";
        case a::LimitState::AtMax: return "max";
    }
    return "inactive";
}

val entityToJs(const a::Entity& e) {
    val out = val::object();
    std::string t = a::toString(e.type);
    for (char& c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    out.set("type", t);
    out.set("point", jsVec(e.point));
    if (e.type != a::EntityType::Point && e.type != a::EntityType::Sphere) out.set("direction", jsVec(e.direction));
    if (e.type == a::EntityType::Cylinder || e.type == a::EntityType::Sphere) out.set("radius", e.radius);
    return out;
}

k::AssemblyColor colorFromJs(const val& v, const std::string& what) {
    const auto c = arrayItems(v, what);
    if (c.size() != 3 && c.size() != 4) throw InputError(what + " must be [r, g, b] or [r, g, b, alpha] in 0..1");
    k::AssemblyColor out;
    out.r = requireNumber(c[0], what);
    out.g = requireNumber(c[1], what);
    out.b = requireNumber(c[2], what);
    if (c.size() == 4) out.alpha = requireNumber(c[3], what);
    return out;
}

val colorToJs(const std::optional<k::AssemblyColor>& c) {
    if (!c) return val::null();
    val out = val::array();
    out.call<void>("push", c->r);
    out.call<void>("push", c->g);
    out.call<void>("push", c->b);
    out.call<void>("push", c->alpha);
    return out;
}

val displayStateToJs(const a::DisplayState& st);

a::PartProperties propertiesFromJs(const val& v, a::PartProperties base) {
    if (!present(v)) return base;
    if (!isObject(v)) throw InputError("properties must be an object");
    base.designation = optionalString(v, "designation", base.designation, "properties");
    base.name = optionalString(v, "name", base.name, "properties");
    base.material = optionalString(v, "material", base.material, "properties");
    const val d = v["density"];
    if (d.isNull()) base.density.reset();
    else if (!d.isUndefined()) {
        const double rho = requireNumber(d, "properties.density");
        if (!(rho > 0)) throw InputError("properties.density must be positive (kg/m^3)");
        base.density = rho;
    }
    const val sc = v["sectionCut"];
    if (sc.isNull()) base.sectionCut.reset();
    else if (!sc.isUndefined()) {
        if (sc.typeOf().as<std::string>() != "boolean") throw InputError("properties.sectionCut must be a boolean or null");
        base.sectionCut = sc.as<bool>();
    }
    // Purchased item (docs/assembly/ANALYSIS.md): massOverride kg, centerOfMass [x, y, z] mm in the part's CS.
    const val mo = v["massOverride"];
    if (mo.isNull()) {
        base.massOverride.reset();
        base.centerOfMassOverride.reset();
    } else if (!mo.isUndefined()) {
        base.massOverride = requireNumber(mo, "properties.massOverride");
    }
    const val cm = v["centerOfMass"];
    if (cm.isNull()) base.centerOfMassOverride.reset();
    else if (!cm.isUndefined()) {
        const a::Vec3 c = vec3(cm, "properties.centerOfMass");
        base.centerOfMassOverride = std::array<double, 3>{c.x(), c.y(), c.z()};
    }
    return base;
}

val propertiesToJs(const a::PartProperties& p) {
    val out = val::object();
    out.set("designation", p.designation);
    out.set("name", p.name);
    out.set("material", p.material);
    out.set("density", p.density ? val(*p.density) : val::null());
    out.set("sectionCut", p.sectionCut ? val(*p.sectionCut) : val::null());
    out.set("massOverride", p.massOverride ? val(*p.massOverride) : val::null());
    out.set("centerOfMass", p.centerOfMassOverride ? jsVec(a::Vec3((*p.centerOfMassOverride)[0], (*p.centerOfMassOverride)[1], (*p.centerOfMassOverride)[2])) : val::null());
    return out;
}

// ------------------------------------------------------------------ fastener standards

struct StandardName {
    f::FastenerStandard standard;
    const char* id;
};

const std::vector<StandardName>& standardNames() {
    static const std::vector<StandardName> names = {
        {f::FastenerStandard::Gost7798, "gost-7798"},   {f::FastenerStandard::Iso4014, "iso-4014"},
        {f::FastenerStandard::Iso4017, "iso-4017"},     {f::FastenerStandard::Gost11738, "gost-11738"},
        {f::FastenerStandard::Iso4762, "iso-4762"},     {f::FastenerStandard::Gost5915, "gost-5915"},
        {f::FastenerStandard::Iso4032, "iso-4032"},     {f::FastenerStandard::Gost11371, "gost-11371"},
        {f::FastenerStandard::Iso7089, "iso-7089"},     {f::FastenerStandard::Gost6402, "gost-6402"},
        {f::FastenerStandard::Gost3128, "gost-3128"},   {f::FastenerStandard::Iso2338, "iso-2338"},
    };
    return names;
}

const char* standardId(f::FastenerStandard s) {
    for (const auto& n : standardNames())
        if (n.standard == s) return n.id;
    return "";
}

f::FastenerStandard standardFromJs(const val& v, const std::string& what) {
    const std::string s = requireString(v, what);
    for (const auto& n : standardNames())
        if (s == n.id) return n.standard;
    throw InputError(what + ": unknown fastener standard '" + s + "'");
}

std::string kindId(f::FastenerKind k) {
    switch (k) {
        case f::FastenerKind::HexBolt: return "hex-bolt";
        case f::FastenerKind::SocketHeadScrew: return "socket-head-screw";
        case f::FastenerKind::HexNut: return "hex-nut";
        case f::FastenerKind::PlainWasher: return "plain-washer";
        case f::FastenerKind::SpringWasher: return "spring-washer";
        case f::FastenerKind::ParallelPin: return "parallel-pin";
    }
    return "";
}

// {standard, size, length}
f::FastenerSpec fastenerSpecFromJs(const val& v, const std::string& what) {
    if (!isObject(v)) throw InputError(what + " must be an object {standard, size, length}");
    f::FastenerSpec spec;
    spec.standard = standardFromJs(v["standard"], what + ".standard");
    spec.size = requireInt(v["size"], what + ".size");
    spec.length = optionalNumber(v, "length", 0.0, what);
    spec.pitch = optionalNumber(v, "pitch", 0.0, what);  // 0 — coarse (FASTENERS.md, «Мелкий шаг»)
    spec.strengthClass = optionalString(v, "strengthClass", "", what);
    return spec;
}

// Definition of the fastener in the document: an existing part with the same designation and
// the same volume is reused so that the BOM counts one position.
a::DefinitionId fastenerDefinition(a::AssemblyDocument& doc, const f::FastenerSpec& spec) {
    f::Fastener fastener = take(f::makeFastener(spec));
    for (const a::Definition& d : doc.definitions()) {
        if (d.kind == a::DefinitionKind::Part && d.properties.name == fastener.properties.designation &&
            d.name == fastener.properties.designation) {
            return d.id;
        }
    }
    return take(f::addFastenerPart(doc, fastener));
}

// ------------------------------------------------------------------ state → JS

int occurrenceDof(const a::DocumentSolveReport& report, const a::Occurrence& o, bool* shared) {
    *shared = false;
    if (o.fixed) return 0;
    for (const auto& s : report.subsystems) {
        if (std::find(s.occurrences.begin(), s.occurrences.end(), o.id) != s.occurrences.end()) {
            *shared = s.components.size() > 1;
            return s.dof;
        }
    }
    return 6;
}

val solveReportToJs(const a::DocumentSolveReport& r) {
    val out = val::object();
    out.set("success", r.success);
    out.set("totalDof", r.totalDof);
    out.set("residualNorm", r.residualNorm);
    val subs = val::array();
    for (const auto& s : r.subsystems) {
        val o = val::object();
        o.set("occurrences", idArray(s.occurrences));
        val comps = val::array();
        for (const auto& c : s.components) comps.call<void>("push", idArray(c));
        o.set("components", comps);
        o.set("mates", idArray(s.mates));
        o.set("status", std::string(a::toString(s.status)));
        o.set("dof", s.dof);
        o.set("rank", s.rank);
        o.set("redundantMates", idArray(s.redundantMates));
        o.set("conflictingMates", idArray(s.conflictingMates));
        val limits = val::array();
        for (const a::DocumentMateLimit& l : s.limits) {
            val x = val::object();
            x.set("mate", static_cast<double>(l.mate));
            x.set("state", std::string(limitStateName(l.state)));
            x.set("measure", l.measure);  // mm or rad
            limits.call<void>("push", x);
        }
        o.set("limits", limits);
        subs.call<void>("push", o);
    }
    out.set("subsystems", subs);
    out.set("brokenMates", idArray(r.brokenMates));
    out.set("suppressedMates", idArray(r.suppressedMates));
    return out;
}

const std::vector<ConfigurationEntry>* subassemblyConfigurations(const std::string& source);
a::LoadOptions memoryLoadOptions();
val rulesToJs(const a::SimplifyRules& r);
std::vector<ConfigurationEntry> configurationEntriesOfText(const std::string& text);

// Diagnostics of the current positions without changing the document (solved copy).
a::DocumentSolveReport currentReport(const a::AssemblyDocument& doc) {
    a::AssemblyDocument copy = doc;
    return take(copy.solve());
}

val mateToJs(const a::DocumentMate& mt, const a::DocumentSolveReport& report, a::DefinitionId container) {
    val x = val::object();
    x.set("id", static_cast<double>(mt.id));
    x.set("definition", static_cast<double>(container));
    x.set("type", mateTypeName(mt.spec.type));
    x.set("name", mt.spec.name);
    x.set("a", refToJs(mt.spec.a));
    x.set("b", refToJs(mt.spec.b));
    const bool angular = angularMate(mt.spec.type);
    x.set("value", angular ? mt.spec.value * 180.0 / kPi : mt.spec.value);
    x.set("max", angular ? mt.spec.valueMax * 180.0 / kPi : mt.spec.valueMax);
    x.set("alignment", std::string(alignmentName(mt.spec.alignment)));
    x.set("internal", mt.spec.internalTangency);
    x.set("lockRotation", mt.spec.lockRotation);
    x.set("leftHanded", mt.spec.leftHanded);
    x.set("followTangent", mt.spec.followTangent);
    val extra = val::array();
    for (const a::GeometryRef& e : mt.spec.extra) extra.call<void>("push", refToJs(e));
    x.set("extra", extra);
    // Limit mates: state in the current solution (active set) and the measured value.
    val limit = val::null();
    for (const auto& sub : report.subsystems)
        for (const a::DocumentMateLimit& l : sub.limits)
            if (l.mate == mt.id) {
                limit = val::object();
                limit.set("state", std::string(limitStateName(l.state)));
                limit.set("measure", angular ? l.measure * 180.0 / kPi : l.measure);
            }
    x.set("limit", limit);
    x.set("suppressed", mt.suppressed);
    x.set("broken", mt.brokenReason);
    std::string status = "solved";
    if (mt.broken()) status = "broken";
    else if (mt.suppressed || std::count(report.suppressedMates.begin(), report.suppressedMates.end(), mt.id))
        status = "suppressed";
    for (const auto& sub : report.subsystems) {
        if (std::count(sub.conflictingMates.begin(), sub.conflictingMates.end(), mt.id)) status = "conflicting";
        else if (std::count(sub.redundantMates.begin(), sub.redundantMates.end(), mt.id)) status = "redundant";
        else if (std::count(sub.mates.begin(), sub.mates.end(), mt.id) && sub.status != a::SubsystemStatus::Solved &&
                 status == "solved")
            status = "unsolved";
    }
    x.set("status", status);
    return x;
}

val occurrencesToJs(const a::AssemblyDocument& doc, const a::Definition& def, const a::DocumentSolveReport* report) {
    val list = val::array();
    for (const a::Occurrence& o : def.occurrences) {
        val x = val::object();
        x.set("id", static_cast<double>(o.id));
        x.set("name", o.name);
        x.set("definition", static_cast<double>(o.definition));
        x.set("placement", transformToJs(o.placement));
        x.set("fixed", o.fixed);
        x.set("suppressed", o.suppressed);
        x.set("designation", o.designation);
        x.set("color", colorToJs(o.color));
        x.set("pattern", o.pattern ? val(static_cast<double>(*o.pattern)) : val::null());
        x.set("flexible", o.flexible);
        if (o.flexible) {
            // Parts of a flexible subassembly: path, placement in the occurrence frame, fixed.
            val comps = val::array();
            if (auto list = doc.flexibleComponents(o.id)) {
                for (const auto& [path, pose] : list.value()) {
                    val c = val::object();
                    c.set("path", idArray(path));
                    c.set("placement", transformToJs(pose.placement));
                    c.set("fixed", pose.fixed);
                    comps.call<void>("push", c);
                }
            }
            x.set("components", comps);
        }
        if (report) {
            bool shared = false;
            x.set("dof", occurrenceDof(*report, o, &shared));
            x.set("dofShared", shared);
        }
        const a::Definition& child = doc.definitionInfo(o.definition);
        x.set("kind", std::string(child.kind == a::DefinitionKind::Part ? "part" : "assembly"));
        if (child.kind == a::DefinitionKind::Assembly) x.set("children", occurrencesToJs(doc, child, nullptr));
        list.call<void>("push", x);
    }
    return list;
}

// Reference mesh component (docs/assembly/ASSEMBLY_DOCUMENT.md, section 14): {id, name, fileName,
// format, bytes, unit, placement, visible, opacity, report, properties (world mesh)}.
val referenceMeshToJs(const a::AssemblyDocument& doc, const a::ReferenceMeshComponent& m) {
    namespace wa = bendcore::wasm_analysis;
    val x = val::object();
    x.set("id", static_cast<double>(m.id));
    x.set("name", m.name);
    x.set("fileName", m.fileName);
    x.set("format", std::string(k::toString(m.format)));
    x.set("bytes", static_cast<double>(m.data->size()));
    x.set("unit", m.unit);
    x.set("placement", transformToJs(m.placement));
    x.set("visible", m.visible);
    x.set("opacity", m.opacity);
    x.set("report", wa::meshReportToJs(m.parsed->report));
    auto world = doc.worldReferenceMesh(m.id);
    x.set("properties", world ? wa::meshPropertiesToJs(k::meshProperties(world.value())) : val::null());
    return x;
}

val savedSectionToJs(const a::AssemblyDocument& doc, const bendcore::modeling::SavedSection& e);
val savedMeasurementToJs(const a::AssemblyMeasurementInfo& i);

val sensorToJs(const a::AssemblySensor& e) {
    val o = val::object();
    o.set("id", e.id);
    o.set("name", e.name);
    o.set("kind", std::string(a::toString(e.kind)));
    o.set("condition", std::string(a::toString(e.condition)));
    o.set("threshold", e.threshold);
    o.set("thresholdMax", e.thresholdMax);
    val pa = val::array();
    for (const a::OccurrencePath& p : e.a) pa.call<void>("push", idArray(p));
    val pb = val::array();
    for (const a::OccurrencePath& p : e.b) pb.call<void>("push", idArray(p));
    o.set("a", pa);
    o.set("b", pb);
    o.set("measurement", e.measurement);
    o.set("enabled", e.enabled);
    return o;
}

val visualizationSettingsToJs(const a::VisualizationSettings& v) {
    val o = val::object();
    o.set("mode", std::string(a::toString(v.mode)));
    o.set("property", v.property);
    o.set("descending", v.descending);
    return o;
}

val collisionSettingsToJs(const a::CollisionSettings& c) {
    val o = val::object();
    o.set("mode", std::string(a::toString(c.mode)));
    o.set("physical", c.physical);
    o.set("sound", c.sound);
    return o;
}

a::CollisionSettings collisionFromJs(const val& v, a::CollisionSettings base) {
    if (!isObject(v)) throw InputError("changes must be an object");
    if (present(v["mode"])) {
        const std::string text = requireString(v["mode"], "changes.mode");
        const auto m = a::collisionModeFromString(text);
        if (!m) throw InputError("changes.mode must be off, highlight or stop");
        base.mode = *m;
    }
    base.physical = optionalBool(v, "physical", base.physical, "changes");
    base.sound = optionalBool(v, "sound", base.sound, "changes");
    return base;
}

val collisionContactToJs(const a::CollisionContact& c) {
    val o = val::object();
    o.set("a", idArray(c.pathA));
    o.set("b", idArray(c.pathB));
    o.set("nameA", c.nameA);
    o.set("nameB", c.nameB);
    o.set("containment", c.containment);
    o.set("volume", c.volume);
    o.set("note", c.note);
    o.set("point", jsVec(c.point));
    return o;
}

val collisionContactsToJs(const std::vector<a::CollisionContact>& list) {
    val out = val::array();
    for (const a::CollisionContact& c : list) out.call<void>("push", collisionContactToJs(c));
    return out;
}

val analysisSettingsToJs(const a::AnalysisSettings& st) {
    val o = val::object();
    o.set("clearanceThreshold", st.clearanceThreshold);
    o.set("coaxialityTolerance", st.coaxialityTolerance);
    o.set("coaxialityAngle", st.coaxialityAngle);
    o.set("diameterTolerance", st.diameterTolerance);
    o.set("interferenceVolumeTolerance", st.interferenceVolumeTolerance);
    o.set("fastenerFilter", st.fastenerFilter);
    o.set("separateCoincidentFaces", st.separateCoincidentFaces);
    return o;
}

val patternSpecToJs(const a::PatternSpec& spec);

// The chain of subassemblies being edited in place: [{definition, name}] from the assembly inwards.
val editToJs(const Session& s) {
    val out = val::object();
    val levels = val::array();
    for (const SavedLevel& l : s.levels) {
        val x = val::object();
        x.set("definition", static_cast<double>(l.definition));
        x.set("name", l.name);
        levels.call<void>("push", x);
    }
    out.set("levels", levels);
    out.set("depth", static_cast<double>(s.levels.size()));
    out.set("root", s.levels.empty() ? s.history.document().name() : s.levels.front().parent.document().name());
    return out;
}

// External subassemblies whose file differs from the loaded one or has unsaved edits made in place.
val externalChangesToJs(const a::AssemblyDocument& doc) {
    val list = val::array();
    for (const a::ExternalSourceChange& c : doc.externalSourceChanges(memoryLoadOptions())) {
        // A part whose file the page never registered (it came from an assembly file with embedded geometry) is not
        // "missing": the page has no files, only what it registered.
        if (c.kind == a::DefinitionKind::Part && c.state == a::ExternalSourceState::Missing) continue;
        val x = val::object();
        x.set("definition", static_cast<double>(c.definition));
        x.set("name", c.name);
        x.set("source", c.source);
        x.set("kind", std::string(c.kind == a::DefinitionKind::Part ? "part" : "assembly"));
        x.set("state", std::string(a::toString(c.state)));
        x.set("message", c.message);
        list.call<void>("push", x);
    }
    return list;
}

val pathJs(const std::vector<std::uint32_t>& path) { return idArray(path); }

val linkStatusToJs(const a::ExternalLinkStatus& l) {
    val x = val::object();
    x.set("definition", static_cast<double>(l.definition));
    x.set("definitionName", l.definitionName);
    x.set("reference", l.link.reference);
    x.set("name", l.link.name);
    x.set("kind", l.link.kind);
    x.set("state", std::string(m::toString(l.state)));
    x.set("message", l.message);
    x.set("frozen", l.link.frozen);
    x.set("locked", l.link.locked);
    x.set("broken", l.link.broken);
    x.set("lost", l.link.lost);
    x.set("sourceName", l.link.sourceName);
    x.set("sourcePath", pathJs(l.link.sourcePath));
    x.set("hostPath", pathJs(l.link.hostPath));
    return x;
}

// The external links of the parts of the assembly with their state (stale icons of the tree).
// ------------------------------------------------------------------ skeleton and layout (docs/assembly/SKELETON.md)

val layoutSolutionToJs(const a::LayoutSolution& s) {
    val out = val::object();
    out.set("converged", s.converged);
    out.set("dof", s.dof);
    out.set("redundant", s.redundant);
    out.set("residual", s.residual);
    val poses = val::array();
    for (const a::LayoutPose& p : s.poses) {
        val x = val::object();
        x.set("instance", static_cast<double>(p.instance));
        x.set("block", p.block);
        x.set("x", p.x);
        x.set("y", p.y);
        x.set("angle", p.angle);
        poses.call<void>("push", x);
    }
    out.set("poses", poses);
    return out;
}

// The layout sketch of the state: null without one; {blocks, dimensions, thickness, bindings, solution | error}.
val layoutToJs(const a::AssemblyDocument& doc) {
    if (!doc.layout()) return val::null();
    const a::LayoutSketch& l = *doc.layout();
    val out = val::object();
    val blocks = val::array();
    for (const m::SketchBlockDef& b : l.data.blocks) blocks.call<void>("push", val(b.name));
    out.set("blocks", blocks);
    val dims = val::array();
    for (std::size_t i = 0; i < l.data.constraints.size(); ++i) {
        const m::SketchConstraintDef& c = l.data.constraints[i];
        const char* type = c.type == m::SketchConstraintType::Distance    ? "distance"
                           : c.type == m::SketchConstraintType::DistanceX ? "distanceX"
                           : c.type == m::SketchConstraintType::DistanceY ? "distanceY"
                           : c.type == m::SketchConstraintType::Angle     ? "angle"
                                                                           : nullptr;
        if (!type) continue;
        val d = val::object();
        d.set("constraint", static_cast<double>(i));
        d.set("type", std::string(type));
        d.set("value", c.value);
        d.set("driven", c.driven);
        dims.call<void>("push", d);
    }
    out.set("dimensions", dims);
    out.set("thickness", l.thickness);
    val bindings = val::array();
    for (const a::LayoutBinding& b : l.bindings) {
        val x = val::object();
        x.set("instance", static_cast<double>(b.instance));
        x.set("occurrence", static_cast<double>(b.occurrence));
        x.set("level", b.level);
        // A component moved into a subassembly is not driven by the layout (its pose would be in the wrong frame).
        x.set("outside", !b.path.empty());
        x.set("path", idArray(b.path));
        bindings.call<void>("push", x);
    }
    out.set("bindings", bindings);
    auto solution = doc.solveLayout();
    if (solution) out.set("solution", layoutSolutionToJs(solution.value()));
    else out.set("error", solution.error().message);
    return out;
}

val externalLinksToJs(const a::AssemblyDocument& doc) {
    val list = val::array();
    for (const a::ExternalLinkStatus& l : doc.externalLinks()) list.call<void>("push", linkStatusToJs(l));
    return list;
}

// The dependency graph of the parts: null without a cycle, else the message and the chain of the edges (names for the
// tree and the message of the page).
val dependencyCycleToJs(const a::AssemblyDocument& doc) {
    const a::DependencyGraph graph = doc.dependencyGraph();
    if (graph.acyclic()) return val::null();
    val out = val::object();
    out.set("message", graph.cycleMessage);
    val chain = val::array();
    for (const a::DependencyEdge& e : graph.cycle) {
        val x = val::object();
        x.set("provider", static_cast<double>(e.provider));
        x.set("providerName", doc.definitionInfo(e.provider).name);
        x.set("dependent", static_cast<double>(e.dependent));
        x.set("dependentName", doc.definitionInfo(e.dependent).name);
        x.set("kind", std::string(e.kind == a::DependencyEdge::Kind::Adaptive ? "adaptive" : "externalReference"));
        x.set("reference", e.reference);
        x.set("description", e.description);
        chain.call<void>("push", x);
    }
    out.set("chain", chain);
    return out;
}

val adaptiveResultsToJs(const std::vector<a::AdaptiveParameterResult>& list) {
    val out = val::array();
    for (const a::AdaptiveParameterResult& r : list) {
        val x = val::object();
        x.set("definition", static_cast<double>(r.definition));
        x.set("definitionName", r.definitionName);
        x.set("variable", r.variable);
        x.set("before", r.before);
        x.set("value", r.value);
        x.set("changed", r.changed);
        x.set("atBound", r.atBound);
        out.call<void>("push", x);
    }
    return out;
}

// The part being edited in context: features, links (with the count of edges), the volume.
val contextToJs(const Session& s) {
    if (!s.context) return val::null();
    const ContextEdit& c = *s.context;
    val out = val::object();
    out.set("definition", static_cast<double>(c.definition));
    out.set("occurrence", static_cast<double>(c.occurrence));
    out.set("name", c.name);
    out.set("dirty", c.dirty);
    out.set("canUndo", c.part.canUndo());
    out.set("canRedo", c.part.canRedo());
    val features = val::array();
    for (const std::string& id : c.part.featureIds()) {
        auto f = c.part.feature(id);
        if (!f) continue;
        val x = val::object();
        x.set("id", f.value().id);
        x.set("type", f.value().type);
        x.set("label", f.value().label);
        x.set("state", std::string(m::toString(f.value().state)));
        val params = val::object();
        for (const auto& [k, v] : f.value().parameters) params.set(k, v);
        x.set("parameters", params);
        val opts = val::object();
        for (const auto& [k, v] : f.value().options) opts.set(k, v);
        x.set("options", opts);
        val messages = val::array();
        for (const std::string& msg : f.value().messages) messages.call<void>("push", msg);
        x.set("messages", messages);
        features.call<void>("push", x);
    }
    out.set("features", features);
    val links = val::array();
    for (const m::ExternalReferenceInfo& i : c.part.externalReferences()) {
        val x = val::object();
        x.set("reference", i.saved.id);
        x.set("name", i.saved.name);
        x.set("kind", std::string(m::toString(i.saved.kind)));
        x.set("state", std::string(m::toString(i.state)));
        x.set("frozen", i.saved.frozen);
        x.set("locked", i.saved.locked);
        x.set("broken", i.saved.broken);
        x.set("lost", i.saved.lost);
        x.set("message", i.saved.lostReason);
        x.set("sourceName", i.saved.sourceName);
        x.set("sourcePath", pathJs(i.saved.sourcePath));
        x.set("hostPath", pathJs(i.saved.hostPath));
        x.set("edges", static_cast<double>(i.edgeCount));
        val used = val::array();
        for (const std::string& u : i.usedBy) used.call<void>("push", u);
        x.set("usedBy", used);
        links.call<void>("push", x);
    }
    out.set("links", links);
    // Variables of the part and the adaptive mark of each (docs/assembly/IN_CONTEXT.md, section 9).
    val variables = val::array();
    const std::vector<m::AdaptiveParameter> marked = c.part.adaptiveParameters();
    for (const auto& [name, expression] : c.part.variables()) {
        val x = val::object();
        x.set("name", name);
        x.set("expression", expression);
        auto value = c.part.variableValue(name);
        x.set("value", value ? val(value.value()) : val::null());
        const auto at = std::find_if(marked.begin(), marked.end(), [&](const m::AdaptiveParameter& a) { return a.variable == name; });
        x.set("adaptive", at != marked.end());
        x.set("min", at != marked.end() && at->min ? val(*at->min) : val::null());
        x.set("max", at != marked.end() && at->max ? val(*at->max) : val::null());
        variables.call<void>("push", x);
    }
    out.set("variables", variables);
    const m::NamedShape shape = c.part.finalShape();
    double volume = 0.0;
    if (!shape.isNull()) {
        GProp_GProps props;
        BRepGProp::VolumeProperties(shape.shape(), props);
        volume = props.Mass();
    }
    out.set("volume", volume);
    return out;
}

val motorToJs(const a::AssemblyDocument& doc, const a::AssemblyMotor& e);
val motionStudyToJs(const a::MotionStudySettings& st);
val animationToJs(const a::AssemblyAnimation& an);

// ------------------------------------------------------------------ assembly features and hole series (B3)

val stateToJs(const Session& s);

a::Vec3 requireVector(const val& v, const std::string& what) {
    const auto items = arrayItems(v, what);
    if (items.size() != 3) throw InputError(what + " must be [x, y, z]");
    return {requireNumber(items[0], what), requireNumber(items[1], what), requireNumber(items[2], what)};
}

val vectorToJs(const a::Vec3& v) {
    val out = val::array();
    for (int i = 0; i < 3; ++i) out.call<void>("push", v[i]);
    return out;
}

a::FeaturePlacement placementOfFeature(const val& v, const std::string& what) {
    a::FeaturePlacement out;
    if (!present(v)) return out;
    if (present(v["face"])) out.face = refFromJs(v["face"], what + ".face");
    out.u = optionalNumber(v, "u", 0.0, what);
    out.v = optionalNumber(v, "v", 0.0, what);
    if (present(v["origin"])) out.origin = requireVector(v["origin"], what + ".origin");
    if (present(v["normal"])) out.normal = requireVector(v["normal"], what + ".normal");
    if (present(v["x"])) out.xAxis = requireVector(v["x"], what + ".x");
    return out;
}

val featurePlacementToJs(const a::FeaturePlacement& p) {
    val out = val::object();
    out.set("face", p.face ? refToJs(*p.face) : val::null());
    out.set("u", p.u);
    out.set("v", p.v);
    out.set("origin", vectorToJs(p.origin));
    out.set("normal", vectorToJs(p.normal));
    out.set("x", vectorToJs(p.xAxis));
    return out;
}

std::vector<a::OccurrencePath> featurePaths(const val& v, const std::string& what) {
    std::vector<a::OccurrencePath> out;
    if (!present(v)) return out;
    for (const val& p : arrayItems(v, what)) out.push_back(pathFromJs(p, what + "[]"));
    return out;
}

val featurePathsToJs(const std::vector<a::OccurrencePath>& paths) {
    val out = val::array();
    for (const a::OccurrencePath& p : paths) out.call<void>("push", idArray(p));
    return out;
}

a::AssemblyFeature featureFromJs(const val& v) {
    if (!isObject(v)) throw InputError("feature must be an object");
    a::AssemblyFeature f;
    const std::string kind = requireString(v["kind"], "feature.kind");
    const auto k = a::assemblyFeatureKindFromString(kind);
    if (!k) throw InputError("feature.kind: unknown kind '" + kind + "' (cut, hole, fillet, chamfer)");
    f.kind = *k;
    f.name = optionalString(v, "name", "", "feature");
    f.suppressed = optionalBool(v, "suppressed", false, "feature");
    f.targets = featurePaths(v["targets"], "feature.targets");
    f.placement = placementOfFeature(v["placement"], "feature.placement");
    const std::string profile = optionalString(v, "profile", "rectangle", "feature");
    if (profile != "rectangle" && profile != "circle" && profile != "sketch")
        throw InputError("feature.profile: rectangle, circle or sketch");
    f.profile = profile == "circle"   ? a::CutProfile::Circle
                : profile == "sketch" ? a::CutProfile::Sketch
                                      : a::CutProfile::Rectangle;
    // The sketch is the JSON of modeling::SketchData (sketchDataToJson of the part module), so that a
    // graphical sketch editor can pass its data as it is.
    if (present(v["sketch"])) {
        auto sketch = m::sketchDataFromJson(requireString(v["sketch"], "feature.sketch"));
        if (!sketch) throw KernelFailure(sketch.error());
        f.sketch = std::move(sketch).value();
    }
    const std::string hole = optionalString(v, "holeType", "simple", "feature");
    if (hole != "simple" && hole != "counterbore" && hole != "countersink")
        throw InputError("feature.holeType: simple, counterbore or countersink");
    f.holeType = hole == "counterbore"   ? a::AssemblyHoleType::Counterbore
                 : hole == "countersink" ? a::AssemblyHoleType::Countersink
                                         : a::AssemblyHoleType::Simple;
    f.width = optionalNumber(v, "width", f.width, "feature");
    f.height = optionalNumber(v, "height", f.height, "feature");
    f.diameter = optionalNumber(v, "diameter", f.diameter, "feature");
    f.depth = optionalNumber(v, "depth", f.depth, "feature");
    f.headDiameter = optionalNumber(v, "headDiameter", f.headDiameter, "feature");
    f.headDepth = optionalNumber(v, "headDepth", f.headDepth, "feature");
    f.headAngle = optionalNumber(v, "headAngle", f.headAngle, "feature");
    f.radius = optionalNumber(v, "radius", f.radius, "feature");
    f.distance = optionalNumber(v, "distance", f.distance, "feature");
    if (present(v["edges"]))
        for (const val& e : arrayItems(v["edges"], "feature.edges")) f.edges.push_back(refFromJs(e, "feature.edges[]"));
    return f;
}

val assemblyFeaturesToJs(const a::AssemblyDocument& doc) {
    val out = val::array();
    if (doc.assemblyFeatures().empty()) return out;
    const auto statuses = doc.assemblyFeatureStatus();
    for (std::size_t i = 0; i < doc.assemblyFeatures().size(); ++i) {
        const a::AssemblyFeature& f = doc.assemblyFeatures()[i];
        val x = val::object();
        x.set("id", f.id);
        x.set("name", f.name);
        x.set("kind", std::string(a::toString(f.kind)));
        x.set("suppressed", f.suppressed);
        x.set("targets", featurePathsToJs(f.targets));
        x.set("placement", featurePlacementToJs(f.placement));
        x.set("profile", std::string(f.profile == a::CutProfile::Circle   ? "circle"
                                     : f.profile == a::CutProfile::Sketch ? "sketch"
                                                                          : "rectangle"));
        x.set("sketch", f.sketch ? val(m::sketchDataToJson(*f.sketch)) : val::null());
        x.set("holeType", std::string(f.holeType == a::AssemblyHoleType::Counterbore   ? "counterbore"
                                      : f.holeType == a::AssemblyHoleType::Countersink ? "countersink"
                                                                                       : "simple"));
        x.set("width", f.width);
        x.set("height", f.height);
        x.set("diameter", f.diameter);
        x.set("depth", f.depth);
        x.set("headDiameter", f.headDiameter);
        x.set("headDepth", f.headDepth);
        x.set("headAngle", f.headAngle);
        x.set("radius", f.radius);
        x.set("distance", f.distance);
        val edges = val::array();
        for (const a::GeometryRef& e : f.edges) edges.call<void>("push", refToJs(e));
        x.set("edges", edges);
        val messages = val::array();
        int machined = 0;
        if (statuses) {
            for (const std::string& m : statuses.value()[i].messages) messages.call<void>("push", m);
            machined = statuses.value()[i].machined;
        }
        x.set("messages", messages);
        x.set("machined", machined);
        out.call<void>("push", x);
    }
    return out;
}

a::HoleSeriesSpec seriesFromJs(const val& v) {
    if (!isObject(v)) throw InputError("series must be an object");
    a::HoleSeriesSpec s;
    s.name = optionalString(v, "name", "", "series");
    s.thread = static_cast<int>(optionalNumber(v, "thread", s.thread, "series"));
    s.pitch = optionalNumber(v, "pitch", 0.0, "series");
    s.standard = optionalString(v, "standard", s.standard, "series");
    s.row = static_cast<int>(optionalNumber(v, "row", s.row, "series"));
    s.tappedLast = optionalBool(v, "tappedLast", true, "series");
    s.threadDepth = optionalNumber(v, "threadDepth", 0.0, "series");
    s.start = placementOfFeature(v["start"], "series.start");
    s.parts = featurePaths(v["parts"], "series.parts");
    return s;
}

val holeSeriesToJs(const a::AssemblyDocument& doc) {
    val out = val::array();
    for (const a::HoleSeries& h : doc.holeSeries()) {
        val x = val::object();
        x.set("id", h.id);
        x.set("name", h.spec.name);
        x.set("thread", h.spec.thread);
        x.set("pitch", h.spec.pitch);
        x.set("standard", h.spec.standard);
        x.set("row", h.spec.row);
        x.set("tappedLast", h.spec.tappedLast);
        x.set("threadDepth", h.spec.threadDepth);
        x.set("start", featurePlacementToJs(h.spec.start));
        x.set("parts", featurePathsToJs(h.spec.parts));
        val members = val::array();
        for (const a::HoleSeriesMember& m : h.members) {
            val y = val::object();
            y.set("path", idArray(m.path));
            y.set("role", std::string(m.role == a::SeriesHoleRole::Tapped ? "tapped" : "clearance"));
            y.set("feature", m.featureId);
            members.call<void>("push", y);
        }
        x.set("members", members);
        const auto stale = doc.holeSeriesStale(h.id);
        x.set("stale", stale && stale.value());
        x.set("autoUpdate", h.autoUpdate);
        x.set("updateError", h.updateError);
        if (h.fastener) {
            val y = val::object();
            y.set("screw", h.fastener->screwStandard);
            y.set("nut", h.fastener->nutStandard);
            y.set("headWasher", h.fastener->headWasherStandard);
            y.set("nutWasher", h.fastener->nutWasherStandard);
            y.set("protrusionPitches", h.fastener->protrusionPitches);
            y.set("engagement", h.fastener->engagement);
            y.set("strengthClass", h.fastener->strengthClass);
            y.set("length", h.fastener->length);
            val ids = val::array();
            for (const a::OccurrenceId id : h.fastener->occurrences) ids.call<void>("push", static_cast<double>(id));
            y.set("occurrences", ids);
            x.set("fastener", y);
        } else {
            x.set("fastener", val::null());
        }
        out.call<void>("push", x);
    }
    return out;
}

val asmAddAssemblyFeature(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyFeature f = featureFromJs(spec);
        std::string id;
        edit(s, "Assembly feature", [&](a::AssemblyDocument& d) { id = take(d.addAssemblyFeature(f)); }, false);
        val out = val::object();
        out.set("id", id);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

val asmEditAssemblyFeature(std::uint32_t handle, std::string id, val spec) {
    return withSession(handle, [&](Session& s) {
        a::AssemblyFeature f = featureFromJs(spec);
        // A spec without these fields keeps the values of the edited feature.
        for (const a::AssemblyFeature& old : s.active().assemblyFeatures()) {
            if (old.id != id) continue;
            if (!present(spec["suppressed"])) f.suppressed = old.suppressed;
            if (!present(spec["name"])) f.name = old.name;
        }
        edit(s, "Edit assembly feature", [&](a::AssemblyDocument& d) { check(d.editAssemblyFeature(id, f)); }, false);
        return success(stateToJs(s));
    });
}

val asmRemoveAssemblyFeature(std::uint32_t handle, std::string id) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove assembly feature", [&](a::AssemblyDocument& d) { check(d.removeAssemblyFeature(id)); }, false);
        return success(stateToJs(s));
    });
}

val asmSuppressAssemblyFeature(std::uint32_t handle, std::string id, bool suppressed) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Suppress assembly feature",
             [&](a::AssemblyDocument& d) { check(d.setAssemblyFeatureSuppressed(id, suppressed)); }, false);
        return success(stateToJs(s));
    });
}

val asmAddHoleSeries(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        const a::HoleSeriesSpec h = seriesFromJs(spec);
        std::string id;
        edit(s, "Hole series", [&](a::AssemblyDocument& d) { id = take(d.addHoleSeries(h)); });
        val out = val::object();
        out.set("id", id);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

val asmUpdateHoleSeries(std::uint32_t handle, std::string id, val spec) {
    return withSession(handle, [&](Session& s) {
        const a::HoleSeriesSpec h = seriesFromJs(spec);
        edit(s, "Edit hole series", [&](a::AssemblyDocument& d) { check(a::fasteners::updateSeriesWithFasteners(d, id, h)); });
        return success(stateToJs(s));
    });
}

val asmSetHoleSeriesAutoUpdate(std::uint32_t handle, std::string id, bool autoUpdate) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Hole series automatic update",
             [&](a::AssemblyDocument& d) { check(d.setHoleSeriesAutoUpdate(id, autoUpdate)); });
        return success(stateToJs(s));
    });
}

val asmRemoveHoleSeries(std::uint32_t handle, std::string id) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove hole series", [&](a::AssemblyDocument& d) { check(d.removeHoleSeries(id)); });
        return success(stateToJs(s));
    });
}

val asmSmartFastener(std::uint32_t handle, std::string id, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("fastener must be an object");
        a::SeriesFastener f;
        f.screwStandard = optionalString(spec, "screw", f.screwStandard, "fastener");
        f.nutStandard = optionalString(spec, "nut", "", "fastener");
        f.headWasherStandard = optionalString(spec, "headWasher", "", "fastener");
        f.nutWasherStandard = optionalString(spec, "nutWasher", "", "fastener");
        f.protrusionPitches = optionalNumber(spec, "protrusionPitches", f.protrusionPitches, "fastener");
        f.engagement = optionalNumber(spec, "engagement", f.engagement, "fastener");
        f.strengthClass = optionalString(spec, "strengthClass", "", "fastener");
        a::fasteners::SmartFastenerReport r;
        edit(s, "Smart fastener", [&](a::AssemblyDocument& d) { r = take(a::fasteners::insertSmartFastener(d, id, f)); });
        val out = val::object();
        out.set("length", r.length);
        out.set("required", r.required);
        out.set("grip", r.grip);
        out.set("screw", r.screwStandard);
        out.set("designation", r.screwDesignation);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

val stateToJs(const Session& s) {
    const a::AssemblyDocument& doc = s.active();
    const a::DocumentSolveReport report = currentReport(doc);
    val out = val::object();
    out.set("name", doc.name());
    val generators = val::array();
    for (const a::GeneratorRecord& g : doc.generators()) {
        val x = val::object();
        x.set("id", static_cast<double>(g.id));
        x.set("kind", g.kind);
        x.set("name", g.name);
        x.set("occurrence", static_cast<double>(g.occurrence));
        x.set("params", g.params);
        generators.call<void>("push", x);
    }
    out.set("generators", generators);
    val routes = val::array();
    for (const a::PipeRouteRecord& r : doc.pipeRoutes()) {
        val x = val::object();
        x.set("id", static_cast<double>(r.id));
        x.set("name", r.name);
        x.set("occurrence", static_cast<double>(r.occurrence));
        x.set("params", r.params);
        const auto status = a::piping::routeStatus(doc, r.id);
        x.set("stale", status.stale);
        x.set("updateError", status.error);
        routes.call<void>("push", x);
    }
    out.set("pipeRoutes", routes);
    val connectorList = val::array();
    for (const bendcore::assembly_v2::harness::ConnectorInfo& c : bendcore::assembly_v2::harness::connectorsOf(doc)) {
        val x = val::object();
        x.set("id", static_cast<double>(c.id));
        x.set("name", c.name);
        x.set("type", c.type);
        x.set("occurrence", static_cast<double>(c.occurrence));
        val contacts = val::array();
        for (const auto& contact : c.contacts) contacts.call<void>("push", contact.name);
        x.set("contacts", contacts);
        connectorList.call<void>("push", x);
    }
    out.set("connectors", connectorList);
    val harnessList = val::array();
    for (const a::HarnessRecord& r : doc.harnesses()) {
        val x = val::object();
        x.set("id", static_cast<double>(r.id));
        x.set("name", r.name);
        x.set("occurrence", static_cast<double>(r.occurrence));
        x.set("params", r.params);
        harnessList.call<void>("push", x);
    }
    out.set("harnesses", harnessList);
    val defs = val::array();
    for (const a::Definition& d : doc.definitions()) {
        if (d.removed) continue;
        val x = val::object();
        x.set("id", static_cast<double>(d.id));
        x.set("frame", d.frame.has_value());
        x.set("kind", std::string(d.kind == a::DefinitionKind::Part ? "part" : "assembly"));
        x.set("name", d.name);
        x.set("properties", propertiesToJs(d.properties));
        x.set("source", d.source);
        if (d.mirror) {
            val mr = val::object();
            mr.set("source", static_cast<double>(d.mirror->source));
            mr.set("plane", d.mirror->plane);
            mr.set("derived", !d.mirror->document.empty());
            x.set("mirror", mr);
        }
        x.set("hasPartDocument", d.partDocument != nullptr);
        {
            // Adaptive parameters of the part document (the tree shows an icon and the value).
            val adaptive = val::array();
            for (const a::AdaptiveSummary& ad : d.adaptive) {
                val y = val::object();
                y.set("variable", ad.variable);
                y.set("value", ad.value ? val(*ad.value) : val::null());
                y.set("min", ad.min ? val(*ad.min) : val::null());
                y.set("max", ad.max ? val(*ad.max) : val::null());
                adaptive.call<void>("push", y);
            }
            x.set("adaptive", adaptive);
        }
        val mateRefs = val::array();
        for (const a::PartMateReference& r : d.mateReferences) {
            val y = val::object();
            y.set("name", r.name);
            y.set("kind", std::string(kindName(r.kind)));
            y.set("index", static_cast<double>(r.index));
            y.set("use", std::string(useName(r.use)));
            mateRefs.call<void>("push", y);
        }
        x.set("mateReferences", mateRefs);
        // Pattern features of the part document (component patterns "by a part pattern").
        val partPatterns = val::array();
        for (const a::PartFeaturePattern& pp : d.partPatterns) {
            val y = val::object();
            y.set("feature", pp.feature);
            y.set("label", pp.label);
            y.set("type", pp.type);
            y.set("copies", static_cast<double>(pp.transforms.size()));
            partPatterns.call<void>("push", y);
        }
        x.set("partPatterns", partPatterns);
        // Dimensions of the PMI of an imported STEP part (not saved with the assembly).
        if (!d.importedDimensions.empty()) {
            val dims = val::array();
            for (const a::ImportedDimension& dim : d.importedDimensions) {
                val y = val::object();
                y.set("type", std::string(importedDimensionName(dim.type)));
                y.set("value", dim.value);
                if (dim.tolerance) {
                    y.set("upper", dim.tolerance->upper);
                    y.set("lower", dim.tolerance->lower);
                }
                dims.call<void>("push", y);
            }
            x.set("importedDimensions", dims);
        }
        {
            const auto [path, configuration] = a::splitConfigurationSource(d.source);
            x.set("configuration", configuration);
            val cfgs = val::array();
            auto it = d.kind == a::DefinitionKind::Part ? partSources().find(path) : partSources().end();
            const std::vector<ConfigurationEntry>* sub =
                d.kind == a::DefinitionKind::Assembly && !d.external && !path.empty() ? subassemblyConfigurations(path) : nullptr;
            // Text edited in place and not saved yet: its configurations, not the registered file's.
            std::vector<ConfigurationEntry> pendingList;
            if (sub) {
                if (const auto pending = doc.pendingSources().find(path); pending != doc.pendingSources().end()) {
                    pendingList = configurationEntriesOfText(*pending->second);
                    sub = &pendingList;
                }
            }
            // Executions of an embedded subassembly (rows of its table); a derived one lists those of its base.
            std::vector<ConfigurationEntry> embeddedList;
            if (d.kind == a::DefinitionKind::Assembly && d.source.empty()) {
                const a::Definition& base = d.variant ? doc.definitionInfo(d.variant->base) : d;
                if (base.configurations && (!d.external || d.variant)) {
                    const a::AssemblyConfigurationTable& table = base.configurations->table;
                    for (std::size_t r = 0; r < table.rows.size(); ++r)
                        embeddedList.push_back({table.rows[r].designation,
                                                a::fullDesignation(table, r, base.properties.designation), table.rows[r].name});
                    sub = &embeddedList;
                }
            }
            if (d.variant) x.set("configuration", d.variant->designation);
            if (sub) {
                x.set("partSource", val::null());
                if (!path.empty()) x.set("assemblySource", path);
                for (const ConfigurationEntry& e : *sub) {
                    val c = val::object();
                    c.set("designation", e.designation);
                    c.set("fullDesignation", e.fullDesignation);
                    c.set("name", e.name);
                    cfgs.call<void>("push", c);
                }
            } else if (it != partSources().end()) {
                x.set("partSource", path);
                for (std::size_t i = 0; i < it->second.configurations.size(); ++i) {
                    val c = val::object();
                    c.set("designation", it->second.configurations[i].first);
                    c.set("fullDesignation", it->second.configurations[i].second);
                    c.set("name", it->second.names[i]);
                    cfgs.call<void>("push", c);
                }
            } else {
                x.set("partSource", val::null());
            }
            x.set("configurations", cfgs);
        }
        x.set("external", d.external);
        x.set("skeleton", d.skeleton);
        x.set("skeletonSize", d.skeleton ? val(d.skeletonSize.value_or(a::AssemblyDocument::kDefaultSkeletonSize)) : val::null());
        val publications = val::array();
        for (const a::PublicationSummary& pub : d.publications) {
            val j = val::object();
            j.set("id", pub.id);
            j.set("name", pub.name);
            j.set("kind", pub.kind);
            publications.call<void>("push", j);
        }
        x.set("publications", publications);
        x.set("readOnly", d.kind == a::DefinitionKind::Assembly && doc.isReadOnlyAssembly(d.id));
        // In-place editing (section 18): the subassembly can be activated; its file has unsaved edits.
        x.set("editable", d.kind == a::DefinitionKind::Assembly && doc.canEditSubassembly(d.id));
        x.set("pending", d.kind == a::DefinitionKind::Assembly && !d.external && !d.source.empty() &&
                             doc.pendingSources().count(a::splitConfigurationSource(d.source).first) > 0);
        x.set("variantOf", d.variant ? val(static_cast<double>(d.variant->base)) : val::null());
        x.set("loadError", d.loadError);
        x.set("color", colorToJs(d.color));
        if (d.kind == a::DefinitionKind::Part && !d.topology && d.cache) {
            // Lightweight part: counts from the cache.
            x.set("faces", static_cast<double>(d.cache->properties.faces));
            x.set("edges", static_cast<double>(d.cache->properties.edges));
        }
        if (d.kind == a::DefinitionKind::Part && d.topology) {
            x.set("faces", static_cast<double>(d.topology->faces().size()));
            x.set("edges", static_cast<double>(d.topology->edges().size()));
        }
        defs.call<void>("push", x);
    }
    out.set("definitions", defs);
    out.set("occurrences", occurrencesToJs(doc, doc.definition(doc.root()), &report));
    out.set("pendingGeometry", static_cast<double>(doc.pendingGeometry()));
    val representations = val::array();
    for (const a::SimplifiedRepresentation& r : doc.representations()) {
        val x = val::object();
        x.set("id", static_cast<double>(r.id));
        x.set("name", r.name);
        x.set("rules", rulesToJs(r.rules));
        representations.call<void>("push", x);
    }
    out.set("representations", representations);
    // Shells of the shrinkwrap command: what they wrap and whether the composition changed since (stamps only).
    val shrinkwraps = val::array();
    for (const a::ShrinkwrapStatus& st : a::shrinkwrapStale(doc)) {
        val x = val::object();
        x.set("definition", static_cast<double>(st.definition));
        x.set("name", st.name);
        x.set("source", idArray(st.source));
        x.set("state", std::string(a::toString(st.state)));
        x.set("stale", st.state == a::ShrinkwrapState::Stale);
        x.set("message", st.message);
        shrinkwraps.call<void>("push", x);
    }
    out.set("shrinkwraps", shrinkwraps);
    val mates = val::array();
    for (const a::DocumentMate& mt : doc.mates()) mates.call<void>("push", mateToJs(mt, report, doc.root()));
    out.set("mates", mates);
    val folders = val::array();
    for (const a::MateFolder& f : doc.mateFolders()) {
        val y = val::object();
        y.set("id", static_cast<double>(f.id));
        y.set("name", f.name);
        y.set("mates", idArray(f.mates));
        folders.call<void>("push", y);
    }
    out.set("mateFolders", folders);
    // Mates of subassembly definitions (solved when the occurrence is flexible); external ones are read-only.
    val definitionMates = val::array();
    for (const a::Definition& d : doc.definitions())
        for (const a::DocumentMate& mt : d.mates) definitionMates.call<void>("push", mateToJs(mt, report, d.id));
    out.set("definitionMates", definitionMates);
    val patterns = val::array();
    for (const a::ComponentPattern& p : doc.patterns()) {
        val x = val::object();
        x.set("id", static_cast<double>(p.id));
        x.set("kind", std::string(a::toString(p.kind)));
        x.set("seed", static_cast<double>(p.seed));
        x.set("instances", idArray(p.instances));
        val keys = val::array();
        for (const std::string& k : p.keys) keys.call<void>("push", k);
        x.set("keys", keys);
        if (const auto* f = std::get_if<a::FeaturePatternSpec>(&p.spec)) x.set("partPattern", f->partPattern);
        val memberKeys = val::array();
        for (const std::string& k : p.memberKeys) memberKeys.call<void>("push", k);
        x.set("memberKeys", memberKeys);
        val skip = val::array();
        for (const std::string& k : a::patternSkipKeys(p.spec)) skip.call<void>("push", k);
        x.set("skip", skip);
        x.set("reference", p.reference ? val(static_cast<double>(*p.reference)) : val::null());
        x.set("spec", patternSpecToJs(p.spec));
        patterns.call<void>("push", x);
    }
    out.set("patterns", patterns);
    val views = val::array();
    for (const a::ExplodedView& v : doc.explodedViews()) {
        val x = val::object();
        x.set("name", v.name);
        val steps = val::array();
        for (const a::ExplodeStep& st : v.steps) {
            val y = val::object();
            y.set("occurrences", idArray(st.occurrences));
            val nested = val::array();
            for (const a::OccurrencePath& path : st.nested) nested.call<void>("push", idArray(path));
            y.set("nested", nested);
            y.set("direction", jsVec(st.direction));
            y.set("distance", st.distance);
            y.set("kind", std::string(a::toString(st.kind)));
            y.set("pivot", jsVec(st.pivot));
            y.set("axis", jsVec(st.axis));
            y.set("angle", st.angle * 180.0 / kPi);  // degrees
            y.set("frame", std::string(a::toString(st.frame)));
            y.set("reference", std::string(a::toString(st.reference)));
            steps.call<void>("push", y);
        }
        x.set("steps", steps);
        x.set("sequential", v.sequential);
        x.set("showLines", v.showLines);
        x.set("fullProgress", v.fullProgress());
        val anim = val::object();
        anim.set("duration", v.animation.duration);
        anim.set("easing", std::string(a::toString(v.animation.easing)));
        x.set("animation", anim);
        views.call<void>("push", x);
    }
    out.set("explodedViews", views);
    val states = val::array();
    for (const a::DisplayState& st : doc.displayStates()) states.call<void>("push", displayStateToJs(st));
    out.set("displayStates", states);
    out.set("activeDisplayState", doc.activeDisplayState());
    out.set("solve", solveReportToJs(report));
    val hist = val::object();
    hist.set("canUndo", s.history.canUndo());
    hist.set("canRedo", s.history.canRedo());
    hist.set("undoLabel", s.history.undoLabel());
    hist.set("redoLabel", s.history.redoLabel());
    hist.set("depth", static_cast<double>(s.history.undoDepth()));
    out.set("history", hist);
    out.set("edit", editToJs(s));
    out.set("context", contextToJs(s));
    out.set("externalLinks", externalLinksToJs(doc));
    out.set("layout", layoutToJs(doc));
    out.set("strictPublications", doc.strictPublications());
    // The count is computed only when the mode is on (the report is a pass over the links of every part).
    out.set("publicationViolations", doc.strictPublications() ? val(static_cast<double>(doc.publicationViolations().size())) : val::null());
    out.set("assemblyFeatures", assemblyFeaturesToJs(doc));
    out.set("holeSeries", holeSeriesToJs(doc));
    out.set("dependencyCycle", dependencyCycleToJs(doc));
    out.set("externalChanges", externalChangesToJs(doc));
    out.set("dragging", s.drag ? val(static_cast<double>(s.dragOccurrence)) : val::null());
    val cfg = val::object();
    cfg.set("active", doc.activeConfiguration());
    cfg.set("designation", doc.configurationProperties().designation);
    cfg.set("count", static_cast<double>(doc.configurationCount()));
    out.set("configuration", cfg);
    val meshes = val::array();
    for (const a::ReferenceMeshComponent& m : doc.referenceMeshes()) meshes.call<void>("push", referenceMeshToJs(doc, m));
    out.set("referenceMeshes", meshes);
    val sections = val::array();
    for (const auto& e : doc.sections()) sections.call<void>("push", savedSectionToJs(doc, e));
    out.set("sections", sections);
    val measurements = val::array();
    for (const auto& i : doc.measurements()) measurements.call<void>("push", savedMeasurementToJs(i));
    out.set("measurements", measurements);
    out.set("analysis", analysisSettingsToJs(doc.analysisSettings()));
    val sensors = val::array();
    for (const a::AssemblySensor& e : doc.sensors()) sensors.call<void>("push", sensorToJs(e));
    out.set("sensors", sensors);
    out.set("visualization", visualizationSettingsToJs(doc.visualization()));
    out.set("collision", collisionSettingsToJs(doc.collision()));
    val motors = val::array();
    for (const a::AssemblyMotor& e : doc.motors()) motors.call<void>("push", motorToJs(doc, e));
    out.set("motors", motors);
    out.set("motionStudy", motionStudyToJs(doc.motionStudy()));
    out.set("animation", animationToJs(doc.animation()));
    return out;
}

val loadReportToJs(const a::LoadReport& r) {
    val out = val::object();
    out.set("fileVersion", r.fileVersion);
    out.set("migrated", r.migrated);
    val srcs = val::array();
    for (const auto& s : r.sources) {
        val x = val::object();
        x.set("definition", static_cast<double>(s.definition));
        x.set("name", s.name);
        x.set("source", s.source);
        x.set("status", std::string(a::toString(s.status)));
        x.set("message", s.message);
        srcs.call<void>("push", x);
    }
    out.set("sources", srcs);
    val mates = val::array();
    for (const auto& mt : r.mates) {
        val x = val::object();
        x.set("mate", static_cast<double>(mt.mate));
        x.set("name", mt.name);
        x.set("outcome", std::string(a::toString(mt.outcome)));
        x.set("message", mt.message);
        mates.call<void>("push", x);
    }
    out.set("mates", mates);
    val warnings = val::array();
    for (const auto& w : r.warnings) warnings.call<void>("push", w);
    out.set("warnings", warnings);
    return out;
}

// Resolver of registered part documents: "<name>" — as saved, "<name>#<configuration>".
a::PartResolver memoryPartResolver() {
    return [](const std::string& source) -> k::Result<a::PartData> {
        const auto [path, configuration] = a::splitConfigurationSource(source);
        auto it = partSources().find(path);
        if (it == partSources().end()) {
            return k::Error{k::ErrorCode::IoError, "part source '" + path + "' is not registered (registerPartSource)"};
        }
        auto doc = m::PartDocument::fromJson(it->second.text, registry());
        if (!doc) return doc.error();
        auto data = configuration.empty() ? a::partDataFromDocument(doc.value()) : a::partDataFromDocument(doc.value(), configuration);
        if (data) {
            data.value().document = std::make_shared<const std::string>(it->second.text);
            data.value().sourceHash = a::sourceTextHash(it->second.text);
        }
        return data;
    };
}

// Registers a part document; returns its configurations.
const PartSource& registerPartSource(const std::string& name, const std::string& text) {
    auto doc = m::PartDocument::fromJson(text, registry());
    if (!doc) throw KernelFailure(doc.error());
    PartSource src;
    src.text = text;
    const m::ConfigurationTable& t = doc.value().configurationTable();
    for (std::size_t r = 0; r < t.rows.size(); ++r) {
        src.configurations.emplace_back(t.rows[r].designation, doc.value().configurationDesignation(r));
        src.names.push_back(t.rows[r].name);
    }
    return partSources()[name] = std::move(src);
}

a::LoadOptions memoryLoadOptions() {
    a::LoadOptions o;
    o.parts = memoryPartResolver();
    // Text of a registered part document (the "file" of the part): read without parsing, the hash is compared.
    o.partText = [](const std::string& source) -> k::Result<std::string> {
        auto it = partSources().find(source);
        if (it == partSources().end())
            return k::Error{k::ErrorCode::IoError, "part source '" + source + "' is not registered (registerPartSource)"};
        return it->second.text;
    };
    o.assemblies = [](const std::string& source) -> k::Result<std::string> {
        auto it = sources().find(source);
        if (it == sources().end()) {
            return k::Error{k::ErrorCode::IoError, "subassembly source '" + source +
                                                       "' is not registered (registerSource)"};
        }
        return it->second;
    };
    return o;
}

// Configurations of a subassembly document text.
std::vector<ConfigurationEntry> configurationEntriesOfText(const std::string& text) {
    std::vector<ConfigurationEntry> list;
    auto loaded = a::AssemblyDocument::fromJson(text, memoryLoadOptions());
    if (!loaded) return list;
    const a::AssemblyDocument& sub = loaded.value().document;
    const a::AssemblyConfigurationTable t = sub.configurationTable();
    for (std::size_t r = 0; r < t.rows.size(); ++r)
        list.push_back({t.rows[r].designation, sub.configurationFullDesignation(r), t.rows[r].name});
    return list;
}

// Configurations of a registered subassembly document; nullptr — not registered or not readable.
const std::vector<ConfigurationEntry>* subassemblyConfigurations(const std::string& source) {
    auto cached = assemblyConfigurations().find(source);
    if (cached != assemblyConfigurations().end()) return &cached->second;
    auto text = sources().find(source);
    if (text == sources().end()) return nullptr;
    auto loaded = a::AssemblyDocument::fromJson(text->second, memoryLoadOptions());
    if (!loaded) return nullptr;
    const a::AssemblyDocument& sub = loaded.value().document;
    const a::AssemblyConfigurationTable t = sub.configurationTable();
    std::vector<ConfigurationEntry> list;
    for (std::size_t r = 0; r < t.rows.size(); ++r)
        list.push_back({t.rows[r].designation, sub.configurationFullDesignation(r), t.rows[r].name});
    return &(assemblyConfigurations()[source] = std::move(list));
}

std::uint32_t addSession(a::AssemblyDocument doc) {
    const std::uint32_t h = nextHandle()++;
    sessions()[h] = std::make_unique<Session>(std::move(doc));
    return h;
}

// Exploded-view overrides {view: index, progress}: positions of the top-level occurrences and
// offsets of nested occurrences (docs/assembly/ASSEMBLY_DOCUMENT.md, section 7); empty without a view.
struct ExplodeOverrides {
    std::optional<std::map<a::OccurrenceId, a::Transform>> top;
    std::optional<std::map<a::OccurrencePath, a::Transform>> nested;
};

ExplodeOverrides overridesFromJs(const a::AssemblyDocument& doc, const val& v) {
    ExplodeOverrides out;
    if (!present(v) || !present(v["view"])) return out;
    const std::uint32_t index = requireId(v["view"], "options.view");
    if (index >= doc.explodedViews().size()) throw InputError("options.view: no exploded view " + std::to_string(index));
    const double progress = optionalNumber(v, "progress", 0.0, "options");
    out.top = take(a::explodedPlacements(doc, doc.explodedViews()[index], progress));
    out.nested = take(a::explodedNestedMotions(doc, doc.explodedViews()[index], progress));
    return out;
}

k::Result<std::vector<a::PlacedOccurrence>> placedWith(const a::AssemblyDocument& doc, const ExplodeOverrides& o) {
    return doc.placedParts(o.top ? &*o.top : nullptr, o.nested ? &*o.nested : nullptr, true, a::PlacedGeometry::Placements);
}

std::string meshKeyOf(const TopoDS_Shape& shape) {
    auto& keys = meshKeys();
    auto it = keys.find(shape.TShape().get());
    if (it != keys.end()) return it->second.key;
    MeshEntry e{shape, "m" + std::to_string(nextMeshKey()++)};
    const std::string key = e.key;
    keys.emplace(shape.TShape().get(), std::move(e));
    return key;
}

std::string meshKeyOfDefinition(const a::Definition& def) {
    if (def.cache && def.cache->revision == def.revision) {
        auto& keys = cacheKeys();
        auto it = keys.find(def.cache.get());
        if (it != keys.end()) return it->second.second;
        const std::string key = "c" + std::to_string(nextMeshKey()++);
        keys.emplace(def.cache.get(), std::make_pair(def.cache, key));
        return key;
    }
    return def.shape.IsNull() ? std::string() : meshKeyOf(def.shape);
}

// Components changed by the assembly features, keyed by path.
std::map<a::OccurrencePath, a::MachinedPart> machinedByPath(const a::AssemblyDocument& doc) {
    std::map<a::OccurrencePath, a::MachinedPart> out;
    for (a::MachinedPart& m : take(doc.machinedParts())) out.emplace(m.path, std::move(m));
    return out;
}

val placedToJs(const a::AssemblyDocument& doc, const std::vector<a::PlacedOccurrence>& placed) {
    val list = val::array();
    const auto machined = machinedByPath(doc);
    for (const a::PlacedOccurrence& p : placed) {
        const a::Definition& def = doc.definitionInfo(p.definition);
        val x = val::object();
        x.set("path", idArray(p.path));
        x.set("pathName", p.pathName);
        x.set("definition", static_cast<double>(p.definition));
        x.set("skeleton", p.skeleton);
        const auto own = machined.find(p.path);
        const std::string mesh = own != machined.end() ? meshKeyOf(own->second.shape) : meshKeyOfDefinition(def);
        x.set("mesh", mesh.empty() ? val::null() : val(mesh));
        x.set("world", transformToJs(p.world));
        std::optional<k::AssemblyColor> color = def.color;
        for (const a::OccurrenceId id : p.path) {
            const a::Occurrence* o = doc.findOccurrence(id);
            if (o && o->color) color = o->color;
        }
        x.set("color", colorToJs(color));
        list.call<void>("push", x);
    }
    return list;
}

val meshToJs(const k::Mesh& msh) {
    std::vector<std::uint32_t> spans;
    spans.reserve(msh.faceSpans.size() * 3);
    for (const k::FaceSpan& s : msh.faceSpans) {
        spans.push_back(s.faceIndex);
        spans.push_back(s.firstIndex);
        spans.push_back(s.indexCount);
    }
    val edges = val::array();
    for (const k::EdgePolyline& poly : msh.edgePolylines) {
        val e = val::object();
        e.set("edgeIndex", poly.edgeIndex);
        e.set("points", typedArray("Float32Array", poly.points));
        edges.call<void>("push", e);
    }
    val out = val::object();
    out.set("positions", typedArray("Float32Array", msh.positions));
    out.set("normals", typedArray("Float32Array", msh.normals));
    out.set("indices", typedArray("Uint32Array", msh.indices));
    out.set("faceSpans", typedArray("Uint32Array", spans));
    out.set("edges", edges);
    out.set("missingFaces", typedArray("Uint32Array", msh.missingFaces));
    out.set("missingEdges", typedArray("Uint32Array", msh.missingEdges));
    return out;
}

val bomRowToJs(const a::BomRow& r) {
    val x = val::object();
    x.set("position", r.position);
    x.set("positionPath", r.positionPath);
    x.set("level", r.level);
    x.set("definition", static_cast<double>(r.definition));
    x.set("kind", std::string(r.kind == a::DefinitionKind::Part ? "part" : "assembly"));
    x.set("designation", r.designation);
    x.set("name", r.name);
    x.set("material", r.material);
    x.set("quantity", r.quantity);
    x.set("unitVolume", r.unitVolume);
    x.set("unitMass", r.unitMass ? val(*r.unitMass) : val::null());
    x.set("totalMass", r.totalMass ? val(*r.totalMass) : val::null());
    val children = val::array();
    for (const a::BomRow& c : r.children) children.call<void>("push", bomRowToJs(c));
    x.set("children", children);
    val stock = val::array();
    for (const a::StockPiece& p : r.stock) {
        val piece = val::object();
        piece.set("profile", p.profile);
        piece.set("length", p.length);
        piece.set("quantity", p.quantity);
        piece.set("mass", p.linearMass * p.length * 1e-3);
        stock.call<void>("push", piece);
    }
    x.set("stock", stock);
    x.set("frame", r.frame);
    return x;
}

// ------------------------------------------------------------------ module

val assemblyInfo() {
    val out = val::object();
    out.set("occtVersion", std::string(OCC_VERSION_COMPLETE));
    out.set("liveDocuments", static_cast<double>(sessions().size()));
    out.set("cachedMeshes", static_cast<double>(meshKeys().size()));
    out.set("threads", static_cast<double>(bendcore::wasm::threadCount()));
    val names = val::array();
    for (const auto& [name, text] : sources()) names.call<void>("push", name);
    out.set("sources", names);
    out.set("formatVersion", a::AssemblyDocument::kFormatVersion);
    return out;
}

val fastenerCatalog() {
    return guarded([&] {
        val list = val::array();
        for (f::FastenerStandard s : f::allStandards()) {
            const f::TableInfo info = f::tableInfo(s);
            val x = val::object();
            x.set("id", std::string(standardId(s)));
            x.set("designation", std::string(f::toString(s)));
            x.set("kind", kindId(f::kindOf(s)));
            x.set("gost", f::isGost(s));
            const auto cp = f::counterpart(s);
            x.set("counterpart", cp ? val(std::string(standardId(*cp))) : val::null());
            val sizes = val::array();
            for (int d : info.sizes) sizes.call<void>("push", d);
            x.set("sizes", sizes);
            // Fine pitches by size and strength classes (empty for washers and pins).
            val fine = val::object();
            val classes = val::object();
            for (int d : info.sizes) {
                val pitches = val::array();
                if (f::finePitchStandard(s))
                    for (double p : f::finePitches(d)) pitches.call<void>("push", p);
                fine.set(std::to_string(d), pitches);
                val cl = val::array();
                for (const std::string& c : f::strengthClasses(s, d)) cl.call<void>("push", c);
                classes.set(std::to_string(d), cl);
            }
            x.set("finePitches", fine);
            x.set("strengthClasses", classes);
            x.set("verified", info.verified);
            x.set("source", info.source);
            x.set("verification", info.verification);
            list.call<void>("push", x);
        }
        return success(list);
    });
}

// ---- standard parts: bearings, retaining rings, seals (standard_parts.hpp)

// {family, designation} → the catalogue model.
f::StandardPart standardPartFromJs(const val& spec) {
    if (!isObject(spec)) throw InputError("spec must be an object");
    const std::string id = optionalString(spec, "family", "", "spec");
    const auto family = f::standardFamilyFromId(id);
    if (!family) throw InputError("unknown standard part family '" + id + "'");
    std::optional<double> length;
    if (present(spec["length"])) length = requireNumber(spec["length"], "spec.length");
    return take(f::makeStandardPart(*family, optionalString(spec, "designation", "", "spec"), length));
}

// ------------------------------------------------------------------ engineering generators (docs/assembly/GENERATORS.md)

namespace gen = bendcore::assembly_v2::generators;

gen::GeneratorKind generatorKind(const std::string& text) {
    const auto kind = gen::kindFromString(text);
    if (!kind) throw InputError("unknown generator kind '" + text + "'");
    return *kind;
}

val reportToJs(const gen::Report& report) {
    auto pair = [](const std::string& ru, const std::string& en) {
        val x = val::object();
        x.set("ru", ru);
        x.set("en", en);
        return x;
    };
    auto numbers = [](const std::vector<double>& values) {
        val list = val::array();
        for (const double v : values) list.call<void>("push", v);
        return list;
    };
    val out = val::object();
    out.set("title", pair(report.titleRu, report.titleEn));
    val sections = val::array();
    for (const gen::ReportSection& s : report.sections) {
        val x = val::object();
        x.set("key", s.key);
        x.set("title", pair(s.titleRu, s.titleEn));
        val rows = val::array();
        for (const gen::ReportRow& r : s.rows) {
            val row = val::object();
            row.set("key", r.key);
            row.set("label", pair(r.labelRu, r.labelEn));
            row.set("unit", r.unit);
            // A value that is not finite (no load: unlimited safety) goes as null.
            row.set("value", r.value && std::isfinite(*r.value) ? val(*r.value) : val::null());
            row.set("text", r.text);
            rows.call<void>("push", row);
        }
        x.set("rows", rows);
        sections.call<void>("push", x);
    }
    out.set("sections", sections);
    val notes = val::array();
    for (const gen::ReportNote& n : report.notes) {
        val x = val::object();
        x.set("severity", n.severity);
        x.set("text", pair(n.ru, n.en));
        notes.call<void>("push", x);
    }
    out.set("notes", notes);
    val diagrams = val::array();
    for (const gen::Diagram& d : report.diagrams) {
        val x = val::object();
        x.set("key", d.key);
        x.set("title", pair(d.titleRu, d.titleEn));
        x.set("unit", d.unit);
        x.set("x", numbers(d.x));
        x.set("y", numbers(d.y));
        diagrams.call<void>("push", x);
    }
    out.set("diagrams", diagrams);
    val text = val::object(), csv = val::object();
    for (const bool russian : {true, false}) {
        text.set(russian ? "ru" : "en", gen::reportText(report, russian));
        csv.set(russian ? "ru" : "en", gen::reportCsv(report, russian));
    }
    out.set("textExport", text);
    out.set("csvExport", csv);
    return out;
}

val generatorCatalog() {
    return guarded([&] {
        val list = val::array();
        for (const gen::GeneratorKind kind : gen::allKinds()) {
            val x = val::object();
            x.set("kind", std::string(gen::toString(kind)));
            val title = val::object();
            title.set("ru", gen::kindTitle(kind, true));
            title.set("en", gen::kindTitle(kind, false));
            x.set("title", title);
            val fields = val::array();
            for (const gen::Field& f : gen::fields(kind)) {
                val field = val::object();
                field.set("key", f.key);
                field.set("type", std::string(f.type == gen::FieldType::Number ? "number" : f.type == gen::FieldType::Text ? "text" : "choice"));
                val label = val::object();
                label.set("ru", f.labelRu);
                label.set("en", f.labelEn);
                field.set("label", label);
                field.set("unit", f.unit);
                field.set("default", f.type == gen::FieldType::Number ? val(f.number) : val(f.text));
                val options = val::array();
                for (const std::string& o : f.options) options.call<void>("push", o);
                field.set("options", options);
                fields.call<void>("push", field);
            }
            x.set("fields", fields);
            list.call<void>("push", x);
        }
        return success(list);
    });
}

// The calculation alone: {kind, params: JSON text}.
val generatorCalculate(val spec) {
    return guarded([&] {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const gen::GeneratorKind kind = generatorKind(requireString(spec["kind"], "spec.kind"));
        return success(reportToJs(take(gen::calculate(kind, requireString(spec["params"], "spec.params")))));
    });
}

// {kind, params: JSON text, name?} -> {generator, state}.
val asmGeneratorCreate(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const gen::GeneratorKind kind = generatorKind(requireString(spec["kind"], "spec.kind"));
        const std::string params = requireString(spec["params"], "spec.params");
        const std::string name = optionalString(spec, "name", "", "spec");
        a::GeneratorId id = 0;
        edit(s, "Create generator", [&](a::AssemblyDocument& d) { id = take(gen::createGenerator(d, kind, params, name)); });
        val out = val::object();
        out.set("generator", static_cast<double>(id));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// {generator, params: JSON text} -> {state, notes}: notes are the user's features that no longer build.
val asmGeneratorUpdate(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::GeneratorId id = requireId(spec["generator"], "spec.generator");
        const std::string params = requireString(spec["params"], "spec.params");
        std::vector<std::string> notes;
        edit(s, "Edit generator", [&](a::AssemblyDocument& d) {
            notes.clear();
            if (const a::Status st = gen::updateGenerator(d, id, params, &notes); !st) throw KernelFailure{st.error()};
        });
        val out = val::object();
        val list = val::array();
        for (const std::string& n : notes) list.call<void>("push", n);
        out.set("notes", list);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

val asmGeneratorReport(std::uint32_t handle, val id) {
    return withSession(handle, [&](Session& s) {
        return success(reportToJs(take(gen::generatorReport(s.active(), requireId(id, "generator")))));
    });
}

// ------------------------------------------------------------------ pipelines (docs/assembly/PIPING.md)

namespace pipe = bendcore::assembly_v2::piping;

val point3(const a::Vec3& v) {
    val x = val::array();
    for (int i = 0; i < 3; ++i) x.call<void>("push", v[i]);
    return x;
}

val pipeCatalog() {
    return guarded([&] {
        val standards = val::array();
        for (const pipe::PipeStandard s : pipe::allPipeStandards()) {
            val x = val::object();
            x.set("id", std::string(pipe::toString(s)));
            x.set("name", std::string(pipe::standardName(s)));
            x.set("verified", false);
            val sizes = val::array();
            for (const pipe::PipeSize& p : pipe::pipeSizes(s)) {
                val size = val::object();
                size.set("key", p.key);
                size.set("outer", p.D);
                size.set("wall", p.s);
                size.set("dn", p.dn);
                size.set("massPerMetre", pipe::pipeMass(p.D, p.s, 1000.0));
                size.set("elbowRadius", pipe::elbowFor(p.D) ? val(pipe::elbowFor(p.D)->R) : val::null());
                sizes.call<void>("push", size);
            }
            x.set("sizes", sizes);
            standards.call<void>("push", x);
        }
        val out = val::object();
        out.set("standards", standards);
        return success(out);
    });
}

val routeReportToJs(const pipe::RouteBuildResult& r) {
    auto pair = [](const std::pair<std::string, std::string>& n) {
        val x = val::object();
        x.set("ru", n.first);
        x.set("en", n.second);
        return x;
    };
    val out = val::object();
    out.set("mode", std::string(r.plan.mode == pipe::RouteMode::Bent ? "bent" : "fittings"));
    out.set("axisLength", r.plan.axisLength);
    out.set("pipeLength", r.specification.pipeLength);
    out.set("mass", r.specification.mass);
    val trace = val::array();
    for (const a::Vec3& p : r.plan.trace) trace.call<void>("push", point3(p));
    out.set("trace", trace);
    val rows = val::array();
    for (const pipe::SpecRow& row : r.specification.rows) {
        val x = val::object();
        x.set("name", row.name);
        x.set("quantity", row.quantity);
        x.set("length", row.length);
        x.set("mass", row.mass);
        rows.call<void>("push", x);
    }
    out.set("rows", rows);
    val lra = val::array();
    if (r.plan.lra)
        for (const bendcore::output::LraRow& row : r.plan.lra->rows) {
            val x = val::object();
            x.set("bend", row.bend_no);
            x.set("L", row.L);
            x.set("R", row.rotation);
            x.set("A", row.angle);
            x.set("radius", row.radius);
            x.set("end", row.is_end);
            lra.call<void>("push", x);
        }
    out.set("lra", lra);
    val notes = val::array();
    for (const auto& n : r.plan.notes) notes.call<void>("push", pair(n));
    out.set("notes", notes);
    out.set("supports", r.plan.supports);
    val csv = val::object(), lraText = val::object();
    for (const bool russian : {true, false}) {
        csv.set(russian ? "ru" : "en", pipe::specificationCsv(r.specification, russian));
        lraText.set(russian ? "ru" : "en", r.plan.lra ? pipe::lraCsv(*r.plan.lra, russian) : std::string());
    }
    out.set("csvExport", csv);
    out.set("lraExport", lraText);
    return out;
}

// {params: JSON text, name?} -> {route, state}.
val asmPipeCreate(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string params = requireString(spec["params"], "spec.params");
        const std::string name = optionalString(spec, "name", "", "spec");
        a::PipeRouteId id = 0;
        edit(s, "Create pipeline", [&](a::AssemblyDocument& d) { id = take(pipe::createRoute(d, params, name)); });
        val out = val::object();
        out.set("route", static_cast<double>(id));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// {route, params?: JSON text (empty: rebuild with the stored ones)} -> {state}.
val asmPipeUpdate(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::PipeRouteId id = requireId(spec["route"], "spec.route");
        const std::string params = optionalString(spec, "params", "", "spec");
        edit(s, "Edit pipeline", [&](a::AssemblyDocument& d) {
            if (const a::Status st = pipe::updateRoute(d, id, params); !st) throw KernelFailure{st.error()};
        });
        val out = val::object();
        out.set("state", stateToJs(s));
        return success(out);
    });
}

val asmPipeReport(std::uint32_t handle, val id) {
    return withSession(handle, [&](Session& s) {
        return success(routeReportToJs(take(pipe::routeReport(s.active(), requireId(id, "route")))));
    });
}

// ---- cables and harnesses (docs/assembly/HARNESS.md)

namespace hrn = bendcore::assembly_v2::harness;

val harnessCatalog() {
    return guarded([&] {
        val connectors = val::array();
        for (const hrn::ConnectorType& t : hrn::connectorTypes()) {
            val x = val::object();
            x.set("id", t.key);
            x.set("nameRu", t.nameRu);
            x.set("nameEn", t.nameEn);
            x.set("contacts", static_cast<double>(t.contacts.size()));
            connectors.call<void>("push", x);
        }
        val wires = val::array();
        for (const hrn::WireSize& w : hrn::wireTable()) {
            val x = val::object();
            x.set("section", w.section);
            x.set("diameter", w.diameter);
            wires.call<void>("push", x);
        }
        val colors = val::array();
        for (const std::string& c : hrn::wireColors()) colors.call<void>("push", c);
        val out = val::object();
        out.set("connectors", connectors);
        out.set("wires", wires);
        out.set("colors", colors);
        out.set("packing", hrn::kDefaultPacking);
        out.set("minBendFactor", hrn::kDefaultMinBendFactor);
        out.set("verified", false);
        return success(out);
    });
}

// {params: JSON text of insertConnector} -> {connector, state}.
val asmConnectorInsert(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string params = requireString(spec["params"], "spec.params");
        a::ConnectorId id = 0;
        edit(s, "Insert connector", [&](a::AssemblyDocument& d) { id = take(hrn::insertConnector(d, params)); });
        val out = val::object();
        out.set("connector", static_cast<double>(id));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// {params: JSON text, name?} -> {harness, state}.
val asmHarnessCreate(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string params = requireString(spec["params"], "spec.params");
        const std::string name = optionalString(spec, "name", "", "spec");
        a::HarnessId id = 0;
        edit(s, "Create harness", [&](a::AssemblyDocument& d) { id = take(hrn::createHarness(d, params, name)); });
        val out = val::object();
        out.set("harness", static_cast<double>(id));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// {harness, params?} -> {state}.
val asmHarnessUpdate(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::HarnessId id = requireId(spec["harness"], "spec.harness");
        const std::string params = optionalString(spec, "params", "", "spec");
        edit(s, "Edit harness", [&](a::AssemblyDocument& d) {
            if (const a::Status st = hrn::updateHarness(d, id, params); !st) throw KernelFailure{st.error()};
        });
        val out = val::object();
        out.set("state", stateToJs(s));
        return success(out);
    });
}

val asmHarnessReport(std::uint32_t handle, val id) {
    return withSession(handle, [&](Session& s) {
        const a::HarnessId harness = requireId(id, "harness");
        const hrn::HarnessPlan plan = take(hrn::harnessReport(s.active(), harness));
        std::string title;
        for (const a::HarnessRecord& r : s.active().harnesses())
            if (r.id == harness) title = r.name;
        const hrn::FlatDrawing drawing = take(hrn::flatDrawing(plan, title));
        val out = val::object();
        val branches = val::array();
        for (const hrn::BranchPlan& b : plan.branches) {
            val x = val::object();
            x.set("from", b.from);
            x.set("to", b.to);
            x.set("length", b.trace.length);
            x.set("diameter", b.diameter);
            x.set("radius", b.radius);
            x.set("minRadius", b.minRadius);
            branches.call<void>("push", x);
        }
        out.set("branches", branches);
        val wires = val::array();
        for (const hrn::WirePlan& w : plan.wires) {
            val x = val::object();
            x.set("name", w.wire.name);
            x.set("cable", w.wire.cable);
            x.set("section", w.wire.section);
            x.set("color", w.wire.color);
            x.set("from", w.wire.from.connector + ":" + w.wire.from.contact);
            x.set("to", w.wire.to.connector + ":" + w.wire.to.contact);
            x.set("length", w.length);
            x.set("cut", w.cut);
            wires.call<void>("push", x);
        }
        out.set("wires", wires);
        val notes = val::array();
        for (const auto& [ru, en] : plan.notes) {
            val x = val::object();
            x.set("ru", ru);
            x.set("en", en);
            notes.call<void>("push", x);
        }
        out.set("notes", notes);
        val csv = val::object();
        for (const bool russian : {true, false}) csv.set(russian ? "ru" : "en", hrn::connectionCsv(plan, russian));
        out.set("csvExport", csv);
        val flat = val::object();
        flat.set("dxf", drawing.dxf);
        flat.set("svg", drawing.svg);
        flat.set("format", drawing.format);
        flat.set("scale", drawing.scale);
        out.set("flat", flat);
        return success(out);
    });
}

val standardPartCatalog() {
    return guarded([&] {
        val list = val::array();
        for (const f::StandardFamilyInfo& info : f::standardFamilies()) {
            val x = val::object();
            x.set("id", info.id);
            x.set("standard", info.standard);
            x.set("source", info.source);
            x.set("verification", info.verification);
            x.set("verified", info.verified);
            val designations = val::array();
            for (const std::string& d : f::standardDesignations(info.family)) designations.call<void>("push", d);
            x.set("designations", designations);
            // Length series of the sizes of families with a length parameter.
            val lengths = val::object();
            val defaults = val::object();
            for (const std::string& d : f::standardDesignations(info.family)) {
                const std::vector<double> series = f::standardLengths(info.family, d);
                if (series.empty()) continue;
                val row = val::array();
                for (double l : series) row.call<void>("push", l);
                lengths.set(d, row);
                defaults.set(d, f::standardDefaultLength(info.family, d));
            }
            x.set("lengths", lengths);
            x.set("defaultLengths", defaults);
            // Check status and data level of the family and of every row (the loaded tables).
            val rows = val::object();
            if (const auto table = a::data::table(info.id)) {
                x.set("level", std::string(a::data::toString(table->level)));
                for (const a::data::TableRow& r : table->rows) {
                    val row = val::object();
                    row.set("verified", r.verification.verified);
                    row.set("level", std::string(a::data::toString(r.level)));
                    rows.set(r.designation, row);
                }
            }
            x.set("rows", rows);
            list.call<void>("push", x);
        }
        return success(list);
    });
}

// A table of the user or of the project over the built-in one (standard_data.hpp).
val asmLoadStandardTable(std::string level, std::string text) {
    return guarded([&] {
        const auto at = a::data::dataLevelFromString(level);
        if (!at || *at == a::data::DataLevel::BuiltIn) throw InputError("level must be 'user' or 'project'");
        const a::data::LoadReport report = a::data::loadTable(*at, text);
        val errors = val::array();
        for (const std::string& e : report.errors) errors.call<void>("push", e);
        val out = val::object();
        out.set("ok", report.ok);
        out.set("errors", errors);
        out.set("tableId", report.tableId);
        out.set("replaced", report.replaced);
        out.set("added", report.added);
        return success(out);
    });
}

val asmClearStandardTables(std::string level) {
    return guarded([&] {
        const auto at = a::data::dataLevelFromString(level);
        if (!at || *at == a::data::DataLevel::BuiltIn) throw InputError("level must be 'user' or 'project'");
        a::data::clearLevel(*at);
        return success(val(true));
    });
}

val asmOutdatedStandardParts(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        val out = val::array();
        for (a::DefinitionId id : f::outdatedStandardParts(s.history.document())) out.call<void>("push", id);
        return success(out);
    });
}

val asmUpdateStandardParts(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        f::StandardUpdateReport report;
        if (!f::outdatedStandardParts(s.history.document()).empty())
            edit(s, "Update standard parts", [&](a::AssemblyDocument& d) { report = take(f::updateStandardParts(d)); });
        val updated = val::array();
        for (a::DefinitionId id : report.updated) updated.call<void>("push", id);
        val notUpdated = val::array();
        for (const std::string& e : report.failed) notUpdated.call<void>("push", e);
        val broken = val::array();
        for (a::MateId id : report.brokenMates) broken.call<void>("push", id);
        val out = val::object();
        out.set("state", stateToJs(s));
        out.set("updated", updated);
        out.set("failed", notUpdated);
        out.set("brokenMates", broken);
        return success(out);
    });
}

// A part document offered as a user library part: it needs a configuration table (the sizes) with
// every row rebuildable and at least one mate reference (docs/assembly/FASTENERS.md, 18).
val libraryPartDescribe(std::string text) {
    return guarded([&] {
        auto doc = m::PartDocument::fromJson(text, registry());
        if (!doc) throw KernelFailure(doc.error());
        const m::ConfigurationTable table = doc.value().configurationTable();
        if (table.rows.empty()) throw InputError("a library part needs a configuration table (the sizes)");
        const std::vector<m::ConfigurationCheck> checks = doc.value().checkConfigurations();
        for (const m::ConfigurationCheck& c : checks) {
            if (!c.ok) {
                throw InputError("library part: configuration '" + c.designation + "' does not rebuild: " +
                                 (c.problems.empty() ? std::string("no body") : c.problems.front()));
            }
        }
        doc.value().rebuild();  // the references are found again in the final shape
        val references = val::array();
        for (const m::MateReferenceInfo& r : doc.value().mateReferences()) {
            if (!r.dangling) references.call<void>("push", r.saved.name);
        }
        if (references["length"].as<unsigned>() == 0) throw InputError("a library part needs at least one mate reference");
        const m::ConfigurationProperties own = doc.value().effectiveProperties();
        val sizes = val::array();
        for (std::size_t i = 0; i < table.rows.size(); ++i) {
            val c = val::object();
            c.set("designation", table.rows[i].designation);
            c.set("fullDesignation", doc.value().configurationDesignation(i));
            c.set("name", table.rows[i].name);
            sizes.call<void>("push", c);
        }
        val out = val::object();
        out.set("name", own.name);
        out.set("designation", own.designation);
        out.set("configurations", sizes);
        out.set("mateReferences", references);
        return success(out);
    });
}

// The part document of a library part with its configuration table made of the rows of a library table
// (format "bendcore-library-table", docs/assembly/FASTENERS.md, 18.2); `source` is the source name of the part.
val libraryApplyTable(std::string text, std::string table, std::string source) {
    return guarded([&] {
        auto out = a::library::applyTable(text, table, source);
        if (!out) throw KernelFailure(out.error());
        return success(val(std::move(out).value()));
    });
}

val standardPartDescribe(val spec) {
    return guarded([&] {
        const f::StandardPart part = standardPartFromJs(spec);
        val out = val::object();
        out.set("designation", part.properties.designation);
        out.set("equivalentDesignation", part.properties.equivalentDesignation);
        out.set("material", part.properties.material);
        out.set("density", part.properties.density);
        out.set("volume", part.properties.volume);
        out.set("mass", part.properties.mass);
        val dims = val::object();
        for (const auto& [key, value] : part.dimensions) dims.set(key, value);
        out.set("dimensions", dims);
        val refs = val::array();
        for (const a::PartMateReference& r : part.mateReferences) refs.call<void>("push", r.name);
        out.set("mateReferences", refs);
        return success(out);
    });
}

// Model of one fastener without a document: designation, volume, mass, thread, dimensions.
val fastenerDescribe(val spec) {
    return guarded([&] {
        const f::Fastener fs = take(f::makeFastener(fastenerSpecFromJs(spec, "spec")));
        val out = val::object();
        out.set("kind", kindId(fs.kind));
        out.set("name", fs.properties.name);
        out.set("designation", fs.properties.designation);
        out.set("equivalentDesignation", fs.properties.equivalentDesignation);
        out.set("material", fs.properties.material);
        out.set("strengthClass", fs.properties.strengthClass);
        out.set("density", fs.properties.density);
        out.set("volume", fs.properties.volume);
        out.set("mass", fs.properties.mass);
        val thread = val::object();
        thread.set("present", fs.thread.present);
        thread.set("designation", fs.thread.designation);
        thread.set("pitch", fs.thread.pitch);
        thread.set("fine", fs.thread.fine);
        thread.set("length", fs.thread.length);
        out.set("thread", thread);
        val dims = val::object();
        for (const auto& [key, value] : fs.dimensions) dims.set(key, value);
        out.set("dimensions", dims);
        return success(out);
    });
}

val asmRegisterSource(std::string name, std::string text) {
    if (name.empty() || name.find('#') != std::string::npos)
        return failure("InvalidInput", "source name must be non-empty, without '#'");
    sources()[name] = std::move(text);
    assemblyConfigurations().erase(name);
    return success(val(true));
}

// The text of a registered part document; null when the name is not registered. (DefinitionInfo.partSource
// is the name, the project set needs the text.)
val asmPartSourceText(std::string name) {
    return guarded([&] {
        const auto it = partSources().find(name);
        return success(it == partSources().end() ? val::null() : val(it->second.text));
    });
}

// A part document whose configurations components may use: {configurations: [{designation,
// fullDesignation, name}]}.
val asmRegisterPartSource(std::string name, std::string text) {
    return guarded([&] {
        if (name.empty() || name.find('#') != std::string::npos) throw InputError("part source name must be non-empty, without '#'");
        const PartSource& src = registerPartSource(name, text);
        val list = val::array();
        for (std::size_t i = 0; i < src.configurations.size(); ++i) {
            val c = val::object();
            c.set("designation", src.configurations[i].first);
            c.set("fullDesignation", src.configurations[i].second);
            c.set("name", src.names[i]);
            list.call<void>("push", c);
        }
        val out = val::object();
        out.set("configurations", list);
        return success(out);
    });
}

val asmCreate(std::string name) {
    return guarded([&] { return success(val(addSession(a::AssemblyDocument(name.empty() ? "Assembly" : name)))); });
}

val asmLoad(std::string json) {
    return guarded([&] {
        a::LoadedAssembly loaded = take(a::AssemblyDocument::fromJson(json, memoryLoadOptions()));
        val out = val::object();
        out.set("report", loadReportToJs(loaded.report));
        out.set("handle", addSession(std::move(loaded.document)));
        return success(out);
    });
}

namespace ex = bendcore::wasm_exchange;

// STEP text or bytes -> session. A Uint8Array is read in pieces straight from the JS buffer (no
// copy of the file in linear memory, docs/kernel/XCAF_IO.md, «Чтение без копии файла»); the
// XCAF document is the one AssemblyDocument::importStep builds from a string.
val asmImportStep(val step) {
    return guarded([&] {
        if (ex::isUint8Array(step)) {
            const k::AssemblyDocument xcaf = take(k::readStepAssembly(bendcore::wasm::JsByteSource(step)));
            return success(val(addSession(take(a::AssemblyDocument::fromXcaf(xcaf)))));
        }
        return success(val(addSession(take(a::AssemblyDocument::importStep(requireString(step, "STEP input"))))));
    });
}

// Option errors of the exchange helpers are argument errors of the caller.
template <typename Body>
auto withOptions(Body&& body) {
    try {
        return body();
    } catch (const ex::OptionError& e) {
        throw InputError(e.what());
    }
}

// IGES through XCAF (docs/ui/DATA_EXCHANGE.md): a root of several solids becomes an assembly
// of one part per solid; names and colours as in the file.
// Text or bytes; a Uint8Array without a copy of the file in linear memory (ex::readIgesFromJs).
val asmImportIges(val iges) {
    return guarded([&] {
        const k::AssemblyDocument xcaf = take(ex::isUint8Array(iges) ? ex::readIgesFromJs(iges)
                                                                    : k::readIgesAssembly(requireString(iges, "IGES input")));
        return success(val(addSession(take(a::AssemblyDocument::fromXcaf(xcaf)))));
    });
}

// {format: step|iges|stl|3mf, options} -> Uint8Array. Structure, names and colours as for
// exportStep; STL merges the parts, 3MF writes one object per part occurrence.
val asmExport(std::uint32_t handle, std::string format, val options) {
    return withSession(handle, [&](Session& s) {
        const k::AssemblyDocument xcaf = take(s.history.document().toXcaf());
        const std::string bytes = take(withOptions([&] { return ex::exportDocument(xcaf, format, options); }));
        return success(ex::bytesToJs(bytes));
    });
}

// Mass properties of the assembly (docs/assembly/ANALYSIS.md, section 1): every part occurrence
// with the density of its definition (or the mass of a purchased item), nested subassemblies
// and suppression taken from the document, summed with the parallel axis theorem. Parts without
// a mass are listed and left out of the total; volume and area cover all parts. components — per
// part occurrence (world coordinates, null without a mass); nodes — parts and subassemblies in
// traversal order with their own totals.
val massNodeToJs(const a::AssemblyDocument& doc, const a::MassNode& n) {
    val c = val::object();
    c.set("path", idArray(n.path));
    c.set("pathName", n.pathName);
    c.set("definition", static_cast<double>(n.definition));
    c.set("kind", std::string(n.kind == a::DefinitionKind::Part ? "part" : "assembly"));
    c.set("level", n.level);
    c.set("parts", static_cast<double>(n.parts));
    c.set("overridden", n.overridden);
    const a::PartProperties& pr = doc.definitionInfo(n.definition).properties;
    c.set("material", pr.material);
    c.set("density", pr.density ? val(*pr.density) : val::null());
    c.set("volume", n.volume);
    c.set("mass", n.mass ? ex::massToJs(*n.mass) : val::null());
    val missing = val::array();
    for (const std::string& m : n.missing) missing.call<void>("push", m);
    c.set("missing", missing);
    return c;
}

val asmMassProperties(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& doc = s.history.document();
        const a::AssemblyMassReport r = take(a::computeAssemblyMass(doc));
        val missing = val::array();
        for (const std::string& m : r.missing) missing.call<void>("push", m);
        val components = val::array();
        val nodes = val::array();
        for (const a::MassNode& n : r.nodes) {
            val x = massNodeToJs(doc, n);
            nodes.call<void>("push", x);
            if (n.kind == a::DefinitionKind::Part) components.call<void>("push", x);
        }
        val o = val::object();
        o.set("volume", r.volume);
        o.set("area", r.area);
        o.set("parts", static_cast<double>(r.parts));
        o.set("partsWithoutDensity", missing);
        o.set("complete", r.complete);
        o.set("components", components);
        o.set("nodes", nodes);
        o.set("mass", r.total ? ex::massToJs(*r.total) : val::null());
        return success(o);
    });
}

// ---- clearance and hole coaxiality (docs/assembly/ANALYSIS.md, sections 2 and 3)

a::ClearanceGroup clearanceGroupFromJs(const val& v, const std::string& what) {
    if (!isObject(v)) throw InputError(what + " must be an object {name, members}");
    a::ClearanceGroup g;
    g.name = optionalString(v, "name", "", what);
    for (const val& m : arrayItems(v["members"], what + ".members")) g.members.push_back(pathFromJs(m, what + ".members[]"));
    return g;
}

val asmClearance(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::ClearanceOptions o;
        o.threshold = s.active().analysisSettings().clearanceThreshold;
        if (present(options)) {
            o.threshold = optionalNumber(options, "threshold", o.threshold, "options");
            o.includeSameTopLevel = optionalBool(options, "includeSameTopLevel", true, "options");
            o.includeContacts = optionalBool(options, "includeContacts", false, "options");
            o.contactTolerance = optionalNumber(options, "contactTolerance", o.contactTolerance, "options");
            o.parallelPairs = optionalBool(options, "parallelPairs", true, "options");
            if (present(options["groups"]))
                for (const val& g : arrayItems(options["groups"], "options.groups")) o.groups.push_back(clearanceGroupFromJs(g, "options.groups[]"));
        }
        const a::ClearanceReport r = take(a::checkClearance(s.active(), o));
        val bodies = val::array();
        for (const a::ClearanceBody& b : r.bodies) {
            val x = val::object();
            x.set("name", b.name);
            val paths = val::array();
            for (const a::OccurrencePath& p : b.paths) paths.call<void>("push", idArray(p));
            x.set("paths", paths);
            bodies.call<void>("push", x);
        }
        val pairs = val::array();
        for (const a::ClearancePair& p : r.pairs) {
            val x = val::object();
            x.set("a", static_cast<double>(p.a));
            x.set("b", static_cast<double>(p.b));
            x.set("kind", std::string(p.kind == a::ClearanceKind::Violation ? "violation" : "contact"));
            x.set("distance", p.distance);
            x.set("pointA", jsVec(p.pointA));
            x.set("pointB", jsVec(p.pointB));
            pairs.call<void>("push", x);
        }
        val out = val::object();
        out.set("threshold", o.threshold);
        out.set("bodies", bodies);
        out.set("pairs", pairs);
        out.set("totalPairs", static_cast<double>(r.totalPairs));
        out.set("candidatePairs", static_cast<double>(r.candidatePairs));
        out.set("violations", static_cast<double>(r.violations));
        out.set("contacts", static_cast<double>(r.contacts));
        out.set("minimum", r.minimum ? val(*r.minimum) : val::null());
        return success(out);
    });
}

val asmMinimumDistance(std::uint32_t handle, val groupA, val groupB) {
    return withSession(handle, [&](Session& s) {
        const a::MinimumDistance d = take(a::minimumDistance(s.active(), clearanceGroupFromJs(groupA, "a"), clearanceGroupFromJs(groupB, "b")));
        val out = val::object();
        out.set("distance", d.distance);
        out.set("pointA", jsVec(d.pointA));
        out.set("pointB", jsVec(d.pointB));
        return success(out);
    });
}

val asmCoaxiality(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::CoaxialityOptions o;
        const a::AnalysisSettings& st = s.active().analysisSettings();
        o.tolerance = st.coaxialityTolerance;
        o.angleTolerance = st.coaxialityAngle;
        o.diameterTolerance = st.diameterTolerance;
        if (present(options)) {
            o.tolerance = optionalNumber(options, "tolerance", o.tolerance, "options");
            o.angleTolerance = optionalNumber(options, "angleTolerance", o.angleTolerance, "options");
            o.diameterTolerance = optionalNumber(options, "diameterTolerance", o.diameterTolerance, "options");
            o.matchAngle = optionalNumber(options, "matchAngle", o.matchAngle, "options");
            o.searchDistance = optionalNumber(options, "searchDistance", o.searchDistance, "options");
            o.minCoverage = optionalNumber(options, "minCoverage", o.minCoverage, "options");
            o.includeSameTopLevel = optionalBool(options, "includeSameTopLevel", true, "options");
            o.reportAligned = optionalBool(options, "reportAligned", true, "options");
        }
        const a::CoaxialityReport r = take(a::checkCoaxiality(s.active(), o));
        val holes = val::array();
        for (const a::Hole& h : r.holes) {
            val x = val::object();
            x.set("path", idArray(h.path));
            x.set("pathName", h.pathName);
            x.set("faces", idArray(h.faces));
            x.set("point", jsVec(h.point));
            x.set("direction", jsVec(h.direction));
            x.set("radius", h.radius);
            x.set("length", h.length);
            holes.call<void>("push", x);
        }
        val pairs = val::array();
        for (const a::CoaxialPair& p : r.pairs) {
            val x = val::object();
            x.set("a", static_cast<double>(p.a));
            x.set("b", static_cast<double>(p.b));
            x.set("offset", p.offset);
            x.set("angle", p.angle);
            x.set("diameterA", p.diameterA);
            x.set("diameterB", p.diameterB);
            x.set("offsetExceeded", p.offsetExceeded);
            x.set("angleExceeded", p.angleExceeded);
            x.set("diameterDiffers", p.diameterDiffers);
            x.set("ok", p.ok());
            pairs.call<void>("push", x);
        }
        val out = val::object();
        out.set("holes", holes);
        out.set("pairs", pairs);
        out.set("deviations", static_cast<double>(r.deviations));
        return success(out);
    });
}

// Thresholds of the analysis panels, stored in the file (format v8): one history step.
val asmSetAnalysisSettings(std::uint32_t handle, val changes) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(changes)) throw InputError("changes must be an object");
        edit(s, "Analysis thresholds", [&](a::AssemblyDocument& d) {
            a::AnalysisSettings st = d.analysisSettings();
            st.clearanceThreshold = optionalNumber(changes, "clearanceThreshold", st.clearanceThreshold, "changes");
            st.coaxialityTolerance = optionalNumber(changes, "coaxialityTolerance", st.coaxialityTolerance, "changes");
            st.coaxialityAngle = optionalNumber(changes, "coaxialityAngle", st.coaxialityAngle, "changes");
            st.diameterTolerance = optionalNumber(changes, "diameterTolerance", st.diameterTolerance, "changes");
            st.interferenceVolumeTolerance = optionalNumber(changes, "interferenceVolumeTolerance", st.interferenceVolumeTolerance, "changes");
            st.fastenerFilter = optionalBool(changes, "fastenerFilter", st.fastenerFilter, "changes");
            st.separateCoincidentFaces = optionalBool(changes, "separateCoincidentFaces", st.separateCoincidentFaces, "changes");
            check(d.setAnalysisSettings(st));
        }, false);
        return success(val(true));
    });
}

// ---- dimension chains (docs/assembly/TOLERANCE_CHAINS.md)

val toleranceToJs(const a::ChainTolerance& t) {
    val o = val::object();
    const char* kind = t.kind == a::ChainToleranceKind::Class     ? "class"
                       : t.kind == a::ChainToleranceKind::Limits  ? "limits"
                       : t.kind == a::ChainToleranceKind::Contact ? "contact"
                                                                  : "none";
    o.set("kind", std::string(kind));
    if (t.kind == a::ChainToleranceKind::Class) o.set("class", t.cls);
    if (t.kind == a::ChainToleranceKind::Limits) {
        o.set("upper", t.upper);
        o.set("lower", t.lower);
    }
    return o;
}

a::ChainTolerance toleranceFromJs(const val& v, const std::string& what) {
    a::ChainTolerance t;
    if (!present(v)) return t;
    const std::string kind = requireString(v["kind"], what + ".kind");
    if (kind == "class") {
        t.kind = a::ChainToleranceKind::Class;
        t.cls = requireString(v["class"], what + ".class");
    } else if (kind == "limits") {
        t.kind = a::ChainToleranceKind::Limits;
        t.upper = optionalNumber(v, "upper", 0.0, what);
        t.lower = optionalNumber(v, "lower", 0.0, what);
    } else if (kind == "contact") {
        t.kind = a::ChainToleranceKind::Contact;
    } else if (kind != "none") {
        throw InputError(what + ".kind must be none, class, limits or contact");
    }
    return t;
}

const char* linkKindName(a::ChainLinkKind k) {
    return k == a::ChainLinkKind::Mate ? "mate" : k == a::ChainLinkKind::Part ? "part" : "manual";
}

val chainToJs(const a::ToleranceChain& c) {
    val o = val::object();
    o.set("id", c.id);
    o.set("name", c.name);
    o.set("a", refToJs(c.a));
    o.set("b", refToJs(c.b));
    o.set("risk", c.risk);
    o.set("type", std::string(a::toString(c.type)));
    if (c.required) {
        val r = val::object();
        r.set("upper", c.required->upper);
        r.set("lower", c.required->lower);
        o.set("required", r);
    }
    val links = val::array();
    for (const a::ChainLink& l : c.links) {
        val x = val::object();
        x.set("name", l.name);
        x.set("kind", std::string(linkKindName(l.kind)));
        if (l.mate != 0) x.set("mate", static_cast<double>(l.mate));
        x.set("dimension", l.dimension);
        x.set("from", refToJs(l.from));
        x.set("to", refToJs(l.to));
        x.set("tolerance", toleranceToJs(l.tolerance));
        x.set("lambda", l.law.lambda);
        x.set("alpha", l.law.alpha);
        if (l.angle) x.set("angle", toleranceToJs(*l.angle));
        links.call<void>("push", x);
    }
    o.set("links", links);
    return o;
}

a::ToleranceChain chainFromJs(const val& v) {
    if (!isObject(v)) throw InputError("chain must be an object");
    a::ToleranceChain c;
    c.name = optionalString(v, "name", "", "chain");
    c.a = refFromJs(v["a"], "chain.a");
    c.b = refFromJs(v["b"], "chain.b");
    c.risk = optionalNumber(v, "risk", 3.0, "chain");
    {
        const std::string type = optionalString(v, "type", "linear", "chain");
        if (type == "planar") c.type = a::ChainType::Planar;
        else if (type == "angular") c.type = a::ChainType::Angular;
        else if (type != "linear") throw InputError("chain.type must be linear, planar or angular");
    }
    if (present(v["required"]))
        c.required = a::ChainRequirement{optionalNumber(v["required"], "upper", 0.0, "chain.required"),
                                         optionalNumber(v["required"], "lower", 0.0, "chain.required")};
    std::size_t k = 0;
    for (const val& x : arrayItems(v["links"], "chain.links")) {
        const std::string what = "chain.links[" + std::to_string(k++) + "]";
        a::ChainLink l;
        l.name = optionalString(x, "name", "", what);
        const std::string kind = optionalString(x, "kind", "manual", what);
        l.kind = kind == "mate" ? a::ChainLinkKind::Mate : kind == "part" ? a::ChainLinkKind::Part : a::ChainLinkKind::Manual;
        if (present(x["mate"])) l.mate = requireId(x["mate"], what + ".mate");
        l.dimension = optionalString(x, "dimension", "", what);
        l.from = refFromJs(x["from"], what + ".from");
        l.to = refFromJs(x["to"], what + ".to");
        l.tolerance = toleranceFromJs(x["tolerance"], what + ".tolerance");
        l.law.lambda = optionalNumber(x, "lambda", 1.0 / 9.0, what);
        l.law.alpha = optionalNumber(x, "alpha", 0.0, what);
        if (present(x["angle"])) l.angle = toleranceFromJs(x["angle"], what + ".angle");
        c.links.push_back(std::move(l));
    }
    return c;
}

val methodToJs(const a::ChainMethodResult& m) {
    val o = val::object();
    o.set("upper", m.upper);
    o.set("lower", m.lower);
    o.set("tolerance", m.tolerance);
    o.set("middle", m.middle);
    return o;
}

val chainEvaluationToJs(const a::ChainEvaluation& e) {
    val o = val::object();
    o.set("ok", e.ok());
    o.set("nominal", e.nominal);
    o.set("sumNominal", e.sumNominal);
    o.set("closureError", e.closureError);
    o.set("type", std::string(a::toString(e.type)));
    o.set("unit", e.unit);
    val links = val::array();
    for (const a::ChainLinkResult& l : e.links) {
        val x = val::object();
        x.set("name", l.name);
        x.set("kind", std::string(linkKindName(l.kind)));
        x.set("dimension", l.dimension);
        x.set("nominal", l.nominal);
        x.set("direction", l.direction);
        x.set("upper", l.upper);
        x.set("lower", l.lower);
        x.set("tolerance", l.tolerance);
        x.set("shareMaxMin", l.shareMaxMin);
        x.set("shareProbabilistic", l.shareProbabilistic);
        x.set("coefficient", l.coefficient);
        links.call<void>("push", x);
    }
    o.set("links", links);
    val angleTerms = val::array();
    for (const a::ChainAngleTerm& t : e.angleTerms) {
        val x = val::object();
        x.set("link", t.link);
        x.set("coefficient", t.coefficient);
        x.set("upper", t.upper);
        x.set("lower", t.lower);
        x.set("tolerance", t.tolerance);
        x.set("shareMaxMin", t.shareMaxMin);
        x.set("shareProbabilistic", t.shareProbabilistic);
        angleTerms.call<void>("push", x);
    }
    o.set("angleTerms", angleTerms);
    val problems = val::array();
    for (const a::ChainProblem& p : e.problems) {
        val x = val::object();
        x.set("code", std::string(a::toString(p.code)));
        x.set("link", p.link);
        x.set("detail", p.detail);
        problems.call<void>("push", x);
    }
    o.set("problems", problems);
    if (e.ok()) {
        o.set("maxMin", methodToJs(e.calculation.maxMin));
        o.set("probabilistic", methodToJs(e.calculation.probabilistic));
        o.set("sigma", e.calculation.sigma);
    }
    if (e.outPercent) o.set("outPercent", *e.outPercent);
    return o;
}

const a::ToleranceChain& storedChain(const a::AssemblyDocument& d, const std::string& id) {
    for (const a::ToleranceChain& c : d.toleranceChains())
        if (c.id == id) return c;
    throw InputError("no tolerance chain '" + id + "'");
}

// Stored chains with their evaluation: {chains: [{chain, evaluation}]}.
val asmChains(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        val list = val::array();
        for (const a::ToleranceChain& c : s.active().toleranceChains()) {
            val x = val::object();
            x.set("chain", chainToJs(c));
            x.set("evaluation", chainEvaluationToJs(a::evaluateToleranceChain(s.active(), c)));
            list.call<void>("push", x);
        }
        val out = val::object();
        out.set("chains", list);
        return success(out);
    });
}

// {a, b}: chain through part dimensions and mates; nothing changes.
val asmChainBuild(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        if (optionalString(spec, "type", "linear", "spec") != "linear")
            throw InputError("automatic construction is only for linear chains: add the links of a planar or angular chain by hand");
        const a::ToleranceChain c = take(a::buildToleranceChain(s.active(), refFromJs(spec["a"], "spec.a"),
                                                                refFromJs(spec["b"], "spec.b"), {registry()}));
        val out = val::object();
        out.set("chain", chainToJs(c));
        out.set("evaluation", chainEvaluationToJs(a::evaluateToleranceChain(s.active(), c)));
        return success(out);
    });
}

// {from, to}: a manual link.
val asmChainManualLink(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        a::ToleranceChain c;
        c.links.push_back(take(a::manualChainLink(s.active(), refFromJs(spec["from"], "spec.from"), refFromJs(spec["to"], "spec.to"))));
        c.a = c.links[0].from;
        c.b = c.links[0].to;
        val out = val::object();
        out.set("link", chainToJs(c)["links"][0]);
        return success(out);
    });
}

val asmChainAdd(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        std::string id;
        const a::ToleranceChain c = chainFromJs(spec);
        edit(s, "Add tolerance chain", [&](a::AssemblyDocument& d) { id = take(d.addToleranceChain(c)); }, false);
        val out = val::object();
        out.set("id", id);
        return success(out);
    });
}

// Stores the chain; the tolerances of its part dimensions are remembered for new chains.
val asmChainEdit(std::uint32_t handle, val idValue, val spec) {
    return withSession(handle, [&](Session& s) {
        const std::string id = requireString(idValue, "id");
        const a::ToleranceChain c = chainFromJs(spec);
        edit(s, "Edit tolerance chain", [&](a::AssemblyDocument& d) {
            check(d.editToleranceChain(id, c));
            for (const a::ChainLink& l : storedChain(d, id).links) {
                if (l.dimension.empty() || l.tolerance.kind == a::ChainToleranceKind::None) continue;
                const a::DefinitionId def = take(d.partDefinitionAt(l.from.path));
                check(d.setDimensionTolerance(def, l.dimension, l.tolerance));
            }
        }, false);
        return success(val::object());
    });
}

val asmChainRemove(std::uint32_t handle, val idValue) {
    return withSession(handle, [&](Session& s) {
        const std::string id = requireString(idValue, "id");
        edit(s, "Remove tolerance chain", [&](a::AssemblyDocument& d) { check(d.removeToleranceChain(id)); }, false);
        return success(val::object());
    });
}

// Inverse problem, nothing is written: {id, method: "maxMin" | "probabilistic", rule: "equal" | "sameGrade",
// requiredT?: mm, fixed?: [link numbers], fields?: {linkNumber: "H" | "h" | "js"}} -> proposal per link.
val asmChainDistribute(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::ToleranceChain& c = storedChain(s.active(), requireString(spec["id"], "spec.id"));
        if (c.type == a::ChainType::Angular) throw InputError("the distribution of tolerances is for linear and planar chains");
        const std::string methodName = optionalString(spec, "method", "maxMin", "spec");
        const std::string ruleName = optionalString(spec, "rule", "equal", "spec");
        if (methodName != "maxMin" && methodName != "probabilistic") throw InputError("spec.method must be maxMin or probabilistic");
        if (ruleName != "equal" && ruleName != "sameGrade") throw InputError("spec.rule must be equal or sameGrade");
        // The nominals and coefficients come from the model; a link without a tolerance is still measurable.
        a::ToleranceChain probe = c;
        for (a::ChainLink& l : probe.links)
            if (l.tolerance.kind == a::ChainToleranceKind::None) l.tolerance = {a::ChainToleranceKind::Contact, "", 0.0, 0.0};
        const a::ChainEvaluation m = a::evaluateToleranceChain(s.active(), probe);
        if (!m.ok()) throw InputError("the chain has problems: " + std::string(a::toString(m.problems[0].code)) + " " + m.problems[0].detail);
        std::vector<bool> fixed(c.links.size(), false);
        if (present(spec["fixed"]))
            for (const val& n : arrayItems(spec["fixed"], "spec.fixed")) {
                const std::size_t k = static_cast<std::size_t>(requireId(n, "spec.fixed[]"));
                if (k < 1 || k > fixed.size()) throw InputError("spec.fixed: no link " + std::to_string(k));
                fixed[k - 1] = true;
            }
        std::vector<a::DistributeLink> links;
        for (std::size_t i = 0; i < c.links.size(); ++i) {
            a::DistributeLink l;
            l.nominal = m.links[i].nominal;
            l.coefficient = std::abs(m.links[i].coefficient);
            l.lambda = c.links[i].law.lambda;
            l.fixed = fixed[i] || c.links[i].tolerance.kind == a::ChainToleranceKind::Contact;
            l.field = "js";
            if (present(spec["fields"])) {
                const val f = spec["fields"][std::to_string(i + 1)];
                if (present(f)) l.field = requireString(f, "spec.fields");
            }
            if (l.fixed) {
                double up = 0.0, lo = 0.0;
                if (c.links[i].tolerance.kind != a::ChainToleranceKind::None) {
                    up = m.links[i].upper;
                    lo = m.links[i].lower;
                }
                l.fixedUpper = up;
                l.fixedLower = lo;
            }
            links.push_back(l);
        }
        double required = 0.0;
        if (present(spec["requiredT"])) required = requireNumber(spec["requiredT"], "spec.requiredT");
        else if (c.required) required = c.required->upper - c.required->lower;
        else throw InputError("the closing link has no required tolerance: pass spec.requiredT");
        const a::DistributeResult r = take(a::distributeTolerance(
            required, links, methodName == "maxMin" ? a::DistributeMethod::MaxMin : a::DistributeMethod::Probabilistic,
            ruleName == "equal" ? a::DistributeRule::Equal : a::DistributeRule::SameGrade, c.risk));
        val out = val::object();
        out.set("grade", r.grade);
        out.set("unitCount", r.unitCount);
        out.set("achieved", r.achieved);
        out.set("reserve", r.reserve);
        out.set("requiredT", required);
        val list = val::array();
        for (const a::DistributeProposal& p : r.links) {
            val x = val::object();
            x.set("fixed", p.fixed);
            x.set("nominal", p.nominal);
            x.set("coefficient", p.coefficient);
            x.set("tolerance", p.tolerance);
            x.set("upper", p.upper);
            x.set("lower", p.lower);
            x.set("class", p.cls);
            list.call<void>("push", x);
        }
        out.set("links", list);
        return success(out);
    });
}

// {id, format: "csv" | "svg" | "dxf", russian} -> {text}.
val asmChainReport(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::ToleranceChain& c = storedChain(s.active(), requireString(spec["id"], "spec.id"));
        const std::string format = requireString(spec["format"], "spec.format");
        const bool russian = optionalBool(spec, "russian", false, "spec");
        const a::ChainEvaluation e = a::evaluateToleranceChain(s.active(), c);
        std::string text;
        if (format == "csv") {
            if (!e.ok()) throw InputError("the tolerance chain has problems: no table");
            text = a::toleranceChainCsv(s.active(), c, e, russian);
        } else if (format == "svg" || format == "dxf") {
            text = take(a::toleranceChainSheet(c, e, format == "svg" ? a::ChainSheetFormat::Svg : a::ChainSheetFormat::Dxf, russian));
        } else {
            throw InputError("spec.format must be csv, svg or dxf");
        }
        val out = val::object();
        out.set("text", text);
        return success(out);
    });
}

// ---- comparison, visualization, sensors (docs/assembly/ANALYSIS.md, sections 8-10)

val rgbToJs(const a::Rgb& c) {
    val v = val::array();
    for (double x : c) v.call<void>("push", x);
    return v;
}

val changeToJs(const a::ComponentChange& c) {
    val o = val::object();
    o.set("kind", std::string(a::toString(c.kind)));
    o.set("pathName", c.pathName);
    o.set("pathA", idArray(c.pathA));
    o.set("pathB", idArray(c.pathB));
    o.set("definitionKind", std::string(c.definitionKind == a::DefinitionKind::Part ? "part" : "assembly"));
    o.set("definitionA", c.definitionA);
    o.set("definitionB", c.definitionB);
    o.set("configurationA", c.configurationA);
    o.set("configurationB", c.configurationB);
    o.set("replaced", c.replaced);
    o.set("configurationChanged", c.configurationChanged);
    o.set("suppressionChanged", c.suppressionChanged);
    o.set("suppressedA", c.suppressedA);
    o.set("suppressedB", c.suppressedB);
    o.set("geometryChanged", c.geometryChanged);
    o.set("moved", c.moved);
    o.set("shift", jsVec(c.shift));
    o.set("shiftDistance", c.shiftDistance);
    o.set("axis", jsVec(c.axis));
    o.set("angle", c.angle);
    o.set("parts", static_cast<double>(c.parts));
    return o;
}

// `other` is the base (A) of the comparison: the handle of an open document or the text of a saved one;
// the current document is B. options {positionTolerance?, angleTolerance?, geometryTolerance?} (mm, degrees).
val asmCompare(std::uint32_t handle, val other, val options) {
    return withSession(handle, [&](Session& s) {
        a::CompareOptions o;
        if (present(options)) {
            o.positionTolerance = optionalNumber(options, "positionTolerance", o.positionTolerance, "options");
            o.angleTolerance = optionalNumber(options, "angleTolerance", o.angleTolerance, "options");
            o.geometryTolerance = optionalNumber(options, "geometryTolerance", o.geometryTolerance, "options");
        }
        std::optional<a::LoadedAssembly> loaded;
        const a::AssemblyDocument* base = nullptr;
        if (other.isNumber()) {
            auto it = sessions().find(other.as<std::uint32_t>());
            if (it == sessions().end()) throw InputError("unknown assembly handle " + std::to_string(other.as<std::uint32_t>()));
            base = &it->second->history.document();
        } else {
            loaded = take(a::AssemblyDocument::fromJson(requireString(other, "other"), memoryLoadOptions()));
            base = &loaded->document;
        }
        const a::AssemblyComparison r = take(a::compareAssemblies(*base, s.history.document(), o));
        val changes = val::array();
        for (const a::ComponentChange& c : r.changes) changes.call<void>("push", changeToJs(c));
        val out = val::object();
        out.set("changes", changes);
        out.set("added", static_cast<double>(r.added));
        out.set("removed", static_cast<double>(r.removed));
        out.set("changed", static_cast<double>(r.changed));
        out.set("unchanged", static_cast<double>(r.unchanged));
        out.set("configurationA", r.configurationA);
        out.set("configurationB", r.configurationB);
        out.set("identical", r.identical());
        return success(out);
    });
}

a::VisualizationSettings visualizationFromJs(const val& v, a::VisualizationSettings base) {
    if (!isObject(v)) throw InputError("changes must be an object");
    if (present(v["mode"])) {
        const std::string text = requireString(v["mode"], "changes.mode");
        const auto m = a::visualizationModeFromString(text);
        if (!m) throw InputError("changes.mode must be none, mass, material, count or property");
        base.mode = *m;
    }
    base.property = optionalString(v, "property", base.property, "changes");
    base.descending = optionalBool(v, "descending", base.descending, "changes");
    return base;
}

// Colouring and the sorted list of the components; `options` overrides the settings of the document
// ({mode, property, descending}) without changing it.
val asmVisualization(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::VisualizationSettings st = s.active().visualization();
        if (present(options)) st = visualizationFromJs(options, st);
        if (st.mode == a::VisualizationMode::None) {
            val out = val::object();
            out.set("settings", visualizationSettingsToJs(st));
            out.set("components", val::array());
            out.set("order", val::array());
            out.set("legend", val::null());
            return success(out);
        }
        const a::VisualizationReport r = take(a::visualizeAssembly(s.active(), st));
        val comps = val::array();
        for (const a::VisualizedComponent& c : r.components) {
            val x = val::object();
            x.set("path", idArray(c.path));
            x.set("pathName", c.pathName);
            x.set("definition", static_cast<double>(c.definition));
            x.set("label", c.label);
            x.set("hasValue", c.hasValue);
            x.set("value", c.value ? val(*c.value) : val::null());
            x.set("category", static_cast<double>(c.category));
            x.set("color", rgbToJs(c.color));
            x.set("rank", static_cast<double>(c.rank));
            comps.call<void>("push", x);
        }
        val order = val::array();
        for (std::size_t i : r.order) order.call<void>("push", static_cast<double>(i));
        val legend = val::object();
        legend.set("numeric", r.legend.numeric);
        legend.set("unit", r.legend.unit);
        legend.set("minimum", r.legend.minimum);
        legend.set("maximum", r.legend.maximum);
        legend.set("missingColor", rgbToJs(r.legend.missingColor));
        val stops = val::array();
        for (const a::LegendStop& g : r.legend.stops) {
            val x = val::object();
            x.set("t", g.t);
            x.set("color", rgbToJs(g.color));
            stops.call<void>("push", x);
        }
        legend.set("stops", stops);
        val cats = val::array();
        for (const a::LegendCategory& c : r.legend.categories) {
            val x = val::object();
            x.set("label", c.label);
            x.set("color", rgbToJs(c.color));
            x.set("count", static_cast<double>(c.count));
            cats.call<void>("push", x);
        }
        legend.set("categories", cats);
        val out = val::object();
        out.set("settings", visualizationSettingsToJs(r.settings));
        out.set("components", comps);
        out.set("order", order);
        out.set("legend", legend);
        return success(out);
    });
}

val asmSetVisualization(std::uint32_t handle, val changes) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Visualization", [&](a::AssemblyDocument& d) { check(d.setVisualization(visualizationFromJs(changes, d.visualization()))); }, false);
        return success(val(true));
    });
}

// Settings of the collision detection while dragging (format v16): {mode: off | highlight | stop, physical, sound}.
val asmSetCollision(std::uint32_t handle, val changes) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Collision settings", [&](a::AssemblyDocument& d) { check(d.setCollision(collisionFromJs(changes, d.collision()))); }, false);
        return success(val(true));
    });
}

// The pairs of parts that collide now: {contacts, parts} with the options {deflection, clearance, contactTolerance,
// volumeTolerance} (mm, mm, mm, mm^3).
val asmCollisions(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::CollisionOptions o;
        if (present(options)) {
            o.deflection = optionalNumber(options, "deflection", o.deflection, "options");
            o.clearance = optionalNumber(options, "clearance", o.clearance, "options");
            o.contactTolerance = optionalNumber(options, "contactTolerance", o.contactTolerance, "options");
            o.volumeTolerance = optionalNumber(options, "volumeTolerance", o.volumeTolerance, "options");
        }
        const a::CollisionScene scene = take(a::CollisionScene::build(s.active(), o));
        val out = val::object();
        out.set("contacts", collisionContactsToJs(take(scene.findContacts())));
        out.set("parts", static_cast<double>(scene.partCount()));
        return success(out);
    });
}

std::vector<a::OccurrencePath> pathsFromJs(const val& v, const std::string& what) {
    std::vector<a::OccurrencePath> out;
    if (!present(v)) return out;
    for (const val& p : arrayItems(v, what)) out.push_back(pathFromJs(p, what + "[]"));
    return out;
}

// spec {name?, kind: mass | clearance | distance, condition: less | greater | outside, threshold,
// thresholdMax? (outside), a?: [path], b?: [path], measurement?, enabled?}; changes override `base`.
a::AssemblySensor sensorFromJs(const val& spec, a::AssemblySensor base) {
    if (!isObject(spec)) throw InputError("spec must be an object");
    base.name = optionalString(spec, "name", base.name, "spec");
    if (present(spec["kind"])) {
        const auto k = a::sensorKindFromString(requireString(spec["kind"], "spec.kind"));
        if (!k) throw InputError("spec.kind must be mass, clearance or distance");
        base.kind = *k;
    }
    if (present(spec["condition"])) {
        const auto c = a::sensorConditionFromString(requireString(spec["condition"], "spec.condition"));
        if (!c) throw InputError("spec.condition must be less, greater or outside");
        base.condition = *c;
    }
    base.threshold = optionalNumber(spec, "threshold", base.threshold, "spec");
    base.thresholdMax = optionalNumber(spec, "thresholdMax", base.thresholdMax, "spec");
    if (present(spec["a"])) base.a = pathsFromJs(spec["a"], "spec.a");
    if (present(spec["b"])) base.b = pathsFromJs(spec["b"], "spec.b");
    base.measurement = optionalString(spec, "measurement", base.measurement, "spec");
    base.enabled = optionalBool(spec, "enabled", base.enabled, "spec");
    return base;
}

val asmAddSensor(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        std::string id;
        edit(s, "Add sensor", [&](a::AssemblyDocument& d) { id = take(d.addSensor(sensorFromJs(spec, {}))); }, false);
        return success(val(id));
    });
}

val asmEditSensor(std::uint32_t handle, val idValue, val changes) {
    return withSession(handle, [&](Session& s) {
        const std::string id = requireString(idValue, "id");
        edit(s, "Edit sensor", [&](a::AssemblyDocument& d) {
            for (const a::AssemblySensor& e : d.sensors())
                if (e.id == id) return check(d.editSensor(id, sensorFromJs(changes, e)));
            throw InputError("no sensor '" + id + "'");
        }, false);
        return success(val(true));
    });
}

val asmRemoveSensor(std::uint32_t handle, val idValue) {
    return withSession(handle, [&](Session& s) {
        const std::string id = requireString(idValue, "id");
        edit(s, "Remove sensor", [&](a::AssemblyDocument& d) { check(d.removeSensor(id)); }, false);
        return success(val(true));
    });
}

// Values and states of the sensors; newlyAlerted marks an alert that was not there at the previous call.
val asmSensors(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        const a::SensorReport r = take(a::evaluateSensors(s.active()));
        val list = val::array();
        for (const a::SensorState& st : r.sensors) {
            val x = val::object();
            x.set("id", st.id);
            x.set("name", st.name);
            x.set("kind", std::string(a::toString(st.kind)));
            x.set("condition", std::string(a::toString(st.condition)));
            x.set("status", std::string(a::toString(st.status)));
            x.set("value", st.value);
            x.set("unit", st.unit);
            x.set("threshold", st.threshold);
            x.set("thresholdMax", st.thresholdMax);
            x.set("newlyAlerted", st.newlyAlerted);
            x.set("reason", st.reason);
            x.set("pointA", jsVec(st.pointA));
            x.set("pointB", jsVec(st.pointB));
            list.call<void>("push", x);
        }
        val out = val::object();
        out.set("sensors", list);
        out.set("alerts", static_cast<double>(r.alerts));
        out.set("newAlerts", static_cast<double>(r.newAlerts));
        return success(out);
    });
}

// Built-in material library of the kernel (the same list as materialLibrary of the modeling
// module): the component properties panel picks the material and its density from it.
val asmMaterialLibrary() { return success(bendcore::wasm_analysis::materialsToJs()); }

val asmLoadMaterials(std::string level, std::string text) {
    auto count = bendcore::wasm_analysis::loadMaterials(level, text);
    return count ? success(val(count.value())) : failure(count.error());
}

val asmDispose(std::uint32_t handle) {
    if (!sessions().erase(handle)) return failure("InvalidInput", "unknown assembly handle " + std::to_string(handle));
    // Meshes no longer referenced by any document keep only their cache entry: drop them.
    std::set<const TopoDS_TShape*> used;
    for (const auto& [h, s] : sessions())
        for (const a::Definition& d : s->history.document().definitions())
            if (!d.shape.IsNull()) used.insert(d.shape.TShape().get());
    for (const auto& [h, s] : sessions())
        if (const auto machined = s->history.document().machinedParts())
            for (const a::MachinedPart& part : machined.value()) used.insert(part.shape.TShape().get());
    for (auto it = meshKeys().begin(); it != meshKeys().end();) {
        if (!used.count(it->first)) it = meshKeys().erase(it);
        else ++it;
    }
    return success(val(true));
}

// ------------------------------------------------------------------ motion study (C2, docs/assembly/MOTION.md)

val lawToJs(const a::MotionLaw& l) {
    val o = val::object();
    o.set("kind", std::string(a::toString(l.kind)));
    o.set("start", l.start);
    o.set("speed", l.speed);
    val table = val::array();
    for (const a::MotionTablePoint& p : l.table) {
        val row = val::array();
        row.call<void>("push", p.time);
        row.call<void>("push", p.value);
        table.call<void>("push", row);
    }
    o.set("table", table);
    o.set("smooth", l.smooth);
    o.set("expression", l.expression);
    return o;
}

a::MotionLaw lawFromJs(const val& v, a::MotionLaw base, const std::string& what) {
    if (!isObject(v)) throw InputError(what + " must be an object");
    if (present(v["kind"])) {
        const auto k = a::motionLawKindFromString(requireString(v["kind"], what + ".kind"));
        if (!k) throw InputError(what + ".kind must be constant, table or expression");
        base.kind = *k;
    }
    base.start = optionalNumber(v, "start", base.start, what);
    base.speed = optionalNumber(v, "speed", base.speed, what);
    base.smooth = optionalBool(v, "smooth", base.smooth, what);
    base.expression = optionalString(v, "expression", base.expression, what);
    if (present(v["table"])) {
        base.table.clear();
        for (const val& row : arrayItems(v["table"], what + ".table")) {
            const auto cells = arrayItems(row, what + ".table[]");
            if (cells.size() != 2) throw InputError(what + ".table rows are [time, value]");
            base.table.push_back({requireNumber(cells[0], what + ".table[][0]"), requireNumber(cells[1], what + ".table[][1]")});
        }
    }
    return base;
}

val motorToJs(const a::AssemblyDocument& doc, const a::AssemblyMotor& e) {
    val o = val::object();
    o.set("id", e.id);
    o.set("name", e.name);
    o.set("mate", static_cast<double>(e.mate));
    const a::DocumentMate* mate = doc.findMate(e.mate);
    const auto kind = mate ? a::motorKindOf(mate->spec) : std::nullopt;
    o.set("kind", kind ? val(std::string(a::toString(*kind))) : val::null());
    o.set("law", lawToJs(e.law));
    o.set("enabled", e.enabled);
    return o;
}

a::AssemblyMotor motorFromJs(const val& spec, a::AssemblyMotor base) {
    if (!isObject(spec)) throw InputError("spec must be an object");
    base.name = optionalString(spec, "name", base.name, "spec");
    if (present(spec["mate"])) base.mate = requireId(spec["mate"], "spec.mate");
    if (present(spec["law"])) base.law = lawFromJs(spec["law"], base.law, "spec.law");
    base.enabled = optionalBool(spec, "enabled", base.enabled, "spec");
    return base;
}

val probeToJs(const a::MotionProbe& p) {
    val o = val::object();
    o.set("id", p.id);
    o.set("name", p.name);
    o.set("path", idArray(p.path));
    o.set("point", jsVec(p.point));
    return o;
}

val motionStudyToJs(const a::MotionStudySettings& st) {
    val o = val::object();
    o.set("duration", st.duration);
    o.set("steps", st.steps);
    val probes = val::array();
    for (const a::MotionProbe& p : st.probes) probes.call<void>("push", probeToJs(p));
    o.set("probes", probes);
    return o;
}

a::MotionStudySettings motionStudyFromJs(const val& v, a::MotionStudySettings base) {
    if (!isObject(v)) throw InputError("changes must be an object");
    base.duration = optionalNumber(v, "duration", base.duration, "changes");
    base.steps = static_cast<int>(optionalNumber(v, "steps", base.steps, "changes"));
    if (present(v["probes"])) {
        base.probes.clear();
        for (const val& p : arrayItems(v["probes"], "changes.probes")) {
            a::MotionProbe probe;
            probe.id = optionalString(p, "id", "", "probe");
            probe.name = optionalString(p, "name", "", "probe");
            probe.path = pathFromJs(p["path"], "probe.path");
            probe.point = optionalVec3(p, "point", a::Vec3::Zero(), "probe");
            base.probes.push_back(std::move(probe));
        }
    }
    return base;
}

val cameraToJs(const a::AnimationCamera& c) {
    val o = val::object();
    o.set("position", jsVec(c.position));
    o.set("target", jsVec(c.target));
    o.set("up", jsVec(c.up));
    o.set("fov", c.fov);
    return o;
}

val explodeToJs(const a::AnimationExplode& e) {
    val o = val::object();
    o.set("view", e.view);
    o.set("progress", e.progress);
    return o;
}

val placementsToJs(const std::vector<std::pair<a::OccurrenceId, a::Transform>>& list) {
    val out = val::array();
    for (const auto& [id, t] : list) {
        val x = val::object();
        x.set("occurrence", static_cast<double>(id));
        x.set("placement", transformToJs(t));
        out.call<void>("push", x);
    }
    return out;
}

val visibilityToJs(const std::vector<std::pair<a::OccurrenceId, bool>>& list) {
    val out = val::array();
    for (const auto& [id, v] : list) {
        val x = val::object();
        x.set("occurrence", static_cast<double>(id));
        x.set("visible", v);
        out.call<void>("push", x);
    }
    return out;
}

val animationToJs(const a::AssemblyAnimation& an) {
    val o = val::object();
    o.set("fps", an.fps);
    val frames = val::array();
    for (const a::AnimationKeyframe& f : an.keyframes) {
        val k = val::object();
        k.set("time", f.time);
        k.set("label", f.label);
        k.set("ease", std::string(a::toString(f.ease)));
        k.set("placements", placementsToJs(f.placements));
        k.set("visibility", visibilityToJs(f.visibility));
        k.set("camera", f.camera ? cameraToJs(*f.camera) : val::null());
        k.set("explode", f.explode ? explodeToJs(*f.explode) : val::null());
        frames.call<void>("push", k);
    }
    o.set("keyframes", frames);
    return o;
}

a::AnimationCamera cameraFromJs(const val& v, const std::string& what) {
    if (!isObject(v)) throw InputError(what + " must be an object");
    a::AnimationCamera c;
    c.position = vec3(v["position"], what + ".position");
    c.target = vec3(v["target"], what + ".target");
    c.up = optionalVec3(v, "up", a::Vec3::UnitY(), what);
    c.fov = optionalNumber(v, "fov", c.fov, what);
    return c;
}

a::AssemblyAnimation animationFromJs(const val& v, a::AssemblyAnimation base) {
    if (!isObject(v)) throw InputError("spec must be an object");
    base.fps = optionalNumber(v, "fps", base.fps, "spec");
    if (present(v["keyframes"])) {
        base.keyframes.clear();
        std::size_t i = 0;
        for (const val& e : arrayItems(v["keyframes"], "spec.keyframes")) {
            const std::string what = "spec.keyframes[" + std::to_string(i++) + "]";
            a::AnimationKeyframe f;
            f.time = optionalNumber(e, "time", 0.0, what);
            f.label = optionalString(e, "label", "", what);
            if (present(e["ease"])) {
                const auto ease = a::animationEaseFromString(requireString(e["ease"], what + ".ease"));
                if (!ease) throw InputError(what + ".ease must be linear or smooth");
                f.ease = *ease;
            }
            if (present(e["placements"]))
                for (const val& p : arrayItems(e["placements"], what + ".placements"))
                    f.placements.emplace_back(requireId(p["occurrence"], what + ".placements[].occurrence"),
                                              transformFromJs(p["placement"], what + ".placements[].placement"));
            if (present(e["visibility"]))
                for (const val& p : arrayItems(e["visibility"], what + ".visibility"))
                    f.visibility.emplace_back(requireId(p["occurrence"], what + ".visibility[].occurrence"),
                                              optionalBool(p, "visible", true, what + ".visibility[]"));
            if (present(e["camera"])) f.camera = cameraFromJs(e["camera"], what + ".camera");
            if (present(e["explode"])) {
                a::AnimationExplode ex;
                ex.view = static_cast<int>(optionalNumber(e["explode"], "view", -1, what + ".explode"));
                ex.progress = optionalNumber(e["explode"], "progress", 0.0, what + ".explode");
                f.explode = ex;
            }
            base.keyframes.push_back(std::move(f));
        }
    }
    return base;
}

val animationFrameToJs(const a::AnimationFrame& f) {
    val o = val::object();
    o.set("time", f.time);
    o.set("placements", placementsToJs(f.placements));
    o.set("visibility", visibilityToJs(f.visibility));
    o.set("camera", f.camera ? cameraToJs(*f.camera) : val::null());
    o.set("explode", f.explode ? explodeToJs(*f.explode) : val::null());
    return o;
}

val asmAddMotor(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        std::string id;
        edit(s, "Add motor", [&](a::AssemblyDocument& d) { id = take(d.addMotor(motorFromJs(spec, {}))); }, false);
        return success(val(id));
    });
}

val asmEditMotor(std::uint32_t handle, val idValue, val changes) {
    return withSession(handle, [&](Session& s) {
        const std::string id = requireString(idValue, "id");
        edit(s, "Edit motor", [&](a::AssemblyDocument& d) {
            for (const a::AssemblyMotor& e : d.motors())
                if (e.id == id) return check(d.editMotor(id, motorFromJs(changes, e)));
            throw InputError("no motor '" + id + "'");
        }, false);
        return success(val(true));
    });
}

val asmRemoveMotor(std::uint32_t handle, val idValue) {
    return withSession(handle, [&](Session& s) {
        const std::string id = requireString(idValue, "id");
        edit(s, "Remove motor", [&](a::AssemblyDocument& d) { check(d.removeMotor(id)); }, false);
        return success(val(true));
    });
}

// The current value of the driven quantity of a mate: {value, kind} (degrees or millimetres).
val asmMeasureMate(std::uint32_t handle, val mateValue) {
    return withSession(handle, [&](Session& s) {
        const a::MateId id = requireId(mateValue, "mate");
        const double v = take(a::measureMate(s.active(), id));
        val out = val::object();
        out.set("value", v);
        out.set("kind", std::string(a::toString(*a::motorKindOf(s.active().findMate(id)->spec))));
        return success(out);
    });
}

// Probes and duration of the study: {duration?, steps?, probes?: [{id?, name?, path, point}]}.
val asmSetMotionStudy(std::uint32_t handle, val changes) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Motion study", [&](a::AssemblyDocument& d) { check(d.setMotionStudy(motionStudyFromJs(changes, d.motionStudy()))); }, false);
        return success(val(true));
    });
}

// The keyframe animation: {fps?, keyframes?: [{time, label?, ease?, placements?, visibility?, camera?, explode?}]}.
val asmSetAnimation(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Animation", [&](a::AssemblyDocument& d) { check(d.setAnimation(animationFromJs(spec, d.animation()))); }, false);
        return success(val(true));
    });
}

// The states of the animation at the times (an array of seconds): [{time, placements, visibility, camera, explode}].
val asmSampleAnimation(std::uint32_t handle, val times) {
    return withSession(handle, [&](Session& s) {
        val out = val::array();
        for (const val& t : arrayItems(times, "times"))
            out.call<void>("push", animationFrameToJs(a::sampleAnimation(s.active().animation(), requireNumber(t, "times[]"))));
        return success(out);
    });
}

val collisionEventToJs(const a::MotionCollisionEvent& e) {
    val o = val::object();
    o.set("a", idArray(e.pathA));
    o.set("b", idArray(e.pathB));
    o.set("nameA", e.nameA);
    o.set("nameB", e.nameB);
    o.set("start", e.start);
    o.set("end", e.end);
    o.set("atStart", e.atStart);
    o.set("open", e.open);
    return o;
}

// Runs the motion study on a copy of the document. Options: {duration?, steps?, derivatives?, derivativeStep?,
// derivativeTolerance?, maxAngleStep?, maxLinearStep?, collisions?, deflection?, clearance?, recordPoses?}.
// The result has the typed arrays of n samples (see docs/assembly/MOTION.md): times[n], motorValues[n*M],
// probePositions/probeVelocities/probeAccelerations[n*P*3], derivativesOk[n*P], residual[n], dof[n],
// poses[n*parts*7] (x, y, z, qx, qy, qz, qw), and parts, motors, probes, collisions, completed, failedAt, failure.
val asmRunMotion(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::MotionOptions o;
        if (present(options)) {
            o.duration = optionalNumber(options, "duration", o.duration, "options");
            o.steps = static_cast<int>(optionalNumber(options, "steps", o.steps, "options"));
            o.derivatives = optionalBool(options, "derivatives", o.derivatives, "options");
            o.derivativeStep = optionalNumber(options, "derivativeStep", o.derivativeStep, "options");
            o.derivativeTolerance = optionalNumber(options, "derivativeTolerance", o.derivativeTolerance, "options");
            o.maxAngleStep = optionalNumber(options, "maxAngleStep", o.maxAngleStep, "options");
            o.maxLinearStep = optionalNumber(options, "maxLinearStep", o.maxLinearStep, "options");
            o.collisions = optionalBool(options, "collisions", o.collisions, "options");
            o.collision.deflection = optionalNumber(options, "deflection", o.collision.deflection, "options");
            o.collision.clearance = optionalNumber(options, "clearance", o.collision.clearance, "options");
            o.recordPoses = optionalBool(options, "recordPoses", o.recordPoses, "options");
        }
        const a::MotionResult r = take(a::runMotion(s.active(), o));
        const std::size_t n = r.samples.size(), M = r.motors.size(), P = r.probes.size(), Q = r.parts.size();
        std::vector<double> times(n), motorValues(n * M), pos(n * P * 3), vel(n * P * 3), acc(n * P * 3), ok(n * P), residual(n), dof(n);
        std::vector<double> poses(o.recordPoses ? n * Q * 7 : 0);
        for (std::size_t i = 0; i < n; ++i) {
            const a::MotionSample& sm = r.samples[i];
            times[i] = sm.time;
            residual[i] = sm.residual;
            dof[i] = sm.dof;
            for (std::size_t j = 0; j < M; ++j) motorValues[i * M + j] = sm.motorValues[j];
            for (std::size_t j = 0; j < P; ++j) {
                for (int c = 0; c < 3; ++c) {
                    pos[(i * P + j) * 3 + c] = sm.probes[j].position[c];
                    vel[(i * P + j) * 3 + c] = sm.probes[j].velocity[c];
                    acc[(i * P + j) * 3 + c] = sm.probes[j].acceleration[c];
                }
                ok[i * P + j] = sm.probes[j].derivativesOk ? 1.0 : 0.0;
            }
            if (o.recordPoses)
                for (std::size_t j = 0; j < Q && j < sm.poses.size(); ++j) {
                    const a::Transform& t = sm.poses[j];
                    double* p = &poses[(i * Q + j) * 7];
                    p[0] = t.position.x(); p[1] = t.position.y(); p[2] = t.position.z();
                    p[3] = t.rotation.x(); p[4] = t.rotation.y(); p[5] = t.rotation.z(); p[6] = t.rotation.w();
                }
        }
        val out = val::object();
        out.set("duration", r.duration);
        out.set("steps", r.steps);
        out.set("completed", r.completed);
        out.set("failedAt", r.failedAt);
        out.set("failure", r.failure);
        out.set("solves", static_cast<double>(r.solves));
        val parts = val::array();
        for (const a::OccurrencePath& p : r.parts) parts.call<void>("push", idArray(p));
        out.set("parts", parts);
        auto strings = [](const std::vector<std::string>& list) {
            val v = val::array();
            for (const std::string& x : list) v.call<void>("push", x);
            return v;
        };
        out.set("motors", strings(r.motors));
        out.set("probes", strings(r.probes));
        out.set("times", typedArray("Float64Array", times));
        out.set("motorValues", typedArray("Float64Array", motorValues));
        out.set("probePositions", typedArray("Float64Array", pos));
        out.set("probeVelocities", typedArray("Float64Array", vel));
        out.set("probeAccelerations", typedArray("Float64Array", acc));
        out.set("derivativesOk", typedArray("Float64Array", ok));
        out.set("residual", typedArray("Float64Array", residual));
        out.set("dof", typedArray("Float64Array", dof));
        out.set("poses", typedArray("Float64Array", poses));
        val events = val::array();
        for (const a::MotionCollisionEvent& e : r.collisions) events.call<void>("push", collisionEventToJs(e));
        out.set("collisions", events);
        return success(out);
    });
}

val sketchDataToJs(const m::SketchData& d) {
    val out = val::object();
    val points = val::array();
    for (const m::SketchPointDef& p : d.points) {
        val x = val::object();
        x.set("x", p.x);
        x.set("y", p.y);
        x.set("fixed", p.fixed);
        points.call<void>("push", x);
    }
    out.set("points", points);
    val geometry = val::array();
    for (const m::SketchGeometryDef& g : d.geometry) {
        val x = val::object();
        x.set("type", std::string(m::toString(g.type)));
        x.set("construction", g.construction);
        val poles = val::array();
        for (int pole : g.poles) poles.call<void>("push", pole);
        x.set("poles", poles);
        val tangents = val::array();
        for (const m::SketchTangentDef& t : g.tangents) {
            val y = val::object();
            y.set("index", t.index);
            y.set("angle", t.angle);
            y.set("weight", t.weight);
            tangents.call<void>("push", y);
        }
        x.set("tangents", tangents);
        geometry.call<void>("push", x);
    }
    out.set("geometry", geometry);
    out.set("constraints", val::array());
    out.set("regions", val::array());
    return out;
}

// A trajectory as a curve for a sketch: spec {points: [[x, y, z]...] or a flat array, times?, origin?, xAxis?,
// normal?, tolerance?}. Returns {origin, xAxis, yAxis, normal, points: [[x, y]], times, closed, length,
// planeDeviation, sketch}; `sketch` is the `sketch` of a Sketch feature of a part document (interpolated splines
// through fixed points). The session is not needed: the trace is data.
val asmTraceSketch(val spec) {
    return guarded([&] {
        if (!isObject(spec)) throw InputError("spec must be an object");
        std::vector<a::Vec3> points;
        const val raw = spec["points"];
        const auto items = arrayItems(raw, "spec.points");
        if (!items.empty() && isArray(items[0]) ) {
            for (const val& p : items) points.push_back(vec3(p, "spec.points[]"));
        } else {
            if (items.size() % 3 != 0) throw InputError("spec.points must be [[x, y, z], ...] or a flat array of triples");
            for (std::size_t i = 0; i + 2 < items.size(); i += 3)
                points.emplace_back(requireNumber(items[i], "spec.points[]"), requireNumber(items[i + 1], "spec.points[]"),
                                    requireNumber(items[i + 2], "spec.points[]"));
        }
        std::vector<double> times;
        if (present(spec["times"]))
            for (const val& t : arrayItems(spec["times"], "spec.times")) times.push_back(requireNumber(t, "spec.times[]"));
        const a::MotionTrace trace = a::traceFromPoints(std::move(times), std::move(points));
        const a::Vec3 origin = optionalVec3(spec, "origin", a::Vec3::Zero(), "spec");
        const a::Vec3 xAxis = optionalVec3(spec, "xAxis", a::Vec3::UnitX(), "spec");
        const a::Vec3 normal = optionalVec3(spec, "normal", a::Vec3::UnitZ(), "spec");
        const a::TraceSketch sk = take(a::traceToSketch(trace, origin, xAxis, normal, optionalNumber(spec, "tolerance", 0.0, "spec")));
        val out = val::object();
        out.set("origin", jsVec(sk.origin));
        out.set("xAxis", jsVec(sk.xAxis));
        out.set("yAxis", jsVec(sk.yAxis));
        out.set("normal", jsVec(sk.normal));
        val pts = val::array();
        for (const auto& q : sk.points) {
            val row = val::array();
            row.call<void>("push", q[0]);
            row.call<void>("push", q[1]);
            pts.call<void>("push", row);
        }
        out.set("points", pts);
        val ts = val::array();
        for (double t : sk.times) ts.call<void>("push", t);
        out.set("times", ts);
        out.set("closed", sk.closed);
        out.set("length", trace.length);
        out.set("planeDeviation", sk.planeDeviation);
        out.set("sketch", sketchDataToJs(a::traceSketchData(sk)));
        return success(out);
    });
}

val asmState(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) { return success(stateToJs(s)); });
}

// The assembly as it would be after leaving every subassembly being edited in place (the session
// itself is not changed): saving and the list of files to save work without leaving them.
a::AssemblyDocument rootWithEdits(const Session& s) {
    a::AssemblyDocument edited = s.history.document();
    for (std::size_t i = s.levels.size(); i-- > 0;) {
        a::AssemblyDocument parent = s.levels[i].parent.document();
        take(parent.commitSubassembly(s.levels[i].definition, edited, memoryLoadOptions()));
        edited = std::move(parent);
    }
    return edited;
}

val asmSave(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::SaveOptions o;
        if (present(options)) {
            o.embedGeometry = optionalBool(options, "embedGeometry", true, "options");
            o.indent = present(options["indent"]) ? requireInt(options["indent"], "options.indent") : 1;
            o.geometryCache = optionalBool(options, "geometryCache", false, "options");
        }
        // The text is the committed document; the part being edited in context is written by asmContextClose.
        return success(val(take(rootWithEdits(s).toJson(o))));
    });
}

val asmExportStep(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        k::AssemblyWriteOptions o;
        if (present(options)) {
            const std::string schema = optionalString(options, "schema", "AP214", "options");
            if (schema == "AP242") o.schema = k::StepSchema::AP242;
            else if (schema != "AP214") throw InputError("options.schema must be AP214 or AP242");
            // {displayState, stateLayers, omitHidden}: the appearance of a display state (D3).
            const val state = options["displayState"];
            if (present(state)) {
                a::DisplayExportOptions d;
                d.state = requireString(state, "options.displayState");
                d.stateLayers = optionalBool(options, "stateLayers", false, "options");
                d.omitHidden = optionalBool(options, "omitHidden", true, "options");
                return success(val(take(s.history.document().exportStepDisplay(d, o))));
            }
        }
        return success(val(take(s.history.document().exportStep(o))));
    });
}

// ---------------------------------------------------------------- exchange of level 2 (D3)

namespace pj = a::project;

// [{path, data: string | Uint8Array}] of JS.
std::vector<pj::ProjectFile> projectFilesFromJs(const val& list) {
    if (!list.isArray()) throw InputError("the files must form an array of entries with a path and data");
    std::vector<pj::ProjectFile> files;
    const auto n = list["length"].as<std::size_t>();
    for (std::size_t i = 0; i < n; ++i) {
        const val f = list[i];
        if (!isObject(f)) throw InputError("the files must form an array of entries with a path and data");
        files.push_back({requireString(f["path"], "file.path"),
                         withOptions([&] { return ex::bytesFromJs(f["data"], "file.data"); })});
    }
    return files;
}

// Text files come back as strings, everything else as bytes.
val projectDataToJs(const std::string& path, const std::string& data) {
    for (const char* ext : {".json", ".step", ".stp", ".iges", ".igs"}) {
        const std::size_t n = std::strlen(ext);
        if (path.size() >= n && path.compare(path.size() - n, n, ext) == 0) return val(data);
    }
    return ex::bytesToJs(data);
}

val projectFilesToJs(const std::vector<pj::ProjectFile>& files) {
    val list = val::array();
    for (const pj::ProjectFile& f : files) {
        val x = val::object();
        x.set("path", f.path);
        x.set("data", projectDataToJs(f.path, f.data));
        list.call<void>("push", x);
    }
    return list;
}

val projectChangeToJs(const pj::Change& change) {
    val out = val::object();
    out.set("files", projectFilesToJs(change.files));
    val changed = val::array();
    for (const std::string& c : change.changed) changed.call<void>("push", c);
    out.set("changed", changed);
    return out;
}

// {files: [{path, kind}], references: [...]}
val asmProjectInspect(val list) {
    return guarded([&] {
        const std::vector<pj::ProjectFile> files = projectFilesFromJs(list);
        const std::vector<pj::Reference> refs = take(pj::references(files));
        val kinds = val::array();
        for (const pj::ProjectFile& f : files) {
            val x = val::object();
            x.set("path", f.path);
            x.set("kind", std::string(pj::toString(pj::fileKind(f))));
            kinds.call<void>("push", x);
        }
        val references = val::array();
        for (const pj::Reference& r : refs) {
            val x = val::object();
            x.set("from", r.from);
            x.set("kind", r.kind);
            x.set("reference", r.reference);
            x.set("target", r.target);
            x.set("name", r.name);
            x.set("definition", static_cast<double>(r.definition));
            x.set("missing", r.missing);
            references.call<void>("push", x);
        }
        val out = val::object();
        out.set("files", kinds);
        out.set("references", references);
        return success(out);
    });
}

val asmProjectRename(val list, std::string from, std::string to) {
    return guarded([&] {
        return success(projectChangeToJs(take(pj::renameFiles(projectFilesFromJs(list), {{from, to}}))));
    });
}

val asmProjectRetarget(val list, std::string oldTarget, std::string newTarget) {
    return guarded([&] {
        return success(projectChangeToJs(take(pj::retarget(projectFilesFromJs(list), oldTarget, newTarget))));
    });
}

// [{assembly, definition, file}] of JS.
std::vector<pj::Binding> bindingsFromJs(const val& bindings) {
    std::vector<pj::Binding> bound;
    const auto n = bindings["length"].as<std::size_t>();
    for (std::size_t i = 0; i < n; ++i) {
        const val b = bindings[i];
        bound.push_back({requireString(b["assembly"], "binding.assembly"),
                         static_cast<std::uint32_t>(requireId(b["definition"], "binding.definition")),
                         requireString(b["file"], "binding.file")});
    }
    return bound;
}

val asmProjectBind(val list, val bindings) {
    return guarded([&] {
        return success(projectChangeToJs(take(pj::bindSources(projectFilesFromJs(list), bindingsFromJs(bindings)))));
    });
}

// options: {prefix, suffix, drawings, allowMissing, bindings: [{assembly, definition, file}]} → Uint8Array.
val asmProjectPack(val list, std::string root, val options) {
    return guarded([&] {
        std::vector<pj::ProjectFile> files = projectFilesFromJs(list);
        pj::PackOptions o;
        if (present(options)) {
            o.prefix = optionalString(options, "prefix", "", "options");
            o.suffix = optionalString(options, "suffix", "", "options");
            o.drawings = optionalBool(options, "drawings", true, "options");
            o.allowMissing = optionalBool(options, "allowMissing", false, "options");
            const val bindings = options["bindings"];
            if (present(bindings)) files = take(pj::bindSources(files, bindingsFromJs(bindings))).files;
        }
        return success(ex::bytesToJs(take(pj::pack(files, root, o))));
    });
}

val asmProjectUnpack(val bytes) {
    return guarded([&] {
        const pj::Package package = take(pj::unpack(withOptions([&] { return ex::bytesFromJs(bytes, "archive"); })));
        val out = val::object();
        out.set("root", package.root);
        out.set("files", projectFilesToJs(package.files));
        return success(out);
    });
}

// STEP file set: {stem, schema, pmi} → {files: [{name, data}] (the main file first), warnings: [text]};
// `pmi` writes the saved measurements of the parts as AP242 dimensions (nominal values).
val asmExportStepSet(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        k::AssemblyWriteOptions o;
        o.schema = k::StepSchema::AP242;
        std::string stem = "assembly";
        bool pmi = false;
        if (present(options)) {
            stem = optionalString(options, "stem", stem, "options");
            const std::string schema = optionalString(options, "schema", "AP242", "options");
            if (schema == "AP214") o.schema = k::StepSchema::AP214;
            else if (schema != "AP242") throw InputError("options.schema must be AP214 or AP242");
            pmi = optionalBool(options, "pmi", false, "options");
        }
        std::vector<std::string> warnings;
        val list = val::array();
        for (const k::StepFile& f : take(s.history.document().exportStepSet(stem, o, pmi, &warnings))) {
            val x = val::object();
            x.set("name", f.name);
            x.set("data", f.data);
            list.call<void>("push", x);
        }
        val out = val::object();
        out.set("files", list);
        val notes = val::array();
        for (const std::string& w : warnings) notes.call<void>("push", w);
        out.set("warnings", notes);
        return success(out);
    });
}

// Files [{path, data}] of a STEP set and the main file; `options.pmi` (default true) reads the dimensions.
val asmImportStepSet(val list, std::string mainName, val options) {
    return guarded([&] {
        std::vector<k::StepFile> files;
        for (const pj::ProjectFile& f : projectFilesFromJs(list)) files.push_back({f.path, f.data});
        const bool pmi = present(options) ? optionalBool(options, "pmi", true, "options") : true;
        return success(val(addSession(take(a::AssemblyDocument::importStepSet(files, mainName, pmi)))));
    });
}

// Moves the new top-level occurrence `occ` (inserted at the origin) next to the rest of the
// assembly along +X with a 20 mm gap, bottoms level and Y centres aligned (world bounding boxes).
void placeBeside(a::AssemblyDocument& d, a::OccurrenceId occ) {
    const auto placed = take(d.placedParts());
    bool haveScene = false, havePart = false;
    k::BoundingBox scene{}, part{};
    auto grow = [](k::BoundingBox& box, bool& have, const k::BoundingBox& b) {
        if (!have) {
            box = b;
            have = true;
            return;
        }
        for (int c = 0; c < 3; ++c) {
            box.min[c] = std::min(box.min[c], b.min[c]);
            box.max[c] = std::max(box.max[c], b.max[c]);
        }
    };
    for (const a::PlacedOccurrence& p : placed) {
        if (p.shape.IsNull()) continue;
        auto b = k::Shape(p.shape).boundingBox();
        if (!b) continue;
        if (p.path.front() == occ) grow(part, havePart, b.value());
        else grow(scene, haveScene, b.value());
    }
    if (!haveScene || !havePart) return;
    const a::Occurrence* o = d.findOccurrence(occ);
    a::Transform t = o->placement;
    t.position += a::Vec3(scene.max[0] + 20.0 - part.min[0], (scene.min[1] + scene.max[1]) / 2 - (part.min[1] + part.max[1]) / 2,
                          scene.min[2] - part.min[2]);
    check(d.setPlacement(occ, t));
}

// Part data from {format: 'part-json' | 'step' | 'iges', data}: text, or for STEP and IGES also
// a Uint8Array, read without a copy of the file in linear memory (as asmImportStep/asmImportIges).
// A STEP/IGES shape goes through a::canonicalPartShape (docs/assembly/ASSEMBLY_DOCUMENT.md,
// section 10, «Встроенный BRep»).
a::PartData partFromJs(const val& v) {
    const std::string format = optionalString(v, "format", "part-json", "part");
    const val raw = v["data"];
    const bool bytes = format != "part-json" && ex::isUint8Array(raw);
    const std::string data = bytes ? std::string() : requireString(raw, "part.data");
    if (format == "part-json") {
        m::PartDocument part = take(m::PartDocument::fromJson(data, registry()));
        a::PartData out = take(a::partDataFromDocument(part));
        out.document = std::make_shared<const std::string>(data);  // the mirror component builds a derived part from it
        return out;
    }
    if (format == "step") {
        k::Shape shape = take(bytes ? k::readStep(bendcore::wasm::JsByteSource(raw)) : k::readStep(data));
        return a::PartData{take(a::canonicalPartShape(shape.occt())), nullptr};
    }
    if (format == "iges") {
        // All placed parts of the file as one part (as readStep does for STEP).
        const auto placed =
            take(k::flattenAssembly(take(bytes ? ex::readIgesFromJs(raw) : k::readIgesAssembly(data))));
        BRep_Builder builder;
        TopoDS_Compound all;
        builder.MakeCompound(all);
        for (const k::PlacedPart& p : placed) builder.Add(all, p.shape.occt());
        // The shape as the assembly file stores it (canonicalPartShape): the insertion, its replay
        // after a worker crash and the loaded file give one document text.
        return a::PartData{take(a::canonicalPartShape(placed.size() == 1 ? placed.front().shape.occt() : all)), nullptr};
    }
    throw InputError("part.format must be 'part-json', 'step' or 'iges'");
}

val referenceMatesToJs(const a::ReferenceMateReport& r);

// {name, format, data, placement, properties, fixed, parent} -> {definition, occurrence}
val asmInsertPart(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("part must be an object");
        std::string name = optionalString(spec, "name", "Part", "part");
        // A part document with a configuration table becomes a registered source (spec.source,
        // default "<name>.part.json"), so that components can switch configurations.
        std::string source;
        std::string configuration = optionalString(spec, "configuration", "", "part");
        if (optionalString(spec, "format", "part-json", "part") == "part-json") {
            const std::string text = requireString(spec["data"], "part.data");
            auto probe = m::PartDocument::fromJson(text, registry());
            if (!probe) throw KernelFailure(probe.error());
            // The component is named after the part document (its name, else its designation;
            // docs/modeling/PART_DOCUMENT.md, "Свойства документа"), else after the file.
            const m::ConfigurationProperties own = probe.value().effectiveProperties();
            if (!own.name.empty()) name = own.name;
            else if (!own.designation.empty()) name = own.designation;
            if (!probe.value().configurationTable().rows.empty() || present(spec["source"])) {
                source = optionalString(spec, "source", name + ".part.json", "part");
                if (source.find('#') != std::string::npos) throw InputError("part.source must not contain '#'");
                registerPartSource(source, text);
            }
        }
        if (!configuration.empty() && source.empty()) {
            throw InputError("part.configuration needs a part document with a configuration table");
        }
        a::PartData data = source.empty() ? partFromJs(spec) : a::PartData{};
        const a::Transform placement = transformFromJs(spec["placement"], "part.placement");
        const bool fixed = optionalBool(spec, "fixed", false, "part");
        const bool beside = optionalBool(spec, "beside", false, "part");
        std::optional<a::DefinitionId> parent;
        if (present(spec["parent"])) parent = requireId(spec["parent"], "part.parent");
        if (beside && parent) throw InputError("part.beside applies to top-level components only");
        // matchReferences: mate the new component to the same-named mate references of the assembly.
        const bool mateReferences = optionalBool(spec, "matchReferences", false, "part");
        if (mateReferences && (parent || fixed)) throw InputError("part.matchReferences applies to a free top-level component");
        a::ReferenceMateReport referenceReport;
        a::DefinitionId def = 0;
        a::OccurrenceId occ = 0;
        edit(s, "Insert " + name, [&](a::AssemblyDocument& d) {
            if (source.empty()) {
                def = take(d.addPart(name, data, propertiesFromJs(spec["properties"], {})));
            } else {
                const std::string full = a::configurationSource(source, configuration);
                std::optional<a::DefinitionId> existing;
                for (const a::Definition& x : d.definitions())
                    if (x.kind == a::DefinitionKind::Part && x.source == full && !x.external) existing = x.id;
                def = existing ? *existing
                               : take(d.addPartFromSource(name, full, memoryPartResolver(),
                                                          propertiesFromJs(spec["properties"], {})));
            }
            occ = take(d.addOccurrence(def, placement, name, parent));
            if (beside) placeBeside(d, occ);
            if (fixed) check(d.setFixed(occ, true));
            if (mateReferences) referenceReport = take(d.mateByReferences(occ));
        });
        val out = val::object();
        out.set("definition", static_cast<double>(def));
        out.set("occurrence", static_cast<double>(occ));
        if (mateReferences) out.set("referenceMates", referenceMatesToJs(referenceReport));
        return success(out);
    });
}

// Another occurrence of an existing definition: {definition, placement, name, parent, fixed}.
val asmInsertOccurrence(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("occurrence must be an object");
        const a::DefinitionId def = requireId(spec["definition"], "occurrence.definition");
        const a::Transform placement = transformFromJs(spec["placement"], "occurrence.placement");
        const std::string name = optionalString(spec, "name", "", "occurrence");
        std::optional<a::DefinitionId> parent;
        if (present(spec["parent"])) parent = requireId(spec["parent"], "occurrence.parent");
        const bool fixed = optionalBool(spec, "fixed", false, "occurrence");
        const bool beside = optionalBool(spec, "beside", false, "occurrence");
        if (beside && parent) throw InputError("occurrence.beside applies to top-level components only");
        const bool mateReferences = optionalBool(spec, "matchReferences", false, "occurrence");
        if (mateReferences && (parent || fixed)) throw InputError("occurrence.matchReferences applies to a free top-level component");
        a::ReferenceMateReport referenceReport;
        a::OccurrenceId occ = 0;
        edit(s, "Insert component", [&](a::AssemblyDocument& d) {
            occ = take(d.addOccurrence(def, placement, name, parent));
            if (beside) placeBeside(d, occ);
            if (fixed) check(d.setFixed(occ, true));
            if (mateReferences) referenceReport = take(d.mateByReferences(occ));
        });
        if (mateReferences) {
            val out = val::object();
            out.set("occurrence", static_cast<double>(occ));
            out.set("referenceMates", referenceMatesToJs(referenceReport));
            return success(out);
        }
        return success(val(static_cast<double>(occ)));
    });
}

// External subassembly from a registered source: {source, name, placement, fixed}.
val asmInsertSubassembly(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("subassembly must be an object");
        const std::string source = requireString(spec["source"], "subassembly.source");
        const std::string name = optionalString(spec, "name", "", "subassembly");
        const a::Transform placement = transformFromJs(spec["placement"], "subassembly.placement");
        const bool fixed = optionalBool(spec, "fixed", false, "subassembly");
        const bool beside = optionalBool(spec, "beside", false, "subassembly");
        a::DefinitionId def = 0;
        a::OccurrenceId occ = 0;
        edit(s, "Insert subassembly " + source, [&](a::AssemblyDocument& d) {
            def = take(d.addSubassemblyFromSource(name, source, memoryLoadOptions()));
            occ = take(d.addOccurrence(def, placement, name.empty() ? d.definitionInfo(def).name : name));
            if (beside) placeBeside(d, occ);
            if (fixed) check(d.setFixed(occ, true));
        });
        val out = val::object();
        out.set("definition", static_cast<double>(def));
        out.set("occurrence", static_cast<double>(occ));
        return success(out);
    });
}

// Opens a subassembly of the document for editing in place: its document becomes the one the session
// edits (state, mates, insertion, patterns, undo work on it). {definition}.
val asmEditSubassembly(std::uint32_t handle, std::uint32_t definition) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        const a::AssemblyDocument& doc = s.history.document();
        if (!doc.hasDefinition(definition) || doc.definitionInfo(definition).kind != a::DefinitionKind::Assembly)
            throw InputError("definition " + std::to_string(definition) + " is not a subassembly");
        a::AssemblyDocument sub = take(doc.subassemblyDocument(definition, memoryLoadOptions()));
        // The name is read before the parent document is moved away (doc refers into it).
        std::string levelName = doc.definitionInfo(definition).name;
        SavedLevel level{std::move(s.history), definition, std::move(levelName)};
        s.history = a::AssemblyHistory(std::move(sub), Session::historyOptions());
        s.levels.push_back(std::move(level));
        return success(stateToJs(s));
    });
}

// Leaves the subassembly being edited: commit true writes it into the definition (one history step of
// the document it was opened from, nothing when it was not edited), false discards it.
val asmFinishSubassembly(std::uint32_t handle, bool commit) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        if (s.levels.empty()) throw InputError("no subassembly is being edited");
        SavedLevel level = std::move(s.levels.back());
        s.levels.pop_back();
        a::AssemblyHistory sub = std::move(s.history);
        s.history = std::move(level.parent);
        if (commit && sub.undoDepth() > 0) {
            auto r = s.history.commitSubassembly(level.definition, sub.document(), memoryLoadOptions());
            if (!r) {
                // Back into the subassembly: the edit is not lost.
                level.parent = std::move(s.history);
                s.history = std::move(sub);
                s.levels.push_back(std::move(level));
                throw KernelFailure(r.error());
            }
        }
        return success(stateToJs(s));
    });
}

// Files with edits made in place that are not saved yet: [{source, text}] (the nested ones are
// included). Saving the assembly does not write them: the host saves each file and calls
// asmSourceSaved.
val asmPendingSources(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument root = rootWithEdits(s);
        val list = val::array();
        for (const auto& [source, text] : root.pendingSources()) {
            val x = val::object();
            x.set("source", source);
            x.set("text", *text);
            list.call<void>("push", x);
        }
        return success(list);
    });
}

// The file of an external subassembly is saved with `text`: it is the registered text now, the edit made
// in place is no longer pending and later changes of the registered text are changes of the file.
val asmSourceSaved(std::uint32_t handle, std::string source, std::string text) {
    return withSession(handle, [&](Session& s) {
        if (source.empty() || source.find('#') != std::string::npos) throw InputError("source name must be non-empty, without '#'");
        sources()[source] = text;
        assemblyConfigurations().erase(source);
        s.history.sourceSaved(source, text);
        for (SavedLevel& l : s.levels) l.parent.sourceSaved(source, text);
        // A part document saved after an edit in context is the registered text of the part from now on.
        if (partSources().count(source)) registerPartSource(source, text);
        return success(val(true));
    });
}

// External subassemblies changed in the registered files (another open instance saved them) or with
// unsaved edits: [{definition, name, source, state, message}].
val asmExternalChanges(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) { return success(externalChangesToJs(s.history.document())); });
}

// Reads the registered file of an external subassembly again; the edit made in place is discarded.
// {removed: occurrences that are gone from the file, broken: mates broken by it}.
val asmReloadSubassembly(std::uint32_t handle, std::uint32_t definition) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        a::SubassemblyCommitReport report = take(s.history.reloadSubassembly(definition, memoryLoadOptions()));
        val out = val::object();
        out.set("removed", idArray(report.removed));
        val broken = val::array();
        for (const auto& [mate, reason] : report.replace.broken) {
            val b = val::object();
            b.set("mate", static_cast<double>(mate));
            b.set("reason", reason);
            broken.call<void>("push", b);
        }
        out.set("broken", broken);
        return success(out);
    });
}

val replaceReportToJs(const a::ReplaceReport& r) {
    val out = val::object();
    out.set("kept", idArray(r.kept));
    out.set("remapped", idArray(r.remapped));
    val broken = val::array();
    for (const auto& [mate, reason] : r.broken) {
        val b = val::object();
        b.set("mate", static_cast<double>(mate));
        b.set("reason", reason);
        broken.call<void>("push", b);
    }
    out.set("broken", broken);
    return out;
}

// Reads the registered file of a part again (changed outside, see asmExternalChanges): geometry, mates and the
// hash of the text; one undo step. {kept, remapped, broken}.
val asmReloadPart(std::uint32_t handle, std::uint32_t definition) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        return success(replaceReportToJs(take(s.history.reloadPart(definition, memoryLoadOptions()))));
    });
}

val asmRemoveOccurrence(std::uint32_t handle, std::uint32_t id) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove component", [&](a::AssemblyDocument& d) { check(d.removeOccurrence(id)); });
        return success(val(true));
    });
}

// {fixed?, suppressed?, name?, designation?, placement?, color? (null clears), flexible?, configuration?}
val asmSetOccurrence(std::uint32_t handle, std::uint32_t id, val changes) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(changes)) throw InputError("changes must be an object");
        std::string label = "Edit component";
        if (present(changes["fixed"])) label = optionalBool(changes, "fixed", false, "changes") ? "Fix component" : "Float component";
        if (present(changes["suppressed"]))
            label = optionalBool(changes, "suppressed", false, "changes") ? "Suppress component" : "Unsuppress component";
        if (present(changes["placement"])) label = "Move component";
        if (present(changes["configuration"])) label = "Component configuration";
        if (present(changes["flexible"]))
            label = optionalBool(changes, "flexible", false, "changes") ? "Flexible subassembly" : "Rigid subassembly";
        edit(s, label, [&](a::AssemblyDocument& d) {
            if (present(changes["flexible"]))
                check(d.setOccurrenceFlexible(id, optionalBool(changes, "flexible", false, "changes")));
            if (present(changes["fixed"])) check(d.setFixed(id, optionalBool(changes, "fixed", false, "changes")));
            if (present(changes["suppressed"]))
                check(d.setOccurrenceSuppressed(id, optionalBool(changes, "suppressed", false, "changes")));
            if (present(changes["name"])) check(d.setOccurrenceName(id, requireString(changes["name"], "changes.name")));
            if (present(changes["designation"]))
                check(d.setOccurrenceDesignation(id, requireString(changes["designation"], "changes.designation")));
            if (present(changes["placement"]))
                check(d.setPlacement(id, transformFromJs(changes["placement"], "changes.placement")));
            if (present(changes["configuration"])) {
                take(d.setOccurrenceConfiguration(id, requireString(changes["configuration"], "changes.configuration"),
                                                  memoryLoadOptions()));
            }
            if (changes["color"].isNull()) check(d.setOccurrenceColor(id, std::nullopt));
            else if (present(changes["color"])) check(d.setOccurrenceColor(id, colorFromJs(changes["color"], "changes.color")));
        });
        return success(val(true));
    });
}

// A part of a flexible subassembly (path [occurrence, ...part]) or a top-level occurrence:
// {placement?, fixed?}. The placement of a flexible part is kept in the occurrence, not in the definition.
val asmSetComponent(std::uint32_t handle, val path, val changes) {
    return withSession(handle, [&](Session& s) {
        const a::OccurrencePath p = pathFromJs(path, "path");
        if (!isObject(changes)) throw InputError("changes must be an object");
        std::string label = "Edit component";
        if (present(changes["fixed"])) label = optionalBool(changes, "fixed", false, "changes") ? "Fix component" : "Float component";
        if (present(changes["placement"])) label = "Move component";
        edit(s, label, [&](a::AssemblyDocument& d) {
            if (present(changes["fixed"])) check(d.setComponentFixed(p, optionalBool(changes, "fixed", false, "changes")));
            if (present(changes["placement"])) check(d.setComponentPlacement(p, transformFromJs(changes["placement"], "changes.placement")));
        });
        return success(val(true));
    });
}

val asmSetProperties(std::uint32_t handle, std::uint32_t definition, val properties) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Properties", [&](a::AssemblyDocument& d) {
            if (!d.hasDefinition(definition)) throw InputError("unknown definition " + std::to_string(definition));
            check(d.setProperties(definition, propertiesFromJs(properties, d.definition(definition).properties)));
        }, false);
        return success(val(true));
    });
}

val asmAddMate(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        a::MateSpec m = mateFromJs(spec, &s.history.document());
        a::MateId id = 0;
        // definition: the subassembly the mate is written into (paths are relative to it).
        std::optional<a::DefinitionId> container;
        if (present(spec["definition"])) container = requireId(spec["definition"], "mate.definition");
        edit(s, "Add " + mateTypeName(m.type) + " mate", [&](a::AssemblyDocument& d) { id = take(d.addMate(m, container)); });
        return success(val(static_cast<double>(id)));
    });
}

val asmEditMate(std::uint32_t handle, std::uint32_t id, val spec) {
    return withSession(handle, [&](Session& s) {
        a::MateSpec m = mateFromJs(spec, &s.history.document());
        edit(s, "Edit mate", [&](a::AssemblyDocument& d) { check(d.editMate(id, m)); });
        return success(val(true));
    });
}

val asmRemoveMate(std::uint32_t handle, std::uint32_t id) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove mate", [&](a::AssemblyDocument& d) { check(d.removeMate(id)); });
        return success(val(true));
    });
}

val asmSetMateSuppressed(std::uint32_t handle, std::uint32_t id, bool suppressed) {
    return withSession(handle, [&](Session& s) {
        edit(s, suppressed ? "Suppress mate" : "Unsuppress mate",
             [&](a::AssemblyDocument& d) { check(d.setMateSuppressed(id, suppressed)); });
        return success(val(true));
    });
}

// ---- automatic mates, mate references, folders (docs/assembly/ASSEMBLY_DOCUMENT.md, section 18)

val referenceMatesToJs(const a::ReferenceMateReport& r) {
    val out = val::object();
    out.set("mates", idArray(r.mates));
    val skipped = val::array();
    for (const auto& [name, reason] : r.skipped) {
        val y = val::object();
        y.set("name", name);
        y.set("reason", reason);
        skipped.call<void>("push", y);
    }
    out.set("skipped", skipped);
    out.set("totalDof", r.totalDof);
    return out;
}

val mateSpecToJs(const a::MateSpec& spec) {
    a::DocumentMate tmp;
    tmp.spec = spec;
    return mateToJs(tmp, a::DocumentSolveReport{}, 0);
}

// {a, b}: the element of the moving component and the element under the cursor -> {kind,
// classA, classB, radiusA, radiusB, mates: [mate]}; nothing changes.
val asmSuggestMates(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::AssemblyDocument& doc = s.history.document();
        const a::MateSuggestion sug = take(doc.suggestMates(refFromJs(spec["a"], "spec.a", true, &doc),
                                                            refFromJs(spec["b"], "spec.b", true, &doc)));
        val out = val::object();
        out.set("kind", sug.kind);
        out.set("classA", std::string(a::toString(sug.classA)));
        out.set("classB", std::string(a::toString(sug.classB)));
        out.set("radiusA", sug.radiusA);
        out.set("radiusB", sug.radiusB);
        val mates = val::array();
        for (const a::MateSpec& m : sug.mates) mates.call<void>("push", mateSpecToJs(m));
        out.set("mates", mates);
        return success(out);
    });
}

std::vector<a::MateSpec> matesFromJs(const val& v, const a::AssemblyDocument& doc, const std::string& what) {
    std::vector<a::MateSpec> specs;
    for (const val& m : arrayItems(v, what)) specs.push_back(mateFromJs(m, &doc));
    if (specs.empty()) throw InputError(what + " is empty");
    return specs;
}

// {occurrence, mates: [mate]} -> {placement, success, residual, dof}: the component alone moves to the
// position that satisfies the mates; the document is not changed (the preview of the auto mate).
val asmPreviewMates(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::AssemblyDocument& doc = s.history.document();
        const a::MatePreview p = take(doc.previewMates(requireId(spec["occurrence"], "spec.occurrence"),
                                                       matesFromJs(spec["mates"], doc, "spec.mates")));
        val out = val::object();
        out.set("placement", transformToJs(p.placement));
        out.set("success", p.success);
        out.set("residual", p.residualNorm);
        out.set("dof", p.totalDof);
        return success(out);
    });
}

// {occurrence, mates: [mate]} -> [mate ids]: moves the component and adds the mates, one undo step.
val asmApplyMates(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::OccurrenceId occ = requireId(spec["occurrence"], "spec.occurrence");
        std::vector<a::MateSpec> specs = matesFromJs(spec["mates"], s.history.document(), "spec.mates");
        std::vector<a::MateId> ids;
        edit(s, optionalString(spec, "label", "Auto mate", "spec"),
             [&](a::AssemblyDocument& d) { ids = take(d.applyMates(occ, std::move(specs))); });
        return success(idArray(ids));
    });
}

// Mates the component by its mate references (one undo step).
val asmMateByReferences(std::uint32_t handle, std::uint32_t occurrence) {
    return withSession(handle, [&](Session& s) {
        a::ReferenceMateReport report;
        edit(s, "Mate by references", [&](a::AssemblyDocument& d) { report = take(d.mateByReferences(occurrence)); });
        return success(referenceMatesToJs(report));
    });
}

// New element of one side of a mate: side 0 = a, 1 = b, 2.. = extra.
val asmRetargetMate(std::uint32_t handle, std::uint32_t id, std::uint32_t side, val ref) {
    return withSession(handle, [&](Session& s) {
        const a::GeometryRef r = refFromJs(ref, "ref", true, &s.history.document());
        edit(s, "Edit mate references", [&](a::AssemblyDocument& d) { check(d.retargetMate(id, side, r)); });
        return success(val(true));
    });
}

val asmMatesOf(std::uint32_t handle, std::uint32_t occurrence) {
    return withSession(handle, [&](Session& s) { return success(idArray(s.history.document().matesOfOccurrence(occurrence))); });
}

// {name, mates?: [ids]} -> folder id.
val asmAddMateFolder(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string name = requireString(spec["name"], "spec.name");
        std::vector<a::MateId> mates;
        if (present(spec["mates"]))
            for (const val& m : arrayItems(spec["mates"], "spec.mates")) mates.push_back(requireId(m, "spec.mates[]"));
        a::MateFolderId id = 0;
        edit(s, "Add mate folder", [&](a::AssemblyDocument& d) { id = take(d.addMateFolder(name, mates)); }, false);
        return success(val(static_cast<double>(id)));
    });
}

val asmRenameMateFolder(std::uint32_t handle, std::uint32_t id, std::string name) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Rename mate folder", [&](a::AssemblyDocument& d) { check(d.renameMateFolder(id, name)); }, false);
        return success(val(true));
    });
}

val asmRemoveMateFolder(std::uint32_t handle, std::uint32_t id) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove mate folder", [&](a::AssemblyDocument& d) { check(d.removeMateFolder(id)); }, false);
        return success(val(true));
    });
}

// folder: id, or null / undefined to take the mate out of its folder.
val asmMoveMateToFolder(std::uint32_t handle, std::uint32_t mate, val folder) {
    return withSession(handle, [&](Session& s) {
        std::optional<a::MateFolderId> target;
        if (present(folder)) target = requireId(folder, "folder");
        edit(s, "Move mate to folder", [&](a::AssemblyDocument& d) { check(d.moveMateToFolder(mate, target)); }, false);
        return success(val(true));
    });
}

val asmSetMateFolderSuppressed(std::uint32_t handle, std::uint32_t id, bool suppressed) {
    return withSession(handle, [&](Session& s) {
        edit(s, suppressed ? "Suppress mate folder" : "Unsuppress mate folder",
             [&](a::AssemblyDocument& d) { check(d.setMateFolderSuppressed(id, suppressed)); });
        return success(val(true));
    });
}

val asmSolve(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        a::DocumentSolveReport report;
        edit(s, "Solve", [&](a::AssemblyDocument& d) { report = take(d.solve()); }, false);
        return success(solveReportToJs(report));
    });
}

val asmUndo(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        check(s.history.undo());
        return success(val(true));
    });
}

val asmRedo(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        check(s.history.redo());
        return success(val(true));
    });
}

// ---- drag

// Starts dragging the component `path` at the world point `point` (the grabbed point): a
// top-level occurrence ([id]) or a part of a flexible subassembly ([occurrence, ...part]).
val dragBegin(std::uint32_t handle, const a::OccurrencePath& path, const val& point) {
    return withSession(handle, [&](Session& s) {
        s.dragShown.clear();
        requireNoDrag(s);
        const a::AssemblyDocument& doc = s.history.document();
        const a::Occurrence* o = doc.findOccurrence(path[0]);
        if (!o || doc.parentOf(path[0]) != doc.root())
            throw InputError("occurrence " + std::to_string(path[0]) + " is not a top-level component");
        if (path.size() == 1 && o->flexible)
            throw InputError("component '" + o->name + "' is a flexible subassembly: drag one of its parts");
        if (path.size() > 1 && !o->flexible)
            throw InputError("component '" + o->name + "' is a rigid subassembly: drag it as a whole or make it flexible");
        if (o->fixed) throw InputError("component '" + o->name + "' is fixed");
        if (path.size() > 1) {
            for (const auto& [full, pose] : take(doc.flexibleComponents(path[0])))
                if (full == path && pose.fixed) throw InputError("the part of '" + o->name + "' is fixed");
        }
        const a::Vec3 world = vec3(point, "point");
        s.drag = doc;
        s.dragOccurrence = path[0];
        s.dragPath = path;
        s.dragLocal = take(doc.worldPlacement(path)).inverse().applyToPoint(world);
        s.collisionScene.reset();
        s.collisionBaseline.clear();
        const a::CollisionSettings& cs = doc.collision();
        if (cs.mode != a::CollisionMode::Off || cs.physical) {
            s.collisionScene = take(a::CollisionScene::build(*s.drag));
            s.collisionBaseline = take(s.collisionScene->findContacts());
        }
        val out = val::object();
        out.set("localPoint", jsVec(s.dragLocal));
        return success(out);
    });
}

val asmDragBegin(std::uint32_t handle, std::uint32_t occurrence, val point) {
    return dragBegin(handle, a::OccurrencePath{occurrence}, point);
}

val asmDragBeginComponent(std::uint32_t handle, val path, val point) {
    return dragBegin(handle, pathFromJs(path, "path"), point);
}

// Moves the grabbed point towards `target` (world) with the mates kept: {solve, placement, grabbed,
// placements, collision}. With the collision settings of the document on (mode highlight or stop, or
// physical movement) the move is cut at the contact, or the contacts are reported, or the other
// components are pushed (docs/assembly/COLLISION.md): collision = {mode, physical, sound, blocked,
// fraction, contacts, baseline, pushed}; null when detection is off.
val asmDragMove(std::uint32_t handle, val target, val options) {
    return withSession(handle, [&](Session& s) {
        if (!s.drag) throw InputError("no drag in progress (dragBegin)");
        val out = val::object();
        const a::Vec3 goal = vec3(target, "target");
        if (s.collisionScene) {
            const a::CollisionSettings cs = s.drag->collision();
            a::CollisionMoveOptions o;
            o.mode = cs.mode;
            o.physical = cs.physical;
            o.baseline = &s.collisionBaseline;
            const a::CollisionMoveResult r = take(a::moveWithCollision(*s.drag, *s.collisionScene, s.dragPath, s.dragLocal, goal, o));
            out.set("solve", solveReportToJs(r.solve));
            val c = val::object();
            c.set("mode", std::string(a::toString(cs.mode)));
            c.set("physical", cs.physical);
            c.set("sound", cs.sound);
            c.set("blocked", r.blocked);
            c.set("fraction", r.fraction);
            c.set("contacts", collisionContactsToJs(r.contacts));
            c.set("baseline", collisionContactsToJs(r.baseline));
            val pushed = val::array();
            for (a::OccurrenceId id : r.pushed) pushed.call<void>("push", static_cast<double>(id));
            c.set("pushed", pushed);
            out.set("collision", c);
        } else {
            a::DocumentSolveReport report = take(s.drag->dragComponent(s.dragPath, s.dragLocal, goal));
            out.set("solve", solveReportToJs(report));
            out.set("collision", val::null());
        }
        const a::Transform world = take(s.drag->worldPlacement(s.dragPath));
        out.set("placement", transformToJs(world));
        out.set("grabbed", jsVec(world.applyToPoint(s.dragLocal)));
        std::vector<a::PlacedOccurrence> placed = take(s.drag->placedParts(nullptr, nullptr, true, a::PlacedGeometry::Placements));
        // changedOnly: the parts that moved since the previous step (large assemblies).
        if (present(options) && optionalBool(options, "changedOnly", false, "options")) {
            if (s.dragShown.empty())
                for (const a::PlacedOccurrence& p :
                     take(s.history.document().placedParts(nullptr, nullptr, true, a::PlacedGeometry::Placements)))
                    s.dragShown.emplace(p.path, p.world);
            std::vector<a::PlacedOccurrence> moved;
            for (a::PlacedOccurrence& p : placed) {
                const auto it = s.dragShown.find(p.path);
                if (it != s.dragShown.end() && (it->second.position - p.world.position).norm() < 1e-9 &&
                    it->second.rotation.angularDistance(p.world.rotation) < 1e-9)
                    continue;
                s.dragShown.insert_or_assign(p.path, p.world);
                moved.push_back(std::move(p));
            }
            placed = std::move(moved);
        }
        out.set("placements", placedToJs(*s.drag, placed));
        return success(out);
    });
}

val asmDragEnd(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        if (!s.drag) throw InputError("no drag in progress (dragBegin)");
        a::AssemblyDocument dragged = std::move(*s.drag);
        s.drag.reset();
        s.collisionScene.reset();
        check(s.history.apply("Drag component", [&](a::AssemblyDocument& d) -> a::Status {
            d = std::move(dragged);
            return std::monostate{};
        }));
        return success(val(true));
    });
}

val asmDragCancel(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        s.drag.reset();
        s.collisionScene.reset();
        return success(val(true));
    });
}

// ---- patterns

std::vector<std::string> stringList(const val& v, const std::string& what) {
    std::vector<std::string> out;
    if (!present(v)) return out;
    for (const val& item : arrayItems(v, what)) out.push_back(requireString(item, what + "[]"));
    return out;
}

val stringArray(const std::vector<std::string>& items) {
    val out = val::array();
    for (const std::string& k : items) out.call<void>("push", k);
    return out;
}

// Curve of a pattern {segments: [{kind: 'line', p0, p1} | {kind: 'arc', center, axis, start, sweep (deg)}],
// edge: reference, normal}.
a::PatternCurve curveFromJs(const val& v, const std::string& what) {
    if (!isObject(v)) throw InputError(what + " must be an object");
    a::PatternCurve c;
    if (present(v["segments"])) {
        std::size_t i = 0;
        for (const val& sg : arrayItems(v["segments"], what + ".segments")) {
            const std::string w = what + ".segments[" + std::to_string(i++) + "]";
            const std::string kind = requireString(sg["kind"], w + ".kind");
            if (kind == "line") {
                c.segments.push_back(a::CurveSegment::line(vec3(sg["p0"], w + ".p0"), vec3(sg["p1"], w + ".p1")));
            } else if (kind == "arc") {
                c.segments.push_back(a::CurveSegment::arc(vec3(sg["center"], w + ".center"), vec3(sg["axis"], w + ".axis"),
                                                          vec3(sg["start"], w + ".start"),
                                                          requireNumber(sg["sweep"], w + ".sweep") * kPi / 180.0));
            } else {
                throw InputError(w + ".kind must be line or arc");
            }
        }
    }
    if (present(v["edge"])) c.edge = refFromJs(v["edge"], what + ".edge");
    if (present(v["normal"])) c.normal = vec3(v["normal"], what + ".normal");
    return c;
}

val curveToJs(const a::PatternCurve& c) {
    val out = val::object();
    val segs = val::array();
    for (const a::CurveSegment& sg : c.segments) {
        val x = val::object();
        if (sg.kind == a::CurveSegment::Kind::Line) {
            x.set("kind", std::string("line"));
            x.set("p0", jsVec(sg.p0));
            x.set("p1", jsVec(sg.p1));
        } else {
            x.set("kind", std::string("arc"));
            x.set("center", jsVec(sg.center));
            x.set("axis", jsVec(sg.axis));
            x.set("start", jsVec(sg.p0));
            x.set("sweep", sg.sweep * 180.0 / kPi);
        }
        segs.call<void>("push", x);
    }
    out.set("segments", segs);
    if (c.edge) out.set("edge", refToJs(*c.edge));
    if (c.normal) out.set("normal", jsVec(*c.normal));
    return out;
}

// Pattern description {kind, seed, reference, ...} (the same fields asmAddPattern takes).
a::PatternSpec patternFromJs(const val& spec) {
    if (!isObject(spec)) throw InputError("pattern must be an object");
    const std::string kind = requireString(spec["kind"], "pattern.kind");
    const a::OccurrenceId seed = requireId(spec["seed"], "pattern.seed");
    std::optional<a::OccurrenceId> reference;
    if (present(spec["reference"])) reference = requireId(spec["reference"], "pattern.reference");
    const std::vector<std::string> skip = stringList(spec["skip"], "pattern.skip");
    if (kind == "linear") {
        a::LinearPatternSpec p;
        p.seed = seed;
        p.reference = reference;
        p.direction = optionalVec3(spec, "direction", a::Vec3::UnitX(), "pattern");
        p.spacing = optionalNumber(spec, "spacing", 0.0, "pattern");
        p.count = present(spec["count"]) ? requireInt(spec["count"], "pattern.count") : 2;
        p.direction2 = optionalVec3(spec, "direction2", a::Vec3::UnitY(), "pattern");
        p.spacing2 = optionalNumber(spec, "spacing2", 0.0, "pattern");
        p.count2 = present(spec["count2"]) ? requireInt(spec["count2"], "pattern.count2") : 1;
        p.skip = skip;
        return p;
    }
    if (kind == "circular") {
        a::CircularPatternSpec p;
        p.seed = seed;
        p.reference = reference;
        p.axisPoint = optionalVec3(spec, "axisPoint", a::Vec3::Zero(), "pattern");
        p.axisDirection = optionalVec3(spec, "axisDirection", a::Vec3::UnitZ(), "pattern");
        p.angleStep = optionalNumber(spec, "angleStep", 0.0, "pattern") * kPi / 180.0;
        p.count = present(spec["count"]) ? requireInt(spec["count"], "pattern.count") : 2;
        p.skip = skip;
        return p;
    }
    if (kind == "feature") {
        a::FeaturePatternSpec p;
        p.seed = seed;
        p.seedHole = refFromJs(spec["seedHole"], "pattern.seedHole");
        if (present(spec["radius"])) p.radius = requireNumber(spec["radius"], "pattern.radius");
        p.partPattern = optionalString(spec, "partPattern", "", "pattern");
        p.skip = skip;
        return p;
    }
    if (kind == "curve") {
        a::CurvePatternSpec p;
        p.seed = seed;
        p.reference = reference;
        p.curve = curveFromJs(spec["curve"], "pattern.curve");
        p.count = present(spec["count"]) ? requireInt(spec["count"], "pattern.count") : 2;
        p.step = optionalNumber(spec, "step", 0.0, "pattern");
        p.offset = optionalNumber(spec, "offset", 0.0, "pattern");
        p.orient = optionalBool(spec, "orient", true, "pattern");
        p.skip = skip;
        return p;
    }
    if (kind == "chain") {
        a::ChainPatternSpec p;
        p.seed = seed;
        p.reference = reference;
        p.curve = curveFromJs(spec["curve"], "pattern.curve");
        p.pitch = optionalNumber(spec, "pitch", 0.0, "pattern");
        p.count = present(spec["count"]) ? requireInt(spec["count"], "pattern.count") : 0;
        p.offset = optionalNumber(spec, "offset", 0.0, "pattern");
        p.alternateAngle = optionalNumber(spec, "alternateAngle", 0.0, "pattern") * kPi / 180.0;
        p.skip = skip;
        return p;
    }
    if (kind == "points") {
        a::PointsPatternSpec p;
        p.seed = seed;
        p.reference = reference;
        std::size_t i = 0;
        for (const val& q : arrayItems(spec["points"], "pattern.points")) {
            const std::string w = "pattern.points[" + std::to_string(i++) + "]";
            a::PatternPoint pt;
            if (present(q["position"])) pt.position = vec3(q["position"], w + ".position");
            if (present(q["vertex"])) pt.vertex = refFromJs(q["vertex"], w + ".vertex");
            else if (!present(q["position"])) throw InputError(w + " needs a position or a vertex");
            p.points.push_back(std::move(pt));
        }
        if (present(spec["anchor"])) p.anchor = vec3(spec["anchor"], "pattern.anchor");
        p.skip = skip;
        return p;
    }
    if (kind == "table") {
        a::TablePatternSpec p;
        p.seed = seed;
        p.reference = reference;
        std::size_t i = 0;
        for (const val& r : arrayItems(spec["rows"], "pattern.rows")) {
            const std::string w = "pattern.rows[" + std::to_string(i++) + "]";
            a::TableRow row;
            row.key = optionalString(r, "key", "", w);
            row.position = vec3(r["position"], w + ".position");
            row.rotationDegrees = optionalVec3(r, "rotation", a::Vec3::Zero(), w);
            p.rows.push_back(std::move(row));
        }
        if (present(spec["anchor"])) p.anchor = vec3(spec["anchor"], "pattern.anchor");
        p.skip = skip;
        return p;
    }
    throw InputError("pattern.kind must be linear, circular, feature, curve, chain, points or table");
}

val patternSpecToJs(const a::PatternSpec& spec) {
    val out = val::object();
    std::visit(
        [&](const auto& sp) {
            using T = std::decay_t<decltype(sp)>;
            if constexpr (std::is_same_v<T, a::LinearPatternSpec>) {
                out.set("kind", std::string("linear"));
                out.set("direction", jsVec(sp.direction));
                out.set("spacing", sp.spacing);
                out.set("count", sp.count);
                out.set("direction2", jsVec(sp.direction2));
                out.set("spacing2", sp.spacing2);
                out.set("count2", sp.count2);
            } else if constexpr (std::is_same_v<T, a::CircularPatternSpec>) {
                out.set("kind", std::string("circular"));
                out.set("axisPoint", jsVec(sp.axisPoint));
                out.set("axisDirection", jsVec(sp.axisDirection));
                out.set("angleStep", sp.angleStep * 180.0 / kPi);
                out.set("count", sp.count);
            } else if constexpr (std::is_same_v<T, a::FeaturePatternSpec>) {
                out.set("kind", std::string("feature"));
                out.set("seedHole", refToJs(sp.seedHole));
                if (sp.radius) out.set("radius", *sp.radius);
                out.set("partPattern", sp.partPattern);
            } else if constexpr (std::is_same_v<T, a::CurvePatternSpec>) {
                out.set("kind", std::string("curve"));
                out.set("curve", curveToJs(sp.curve));
                out.set("count", sp.count);
                out.set("step", sp.step);
                out.set("offset", sp.offset);
                out.set("orient", sp.orient);
            } else if constexpr (std::is_same_v<T, a::ChainPatternSpec>) {
                out.set("kind", std::string("chain"));
                out.set("curve", curveToJs(sp.curve));
                out.set("pitch", sp.pitch);
                out.set("count", sp.count);
                out.set("offset", sp.offset);
                out.set("alternateAngle", sp.alternateAngle * 180.0 / kPi);
            } else if constexpr (std::is_same_v<T, a::PointsPatternSpec>) {
                out.set("kind", std::string("points"));
                val pts = val::array();
                for (const a::PatternPoint& q : sp.points) {
                    val x = val::object();
                    x.set("position", jsVec(q.position));
                    if (q.vertex) x.set("vertex", refToJs(*q.vertex));
                    pts.call<void>("push", x);
                }
                out.set("points", pts);
                if (sp.anchor) out.set("anchor", jsVec(*sp.anchor));
            } else {
                out.set("kind", std::string("table"));
                val rows = val::array();
                for (const a::TableRow& r : sp.rows) {
                    val x = val::object();
                    x.set("key", r.key);
                    x.set("position", jsVec(r.position));
                    x.set("rotation", jsVec(r.rotationDegrees));
                    rows.call<void>("push", x);
                }
                out.set("rows", rows);
                if (sp.anchor) out.set("anchor", jsVec(*sp.anchor));
            }
        },
        spec);
    return out;
}

val asmAddPattern(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        const a::PatternSpec parsed = patternFromJs(spec);
        a::PatternId id = 0;
        static const char* labels[] = {"Linear pattern", "Circular pattern", "Feature pattern", "Curve pattern",
                                       "Chain pattern", "Sketch points pattern", "Table pattern"};
        edit(s, labels[parsed.index()], [&](a::AssemblyDocument& d) {
            std::visit(
                [&](const auto& sp) {
                    using T = std::decay_t<decltype(sp)>;
                    if constexpr (std::is_same_v<T, a::LinearPatternSpec>) id = take(d.addLinearPattern(sp));
                    else if constexpr (std::is_same_v<T, a::CircularPatternSpec>) id = take(d.addCircularPattern(sp));
                    else if constexpr (std::is_same_v<T, a::FeaturePatternSpec>) id = take(d.addFeaturePattern(sp));
                    else if constexpr (std::is_same_v<T, a::CurvePatternSpec>) id = take(d.addCurvePattern(sp));
                    else if constexpr (std::is_same_v<T, a::ChainPatternSpec>) id = take(d.addChainPattern(sp));
                    else if constexpr (std::is_same_v<T, a::PointsPatternSpec>) id = take(d.addPointsPattern(sp));
                    else id = take(d.addTablePattern(sp));
                },
                parsed);
        });
        return success(val(static_cast<double>(id)));
    });
}

// New description of an existing pattern of the same kind: same fields as asmAddPattern.
val asmEditPattern(std::uint32_t handle, std::uint32_t id, val spec) {
    return withSession(handle, [&](Session& s) {
        a::PatternSpec parsed = patternFromJs(spec);
        edit(s, "Edit pattern", [&](a::AssemblyDocument& d) { check(d.editPattern(id, std::move(parsed))); });
        return success(val(true));
    });
}

// Skipped instances of a pattern by key (the other members are restored).
val asmSetPatternSkip(std::uint32_t handle, std::uint32_t id, val keys) {
    return withSession(handle, [&](Session& s) {
        const std::vector<std::string> skip = stringList(keys, "keys");
        edit(s, "Skip pattern instances", [&](a::AssemblyDocument& d) { check(d.setPatternSkip(id, skip)); });
        return success(val(true));
    });
}

// Splits a pattern into independent components: returns their occurrence ids.
val asmExplodePattern(std::uint32_t handle, std::uint32_t id) {
    return withSession(handle, [&](Session& s) {
        std::vector<a::OccurrenceId> ids;
        edit(s, "Split pattern", [&](a::AssemblyDocument& d) { ids = take(d.explodePattern(id)); });
        return success(idArray(ids));
    });
}

// {occurrence, plane: {point, normal}, mode: 'auto'|'rotated'|'new', localPlane, name}
// -> {occurrence, definition, mode, autoSelected, fastener, newDefinition, derived, orientation, symmetry}
val asmMirrorComponent(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("mirror must be an object");
        a::MirrorComponentSpec m;
        m.occurrence = requireId(spec["occurrence"], "mirror.occurrence");
        if (!isObject(spec["plane"])) throw InputError("mirror.plane must be {point, normal}");
        m.planePoint = optionalVec3(spec["plane"], "point", a::Vec3::Zero(), "mirror.plane");
        m.planeNormal = vec3(spec["plane"]["normal"], "mirror.plane.normal");
        const std::string mode = optionalString(spec, "mode", "auto", "mirror");
        if (mode == "auto") m.mode = a::MirrorMode::Auto;
        else if (mode == "rotated") m.mode = a::MirrorMode::RotatedCopy;
        else if (mode == "new") m.mode = a::MirrorMode::NewPart;
        else throw InputError("mirror.mode must be auto, rotated or new");
        m.localPlane = optionalString(spec, "localPlane", "YZ", "mirror");
        m.name = optionalString(spec, "name", "", "mirror");
        m.registry = registry();
        a::MirrorReport rep;
        edit(s, "Mirror component", [&](a::AssemblyDocument& d) { rep = take(d.mirrorComponent(m)); });
        val out = val::object();
        out.set("occurrence", static_cast<double>(rep.occurrence));
        out.set("definition", static_cast<double>(rep.definition));
        out.set("mode", std::string(rep.mode == a::MirrorMode::NewPart ? "new" : "rotated"));
        out.set("autoSelected", rep.autoSelected);
        out.set("fastener", rep.fastener);
        out.set("newDefinition", rep.newDefinition);
        out.set("derived", rep.derived);
        out.set("orientation", rep.orientation);
        out.set("symmetry", rep.symmetry);
        return success(out);
    });
}

// ---- component operations: restructuring, copy, free movement (docs/assembly/ASSEMBLY_DOCUMENT.md, section 19)

std::vector<a::OccurrencePath> pathListFromJs(const val& v, const std::string& what) {
    std::vector<a::OccurrencePath> out;
    std::size_t i = 0;
    for (const val& p : arrayItems(v, what)) out.push_back(pathFromJs(p, what + "[" + std::to_string(i++) + "]"));
    if (out.empty()) throw InputError(what + " must not be empty");
    return out;
}

// {components: [path], name, flexible} -> {occurrence, definition, flexible, internalMates, externalMates}
val asmFormSubassembly(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        a::FormSubassemblySpec f;
        f.components = pathListFromJs(spec["components"], "spec.components");
        f.name = optionalString(spec, "name", "", "spec");
        f.flexible = optionalBool(spec, "flexible", true, "spec");
        a::FormSubassemblyReport rep;
        edit(s, "Form subassembly", [&](a::AssemblyDocument& d) { rep = take(d.formSubassembly(f)); });
        val out = val::object();
        out.set("occurrence", static_cast<double>(rep.occurrence));
        out.set("definition", static_cast<double>(rep.definition));
        out.set("flexible", rep.flexible);
        out.set("internalMates", idArray(rep.internalMates));
        out.set("externalMates", idArray(rep.externalMates));
        out.set("lostConfigurations", stringArray(rep.lostConfigurations));
        return success(out);
    });
}

// path of the subassembly occurrence -> {occurrences, mates, copied}
val asmDissolveSubassembly(std::uint32_t handle, val path) {
    return withSession(handle, [&](Session& s) {
        const a::OccurrencePath p = pathFromJs(path, "path");
        a::DissolveReport rep;
        edit(s, "Dissolve subassembly", [&](a::AssemblyDocument& d) { rep = take(d.dissolveSubassembly(p)); });
        val out = val::object();
        out.set("occurrences", idArray(rep.occurrences));
        out.set("mates", idArray(rep.mates));
        out.set("copied", rep.copied);
        out.set("lostConfigurations", stringArray(rep.lostConfigurations));
        return success(out);
    });
}

// {source: path, parent: path | []} -> {path, placement, rewritten, dropped}
val asmMoveToParent(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::OccurrencePath source = pathFromJs(spec["source"], "spec.source");
        const a::OccurrencePath parent = present(spec["parent"]) ? idList(spec["parent"], "spec.parent") : a::OccurrencePath{};
        a::MoveToParentReport rep;
        edit(s, "Move component to level", [&](a::AssemblyDocument& d) { rep = take(d.moveOccurrenceTo(source, parent)); });
        val out = val::object();
        out.set("path", idArray(rep.path));
        out.set("placement", transformToJs(rep.placement));
        out.set("rewritten", idArray(rep.rewritten));
        out.set("dropped", idArray(rep.dropped));
        out.set("lostConfigurations", stringArray(rep.lostConfigurations));
        return success(out);
    });
}

// {components: [path], step: placement, count, withMates, keepExternalReferences}
// -> {copies: [[occurrence]], mates: [id], pending: [{source, copy, spec, freeSides, definition?}]}
val asmCopyComponents(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        a::CopyComponentsSpec c;
        c.components = pathListFromJs(spec["components"], "spec.components");
        c.step = transformFromJs(spec["step"], "spec.step");
        c.count = static_cast<int>(optionalNumber(spec, "count", 1.0, "spec"));
        c.withMates = optionalBool(spec, "withMates", true, "spec");
        c.keepExternalReferences = optionalBool(spec, "keepExternalReferences", false, "spec");
        a::CopyComponentsReport rep;
        edit(s, "Copy components", [&](a::AssemblyDocument& d) { rep = take(d.copyComponents(c)); });
        val out = val::object();
        val copies = val::array();
        for (const auto& list : rep.copies) copies.call<void>("push", idArray(list));
        out.set("copies", copies);
        out.set("mates", idArray(rep.mates));
        val pending = val::array();
        for (const a::PendingMate& p : rep.pending) {
            val x = val::object();
            x.set("source", static_cast<double>(p.source));
            x.set("copy", p.copy);
            x.set("spec", mateSpecToJs(p.spec));
            val sides = val::array();
            for (std::size_t k : p.freeSides) sides.call<void>("push", static_cast<double>(k));
            x.set("freeSides", sides);
            if (p.container) x.set("definition", static_cast<double>(*p.container));
            pending.call<void>("push", x);
        }
        out.set("pending", pending);
        return success(out);
    });
}

a::Vec3 axisFromJs(const val& v, const std::string& what) {
    if (v.isString()) {
        const std::string name = v.as<std::string>();
        if (name == "x") return a::Vec3::UnitX();
        if (name == "y") return a::Vec3::UnitY();
        if (name == "z") return a::Vec3::UnitZ();
        throw InputError(what + " must be 'x', 'y', 'z' or [x, y, z]");
    }
    const a::Vec3 d = vec3(v, what);
    if (!(d.norm() > 1e-12)) throw InputError(what + " must not be zero");
    return d.normalized();
}

std::array<a::Vec3, 3> tripleFromJs(const val& v, const std::string& what) {
    const auto items = arrayItems(v, what);
    if (items.size() != 3) throw InputError(what + " must hold three points");
    return {vec3(items[0], what + "[0]"), vec3(items[1], what + "[1]"), vec3(items[2], what + "[2]")};
}

// {components: [path], kind: 'translate' | 'rotate' | 'triples', solve}
//   translate: {delta: [x, y, z]} or {axis: 'x'|'y'|'z'|[x, y, z], distance, snap}
//   rotate:    {axis: 'x'|'y'|'z'|[x, y, z] | points: [p1, p2, p3], point: [x, y, z], angle (deg), snap (deg)}
//   triples:   {from: [p, p, p], to: [p, p, p]}
// -> {delta: placement}
val asmMoveComponents(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const auto components = pathListFromJs(spec["components"], "spec.components");
        const std::string kind = requireString(spec["kind"], "spec.kind");
        a::Transform delta;
        if (kind == "translate") {
            if (present(spec["delta"])) {
                delta = a::Transform::fromTranslation(vec3(spec["delta"], "spec.delta"));
            } else {
                const a::Vec3 axis = axisFromJs(spec["axis"], "spec.axis");
                const double distance = a::snapToStep(requireNumber(spec["distance"], "spec.distance"), optionalNumber(spec, "snap", 0.0, "spec"));
                delta = a::translationAlongAxis(axis, distance);
            }
        } else if (kind == "rotate") {
            const double angle = a::snapToStep(requireNumber(spec["angle"], "spec.angle"), optionalNumber(spec, "snap", 0.0, "spec"));
            a::WorldAxis axis;
            if (present(spec["points"])) {
                const auto p = tripleFromJs(spec["points"], "spec.points");
                axis = take(a::axisFromPointTriple(p[0], p[1], p[2]));
            } else {
                axis.direction = axisFromJs(spec["axis"], "spec.axis");
                axis.point = optionalVec3(spec, "point", a::Vec3::Zero(), "spec");
            }
            delta = a::rotationAboutAxis(axis, angle * kPi / 180.0);
        } else if (kind == "triples") {
            delta = take(a::tripleAlignment(tripleFromJs(spec["from"], "spec.from"), tripleFromJs(spec["to"], "spec.to")));
        } else {
            throw InputError("spec.kind must be translate, rotate or triples");
        }
        const bool solve = optionalBool(spec, "solve", false, "spec");
        edit(s, "Move components", [&](a::AssemblyDocument& d) { check(d.transformComponents(components, delta)); }, solve);
        val out = val::object();
        out.set("delta", transformToJs(delta));
        return success(out);
    });
}

// {occurrence, mates: [mate]} -> {placement}: the component moves to the position of the mates, no mate is added.
val asmAlignComponent(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::OccurrenceId id = requireId(spec["occurrence"], "spec.occurrence");
        std::vector<a::MateSpec> mates;
        for (const val& m : arrayItems(spec["mates"], "spec.mates")) mates.push_back(mateFromJs(m, &s.history.document()));
        a::Transform placement;
        edit(s, "Align component", [&](a::AssemblyDocument& d) { placement = take(d.alignComponent(id, mates)); }, false);
        val out = val::object();
        out.set("placement", transformToJs(placement));
        return success(out);
    });
}

val asmRemovePattern(std::uint32_t handle, std::uint32_t id) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove pattern", [&](a::AssemblyDocument& d) { check(d.removePattern(id)); });
        return success(val(true));
    });
}

// ---- exploded views

val displayEntryToJs(const a::DisplayEntry& e) {
    val x = val::object();
    x.set("path", idArray(e.path));
    x.set("visible", e.visible ? val(*e.visible) : val::null());
    x.set("color", colorToJs(e.color));
    x.set("opacity", e.opacity ? val(*e.opacity) : val::null());
    x.set("style", e.style ? val(std::string(a::toString(*e.style))) : val::null());
    return x;
}

val displayStateToJs(const a::DisplayState& st) {
    val x = val::object();
    x.set("name", st.name);
    val entries = val::array();
    for (const a::DisplayEntry& e : st.entries) entries.call<void>("push", displayEntryToJs(e));
    x.set("entries", entries);
    return x;
}

a::DisplayState displayStateFromJs(const val& v) {
    if (!isObject(v)) throw InputError("display state must be an object");
    a::DisplayState st;
    st.name = requireString(v["name"], "state.name");
    if (present(v["entries"])) {
        std::size_t i = 0;
        for (const val& e : arrayItems(v["entries"], "state.entries")) {
            const std::string what = "state.entries[" + std::to_string(i++) + "]";
            if (!isObject(e)) throw InputError(what + " must be an object");
            a::DisplayEntry entry;
            // An empty path means the whole assembly, so pathFromJs (which refuses it) is not used.
            if (present(e["path"])) entry.path = idList(e["path"], what + ".path");
            if (present(e["visible"])) entry.visible = optionalBool(e, "visible", true, what);
            if (present(e["color"])) entry.color = colorFromJs(e["color"], what + ".color");
            if (present(e["opacity"])) entry.opacity = requireNumber(e["opacity"], what + ".opacity");
            if (present(e["style"])) {
                const std::string style = requireString(e["style"], what + ".style");
                const auto k = a::displayStyleFromString(style);
                if (!k) throw InputError(what + ".style: unknown style '" + style + "'");
                entry.style = *k;
            }
            st.entries.push_back(std::move(entry));
        }
    }
    return st;
}

val asmAddDisplayState(std::uint32_t handle, val state) {
    return withSession(handle, [&](Session& s) {
        a::DisplayState st = displayStateFromJs(state);
        edit(s, "Add display state", [&](a::AssemblyDocument& d) { check(d.addDisplayState(st)); }, false);
        return success(val(true));
    });
}

val asmSetDisplayState(std::uint32_t handle, std::string name, val state) {
    return withSession(handle, [&](Session& s) {
        a::DisplayState st = displayStateFromJs(state);
        edit(s, "Edit display state", [&](a::AssemblyDocument& d) { check(d.setDisplayState(name, st)); }, false);
        return success(val(true));
    });
}

val asmRemoveDisplayState(std::uint32_t handle, std::string name) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove display state", [&](a::AssemblyDocument& d) { check(d.removeDisplayState(name)); }, false);
        return success(val(true));
    });
}

// "" — no state.
val asmActivateDisplayState(std::uint32_t handle, std::string name) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Display state", [&](a::AssemblyDocument& d) { check(d.activateDisplayState(name)); }, false);
        return success(val(true));
    });
}

// How every part is shown under the state `name` (empty — the active one): [{path, pathName, visible, color, opacity, style}].
val asmResolveDisplay(std::uint32_t handle, std::string name) {
    return withSession(handle, [&](Session& s) {
        val out = val::array();
        for (const a::ResolvedDisplay& r : take(s.active().resolveDisplay(name))) {
            val x = val::object();
            x.set("path", idArray(r.path));
            x.set("pathName", r.pathName);
            x.set("visible", r.visible);
            x.set("color", colorToJs(r.color));
            x.set("opacity", r.opacity);
            x.set("style", std::string(a::toString(r.style)));
            out.call<void>("push", x);
        }
        return success(out);
    });
}

a::ExplodedView explodedViewFromJs(const a::AssemblyDocument& doc, const val& spec) {
    if (!isObject(spec)) throw InputError("view must be an object");
    a::ExplodedView view;
    view.name = optionalString(spec, "name", "Exploded", "view");
    view.sequential = optionalBool(spec, "sequential", true, "view");
    view.showLines = optionalBool(spec, "showLines", true, "view");
    if (present(spec["animation"])) {
        const val& an = spec["animation"];
        view.animation.duration = optionalNumber(an, "duration", view.animation.duration, "view.animation");
        const std::string easing = optionalString(an, "easing", "easeInOut", "view.animation");
        const auto e = a::explodeEasingFromString(easing);
        if (!e) throw InputError("view.animation.easing: unknown easing '" + easing + "' (linear, easeInOut)");
        view.animation.easing = *e;
    }
    std::size_t i = 0;
    for (const val& st : arrayItems(spec["steps"], "view.steps")) {
        const std::string what = "view.steps[" + std::to_string(i++) + "]";
        a::ExplodeStep step;
        if (present(st["occurrences"])) step.occurrences = idList(st["occurrences"], what + ".occurrences");
        // nested: paths [top-level occurrence, ..., nested occurrence] moved with their parts.
        if (present(st["nested"])) {
            std::size_t n = 0;
            for (const val& np : arrayItems(st["nested"], what + ".nested"))
                step.nested.push_back(pathFromJs(np, what + ".nested[" + std::to_string(n++) + "]"));
        }
        const std::string kind = optionalString(st, "kind", "linear", what);
        const auto k = a::explodeKindFromString(kind);
        if (!k) throw InputError(what + ".kind: unknown kind '" + kind + "' (linear, rotate, radial)");
        step.kind = *k;
        step.distance = optionalNumber(st, "distance", 0.0, what);
        if (step.kind == a::ExplodeKind::Linear) {
            step.direction = vec3(st["direction"], what + ".direction");
            if (!(step.direction.norm() > 1e-12)) throw InputError(what + ".direction must not be zero");
            step.direction.normalize();
        } else {
            step.pivot = optionalVec3(st, "pivot", a::Vec3::Zero(), what);
            step.axis = vec3(st["axis"], what + ".axis");
            if (!(step.axis.norm() > 1e-12)) throw InputError(what + ".axis must not be zero");
            step.axis.normalize();
            if (step.kind == a::ExplodeKind::Rotate) step.angle = requireNumber(st["angle"], what + ".angle") * kPi / 180.0;
        }
        // New steps: nested occurrences move in the frame of their parent, radial steps from the centre of
        // mass. The views returned to the page carry both keys, so editing a view keeps those of its steps.
        const std::string frame = optionalString(st, "frame", "parent", what);
        const auto fr = a::explodeFrameFromString(frame);
        if (!fr) throw InputError(what + ".frame: unknown frame '" + frame + "' (world, parent)");
        step.frame = *fr;
        const std::string reference =
            optionalString(st, "reference", step.kind == a::ExplodeKind::Radial ? "massCenter" : "boxCenter", what);
        const auto ref = a::explodeReferenceFromString(reference);
        if (!ref) throw InputError(what + ".reference: unknown reference '" + reference + "' (boxCenter, massCenter)");
        step.reference = *ref;
        if (step.occurrences.empty() && step.nested.empty())
            throw InputError(what + ".occurrences or .nested must not be empty");
        view.steps.push_back(std::move(step));
    }
    check(doc.checkExplodedView(view));
    // Radial steps and the paths are checked against the geometry too.
    take(a::explodedPlacements(doc, view, view.fullProgress()));
    take(a::explodedNestedMotions(doc, view, view.fullProgress()));
    return view;
}

val asmAddExplodedView(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        a::ExplodedView view = explodedViewFromJs(s.history.document(), spec);
        std::size_t index = 0;
        edit(s, "Add exploded view", [&](a::AssemblyDocument& d) { index = d.addExplodedView(view); }, false);
        return success(val(static_cast<double>(index)));
    });
}

// Replaces the exploded view `index` (same fields as asmAddExplodedView).
val asmSetExplodedView(std::uint32_t handle, std::uint32_t index, val spec) {
    return withSession(handle, [&](Session& s) {
        a::ExplodedView view = explodedViewFromJs(s.history.document(), spec);
        edit(s, "Edit exploded view", [&](a::AssemblyDocument& d) { check(d.setExplodedView(index, view)); }, false);
        return success(val(true));
    });
}

val explodedViewToJs(const a::ExplodedView& v) {
    val x = val::object();
    x.set("name", v.name);
    val steps = val::array();
    for (const a::ExplodeStep& st : v.steps) {
        val y = val::object();
        y.set("occurrences", idArray(st.occurrences));
        val nested = val::array();
        for (const a::OccurrencePath& path : st.nested) nested.call<void>("push", idArray(path));
        y.set("nested", nested);
        y.set("kind", std::string(a::toString(st.kind)));
        y.set("direction", jsVec(st.direction));
        y.set("distance", st.distance);
        y.set("pivot", jsVec(st.pivot));
        y.set("axis", jsVec(st.axis));
        y.set("angle", st.angle * 180.0 / kPi);
        y.set("frame", std::string(a::toString(st.frame)));
        y.set("reference", std::string(a::toString(st.reference)));
        steps.call<void>("push", y);
    }
    x.set("steps", steps);
    x.set("sequential", v.sequential);
    x.set("showLines", v.showLines);
    x.set("fullProgress", v.fullProgress());
    val anim = val::object();
    anim.set("duration", v.animation.duration);
    anim.set("easing", std::string(a::toString(v.animation.easing)));
    x.set("animation", anim);
    return x;
}

// Explode by the mates: {mode?: 'mates' | 'radial', gap?, minDistance?, pivot?, axis?, distance?, name?,
// avoidCollisions?} → the view (not added: pass it to addExplodedView) with `pathCollisions`
// [{a, b, progress, final}]: the intersections avoidCollisions could not remove.
val asmAutoExplodedView(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::AutoExplodeOptions o;
        if (present(options)) {
            const std::string mode = optionalString(options, "mode", "mates", "options");
            if (mode != "mates" && mode != "radial") throw InputError("options.mode must be 'mates' or 'radial'");
            o.mode = mode == "radial" ? a::AutoExplodeOptions::Mode::Radial : a::AutoExplodeOptions::Mode::ByMates;
            o.gap = optionalNumber(options, "gap", o.gap, "options");
            o.minDistance = optionalNumber(options, "minDistance", o.minDistance, "options");
            o.pivot = optionalVec3(options, "pivot", o.pivot, "options");
            o.axis = optionalVec3(options, "axis", o.axis, "options");
            o.radialDistance = optionalNumber(options, "distance", o.radialDistance, "options");
            o.name = optionalString(options, "name", o.name, "options");
            o.avoidCollisions = optionalBool(options, "avoidCollisions", false, "options");
        }
        std::vector<a::ExplodePathCollision> collisions;
        val view = explodedViewToJs(take(a::autoExplodedView(s.history.document(), o, &collisions)));
        val list = val::array();
        for (const a::ExplodePathCollision& c : collisions) {
            val x = val::object();
            x.set("a", idArray(c.a));
            x.set("b", idArray(c.b));
            x.set("progress", c.progress);
            x.set("final", c.final);
            list.call<void>("push", x);
        }
        view.set("pathCollisions", list);
        return success(view);
    });
}

// Explode lines (trajectories): {view, progress?, extension?, arcSegments?} → [{path, pathName, points, lineType}].
val asmExplodeLines(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& doc = s.active();
        const std::uint32_t index = requireId(options["view"], "options.view");
        if (index >= doc.explodedViews().size()) throw InputError("options.view: no exploded view " + std::to_string(index));
        const a::ExplodedView& view = doc.explodedViews()[index];
        a::ExplodeLineOptions lo;
        lo.extension = optionalNumber(options, "extension", 0.0, "options");
        lo.arcSegments = static_cast<int>(optionalNumber(options, "arcSegments", lo.arcSegments, "options"));
        const double progress = optionalNumber(options, "progress", view.fullProgress(), "options");
        val out = val::array();
        for (const a::ExplodeLine& l : take(a::explodeLines(doc, view, progress, lo))) {
            val x = val::object();
            x.set("path", idArray(l.path));
            x.set("pathName", l.pathName);
            val pts = val::array();
            for (const a::Vec3& p : l.points) pts.call<void>("push", jsVec(p));
            x.set("points", pts);
            x.set("lineType", std::string(a::kExplodeLineType));
            out.call<void>("push", x);
        }
        return success(out);
    });
}

// Progress per frame of the explode (or assembly) animation: {view, fps?, assemble?} → {frames, duration, easing}.
val asmExplodeAnimation(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& doc = s.active();
        const std::uint32_t index = requireId(options["view"], "options.view");
        if (index >= doc.explodedViews().size()) throw InputError("options.view: no exploded view " + std::to_string(index));
        const a::ExplodedView& view = doc.explodedViews()[index];
        const int fps = static_cast<int>(optionalNumber(options, "fps", 30.0, "options"));
        if (fps < 1 || fps > 240) throw InputError("options.fps must be from 1 to 240");
        val frames = val::array();
        for (double f : a::explodeAnimationFrames(view, fps, optionalBool(options, "assemble", false, "options")))
            frames.call<void>("push", f);
        val out = val::object();
        out.set("frames", frames);
        out.set("duration", view.animation.duration);
        out.set("easing", std::string(a::toString(view.animation.easing)));
        out.set("fullProgress", view.fullProgress());
        return success(out);
    });
}

val asmRemoveExplodedView(std::uint32_t handle, std::uint32_t index) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove exploded view", [&](a::AssemblyDocument& d) { check(d.removeExplodedView(index)); }, false);
        return success(val(true));
    });
}

// ---- geometry

// {params: {linearDeflection, angularDeflection}, skip: [mesh keys the caller has], view, progress}
// -> {meshes: {key: mesh}, occurrences: [{path, pathName, definition, mesh, world, color}]}
// Mesh of a cached level of detail with the geometry types of the cache.
val cachedMeshToJs(const a::GeometryCache& cache, std::size_t level) {
    val mesh = meshToJs(cache.lods[std::min(level, cache.lods.size() - 1)]);
    val faceTypes = val::array();
    for (const std::string& t : cache.faceTypes) faceTypes.call<void>("push", t);
    val edgeTypes = val::array();
    for (const std::string& t : cache.edgeTypes) edgeTypes.call<void>("push", t);
    mesh.set("faceTypes", faceTypes);
    mesh.set("edgeTypes", edgeTypes);
    return mesh;
}

// Mesh of a machined component. Face and edge numbers are those of the definition (the history of
// the features), so picks keep working for mates; faces and edges made by the features get numbers
// past the end of the definition, which no reference accepts.
val machinedMeshToJs(const a::Definition& def, const a::MachinedPart& part, const k::TessellationParams& p) {
    k::Mesh mesh = take(k::tessellate(k::Shape(part.shape), p));
    const k::TopologyIndex own = take(k::TopologyIndex::build(k::Shape(part.shape)));
    std::vector<std::int64_t> faces(own.faces().size(), -1), edges(own.edges().size(), -1);
    auto mapElements = [&](m::ElementKind kind, std::size_t count, std::vector<std::int64_t>& into) {
        for (std::size_t i = 0; i < count; ++i) {
            const TopoDS_Shape element = a::elementAt(*def.topology, kind, static_cast<std::uint32_t>(i));
            if (part.history->IsRemoved(element)) continue;
            const auto& images = part.history->Modified(element);
            std::vector<TopoDS_Shape> targets;
            if (images.IsEmpty()) targets.push_back(element);
            for (const TopoDS_Shape& image : images) targets.push_back(image);
            for (const TopoDS_Shape& t : targets) {
                const auto index = kind == m::ElementKind::Face ? own.faceIndex(t) : own.edgeIndex(t);
                if (index && into[*index] < 0) into[*index] = static_cast<std::int64_t>(i);
            }
        }
    };
    if (def.topology) {
        mapElements(m::ElementKind::Face, def.topology->faces().size(), faces);
        mapElements(m::ElementKind::Edge, def.topology->edges().size(), edges);
    }
    std::int64_t nextFace = def.topology ? static_cast<std::int64_t>(def.topology->faces().size()) : 0;
    std::int64_t nextEdge = def.topology ? static_cast<std::int64_t>(def.topology->edges().size()) : 0;
    for (std::int64_t& f : faces)
        if (f < 0) f = nextFace++;
    for (std::int64_t& e : edges)
        if (e < 0) e = nextEdge++;
    for (k::FaceSpan& s : mesh.faceSpans)
        s.faceIndex = static_cast<decltype(s.faceIndex)>(faces.at(static_cast<std::size_t>(s.faceIndex)));
    for (k::EdgePolyline& poly : mesh.edgePolylines)
        poly.edgeIndex = static_cast<decltype(poly.edgeIndex)>(edges.at(static_cast<std::size_t>(poly.edgeIndex)));
    val out = meshToJs(mesh);
    // Geometry types for the selection filters, by the numbers of the mesh.
    val faceTypes = val::array(), edgeTypes = val::array();
    for (std::size_t i = 0; i < own.faces().size(); ++i)
        faceTypes.set(static_cast<double>(faces[i]), std::string(k::toString(own.faces()[i].surface)));
    for (std::size_t i = 0; i < own.edges().size(); ++i)
        edgeTypes.set(static_cast<double>(edges[i]), std::string(k::toString(own.edges()[i].curve)));
    out.set("faceTypes", faceTypes);
    out.set("edgeTypes", edgeTypes);
    return out;
}

val asmTessellate(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& doc = s.active();
        k::TessellationParams p;
        p.linearDeflection = 0.05;
        p.angularDeflection = 0.25;
        std::set<std::string> skip;
        // lod: meshes of the geometry caches, every level of detail (coarser ones in mesh.lods)
        // with the box of the part; caches are built where missing.
        bool lod = false;
        if (present(options)) {
            const val params = options["params"];
            if (present(params)) {
                p.linearDeflection = optionalNumber(params, "linearDeflection", p.linearDeflection, "params");
                p.angularDeflection = optionalNumber(params, "angularDeflection", p.angularDeflection, "params");
                p.relative = optionalBool(params, "relative", p.relative, "params");
            }
            if (present(options["skip"]))
                for (const val& key : arrayItems(options["skip"], "options.skip")) skip.insert(requireString(key, "options.skip[]"));
            lod = optionalBool(options, "lod", false, "options");
        }
        p.inParallel = bendcore::wasm::threaded();  // BRepMesh on OSD_ThreadPool with pthreads
        p.requireAllFaces = false;
        auto placed = take(placedWith(doc, overridesFromJs(doc, options)));
        val meshes = val::object();
        std::set<a::DefinitionId> done;
        const auto machined = machinedByPath(doc);
        for (const a::PlacedOccurrence& pl : placed) {
            if (const auto own = machined.find(pl.path); own != machined.end()) {
                const std::string key = meshKeyOf(own->second.shape);
                if (!skip.count(key) && !meshes[key].as<bool>())
                    meshes.set(key, machinedMeshToJs(doc.definition(pl.definition), own->second, p));
                continue;
            }
            if (!done.insert(pl.definition).second) continue;
            if (lod) doc.geometryCache(pl.definition);
            const a::Definition& info = doc.definitionInfo(pl.definition);
            std::shared_ptr<const a::GeometryCache> cache =
                info.cache && info.cache->revision == info.revision ? info.cache : nullptr;
            if (cache && (lod || info.deferred)) {
                const std::string key = meshKeyOfDefinition(info);
                if (skip.count(key)) continue;
                val meshJs = cachedMeshToJs(*cache, 0);
                val lods = val::array();
                for (std::size_t i = 1; i < cache->lods.size(); ++i) lods.call<void>("push", cachedMeshToJs(*cache, i));
                meshJs.set("lods", lods);
                const a::CachedProperties& cp = cache->properties;
                val box = val::array();
                for (double v : {cp.min[0], cp.min[1], cp.min[2], cp.max[0], cp.max[1], cp.max[2]}) box.call<void>("push", v);
                meshJs.set("box", box);
                meshes.set(key, meshJs);
                continue;
            }
            const a::Definition& def = doc.definition(pl.definition);
            if (def.shape.IsNull()) continue;
            const std::string key = meshKeyOfDefinition(def);
            if (skip.count(key)) continue;
            val meshJs = meshToJs(take(k::tessellate(k::Shape(def.shape), p)));
            // Geometry types of the faces and edges (selection filters).
            if (def.topology) {
                val faceTypes = val::array();
                for (const k::FaceInfo& f : def.topology->faces()) faceTypes.call<void>("push", std::string(k::toString(f.surface)));
                val edgeTypes = val::array();
                for (const k::EdgeInfo& e : def.topology->edges()) edgeTypes.call<void>("push", std::string(k::toString(e.curve)));
                meshJs.set("faceTypes", faceTypes);
                meshJs.set("edgeTypes", edgeTypes);
            }
            meshes.set(key, meshJs);
        }
        val out = val::object();
        out.set("meshes", meshes);
        out.set("occurrences", placedToJs(doc, placed));
        return success(out);
    });
}

// ---- large assemblies (docs/assembly/LARGE_ASSEMBLIES.md)

a::SimplifyRules rulesFromJs(const val& v) {
    a::SimplifyRules r;
    if (!present(v)) return r;
    r.minSize = optionalNumber(v, "minSize", 0.0, "rules");
    r.excludeFasteners = optionalBool(v, "fasteners", false, "rules");
    r.excludeInternal = optionalBool(v, "internal", false, "rules");
    for (auto [key, list] : {std::make_pair("exclude", &r.exclude), std::make_pair("keep", &r.keep)}) {
        if (!present(v[key])) continue;
        for (const val& path : arrayItems(v[key], key)) list->push_back(pathFromJs(path, key));
    }
    return r;
}

val pathsToJs(const std::vector<std::vector<std::uint32_t>>& paths) {
    val out = val::array();
    for (const auto& p : paths) out.call<void>("push", idArray(p));
    return out;
}

val rulesToJs(const a::SimplifyRules& r) {
    val out = val::object();
    out.set("minSize", r.minSize);
    out.set("fasteners", r.excludeFasteners);
    out.set("internal", r.excludeInternal);
    out.set("exclude", pathsToJs(r.exclude));
    out.set("keep", pathsToJs(r.keep));
    return out;
}

val exclusionsToJs(const std::vector<a::Exclusion>& list) {
    val out = val::array();
    for (const a::Exclusion& e : list) {
        val x = val::object();
        x.set("path", idArray(e.path));
        x.set("reason", std::string(a::toString(e.reason)));
        out.call<void>("push", x);
    }
    return out;
}

val asmLoadWith(std::string json, val options) {
    return guarded([&] {
        a::LoadOptions o = memoryLoadOptions();
        if (present(options)) o.lightweight = optionalBool(options, "lightweight", false, "options");
        a::LoadedAssembly loaded = take(a::AssemblyDocument::fromJson(json, o));
        val out = val::object();
        out.set("report", loadReportToJs(loaded.report));
        out.set("handle", addSession(std::move(loaded.document)));
        return success(out);
    });
}

// Parses every deferred B-rep of the document.
val asmLoadGeometry(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        check(s.active().loadGeometry());
        return success(val(true));
    });
}

// Parts whose B-rep is not parsed yet (cheap: the page refreshes its counter after a pick).
val asmPendingGeometry(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) { return success(val(static_cast<double>(s.active().pendingGeometry()))); });
}

// {name, rules} adds; {id, name, rules} changes.
val asmSetRepresentation(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        a::SimplifiedRepresentation r;
        r.id = present(spec["id"]) ? static_cast<std::uint32_t>(requireInt(spec["id"], "representation.id")) : 0;
        r.name = optionalString(spec, "name", "", "representation");
        r.rules = rulesFromJs(spec["rules"]);
        std::uint32_t id = r.id;
        edit(s, "Representation", [&](a::AssemblyDocument& d) {
            if (r.id) check(d.updateRepresentation(r));
            else id = take(d.addRepresentation(r));
        }, false);
        return success(val(static_cast<double>(id)));
    });
}

val asmRemoveRepresentation(std::uint32_t handle, std::uint32_t id) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove representation", [&](a::AssemblyDocument& d) { check(d.removeRepresentation(id)); }, false);
        return success(val(true));
    });
}

val asmEvaluateRules(std::uint32_t handle, val rules) {
    return withSession(handle, [&](Session& s) {
        return success(exclusionsToJs(take(a::evaluateRules(s.active(), rulesFromJs(rules)))));
    });
}

a::ShrinkwrapOptions shrinkwrapOptionsFromJs(const val& v) {
    a::ShrinkwrapOptions o;
    if (!present(v)) return o;
    o.rules = rulesFromJs(v["rules"]);
    o.minFeature = optionalNumber(v, "minFeature", 0.0, "options");
    o.removeInvisible = optionalBool(v, "removeInvisible", true, "options");
    return o;
}

// Envelope of a top-level subassembly or part: a new part at its place, the original suppressed.
val asmShrinkwrap(std::uint32_t handle, std::uint32_t occurrence, val options) {
    return withSession(handle, [&](Session& s) {
        const a::ShrinkwrapOptions o = shrinkwrapOptionsFromJs(options);
        a::ShrinkwrapReplacement r;
        edit(s, "Shrinkwrap", [&](a::AssemblyDocument& d) { r = take(a::replaceWithShrinkwrap(d, occurrence, o)); });
        val out = val::object();
        out.set("occurrence", static_cast<double>(r.occurrence));
        out.set("volume", r.result.volume);
        out.set("bodies", static_cast<double>(r.result.bodies));
        out.set("solids", static_cast<double>(r.result.solids));
        out.set("facesBefore", static_cast<double>(r.result.facesBefore));
        out.set("facesAfter", static_cast<double>(r.result.facesAfter));
        out.set("featuresRemoved", static_cast<double>(r.result.featuresRemoved));
        out.set("excluded", exclusionsToJs(r.result.excluded));
        return success(out);
    });
}

// Wraps the source of a shell again with the recorded options; the shell keeps its occurrences and mates.
val asmUpdateShrinkwrap(std::uint32_t handle, std::uint32_t definition) {
    return withSession(handle, [&](Session& s) {
        a::ShrinkwrapUpdate r;
        edit(s, "Update shrinkwrap", [&](a::AssemblyDocument& d) { r = take(a::updateShrinkwrap(d, definition)); });
        val out = val::object();
        out.set("definition", static_cast<double>(r.definition));
        out.set("volume", r.result.volume);
        out.set("bodies", static_cast<double>(r.result.bodies));
        out.set("solids", static_cast<double>(r.result.solids));
        out.set("facesBefore", static_cast<double>(r.result.facesBefore));
        out.set("facesAfter", static_cast<double>(r.result.facesAfter));
        out.set("featuresRemoved", static_cast<double>(r.result.featuresRemoved));
        out.set("replace", replaceReportToJs(r.replace));
        return success(out);
    });
}

val asmExportSupplierStep(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::SupplierOptions o;
        if (present(options)) {
            o.rules = rulesFromJs(options["rules"]);
            o.minFeature = optionalNumber(options, "minFeature", 0.0, "options");
        }
        const a::SupplierExport r = take(a::exportSupplierStep(s.active(), o));
        val out = val::object();
        out.set("step", r.step);
        out.set("parts", static_cast<double>(r.parts));
        out.set("definitions", static_cast<double>(r.definitions));
        out.set("featuresRemoved", static_cast<double>(r.featuresRemoved));
        out.set("excluded", exclusionsToJs(r.excluded));
        return success(out);
    });
}

// World placements only (drag, exploded view slider): {view, progress}.
val asmPlacements(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& doc = s.active();
        return success(placedToJs(doc, take(placedWith(doc, overridesFromJs(doc, options)))));
    });
}

// Element of a placed part: {kind, index, geometry type, name, entity (world)}.
val asmElement(std::uint32_t handle, val ref) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& doc = s.active();
        const a::GeometryRef r = refFromJs(ref, "ref");
        const a::Occurrence* leaf = doc.findOccurrence(r.path.back());
        if (!leaf) throw InputError("unknown occurrence " + std::to_string(r.path.back()));
        const a::Definition& def = doc.definition(leaf->definition);
        if (def.kind != a::DefinitionKind::Part || !def.topology) throw InputError("the path does not end at a part");
        val out = val::object();
        out.set("path", idArray(r.path));
        out.set("kind", std::string(kindName(r.element.kind)));
        std::uint32_t index = 0;
        if (r.element.index) index = *r.element.index;
        else if (def.elementMap) {
            auto i = def.elementMap->find(r.element.kind, r.element.name);
            if (!i) throw InputError("no element named '" + r.element.name + "'");
            index = static_cast<std::uint32_t>(*i);
        } else {
            throw InputError("the part has no element map: use an index");
        }
        if (index >= a::elementCount(*def.topology, r.element.kind)) throw InputError("element index out of range");
        out.set("index", index);
        if (r.element.kind == m::ElementKind::Face)
            out.set("geometry", std::string(k::toString(def.topology->faces()[index].surface)));
        else if (r.element.kind == m::ElementKind::Edge)
            out.set("geometry", std::string(k::toString(def.topology->edges()[index].curve)));
        else
            out.set("geometry", std::string("Point"));
        if (def.elementMap && index < def.elementMap->count(r.element.kind))
            out.set("name", def.elementMap->record(r.element.kind, index).name);
        else
            out.set("name", val::null());
        a::GeometryRef withIndex = r;
        withIndex.element.index = index;
        auto entity = doc.worldEntity(withIndex);
        if (entity) out.set("entity", entityToJs(entity.value()));
        else {
            out.set("entity", val::null());
            out.set("entityError", entity.error().message);
        }
        return success(out);
    });
}

// B-rep element of a placed part in world coordinates (the part's shape moved by the occurrence's
// placement), for measurements. ref {path, kind, index}.
TopoDS_Shape worldElement(const a::AssemblyDocument& doc, const val& ref, const std::string& what) {
    const a::GeometryRef r = refFromJs(ref, what);
    if (!r.element.index) throw InputError(what + " needs an index");
    const a::Occurrence* leaf = doc.findOccurrence(r.path.back());
    if (!leaf) throw InputError("unknown occurrence " + std::to_string(r.path.back()));
    const a::Definition& def = doc.definition(leaf->definition);
    if (def.kind != a::DefinitionKind::Part || !def.topology) throw InputError(what + ": the path does not end at a part");
    const std::uint32_t index = *r.element.index;
    if (index >= a::elementCount(*def.topology, r.element.kind)) throw InputError(what + ": element index out of range");
    TopoDS_Shape shape;
    if (r.element.kind == m::ElementKind::Face) shape = def.topology->faces()[index].face;
    else if (r.element.kind == m::ElementKind::Edge) shape = def.topology->edges()[index].edge;
    else shape = def.topology->vertices()[index].vertex;
    auto world = doc.worldPlacement(r.path);
    if (!world) throw InputError(what + ": " + world.error().message);
    return shape.Moved(a::toLocation(world.value()));
}

// ------------------------------------------------------------------ saved sections and measurements

val savedSectionToJs(const a::AssemblyDocument& doc, const bendcore::modeling::SavedSection& e) {
    val o = val::object();
    o.set("id", e.id);
    o.set("name", e.name);
    o.set("plane", std::string(bendcore::modeling::toString(e.axis)));
    o.set("offset", e.offset);
    o.set("flip", e.flip);
    o.set("visible", e.visible);
    auto plane = doc.sectionPlane(e.id);
    if (plane) {
        val origin = val::array(), normal = val::array();
        for (int k = 0; k < 3; ++k) {
            origin.call<void>("push", plane.value().origin[k]);
            normal.call<void>("push", plane.value().normal[k]);
        }
        o.set("origin", origin);
        o.set("normal", normal);
    }
    return o;
}

val savedMeasurementToJs(const a::AssemblyMeasurementInfo& i) {
    val o = val::object();
    o.set("id", i.saved.id);
    o.set("label", i.saved.label);
    o.set("type", std::string(bendcore::modeling::toString(i.saved.type)));
    o.set("unit", i.unit);
    o.set("value", i.value);
    o.set("diameter", i.diameter);
    o.set("dangling", i.dangling);
    o.set("reason", i.reason);
    val pts = val::array();
    for (const k::Point3& p : i.points) {
        val v = val::array();
        for (int c = 0; c < 3; ++c) v.call<void>("push", p[c]);
        pts.call<void>("push", v);
    }
    o.set("points", pts);
    o.set("a", refToJs(i.saved.a));
    o.set("b", i.saved.b ? refToJs(*i.saved.b) : val::null());
    return o;
}

bendcore::modeling::SavedSection sectionFromJs(const val& spec, const bendcore::modeling::SavedSection& base) {
    namespace bm = bendcore::modeling;
    if (!isObject(spec)) throw InputError("section spec must be an object");
    bm::SavedSection s = base;
    if (present(spec["name"])) s.name = requireString(spec["name"], "spec.name");
    if (present(spec["plane"])) {
        const auto axis = bm::sectionAxisFromString(requireString(spec["plane"], "spec.plane"));
        if (!axis) throw InputError("spec.plane must be 'X', 'Y' or 'Z'");
        s.axis = *axis;
    }
    if (present(spec["offset"])) {
        if (!spec["offset"].isNumber()) throw InputError("spec.offset must be a number");
        s.offset = spec["offset"].as<double>();
    }
    s.flip = optionalBool(spec, "flip", s.flip, "spec");
    s.visible = optionalBool(spec, "visible", s.visible, "spec");
    return s;
}

// spec {name?, plane: 'X'|'Y'|'Z', offset (mm, world), flip?, visible?} -> id; one undo step.
val asmAddSection(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        std::string id;
        edit(s, "Add section", [&](a::AssemblyDocument& d) { id = take(d.addSection(sectionFromJs(spec, {}))); }, false);
        return success(val(id));
    });
}

val asmEditSection(std::uint32_t handle, val idValue, val edits) {
    return withSession(handle, [&](Session& s) {
        const std::string id = requireString(idValue, "id");
        edit(s, "Edit section", [&](a::AssemblyDocument& d) {
            for (const auto& e : d.sections())
                if (e.id == id) return check(d.editSection(id, sectionFromJs(edits, e)));
            throw InputError("no section '" + id + "'");
        }, false);
        return success(val(true));
    });
}

val asmRemoveSection(std::uint32_t handle, val id) {
    return withSession(handle, [&](Session& s) {
        const std::string name = requireString(id, "id");
        edit(s, "Remove section", [&](a::AssemblyDocument& d) { check(d.removeSection(name)); }, false);
        return success(val(true));
    });
}

// spec {type, a: {path, kind, index}, b?, label?} (world elements, as asmMeasure) -> id.
val asmAddMeasurement(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const auto type = bendcore::modeling::measurementTypeFromString(requireString(spec["type"], "spec.type"));
        if (!type) throw InputError("spec.type must be distance, angle, radius, area or length");
        const a::GeometryRef first = refFromJs(spec["a"], "spec.a");
        std::optional<a::GeometryRef> second;
        if (bendcore::modeling::measurementOperands(*type) == 2) second = refFromJs(spec["b"], "spec.b");
        const std::string label = present(spec["label"]) ? requireString(spec["label"], "spec.label") : std::string();
        std::string id;
        edit(s, "Add measurement", [&](a::AssemblyDocument& d) { id = take(d.addMeasurement(*type, first, second, label)); }, false);
        return success(val(id));
    });
}

val asmRemoveMeasurement(std::uint32_t handle, val id) {
    return withSession(handle, [&](Session& s) {
        const std::string name = requireString(id, "id");
        edit(s, "Remove measurement", [&](a::AssemblyDocument& d) { check(d.removeMeasurement(name)); }, false);
        return success(val(true));
    });
}

val asmSetMeasurementLabel(std::uint32_t handle, val id, val label) {
    return withSession(handle, [&](Session& s) {
        const std::string name = requireString(id, "id");
        const std::string text = requireString(label, "label");
        edit(s, "Rename measurement", [&](a::AssemblyDocument& d) { check(d.setMeasurementLabel(name, text)); }, false);
        return success(val(true));
    });
}

// Measurement between elements of placed parts, world coordinates (analysis_common.hpp): spec
// {type: distance | angle | length | area | radius, a: {path, kind, index}, b: {path, kind, index}};
// a distance element may be a point on a reference mesh {kind: 'mesh', mesh: id, triangle, point}.
val asmMeasure(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        namespace wa = bendcore::wasm_analysis;
        const a::AssemblyDocument& doc = s.active();
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string type = requireString(spec["type"], "spec.type");
        auto plain = [&]() -> k::Result<val> {
            const TopoDS_Shape first = worldElement(doc, spec["a"], "spec.a");
            if (type == "length" || type == "area" || type == "radius") return wa::measureShapes(type, first, nullptr);
            const TopoDS_Shape second = worldElement(doc, spec["b"], "spec.b");
            return wa::measureShapes(type, first, &second);
        };
        auto lookup = [&doc](const val& key) -> k::Result<std::shared_ptr<const k::TriangleMesh>> {
            if (!key.isNumber()) return k::Error{k::ErrorCode::InvalidInput, "mesh must be a reference mesh id"};
            auto m = doc.worldReferenceMesh(static_cast<a::ReferenceMeshId>(key.as<double>()));
            if (!m) return m.error();
            return std::make_shared<const k::TriangleMesh>(std::move(m).value());
        };
        auto element = [&](const val& ref, const std::string& what) -> k::Result<TopoDS_Shape> {
            return worldElement(doc, ref, what);
        };
        auto r = wa::measureWithMeshes(spec, lookup, element, plain);
        if (!r) return failure(r.error());
        return success(r.value());
    });
}

// Section of the whole assembly by the plane {origin, normal}: every placed part (its shape in the
// world frame) is cut by the kernel (sectionByPlane); {area, polylines, parts}. `area` is the sum of
// the part sections (overlapping parts are counted twice), `parts` the number of cut parts.
val asmSection(std::uint32_t handle, val plane, double deflection, val options) {
    return withSession(handle, [&](Session& s) {
        namespace wa = bendcore::wasm_analysis;
        const a::AssemblyDocument& doc = s.active();
        const auto placed = take(placedWith(doc, overridesFromJs(doc, options)));
        double area = 0.0;
        std::uint32_t cut = 0;
        val lines = val::array();
        for (const a::PlacedOccurrence& pl : placed) {
            if (pl.shape.IsNull() || pl.skeleton) continue;
            auto r = wa::sectionShape(k::Shape(pl.shape), plane, deflection);
            if (!r) return failure(r.error());
            const double a1 = r.value()["area"].as<double>();
            const val polylines = r.value()["polylines"];
            const unsigned n = polylines["length"].as<unsigned>();
            if (n > 0) ++cut;
            area += a1;
            for (unsigned i = 0; i < n; ++i) lines.call<void>("push", polylines[i]);
        }
        val out = val::object();
        out.set("area", area);
        out.set("polylines", lines);
        out.set("parts", cut);
        return success(out);
    });
}

// ------------------------------------------------------------------ reference meshes

// spec {fileName, data: Uint8Array, format?, name?, unit?, placement?} -> mesh id. Not a part:
// no BOM, mass, interference or mates; one history step without solving.
val asmInsertMesh(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string fileName = optionalString(spec, "fileName", "", "spec");
        k::MeshFileFormat format = k::MeshFileFormat::Stl;
        if (present(spec["format"])) {
            const auto f = k::meshFileFormatFromString(requireString(spec["format"], "spec.format"));
            if (!f) throw InputError("spec.format must be 'stl' or '3mf'");
            format = *f;
        } else {
            const auto f = k::meshFileFormatOfName(fileName);
            if (!f) throw InputError("mesh file '" + fileName + "' is neither .stl, .3mf nor .obj");
            format = *f;
        }
        std::string data;
        try {
            data = bendcore::wasm_exchange::bytesFromJs(spec["data"], "spec.data");
        } catch (const bendcore::wasm_exchange::OptionError& e) {
            throw InputError(e.what());
        }
        const std::string name = optionalString(spec, "name", "", "spec");
        const std::string unit = optionalString(spec, "unit", "mm", "spec");
        const a::Transform placement = transformFromJs(spec["placement"], "spec.placement");
        a::ReferenceMeshId id = 0;
        edit(s, "Insert mesh", [&](a::AssemblyDocument& d) {
            auto r = d.addReferenceMesh(name, fileName, format, std::move(data), unit, placement);
            if (!r) throw KernelFailure{r.error()};
            id = r.value();
        }, false);
        return success(val(static_cast<double>(id)));
    });
}

// changes {name?, unit?, placement?, visible?, opacity?}: one history step.
val asmSetMesh(std::uint32_t handle, std::uint32_t id, val changes) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(changes)) throw InputError("changes must be an object");
        const std::string label = present(changes["placement"]) ? "Move mesh" : "Edit mesh";
        edit(s, label, [&](a::AssemblyDocument& d) {
            const a::ReferenceMeshComponent* m = d.findReferenceMesh(id);
            if (!m) throw InputError("no reference mesh " + std::to_string(id));
            if (present(changes["name"])) check(d.setReferenceMeshName(id, requireString(changes["name"], "changes.name")));
            if (present(changes["unit"])) check(d.setReferenceMeshUnit(id, requireString(changes["unit"], "changes.unit")));
            if (present(changes["placement"]))
                check(d.setReferenceMeshPlacement(id, transformFromJs(changes["placement"], "changes.placement")));
            if (present(changes["visible"]) || present(changes["opacity"])) {
                m = d.findReferenceMesh(id);
                check(d.setReferenceMeshDisplay(id, optionalBool(changes, "visible", m->visible, "changes"),
                                                optionalNumber(changes, "opacity", m->opacity, "changes")));
            }
        }, false);
        return success(val(true));
    });
}

val asmRemoveMesh(std::uint32_t handle, std::uint32_t id) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove mesh", [&](a::AssemblyDocument& d) { check(d.removeReferenceMesh(id)); }, false);
        return success(val(true));
    });
}

// World mesh for display: {positions, indices}.
val asmMeshGeometry(std::uint32_t handle, std::uint32_t id) {
    return withSession(handle, [&](Session& s) {
        auto m = s.active().worldReferenceMesh(id);
        if (!m) return failure(m.error());
        return success(bendcore::wasm_analysis::meshToJs(m.value()));
    });
}

// Section of the world mesh by {origin, normal}: {area, length, polylines, closed}.
val asmMeshSection(std::uint32_t handle, std::uint32_t id, val plane) {
    return withSession(handle, [&](Session& s) {
        auto m = s.active().worldReferenceMesh(id);
        if (!m) return failure(m.error());
        auto r = bendcore::wasm_analysis::sectionMeshJs(m.value(), plane);
        if (!r) return failure(r.error());
        return success(r.value());
    });
}

val asmInterference(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        a::InterferenceOptions o;
        if (present(options)) {
            o.reportTouching = optionalBool(options, "reportTouching", true, "options");
            o.includeSameTopLevel = optionalBool(options, "includeSameTopLevel", true, "options");
            o.volumeTolerance = optionalNumber(options, "volumeTolerance", o.volumeTolerance, "options");
            o.contactTolerance = optionalNumber(options, "contactTolerance", o.contactTolerance, "options");
            o.parallelPairs = optionalBool(options, "parallelPairs", true, "options");
            // Level 2 (docs/assembly/ANALYSIS.md, section 4): off unless asked.
            o.fastenerFilter = optionalBool(options, "fastenerFilter", false, "options");
            o.threadDepthRatio = optionalNumber(options, "threadDepthRatio", o.threadDepthRatio, "options");
            o.separateCoincidentFaces = optionalBool(options, "separateCoincidentFaces", false, "options");
            o.coincidentAreaTolerance = optionalNumber(options, "coincidentAreaTolerance", o.coincidentAreaTolerance, "options");
            o.sortByVolume = optionalBool(options, "sortByVolume", false, "options");
            if (present(options["fastenerDefinitions"])) o.fastenerDefinitions = idList(options["fastenerDefinitions"], "options.fastenerDefinitions");
        }
        const a::InterferenceReport r = take(a::checkInterference(s.active(), o));
        val parts = val::array();
        for (const a::PlacedOccurrence& p : r.parts) {
            val x = val::object();
            x.set("path", idArray(p.path));
            x.set("pathName", p.pathName);
            x.set("definition", static_cast<double>(p.definition));
            x.set("fastener", p.fastener);
            parts.call<void>("push", x);
        }
        val pairs = val::array();
        for (const a::InterferencePair& p : r.pairs) {
            val x = val::object();
            x.set("a", static_cast<double>(p.a));
            x.set("b", static_cast<double>(p.b));
            const char* kind = "touching";
            switch (p.kind) {
                case a::ContactKind::Interference: kind = "interference"; break;
                case a::ContactKind::Touching: kind = "touching"; break;
                case a::ContactKind::FastenerThread: kind = "fastenerThread"; break;
                case a::ContactKind::CoincidentFaces: kind = "coincidentFaces"; break;
            }
            x.set("kind", std::string(kind));
            x.set("volume", p.volume);
            x.set("distance", p.distance);
            x.set("coincidentArea", p.coincidentArea);
            pairs.call<void>("push", x);
        }
        val out = val::object();
        out.set("parts", parts);
        out.set("pairs", pairs);
        out.set("totalPairs", static_cast<double>(r.totalPairs));
        out.set("candidatePairs", static_cast<double>(r.candidatePairs));
        out.set("totalVolume", r.totalVolume);
        out.set("fastenerVolume", r.fastenerVolume);
        return success(out);
    });
}

val asmBom(std::uint32_t handle, std::string mode) {
    return withSession(handle, [&](Session& s) {
        a::Bom bom;
        if (mode == "flat") bom = take(a::flatBom(s.active()));
        else if (mode == "structured") bom = take(a::structuredBom(s.active()));
        else throw InputError("BOM mode must be 'flat' or 'structured'");
        val rows = val::array();
        for (const a::BomRow& r : bom.rows) rows.call<void>("push", bomRowToJs(r));
        val out = val::object();
        out.set("rows", rows);
        out.set("totalMass", bom.totalMass ? val(*bom.totalMass) : val::null());
        out.set("totalVolume", bom.totalVolume);
        out.set("totalParts", bom.totalParts);
        val materials = val::array();
        for (const a::StockTotal& t : take(a::stockTotals(s.active()))) {
            val m = val::object();
            m.set("profile", t.profile);
            m.set("material", t.material);
            m.set("length", t.length);
            m.set("pieces", t.pieces);
            m.set("mass", t.mass);
            materials.call<void>("push", m);
        }
        out.set("materials", materials);
        return success(out);
    });
}

// ---- frames (docs/assembly/FRAMES_IN_ASSEMBLY.md)

// The frame part document of the spec, rebuilt.
m::PartDocument framePart(const std::string& text) {
    auto doc = m::PartDocument::fromJson(text, registry());
    if (!doc) throw KernelFailure(doc.error());
    doc.value().rebuild();
    return std::move(doc).value();
}

// {data: part document text, name?, components?, source?, placement?} -> {occurrence, members, definitions, state}.
val asmInsertFrame(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string text = requireString(spec["data"], "spec.data");
        const m::PartDocument part = framePart(text);
        a::frames::FrameOptions options;
        options.name = optionalString(spec, "name", "", "spec");
        options.components = optionalBool(spec, "components", true, "spec");
        options.source = optionalString(spec, "source", "", "spec");
        if (present(spec["placement"])) options.placement = transformFromJs(spec["placement"], "spec.placement");
        a::frames::FrameInsertResult built;
        edit(s, "Insert frame", [&](a::AssemblyDocument& d) { built = take(a::frames::insertFrame(d, part, text, options)); });
        val out = val::object();
        out.set("occurrence", static_cast<double>(built.occurrence));
        out.set("members", built.members);
        out.set("definitions", built.definitions);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// {occurrence, data: part document text} -> {state}: rebuilds the components from the changed frame part.
val asmUpdateFrame(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::OccurrenceId occurrence = requireId(spec["occurrence"], "spec.occurrence");
        const std::string text = requireString(spec["data"], "spec.data");
        const m::PartDocument part = framePart(text);
        edit(s, "Update frame", [&](a::AssemblyDocument& d) { take(a::frames::updateFrame(d, occurrence, part, text)); });
        val out = val::object();
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// ---- assembly configurations (docs/assembly/ASSEMBLY_DOCUMENT.md, section 8.2)

a::AssemblyColumnKind columnKindFromJs(const val& v, const std::string& what) {
    const std::string text = requireString(v, what);
    const auto k = a::assemblyColumnKindFromString(text);
    if (!k) throw InputError(what + ": unknown column kind '" + text + "' (suppression, configuration, mateValue, fixed, placement, color, patternCount, featureSuppression, featureParameter)");
    return *k;
}

val configurationListToJs(const std::vector<ConfigurationEntry>& list) {
    val out = val::array();
    for (const ConfigurationEntry& c : list) {
        val e = val::object();
        e.set("designation", c.designation);
        e.set("fullDesignation", c.fullDesignation);
        e.set("name", c.name);
        out.call<void>("push", e);
    }
    return out;
}

// {columns: [{kind, target, label, title, unit?, options}], rows: [{designation, fullDesignation,
// name, cells}], active, base: [...], designation}
val configurationTableToJs(const a::AssemblyDocument& doc, const a::AssemblyConfigurationTable& t,
                           const std::vector<std::string>& base) {
    val out = val::object();
    val cols = val::array();
    for (const a::AssemblyConfigurationColumn& c : t.columns) {
        val x = val::object();
        x.set("kind", std::string(a::toString(c.kind)));
        x.set("target", static_cast<double>(c.target));
        x.set("title", a::configurationColumnTitle(doc, c));
        val options = val::array();
        if (c.kind == a::AssemblyColumnKind::MateValue) {
            const a::DocumentMate* mt = doc.findMate(c.target);
            x.set("label", !mt ? std::string()
                               : mt->spec.name.empty() ? mateTypeName(mt->spec.type) + " " + std::to_string(mt->id)
                                                       : mt->spec.name);
            x.set("unit", std::string(!mt                                   ? ""
                                      : mt->spec.type == a::MateType::Angle ? "deg"
                                      : mt->spec.type == a::MateType::Gear  ? "ratio"
                                                                            : "mm"));
        } else if (c.kind == a::AssemblyColumnKind::PatternCount) {
            x.set("label", "#" + std::to_string(c.target));
            x.set("unit", std::string());
        } else if (c.kind == a::AssemblyColumnKind::FeatureSuppression ||
                   c.kind == a::AssemblyColumnKind::FeatureParameter) {
            const std::string id = a::assemblyFeatureId(c.target);
            std::string label = id;
            for (const a::AssemblyFeature& f : doc.assemblyFeatures())
                if (f.id == id && !f.name.empty()) label = f.name;
            x.set("label", label);
            if (c.kind == a::AssemblyColumnKind::FeatureParameter) x.set("parameter", c.parameter);
            x.set("unit", std::string(c.kind != a::AssemblyColumnKind::FeatureParameter ? ""
                                      : c.parameter == "headAngle"                      ? "deg"
                                                                                        : "mm"));
        } else {
            const a::Occurrence* o = doc.findOccurrence(c.target);
            x.set("label", o ? o->name : std::string());
            x.set("unit", std::string());
            if (c.kind == a::AssemblyColumnKind::Configuration && o) {
                const a::Definition& d = doc.definitionInfo(o->definition);
                const std::string path = a::splitConfigurationSource(d.source).first;
                if (d.kind == a::DefinitionKind::Part) {
                    auto it = partSources().find(path);
                    if (it != partSources().end()) {
                        std::vector<ConfigurationEntry> list;
                        for (std::size_t i = 0; i < it->second.configurations.size(); ++i)
                            list.push_back({it->second.configurations[i].first, it->second.configurations[i].second,
                                            it->second.names[i]});
                        options = configurationListToJs(list);
                    }
                } else if (const auto* list = subassemblyConfigurations(path)) {
                    options = configurationListToJs(*list);
                }
            }
        }
        x.set("options", options);
        cols.call<void>("push", x);
    }
    out.set("columns", cols);
    val rows = val::array();
    for (std::size_t r = 0; r < t.rows.size(); ++r) {
        val x = val::object();
        x.set("designation", t.rows[r].designation);
        x.set("fullDesignation", a::fullDesignation(t, r, doc.definitionInfo(doc.root()).properties.designation));
        x.set("name", t.rows[r].name);
        val cells = val::array();
        for (const std::string& c : t.rows[r].cells) cells.call<void>("push", c);
        x.set("cells", cells);
        rows.call<void>("push", x);
    }
    out.set("rows", rows);
    out.set("active", t.active);
    val b = val::array();
    for (const std::string& c : base) b.call<void>("push", c);
    out.set("base", b);
    out.set("designation", doc.configurationProperties().designation);
    return out;
}

a::AssemblyConfigurationTable configurationTableFromJs(const val& v) {
    if (!isObject(v)) throw InputError("table must be an object");
    a::AssemblyConfigurationTable t;
    if (present(v["columns"])) {
        for (const val& c : arrayItems(v["columns"], "table.columns")) {
            if (!isObject(c)) throw InputError("table.columns[] must be objects");
            t.columns.push_back(
                {columnKindFromJs(c["kind"], "table.columns[].kind"), requireId(c["target"], "table.columns[].target"),
                 optionalString(c, "parameter", "", "table.columns[]")});
        }
    }
    if (present(v["rows"])) {
        for (const val& r : arrayItems(v["rows"], "table.rows")) {
            if (!isObject(r)) throw InputError("table.rows[] must be objects");
            a::AssemblyConfiguration row;
            row.designation = requireString(r["designation"], "table.rows[].designation");
            row.name = optionalString(r, "name", "", "table.rows[]");
            for (const val& cell : arrayItems(r["cells"], "table.rows[].cells"))
                row.cells.push_back(requireString(cell, "table.rows[].cells[]"));
            t.rows.push_back(std::move(row));
        }
    }
    t.active = optionalString(v, "active", "", "table");
    return t;
}

val activationToJs(const a::ConfigurationActivation& r) {
    val out = val::object();
    out.set("designation", r.designation);
    out.set("fullDesignation", r.fullDesignation);
    out.set("excluded", idArray(r.excluded));
    val disabled = val::array();
    for (const auto& [mate, occ] : r.disabledMates) {
        val x = val::object();
        x.set("mate", static_cast<double>(mate));
        x.set("occurrence", static_cast<double>(occ));
        disabled.call<void>("push", x);
    }
    out.set("disabledMates", disabled);
    val broken = val::array();
    for (const auto& [occ, rep] : r.replaced)
        for (const auto& [mate, why] : rep.broken) {
            val x = val::object();
            x.set("mate", static_cast<double>(mate));
            x.set("occurrence", static_cast<double>(occ));
            x.set("reason", why);
            broken.call<void>("push", x);
        }
    out.set("brokenMates", broken);
    out.set("solve", r.solve ? solveReportToJs(*r.solve) : val::null());
    return out;
}

val asmConfigurations(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& d = s.active();
        return success(configurationTableToJs(d, d.configurationTable(), d.configurationBase()));
    });
}

// Whole table in one history step: the document returns to the base values, then table.active
// is applied and solved.
val asmSetConfigurationTable(std::uint32_t handle, val table) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        check(s.history.setConfigurationTable(configurationTableFromJs(table), memoryLoadOptions()));
        return success(val(true));
    });
}

// Makes a configuration active ("" — base values); one history step.
val asmActivateConfiguration(std::uint32_t handle, std::string designation) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        return success(activationToJs(take(s.history.activateConfiguration(designation, memoryLoadOptions()))));
    });
}

// {decimal?: '.' | ',', bom?: boolean} → CSV text of the current table.
val asmConfigurationsToCsv(std::uint32_t handle, val options) {
    return withSession(handle, [&](Session& s) {
        const std::string decimal = isObject(options) ? optionalString(options, "decimal", ".", "options") : ".";
        if (decimal != "." && decimal != ",") throw InputError("options.decimal must be '.' or ','");
        const bool bom = isObject(options) ? optionalBool(options, "bom", true, "options") : true;
        const a::AssemblyDocument& d = s.active();
        return success(val(a::configurationTableToCsv(d, d.configurationTable(), decimal[0], bom)));
    });
}

// Parses CSV against the document (names of components and mates); the table is not applied:
// the result goes to setConfigurationTable. Active — the current one if the CSV still has it.
val asmConfigurationsFromCsv(std::uint32_t handle, std::string csv) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& d = s.active();
        a::AssemblyConfigurationTable t = take(a::configurationTableFromCsv(d, csv));
        t.active = d.activeConfiguration();
        if (!t.rowOf(t.active)) t.active.clear();
        const auto current = d.configurationTable();
        const auto currentBase = d.configurationBase();
        std::vector<std::string> base;
        for (const auto& c : t.columns) {
            const auto k = current.columnOf(c);
            base.push_back(k ? currentBase[*k] : std::string());
        }
        return success(configurationTableToJs(d, t, base));
    });
}

// XLSX of the table (Uint8Array): the same columns as the CSV.
val asmConfigurationsToXlsx(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& d = s.active();
        return success(ex::bytesToJs(take(a::configurationTableToXlsx(d, d.configurationTable()))));
    });
}

// XLSX (Uint8Array) → table (not applied), as asmConfigurationsFromCsv.
val asmConfigurationsFromXlsx(std::uint32_t handle, val bytes) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& d = s.active();
        a::AssemblyConfigurationTable t =
            take(a::configurationTableFromXlsx(d, bendcore::wasm_exchange::bytesFromJs(bytes, "XLSX bytes")));
        t.active = d.activeConfiguration();
        if (!t.rowOf(t.active)) t.active.clear();
        const auto current = d.configurationTable();
        const auto currentBase = d.configurationBase();
        std::vector<std::string> base;
        for (const auto& c : t.columns) {
            const auto k = current.columnOf(c);
            base.push_back(k ? currentBase[*k] : std::string());
        }
        return success(configurationTableToJs(d, t, base));
    });
}

val configurationBomRowToJs(const a::ConfigurationBomRow& r) {
    val x = val::object();
    x.set("definition", static_cast<double>(r.definition));
    x.set("kind", std::string(r.kind == a::DefinitionKind::Part ? "part" : "assembly"));
    x.set("designation", r.designation);
    x.set("name", r.name);
    x.set("material", r.material);
    val q = val::array();
    for (int n : r.quantities) q.call<void>("push", n);
    x.set("quantities", q);
    x.set("unitVolume", r.unitVolume);
    x.set("unitMass", r.unitMass ? val(*r.unitMass) : val::null());
    return x;
}

// Composition of every configuration: {configurations: [{designation, fullDesignation, name,
// totalMass, totalVolume, totalParts}], rows (first level), parts (all parts)}.
val asmConfigurationBom(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        const a::ConfigurationBom b = take(a::configurationBom(s.active(), memoryLoadOptions()));
        val cols = val::array();
        for (const auto& c : b.configurations) {
            val x = val::object();
            x.set("designation", c.designation);
            x.set("fullDesignation", c.fullDesignation);
            x.set("name", c.name);
            x.set("totalMass", c.totalMass ? val(*c.totalMass) : val::null());
            x.set("totalVolume", c.totalVolume);
            x.set("totalParts", c.totalParts);
            cols.call<void>("push", x);
        }
        val rows = val::array();
        for (const auto& r : b.rows) rows.call<void>("push", configurationBomRowToJs(r));
        val parts = val::array();
        for (const auto& r : b.parts) parts.call<void>("push", configurationBomRowToJs(r));
        val out = val::object();
        out.set("configurations", cols);
        out.set("rows", rows);
        out.set("parts", parts);
        return success(out);
    });
}

// ---- fasteners in holes

val holeSiteToJs(const f::HoleSite& site) {
    val x = val::object();
    x.set("hole", refToJs(site.hole));
    x.set("entryFace", refToJs(site.entryFace));
    x.set("exitFace", site.exitFace ? refToJs(*site.exitFace) : val::null());
    x.set("radius", site.radius);
    x.set("depth", site.depth);
    return x;
}

// {family, designation, placement?, fixed?, beside?, matchReferences?}: one component of a
// standard part (the definition is shared by the designation).
val asmInsertStandardPart(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        const f::StandardPart part = standardPartFromJs(spec);
        const a::Transform placement = transformFromJs(spec["placement"], "spec.placement");
        const bool fixed = optionalBool(spec, "fixed", false, "spec");
        const bool beside = optionalBool(spec, "beside", false, "spec");
        const bool matchReferences = optionalBool(spec, "matchReferences", false, "spec");
        if (matchReferences && fixed) throw InputError("occurrence.matchReferences applies to a free top-level component");
        a::DefinitionId def = 0;
        a::OccurrenceId occ = 0;
        a::ReferenceMateReport report;
        edit(s, "Insert " + part.properties.designation, [&](a::AssemblyDocument& d) {
            std::optional<a::DefinitionId> existing;
            for (const a::Definition& x : d.definitions())
                if (x.kind == a::DefinitionKind::Part && x.name == part.properties.designation &&
                    x.properties.name == part.properties.designation)
                    existing = x.id;
            def = existing ? *existing : take(f::addStandardPart(d, part));
            occ = take(d.addOccurrence(def, placement));
            if (beside) placeBeside(d, occ);
            if (fixed) check(d.setFixed(occ, true));
            if (matchReferences) report = take(d.mateByReferences(occ));
        });
        val out = val::object();
        out.set("definition", static_cast<double>(def));
        out.set("occurrence", static_cast<double>(occ));
        if (matchReferences) out.set("referenceMates", referenceMatesToJs(report));
        return success(out);
    });
}

// {part: path, insertion: [x, y, z] (world, head → tip), radius, tolerance}
val asmFindHoles(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const auto sites = take(f::findHoleSites(s.active(), pathFromJs(spec["part"], "spec.part"),
                                                 vec3(spec["insertion"], "spec.insertion"),
                                                 requireNumber(spec["radius"], "spec.radius"),
                                                 optionalNumber(spec, "tolerance", 1e-6, "spec")));
        val out = val::array();
        for (const f::HoleSite& site : sites) out.call<void>("push", holeSiteToJs(site));
        return success(out);
    });
}

// {part, insertion, radius, holes?: [hole face indices], screw: {standard, size, length},
//  headWashers: [{standard, size}], nutWashers: [...], nut: {standard, size} | null}
val asmInsertFasteners(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::OccurrencePath part = pathFromJs(spec["part"], "spec.part");
        const a::Vec3 insertion = vec3(spec["insertion"], "spec.insertion");
        const double radius = requireNumber(spec["radius"], "spec.radius");
        const double tolerance = optionalNumber(spec, "tolerance", 1e-6, "spec");
        std::optional<std::set<std::uint32_t>> only;
        if (present(spec["holes"])) {
            const auto list = idList(spec["holes"], "spec.holes");
            only = std::set<std::uint32_t>(list.begin(), list.end());
        }
        const f::FastenerSpec screw = fastenerSpecFromJs(spec["screw"], "spec.screw");
        std::vector<f::FastenerSpec> headWashers, nutWashers;
        if (present(spec["headWashers"]))
            for (const val& w : arrayItems(spec["headWashers"], "spec.headWashers"))
                headWashers.push_back(fastenerSpecFromJs(w, "spec.headWashers[]"));
        if (present(spec["nutWashers"]))
            for (const val& w : arrayItems(spec["nutWashers"], "spec.nutWashers"))
                nutWashers.push_back(fastenerSpecFromJs(w, "spec.nutWashers[]"));
        std::optional<f::FastenerSpec> nut;
        if (present(spec["nut"])) nut = fastenerSpecFromJs(spec["nut"], "spec.nut");

        std::vector<f::StackPlacement> placed;
        std::vector<f::HoleSite> used;
        edit(s, "Insert fasteners", [&](a::AssemblyDocument& d) {
            std::vector<f::HoleSite> sites = take(f::findHoleSites(d, part, insertion, radius, tolerance));
            if (only) {
                std::vector<f::HoleSite> kept;
                for (const f::HoleSite& site : sites)
                    if (site.hole.element.index && only->count(*site.hole.element.index)) kept.push_back(site);
                if (kept.empty()) throw InputError("none of the selected faces is a hole of radius " + std::to_string(radius) +
                                                   " along the insertion direction");
                sites = std::move(kept);
            }
            f::FastenerStack stack;
            stack.screw = fastenerDefinition(d, screw);
            for (const auto& w : headWashers) stack.headWashers.push_back(fastenerDefinition(d, w));
            for (const auto& w : nutWashers) stack.nutWashers.push_back(fastenerDefinition(d, w));
            if (nut) stack.nut = fastenerDefinition(d, *nut);
            placed = take(f::insertFastenerStacks(d, stack, sites));
            used = sites;
        });
        val out = val::array();
        for (std::size_t i = 0; i < placed.size(); ++i) {
            const f::StackPlacement& p = placed[i];
            val x = val::object();
            x.set("site", holeSiteToJs(used[i]));
            x.set("screw", static_cast<double>(p.screw));
            x.set("headWashers", idArray(p.headWashers));
            x.set("nutWashers", idArray(p.nutWashers));
            x.set("nut", p.nut ? val(static_cast<double>(*p.nut)) : val::null());
            x.set("mates", idArray(p.mates));
            x.set("grip", p.grip);
            x.set("protrusion", p.protrusion);
            out.call<void>("push", x);
        }
        return success(out);
    });
}

}  // namespace

// ------------------------------------------------------------------ part in the context of the assembly

ContextEdit& requireContext(Session& s) {
    if (!s.context) throw InputError("no part is being edited in context (asmContextOpen)");
    return *s.context;
}

// Rebuilds the part after a change; the failed features stay in the state with their messages.
void rebuildContext(ContextEdit& c) {
    c.part.rebuild();
    c.dirty = true;
}

std::map<std::string, std::string> stringMap(const val& v, const std::string& what) {
    std::map<std::string, std::string> out;
    if (!present(v)) return out;
    if (!isObject(v)) throw InputError(what + " must be an object");
    const val keys = val::global("Object").call<val>("keys", v);
    const unsigned n = keys["length"].as<unsigned>();
    for (unsigned i = 0; i < n; ++i) {
        const std::string key = keys[i].as<std::string>();
        out[key] = v[key].typeOf().as<std::string>() == "number" ? std::to_string(v[key].as<double>()) : v[key].as<std::string>();
    }
    return out;
}

// A new part drawn on a flat face of a component, fixed in place (one history step).
// spec = {name, face: {path, kind: 'face', index|name}, profile: 'rectangle'|'circle', width, height, distance,
//         outward, upTo?: {path, index|name}, fixed}. Returns {definition, occurrence, sketch, extrude, reference,
//         upToReference} and the state.
val asmCreatePartInContext(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        a::NewPartInContext n;
        n.name = optionalString(spec, "name", "", "spec");
        n.face = refFromJs(spec["face"], "spec.face", true, nullptr);
        const std::string profile = optionalString(spec, "profile", "rectangle", "spec");
        if (profile == "circle") n.profile = a::NewPartInContext::Profile::Circle;
        else if (profile != "rectangle") throw InputError("spec.profile must be 'rectangle' or 'circle'");
        if (present(spec["width"])) n.width = requireNumber(spec["width"], "spec.width");
        if (present(spec["height"])) n.height = requireNumber(spec["height"], "spec.height");
        if (present(spec["distance"])) n.distance = requireNumber(spec["distance"], "spec.distance");
        n.outward = optionalBool(spec, "outward", true, "spec");
        n.fixed = optionalBool(spec, "fixed", true, "spec");
        if (present(spec["upTo"])) n.upTo = refFromJs(spec["upTo"], "spec.upTo", true, nullptr);
        a::NewPartInContextResult r;
        edit(s, "New part in context", [&](a::AssemblyDocument& d) { r = take(d.createPartInContext(n)); });
        val out = val::object();
        out.set("definition", static_cast<double>(r.definition));
        out.set("occurrence", static_cast<double>(r.occurrence));
        out.set("sketch", r.sketch);
        out.set("extrude", r.extrude);
        out.set("reference", r.reference);
        out.set("upToReference", r.upToReference);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// Activates the component: its part document opens for editing, the other components stay in the scene.
val asmContextOpen(std::uint32_t handle, std::uint32_t occurrence) {
    return withSession(handle, [&](Session& s) {
        requireNoDrag(s);
        if (s.context) throw InputError("a part is already being edited in context");
        const a::AssemblyDocument& doc = s.history.document();
        const a::Occurrence* o = doc.findOccurrence(occurrence);
        if (!o) throw InputError("no occurrence " + std::to_string(occurrence));
        m::PartDocument part = take(doc.partDocumentOf(o->definition));
        take(doc.refreshExternalReferences(part, false));
        s.context.emplace(ContextEdit{o->definition, occurrence, o->name, std::move(part), false});
        return success(stateToJs(s));
    });
}

// Finishes the editing: commit true writes the part into the definition (one history step, the mates are
// solved), false drops the changes. Nothing is written when the part was not changed.
val asmContextClose(std::uint32_t handle, bool commit) {
    return withSession(handle, [&](Session& s) {
        requireContext(s);
        ContextEdit c = std::move(*s.context);
        s.context.reset();
        if (commit && c.dirty) {
            auto r = s.history.commitPartInContext(c.definition, c.part);
            if (!r) {
                s.context.emplace(std::move(c));  // the editing is not lost
                throw KernelFailure(r.error());
            }
        }
        return success(stateToJs(s));
    });
}

// An external link to geometry of another component: spec = {source: [occurrence path], kind: 'face'|'edges',
// elements: [{index|name, kind?}]}. The host is the occurrence being edited. Returns the id of the link.
val asmContextAddLink(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        if (!isObject(spec)) throw InputError("spec must be an object");
        const a::OccurrencePath source = pathFromJs(spec["source"], "spec.source");
        const std::string kindText = optionalString(spec, "kind", "face", "spec");
        const auto kind = m::externalGeometryKindFromString(kindText);
        if (!kind) throw InputError("spec.kind must be 'face' or 'edges'");
        std::vector<a::ElementRef> elements;
        for (const val& e : arrayItems(spec["elements"], "spec.elements")) {
            a::ElementRef r;
            r.kind = *kind == m::ExternalGeometryKind::Face ? m::ElementKind::Face : m::ElementKind::Edge;
            if (present(e["index"])) r.index = requireId(e["index"], "spec.elements[].index");
            else if (present(e["name"])) r.name = requireString(e["name"], "spec.elements[].name");
            else throw InputError("spec.elements[] needs index or name");
            elements.push_back(std::move(r));
        }
        m::ExternalReferenceSpec rs = take(s.history.document().externalReferenceSpec({c.occurrence}, source, *kind, elements));
        if (present(spec["name"])) rs.name = requireString(spec["name"], "spec.name");
        const std::string id = take(c.part.addExternalReference(std::move(rs)));
        rebuildContext(c);
        val out = val::object();
        out.set("reference", id);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// op: 'freeze' | 'unfreeze' | 'lock' | 'unlock' | 'break' | 'remove' | 'rename' (arg = the new name).
val asmContextLink(std::uint32_t handle, std::string id, std::string op, val arg) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        if (op == "freeze") check(c.part.freezeExternalReference(id, true));
        else if (op == "unfreeze") check(c.part.freezeExternalReference(id, false));
        else if (op == "lock") check(c.part.lockExternalReference(id, true));
        else if (op == "unlock") check(c.part.lockExternalReference(id, false));
        else if (op == "break") check(c.part.breakExternalReference(id));
        else if (op == "remove") check(c.part.removeExternalReference(id));
        else if (op == "rename") check(c.part.renameExternalReference(id, requireString(arg, "arg")));
        else throw InputError("op must be freeze, unfreeze, lock, unlock, break, remove or rename");
        rebuildContext(c);
        return success(stateToJs(s));
    });
}

// Rebuilds on demand: the state of the links is read from the assembly; apply true also takes the new geometry of
// the sources (frozen and broken links keep theirs) and the part is rebuilt. Returns {entries, changed, state}.
val asmContextRefresh(std::uint32_t handle, bool apply) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        a::ExternalRefreshReport r = take(s.history.document().refreshExternalReferences(c.part, apply));
        if (apply && r.changed) rebuildContext(c);
        val out = val::object();
        val entries = val::array();
        for (const a::ExternalRefreshEntry& e : r.entries) {
            val x = val::object();
            x.set("reference", e.reference);
            x.set("before", std::string(m::toString(e.before)));
            x.set("after", std::string(m::toString(e.after)));
            x.set("applied", e.applied);
            x.set("message", e.message);
            entries.call<void>("push", x);
        }
        out.set("entries", entries);
        out.set("changed", r.changed);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// A feature of the part: spec = {type, id?, label?, parameters?, options?, links?}. Returns its id.
val asmContextAddFeature(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        if (!isObject(spec)) throw InputError("spec must be an object");
        m::FeatureSpec fs;
        fs.type = requireString(spec["type"], "spec.type");
        fs.id = optionalString(spec, "id", "", "spec");
        fs.label = optionalString(spec, "label", "", "spec");
        fs.parameters = stringMap(spec["parameters"], "spec.parameters");
        fs.options = stringMap(spec["options"], "spec.options");
        fs.links = stringMap(spec["links"], "spec.links");
        const std::string id = take(c.part.addFeature(std::move(fs)));
        rebuildContext(c);
        val out = val::object();
        out.set("id", id);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// Changes parameters and options of a feature in one undo step of the part: patch = {parameters?, options?}.
val asmContextEditFeature(std::uint32_t handle, std::string id, val patch) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        if (!isObject(patch)) throw InputError("patch must be an object");
        const auto parameters = stringMap(patch["parameters"], "patch.parameters");
        const auto options = stringMap(patch["options"], "patch.options");
        check(c.part.beginTransaction("Edit " + id));
        try {
            for (const auto& [k, v] : parameters) check(c.part.setParameter(id, k, v));
            for (const auto& [k, v] : options) check(c.part.setOption(id, k, v));
        } catch (...) {
            c.part.abortTransaction();
            throw;
        }
        check(c.part.commitTransaction());
        rebuildContext(c);
        return success(stateToJs(s));
    });
}

val asmContextRemoveFeature(std::uint32_t handle, std::string id) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        check(c.part.removeFeature(id));
        rebuildContext(c);
        return success(stateToJs(s));
    });
}

// Projects the edges of an external link into a sketch of the part; returns the numbers of the new sketch curves.
val asmContextProjectEdges(std::uint32_t handle, std::string sketch, std::string link, bool construction) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        const std::vector<std::size_t> created = take(c.part.projectExternalEdges(sketch, link, construction));
        rebuildContext(c);
        val out = val::object();
        val list = val::array();
        for (std::size_t n : created) list.call<void>("push", static_cast<double>(n));
        out.set("created", list);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// Undo and redo inside the part being edited (the history of the part document).
val asmContextUndo(std::uint32_t handle, bool redo) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        if (redo ? !c.part.canRedo() : !c.part.canUndo()) throw InputError(redo ? "nothing to redo" : "nothing to undo");
        take(redo ? c.part.redo() : c.part.undo());
        c.dirty = true;
        return success(stateToJs(s));
    });
}

// Rebuild on demand for the whole assembly (or for `only`): the parts whose links are stale are rebuilt in the order
// of the dependencies; one history step. Returns {rebuilt, entries, passes, state}.
val asmRebuildInContext(std::uint32_t handle, val only) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        std::vector<a::DefinitionId> ids;
        if (present(only))
            for (const val& d : arrayItems(only, "only")) ids.push_back(requireId(d, "only[]"));
        a::ContextRebuildReport r;
        edit(s, "Rebuild in context", [&](a::AssemblyDocument& d) { r = take(d.rebuildInContext(ids)); });
        val out = val::object();
        out.set("rebuilt", idArray(r.rebuilt));
        out.set("adaptive", adaptiveResultsToJs(r.adaptive));
        out.set("passes", static_cast<double>(r.passes));
        val entries = val::array();
        for (const a::ExternalRefreshEntry& e : r.entries) {
            val x = val::object();
            x.set("definition", static_cast<double>(e.definition));
            x.set("reference", e.reference);
            x.set("before", std::string(m::toString(e.before)));
            x.set("after", std::string(m::toString(e.after)));
            x.set("applied", e.applied);
            x.set("message", e.message);
            entries.call<void>("push", x);
        }
        out.set("entries", entries);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// Marks a variable of the part being edited in context as adaptive (the assembly drives it) or clears the mark:
// spec = {min?, max?} bounds of the value. Returns the state.
val asmContextAdaptive(std::uint32_t handle, std::string variable, bool adaptive, val spec) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        std::optional<double> lo, hi;
        if (present(spec)) {
            if (!isObject(spec)) throw InputError("spec must be an object");
            if (present(spec["min"])) lo = optionalNumber(spec, "min", 0.0, "spec");
            if (present(spec["max"])) hi = optionalNumber(spec, "max", 0.0, "spec");
        }
        check(c.part.setAdaptiveParameter(variable, adaptive, lo, hi));
        rebuildContext(c);
        return success(stateToJs(s));
    });
}

// A variable of the part being edited in context: expression "" removes it. Returns the state.
val asmContextVariable(std::uint32_t handle, std::string name, std::string expression) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        if (expression.empty()) check(c.part.removeVariable(name));
        else check(c.part.setVariable(name, expression));
        rebuildContext(c);
        return success(stateToJs(s));
    });
}

// Solves the mates with the adaptive parameters of the parts as unknowns (one history step): the parts are rebuilt with
// the values found. Returns {parameters, converged, residualNorm, iterations, evaluations, state}.
val asmSolveAdaptive(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        a::AdaptiveSolveReport r;
        edit(s, "Solve adaptive parameters", [&](a::AssemblyDocument& d) { r = take(d.solveAdaptive()); });
        val out = val::object();
        out.set("parameters", adaptiveResultsToJs(r.parameters));
        out.set("converged", r.converged);
        out.set("residualNorm", r.residualNorm);
        out.set("iterations", static_cast<double>(r.iterations));
        out.set("evaluations", static_cast<double>(r.evaluations));
        out.set("warnings", stringArray(r.warnings));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// Publications of the part of a component and the elements that can be published.
val asmPublications(std::uint32_t handle, std::uint32_t occurrence) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& doc = s.active();
        const a::Occurrence* o = doc.findOccurrence(occurrence);
        if (!o) throw InputError("no occurrence " + std::to_string(occurrence));
        val out = val::object();
        out.set("definition", static_cast<double>(o->definition));
        val list = val::array();
        for (const a::SourcePublication& p : take(doc.publicationsOf({occurrence}))) {
            val x = val::object();
            x.set("id", p.id);
            x.set("name", p.name);
            x.set("kind", p.kind);
            x.set("dangling", p.dangling);
            x.set("reason", p.reason);
            list.call<void>("push", x);
        }
        out.set("publications", list);
        val features = val::array();
        if (doc.definitionInfo(o->definition).partDocument) {
            const m::PartDocument part = take(doc.partDocumentOf(o->definition));
            for (const std::string& id : part.featureIds()) {
                const auto info = take(part.feature(id));
                if (info.type != "DatumPlane" && info.type != "DatumAxis" && info.type != "Sketch") continue;
                val x = val::object();
                x.set("id", id);
                x.set("type", info.type);
                x.set("label", info.label);
                features.call<void>("push", x);
            }
        }
        out.set("features", features);
        return success(out);
    });
}

// spec = {occurrence, name, feature?: id, element?: {kind: 'face'|'edge', index}} -> {publication, state}.
val asmPublish(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::uint32_t occurrence = requireId(spec["occurrence"], "spec.occurrence");
        const a::Occurrence* o = s.active().findOccurrence(occurrence);
        if (!o) throw InputError("no occurrence " + std::to_string(occurrence));
        const a::DefinitionId definition = o->definition;
        const std::string name = requireString(spec["name"], "spec.name");
        std::string publication;
        if (present(spec["feature"])) {
            const std::string feature = requireString(spec["feature"], "spec.feature");
            edit(s, "Publish geometry", [&](a::AssemblyDocument& d) { publication = take(d.publishFeature(definition, name, feature)); }, false);
        } else {
            const val element = spec["element"];
            if (!isObject(element)) throw InputError("spec.element or spec.feature is needed");
            const std::string kind = requireString(element["kind"], "spec.element.kind");
            const std::uint32_t index = requireId(element["index"], "spec.element.index");
            if (kind != "face" && kind != "edge") throw InputError("spec.element.kind must be 'face' or 'edge'");
            edit(s, "Publish geometry", [&](a::AssemblyDocument& d) {
                publication = take(d.publishElement(definition, name, kind == "face" ? a::ElementRef::face(index) : a::ElementRef::edge(index)));
            }, false);
        }
        val out = val::object();
        out.set("publication", publication);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// op: 'rename' (arg: the new name) | 'remove'.
val asmPublicationEdit(std::uint32_t handle, std::uint32_t definition, std::string publication, std::string op, std::string arg) {
    return withSession(handle, [&](Session& s) {
        if (op != "rename" && op != "remove") throw InputError("op must be 'rename' or 'remove'");
        edit(s, op == "rename" ? "Rename publication" : "Remove publication", [&](a::AssemblyDocument& d) {
            check(op == "rename" ? d.renamePublication(definition, publication, arg) : d.removePublication(definition, publication));
        }, false);
        return success(stateToJs(s));
    });
}

// A skeleton part from its document text: {name, document}.
val asmAddSkeleton(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string name = requireString(spec["name"], "spec.name");
        const std::string text = requireString(spec["document"], "spec.document");
        m::PartDocument part = take(m::PartDocument::fromJson(text, m::partRegistry()));
        a::SkeletonResult r;
        edit(s, "Insert skeleton", [&](a::AssemblyDocument& d) { r = take(d.addSkeleton(name, part)); });
        val out = val::object();
        out.set("definition", static_cast<double>(r.definition));
        out.set("occurrence", static_cast<double>(r.occurrence));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// spec = {name, skeleton: occurrence, sketch: publication, upTo?: publication, distance?, linked?}.
val asmPartFromSkeleton(std::uint32_t handle, val spec) {
    return withSession(handle, [&](Session& s) {
        if (s.context) throw InputError("finish editing the part in context first (asmContextClose)");
        if (!isObject(spec)) throw InputError("spec must be an object");
        a::NewPartFromSkeleton n;
        n.name = optionalString(spec, "name", "", "spec");
        n.skeleton = {requireId(spec["skeleton"], "spec.skeleton")};
        n.sketchPublication = requireString(spec["sketch"], "spec.sketch");
        n.upToPublication = optionalString(spec, "upTo", "", "spec");
        if (present(spec["distance"])) n.distance = requireNumber(spec["distance"], "spec.distance");
        n.linked = optionalBool(spec, "linked", true, "spec");
        a::NewPartFromSkeletonResult r;
        edit(s, "New part from skeleton", [&](a::AssemblyDocument& d) { r = take(d.createPartFromSkeleton(n)); });
        val out = val::object();
        out.set("definition", static_cast<double>(r.definition));
        out.set("occurrence", static_cast<double>(r.occurrence));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// Copies published geometry of `source` (occurrence) into the part being edited in context.
val asmContextCopyGeometry(std::uint32_t handle, std::uint32_t source, val publications, bool linked) {
    return withSession(handle, [&](Session& s) {
        ContextEdit& c = requireContext(s);
        std::vector<std::string> ids;
        for (const val& p : arrayItems(publications, "publications")) ids.push_back(requireString(p, "publications[]"));
        const a::CopyGeometryResult r = take(s.active().copyGeometry(c.part, {c.occurrence}, {source}, ids, linked));
        rebuildContext(c);
        val out = val::object();
        val features = val::array();
        for (const a::CopiedGeometry& item : r.items)
            for (const std::string& f : item.features) features.call<void>("push", val(f));
        out.set("features", features);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// The layout sketch: a sketch data object (the "sketch" of a part sketch node) as JSON text.
val asmLayoutSet(std::uint32_t handle, std::string text) {
    return withSession(handle, [&](Session& s) {
        m::SketchData data = take(m::sketchDataFromJson(text));
        edit(s, "Layout sketch", [&](a::AssemblyDocument& d) { take(d.setLayout(data)); }, false);
        return success(stateToJs(s));
    });
}

val asmLayoutRemove(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Remove layout", [&](a::AssemblyDocument& d) { check(d.removeLayout()); }, false);
        return success(stateToJs(s));
    });
}

val asmLayoutDrive(std::uint32_t handle, std::uint32_t constraint, double value) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Drive layout", [&](a::AssemblyDocument& d) { take(d.driveLayout(static_cast<int>(constraint), value)); });
        return success(stateToJs(s));
    });
}

val asmLayoutSweep(std::uint32_t handle, std::uint32_t constraint, double from, double to, std::uint32_t steps) {
    return withSession(handle, [&](Session& s) {
        const a::LayoutSweep sweep = take(s.active().sweepLayout(static_cast<int>(constraint), from, to, static_cast<int>(steps)));
        val out = val::object();
        out.set("complete", sweep.complete);
        out.set("failedAt", sweep.failedAt ? val(*sweep.failedAt) : val::null());
        val list = val::array();
        for (const a::LayoutSweepStep& step : sweep.steps) {
            val x = val::object();
            x.set("value", step.value);
            x.set("solution", layoutSolutionToJs(step.solution));
            list.call<void>("push", x);
        }
        out.set("steps", list);
        return success(out);
    });
}

// The layout sketch as JSON text of a sketch data object (null: no layout). The state carries names and dimensions only.
val asmLayoutGet(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) {
        const a::AssemblyDocument& doc = s.active();
        if (!doc.layout()) return success(val::null());
        return success(val(m::sketchDataToJson(doc.layout()->data)));
    });
}

// Drag of a block instance: the point (lx, ly) of the block frame goes to (tx, ty) of the sketch. The preview changes
// nothing and writes no step of the history; asmLayoutDrag is one step ("Drag layout").
val asmLayoutDragPreview(std::uint32_t handle, std::uint32_t instance, double lx, double ly, double tx, double ty) {
    return withSession(handle, [&](Session& s) {
        const a::LayoutSolution solution =
            take(s.active().previewLayoutDrag(instance, Eigen::Vector2d(lx, ly), Eigen::Vector2d(tx, ty)));
        return success(layoutSolutionToJs(solution));
    });
}

val asmLayoutDrag(std::uint32_t handle, std::uint32_t instance, double lx, double ly, double tx, double ty) {
    return withSession(handle, [&](Session& s) {
        edit(s, "Drag layout", [&](a::AssemblyDocument& d) {
            take(d.commitLayoutDrag(instance, Eigen::Vector2d(lx, ly), Eigen::Vector2d(tx, ty)));
        });
        return success(stateToJs(s));
    });
}

// Creates or updates the parts of the layout; thickness null keeps the current one. levels: {"<instance>": level} or
// null; block: the name of one block (the others are not touched) or null.
val asmLayoutParts(std::uint32_t handle, val thickness, val levels, val block) {
    return withSession(handle, [&](Session& s) {
        std::optional<double> t;
        if (present(thickness)) t = requireNumber(thickness, "thickness");
        std::map<m::SketchEntityId, int> byInstance;
        if (present(levels)) {
            if (!isObject(levels)) throw InputError("levels must be an object {instance: level}");
            const val keys = val::global("Object").call<val>("keys", levels);
            for (unsigned i = 0; i < keys["length"].as<unsigned>(); ++i) {
                const std::string key = keys[i].as<std::string>();
                const double level = requireNumber(levels[key], "levels." + key);
                if (key.empty() || key.find_first_not_of("0123456789") != std::string::npos || level != std::floor(level) || std::abs(level) > 1000)
                    throw InputError("levels must map an instance number to an integer level");
                byInstance[static_cast<m::SketchEntityId>(std::stoul(key))] = static_cast<int>(level);
            }
        }
        const std::string only = present(block) ? requireString(block, "block") : std::string();
        a::LayoutPartsReport r;
        edit(s, "Layout parts", [&](a::AssemblyDocument& d) { r = take(d.updateLayoutParts(t, byInstance, only)); });
        val out = val::object();
        out.set("created", idArray(r.created));
        out.set("rebuilt", idArray(r.rebuilt));
        out.set("added", idArray(r.added));
        out.set("moved", idArray(r.moved));
        out.set("removed", idArray(r.removed));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

// ---- size of a skeleton, strict publications (docs/assembly/SKELETON.md)

// size: the full side in mm (number) or {fit: margin} (the size that covers the parts, margin 0.2 = 20 %).
val asmSkeletonSize(std::uint32_t handle, std::uint32_t definition, val size) {
    return withSession(handle, [&](Session& s) {
        double applied = 0.0;
        if (isObject(size)) {
            if (!present(size["fit"])) throw InputError("size must be a number or {fit: margin}");
            const double margin = requireNumber(size["fit"], "size.fit");
            edit(s, "Fit skeleton size", [&](a::AssemblyDocument& d) { applied = take(d.fitSkeletonSize(definition, margin)); });
        } else {
            applied = requireNumber(size, "size");
            edit(s, "Skeleton size", [&](a::AssemblyDocument& d) { check(d.setSkeletonSize(definition, applied)); });
        }
        val out = val::object();
        out.set("size", applied);
        out.set("state", stateToJs(s));
        return success(out);
    });
}

val publicationViolationsToJs(const a::AssemblyDocument& doc) {
    val list = val::array();
    for (const a::PublicationViolation& v : doc.publicationViolations()) {
        val x = val::object();
        x.set("definition", static_cast<double>(v.definition));
        x.set("definitionName", v.definitionName);
        x.set("reference", v.reference);
        x.set("referenceName", v.referenceName);
        x.set("source", idArray(v.sourcePath));
        x.set("sourceName", v.sourceName);
        x.set("category", v.category);
        x.set("suggested", v.suggested);
        x.set("suggestedName", v.suggestedName);
        list.call<void>("push", x);
    }
    return list;
}

val asmPublicationViolations(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) { return success(publicationViolationsToJs(s.active())); });
}

// publication: null / '' - the one that covers the elements of the link.
val asmRebindLink(std::uint32_t handle, std::uint32_t definition, std::string reference, val publication) {
    return withSession(handle, [&](Session& s) {
        const std::string pub = present(publication) ? requireString(publication, "publication") : std::string();
        edit(s, "Rebind link to a publication", [&](a::AssemblyDocument& d) { check(d.rebindLink(definition, reference, pub)); }, false);
        val out = val::object();
        out.set("violations", publicationViolationsToJs(s.active()));
        out.set("state", stateToJs(s));
        return success(out);
    });
}

val asmStrictPublications(std::uint32_t handle, bool on) {
    return withSession(handle, [&](Session& s) {
        edit(s, on ? "Strict publications on" : "Strict publications off", [&](a::AssemblyDocument& d) { d.setStrictPublications(on); }, false);
        return success(stateToJs(s));
    });
}

val asmExternalLinks(std::uint32_t handle) {
    return withSession(handle, [&](Session& s) { return success(externalLinksToJs(s.active())); });
}

EMSCRIPTEN_BINDINGS(bendcore_assembly) {
    emscripten::function("assemblyInfo", &assemblyInfo);
    emscripten::function("fastenerCatalog", &fastenerCatalog);
    emscripten::function("standardPartCatalog", &standardPartCatalog);
    emscripten::function("standardPartDescribe", &standardPartDescribe);
    emscripten::function("asmMaterialLibrary", &asmMaterialLibrary);
    emscripten::function("asmLoadMaterials", &asmLoadMaterials);
    emscripten::function("asmLoadStandardTable", &asmLoadStandardTable);
    emscripten::function("asmClearStandardTables", &asmClearStandardTables);
    emscripten::function("asmOutdatedStandardParts", &asmOutdatedStandardParts);
    emscripten::function("asmUpdateStandardParts", &asmUpdateStandardParts);
    emscripten::function("fastenerDescribe", &fastenerDescribe);
    emscripten::function("asmRegisterSource", &asmRegisterSource);
    emscripten::function("asmCreate", &asmCreate);
    emscripten::function("asmRegisterPartSource", &asmRegisterPartSource);
    emscripten::function("asmPartSourceText", &asmPartSourceText);
    emscripten::function("asmDescribeLibraryPart", &libraryPartDescribe);
    emscripten::function("asmApplyLibraryTable", &libraryApplyTable);
    emscripten::function("asmLoad", &asmLoad);
    emscripten::function("asmLoadWith", &asmLoadWith);
    emscripten::function("asmLoadGeometry", &asmLoadGeometry);
    emscripten::function("asmPendingGeometry", &asmPendingGeometry);
    emscripten::function("asmSetRepresentation", &asmSetRepresentation);
    emscripten::function("asmRemoveRepresentation", &asmRemoveRepresentation);
    emscripten::function("asmEvaluateRules", &asmEvaluateRules);
    emscripten::function("asmShrinkwrap", &asmShrinkwrap);
    emscripten::function("asmUpdateShrinkwrap", &asmUpdateShrinkwrap);
    emscripten::function("asmExportSupplierStep", &asmExportSupplierStep);
    emscripten::function("asmImportStep", &asmImportStep);
    emscripten::function("asmImportIges", &asmImportIges);
    emscripten::function("asmExport", &asmExport);
    emscripten::function("asmMassProperties", &asmMassProperties);
    emscripten::function("asmDispose", &asmDispose);
    emscripten::function("asmState", &asmState);
    emscripten::function("asmSave", &asmSave);
    emscripten::function("asmExportStep", &asmExportStep);
    emscripten::function("asmExportStepSet", &asmExportStepSet);
    emscripten::function("asmImportStepSet", &asmImportStepSet);
    emscripten::function("asmProjectInspect", &asmProjectInspect);
    emscripten::function("asmProjectRename", &asmProjectRename);
    emscripten::function("asmProjectRetarget", &asmProjectRetarget);
    emscripten::function("asmProjectBind", &asmProjectBind);
    emscripten::function("asmProjectPack", &asmProjectPack);
    emscripten::function("asmProjectUnpack", &asmProjectUnpack);
    emscripten::function("asmInsertPart", &asmInsertPart);
    emscripten::function("asmInsertOccurrence", &asmInsertOccurrence);
    emscripten::function("asmInsertSubassembly", &asmInsertSubassembly);
    emscripten::function("asmEditSubassembly", &asmEditSubassembly);
    emscripten::function("asmFinishSubassembly", &asmFinishSubassembly);
    emscripten::function("asmPendingSources", &asmPendingSources);
    emscripten::function("asmSourceSaved", &asmSourceSaved);
    emscripten::function("asmExternalChanges", &asmExternalChanges);
    emscripten::function("asmReloadSubassembly", &asmReloadSubassembly);
    emscripten::function("asmReloadPart", &asmReloadPart);
    emscripten::function("asmRemoveOccurrence", &asmRemoveOccurrence);
    emscripten::function("asmSetOccurrence", &asmSetOccurrence);
    emscripten::function("asmSetProperties", &asmSetProperties);
    emscripten::function("asmAddMate", &asmAddMate);
    emscripten::function("asmEditMate", &asmEditMate);
    emscripten::function("asmRemoveMate", &asmRemoveMate);
    emscripten::function("asmSetMateSuppressed", &asmSetMateSuppressed);
    emscripten::function("asmSuggestMates", &asmSuggestMates);
    emscripten::function("asmPreviewMates", &asmPreviewMates);
    emscripten::function("asmApplyMates", &asmApplyMates);
    emscripten::function("asmMateByReferences", &asmMateByReferences);
    emscripten::function("asmCreatePartInContext", &asmCreatePartInContext);
    emscripten::function("asmContextOpen", &asmContextOpen);
    emscripten::function("asmContextClose", &asmContextClose);
    emscripten::function("asmContextAddLink", &asmContextAddLink);
    emscripten::function("asmContextLink", &asmContextLink);
    emscripten::function("asmContextRefresh", &asmContextRefresh);
    emscripten::function("asmContextAddFeature", &asmContextAddFeature);
    emscripten::function("asmContextEditFeature", &asmContextEditFeature);
    emscripten::function("asmContextRemoveFeature", &asmContextRemoveFeature);
    emscripten::function("asmContextProjectEdges", &asmContextProjectEdges);
    emscripten::function("asmContextUndo", &asmContextUndo);
    emscripten::function("asmRebuildInContext", &asmRebuildInContext);
    emscripten::function("asmContextAdaptive", &asmContextAdaptive);
    emscripten::function("asmContextVariable", &asmContextVariable);
    emscripten::function("asmSolveAdaptive", &asmSolveAdaptive);
    emscripten::function("asmExternalLinks", &asmExternalLinks);
    emscripten::function("asmPublications", &asmPublications);
    emscripten::function("asmPublish", &asmPublish);
    emscripten::function("asmPublicationEdit", &asmPublicationEdit);
    emscripten::function("asmAddSkeleton", &asmAddSkeleton);
    emscripten::function("asmPartFromSkeleton", &asmPartFromSkeleton);
    emscripten::function("asmContextCopyGeometry", &asmContextCopyGeometry);
    emscripten::function("asmLayoutSet", &asmLayoutSet);
    emscripten::function("asmAddAssemblyFeature", &asmAddAssemblyFeature);
    emscripten::function("asmEditAssemblyFeature", &asmEditAssemblyFeature);
    emscripten::function("asmRemoveAssemblyFeature", &asmRemoveAssemblyFeature);
    emscripten::function("asmSuppressAssemblyFeature", &asmSuppressAssemblyFeature);
    emscripten::function("asmAddHoleSeries", &asmAddHoleSeries);
    emscripten::function("asmUpdateHoleSeries", &asmUpdateHoleSeries);
    emscripten::function("asmRemoveHoleSeries", &asmRemoveHoleSeries);
    emscripten::function("asmSetHoleSeriesAutoUpdate", &asmSetHoleSeriesAutoUpdate);
    emscripten::function("asmSmartFastener", &asmSmartFastener);
    emscripten::function("asmLayoutRemove", &asmLayoutRemove);
    emscripten::function("asmLayoutDrive", &asmLayoutDrive);
    emscripten::function("asmLayoutSweep", &asmLayoutSweep);
    emscripten::function("asmLayoutParts", &asmLayoutParts);
    emscripten::function("asmLayoutGet", &asmLayoutGet);
    emscripten::function("asmLayoutDragPreview", &asmLayoutDragPreview);
    emscripten::function("asmLayoutDrag", &asmLayoutDrag);
    emscripten::function("asmSkeletonSize", &asmSkeletonSize);
    emscripten::function("asmPublicationViolations", &asmPublicationViolations);
    emscripten::function("asmRebindLink", &asmRebindLink);
    emscripten::function("asmStrictPublications", &asmStrictPublications);
    emscripten::function("asmRetargetMate", &asmRetargetMate);
    emscripten::function("asmMatesOf", &asmMatesOf);
    emscripten::function("asmAddMateFolder", &asmAddMateFolder);
    emscripten::function("asmRenameMateFolder", &asmRenameMateFolder);
    emscripten::function("asmRemoveMateFolder", &asmRemoveMateFolder);
    emscripten::function("asmMoveMateToFolder", &asmMoveMateToFolder);
    emscripten::function("asmSetMateFolderSuppressed", &asmSetMateFolderSuppressed);
    emscripten::function("asmSolve", &asmSolve);
    emscripten::function("asmUndo", &asmUndo);
    emscripten::function("asmRedo", &asmRedo);
    emscripten::function("asmDragBegin", &asmDragBegin);
    emscripten::function("asmDragBeginComponent", &asmDragBeginComponent);
    emscripten::function("asmSetComponent", &asmSetComponent);
    emscripten::function("asmDragMove", &asmDragMove);
    emscripten::function("asmDragEnd", &asmDragEnd);
    emscripten::function("asmDragCancel", &asmDragCancel);
    emscripten::function("asmAddPattern", &asmAddPattern);
    emscripten::function("asmRemovePattern", &asmRemovePattern);
    emscripten::function("asmEditPattern", &asmEditPattern);
    emscripten::function("asmSetPatternSkip", &asmSetPatternSkip);
    emscripten::function("asmExplodePattern", &asmExplodePattern);
    emscripten::function("asmMirrorComponent", &asmMirrorComponent);
    emscripten::function("asmFormSubassembly", &asmFormSubassembly);
    emscripten::function("asmDissolveSubassembly", &asmDissolveSubassembly);
    emscripten::function("asmMoveToParent", &asmMoveToParent);
    emscripten::function("asmCopyComponents", &asmCopyComponents);
    emscripten::function("asmMoveComponents", &asmMoveComponents);
    emscripten::function("asmAlignComponent", &asmAlignComponent);
    emscripten::function("asmAddExplodedView", &asmAddExplodedView);
    emscripten::function("asmRemoveExplodedView", &asmRemoveExplodedView);
    emscripten::function("asmSetExplodedView", &asmSetExplodedView);
    emscripten::function("asmAutoExplodedView", &asmAutoExplodedView);
    emscripten::function("asmExplodeLines", &asmExplodeLines);
    emscripten::function("asmExplodeAnimation", &asmExplodeAnimation);
    emscripten::function("asmAddDisplayState", &asmAddDisplayState);
    emscripten::function("asmSetDisplayState", &asmSetDisplayState);
    emscripten::function("asmRemoveDisplayState", &asmRemoveDisplayState);
    emscripten::function("asmActivateDisplayState", &asmActivateDisplayState);
    emscripten::function("asmResolveDisplay", &asmResolveDisplay);
    emscripten::function("asmConfigurationsToXlsx", &asmConfigurationsToXlsx);
    emscripten::function("asmConfigurationsFromXlsx", &asmConfigurationsFromXlsx);
    emscripten::function("asmTessellate", &asmTessellate);
    emscripten::function("asmPlacements", &asmPlacements);
    emscripten::function("asmElement", &asmElement);
    emscripten::function("asmInsertMesh", &asmInsertMesh);
    emscripten::function("asmSetMesh", &asmSetMesh);
    emscripten::function("asmRemoveMesh", &asmRemoveMesh);
    emscripten::function("asmMeshGeometry", &asmMeshGeometry);
    emscripten::function("asmMeshSection", &asmMeshSection);
    emscripten::function("asmAddSection", &asmAddSection);
    emscripten::function("asmEditSection", &asmEditSection);
    emscripten::function("asmRemoveSection", &asmRemoveSection);
    emscripten::function("asmAddMeasurement", &asmAddMeasurement);
    emscripten::function("asmRemoveMeasurement", &asmRemoveMeasurement);
    emscripten::function("asmSetMeasurementLabel", &asmSetMeasurementLabel);
    emscripten::function("asmMeasure", &asmMeasure);
    emscripten::function("asmSection", &asmSection);
    emscripten::function("asmInterference", &asmInterference);
    emscripten::function("asmClearance", &asmClearance);
    emscripten::function("asmMinimumDistance", &asmMinimumDistance);
    emscripten::function("asmCoaxiality", &asmCoaxiality);
    emscripten::function("asmSetAnalysisSettings", &asmSetAnalysisSettings);
    emscripten::function("asmCompare", &asmCompare);
    emscripten::function("asmVisualization", &asmVisualization);
    emscripten::function("asmSetVisualization", &asmSetVisualization);
    emscripten::function("asmAddMotor", &asmAddMotor);
    emscripten::function("asmEditMotor", &asmEditMotor);
    emscripten::function("asmRemoveMotor", &asmRemoveMotor);
    emscripten::function("asmMeasureMate", &asmMeasureMate);
    emscripten::function("asmSetMotionStudy", &asmSetMotionStudy);
    emscripten::function("asmSetAnimation", &asmSetAnimation);
    emscripten::function("asmSampleAnimation", &asmSampleAnimation);
    emscripten::function("asmRunMotion", &asmRunMotion);
    emscripten::function("asmTraceSketch", &asmTraceSketch);
    emscripten::function("asmSetCollision", &asmSetCollision);
    emscripten::function("asmCollisions", &asmCollisions);
    emscripten::function("asmAddSensor", &asmAddSensor);
    emscripten::function("asmChains", &asmChains);
    emscripten::function("asmChainBuild", &asmChainBuild);
    emscripten::function("asmChainManualLink", &asmChainManualLink);
    emscripten::function("asmChainAdd", &asmChainAdd);
    emscripten::function("asmChainEdit", &asmChainEdit);
    emscripten::function("asmChainRemove", &asmChainRemove);
    emscripten::function("asmChainDistribute", &asmChainDistribute);
    emscripten::function("asmChainReport", &asmChainReport);
    emscripten::function("asmEditSensor", &asmEditSensor);
    emscripten::function("asmRemoveSensor", &asmRemoveSensor);
    emscripten::function("asmSensors", &asmSensors);
    emscripten::function("asmBom", &asmBom);
    emscripten::function("asmInsertFrame", &asmInsertFrame);
    emscripten::function("asmUpdateFrame", &asmUpdateFrame);
    emscripten::function("asmConfigurations", &asmConfigurations);
    emscripten::function("asmSetConfigurationTable", &asmSetConfigurationTable);
    emscripten::function("asmActivateConfiguration", &asmActivateConfiguration);
    emscripten::function("asmConfigurationsToCsv", &asmConfigurationsToCsv);
    emscripten::function("asmConfigurationsFromCsv", &asmConfigurationsFromCsv);
    emscripten::function("asmConfigurationBom", &asmConfigurationBom);
    emscripten::function("asmFindHoles", &asmFindHoles);
    emscripten::function("asmInsertFasteners", &asmInsertFasteners);
    emscripten::function("asmInsertStandardPart", &asmInsertStandardPart);
    emscripten::function("pipeCatalog", &pipeCatalog);
    emscripten::function("asmPipeCreate", &asmPipeCreate);
    emscripten::function("asmPipeUpdate", &asmPipeUpdate);
    emscripten::function("asmPipeReport", &asmPipeReport);
    emscripten::function("harnessCatalog", &harnessCatalog);
    emscripten::function("asmConnectorInsert", &asmConnectorInsert);
    emscripten::function("asmHarnessCreate", &asmHarnessCreate);
    emscripten::function("asmHarnessUpdate", &asmHarnessUpdate);
    emscripten::function("asmHarnessReport", &asmHarnessReport);
    emscripten::function("generatorCatalog", &generatorCatalog);
    emscripten::function("generatorCalculate", &generatorCalculate);
    emscripten::function("asmGeneratorCreate", &asmGeneratorCreate);
    emscripten::function("asmGeneratorUpdate", &asmGeneratorUpdate);
    emscripten::function("asmGeneratorReport", &asmGeneratorReport);
}
