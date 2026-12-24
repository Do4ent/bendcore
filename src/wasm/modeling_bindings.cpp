// WebAssembly module of the part document (bendcore_modeling_wasm, docs/ui/PART_MODELING_UI.md).
//
// Part documents (bendcore::modeling::PartDocument) live in a registry inside the module and are
// addressed from JS by an integer handle; JS releases them with docDispose(handle). Every entry
// point returns a plain JS object: {ok: true, value} or {ok: false, code, message} with the
// kernel ErrorCode, so no C++ exception crosses into JS. The ES wrapper
// (bendcore_modeling_api.mjs) turns failures into KernelError exceptions.
//
// Shapes are addressed by a target string:
//   "final"          last valid body of the active part of the tree (PartDocument::finalShape)
//   "before:<id>"    body seen by feature <id> (PartDocument::inputOf)
//   "after:<id>"     body produced by feature <id> (only body features in state ok/warning)
//   "sketch:<id>"    faces of the selected regions of sketch <id>
// Element indices of a target follow TopExp::MapShapes order, i.e. they coincide with the
// faceIndex/edgeIndex of its tessellation and with the element map of its NamedShape.

#include <bendcore/drawing_v2/tolerances.hpp>
#include <bendcore/kernel/material.hpp>
#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/tessellation.hpp>
#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/dress_up.hpp>
#include <bendcore/modeling/hole_standards.hpp>
#include <bendcore/modeling/thread_standards.hpp>
#include <bendcore/modeling/mold.hpp>
#include <bendcore/modeling/naming.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/weldments.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/surfaces.hpp>
#include <bendcore/modeling/part_sketch.hpp>
#include <bendcore/modeling/sketch_text.hpp>
#include <bendcore/modeling/sheet_document.hpp>

#include "analysis_common.hpp"
#include "exchange_common.hpp"
#include "modeling_bindings_internal.hpp"

#include <tuple>
#include <TopExp_Explorer.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <BRepAdaptor_Curve.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <TopoDS_Wire.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax3.hxx>
#include <Standard_Version.hxx>

#include <cmath>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "wasm_threads.hpp"

using emscripten::val;
namespace k = bendcore::kernel;
namespace m = bendcore::modeling;

namespace bendcore::wasm_modeling {

std::map<std::uint32_t, std::unique_ptr<m::PartDocument>>& documents() {
    static std::map<std::uint32_t, std::unique_ptr<m::PartDocument>> docs;
    return docs;
}

std::uint32_t& nextHandle() {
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

// ------------------------------------------------------------------ JS value helpers

bool present(const val& v) { return !v.isUndefined() && !v.isNull(); }

// Non-null object (arrays included).
bool isObject(const val& v) { return present(v) && v.typeOf().as<std::string>() == "object"; }

std::string requireString(const val& v, const std::string& what) {
    if (!v.isString()) throw InputError(what + " must be a string");
    return v.as<std::string>();
}

// Expressions accept strings and finite numbers (a number becomes its shortest JS spelling).
std::string expression(const val& v, const std::string& what) {
    if (v.isString()) return v.as<std::string>();
    if (v.isNumber()) {
        const double d = v.as<double>();
        if (!std::isfinite(d)) throw InputError(what + " must be finite");
        return val::global("String")(v).as<std::string>();
    }
    throw InputError(what + " must be an expression string or a number");
}

int requireInt(const val& v, const std::string& what) {
    if (!v.isNumber()) throw InputError(what + " must be an integer");
    const double d = v.as<double>();
    if (d != std::floor(d) || std::abs(d) > 1e9) throw InputError(what + " must be an integer");
    return static_cast<int>(d);
}

int optionalInt(const val& obj, const char* field, int fallback, const std::string& what) {
    const val v = obj[field];
    return present(v) ? requireInt(v, what + "." + field) : fallback;
}

bool optionalBool(const val& obj, const char* field, bool fallback, const std::string& what) {
    const val v = obj[field];
    if (!present(v)) return fallback;
    if (v.isTrue()) return true;
    if (v.isFalse()) return false;
    throw InputError(what + "." + field + " must be a boolean");
}

std::vector<val> arrayItems(const val& v, const std::string& what) {
    if (!val::global("Array").call<bool>("isArray", v)) throw InputError(what + " must be an array");
    const auto n = v["length"].as<std::size_t>();
    std::vector<val> out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) out.push_back(v[i]);
    return out;
}

std::vector<std::string> objectKeys(const val& v, const std::string& what) {
    if (!isObject(v) || val::global("Array").call<bool>("isArray", v)) throw InputError(what + " must be an object");
    std::vector<std::string> out;
    for (const val& key : arrayItems(val::global("Object").call<val>("keys", v), what)) out.push_back(key.as<std::string>());
    return out;
}

std::map<std::string, std::string> stringMap(const val& v, const std::string& what, bool expressions) {
    std::map<std::string, std::string> out;
    for (const std::string& key : objectKeys(v, what)) {
        const val item = v[key];
        out[key] = expressions ? expression(item, what + "." + key) : requireString(item, what + "." + key);
    }
    return out;
}

val point(const k::Point3& p) {
    val out = val::array();
    out.call<void>("push", p[0]);
    out.call<void>("push", p[1]);
    out.call<void>("push", p[2]);
    return out;
}

val stringArray(const std::vector<std::string>& items) {
    val out = val::array();
    for (const std::string& s : items) out.call<void>("push", s);
    return out;
}

// ------------------------------------------------------------------ tables <-> JS

val tableToJs(const m::FeatureTable& t) {
    val o = val::object();
    o.set("columns", stringArray(t.columns));
    val rows = val::array();
    for (const auto& r : t.rows) rows.call<void>("push", stringArray(r));
    o.set("rows", rows);
    return o;
}

m::FeatureTable tableFromJs(const val& v, const std::string& what) {
    if (!isObject(v)) throw InputError(what + " must be an object {columns, rows}");
    m::FeatureTable t;
    if (present(v["columns"])) {
        const val cols = v["columns"];
        const unsigned n = cols["length"].as<unsigned>();
        for (unsigned i = 0; i < n; ++i) t.columns.push_back(requireString(cols[i], what + ".columns"));
    }
    if (present(v["rows"])) {
        const val rows = v["rows"];
        const unsigned n = rows["length"].as<unsigned>();
        for (unsigned i = 0; i < n; ++i) {
            const val row = rows[i];
            std::vector<std::string> cells;
            const unsigned w = row["length"].as<unsigned>();
            for (unsigned c = 0; c < w; ++c) {
                const val cell = row[c];
                // A number is accepted as a cell; null/undefined is an empty cell.
                if (!present(cell)) cells.emplace_back();
                else if (cell.isNumber()) cells.push_back(expression(cell, what + ".rows"));
                else cells.push_back(requireString(cell, what + ".rows"));
            }
            t.rows.push_back(std::move(cells));
        }
    }
    return t;
}

std::map<std::string, m::FeatureTable> tablesFromJs(const val& v, const std::string& what) {
    std::map<std::string, m::FeatureTable> out;
    for (const std::string& key : objectKeys(v, what)) out[key] = tableFromJs(v[key], what + "." + key);
    return out;
}

// ------------------------------------------------------------------ sketch data <-> JS

val placementJs(const m::SketchPlacement& p) {
    auto dir = [](const gp_Dir& d) { return point({d.X(), d.Y(), d.Z()}); };
    val o = val::object();
    const gp_Pnt c = p.origin();
    o.set("origin", point({c.X(), c.Y(), c.Z()}));
    o.set("xDirection", dir(p.xDirection()));
    o.set("yDirection", dir(p.yDirection()));
    o.set("normal", dir(p.normal()));
    return o;
}

val pointsJs(const std::vector<m::SketchPointDef>& pts) {
    val points = val::array();
    for (const auto& p : pts) {
        val o = val::object();
        o.set("x", p.x);
        o.set("y", p.y);
        o.set("fixed", p.fixed);
        points.call<void>("push", o);
    }
    return points;
}

val geometryJs(const m::SketchGeometryDef& g) {
    val o = val::object();
    o.set("type", std::string(m::toString(g.type)));
    o.set("start", g.start);
    o.set("end", g.end);
    o.set("center", g.center);
    o.set("radius", g.radius);
    o.set("counterClockwise", g.counterClockwise);
    o.set("construction", g.construction);
    o.set("projection", g.projection);
    if (g.type == m::SketchGeometryType::Ellipse || g.type == m::SketchGeometryType::EllipticalArc) {
        o.set("focus", g.focus);
    }
    if (g.type == m::SketchGeometryType::BSpline || g.type == m::SketchGeometryType::InterpolatedSpline) {
        val poles = val::array(), knots = val::array(), mults = val::array(), weights = val::array();
        for (int q : g.poles) poles.call<void>("push", q);
        for (double k : g.knots) knots.call<void>("push", k);
        for (int k : g.multiplicities) mults.call<void>("push", k);
        for (double w : g.weights) weights.call<void>("push", w);
        o.set("poles", poles);
        if (g.type == m::SketchGeometryType::BSpline) {
            o.set("degree", g.degree);
            o.set("knots", knots);
            o.set("multiplicities", mults);
            o.set("weights", weights);
            o.set("periodic", g.periodic);
        }
    }
    // Sketch level 2 (docs/modeling/SKETCH.md): only the fields of the type.
    if (g.type == m::SketchGeometryType::InterpolatedSpline) {
        val tangents = val::array();
        for (const auto& t : g.tangents) {
            val to = val::object();
            to.set("index", t.index);
            to.set("angle", t.angle);
            to.set("weight", t.weight);
            tangents.call<void>("push", to);
        }
        o.set("tangents", tangents);
    }
    if (g.type == m::SketchGeometryType::Conic || g.type == m::SketchGeometryType::Parabola) o.set("control", g.control);
    if (g.type == m::SketchGeometryType::Conic) o.set("rho", g.rho);
    if (g.type == m::SketchGeometryType::BlockInstance) {
        o.set("block", g.block);
        o.set("angle", g.angle);
        o.set("scale", g.scale);
    }
    if (g.type == m::SketchGeometryType::Text) {
        // Text (docs/modeling/TEXT_WRAP.md): `center` is the anchor point, `base` an earlier curve to run along.
        o.set("text", g.text);
        o.set("font", g.font);
        o.set("height", g.height);
        o.set("angle", g.angle);
        o.set("slant", g.slant);
        o.set("spacing", g.spacing);
        o.set("offset", g.offset);
        o.set("alignH", g.alignH);
        o.set("alignV", g.alignV);
        o.set("base", g.base);
    }
    if (g.type == m::SketchGeometryType::Derived) {
        val sources = val::array();
        for (int s : g.sources) sources.call<void>("push", s);
        o.set("derive", g.derive);
        o.set("sources", sources);
        o.set("distance", g.distance);
    }
    return o;
}

val toJs(const m::SketchData& d) {
    val geometry = val::array();
    for (const auto& g : d.geometry) geometry.call<void>("push", geometryJs(g));
    val constraints = val::array();
    for (const auto& c : d.constraints) {
        val o = val::object();
        o.set("type", std::string(m::toString(c.type)));
        o.set("a", c.a);
        o.set("b", c.b);
        o.set("c", c.c);
        o.set("value", c.value);
        if (c.driven) o.set("driven", true);
        constraints.call<void>("push", o);
    }
    val regions = val::array();
    for (m::SketchEntityId r : d.regions) regions.call<void>("push", static_cast<double>(r));
    val out = val::object();
    out.set("points", pointsJs(d.points));
    out.set("geometry", geometry);
    out.set("constraints", constraints);
    out.set("regions", regions);
    if (!d.blocks.empty()) {
        val blocks = val::array();
        for (const auto& b : d.blocks) {
            val bo = val::object();
            bo.set("name", b.name);
            bo.set("points", pointsJs(b.points));
            val bg = val::array();
            for (const auto& g : b.geometry) bg.call<void>("push", geometryJs(g));
            bo.set("geometry", bg);
            blocks.call<void>("push", bo);
        }
        out.set("blocks", blocks);
    }
    return out;
}

std::vector<m::SketchPointDef> pointsFromJs(const val& v, const std::string& base) {
    std::vector<m::SketchPointDef> out;
    std::size_t i = 0;
    for (const val& p : arrayItems(v, base)) {
        const std::string what = base + "[" + std::to_string(i++) + "]";
        out.push_back({expression(p["x"], what + ".x"), expression(p["y"], what + ".y"), optionalBool(p, "fixed", false, what)});
    }
    return out;
}

m::SketchGeometryDef geometryFromJs(const val& g, const std::string& what) {
    m::SketchGeometryDef def;
    const std::string type = requireString(g["type"], what + ".type");
    const auto t = m::sketchGeometryTypeFromString(type);
    if (!t) {
        throw InputError(what + ".type: unknown curve type '" + type +
                         "' (line, circle, arc, ellipse, elliptical-arc, bspline, interpolated-spline, conic, parabola, block-instance, derived, text)");
    }
    def.type = *t;
    def.start = optionalInt(g, "start", -1, what);
    def.end = optionalInt(g, "end", -1, what);
    def.center = optionalInt(g, "center", -1, what);
    if (present(g["radius"])) def.radius = expression(g["radius"], what + ".radius");
    def.counterClockwise = optionalBool(g, "counterClockwise", true, what);
    def.construction = optionalBool(g, "construction", false, what);
    def.projection = optionalInt(g, "projection", -1, what);
    def.focus = optionalInt(g, "focus", -1, what);
    def.degree = optionalInt(g, "degree", 3, what);
    def.periodic = optionalBool(g, "periodic", false, what);
    def.control = optionalInt(g, "control", -1, what);
    def.block = optionalInt(g, "block", -1, what);
    if (present(g["rho"])) def.rho = expression(g["rho"], what + ".rho");
    if (present(g["angle"])) def.angle = expression(g["angle"], what + ".angle");
    if (present(g["scale"])) def.scale = expression(g["scale"], what + ".scale");
    if (def.type == m::SketchGeometryType::Text) {
        if (present(g["text"])) def.text = requireString(g["text"], what + ".text");
        if (present(g["font"])) def.font = requireString(g["font"], what + ".font");
        if (present(g["height"])) def.height = expression(g["height"], what + ".height");
        if (present(g["slant"])) def.slant = expression(g["slant"], what + ".slant");
        if (present(g["spacing"])) def.spacing = expression(g["spacing"], what + ".spacing");
        if (present(g["offset"])) def.offset = expression(g["offset"], what + ".offset");
        if (present(g["alignH"])) def.alignH = requireString(g["alignH"], what + ".alignH");
        if (present(g["alignV"])) def.alignV = requireString(g["alignV"], what + ".alignV");
        def.base = optionalInt(g, "base", -1, what);
    }
    if (present(g["distance"])) def.distance = expression(g["distance"], what + ".distance");
    if (present(g["derive"])) def.derive = requireString(g["derive"], what + ".derive");
    if (present(g["sources"])) {
        for (const val& q : arrayItems(g["sources"], what + ".sources")) def.sources.push_back(requireInt(q, what + ".sources[]"));
    }
    if (present(g["tangents"])) {
        std::size_t n = 0;
        for (const val& q : arrayItems(g["tangents"], what + ".tangents")) {
            const std::string tw = what + ".tangents[" + std::to_string(n++) + "]";
            m::SketchTangentDef td;
            td.index = requireInt(q["index"], tw + ".index");
            if (present(q["angle"])) td.angle = expression(q["angle"], tw + ".angle");
            if (present(q["weight"])) td.weight = expression(q["weight"], tw + ".weight");
            def.tangents.push_back(std::move(td));
        }
    }
    if (present(g["poles"])) {
        for (const val& q : arrayItems(g["poles"], what + ".poles")) def.poles.push_back(requireInt(q, what + ".poles[]"));
    }
    if (present(g["multiplicities"])) {
        for (const val& q : arrayItems(g["multiplicities"], what + ".multiplicities")) {
            def.multiplicities.push_back(requireInt(q, what + ".multiplicities[]"));
        }
    }
    for (const char* field : {"knots", "weights"}) {
        if (!present(g[field])) continue;
        auto& out = std::string(field) == "knots" ? def.knots : def.weights;
        for (const val& q : arrayItems(g[field], what + "." + field)) {
            if (!q.isNumber()) throw InputError(what + "." + field + "[] must be a number");
            out.push_back(q.as<double>());
        }
    }
    return def;
}

m::SketchData sketchFromJs(const val& v) {
    if (!isObject(v)) throw InputError("sketch must be an object");
    m::SketchData d;
    d.points = pointsFromJs(v["points"], "sketch.points");
    std::size_t i = 0;
    for (const val& g : arrayItems(v["geometry"], "sketch.geometry")) {
        d.geometry.push_back(geometryFromJs(g, "sketch.geometry[" + std::to_string(i++) + "]"));
    }
    if (present(v["blocks"])) {
        i = 0;
        for (const val& b : arrayItems(v["blocks"], "sketch.blocks")) {
            const std::string what = "sketch.blocks[" + std::to_string(i++) + "]";
            m::SketchBlockDef def;
            def.name = present(b["name"]) ? requireString(b["name"], what + ".name") : std::string();
            def.points = pointsFromJs(b["points"], what + ".points");
            std::size_t j = 0;
            for (const val& g : arrayItems(b["geometry"], what + ".geometry")) {
                def.geometry.push_back(geometryFromJs(g, what + ".geometry[" + std::to_string(j++) + "]"));
            }
            d.blocks.push_back(std::move(def));
        }
    }
    i = 0;
    const val constraints = v["constraints"];
    if (present(constraints)) {
        for (const val& c : arrayItems(constraints, "sketch.constraints")) {
            const std::string what = "sketch.constraints[" + std::to_string(i++) + "]";
            m::SketchConstraintDef def;
            const std::string type = requireString(c["type"], what + ".type");
            const auto t = m::sketchConstraintTypeFromString(type);
            if (!t) throw InputError(what + ".type: unknown constraint type '" + type + "'");
            def.type = *t;
            def.a = optionalInt(c, "a", -1, what);
            def.b = optionalInt(c, "b", -1, what);
            def.c = optionalInt(c, "c", -1, what);
            if (present(c["value"])) def.value = expression(c["value"], what + ".value");
            def.driven = optionalBool(c, "driven", false, what);
            d.constraints.push_back(std::move(def));
        }
    }
    const val regions = v["regions"];
    if (present(regions)) {
        for (const val& r : arrayItems(regions, "sketch.regions")) {
            const int id = requireInt(r, "sketch.regions[]");
            if (id < 1) throw InputError("sketch.regions: entity ids start at 1");
            d.regions.push_back(static_cast<m::SketchEntityId>(id));
        }
    }
    return d;
}

// ------------------------------------------------------------------ references <-> JS

m::ElementKind kindFromJs(const val& v, const std::string& what) {
    const std::string text = requireString(v, what);
    const auto kind = m::elementKindFromString(text);
    if (!kind) throw InputError(what + ": unknown element kind '" + text + "' (face, edge, vertex)");
    return *kind;
}

val toJs(const m::GeometricSignature& s) {
    val o = val::object();
    o.set("valid", s.valid);
    o.set("kind", std::string(m::toString(s.kind)));
    o.set("geometry", s.geometry);
    o.set("center", point(s.center));
    o.set("hasDirection", s.hasDirection);
    o.set("direction", point(s.direction));
    o.set("radius", s.radius);
    o.set("size", s.size);
    return o;
}

k::Point3 pointFromJs(const val& v, const std::string& what) {
    const std::vector<val> items = arrayItems(v, what);
    if (items.size() != 3) throw InputError(what + " must have 3 components");
    k::Point3 p{};
    for (std::size_t i = 0; i < 3; ++i) {
        if (!items[i].isNumber()) throw InputError(what + " must hold numbers");
        p[i] = items[i].as<double>();
    }
    return p;
}

val toJs(const m::TopoReference& r) {
    val o = val::object();
    o.set("name", r.name);
    o.set("kind", std::string(m::toString(r.kind)));
    o.set("signature", toJs(r.signature));
    return o;
}

m::TopoReference referenceFromJs(const val& v, const std::string& what) {
    if (!isObject(v)) throw InputError(what + " must be a reference object {name, kind, signature}");
    m::TopoReference r;
    r.name = requireString(v["name"], what + ".name");
    r.kind = kindFromJs(v["kind"], what + ".kind");
    const val s = v["signature"];
    if (present(s)) {
        r.signature.valid = optionalBool(s, "valid", false, what + ".signature");
        if (r.signature.valid) {
            r.signature.kind = kindFromJs(s["kind"], what + ".signature.kind");
            r.signature.geometry = requireString(s["geometry"], what + ".signature.geometry");
            r.signature.center = pointFromJs(s["center"], what + ".signature.center");
            r.signature.hasDirection = optionalBool(s, "hasDirection", false, what + ".signature");
            r.signature.direction = pointFromJs(s["direction"], what + ".signature.direction");
            if (!s["radius"].isNumber() || !s["size"].isNumber()) {
                throw InputError(what + ".signature: radius and size must be numbers");
            }
            r.signature.radius = s["radius"].as<double>();
            r.signature.size = s["size"].as<double>();
        }
    }
    return r;
}

std::map<std::string, std::vector<m::TopoReference>> referencesFromJs(const val& v, const std::string& what) {
    std::map<std::string, std::vector<m::TopoReference>> out;
    for (const std::string& slot : objectKeys(v, what)) {
        std::vector<m::TopoReference> refs;
        std::size_t i = 0;
        for (const val& r : arrayItems(v[slot], what + "." + slot)) {
            refs.push_back(referenceFromJs(r, what + "." + slot + "[" + std::to_string(i++) + "]"));
        }
        out[slot] = std::move(refs);
    }
    return out;
}


// ---- 3D sketch (docs/modeling/SKETCH3D.md): the data travel as plain JS objects, converted through JSON text.
m::Sketch3DData sketch3dFromJs(const val& v) {
    if (!isObject(v)) throw InputError("3D sketch data must be an object");
    const std::string text = val::global("JSON").call<std::string>("stringify", v);
    auto d = m::sketch3dFromJson(text);
    if (!d) throw InputError(d.error().message);
    return std::move(d).value();
}

val sketch3dToJs(const m::Sketch3DData& d) {
    return val::global("JSON").call<val>("parse", m::sketch3dToJson(d));
}

val polylineOf(const TopoDS_Edge& e) {
    val line = val::array();
    if (e.IsNull()) return line;
    BRepAdaptor_Curve ac(e);
    GCPnts_TangentialDeflection pts(ac, 0.08, 1e-3, 2);
    for (int k = 1; k <= pts.NbPoints(); ++k) {
        const gp_Pnt p = pts.Value(k);
        line.call<void>("push", point({p.X(), p.Y(), p.Z()}));
    }
    return line;
}

val sketch3dResultToJs(const m::Sketch3DResult& r) {
    val o = val::object();
    o.set("status", std::string(bendcore::modeling::sketch3d::toString(r.status)));
    o.set("definition", r.definition);
    o.set("dof", r.dof);
    o.set("message", r.message);
    val pts = val::array(), pd = val::array(), gd = val::array(), names = val::array(), conf = val::array(),
        red = val::array(), vals = val::array(), res = val::array();
    for (const auto& p : r.points) pts.call<void>("push", point({p[0], p[1], p[2]}));
    for (bool b : r.pointDefined) pd.call<void>("push", b);
    for (bool b : r.geometryDefined) gd.call<void>("push", b);
    for (const auto& n : r.constraintNames) names.call<void>("push", n);
    for (int k : r.conflicting) conf.call<void>("push", k);
    for (int k : r.redundant) red.call<void>("push", k);
    for (double v : r.constraintValues) vals.call<void>("push", v);
    for (double v : r.constraintResiduals) res.call<void>("push", v);
    o.set("points", pts);
    o.set("pointDefined", pd);
    o.set("geometryDefined", gd);
    o.set("constraintNames", names);
    o.set("conflicting", conf);
    o.set("redundant", red);
    o.set("constraintValues", vals);
    o.set("constraintResiduals", res);
    return o;
}

// ------------------------------------------------------------------ document views

val violationsToJs(const std::vector<m::RuleViolation>& list) {
    val out = val::array();
    for (const auto& v : list) {
        val o = val::object();
        o.set("id", v.id);
        o.set("severity", std::string(m::toString(v.severity)));
        o.set("message", v.message);
        o.set("messageEn", v.messageEn);
        o.set("condition", v.condition);
        o.set("detail", v.detail);
        o.set("text", v.text);
        out.call<void>("push", o);
    }
    return out;
}

val toJs(const m::RebuildReport& r) {
    val o = val::object();
    o.set("recomputed", stringArray(r.recomputed));
    o.set("reused", stringArray(r.reused));
    o.set("fromCache", stringArray(r.fromCache));
    o.set("failed", stringArray(r.failed));
    o.set("rulesOk", r.rulesOk());
    o.set("violations", violationsToJs(r.violations));
    return o;
}

val toJs(const std::vector<m::TransactionInfo>& items) {
    val out = val::array();
    for (const auto& t : items) {
        val o = val::object();
        o.set("name", t.name);
        o.set("edits", static_cast<double>(t.edits));
        out.call<void>("push", o);
    }
    return out;
}


// Frame node (docs/modeling/FRAMES.md): members with the measured length, cut angles, masses, and the cut list.
val cutRowToJs(const m::CutListRow& r) {
    val o = val::object();
    o.set("position", r.position);
    o.set("standard", r.standard);
    o.set("designation", r.designation);
    o.set("length", r.length);
    o.set("angle1", r.angle[0]);
    o.set("angle2", r.angle[1]);
    o.set("endKind1", r.endKind[0]);
    o.set("endKind2", r.endKind[1]);
    o.set("kind", r.kind);
    o.set("quantity", r.quantity);
    o.set("massEach", r.massEach);
    o.set("massTotal", r.massTotal);
    val segs = val::array();
    for (int s : r.segments) segs.call<void>("push", s);
    o.set("segments", segs);
    val bodies = val::array();
    for (const auto& b : r.bodies) bodies.call<void>("push", b);
    o.set("bodies", bodies);
    return o;
}

// Mesh node result (docs/modeling/MESH_TO_BREP.md): {mesh, fitted, closed, triangles, skipped, faces, shells,
// nonManifoldEdges, freeEdges: [{a, b}], regions: [{index, kind, triangles, area, origin, axis, radius, halfAngle,
// maxError, rmsError, built}], tolerance, facets, warnings}.
val meshResultToJs(const m::MeshNodeResult& r) {
    val o = val::object();
    o.set("mesh", r.mesh);
    o.set("fitted", r.fitted);
    o.set("closed", r.info.closed);
    o.set("triangles", static_cast<double>(r.info.triangles));
    o.set("skipped", static_cast<double>(r.info.skipped));
    o.set("faces", static_cast<double>(r.info.faces));
    o.set("shells", static_cast<double>(r.info.shells));
    o.set("nonManifoldEdges", static_cast<double>(r.info.nonManifoldEdges));
    val free = val::array();
    for (const auto& e : r.info.freeEdges) {
        val f = val::object();
        f.set("a", point(e.a));
        f.set("b", point(e.b));
        free.call<void>("push", f);
    }
    o.set("freeEdges", free);
    val regions = val::array();
    for (std::size_t i = 0; i < r.regions.size(); ++i) {
        const m::MeshRegion& g = r.regions[i];
        val e = val::object();
        e.set("index", static_cast<double>(i));
        e.set("kind", std::string(m::toString(g.kind)));
        e.set("triangles", static_cast<double>(g.triangles.size()));
        e.set("area", g.area);
        e.set("origin", point(g.origin));
        e.set("axis", point(g.axis));
        e.set("radius", g.radius);
        e.set("halfAngle", g.halfAngle);
        e.set("maxError", g.maxError);
        e.set("rmsError", g.rmsError);
        e.set("built", g.built);
        regions.call<void>("push", e);
    }
    o.set("regions", regions);
    o.set("tolerance", r.tolerance);
    o.set("facets", static_cast<double>(r.facets));
    val warnings = val::array();
    for (const auto& w : r.warnings) warnings.call<void>("push", w);
    o.set("warnings", warnings);
    return o;
}

// Weld seams (docs/modeling/FRAMES.md section 9): type, leg, length, the text of the mark by GOST 2.312, the
// pieces for the drawing.
val weldsToJs(const std::vector<m::WeldSeam>& welds) {
    val a = val::array();
    for (const auto& w : welds) {
        val e = val::object();
        e.set("name", w.name);
        e.set("kind", w.kind);
        e.set("standard", w.standard);
        e.set("designation", w.designation);
        e.set("bodyA", w.bodyA);
        e.set("bodyB", w.bodyB);
        e.set("leg", w.leg);
        e.set("length", w.length);
        e.set("dashLength", w.dashLength);
        e.set("pitch", w.pitch);
        e.set("pattern", w.pattern);
        e.set("contour", w.contour);
        e.set("field", w.field);
        e.set("visible", w.visible);
        e.set("volume", w.volume);
        e.set("mass", w.mass);
        e.set("edgeCount", w.edgeCount);
        e.set("anchor", point({w.anchor.X(), w.anchor.Y(), w.anchor.Z()}));
        const m::WeldMark mark = m::weldMark(w);
        e.set("standardText", mark.standardText);
        e.set("sizeText", mark.sizeText);
        val segs = val::array();
        for (const auto& [p0, p1] : w.segments) {
            val s = val::array();
            s.call<void>("push", point({p0.X(), p0.Y(), p0.Z()}));
            s.call<void>("push", point({p1.X(), p1.Y(), p1.Z()}));
            segs.call<void>("push", s);
        }
        e.set("segments", segs);
        val bodies = val::array();
        for (const auto& b : w.bodies) bodies.call<void>("push", b);
        e.set("bodies", bodies);
        a.call<void>("push", e);
    }
    return a;
}

val frameToJs(const m::FrameResult& f) {
    val o = val::object();
    val members = val::array();
    for (const auto& m : f.members) {
        val e = val::object();
        e.set("segment", m.segment);
        e.set("position", m.position);
        e.set("index", m.index);
        e.set("bodyName", m.bodyName);
        e.set("standard", m.profile.standard);
        e.set("designation", m.profile.designation);
        e.set("length", m.length);
        e.set("axisLength", m.axisLength);
        e.set("angle1", m.angle[0]);
        e.set("angle2", m.angle[1]);
        e.set("endKind1", m.endKind[0]);
        e.set("endKind2", m.endKind[1]);
        e.set("area", m.area);
        e.set("massPerMeter", m.massPerMeter);
        e.set("tableMassPerMeter", m.tableMassPerMeter);
        e.set("mass", m.mass);
        e.set("origin", point({m.origin.X(), m.origin.Y(), m.origin.Z()}));
        e.set("direction", point({m.direction.X(), m.direction.Y(), m.direction.Z()}));
        members.call<void>("push", e);
    }
    o.set("members", members);
    val rows = val::array();
    for (const auto& r : f.rows) rows.call<void>("push", cutRowToJs(r));
    o.set("rows", rows);
    val parts = val::array();
    for (const auto& p : f.parts) {
        val e = val::object();
        e.set("kind", p.kind);
        e.set("bodyName", p.bodyName);
        e.set("host", p.host);
        e.set("host2", p.host2);
        e.set("size", p.size);
        e.set("thickness", p.thickness);
        e.set("area", p.area);
        e.set("volume", p.volume);
        e.set("mass", p.mass);
        parts.call<void>("push", e);
    }
    o.set("parts", parts);
    o.set("welds", weldsToJs(f.welds));
    val warnings = val::array();
    for (const auto& w : f.warnings) warnings.call<void>("push", w);
    o.set("warnings", warnings);
    return o;
}

// Curve node (docs/modeling/CURVES_LEVEL2.md): kind, length, closed flag, components, helix axis,
// deviation of an equation curve and the polylines (one per connected part) that the viewport draws.
val curveToJs(const m::CurveResult& c) {
    val o = val::object();
    o.set("kind", c.kind);
    o.set("length", c.length);
    o.set("closed", c.closed);
    o.set("components", c.components);
    o.set("deviation", c.deviation);
    if (c.sketch3d) o.set("dof", c.sketch3d->dof);
    if (!c.faces.empty()) {
        // Wrap node: the kind of the mapping, the wrapped regions and their area.
        o.set("surface", c.surface);
        o.set("regions", static_cast<double>(c.faces.size()));
        o.set("area", c.faceArea);
    }
    if (c.axis) {
        o.set("axisOrigin", point({c.axis->Location().X(), c.axis->Location().Y(), c.axis->Location().Z()}));
        o.set("axisDirection", point({c.axis->Direction().X(), c.axis->Direction().Y(), c.axis->Direction().Z()}));
    }
    val lines = val::array();
    const double deflection = std::max(1e-3, 2e-4 * std::max(1.0, c.length));
    for (const TopoDS_Wire& w : m::curveWires(c.shape)) {
        val line = val::array();
        gp_Pnt last;
        bool any = false;
        for (BRepTools_WireExplorer ex(w); ex.More(); ex.Next()) {
            BRepAdaptor_Curve ac(ex.Current());
            // Angle step 0.08 rad (4.6 degrees) and chord deflection: the points follow every turn.
            GCPnts_TangentialDeflection pts(ac, 0.08, deflection, 2);
            const int n = pts.NbPoints();
            const bool reversed = ex.Current().Orientation() == TopAbs_REVERSED;
            for (int k = 1; k <= n; ++k) {
                const gp_Pnt p = pts.Value(reversed ? n + 1 - k : k);
                if (any && p.Distance(last) < 1e-9) continue;
                line.call<void>("push", point({p.X(), p.Y(), p.Z()}));
                last = p;
                any = true;
            }
        }
        lines.call<void>("push", line);
    }
    o.set("polylines", lines);
    return o;
}

val featureView(const m::FeatureInfo& f, std::size_t index) {
    val o = val::object();
    o.set("index", static_cast<double>(index));
    o.set("id", f.id);
    o.set("type", f.type);
    o.set("label", f.label);
    o.set("suppressed", f.suppressed);
    o.set("state", std::string(m::toString(f.state)));
    o.set("orientation", f.orientation);
    o.set("messages", stringArray(f.messages));
    val params = val::object();
    for (const auto& [name, expr] : f.parameters) params.set(name, expr);
    o.set("parameters", params);
    val values = val::object();
    for (const auto& [name, v] : f.values) values.set(name, v);
    o.set("values", values);
    val options = val::object();
    for (const auto& [name, v] : f.options) options.set(name, v);
    o.set("options", options);
    val links = val::object();
    for (const auto& [slot, target] : f.links) links.set(slot, target);
    o.set("links", links);
    val refs = val::object();
    for (const auto& [slot, list] : f.references) {
        val arr = val::array();
        for (const auto& r : list) arr.call<void>("push", toJs(r));
        refs.set(slot, arr);
    }
    o.set("references", refs);
    val tables = val::object();
    for (const auto& [name, t] : f.tables) tables.set(name, tableToJs(t));
    o.set("tables", tables);
    val reports = val::array();
    for (const auto& rep : f.referenceReports) {
        val r = val::object();
        r.set("slot", rep.slot);
        r.set("name", rep.reference.name);
        r.set("kind", std::string(m::toString(rep.reference.kind)));
        r.set("method", std::string(m::toString(rep.resolution.method)));
        r.set("names", stringArray(rep.resolution.names));
        r.set("detail", rep.resolution.detail);
        reports.call<void>("push", r);
    }
    o.set("referenceReports", reports);
    o.set("hasBody", static_cast<bool>(f.output));
    if (f.sketch) o.set("sketch", toJs(*f.sketch));
    if (f.sketchResult) {
        val s = val::object();
        s.set("dof", f.sketchResult->dof);
        s.set("solverStatus", f.sketchResult->solverStatus);
        s.set("curves", static_cast<double>(f.sketchResult->curves.size()));
        s.set("regions", static_cast<double>(f.sketchResult->regions.size()));
        s.set("standalonePoints", static_cast<double>(f.sketchResult->standalonePoints.size()));
        s.set("hasFaces", static_cast<bool>(f.sketchResult->faces));
        s.set("definition", f.sketchResult->definition);
        val redundant = val::array(), pointDefined = val::array(), entityDefined = val::array(), values = val::array();
        for (int k : f.sketchResult->redundant) redundant.call<void>("push", k);
        for (bool b : f.sketchResult->pointDefined) pointDefined.call<void>("push", b);
        for (bool b : f.sketchResult->entityDefined) entityDefined.call<void>("push", b);
        for (double v : f.sketchResult->constraintValues) values.call<void>("push", v);
        s.set("redundant", redundant);
        s.set("pointDefined", pointDefined);
        s.set("entityDefined", entityDefined);
        s.set("constraintValues", values);
        s.set("placement", placementJs(f.sketchResult->placement));
        o.set("sketchResult", s);
    }
    if (f.datum) {
        val d = val::object();
        if (f.datum->plane) {
            const gp_Pln& p = *f.datum->plane;
            d.set("planeOrigin", point({p.Location().X(), p.Location().Y(), p.Location().Z()}));
            const gp_Dir n = p.Axis().Direction();
            d.set("planeNormal", point({n.X(), n.Y(), n.Z()}));
        }
        if (f.datum->axis) {
            const gp_Ax1& a = *f.datum->axis;
            d.set("axisOrigin", point({a.Location().X(), a.Location().Y(), a.Location().Z()}));
            d.set("axisDirection", point({a.Direction().X(), a.Direction().Y(), a.Direction().Z()}));
        }
        if (f.datum->point) {
            const gp_Pnt& p = *f.datum->point;
            d.set("point", point({p.X(), p.Y(), p.Z()}));
        }
        if (f.datum->csys) {
            const gp_Ax3& c = *f.datum->csys;
            auto dir = [](const gp_Dir& v) { return point({v.X(), v.Y(), v.Z()}); };
            val cs = val::object();
            cs.set("origin", point({c.Location().X(), c.Location().Y(), c.Location().Z()}));
            cs.set("x", dir(c.XDirection()));
            cs.set("y", dir(c.YDirection()));
            cs.set("z", dir(c.Direction()));
            d.set("csys", cs);
        }
        o.set("datum", d);
    }
    if (f.curve) o.set("curve", curveToJs(*f.curve));
    if (f.frame) o.set("frame", frameToJs(*f.frame));
    if (f.meshResult) o.set("meshResult", meshResultToJs(*f.meshResult));
    if (f.sketch3d) o.set("sketch3d", sketch3dToJs(*f.sketch3d));
    if (f.curve && f.curve->sketch3d) o.set("sketch3dResult", sketch3dResultToJs(*f.curve->sketch3d));
    return o;
}

// Shape addressed by a target string (see the file header).
m::NamedShape targetShape(const m::PartDocument& doc, const val& targetValue) {
    const std::string target = present(targetValue) ? requireString(targetValue, "target") : std::string("final");
    if (target == "final") return doc.finalShape();
    const auto colon = target.find(':');
    if (colon == std::string::npos) {
        throw InputError("unknown target '" + target + "' (final, before:<id>, after:<id>, sketch:<id>)");
    }
    const std::string kind = target.substr(0, colon);
    const std::string id = target.substr(colon + 1);
    if (kind == "before") {
        auto s = doc.inputOf(id);
        if (!s) throw InputError(s.error().message);
        return std::move(s).value();
    }
    auto info = doc.feature(id);
    if (!info) throw InputError(info.error().message);
    if (kind == "after") {
        if (!info.value().output) {
            throw InputError("feature '" + id + "' has no body result (state " +
                             std::string(m::toString(info.value().state)) + ")");
        }
        return *info.value().output;
    }
    if (kind == "sketch") {
        if (!info.value().sketchResult || !info.value().sketchResult->faces) {
            throw InputError("feature '" + id + "' has no sketch regions");
        }
        return *info.value().sketchResult->faces;
    }
    throw InputError("unknown target kind '" + kind + "' (final, before, after, sketch)");
}

// ------------------------------------------------------------------ module-level functions

// Registers a TrueType font for the texts of sketches (the module has no file system: the page passes the bytes of
// the font file once; docs/modeling/TEXT_WRAP.md). The first font is the default one of a text without a font name.
val registerTextFontJs(std::string bytes, std::string source) {
    return guarded([&] {
        std::vector<std::uint8_t> data(bytes.begin(), bytes.end());
        auto name = m::registerTextFont(std::move(data), source);
        if (!name) throw InputError("font '" + source + "': " + name.error().message);
        val out = val::object();
        out.set("name", name.value());
        out.set("fonts", static_cast<double>(m::textFonts().size()));
        return success(out);
    });
}

val modelingInfo() {
    val out = val::object();
    out.set("occtVersion", std::string(OCC_VERSION_COMPLETE));
    out.set("liveDocuments", static_cast<double>(documents().size()));
    out.set("formatVersion", m::PartDocument::kFormatVersion);
    out.set("threads", static_cast<double>(bendcore::wasm::threadCount()));
    return out;
}

val featureCatalog() {
    return guarded([] {
        val out = val::array();
        for (const std::string& type : registry()->types()) {
            const std::unique_ptr<m::Feature> f = registry()->create(type);
            val o = val::object();
            o.set("type", type);
            val params = val::array();
            for (const auto& p : f->parameterSpecs()) {
                val e = val::object();
                e.set("name", p.name);
                e.set("defaultExpression", p.defaultExpression);
                params.call<void>("push", e);
            }
            o.set("parameters", params);
            val refs = val::array();
            for (const auto& r : f->referenceSlots()) {
                val e = val::object();
                e.set("name", r.name);
                e.set("kind", std::string(m::toString(r.kind)));
                e.set("multiple", r.multiple);
                e.set("optional", r.optional);
                refs.call<void>("push", e);
            }
            o.set("references", refs);
            val options = val::array();
            for (const auto& s : f->optionSpecs()) {
                val e = val::object();
                e.set("name", s.name);
                e.set("allowed", stringArray(s.allowed));
                e.set("freeText", s.freeText);
                options.call<void>("push", e);
            }
            o.set("options", options);
            val links = val::array();
            for (const auto& l : f->linkSlots()) {
                val e = val::object();
                e.set("name", l.name);
                e.set("types", stringArray(l.types));
                e.set("optional", l.optional);
                links.call<void>("push", e);
            }
            o.set("links", links);
            val tables = val::array();
            for (const auto& t : f->tableSpecs()) {
                val e = val::object();
                e.set("name", t.name);
                e.set("columns", stringArray(t.columns));
                e.set("freeColumns", t.freeColumns);
                e.set("maxRows", static_cast<double>(t.maxRows));
                tables.call<void>("push", e);
            }
            o.set("tables", tables);
            o.set("hasSketch", f->hasSketchData());
            out.call<void>("push", o);
        }
        return success(out);
    });
}

// Library of frame profiles (docs/modeling/FRAMES.md): the standards with their sizes, the section area and the
// theoretical mass of a metre computed from the section, the anchors.
val frameProfiles() {
    return guarded([] {
        val out = val::object();
        val standards = val::array();
        for (const auto& st : m::frameProfileStandards()) {
            val e = val::object();
            e.set("id", st.id);
            e.set("title", st.title);
            e.set("source", st.source);
            e.set("kind", std::string(m::toString(st.kind)));
            e.set("verified", st.verified);
            val sizes = val::array();
            for (const auto& z : st.sizes) {
                val s = val::object();
                s.set("designation", z.designation);
                s.set("tableMass", z.mass);
                auto face = m::profileSection(st, z);
                const double area = face ? m::profileArea(face.value()) : 0.0;
                s.set("area", area);
                s.set("massPerMeter", area * 1e-6 * m::kFrameSteelDensity);
                sizes.call<void>("push", s);
            }
            e.set("sizes", sizes);
            standards.call<void>("push", e);
        }
        out.set("standards", standards);
        val anchors = val::array();
        for (const auto& a : m::profileAnchorNames()) anchors.call<void>("push", a);
        out.set("anchors", anchors);
        return success(out);
    });
}

// Cut list of a frame node (empty id: the last one) as rows, and as CSV.
val docCutList(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto rows = doc.cutList(present(id) ? requireString(id, "id") : std::string());
        if (!rows) return failure(rows.error());
        val a = val::array();
        for (const auto& r : rows.value()) a.call<void>("push", cutRowToJs(r));
        return success(a);
    });
}

val docWeldList(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto welds = doc.weldList(present(id) ? requireString(id, "id") : std::string());
        if (!welds) return failure(welds.error());
        return success(weldsToJs(welds.value()));
    });
}

val docExportCutListCsv(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto csv = doc.exportCutListCsv(present(id) ? requireString(id, "id") : std::string());
        if (!csv) return failure(csv.error());
        return success(val(csv.value()));
    });
}

// Standards base of the hole wizard (docs/modeling/HOLES.md): tables with their source and status,
// fastener clearance diameters (GOST 11284, ISO 273), counterbores and countersinks (GOST 12876),
// pin diameters (GOST 3128, ISO 2338) and the thread sizes of every standard.
val holeStandards() {
    return guarded([] {
        val out = val::object();
        val tables = val::array();
        for (const auto& t : m::holeStandardTables()) {
            val e = val::object();
            e.set("id", t.id);
            e.set("title", t.title);
            e.set("source", t.source);
            e.set("verified", t.verified);
            tables.call<void>("push", e);
        }
        out.set("tables", tables);
        val clearance = val::object();
        for (const char* standard : {"GOST 11284", "ISO 273"}) {
            val rows = val::array();
            const std::vector<double> sizes = m::clearanceThreadSizes(standard).value();
            for (double d : sizes) {
                val e = val::object();
                e.set("thread", d);
                val v = val::array();
                for (int row = 1; row <= 3; ++row) v.call<void>("push", m::clearanceDiameter(standard, d, row).value());
                e.set("diameters", v);
                rows.call<void>("push", e);
            }
            clearance.set(standard, rows);
        }
        out.set("clearance", clearance);
        val cb = val::array();
        for (double d : m::counterboreThreadSizes()) {
            const auto r = m::counterboreSize(d).value();
            val e = val::object();
            e.set("thread", r.thread);
            e.set("diameter", r.diameter);
            e.set("depth", r.depth);
            cb.call<void>("push", e);
        }
        out.set("counterbore", cb);
        val cs = val::array();
        for (double d : m::countersinkThreadSizes()) {
            const auto r = m::countersinkSize(d).value();
            val e = val::object();
            e.set("thread", r.thread);
            e.set("diameter", r.diameter);
            e.set("angle", r.angle * 180.0 / M_PI);
            cs.call<void>("push", e);
        }
        out.set("countersink", cs);
        val pins = val::object();
        for (const char* standard : {"GOST 3128", "ISO 2338"}) {
            val a = val::array();
            const std::vector<double> nominal = m::pinNominalDiameters(standard).value();
            for (double d : nominal) a.call<void>("push", d);
            pins.set(standard, a);
        }
        out.set("pins", pins);
        val threads = val::object();
        for (m::ThreadFamily f : {m::ThreadFamily::Metric, m::ThreadFamily::PipeParallel, m::ThreadFamily::PipeTaper,
                                  m::ThreadFamily::InchTaper, m::ThreadFamily::MetricTaper}) {
            val rows = val::array();
            for (const std::string& label : m::threadSizeLabels(f)) {
                const auto size = m::threadSize(f, label).value();
                val e = val::object();
                e.set("label", label);
                e.set("designation", m::threadSizeDesignation(size, m::ThreadHand::Right, true));
                e.set("nominal", size.nominal);
                e.set("pitch", size.pitch);
                e.set("minor", size.minor);
                e.set("drill", size.drill);
                e.set("taper", size.taper);
                e.set("standard", size.standard);
                rows.call<void>("push", e);
            }
            threads.set(m::toString(f), rows);
        }
        out.set("threads", threads);
        return success(out);
    });
}

// Sketch data built by SketchBuilder from profile templates:
//   {profiles: [{kind: 'rectangle', x, y, width, height}, {kind: 'circle', cx, cy, radius},
//               {kind: 'polygon', points: [[x, y], ...]}, {kind: 'point', x, y}]}
// Rectangle: fixed corner, horizontal/vertical sides and Distance dimensions; circle: fixed
// centre and Radius dimension; polygon: fixed corners; point: fixed standalone point (hole centre).
val sketchTemplate(val spec) {
    return guarded([&] {
        if (!isObject(spec)) throw InputError("sketchTemplate expects {profiles: [...]}");
        const std::vector<val> profiles = arrayItems(spec["profiles"], "profiles");
        if (profiles.empty()) throw InputError("profiles must not be empty");
        m::SketchBuilder b;
        std::vector<std::tuple<m::SketchEntityId, val, std::string>> texts;
        std::size_t i = 0;
        for (const val& p : profiles) {
            const std::string what = "profiles[" + std::to_string(i++) + "]";
            if (!isObject(p)) throw InputError(what + " must be an object");
            const std::string kind = requireString(p["kind"], what + ".kind");
            if (kind == "rectangle") {
                b.rectangle(expression(p["x"], what + ".x"), expression(p["y"], what + ".y"),
                            expression(p["width"], what + ".width"), expression(p["height"], what + ".height"));
            } else if (kind == "circle") {
                b.fixedCircle(expression(p["cx"], what + ".cx"), expression(p["cy"], what + ".cy"),
                              expression(p["radius"], what + ".radius"));
            } else if (kind == "polygon") {
                std::vector<std::pair<std::string, std::string>> corners;
                std::size_t j = 0;
                for (const val& c : arrayItems(p["points"], what + ".points")) {
                    const std::string cw = what + ".points[" + std::to_string(j++) + "]";
                    const std::vector<val> xy = arrayItems(c, cw);
                    if (xy.size() != 2) throw InputError(cw + " must be [x, y]");
                    corners.emplace_back(expression(xy[0], cw + "[0]"), expression(xy[1], cw + "[1]"));
                }
                if (corners.size() < 3) throw InputError(what + ".points: a polygon needs at least 3 corners");
                b.fixedPolygon(corners);
            } else if (kind == "polyline") {
                // Open chain of segments through fixed points: a guide, a path, a boundary curve.
                std::vector<int> through;
                std::size_t j = 0;
                for (const val& c : arrayItems(p["points"], what + ".points")) {
                    const std::string cw = what + ".points[" + std::to_string(j++) + "]";
                    const std::vector<val> xy = arrayItems(c, cw);
                    if (xy.size() != 2) throw InputError(cw + " must be [x, y]");
                    through.push_back(b.point(expression(xy[0], cw + "[0]"), expression(xy[1], cw + "[1]"), true));
                }
                if (through.size() < 2) throw InputError(what + ".points: a polyline needs at least 2 points");
                for (std::size_t q = 0; q + 1 < through.size(); ++q) b.line(through[q], through[q + 1]);
            } else if (kind == "point") {
                b.point(expression(p["x"], what + ".x"), expression(p["y"], what + ".y"), true);
            } else if (kind == "text") {
                // Text at the fixed anchor (x, y): the other fields are those of the geometry (docs/modeling/TEXT_WRAP.md).
                const int anchor = b.point(expression(p["x"], what + ".x"), expression(p["y"], what + ".y"), true);
                const m::SketchEntityId id = b.text(anchor, requireString(p["text"], what + ".text"), expression(p["height"], what + ".height"));
                texts.emplace_back(id, p, what);
            } else {
                throw InputError(what + ".kind: unknown profile '" + kind + "' (rectangle, circle, polygon, polyline, point, text)");
            }
        }
        m::SketchData data = b.build();
        for (const auto& [id, p, what] : texts) {
            m::SketchGeometryDef& g = data.geometry[static_cast<std::size_t>(id) - 1];
            if (present(p["font"])) g.font = requireString(p["font"], what + ".font");
            if (present(p["angle"])) g.angle = expression(p["angle"], what + ".angle");
            if (present(p["slant"])) g.slant = expression(p["slant"], what + ".slant");
            if (present(p["spacing"])) g.spacing = expression(p["spacing"], what + ".spacing");
            if (present(p["alignH"])) g.alignH = requireString(p["alignH"], what + ".alignH");
            if (present(p["alignV"])) g.alignV = requireString(p["alignV"], what + ".alignV");
        }
        return success(toJs(data));
    });
}

val docCreate() {
    return guarded([] {
        const std::uint32_t handle = nextHandle()++;
        documents().emplace(handle, std::make_unique<m::PartDocument>(registry()));
        return success(val(handle));
    });
}

val docLoad(val json) {
    return guarded([&] {
        const std::string text = requireString(json, "document JSON");
        m::RebuildReport report;
        auto doc = m::PartDocument::fromJson(text, registry(), &report);
        if (!doc) return failure(doc.error());
        const std::uint32_t handle = nextHandle()++;
        documents().emplace(handle, std::make_unique<m::PartDocument>(std::move(doc).value()));
        val out = val::object();
        out.set("handle", handle);
        out.set("report", toJs(report));
        return success(out);
    });
}

val docDispose(std::uint32_t handle) {
    if (documents().erase(handle) == 0) {
        return failure("InvalidInput", "unknown document handle " + std::to_string(handle) +
                                           " (never created or already disposed)");
    }
    return success(val::undefined());
}

val docSave(std::uint32_t handle, val options) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        m::SaveOptions o;
        if (present(options)) o.includeCache = optionalBool(options, "includeCache", false, "options");
        auto json = doc.toJson(o);
        if (!json) return failure(json.error());
        return success(val(json.value()));
    });
}

val status(const m::Status& s) { return s ? success(val::undefined()) : failure(s.error()); }

val docVariables(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const auto& [name, expr] : doc.variables()) {
            val o = val::object();
            o.set("name", name);
            o.set("expression", expr);
            auto v = doc.variableValue(name);
            if (v) {
                o.set("value", v.value());
                o.set("error", val::null());
            } else {
                o.set("value", val::null());
                o.set("error", v.error().message);
            }
            out.call<void>("push", o);
        }
        return success(out);
    });
}

val docSetVariable(std::uint32_t handle, val name, val expr) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        return status(doc.setVariable(requireString(name, "variable name"), expression(expr, "variable expression")));
    });
}

val docRemoveVariable(std::uint32_t handle, val name) {
    return withDocument(handle,
                        [&](m::PartDocument& doc) { return status(doc.removeVariable(requireString(name, "variable name"))); });
}

// ------------------------------------------------------------------ parametrization level 2

// Measure variables: [{name, quantity, after, a, b, unit, value (number|null), error, measuredAfter}].
val docMeasureVariables(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const auto& i : doc.measureVariables()) {
            val o = val::object();
            o.set("name", i.def.name);
            o.set("quantity", std::string(m::toString(i.def.quantity)));
            o.set("after", i.def.after);
            o.set("a", i.def.a ? toJs(*i.def.a) : val::null());
            o.set("b", i.def.b ? toJs(*i.def.b) : val::null());
            o.set("unit", i.unit);
            o.set("value", i.value ? val(*i.value) : val::null());
            o.set("error", i.error);
            o.set("measuredAfter", i.measuredAfter);
            out.call<void>("push", o);
        }
        return success(out);
    });
}

// spec {name, quantity: 'mass'|'volume'|'area'|'distance', after?: feature id, a?, b?: references}.
val docSetMeasureVariable(std::uint32_t handle, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(spec)) throw InputError("measure variable must be an object {name, quantity, after, a, b}");
        m::MeasureVariable v;
        v.name = requireString(spec["name"], "measure variable name");
        const std::string q = requireString(spec["quantity"], "measure variable quantity");
        auto quantity = m::measureQuantityFromString(q);
        if (!quantity) throw InputError("measure variable quantity must be mass, volume, area or distance, not '" + q + "'");
        v.quantity = *quantity;
        if (present(spec["after"])) v.after = requireString(spec["after"], "measure variable after");
        if (present(spec["a"])) v.a = referenceFromJs(spec["a"], "measure variable a");
        if (present(spec["b"])) v.b = referenceFromJs(spec["b"], "measure variable b");
        return status(doc.setMeasureVariable(std::move(v)));
    });
}

val docRemoveMeasureVariable(std::uint32_t handle, val name) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        return status(doc.removeMeasureVariable(requireString(name, "measure variable name")));
    });
}

// Rules: [{id, condition, message, messageEn, severity, satisfied, value (number|null), error}].
val docRules(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const auto& r : doc.rules()) {
            val o = val::object();
            o.set("id", r.rule.id);
            o.set("condition", r.rule.condition);
            o.set("message", r.rule.message);
            o.set("messageEn", r.rule.messageEn);
            o.set("severity", std::string(m::toString(r.rule.severity)));
            o.set("satisfied", r.satisfied);
            o.set("value", r.value ? val(*r.value) : val::null());
            o.set("error", r.error);
            out.call<void>("push", o);
        }
        return success(out);
    });
}

val docSetRule(std::uint32_t handle, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(spec)) throw InputError("rule must be an object {id, condition, message, messageEn, severity}");
        m::ParameterRule r;
        r.id = requireString(spec["id"], "rule id");
        r.condition = expression(spec["condition"], "rule condition");
        if (present(spec["message"])) r.message = requireString(spec["message"], "rule message");
        if (present(spec["messageEn"])) r.messageEn = requireString(spec["messageEn"], "rule messageEn");
        if (present(spec["severity"])) {
            const std::string sev = requireString(spec["severity"], "rule severity");
            auto parsed = m::ruleSeverityFromString(sev);
            if (!parsed) throw InputError("rule severity must be 'error' or 'warning', not '" + sev + "'");
            r.severity = *parsed;
        }
        return status(doc.setRule(std::move(r)));
    });
}

val docRemoveRule(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) { return status(doc.removeRule(requireString(id, "rule id"))); });
}

// Violations of the last rebuild: [{id, severity, message, messageEn, condition, detail, text}].
val docViolations(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) { return success(violationsToJs(doc.violations())); });
}

// Project variable sets live in the module (m::ProjectVariablesRegistry); a document is connected
// to one by name. {name, revision, variables: [{name, expression, comment}]}.
m::ProjectVariablesRegistry& projectRegistry() {
    static m::ProjectVariablesRegistry r;
    return r;
}

m::ProjectVariablesFile projectFileFromJs(const val& v) {
    if (!isObject(v)) throw InputError("project variables must be an object {name, variables: [{name, expression, comment}]}");
    m::ProjectVariablesFile f;
    f.name = requireString(v["name"], "project variables name");
    if (present(v["revision"])) {
        if (!v["revision"].isNumber()) throw InputError("project variables revision must be a number");
        f.revision = static_cast<std::uint64_t>(std::max(1.0, v["revision"].as<double>()));
    }
    std::size_t i = 0;
    for (const val& item : arrayItems(v["variables"], "project variables.variables")) {
        const std::string what = "project variables.variables[" + std::to_string(i++) + "]";
        if (!isObject(item)) throw InputError(what + " must be an object {name, expression, comment}");
        const std::string name = requireString(item["name"], what + ".name");
        if (f.find(name)) throw InputError(what + ": variable '" + name + "' is repeated");
        auto st = f.set(name, expression(item["expression"], what + ".expression"),
                        present(item["comment"]) ? requireString(item["comment"], what + ".comment") : std::string());
        if (!st) throw InputError(what + ": " + st.error().message);
    }
    return f;
}

val projectFileToJs(const m::ProjectVariablesFile& f, bool withValues) {
    val o = val::object();
    o.set("name", f.name);
    o.set("revision", static_cast<double>(f.revision));
    val arr = val::array();
    const auto values = f.evaluate();
    for (std::size_t i = 0; i < f.variables.size(); ++i) {
        val item = val::object();
        item.set("name", f.variables[i].name);
        item.set("expression", f.variables[i].expression);
        item.set("comment", f.variables[i].comment);
        if (withValues) {
            item.set("value", values[i].value ? val(*values[i].value) : val::null());
            item.set("error", values[i].error);
        }
        arr.call<void>("push", item);
    }
    o.set("variables", arr);
    return o;
}

// Documents attached to the set `name` that the change reached: the handles that were updated
// (already rebuilt); {revision, updated: [handle], failed: [{handle, message}]}.
val projectUpdateDocuments(const std::string& name) {
    val updated = val::array();
    val failed = val::array();
    for (auto& [handle, doc] : documents()) {
        const auto& link = doc->projectVariables();
        if (!link || link->source != name) continue;
        auto changed = projectRegistry().sync(*doc);
        if (!changed) {
            val f = val::object();
            f.set("handle", handle);
            f.set("message", changed.error().message);
            failed.call<void>("push", f);
        } else if (changed.value()) {
            doc->rebuild();
            updated.call<void>("push", handle);
        }
    }
    val out = val::object();
    out.set("updated", updated);
    out.set("failed", failed);
    return out;
}

// Publishes a set (validated; the revision grows when the content changed) and updates and
// rebuilds the documents connected to it: {revision, updated: [handle], failed: [...]}.
val projectVariablesPublish(val set) {
    return guarded([&] {
        auto rev = projectRegistry().publish(projectFileFromJs(set));
        if (!rev) return failure(rev.error());
        val out = projectUpdateDocuments(set["name"].as<std::string>());
        out.set("revision", static_cast<double>(rev.value()));
        return success(out);
    });
}

val projectVariablesGet(val name) {
    return guarded([&] {
        const auto* f = projectRegistry().find(requireString(name, "project variables name"));
        return success(f ? projectFileToJs(*f, true) : val::null());
    });
}

val projectVariablesNames() {
    return guarded([] { return success(stringArray(projectRegistry().names())); });
}

val projectVariablesRemove(val name) {
    return guarded([&] { return status(projectRegistry().remove(requireString(name, "project variables name"))); });
}

// File text of a set ("bendcore-variables") and its reading: toJson / fromJson of the library.
val projectVariablesToFile(val set) {
    return guarded([&] { return success(val(projectFileFromJs(set).toJson())); });
}

val projectVariablesFromFile(val text) {
    return guarded([&] {
        auto f = m::ProjectVariablesFile::fromJson(requireString(text, "project variables file"));
        if (!f) return failure(f.error());
        return success(projectFileToJs(f.value(), true));
    });
}

// Connects a document to a set of the module registry (by name) or to the set given as an object.
val docAttachProjectVariables(std::uint32_t handle, val setOrName, val source) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (setOrName.isString()) {
            const std::string name = setOrName.as<std::string>();
            const auto* f = projectRegistry().find(name);
            if (!f) throw InputError("there is no project variable set '" + name + "' in this module");
            return status(doc.attachProjectVariables(*f, name));
        }
        m::ProjectVariablesFile f = projectFileFromJs(setOrName);
        const std::string src = present(source) ? requireString(source, "source") : f.name;
        return status(doc.attachProjectVariables(std::move(f), src));
    });
}

val docDetachProjectVariables(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) { return status(doc.detachProjectVariables()); });
}

// {source, name, revision, variables: [{name, expression, comment, value, error, overridden}]} or null.
val docProjectVariables(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        const auto& link = doc.projectVariables();
        if (!link) return success(val::null());
        val o = val::object();
        o.set("source", link->source);
        o.set("name", link->file.name);
        o.set("revision", static_cast<double>(link->file.revision));
        val arr = val::array();
        for (const auto& s : doc.projectVariableValues()) {
            val item = val::object();
            item.set("name", s.entry.variable.name);
            item.set("expression", s.entry.variable.expression);
            item.set("comment", s.entry.variable.comment);
            item.set("value", s.entry.value ? val(*s.entry.value) : val::null());
            item.set("error", s.entry.error);
            item.set("overridden", s.overridden);
            arr.call<void>("push", item);
        }
        o.set("variables", arr);
        return success(o);
    });
}

// Takes the registry's current version of the connected set; true when the document changed (the
// caller rebuilds).
val docSyncProjectVariables(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        auto changed = projectRegistry().sync(doc);
        if (!changed) return failure(changed.error());
        return success(val(changed.value()));
    });
}

// ------------------------------------------------------------------ document properties

// {designation, name, material, density (kg/m^3 or null), developer, organization, note} and the
// effective values of the active configuration {effective: {designation, name, material, density}}.
val propertiesToJs(const m::PartDocument& doc) {
    const m::DocumentProperties& p = doc.properties();
    val o = val::object();
    o.set("designation", p.designation);
    o.set("name", p.name);
    o.set("material", p.material);
    o.set("density", p.density ? val(*p.density) : val::null());
    o.set("developer", p.developer);
    o.set("organization", p.organization);
    o.set("note", p.note);
    const m::ConfigurationProperties e = doc.effectiveProperties();
    val eff = val::object();
    eff.set("designation", e.designation);
    eff.set("name", e.name);
    eff.set("material", e.material);
    eff.set("density", e.density ? val(*e.density) : val::null());
    o.set("effective", eff);
    return o;
}

val docDocumentProperties(std::uint32_t handle) {
    return withDocument(handle, [&](m::PartDocument& doc) { return success(propertiesToJs(doc)); });
}

// Fields absent from `v` keep their values; density null clears it. One undo entry.
val docSetDocumentProperties(std::uint32_t handle, val v) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (v.isNull() || v.isUndefined() || v.typeOf().as<std::string>() != "object" || v.isArray()) throw InputError("properties must be an object");
        m::DocumentProperties p = doc.properties();
        const std::pair<const char*, std::string*> fields[] = {{"designation", &p.designation},   {"name", &p.name},
                                                               {"material", &p.material},         {"developer", &p.developer},
                                                               {"organization", &p.organization}, {"note", &p.note}};
        for (const auto& [key, target] : fields)
            if (present(v[key])) *target = requireString(v[key], std::string("properties.") + key);
        const val d = v["density"];
        if (d.isNull()) {
            p.density.reset();
        } else if (!d.isUndefined()) {
            if (d.typeOf().as<std::string>() != "number") throw InputError("properties.density must be a number or null");
            p.density = d.as<double>();
        }
        return status(doc.setProperties(std::move(p)));
    });
}


// ------------------------------------------------------------------ sheet metal

val sheetSettingsToJs(const m::PartDocument& doc) {
    if (!doc.sheetMetal()) return val::null();
    const m::SheetMetalSettings& s = *doc.sheetMetal();
    val o = val::object();
    o.set("thickness", s.thickness);
    o.set("radius", s.radius);
    o.set("kFactor", s.kFactor);
    o.set("kSource", s.kSource);
    o.set("relief", s.relief);
    o.set("reliefWidth", s.reliefWidth);
    o.set("reliefDepth", s.reliefDepth);
    o.set("material", s.material);
    o.set("flatFixedFace", s.flatFixedFace ? toJs(*s.flatFixedFace) : val::null());
    return o;
}

val docSheetMetal(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) { return success(sheetSettingsToJs(doc)); });
}

// Fields absent from `v` keep their values (defaults when there are no settings yet); null removes the settings.
val docSetSheetMetal(std::uint32_t handle, val v) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (v.isNull()) return status(doc.setSheetMetal(std::nullopt));
        if (!isObject(v)) throw InputError("sheet metal settings must be an object or null");
        m::SheetMetalSettings s = doc.sheetMetal() ? *doc.sheetMetal() : m::SheetMetalSettings{};
        const std::pair<const char*, std::string*> fields[] = {{"thickness", &s.thickness},     {"radius", &s.radius},
                                                               {"kFactor", &s.kFactor},         {"kSource", &s.kSource},
                                                               {"relief", &s.relief},           {"reliefWidth", &s.reliefWidth},
                                                               {"reliefDepth", &s.reliefDepth}, {"material", &s.material}};
        for (const auto& [key, target] : fields)
            if (present(v[key])) *target = expression(v[key], std::string("settings.") + key);
        if (v["flatFixedFace"].isNull()) s.flatFixedFace.reset();
        else if (present(v["flatFixedFace"])) s.flatFixedFace = referenceFromJs(v["flatFixedFace"], "settings.flatFixedFace");
        return status(doc.setSheetMetal(std::move(s)));
    });
}

val polylinesToJs(const std::vector<std::vector<std::pair<double, double>>>& lines) {
    val out = val::array();
    for (const auto& l : lines) {
        val pl = val::array();
        for (const auto& [x, y] : l) {
            val p = val::array();
            p.call<void>("push", x);
            p.call<void>("push", y);
            pl.call<void>("push", p);
        }
        out.call<void>("push", pl);
    }
    return out;
}

// Flat pattern of the final body: size, area, outline, bend lines and table, DXF and CSV texts.
// options: {fixedFace?: reference} (default: the document settings, else the largest planar face).
val docFlatPattern(std::uint32_t handle, val options) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        std::optional<m::TopoReference> fixed;
        if (present(options) && present(options["fixedFace"])) fixed = referenceFromJs(options["fixedFace"], "options.fixedFace");
        auto fp = m::documentFlatPattern(doc, fixed);
        if (!fp) return failure(fp.error());
        const m::FlatPattern& p = fp.value().pattern;
        val o = val::object();
        o.set("width", p.maxX - p.minX);
        o.set("height", p.maxY - p.minY);
        o.set("area", p.area);
        o.set("thickness", fp.value().params.thickness);
        o.set("fixedFace", fp.value().fixedFace);
        o.set("outline", polylinesToJs(m::flatPatternOutline(p)));
        val bends = val::array();
        for (const m::BendLine& b : p.bends) {
            val e = val::object();
            e.set("id", b.id);
            e.set("up", b.up);
            e.set("angle", b.angle * 180.0 / M_PI);
            e.set("radius", b.innerRadius);
            e.set("kFactor", b.kFactor);
            e.set("allowance", b.allowance);
            e.set("deduction", b.deduction);
            e.set("length", b.length);
            const auto line = m::flatBendLine2d(p, b);
            val l = val::array();
            for (double c : line) l.call<void>("push", c);
            e.set("line", l);
            bends.call<void>("push", e);
        }
        o.set("bends", bends);
        o.set("formMarks", static_cast<double>(p.formMarks.size()));
        o.set("warnings", stringArray(p.warnings));
        auto dxf = m::flatPatternDxf(p);
        if (!dxf) return failure(dxf.error());
        o.set("dxf", dxf.value());
        o.set("bendTableCsv", m::bendTableCsv(p));
        return success(o);
    });
}

// ------------------------------------------------------------------ configuration table

val configurationsToJs(const m::PartDocument& doc) {
    const m::ConfigurationTable& t = doc.configurationTable();
    val out = val::object();
    val cols = val::array();
    for (const auto& c : t.columns) {
        val o = val::object();
        o.set("kind", std::string(m::toString(c.kind)));
        o.set("target", c.target);
        o.set("title", m::columnTitle(c));
        cols.call<void>("push", o);
    }
    val rows = val::array();
    for (std::size_t r = 0; r < t.rows.size(); ++r) {
        val o = val::object();
        o.set("designation", t.rows[r].designation);
        o.set("fullDesignation", doc.configurationDesignation(r));
        o.set("name", t.rows[r].name);
        o.set("cells", stringArray(t.rows[r].cells));
        rows.call<void>("push", o);
    }
    out.set("columns", cols);
    out.set("rows", rows);
    out.set("active", t.active);
    out.set("material", doc.configurationMaterial());
    return out;
}

m::ConfigurationTable configurationsFromJs(const val& v) {
    if (!isObject(v)) throw InputError("configuration table must be an object");
    m::ConfigurationTable t;
    if (present(v["columns"])) {
        for (const val& c : arrayItems(v["columns"], "table.columns")) {
            if (!isObject(c)) throw InputError("table.columns[] must be objects");
            const std::string kind = requireString(c["kind"], "table.columns[].kind");
            auto k = m::configurationColumnKindFromString(kind);
            if (!k) throw InputError("table.columns[].kind: unknown column kind '" + kind + "' (variable, suppression, material)");
            t.columns.push_back({*k, present(c["target"]) ? requireString(c["target"], "table.columns[].target") : std::string()});
        }
    }
    if (present(v["rows"])) {
        for (const val& r : arrayItems(v["rows"], "table.rows")) {
            if (!isObject(r)) throw InputError("table.rows[] must be objects");
            m::Configuration row;
            row.designation = requireString(r["designation"], "table.rows[].designation");
            if (present(r["name"])) row.name = requireString(r["name"], "table.rows[].name");
            if (present(r["cells"])) {
                for (const val& cell : arrayItems(r["cells"], "table.rows[].cells")) {
                    row.cells.push_back(present(cell) ? expression(cell, "table.rows[].cells[]") : std::string());
                }
            }
            t.rows.push_back(std::move(row));
        }
    }
    if (present(v["active"])) t.active = requireString(v["active"], "table.active");
    return t;
}

val docConfigurations(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) { return success(configurationsToJs(doc)); });
}

val docSetConfigurations(std::uint32_t handle, val table) {
    return withDocument(handle, [&](m::PartDocument& doc) { return status(doc.setConfigurationTable(configurationsFromJs(table))); });
}

val docSetConfigurationCell(std::uint32_t handle, val row, val column, val value) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const int r = requireInt(row, "row"), c = requireInt(column, "column");
        if (r < 0 || c < 0) throw InputError("row and column must be >= 0");
        const std::string text = present(value) ? expression(value, "cell") : std::string();
        return status(doc.setConfigurationCell(static_cast<std::size_t>(r), static_cast<std::size_t>(c), text));
    });
}

val docAddConfigurationColumn(std::uint32_t handle, val column) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(column)) throw InputError("column must be an object");
        const std::string kind = requireString(column["kind"], "column.kind");
        auto k = m::configurationColumnKindFromString(kind);
        if (!k) throw InputError("column.kind: unknown column kind '" + kind + "' (variable, suppression, material)");
        const std::string target = present(column["target"]) ? requireString(column["target"], "column.target") : std::string();
        return status(doc.addConfigurationColumn({*k, target}));
    });
}

val docActivateConfiguration(std::uint32_t handle, val designation) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        return status(doc.activateConfiguration(present(designation) ? requireString(designation, "designation") : std::string()));
    });
}

val docCheckConfigurations(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const auto& c : doc.checkConfigurations()) {
            val o = val::object();
            o.set("designation", c.designation);
            o.set("fullDesignation", c.fullDesignation);
            o.set("ok", c.ok);
            o.set("problems", stringArray(c.problems));
            o.set("volume", c.volume ? val(*c.volume) : val::null());
            out.call<void>("push", o);
        }
        return success(out);
    });
}

// CSV of the table: options {decimal: '.' | ',', bom: boolean}.
val docExportConfigurationsCsv(std::uint32_t handle, val options) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        m::CsvOptions o;
        if (present(options)) {
            if (present(options["decimal"])) {
                const std::string d = requireString(options["decimal"], "options.decimal");
                if (d != "." && d != ",") throw InputError("options.decimal must be '.' or ','");
                o.decimal = d[0];
            }
            o.byteOrderMark = optionalBool(options, "bom", true, "options");
        }
        return success(val(m::configurationTableToCsv(doc.configurationTable(), o)));
    });
}

// Replaces the table by a CSV file; the active configuration is kept when the file still has it.
val docImportConfigurationsCsv(std::uint32_t handle, val text) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto table = m::configurationTableFromCsv(requireString(text, "CSV text"));
        if (!table) return failure(table.error());
        if (table.value().rowOf(doc.activeConfiguration())) table.value().active = doc.activeConfiguration();
        return status(doc.setConfigurationTable(std::move(table).value()));
    });
}

// XLSX of the table: Uint8Array of the file.
val docExportConfigurationsXlsx(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        auto bytes = m::configurationTableToXlsx(doc.configurationTable());
        if (!bytes) return failure(bytes.error());
        return success(bendcore::wasm_exchange::bytesToJs(bytes.value()));
    });
}

// Replaces the table by the first sheet of an XLSX file (Uint8Array); like the CSV import.
val docImportConfigurationsXlsx(std::uint32_t handle, val bytes) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto table = m::configurationTableFromXlsx(bendcore::wasm_exchange::bytesFromJs(bytes, "XLSX bytes"));
        if (!table) return failure(table.error());
        if (table.value().rowOf(doc.activeConfiguration())) table.value().active = doc.activeConfiguration();
        return status(doc.setConfigurationTable(std::move(table).value()));
    });
}

val docFeatures(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        const std::vector<std::string> ids = doc.featureIds();
        for (std::size_t i = 0; i < ids.size(); ++i) {
            auto info = doc.feature(ids[i]);
            if (!info) return failure(info.error());
            out.call<void>("push", featureView(info.value(), i));
        }
        return success(out);
    });
}

val docState(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val o = val::object();
        o.set("size", static_cast<double>(doc.size()));
        o.set("rollback", doc.rollback() ? val(static_cast<double>(*doc.rollback())) : val::null());
        o.set("canUndo", doc.canUndo());
        o.set("canRedo", doc.canRedo());
        o.set("orientation", doc.orientationSign());
        o.set("inTransaction", doc.inTransaction());
        o.set("undoHistory", toJs(doc.undoHistory()));
        o.set("redoHistory", toJs(doc.redoHistory()));
        return success(o);
    });
}

std::optional<std::size_t> positionFromJs(const val& v, const char* what) {
    if (!present(v)) return std::nullopt;
    const int p = requireInt(v, what);
    if (p < 0) throw InputError(std::string(what) + " must be >= 0");
    return static_cast<std::size_t>(p);
}

// CSV text to a feature table. `columns` (array of names, or null/undefined): the fixed columns of
// the table of the pattern; without them the header of the file names the columns.
val tableFromCsvJs(val text, val columns, val maxRows) {
    return guarded([&] {
        std::vector<std::string> fixed;
        if (present(columns)) {
            const unsigned n = columns["length"].as<unsigned>();
            for (unsigned i = 0; i < n; ++i) fixed.push_back(requireString(columns[i], "columns"));
        }
        std::size_t limit = 5000;
        if (present(maxRows)) limit = static_cast<std::size_t>(std::max(1, requireInt(maxRows, "maxRows")));
        auto t = m::tableFromCsv(requireString(text, "text"), fixed, limit);
        if (!t) return failure(t.error());
        return success(tableToJs(t.value()));
    });
}

val docAddFeature(std::uint32_t handle, val spec, val position) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(spec)) throw InputError("feature spec must be an object");
        m::FeatureSpec s;
        s.type = requireString(spec["type"], "spec.type");
        if (present(spec["id"])) s.id = requireString(spec["id"], "spec.id");
        if (present(spec["label"])) s.label = requireString(spec["label"], "spec.label");
        if (present(spec["parameters"])) s.parameters = stringMap(spec["parameters"], "spec.parameters", true);
        if (present(spec["options"])) s.options = stringMap(spec["options"], "spec.options", false);
        if (present(spec["links"])) s.links = stringMap(spec["links"], "spec.links", false);
        if (present(spec["references"])) s.references = referencesFromJs(spec["references"], "spec.references");
        if (present(spec["tables"])) s.tables = tablesFromJs(spec["tables"], "spec.tables");
        if (present(spec["sketch"])) s.sketch = sketchFromJs(spec["sketch"]);
        if (present(spec["sketch3d"])) s.sketch3d = sketch3dFromJs(spec["sketch3d"]);
        s.suppressed = optionalBool(spec, "suppressed", false, "spec");
        auto id = doc.addFeature(std::move(s), positionFromJs(position, "position"));
        if (!id) return failure(id.error());
        return success(val(id.value()));
    });
}

// Applies several edits of one feature. Outside an open transaction they form one undo entry
// ("Edit <id>"); a failing edit restores the state before the call.
val docEditFeature(std::uint32_t handle, val idValue, val edits) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const std::string id = requireString(idValue, "feature id");
        if (!isObject(edits)) throw InputError("edits must be an object");
        // Convert everything first: malformed input changes nothing.
        std::optional<std::string> label;
        if (present(edits["label"])) label = requireString(edits["label"], "edits.label");
        std::map<std::string, std::string> params, options, links;
        if (present(edits["parameters"])) params = stringMap(edits["parameters"], "edits.parameters", true);
        if (present(edits["options"])) options = stringMap(edits["options"], "edits.options", false);
        if (present(edits["links"])) links = stringMap(edits["links"], "edits.links", false);
        std::map<std::string, std::vector<m::TopoReference>> refs;
        if (present(edits["references"])) refs = referencesFromJs(edits["references"], "edits.references");
        std::map<std::string, m::FeatureTable> tables;
        if (present(edits["tables"])) tables = tablesFromJs(edits["tables"], "edits.tables");
        std::optional<m::SketchData> sketch;
        if (present(edits["sketch"])) sketch = sketchFromJs(edits["sketch"]);
        std::optional<m::Sketch3DData> sketch3d;
        if (present(edits["sketch3d"])) sketch3d = sketch3dFromJs(edits["sketch3d"]);
        std::optional<bool> suppressed;
        if (present(edits["suppressed"])) suppressed = optionalBool(edits, "suppressed", false, "edits");

        if (!doc.indexOf(id)) return failure("InvalidInput", "no feature '" + id + "'");
        const bool own = !doc.inTransaction();
        if (own) {
            if (auto s = doc.beginTransaction("Edit " + id); !s) return failure(s.error());
        }
        auto apply = [&]() -> m::Status {
            if (label) {
                if (auto s = doc.setLabel(id, *label); !s) return s;
            }
            for (const auto& [n, e] : params) {
                if (auto s = doc.setParameter(id, n, e); !s) return s;
            }
            for (const auto& [n, v] : options) {
                if (auto s = doc.setOption(id, n, v); !s) return s;
            }
            for (const auto& [slot, target] : links) {
                if (auto s = doc.setLink(id, slot, target); !s) return s;
            }
            for (auto& [slot, list] : refs) {
                if (auto s = doc.setReferences(id, slot, list); !s) return s;
            }
            for (auto& [name, table] : tables) {
                if (auto s = doc.setTable(id, name, table); !s) return s;
            }
            if (sketch) {
                if (auto s = doc.setSketch(id, *sketch); !s) return s;
            }
            if (sketch3d) {
                if (auto s = doc.setSketch3D(id, *sketch3d); !s) return s;
            }
            if (suppressed) {
                if (auto s = doc.setSuppressed(id, *suppressed); !s) return s;
            }
            return std::monostate{};
        };
        const m::Status result = apply();
        if (own) {
            if (result) {
                if (auto s = doc.commitTransaction(); !s) return failure(s.error());
            } else {
                doc.abortTransaction();
            }
        }
        return status(result);
    });
}

// Solves 3D sketch data for the editor (docs/modeling/SKETCH3D.md): expressions with the variables of the document,
// references (slots vertices, edges, faces) resolved against the body before node `beforeId` (null: the final body).
// The result has the diagnostics of the solver and one polyline per curve (null where it cannot be built).
val docSolveSketch3D(std::uint32_t handle, val data, val references, val beforeId) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::Sketch3DData d = sketch3dFromJs(data);
        std::map<std::string, std::vector<m::TopoReference>> refs;
        if (present(references)) refs = referencesFromJs(references, "references");
        const std::string before = present(beforeId) ? requireString(beforeId, "beforeId") : std::string();
        auto solved = doc.solveSketch3DDraft(d, refs, before);
        if (!solved) return failure(solved.error());
        val o = sketch3dResultToJs(*solved.value().result);
        val lines = val::array();
        for (const TopoDS_Edge& e : solved.value().edges) lines.call<void>("push", e.IsNull() ? val::null() : polylineOf(e));
        o.set("polylines", lines);
        return success(o);
    });
}

val docRemoveFeature(std::uint32_t handle, val id) {
    return withDocument(handle,
                        [&](m::PartDocument& doc) { return status(doc.removeFeature(requireString(id, "feature id"))); });
}

val docMoveFeature(std::uint32_t handle, val id, val index) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const auto p = positionFromJs(index, "index");
        if (!p) throw InputError("index is required");
        return status(doc.moveFeature(requireString(id, "feature id"), *p));
    });
}

val docSetSuppressed(std::uint32_t handle, val id, val suppressed) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!suppressed.isTrue() && !suppressed.isFalse()) throw InputError("suppressed must be a boolean");
        return status(doc.setSuppressed(requireString(id, "feature id"), suppressed.isTrue()));
    });
}

val docSetRollback(std::uint32_t handle, val position) {
    return withDocument(handle,
                        [&](m::PartDocument& doc) { return status(doc.setRollback(positionFromJs(position, "position"))); });
}

val docBeginTransaction(std::uint32_t handle, val name) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        return status(doc.beginTransaction(requireString(name, "transaction name")));
    });
}

val docCommitTransaction(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) { return status(doc.commitTransaction()); });
}

val docAbortTransaction(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) { return status(doc.abortTransaction()); });
}

val docUndo(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        auto r = doc.undo();
        return r ? success(toJs(r.value())) : failure(r.error());
    });
}

val docRedo(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        auto r = doc.redo();
        return r ? success(toJs(r.value())) : failure(r.error());
    });
}

val docRebuild(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) { return success(toJs(doc.rebuild())); });
}

std::size_t elementIndex(const m::NamedShape& shape, m::ElementKind kind, const val& index) {
    const int i = requireInt(index, "element index");
    if (i < 0 || static_cast<std::size_t>(i) >= shape.count(kind)) {
        throw InputError(std::string(m::toString(kind)) + " index " + std::to_string(i) + " is out of range (target has " +
                         std::to_string(shape.count(kind)) + ")");
    }
    return static_cast<std::size_t>(i);
}

// Reference to element `index` of `kind` in the target shape: its current name and signature.
val docMakeReference(std::uint32_t handle, val target, val kind, val index) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        const m::ElementKind k = kindFromJs(kind, "kind");
        const std::size_t i = elementIndex(shape, k, index);
        auto ref = m::makeReference(shape, shape.element(k, i));
        if (!ref) return failure(ref.error());
        return success(toJs(ref.value()));
    });
}

// Expansion of an edge selection (docs/modeling/FEATURES.md, «Выбор рёбер»): mode "tangentChain"
// takes edge indices and returns them with the edges that continue them smoothly; mode "faceEdges"
// takes face indices and returns the indices of all their edges. Indices are kernel indices of the target.
val docExpandEdges(std::uint32_t handle, val target, val mode, val indices) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        const std::string how = requireString(mode, "mode");
        const bool chain = how == "tangentChain";
        if (!chain && how != "faceEdges") throw InputError("mode must be tangentChain or faceEdges");
        const m::ElementKind in = chain ? m::ElementKind::Edge : m::ElementKind::Face;
        std::vector<TopoDS_Shape> picked;
        for (const val& v : arrayItems(indices, "indices")) picked.push_back(shape.element(in, elementIndex(shape, in, v)));
        auto expanded = chain ? m::tangentChain(shape.shape(), picked) : m::edgesOfFaces(shape.shape(), picked);
        if (!expanded) return failure(expanded.error());
        val out = val::array();
        for (const TopoDS_Shape& e : expanded.value()) {
            const auto at = shape.indexOf(m::ElementKind::Edge, e);
            if (at) out.call<void>("push", static_cast<double>(*at));
        }
        return success(out);
    });
}

val docElement(std::uint32_t handle, val target, val kind, val index) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        const m::ElementKind k = kindFromJs(kind, "kind");
        const std::size_t i = elementIndex(shape, k, index);
        const m::ElementRecord& r = shape.record(k, i);
        val o = val::object();
        o.set("index", static_cast<double>(i));
        o.set("kind", std::string(m::toString(k)));
        o.set("name", r.name);
        o.set("origin", std::string(m::toString(r.origin)));
        o.set("feature", r.feature);
        o.set("aliases", stringArray(r.aliases));
        o.set("signature", toJs(r.signature));
        return success(o);
    });
}

double numberField(const val& params, const char* name, double fallback) {
    const val v = params[name];
    if (!present(v)) return fallback;
    if (!v.isNumber()) throw InputError(std::string(name) + " must be a number");
    return v.as<double>();
}

val docTessellate(std::uint32_t handle, val target, val params) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        k::TessellationParams p;
        if (present(params)) {
            p.linearDeflection = numberField(params, "linearDeflection", p.linearDeflection);
            p.angularDeflection = numberField(params, "angularDeflection", p.angularDeflection);
            p.relative = optionalBool(params, "relative", p.relative, "params");
            p.requireAllFaces = optionalBool(params, "requireAllFaces", p.requireAllFaces, "params");
        }
        p.inParallel = bendcore::wasm::threaded();  // BRepMesh on OSD_ThreadPool with pthreads
        val out = val::object();
        if (shape.isNull()) {
            // Empty tree or nothing built yet: an empty mesh, not an error.
            const std::vector<float> nof;
            const std::vector<std::uint32_t> noi;
            out.set("positions", typedArray("Float32Array", nof));
            out.set("normals", typedArray("Float32Array", nof));
            out.set("indices", typedArray("Uint32Array", noi));
            out.set("faceSpans", typedArray("Uint32Array", noi));
            out.set("edges", val::array());
            out.set("missingFaces", typedArray("Uint32Array", noi));
            out.set("missingEdges", typedArray("Uint32Array", noi));
            out.set("vertices", typedArray("Float32Array", nof));
            out.set("faceSurfaces", typedArray("Uint32Array", noi));
            out.set("edgeSurfaces", typedArray("Uint32Array", noi));
            return success(out);
        }
        auto mesh = k::tessellate(k::Shape(shape.shape()), p);
        if (!mesh) return failure(mesh.error());
        const k::Mesh& msh = mesh.value();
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
        out.set("positions", typedArray("Float32Array", msh.positions));
        out.set("normals", typedArray("Float32Array", msh.normals));
        out.set("indices", typedArray("Uint32Array", msh.indices));
        out.set("faceSpans", typedArray("Uint32Array", spans));
        out.set("edges", edges);
        out.set("missingFaces", typedArray("Uint32Array", msh.missingFaces));
        out.set("missingEdges", typedArray("Uint32Array", msh.missingEdges));
        // Vertex positions in the element order of the target (index i = makeReference 'vertex' i).
        std::vector<float> vertices;
        vertices.reserve(shape.count(m::ElementKind::Vertex) * 3);
        for (std::size_t i = 0; i < shape.count(m::ElementKind::Vertex); ++i) {
            const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(shape.element(m::ElementKind::Vertex, i)));
            vertices.push_back(static_cast<float>(p.X()));
            vertices.push_back(static_cast<float>(p.Y()));
            vertices.push_back(static_cast<float>(p.Z()));
        }
        out.set("vertices", typedArray("Float32Array", vertices));
        // Geometry type of every face and edge (selection filters) and the solid of every face
        // (body selection), in the same element order as the mesh.
        auto topo = k::TopologyIndex::build(k::Shape(shape.shape()));
        if (!topo) return failure(topo.error());
        val faceTypes = val::array();
        for (const k::FaceInfo& f : topo.value().faces()) faceTypes.call<void>("push", std::string(k::toString(f.surface)));
        val edgeTypes = val::array();
        for (const k::EdgeInfo& e : topo.value().edges()) edgeTypes.call<void>("push", std::string(k::toString(e.curve)));
        std::vector<std::uint32_t> faceBodies(topo.value().faces().size(), 0xFFFFFFFFu);
        std::uint32_t body = 0;
        for (TopExp_Explorer solid(shape.shape(), TopAbs_SOLID); solid.More(); solid.Next(), ++body) {
            for (TopExp_Explorer face(solid.Current(), TopAbs_FACE); face.More(); face.Next()) {
                const auto fi = topo.value().faceIndex(face.Current());
                if (fi && *fi < faceBodies.size()) faceBodies[*fi] = body;
            }
        }
        // Surface body of every face and edge (0xFFFFFFFF: none), in the order of NamedShape::surface:
        // the viewer hides the elements of the hidden surface bodies (docs/modeling/SURFACES.md).
        std::vector<std::uint32_t> faceSurfaces(topo.value().faces().size(), 0xFFFFFFFFu);
        std::vector<std::uint32_t> edgeSurfaces(topo.value().edges().size(), 0xFFFFFFFFu);
        for (std::size_t si = 0; si < shape.surfaceCount(); ++si) {
            for (TopExp_Explorer face(shape.surface(si), TopAbs_FACE); face.More(); face.Next()) {
                const auto fi = topo.value().faceIndex(face.Current());
                if (fi && *fi < faceSurfaces.size()) faceSurfaces[*fi] = static_cast<std::uint32_t>(si);
            }
            for (TopExp_Explorer edge(shape.surface(si), TopAbs_EDGE); edge.More(); edge.Next()) {
                const auto ei = topo.value().edgeIndex(edge.Current());
                if (ei && *ei < edgeSurfaces.size()) edgeSurfaces[*ei] = static_cast<std::uint32_t>(si);
            }
        }
        out.set("faceTypes", faceTypes);
        out.set("edgeTypes", edgeTypes);
        out.set("faceBodies", typedArray("Uint32Array", faceBodies));
        out.set("faceSurfaces", typedArray("Uint32Array", faceSurfaces));
        out.set("edgeSurfaces", typedArray("Uint32Array", edgeSurfaces));
        return success(out);
    });
}

// Mass properties of the target. density: kg/m^3 (optional); mass in kg = volume[mm^3] * 1e-9 * density.
val docProperties(std::uint32_t handle, val target, val density) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        std::optional<double> rho;
        if (present(density)) {
            if (!density.isNumber() || !(density.as<double>() > 0) || !std::isfinite(density.as<double>())) {
                throw InputError("density must be a positive number (kg/m^3)");
            }
            rho = density.as<double>();
        }
        val o = val::object();
        const k::Shape s(shape.shape());
        const k::TopologyCounts c = s.counts();
        val counts = val::object();
        counts.set("solids", static_cast<double>(c.solids));
        counts.set("faces", static_cast<double>(c.faces));
        counts.set("edges", static_cast<double>(c.edges));
        counts.set("vertices", static_cast<double>(c.vertices));
        o.set("counts", counts);
        o.set("surfaceBodies", static_cast<double>(shape.surfaceCount()));
        o.set("volume", val::null());
        o.set("centerOfMass", val::null());
        o.set("mass", val::null());
        o.set("area", val::null());
        o.set("boundingBox", val::null());
        if (shape.isNull()) return success(o);
        if (c.solids > 0) {
            auto v = s.volumeProperties();
            if (!v) return failure(v.error());
            o.set("volume", v.value().volume);
            o.set("centerOfMass", point(v.value().centerOfMass));
            if (rho) o.set("mass", v.value().volume * 1e-9 * *rho);
        }
        if (c.faces > 0) {
            auto a = s.surfaceProperties();
            if (!a) return failure(a.error());
            o.set("area", a.value().area);
        }
        auto b = s.boundingBox();
        if (!b) return failure(b.error());
        val box = val::object();
        box.set("min", point(b.value().min));
        box.set("max", point(b.value().max));
        o.set("boundingBox", box);
        return success(o);
    });
}

// Surface bodies of the part (docs/modeling/SURFACES.md): name, area, faces, free edges, closed, visible.
val docSurfaceBodies(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const m::SurfaceInfo& b : doc.surfaceBodies()) {
            val o = val::object();
            o.set("name", b.name);
            o.set("area", b.area);
            o.set("faces", static_cast<double>(b.faces));
            o.set("freeEdges", static_cast<double>(b.freeEdges));
            o.set("closed", b.closed);
            o.set("visible", b.visible);
            out.call<void>("push", o);
        }
        return success(out);
    });
}

// Elements recognised in the shape before node `beforeId` (empty: the final shape): holes, fillets, chamfers,
// bosses with the names of their faces (docs/modeling/DIRECT_EDIT.md).
val docRecognizedElements(std::uint32_t handle, val beforeId) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const std::string before = present(beforeId) ? requireString(beforeId, "beforeId") : std::string();
        auto found = doc.recognizedElements(before);
        if (!found) return failure(found.error());
        val out = val::array();
        for (const m::RecognizedInfo& r : found.value()) {
            val o = val::object();
            o.set("id", r.id);
            o.set("kind", r.kind);
            val names = val::array();
            for (const std::string& n : r.faces) names.call<void>("push", n);
            o.set("faces", names);
            o.set("diameter", r.diameter);
            o.set("depth", r.depth);
            o.set("through", r.through);
            o.set("bottom", r.bottom);
            o.set("radius", r.radius);
            o.set("length", r.length);
            o.set("distance1", r.distance1);
            o.set("distance2", r.distance2);
            o.set("convex", r.convex);
            o.set("editType", r.editType);
            out.call<void>("push", o);
        }
        return success(out);
    });
}

// Adds the editable node of a recognised element; returns its id.
val docConvertRecognized(std::uint32_t handle, val elementId) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto id = doc.convertRecognized(requireString(elementId, "elementId"));
        if (!id) return failure(id.error());
        return success(val(id.value()));
    });
}

val docSetSurfaceVisible(std::uint32_t handle, val name, val visible) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!visible.isTrue() && !visible.isFalse()) throw InputError("visible must be a boolean");
        return status(doc.setSurfaceVisible(requireString(name, "name"), visible.isTrue()));
    });
}

// Pairs of parallel faces of a thin-walled part that the mid surface takes (docs/modeling/SURFACES.md): face
// indices in the target shape and the distance between them. `bodyFaces` (optional) are faces of the solids
// to search in; empty means all solids; `threshold` is the largest wall thickness in mm.
val docFindMidPairs(std::uint32_t handle, val target, double threshold, val bodyFaces) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        std::vector<TopoDS_Shape> bodies;
        if (present(bodyFaces)) {
            for (const val& v : arrayItems(bodyFaces, "bodyFaces")) {
                const double raw = v.as<double>();
                if (!(raw >= 0.0) || raw >= static_cast<double>(shape.count(m::ElementKind::Face)))
                    throw InputError("bodyFaces: face " + std::to_string(static_cast<long long>(raw)) + " does not exist");
                const TopoDS_Shape& face = shape.element(m::ElementKind::Face, static_cast<std::size_t>(raw));
                bool found = false;
                for (TopExp_Explorer sol(shape.shape(), TopAbs_SOLID); sol.More() && !found; sol.Next())
                    for (TopExp_Explorer f(sol.Current(), TopAbs_FACE); f.More(); f.Next())
                        if (f.Current().IsSame(face)) {
                            bodies.push_back(sol.Current());
                            found = true;
                            break;
                        }
                if (!found) throw InputError("bodyFaces: face " + std::to_string(static_cast<long long>(raw)) + " belongs to no solid body");
            }
        }
        auto pairs = m::findMidSurfacePairs(shape.shape(), bodies, threshold);
        if (!pairs) throw InputError(pairs.error().message);
        auto indexOf = [&](const TopoDS_Face& f) {
            for (std::size_t i = 0; i < shape.count(m::ElementKind::Face); ++i)
                if (shape.element(m::ElementKind::Face, i).IsSame(f)) return static_cast<double>(i);
            return -1.0;
        };
        val out = val::array();
        for (const m::MidPair& pr : pairs.value()) {
            val o = val::object();
            o.set("first", indexOf(pr.first));
            o.set("second", indexOf(pr.second));
            o.set("thickness", pr.thickness);
            out.call<void>("push", o);
        }
        return success(out);
    });
}

// Check before the mould split (docs/modeling/MOLDS.md): the faces of the target whose draft is below
// `thresholdDeg` and the undercuts for the pull direction `pull` ([x, y, z]); face indices of the target shape.
val docMoldCheck(std::uint32_t handle, val target, val pull, double thresholdDeg, bool bothSides) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        const std::vector<val> v = arrayItems(pull, "pull");
        if (v.size() != 3) throw InputError("pull must be [x, y, z]");
        const double x = v[0].as<double>(), y = v[1].as<double>(), z = v[2].as<double>();
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || std::sqrt(x * x + y * y + z * z) < 1e-9)
            throw InputError("pull must be a non-zero finite vector");
        m::MoldCheckParams p;
        p.pull = gp_Dir(x, y, z);
        p.thresholdDeg = thresholdDeg;
        p.bothSides = bothSides;
        auto res = m::checkMold(shape.shape(), p);
        if (!res) throw InputError(res.error().message);
        auto list = [&](const std::vector<m::MoldCheckFace>& faces, bool undercut) {
            val out = val::array();
            for (const m::MoldCheckFace& f : faces) {
                val o = val::object();
                o.set("face", static_cast<double>(f.index));
                o.set("area", f.area);
                if (undercut) {
                    o.set("blockedRatio", f.blockedRatio);
                    o.set("blockDistance", f.blockDistance);
                } else {
                    o.set("minAngle", f.minAngle);
                    o.set("maxAngle", f.maxAngle);
                }
                out.call<void>("push", o);
            }
            return out;
        };
        val out = val::object();
        out.set("lowDraft", list(res.value().lowDraft, false));
        out.set("undercuts", list(res.value().undercuts, true));
        out.set("lowDraftArea", res.value().lowDraftArea);
        out.set("undercutArea", res.value().undercutArea);
        return success(out);
    });
}

// Indices of the elements of the final shape with the given names (the free edges that a failed knit
// reports); a name that no element carries gives -1.
val docFindElements(std::uint32_t handle, val target, val kind, val names) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        const m::ElementKind k = kindFromJs(kind, "kind");
        val out = val::array();
        for (const val& n : arrayItems(names, "names")) {
            const auto at = shape.find(k, requireString(n, "name"));
            out.call<void>("push", at ? static_cast<double>(*at) : -1.0);
        }
        return success(out);
    });
}

// Colour of the part for the mesh formats with colours (glTF, OBJ, 3MF): the library colour of
// the material of the active configuration; none for "none", an unknown id or "custom".
std::optional<k::AssemblyColor> partMaterialColor(const m::PartDocument& doc) {
    const std::string id = doc.effectiveProperties().material;
    if (id.empty()) return std::nullopt;
    for (const k::Material& mat : k::materialCatalogue()) {
        if (mat.id == id) return k::AssemblyColor{mat.color.r / 255.0, mat.color.g / 255.0, mat.color.b / 255.0, 1.0};
    }
    return std::nullopt;
}

// Element {kind, index} of the final shape -> element of the kernel TopologyIndex that the PMI
// writer takes (the two numberings are built independently, so go through the sub-shape).
k::PmiElement pmiElement(const m::NamedShape& shape, const k::TopologyIndex& index, m::ElementKind kind,
                         std::size_t position, const std::string& what) {
    if (position >= shape.count(kind)) throw InputError(what + ": element " + std::to_string(position) + " does not exist");
    const TopoDS_Shape& sub = shape.element(kind, position);
    std::optional<std::uint32_t> found;
    k::PmiElement e;
    switch (kind) {
        case m::ElementKind::Face: found = index.faceIndex(sub); e.kind = k::PmiElementKind::Face; break;
        case m::ElementKind::Edge: found = index.edgeIndex(sub); e.kind = k::PmiElementKind::Edge; break;
        case m::ElementKind::Vertex: found = index.vertexIndex(sub); e.kind = k::PmiElementKind::Vertex; break;
    }
    if (!found) throw InputError(what + ": the element is not part of the exported shape");
    e.index = *found;
    return e;
}

k::PmiElement pmiElementFromJs(const m::NamedShape& shape, const k::TopologyIndex& index, const val& ref,
                               const std::string& what) {
    if (!isObject(ref)) throw InputError(what + " must be {kind, index}");
    const auto kind = m::elementKindFromString(requireString(ref["kind"], what + ".kind"));
    if (!kind) throw InputError(what + ".kind must be 'face', 'edge' or 'vertex'");
    const int position = requireInt(ref["index"], what + ".index");
    if (position < 0) throw InputError(what + ".index must not be negative");
    return pmiElement(shape, index, *kind, static_cast<std::size_t>(position), what);
}

double finiteNumber(const val& v, const std::string& what) {
    if (!v.isNumber() || !std::isfinite(v.as<double>())) throw InputError(what + " must be a finite number");
    return v.as<double>();
}

// options.pmi of an AP242 export (docs/modeling/EXCHANGE_LEVEL2.md, "PMI"):
//   {dimensions?: 'all' | [{id, diameter?, class?, upper?, lower?}],
//    datums?: [{label, element: {kind, index}}],
//    geometric?: [{type, element, value, diameterZone?, datums?: ['A', ...]}]}
// Dimensions are the saved measurements (Measure001...) written as DIMENSIONAL_LOCATION /
// DIMENSIONAL_SIZE / ANGULAR_LOCATION with their current values; `class` ("H7", "k6") takes the
// limit deviations from ISO 286 for the nominal size, upper/lower are explicit deviations (mm,
// degrees for an angle). Element indices are those of the final shape, as everywhere in the API.
k::PmiData pmiFromJs(m::PartDocument& doc, const m::NamedShape& shape, const val& spec) {
    k::PmiData pmi;
    auto topology = k::TopologyIndex::build(k::Shape(shape.shape()));
    if (!topology) throw InputError(topology.error().message);
    const k::TopologyIndex& index = topology.value();
    if (!isObject(spec)) throw InputError("options.pmi must be an object");

    const std::vector<m::MeasurementInfo> measurements = doc.measurements();
    auto dimensionOf = [&](const m::MeasurementInfo& info, const val& entry) {
        const std::string what = "options.pmi.dimensions[" + info.saved.id + "]";
        if (info.dangling) throw InputError(what + ": the measurement is dangling (" + info.reason + ")");
        k::PmiDimension d;
        const bool asDiameter = isObject(entry) && optionalBool(entry, "diameter", false, what);
        switch (info.saved.type) {
            case m::MeasurementType::Distance: d.type = k::PmiDimensionType::LinearDistance; break;
            case m::MeasurementType::Angle: d.type = k::PmiDimensionType::Angle; break;
            case m::MeasurementType::Radius: d.type = asDiameter ? k::PmiDimensionType::Diameter : k::PmiDimensionType::Radius; break;
            case m::MeasurementType::Length: d.type = k::PmiDimensionType::Length; break;
            case m::MeasurementType::Area: throw InputError(what + ": an area is not a dimension");
        }
        d.value = d.type == k::PmiDimensionType::Diameter ? info.diameter : info.value;
        if (!(d.value > 0.0)) throw InputError(what + ": the value is not positive");
        d.elements.push_back(pmiElement(shape, index, info.saved.a.kind, info.indexA, what + ".a"));
        if (info.saved.b) d.elements.push_back(pmiElement(shape, index, info.saved.b->kind, info.indexB, what + ".b"));
        if (isObject(entry)) {
            const bool hasClass = present(entry["class"]);
            const bool hasUpper = present(entry["upper"]);
            const bool hasLower = present(entry["lower"]);
            if (hasClass && (hasUpper || hasLower)) throw InputError(what + ": give either class or upper/lower, not both");
            if (hasClass) {
                if (d.type == k::PmiDimensionType::Angle) throw InputError(what + ": an ISO 286 class does not apply to an angle");
                const std::string cls = requireString(entry["class"], what + ".class");
                auto dev = bendcore::drawing_v2::annotations::limitDeviations(d.value, cls);
                if (!dev) throw InputError(what + ": " + dev.error().message);
                d.tolerance = k::PmiTolerance{dev.value().upperUm / 1000.0, dev.value().lowerUm / 1000.0};
                d.toleranceClass = cls;
            } else if (hasUpper || hasLower) {
                k::PmiTolerance t;
                t.upper = hasUpper ? finiteNumber(entry["upper"], what + ".upper") : 0.0;
                t.lower = hasLower ? finiteNumber(entry["lower"], what + ".lower") : 0.0;
                if (t.upper < t.lower) throw InputError(what + ": upper must not be below lower");
                d.tolerance = t;
            }
        }
        return d;
    };

    const val dims = spec["dimensions"];
    if (!present(dims) || (dims.isString() && dims.as<std::string>() == "all")) {
        for (const m::MeasurementInfo& info : measurements) {
            if (info.dangling || info.saved.type == m::MeasurementType::Area) continue;
            pmi.dimensions.push_back(dimensionOf(info, val::undefined()));
        }
    } else if (dims.isArray()) {
        const auto n = dims["length"].as<std::size_t>();
        for (std::size_t i = 0; i < n; ++i) {
            const val entry = dims[i];
            if (!isObject(entry)) throw InputError("options.pmi.dimensions[" + std::to_string(i) + "] must be an object");
            const std::string id = requireString(entry["id"], "options.pmi.dimensions[" + std::to_string(i) + "].id");
            const m::MeasurementInfo* found = nullptr;
            for (const m::MeasurementInfo& info : measurements) {
                if (info.saved.id == id) found = &info;
            }
            if (!found) throw InputError("options.pmi.dimensions: no saved measurement '" + id + "'");
            pmi.dimensions.push_back(dimensionOf(*found, entry));
        }
    } else {
        throw InputError("options.pmi.dimensions must be 'all' or an array");
    }

    auto each = [&](const char* field, auto&& body) {
        const val list = spec[field];
        if (!present(list)) return;
        if (!list.isArray()) throw InputError(std::string("options.pmi.") + field + " must be an array");
        const auto n = list["length"].as<std::size_t>();
        for (std::size_t i = 0; i < n; ++i) {
            const val e = list[i];
            const std::string what = std::string("options.pmi.") + field + "[" + std::to_string(i) + "]";
            if (!isObject(e)) throw InputError(what + " must be an object");
            body(e, what);
        }
    };
    each("datums", [&](const val& e, const std::string& what) {
        k::PmiDatum d;
        d.label = requireString(e["label"], what + ".label");
        d.element = pmiElementFromJs(shape, index, e["element"], what + ".element");
        pmi.datums.push_back(std::move(d));
    });
    each("geometric", [&](const val& e, const std::string& what) {
        k::PmiGeometricTolerance g;
        const std::string type = requireString(e["type"], what + ".type");
        bool known = false;
        for (int t = 0; t <= static_cast<int>(k::PmiGeometricToleranceType::TotalRunout); ++t) {
            const auto candidate = static_cast<k::PmiGeometricToleranceType>(t);
            if (type == k::toString(candidate)) {
                g.type = candidate;
                known = true;
            }
        }
        if (!known) throw InputError(what + ".type '" + type + "' is not a tolerance of ISO 1101 supported by the export");
        g.element = pmiElementFromJs(shape, index, e["element"], what + ".element");
        g.value = finiteNumber(e["value"], what + ".value");
        g.diameterZone = optionalBool(e, "diameterZone", false, what);
        if (present(e["datums"])) {
            if (!e["datums"].isArray()) throw InputError(what + ".datums must be an array of labels");
            const auto n = e["datums"]["length"].as<std::size_t>();
            for (std::size_t i = 0; i < n; ++i) g.datums.push_back(requireString(e["datums"][i], what + ".datums[]"));
        }
        pmi.geometricTolerances.push_back(std::move(g));
    });
    return pmi;
}

// Export of a target shape to STEP / IGES / STL / 3MF / glTF / OBJ (docs/ui/DATA_EXCHANGE.md,
// docs/modeling/EXCHANGE_LEVEL2.md): the part as a single XCAF definition named options.name.
// The mesh formats with colours (glb, gltf, obj-zip, 3mf) carry the material colour of the part
// unless options.colors is false. options.pmi (STEP AP242 only) adds the dimensions and
// tolerances; it needs the final shape as the target. Uint8Array of the file.
val docExport(std::uint32_t handle, val target, std::string format, val options) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        namespace ex = bendcore::wasm_exchange;
        const m::NamedShape shape = targetShape(doc, target);
        if (shape.isNull()) throw InputError("the part has no body to export");
        try {
            std::optional<k::AssemblyColor> color;
            const bool coloured = format == "glb" || format == "gltf" || format == "obj-zip" || format == "3mf";
            if (coloured && (!present(options) || optionalBool(options, "colors", true, "options"))) color = partMaterialColor(doc);
            k::AssemblyDocument xcaf = ex::partDocument(k::Shape(shape.shape()), ex::stringOption(options, "name", "Part"), color);
            // PRODUCT id — обозначение, name и description — наименование документа детали
            // (с активным исполнением — его), docs/kernel/XCAF_IO.md.
            const m::ConfigurationProperties p = doc.effectiveProperties();
            if (!p.designation.empty()) xcaf.definitions[0].productId = p.designation;
            if (!p.name.empty()) {
                xcaf.definitions[0].name = p.name;
                xcaf.definitions[0].description = p.name;
            } else if (!p.designation.empty()) {
                xcaf.definitions[0].name = p.designation;
            }
            if (present(options) && present(options["pmi"])) {
                if (format != "step") throw InputError("options.pmi is written to STEP AP242 only (format 'step')");
                const std::string target0 = present(target) ? requireString(target, "target") : std::string("final");
                if (target0 != "final") throw InputError("options.pmi refers to the final shape: the target must be 'final'");
                xcaf.definitions[0].pmi = pmiFromJs(doc, shape, options["pmi"]);
            }
            auto bytes = ex::exportDocument(xcaf, format, options);
            if (!bytes) return failure(bytes.error());
            return success(bendcore::wasm_exchange::bytesToJs(bytes.value()));
        } catch (const ex::OptionError& e) {
            throw InputError(e.what());
        }
    });
}

// Size of a mesh export before it is written: {triangles, vertices, area, volume, boundingBox}
// of the tessellation that STL / 3MF / glTF / OBJ take with these linearDeflection and
// angularDeflectionDeg, so that the export dialog can show what a precision costs.
val docMeshStats(std::uint32_t handle, val target, val options) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        namespace ex = bendcore::wasm_exchange;
        const m::NamedShape shape = targetShape(doc, target);
        if (shape.isNull()) throw InputError("the part has no body to export");
        try {
            auto mesh = k::meshForExport(k::Shape(shape.shape()), ex::meshOptions(options));
            if (!mesh) return failure(mesh.error());
            const k::TriangleMesh& t = mesh.value();
            double area = 0.0;
            for (const auto& tri : t.triangles) {
                const auto& a = t.vertices[tri[0]];
                const auto& b = t.vertices[tri[1]];
                const auto& c = t.vertices[tri[2]];
                const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
                const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
                const double cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx;
                area += 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
            }
            val o = val::object();
            o.set("triangles", static_cast<double>(t.triangles.size()));
            o.set("vertices", static_cast<double>(t.vertices.size()));
            o.set("area", area);
            o.set("volume", k::meshVolume(t));
            return success(o);
        } catch (const ex::OptionError& e) {
            throw InputError(e.what());
        }
    });
}

// Mass properties of a target shape (bendcore_kernel_analysis): mass, centre of mass, inertia
// tensor at the centre of mass, principal moments and axes.
val docMassProperties(std::uint32_t handle, val target, val density) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        namespace ex = bendcore::wasm_exchange;
        const m::NamedShape shape = targetShape(doc, target);
        if (shape.isNull()) throw InputError("the part has no body");
        double rho = 0.0;
        try {
            rho = ex::densityArgument(density);
        } catch (const ex::OptionError& e) {
            throw InputError(e.what());
        }
        auto p = k::computeMassProperties(k::Shape(shape.shape()), rho);
        if (!p) return failure(p.error());
        return success(ex::massToJs(p.value()));
    });
}

// Placed reference mesh of the part by id (a string key from the page).
bendcore::wasm_analysis::MeshLookup meshLookup(const m::PartDocument& doc) {
    return [&doc](const val& key) -> k::Result<std::shared_ptr<const k::TriangleMesh>> {
        if (!key.isString()) return k::Error{k::ErrorCode::InvalidInput, "mesh must be a reference mesh id"};
        return doc.placedReferenceMesh(key.as<std::string>());
    };
}

// Measurement between elements of a target shape (analysis_common.hpp): spec {type, a: {kind,
// index}, b: {kind, index}} with kernel indices of `target`; an element may be a point on a
// reference mesh {kind: 'mesh', mesh: id, triangle, point, snap?} (distance only).
val docMeasure(std::uint32_t handle, val target, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        namespace wa = bendcore::wasm_analysis;
        const m::NamedShape shape = targetShape(doc, target);
        std::optional<k::TopologyIndex> topo;
        if (!shape.isNull()) {
            auto t = k::TopologyIndex::build(k::Shape(shape.shape()));
            if (!t) return failure(t.error());
            topo = std::move(t).value();
        }
        auto element = [&](const val& ref, const std::string& what) -> k::Result<TopoDS_Shape> {
            if (!topo) return k::Error{k::ErrorCode::InvalidInput, "the part has no body to measure"};
            return wa::elementOf(*topo, ref, what);
        };
        auto plain = [&]() -> k::Result<val> {
            if (!topo) return k::Error{k::ErrorCode::InvalidInput, "the part has no body to measure"};
            return wa::measureElements(*topo, spec);
        };
        auto result = wa::measureWithMeshes(spec, meshLookup(doc), element, plain);
        if (!result) return failure(result.error());
        return success(result.value());
    });
}

// ------------------------------------------------------------------ reference meshes

val meshInfoJs(const m::ReferenceMeshInfo& i) {
    namespace wa = bendcore::wasm_analysis;
    val o = val::object();
    o.set("id", i.id);
    o.set("label", i.label);
    o.set("fileName", i.fileName);
    o.set("format", std::string(k::toString(i.format)));
    o.set("bytes", static_cast<double>(i.bytes));
    o.set("unit", i.unit);
    o.set("rotation", point(i.rotationDegrees));
    o.set("translation", point(i.translation));
    o.set("visible", i.visible);
    o.set("opacity", i.opacity);
    o.set("report", wa::meshReportToJs(i.report));
    o.set("properties", wa::meshPropertiesToJs(i.properties));
    return o;
}

k::Point3 vec3Arg(const val& v, const std::string& what) {
    auto p = bendcore::wasm_analysis::readVec3(v, what);
    if (!p) throw InputError(p.error().message);
    return p.value();
}

// Reference meshes of the part: [{id, label, fileName, format, bytes, unit, rotation,
// translation, visible, opacity, report, properties}] (docs/ui/PART_MODELING_UI.md).
val docMeshes(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const std::string& id : doc.referenceMeshIds()) {
            auto i = doc.referenceMesh(id);
            if (!i) return failure(i.error());
            out.call<void>("push", meshInfoJs(i.value()));
        }
        return success(out);
    });
}

// spec {fileName, data: Uint8Array, format?: 'stl'|'3mf' (default: by the file name), label?,
// unit?, rotation?, translation?, visible?, opacity?} -> id.
val docAddMesh(std::uint32_t handle, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(spec)) throw InputError("mesh spec must be an object");
        m::ReferenceMeshSpec s;
        s.fileName = present(spec["fileName"]) ? requireString(spec["fileName"], "spec.fileName") : std::string();
        if (present(spec["format"])) {
            const auto f = k::meshFileFormatFromString(requireString(spec["format"], "spec.format"));
            if (!f) throw InputError("spec.format must be 'stl' or '3mf'");
            s.format = *f;
        } else {
            const auto f = k::meshFileFormatOfName(s.fileName);
            if (!f) throw InputError("mesh file '" + s.fileName + "' is neither .stl, .3mf nor .obj");
            s.format = *f;
        }
        try {
            s.data = bendcore::wasm_exchange::bytesFromJs(spec["data"], "spec.data");
        } catch (const bendcore::wasm_exchange::OptionError& e) {
            throw InputError(e.what());
        }
        if (present(spec["label"])) s.label = requireString(spec["label"], "spec.label");
        if (present(spec["unit"])) s.unit = requireString(spec["unit"], "spec.unit");
        if (present(spec["rotation"])) s.rotationDegrees = vec3Arg(spec["rotation"], "spec.rotation");
        if (present(spec["translation"])) s.translation = vec3Arg(spec["translation"], "spec.translation");
        s.visible = optionalBool(spec, "visible", true, "spec");
        if (present(spec["opacity"])) {
            if (!spec["opacity"].isNumber()) throw InputError("spec.opacity must be a number");
            s.opacity = spec["opacity"].as<double>();
        }
        auto id = doc.addReferenceMesh(std::move(s));
        if (!id) return failure(id.error());
        return success(val(id.value()));
    });
}

// ---- Derived parts (A6): sources with a link, bodies saved as a part -------------------------

val derivedSourceView(const m::DerivedSourceInfo& i) {
    val o = val::object();
    o.set("id", i.source.id);
    o.set("name", i.source.name);
    o.set("configuration", i.source.configuration);
    o.set("revision", static_cast<double>(i.source.revision));
    o.set("error", i.error);
    o.set("warnings", stringArray(i.warnings));
    val bodies = val::array();
    for (const auto& b : i.bodies) {
        val e = val::object();
        e.set("name", b.name);
        e.set("volume", b.volume);
        e.set("faces", static_cast<double>(b.faces));
        bodies.call<void>("push", e);
    }
    o.set("bodies", bodies);
    o.set("usedBy", stringArray(i.usedBy));
    o.set("mirrored", i.mirrored);
    return o;
}

val docDerivedSources(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const auto& i : doc.derivedSources()) out.call<void>("push", derivedSourceView(i));
        return success(out);
    });
}

// source {name, json, configuration?}: the JSON of the part that is inserted (docSave of another document).
val docAddDerivedSource(std::uint32_t handle, val source) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(source)) throw InputError("source must be an object");
        m::DerivedSource s;
        s.name = requireString(source["name"], "source.name");
        s.json = requireString(source["json"], "source.json");
        if (present(source["configuration"])) s.configuration = requireString(source["configuration"], "source.configuration");
        auto id = doc.addDerivedSource(std::move(s));
        if (!id) return failure(id.error());
        return success(val(id.value()));
    });
}

// Link update: returns true when the content changed.
val docUpdateDerivedSource(std::uint32_t handle, val id, val json) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto changed = doc.updateDerivedSource(requireString(id, "id"), requireString(json, "json"));
        if (!changed) return failure(changed.error());
        return success(val(changed.value()));
    });
}

val docSetDerivedSourceConfiguration(std::uint32_t handle, val id, val configuration) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        return status(doc.setDerivedSourceConfiguration(requireString(id, "id"), requireString(configuration, "configuration")));
    });
}

val docRemoveDerivedSource(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) { return status(doc.removeDerivedSource(requireString(id, "id"))); });
}

// A new document with the bodies of this part as a derived part (empty list: all bodies); returns its handle.
val docSaveBodiesAsPart(std::uint32_t handle, val bodyNames, val name) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        std::vector<std::string> names;
        if (present(bodyNames)) {
            const unsigned n = bodyNames["length"].as<unsigned>();
            for (unsigned i = 0; i < n; ++i) names.push_back(requireString(bodyNames[i], "bodyNames[]"));
        }
        auto derived = doc.saveBodiesAsPart(names, requireString(name, "name"));
        if (!derived) return failure(derived.error());
        const std::uint32_t h = nextHandle()++;
        documents().emplace(h, std::make_unique<m::PartDocument>(std::move(derived).value()));
        return success(val(h));
    });
}

val docRemoveMesh(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) { return status(doc.removeReferenceMesh(requireString(id, "id"))); });
}

// edits {label?, unit?, rotation?, translation?, visible?, opacity?}: one undo entry.
val docEditMesh(std::uint32_t handle, val idValue, val edits) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const std::string id = requireString(idValue, "id");
        if (!isObject(edits)) throw InputError("edits must be an object");
        auto info = doc.referenceMesh(id);
        if (!info) return failure(info.error());
        const m::ReferenceMeshInfo& i = info.value();
        const std::string unit = present(edits["unit"]) ? requireString(edits["unit"], "edits.unit") : i.unit;
        const k::Point3 rot = present(edits["rotation"]) ? vec3Arg(edits["rotation"], "edits.rotation") : i.rotationDegrees;
        const k::Point3 tr = present(edits["translation"]) ? vec3Arg(edits["translation"], "edits.translation") : i.translation;
        const bool visible = optionalBool(edits, "visible", i.visible, "edits");
        double opacity = i.opacity;
        if (present(edits["opacity"])) {
            if (!edits["opacity"].isNumber()) throw InputError("edits.opacity must be a number");
            opacity = edits["opacity"].as<double>();
        }
        auto begun = doc.beginTransaction("edit mesh " + id);
        if (!begun) return failure(begun.error());
        auto apply = [&]() -> m::Status {
            if (present(edits["label"])) {
                if (auto st = doc.setReferenceMeshLabel(id, requireString(edits["label"], "edits.label")); !st) return st;
            }
            if (unit != i.unit || rot != i.rotationDegrees || tr != i.translation) {
                if (auto st = doc.setReferenceMeshPlacement(id, unit, rot, tr); !st) return st;
            }
            if (visible != i.visible || opacity != i.opacity) {
                if (auto st = doc.setReferenceMeshDisplay(id, visible, opacity); !st) return st;
            }
            return std::monostate{};
        };
        m::Status st = m::Status::failure(k::ErrorCode::OperationFailed, "edit failed");
        try {
            st = apply();
        } catch (...) {
            doc.abortTransaction();
            throw;
        }
        if (!st) {
            doc.abortTransaction();
            return failure(st.error());
        }
        return status(doc.commitTransaction());
    });
}

// Placed mesh for display: {positions, indices}.
val docMeshGeometry(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto mesh = doc.placedReferenceMesh(requireString(id, "id"));
        if (!mesh) return failure(mesh.error());
        return success(bendcore::wasm_analysis::meshToJs(*mesh.value()));
    });
}

// Section of the placed mesh by {origin, normal}: {area, length, polylines, closed}.
val docMeshSection(std::uint32_t handle, val id, val plane) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto mesh = doc.placedReferenceMesh(requireString(id, "id"));
        if (!mesh) return failure(mesh.error());
        auto r = bendcore::wasm_analysis::sectionMeshJs(*mesh.value(), plane);
        if (!r) return failure(r.error());
        return success(r.value());
    });
}

// Section by the base plane 'XY'|'XZ'|'YZ' at `offset` (mm) as a new sketch of construction
// lines -> sketch id (PartDocument::addMeshSectionSketch).
val docMeshSectionSketch(std::uint32_t handle, val id, val plane, val offset) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!offset.isNumber()) throw InputError("offset must be a number");
        auto r = doc.addMeshSectionSketch(requireString(id, "id"), requireString(plane, "plane"), offset.as<double>());
        if (!r) return failure(r.error());
        return success(val(r.value()));
    });
}

// Facets of region `region` of a built mesh node: Uint32Array of triangle indices of the placed mesh (for the highlight).
val docMeshRegionTriangles(std::uint32_t handle, val node, val region) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto info = doc.feature(requireString(node, "node"));
        if (!info) return failure(info.error());
        if (!info.value().meshResult) throw InputError("the feature is not a built mesh node");
        if (!region.isNumber()) throw InputError("region must be a number");
        const double r = region.as<double>();
        const auto& regions = info.value().meshResult->regions;
        if (!(r >= 0.0) || r >= static_cast<double>(regions.size()) || r != std::floor(r)) throw InputError("no such region");
        const auto& tris = regions[static_cast<std::size_t>(r)].triangles;
        return success(val::global("Uint32Array").new_(emscripten::typed_memory_view(tris.size(), tris.data())));
    });
}

val docMeshRegionArea(std::uint32_t handle, val node, val region) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!region.isNumber()) throw InputError("region must be a number");
        auto a = doc.meshRegionArea(requireString(node, "node"), static_cast<std::size_t>(region.as<double>()));
        if (!a) return failure(a.error());
        return success(val(a.value()));
    });
}

// plane {origin, normal}, cap: boolean, newId?: string -> id of the new reference mesh.
val docClipMesh(std::uint32_t handle, val id, val plane, val cap, val newId) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(plane)) throw InputError("plane must be {origin, normal}");
        const k::Point3 origin = vec3Arg(plane["origin"], "plane.origin");
        const k::Point3 normal = vec3Arg(plane["normal"], "plane.normal");
        if (!cap.isTrue() && !cap.isFalse()) throw InputError("cap must be a boolean");
        auto r = doc.clipReferenceMesh(requireString(id, "id"), k::SectionPlane{origin, normal}, cap.isTrue(),
                                       present(newId) ? requireString(newId, "newId") : std::string());
        if (!r) return failure(r.error());
        return success(val(r.value()));
    });
}

val docMeshPointDistance(std::uint32_t handle, val id, val point) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto d = doc.referenceMeshPointDistance(requireString(id, "id"), vec3Arg(point, "point"));
        if (!d) return failure(d.error());
        return success(val(d.value()));
    });
}

val docMeshDistance(std::uint32_t handle, val a, val b) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto d = doc.referenceMeshDistance(requireString(a, "a"), requireString(b, "b"));
        if (!d) return failure(d.error());
        return success(val(d.value()));
    });
}

// Section of a target shape by the plane {origin, normal}: area and contour polylines.
val docSection(std::uint32_t handle, val target, val plane, double deflection) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::NamedShape shape = targetShape(doc, target);
        if (shape.isNull()) throw InputError("the part has no body to cut");
        auto result = bendcore::wasm_analysis::sectionShape(k::Shape(shape.shape()), plane, deflection);
        if (!result) return failure(result.error());
        return success(result.value());
    });
}

// ------------------------------------------------------------------ saved sections and measurements

val sectionInfoJs(const m::SectionInfo& i) {
    val o = val::object();
    o.set("id", i.saved.id);
    o.set("name", i.saved.name);
    o.set("plane", std::string(m::toString(i.saved.axis)));
    o.set("datum", i.saved.datum);
    o.set("offset", i.saved.offset);
    o.set("flip", i.saved.flip);
    o.set("visible", i.saved.visible);
    o.set("dangling", i.dangling);
    o.set("reason", i.reason);
    o.set("origin", point(i.plane.origin));
    o.set("normal", point(i.plane.normal));
    return o;
}

m::SavedSection sectionFromJs(const val& spec, const m::SavedSection& base) {
    if (!isObject(spec)) throw InputError("section spec must be an object");
    m::SavedSection s = base;
    if (present(spec["name"])) s.name = requireString(spec["name"], "spec.name");
    if (present(spec["plane"])) {
        const auto axis = m::sectionAxisFromString(requireString(spec["plane"], "spec.plane"));
        if (!axis) throw InputError("spec.plane must be 'X', 'Y', 'Z' or 'datum'");
        s.axis = *axis;
    }
    if (present(spec["datum"])) s.datum = requireString(spec["datum"], "spec.datum");
    if (present(spec["offset"])) {
        if (!spec["offset"].isNumber()) throw InputError("spec.offset must be a number");
        s.offset = spec["offset"].as<double>();
    }
    s.flip = optionalBool(spec, "flip", s.flip, "spec");
    s.visible = optionalBool(spec, "visible", s.visible, "spec");
    return s;
}

// Saved sections: [{id, name, plane: 'X'|'Y'|'Z'|'datum', datum, offset, flip, visible, dangling,
// reason, origin, normal}] (docs/ui/KERNEL_VIEWPORT.md, "Сохранённые сечения и измерения").
val docSections(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const m::SectionInfo& i : doc.sections()) out.call<void>("push", sectionInfoJs(i));
        return success(out);
    });
}

// spec {name?, plane, datum?, offset?, flip?, visible?} -> id; one undo step.
val docAddSection(std::uint32_t handle, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto id = doc.addSection(sectionFromJs(spec, m::SavedSection{}));
        if (!id) return failure(id.error());
        return success(val(id.value()));
    });
}

// edits: the same fields, those given replace the saved ones; one undo step.
val docEditSection(std::uint32_t handle, val idValue, val edits) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const std::string id = requireString(idValue, "id");
        for (const m::SectionInfo& i : doc.sections()) {
            if (i.saved.id == id) return status(doc.editSection(id, sectionFromJs(edits, i.saved)));
        }
        return failure("InvalidInput", "no section '" + id + "'");
    });
}

val docRemoveSection(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) { return status(doc.removeSection(requireString(id, "id"))); });
}

// ------------------------------------------------------------------ mate references (A1b)

val mateReferenceInfoJs(const m::MateReferenceInfo& i) {
    val o = val::object();
    o.set("id", i.saved.id);
    o.set("name", i.saved.name);
    o.set("use", std::string(m::toString(i.saved.use)));
    o.set("kind", std::string(m::toString(i.saved.element.kind)));
    o.set("dangling", i.dangling);
    o.set("reason", i.reason);
    o.set("elementName", i.dangling ? i.saved.element.name : i.elementName);
    o.set("index", i.dangling ? val::null() : val(static_cast<double>(i.index)));
    return o;
}

// Mate references of the part, found again on every call: [{id, name, use, kind, dangling, reason,
// elementName, index}]; index is null for a dangling one.
val docMateReferences(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const m::MateReferenceInfo& i : doc.mateReferences()) out.call<void>("push", mateReferenceInfoJs(i));
        return success(out);
    });
}

m::MateReferenceUse mateReferenceUseOf(const val& v, const std::string& what) {
    const auto use = m::mateReferenceUseFromString(requireString(v, what));
    if (!use) throw InputError(what + " must be 'auto', 'axis' or 'point'");
    return *use;
}

// spec {name, kind: 'face'|'edge'|'vertex', index, use?} with the index of the final shape -> id.
val docAddMateReference(std::uint32_t handle, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const std::string name = requireString(spec["name"], "spec.name");
        const auto kind = m::elementKindFromString(requireString(spec["kind"], "spec.kind"));
        if (!kind) throw InputError("spec.kind must be 'face', 'edge' or 'vertex'");
        const m::NamedShape shape = doc.finalShape();
        if (shape.isNull()) throw InputError("the part has no body");
        const int index = requireInt(spec["index"], "spec.index");
        if (index < 0 || static_cast<std::size_t>(index) >= shape.count(*kind))
            throw InputError("spec: element " + std::to_string(index) + " does not exist");
        auto ref = m::makeReference(shape, shape.element(*kind, static_cast<std::size_t>(index)));
        if (!ref) throw InputError("spec: " + ref.error().message);
        const m::MateReferenceUse use = present(spec["use"]) ? mateReferenceUseOf(spec["use"], "spec.use") : m::MateReferenceUse::Auto;
        auto id = doc.addMateReference(name, ref.value(), use);
        if (!id) return failure(id.error());
        return success(val(id.value()));
    });
}

// edits {name?, use?}: those given replace the saved ones; one undo step.
val docEditMateReference(std::uint32_t handle, val idValue, val edits) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(edits)) throw InputError("edits must be an object");
        const std::string name = present(edits["name"]) ? requireString(edits["name"], "edits.name") : std::string();
        std::optional<m::MateReferenceUse> use;
        if (present(edits["use"])) use = mateReferenceUseOf(edits["use"], "edits.use");
        return status(doc.editMateReference(requireString(idValue, "id"), name, use));
    });
}

val docRemoveMateReference(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) { return status(doc.removeMateReference(requireString(id, "id"))); });
}

val measurementInfoJs(const m::MeasurementInfo& i) {
    val o = val::object();
    o.set("id", i.saved.id);
    o.set("label", i.saved.label);
    o.set("type", std::string(m::toString(i.saved.type)));
    o.set("unit", i.unit);
    o.set("value", i.value);
    o.set("diameter", i.diameter);
    o.set("dangling", i.dangling);
    o.set("reason", i.reason);
    val pts = val::array();
    for (const k::Point3& p : i.points) pts.call<void>("push", point(p));
    o.set("points", pts);
    auto element = [&](const m::TopoReference& r, const std::string& name, std::size_t index) {
        val e = val::object();
        e.set("kind", std::string(m::toString(r.kind)));
        e.set("name", i.dangling ? r.name : name);
        e.set("index", i.dangling ? val::null() : val(static_cast<double>(index)));
        return e;
    };
    o.set("a", element(i.saved.a, i.nameA, i.indexA));
    o.set("b", i.saved.b ? element(*i.saved.b, i.nameB, i.indexB) : val::null());
    return o;
}

// Saved measurements, recomputed on every call: [{id, label, type, unit, value, diameter, dangling,
// reason, points, a: {kind, name, index}, b}]; a dangling one keeps its last value, index is null.
val docMeasurements(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const m::MeasurementInfo& i : doc.measurements()) out.call<void>("push", measurementInfoJs(i));
        return success(out);
    });
}

// spec {type, a: {kind, index}, b?, label?} with indices of the final shape -> id.
val docAddMeasurement(std::uint32_t handle, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        if (!isObject(spec)) throw InputError("spec must be an object");
        const auto type = m::measurementTypeFromString(requireString(spec["type"], "spec.type"));
        if (!type) throw InputError("spec.type must be distance, angle, radius, area or length");
        const m::NamedShape shape = doc.finalShape();
        if (shape.isNull()) throw InputError("the part has no body to measure");
        auto reference = [&](const val& ref, const std::string& what) -> m::TopoReference {
            if (!isObject(ref)) throw InputError(what + " must be {kind, index}");
            const auto kind = m::elementKindFromString(requireString(ref["kind"], what + ".kind"));
            if (!kind) throw InputError(what + ".kind must be 'face' or 'edge'");
            const int index = requireInt(ref["index"], what + ".index");
            if (index < 0 || static_cast<std::size_t>(index) >= shape.count(*kind))
                throw InputError(what + ": element " + std::to_string(index) + " does not exist");
            auto r = m::makeReference(shape, shape.element(*kind, static_cast<std::size_t>(index)));
            if (!r) throw InputError(what + ": " + r.error().message);
            return r.value();
        };
        m::TopoReference a = reference(spec["a"], "spec.a");
        std::optional<m::TopoReference> b;
        if (m::measurementOperands(*type) == 2) b = reference(spec["b"], "spec.b");
        const std::string label = present(spec["label"]) ? requireString(spec["label"], "spec.label") : std::string();
        auto id = doc.addMeasurement(*type, std::move(a), std::move(b), label);
        if (!id) return failure(id.error());
        return success(val(id.value()));
    });
}

val docRemoveMeasurement(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) { return status(doc.removeMeasurement(requireString(id, "id"))); });
}

val docSetMeasurementLabel(std::uint32_t handle, val id, val label) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        return status(doc.setMeasurementLabel(requireString(id, "id"), requireString(label, "label")));
    });
}

// Built-in material library (bendcore_kernel_analysis).
val materialLibrary() { return success(bendcore::wasm_analysis::materialsToJs()); }

// Materials of the user or of the project over the built-in ones; an empty text clears the level.
val loadMaterials(std::string level, std::string text) {
    auto count = bendcore::wasm_analysis::loadMaterials(level, text);
    return count ? success(val(count.value())) : failure(count.error());
}

}  // namespace bendcore::wasm_modeling

using namespace bendcore::wasm_modeling;

EMSCRIPTEN_BINDINGS(bendcore_modeling) {
    emscripten::function("modelingInfo", &modelingInfo);
    emscripten::function("registerTextFont", &registerTextFontJs);
    emscripten::function("featureCatalog", &featureCatalog);
    emscripten::function("tableFromCsv", &tableFromCsvJs);
    emscripten::function("holeStandards", &holeStandards);
    emscripten::function("frameProfiles", &frameProfiles);
    emscripten::function("docCutList", &docCutList);
    emscripten::function("docWeldList", &docWeldList);
    emscripten::function("docExportCutListCsv", &docExportCutListCsv);
    emscripten::function("sketchTemplate", &sketchTemplate);
    emscripten::function("docCreate", &docCreate);
    emscripten::function("docLoad", &docLoad);
    emscripten::function("docDispose", &docDispose);
    emscripten::function("docSave", &docSave);
    emscripten::function("docVariables", &docVariables);
    emscripten::function("docSetVariable", &docSetVariable);
    emscripten::function("docRemoveVariable", &docRemoveVariable);
    emscripten::function("docMeasureVariables", &docMeasureVariables);
    emscripten::function("docSetMeasureVariable", &docSetMeasureVariable);
    emscripten::function("docRemoveMeasureVariable", &docRemoveMeasureVariable);
    emscripten::function("docRules", &docRules);
    emscripten::function("docSetRule", &docSetRule);
    emscripten::function("docRemoveRule", &docRemoveRule);
    emscripten::function("docViolations", &docViolations);
    emscripten::function("projectVariablesPublish", &projectVariablesPublish);
    emscripten::function("projectVariablesGet", &projectVariablesGet);
    emscripten::function("projectVariablesNames", &projectVariablesNames);
    emscripten::function("projectVariablesRemove", &projectVariablesRemove);
    emscripten::function("projectVariablesToFile", &projectVariablesToFile);
    emscripten::function("projectVariablesFromFile", &projectVariablesFromFile);
    emscripten::function("docAttachProjectVariables", &docAttachProjectVariables);
    emscripten::function("docDetachProjectVariables", &docDetachProjectVariables);
    emscripten::function("docProjectVariables", &docProjectVariables);
    emscripten::function("docSyncProjectVariables", &docSyncProjectVariables);
    emscripten::function("docExportConfigurationsXlsx", &docExportConfigurationsXlsx);
    emscripten::function("docImportConfigurationsXlsx", &docImportConfigurationsXlsx);
    emscripten::function("docFeatures", &docFeatures);
    emscripten::function("docState", &docState);
    emscripten::function("docAddFeature", &docAddFeature);
    emscripten::function("docEditFeature", &docEditFeature);
    emscripten::function("docSolveSketch3D", &docSolveSketch3D);
    emscripten::function("docRemoveFeature", &docRemoveFeature);
    emscripten::function("docMoveFeature", &docMoveFeature);
    emscripten::function("docSetSuppressed", &docSetSuppressed);
    emscripten::function("docSetRollback", &docSetRollback);
    emscripten::function("docBeginTransaction", &docBeginTransaction);
    emscripten::function("docCommitTransaction", &docCommitTransaction);
    emscripten::function("docAbortTransaction", &docAbortTransaction);
    emscripten::function("docUndo", &docUndo);
    emscripten::function("docRedo", &docRedo);
    emscripten::function("docRebuild", &docRebuild);
    emscripten::function("docMakeReference", &docMakeReference);
    emscripten::function("docElement", &docElement);
    emscripten::function("docExpandEdges", &docExpandEdges);
    emscripten::function("docTessellate", &docTessellate);
    emscripten::function("docProperties", &docProperties);
    emscripten::function("docSurfaceBodies", &docSurfaceBodies);
    emscripten::function("docRecognizedElements", &docRecognizedElements);
    emscripten::function("docConvertRecognized", &docConvertRecognized);
    emscripten::function("docSetSurfaceVisible", &docSetSurfaceVisible);
    emscripten::function("docFindMidPairs", &docFindMidPairs);
    emscripten::function("docMoldCheck", &docMoldCheck);
    emscripten::function("docFindElements", &docFindElements);
    emscripten::function("docExport", &docExport);
    emscripten::function("docMeshStats", &docMeshStats);
    emscripten::function("docMassProperties", &docMassProperties);
    emscripten::function("docMeasure", &docMeasure);
    emscripten::function("docSection", &docSection);
    emscripten::function("docMeshes", &docMeshes);
    emscripten::function("docAddMesh", &docAddMesh);
    emscripten::function("docRemoveMesh", &docRemoveMesh);
    emscripten::function("docDerivedSources", &docDerivedSources);
    emscripten::function("docAddDerivedSource", &docAddDerivedSource);
    emscripten::function("docUpdateDerivedSource", &docUpdateDerivedSource);
    emscripten::function("docSetDerivedSourceConfiguration", &docSetDerivedSourceConfiguration);
    emscripten::function("docRemoveDerivedSource", &docRemoveDerivedSource);
    emscripten::function("docSaveBodiesAsPart", &docSaveBodiesAsPart);
    emscripten::function("docEditMesh", &docEditMesh);
    emscripten::function("docMeshGeometry", &docMeshGeometry);
    emscripten::function("docMeshSection", &docMeshSection);
    emscripten::function("docMeshSectionSketch", &docMeshSectionSketch);
    emscripten::function("docMeshRegionTriangles", &docMeshRegionTriangles);
    emscripten::function("docMeshRegionArea", &docMeshRegionArea);
    emscripten::function("docClipMesh", &docClipMesh);
    emscripten::function("docMeshPointDistance", &docMeshPointDistance);
    emscripten::function("docMeshDistance", &docMeshDistance);
    emscripten::function("docSections", &docSections);
    emscripten::function("docAddSection", &docAddSection);
    emscripten::function("docEditSection", &docEditSection);
    emscripten::function("docRemoveSection", &docRemoveSection);
    emscripten::function("docMateReferences", &docMateReferences);
    emscripten::function("docAddMateReference", &docAddMateReference);
    emscripten::function("docEditMateReference", &docEditMateReference);
    emscripten::function("docRemoveMateReference", &docRemoveMateReference);
    emscripten::function("docMeasurements", &docMeasurements);
    emscripten::function("docAddMeasurement", &docAddMeasurement);
    emscripten::function("docRemoveMeasurement", &docRemoveMeasurement);
    emscripten::function("docSetMeasurementLabel", &docSetMeasurementLabel);
    emscripten::function("materialLibrary", &materialLibrary);
    emscripten::function("loadMaterials", &loadMaterials);
    emscripten::function("docConfigurations", &docConfigurations);
    emscripten::function("docSheetMetal", &docSheetMetal);
    emscripten::function("docSetSheetMetal", &docSetSheetMetal);
    emscripten::function("docFlatPattern", &docFlatPattern);
    emscripten::function("docDocumentProperties", &docDocumentProperties);
    emscripten::function("docSetDocumentProperties", &docSetDocumentProperties);
    emscripten::function("docSetConfigurations", &docSetConfigurations);
    emscripten::function("docSetConfigurationCell", &docSetConfigurationCell);
    emscripten::function("docAddConfigurationColumn", &docAddConfigurationColumn);
    emscripten::function("docActivateConfiguration", &docActivateConfiguration);
    emscripten::function("docCheckConfigurations", &docCheckConfigurations);
    emscripten::function("docExportConfigurationsCsv", &docExportConfigurationsCsv);
    emscripten::function("docImportConfigurationsCsv", &docImportConfigurationsCsv);
}
