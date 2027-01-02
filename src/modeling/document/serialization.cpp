// JSON persistence of PartDocument: format "bendcore-part" v3 (links, sketches), migration
// v1 -> v2 -> v3, optional BRep cache keyed by input hash (docs/modeling/PART_DOCUMENT.md).

#include "part_document_internal.hpp"

#include <bendcore/kernel/brep_io.hpp>

#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace bendcore::modeling {

using nlohmann::json;

namespace {

// Целые поля файла: только целое число JSON в диапазоне T. Вещественное значение вне диапазона
// (1e308) при get<int>() — неопределённое преобразование double → int; здесь — ошибка разбора.
template <typename T>
T checkedInteger(const json& v, const char* what) {
    if (v.is_number_unsigned()) {
        const auto x = v.get<std::uint64_t>();
        if (x <= static_cast<std::uint64_t>(std::numeric_limits<T>::max())) return static_cast<T>(x);
    } else if (v.is_number_integer()) {
        const auto x = v.get<std::int64_t>();
        if (x >= static_cast<std::int64_t>(std::numeric_limits<T>::min()) &&
            (x < 0 || static_cast<std::uint64_t>(x) <= static_cast<std::uint64_t>(std::numeric_limits<T>::max())))
            return static_cast<T>(x);
    }
    throw std::invalid_argument(std::string(what) + ": expected an integer in range, got " + v.dump().substr(0, 40));
}

template <typename T>
T integerValue(const json& object, const char* key, T fallback) {
    const auto it = object.find(key);
    return it == object.end() ? fallback : checkedInteger<T>(*it, key);
}

template <typename T>
std::vector<T> integerArray(const json& object, const char* key) {
    std::vector<T> out;
    const auto it = object.find(key);
    if (it == object.end()) return out;
    if (!it->is_array()) throw std::invalid_argument(std::string(key) + ": expected an array");
    for (const json& v : *it) out.push_back(checkedInteger<T>(v, key));
    return out;
}

constexpr const char* kFormatName = "bendcore-part";

const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64Encode(const std::vector<std::uint8_t>& data) {
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < data.size(); i += 3) {
        std::uint32_t v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += kB64[(v >> 6) & 63];
        out += kB64[v & 63];
    }
    if (i + 1 == data.size()) {
        std::uint32_t v = data[i] << 16;
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == data.size()) {
        std::uint32_t v = (data[i] << 16) | (data[i + 1] << 8);
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += kB64[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> base64Decode(const std::string& text) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    if (text.size() % 4 != 0) return std::nullopt;
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4 * 3);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        int a = val(text[i]), b = val(text[i + 1]);
        if (a < 0 || b < 0) return std::nullopt;
        std::uint32_t v = (static_cast<std::uint32_t>(a) << 18) | (static_cast<std::uint32_t>(b) << 12);
        out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xff));
        if (text[i + 2] == '=') {
            if (text[i + 3] != '=' || i + 4 != text.size()) return std::nullopt;
            break;
        }
        int c = val(text[i + 2]);
        if (c < 0) return std::nullopt;
        v |= static_cast<std::uint32_t>(c) << 6;
        out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xff));
        if (text[i + 3] == '=') {
            if (i + 4 != text.size()) return std::nullopt;
            break;
        }
        int d = val(text[i + 3]);
        if (d < 0) return std::nullopt;
        v |= static_cast<std::uint32_t>(d);
        out.push_back(static_cast<std::uint8_t>(v & 0xff));
    }
    return out;
}

std::string hex64(std::uint64_t v) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

std::uint64_t parseHex64(const std::string& s) {
    if (s.size() != 16) throw std::invalid_argument("hash must have 16 hex digits");
    return std::stoull(s, nullptr, 16);
}

json point(const kernel::Point3& p) { return json::array({p[0], p[1], p[2]}); }
kernel::Point3 point(const json& j) {
    if (!j.is_array() || j.size() != 3) throw std::invalid_argument("point must be an array of 3 numbers");
    return {j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>()};
}

json signatureToJson(const GeometricSignature& s) {
    if (!s.valid) return nullptr;
    json j{{"geometry", s.geometry}, {"center", point(s.center)}, {"size", s.size}};
    if (s.hasDirection) j["direction"] = point(s.direction);
    if (s.radius != 0.0) j["radius"] = s.radius;
    return j;
}

GeometricSignature signatureFromJson(const json& j, ElementKind kind) {
    GeometricSignature s;
    s.kind = kind;
    if (j.is_null()) return s;
    s.valid = true;
    s.geometry = j.at("geometry").get<std::string>();
    s.center = point(j.at("center"));
    s.size = j.value("size", 0.0);
    s.radius = j.value("radius", 0.0);
    if (j.contains("direction")) {
        s.hasDirection = true;
        s.direction = point(j.at("direction"));
    }
    return s;
}

json referenceToJson(const TopoReference& r) {
    return json{{"name", r.name}, {"kind", toString(r.kind)}, {"signature", signatureToJson(r.signature)}};
}

TopoReference referenceFromJson(const json& j) {
    TopoReference r;
    r.name = j.at("name").get<std::string>();
    auto kind = elementKindFromString(j.at("kind").get<std::string>());
    if (!kind) throw std::invalid_argument("unknown element kind '" + j.at("kind").get<std::string>() + "'");
    r.kind = *kind;
    r.signature = signatureFromJson(j.value("signature", json()), r.kind);
    return r;
}

json resolutionToJson(const ReferenceReport& rep) {
    return json{{"slot", rep.slot},
                {"reference", referenceToJson(rep.reference)},
                {"method", toString(rep.resolution.method)},
                {"indices", rep.resolution.indices},
                {"names", rep.resolution.names},
                {"detail", rep.resolution.detail}};
}

ReferenceReport resolutionFromJson(const json& j) {
    ReferenceReport rep;
    rep.slot = j.at("slot").get<std::string>();
    rep.reference = referenceFromJson(j.at("reference"));
    auto m = resolveMethodFromString(j.at("method").get<std::string>());
    if (!m) throw std::invalid_argument("unknown resolve method");
    rep.resolution.method = *m;
    rep.resolution.indices = j.at("indices").get<std::vector<std::size_t>>();
    rep.resolution.names = j.at("names").get<std::vector<std::string>>();
    rep.resolution.detail = j.at("detail").get<std::string>();
    return rep;
}

json elementsToJson(const NamedShape& shape) {
    json kinds = json::object();
    for (ElementKind kind : {ElementKind::Face, ElementKind::Edge, ElementKind::Vertex}) {
        json arr = json::array();
        for (const auto& r : shape.records(kind)) {
            json e{{"name", r.name},
                   {"origin", toString(r.origin)},
                   {"feature", r.feature},
                   {"aliases", r.aliases},
                   {"signature", signatureToJson(r.signature)}};
            if (!r.attributes.empty()) {
                json attrs = json::array();
                for (const auto& [k, v] : r.attributes) attrs.push_back(json::array({k, v}));
                e["attributes"] = std::move(attrs);
            }
            arr.push_back(std::move(e));
        }
        kinds[toString(kind)] = std::move(arr);
    }
    json del = json::object();
    for (const auto& [name, d] : shape.deletions()) {
        del[name] = json{{"feature", d.feature}, {"successors", d.successors}};
    }
    return json{{"elements", kinds}, {"deletions", del}, {"bodies", shape.bodyNames()},
                {"surfaces", shape.surfaceNames()}};
}

Result<NamedShape> namedShapeFromJson(const std::string& brep64, const json& j) {
    auto bytes = base64Decode(brep64);
    if (!bytes) return Result<NamedShape>::failure(ErrorCode::ParseError, "cache: invalid base64");
    auto shape = kernel::readBrepBinary(*bytes);
    if (!shape) return Result<NamedShape>::failure(shape.error().code, "cache: " + shape.error().message);
    std::array<std::vector<ElementRecord>, 3> records;
    for (ElementKind kind : {ElementKind::Face, ElementKind::Edge, ElementKind::Vertex}) {
        for (const auto& e : j.at("elements").at(toString(kind))) {
            ElementRecord r;
            r.name = e.at("name").get<std::string>();
            auto origin = nameOriginFromString(e.at("origin").get<std::string>());
            if (!origin) return Result<NamedShape>::failure(ErrorCode::ParseError, "cache: unknown name origin");
            r.origin = *origin;
            r.feature = e.at("feature").get<std::string>();
            r.aliases = e.at("aliases").get<std::vector<std::string>>();
            r.signature = signatureFromJson(e.at("signature"), kind);
            if (e.contains("attributes")) {
                for (const auto& kv : e.at("attributes"))
                    r.attributes.emplace_back(kv.at(0).get<std::string>(), kv.at(1).get<std::string>());
            }
            records[static_cast<std::size_t>(kind)].push_back(std::move(r));
        }
    }
    std::map<std::string, DeletionRecord> deletions;
    for (const auto& [name, d] : j.at("deletions").items()) {
        deletions[name] = DeletionRecord{d.at("feature").get<std::string>(),
                                         d.at("successors").get<std::vector<std::string>>()};
    }
    // Body names are part of the cache since the multibody part; an entry without them is
    // recomputed (fromRecords would invent names that differ from the rebuilt ones).
    if (!j.contains("bodies")) return Result<NamedShape>::failure(ErrorCode::ParseError, "cache: no body names");
    auto bodies = j.at("bodies").get<std::vector<std::string>>();
    if (bodies.empty() && TopExp_Explorer(shape.value().occt(), TopAbs_SOLID).More())
        return Result<NamedShape>::failure(ErrorCode::ParseError, "cache: no body names");
    // Surface bodies (B4a) likewise; a cache written before them has no free faces.
    std::vector<std::string> surfaces;
    if (j.contains("surfaces")) surfaces = j.at("surfaces").get<std::vector<std::string>>();
    if (surfaces.empty() && !freeSurfacesOf(shape.value().occt()).empty())
        return Result<NamedShape>::failure(ErrorCode::ParseError, "cache: no surface body names");
    return NamedShape::fromRecords(shape.value().occt(), std::move(records), std::move(deletions), std::move(bodies),
                                   std::move(surfaces));
}

std::string numberText(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.17g", v);
    return buf;
}

// v1 (first layout): numeric document "parameters", "operations" with numeric or textual
// "params" and references as plain names without signatures. v2 renames the sections,
// stores every parameter as an expression and references with kind and signature.
json migrateV1(const json& v1, const FeatureRegistry& registry) {
    json v2{{"format", kFormatName}, {"version", 2}, {"variables", json::array()}, {"features", json::array()}};
    if (v1.contains("parameters")) {
        for (const auto& [name, value] : v1.at("parameters").items()) {
            v2["variables"].push_back(json{{"name", name},
                                           {"expression", value.is_number() ? numberText(value.get<double>())
                                                                            : value.get<std::string>()}});
        }
    }
    for (const auto& op : v1.at("operations")) {
        const std::string type = op.at("type").get<std::string>();
        // v1 knew the v2 types; PrismCut is migrated further by migrateV2 and has one slot "face".
        auto feature = registry.create(type);
        if (!feature && type != "PrismCut") throw std::domain_error("unknown feature type '" + type + "'");
        json f{{"id", op.at("id")}, {"type", type}, {"suppressed", op.value("suppressed", false)}};
        json params = json::object();
        if (op.contains("params")) {
            for (const auto& [name, value] : op.at("params").items()) {
                params[name] = value.is_number() ? numberText(value.get<double>()) : value.get<std::string>();
            }
        }
        f["parameters"] = params;
        f["options"] = op.value("options", json::object());
        json refs = json::object();
        if (op.contains("refs")) {
            for (const auto& [slot, names] : op.at("refs").items()) {
                ElementKind kind = ElementKind::Edge;
                bool known = false;
                if (!feature) {
                    kind = ElementKind::Face;
                    known = slot == "face";
                } else {
                    for (const auto& s : feature->referenceSlots()) {
                        if (s.name == slot) {
                            kind = s.kind;
                            known = true;
                        }
                    }
                }
                if (!known) throw std::invalid_argument(type + " has no reference slot '" + slot + "'");
                json arr = json::array();
                for (const auto& n : names) {
                    arr.push_back(json{{"name", n.get<std::string>()}, {"kind", toString(kind)}, {"signature", nullptr}});
                }
                refs[slot] = arr;
            }
        }
        f["references"] = refs;
        v2["features"].push_back(f);
    }
    v2["rollback"] = v1.value("rollback", json());
    return v2;
}

json geometryToJson(const SketchGeometryDef& g) {
        json e{{"type", toString(g.type)},
               {"start", g.start},
               {"end", g.end},
               {"center", g.center},
               {"radius", g.radius},
               {"counterClockwise", g.counterClockwise},
               {"construction", g.construction},
               {"projection", g.projection}};
        // Fields of the conics and splines are written only for them: files of lines, circles and
        // arcs stay as before (format v3 readers ignore unknown fields).
        if (g.type == SketchGeometryType::Ellipse || g.type == SketchGeometryType::EllipticalArc) e["focus"] = g.focus;
        if (g.type == SketchGeometryType::BSpline) {
            e["poles"] = g.poles;
            e["degree"] = g.degree;
            e["knots"] = g.knots;
            e["multiplicities"] = g.multiplicities;
            e["weights"] = g.weights;
            e["periodic"] = g.periodic;
        }
        // Sketch level 2 (format v7): only for the new types.
        if (g.type == SketchGeometryType::InterpolatedSpline) {
            e["poles"] = g.poles;
            json t = json::array();
            for (const auto& td : g.tangents) t.push_back(json{{"index", td.index}, {"angle", td.angle}, {"weight", td.weight}});
            e["tangents"] = t;
        }
        if (g.type == SketchGeometryType::Conic || g.type == SketchGeometryType::Parabola) e["control"] = g.control;
        if (g.type == SketchGeometryType::Conic) e["rho"] = g.rho;
        if (g.type == SketchGeometryType::BlockInstance) {
            e["block"] = g.block;
            e["angle"] = g.angle;
            e["scale"] = g.scale;
        }
        if (g.type == SketchGeometryType::Derived) {
            e["derive"] = g.derive;
            e["sources"] = g.sources;
            e["distance"] = g.distance;
        }
        // Sketch text (format v22).
        if (g.type == SketchGeometryType::Text) {
            e["text"] = g.text;
            e["font"] = g.font;
            e["height"] = g.height;
            e["angle"] = g.angle;
            e["slant"] = g.slant;
            e["spacing"] = g.spacing;
            e["offset"] = g.offset;
            e["alignH"] = g.alignH;
            e["alignV"] = g.alignV;
            e["base"] = g.base;
        }
        return e;
}

json pointsToJson(const std::vector<SketchPointDef>& pts) {
    json points = json::array();
    for (const auto& p : pts) points.push_back(json{{"x", p.x}, {"y", p.y}, {"fixed", p.fixed}});
    return points;
}

json sketchToJson(const SketchData& s) {
    json points = pointsToJson(s.points);
    json geometry = json::array();
    for (const auto& g : s.geometry) geometry.push_back(geometryToJson(g));
    json constraints = json::array();
    for (const auto& c : s.constraints) {
        json e{{"type", toString(c.type)}, {"a", c.a}, {"b", c.b}, {"c", c.c}, {"value", c.value}};
        if (c.driven) e["driven"] = true;
        constraints.push_back(std::move(e));
    }
    json out{{"points", points}, {"geometry", geometry}, {"constraints", constraints}, {"regions", s.regions}};
    if (!s.blocks.empty()) {
        json blocks = json::array();
        for (const auto& b : s.blocks) {
            json geo = json::array();
            for (const auto& g : b.geometry) geo.push_back(geometryToJson(g));
            blocks.push_back(json{{"name", b.name}, {"points", pointsToJson(b.points)}, {"geometry", geo}});
        }
        out["blocks"] = blocks;
    }
    return out;
}

SketchGeometryDef geometryFromJson(const json& g) {
        SketchGeometryDef d;
        auto type = sketchGeometryTypeFromString(g.at("type").get<std::string>());
        if (!type) throw std::invalid_argument("unknown sketch geometry '" + g.at("type").get<std::string>() + "'");
        d.type = *type;
        d.start = integerValue<int>(g, "start", -1);
        d.end = integerValue<int>(g, "end", -1);
        d.center = integerValue<int>(g, "center", -1);
        d.radius = g.value("radius", std::string("1"));
        d.counterClockwise = g.value("counterClockwise", true);
        d.construction = g.value("construction", false);
        d.projection = integerValue<int>(g, "projection", -1);
        d.focus = integerValue<int>(g, "focus", -1);
        d.poles = integerArray<int>(g, "poles");
        d.degree = integerValue<int>(g, "degree", 3);
        d.knots = g.value("knots", std::vector<double>());
        d.multiplicities = integerArray<int>(g, "multiplicities");
        d.weights = g.value("weights", std::vector<double>());
        d.periodic = g.value("periodic", false);
        d.control = integerValue<int>(g, "control", -1);
        d.rho = g.value("rho", std::string("0.5"));
        if (g.contains("tangents")) {
            for (const auto& t : g.at("tangents")) {
                d.tangents.push_back({integerValue<int>(t, "index", 0), t.value("angle", std::string("0")),
                                      t.value("weight", std::string("1"))});
            }
        }
        d.block = integerValue<int>(g, "block", -1);
        d.angle = g.value("angle", std::string("0"));
        d.scale = g.value("scale", std::string("1"));
        d.derive = g.value("derive", std::string());
        d.sources = integerArray<int>(g, "sources");
        d.distance = g.value("distance", std::string("0"));
        d.text = g.value("text", std::string());
        d.font = g.value("font", std::string());
        d.height = g.value("height", std::string("5"));
        d.slant = g.value("slant", std::string("0"));
        d.spacing = g.value("spacing", std::string("1"));
        d.offset = g.value("offset", std::string("0"));
        d.alignH = g.value("alignH", std::string("left"));
        d.alignV = g.value("alignV", std::string("bottom"));
        d.base = integerValue<int>(g, "base", -1);
        return d;
}

std::vector<SketchPointDef> pointsFromJson(const json& arr) {
    std::vector<SketchPointDef> out;
    for (const auto& p : arr) out.push_back({p.at("x").get<std::string>(), p.at("y").get<std::string>(), p.value("fixed", false)});
    return out;
}

SketchData sketchFromJson(const json& j) {
    SketchData s;
    s.points = pointsFromJson(j.at("points"));
    for (const auto& g : j.at("geometry")) s.geometry.push_back(geometryFromJson(g));
    if (j.contains("blocks")) {
        for (const auto& b : j.at("blocks")) {
            SketchBlockDef def;
            def.name = b.value("name", std::string());
            def.points = pointsFromJson(b.at("points"));
            for (const auto& g : b.at("geometry")) def.geometry.push_back(geometryFromJson(g));
            s.blocks.push_back(std::move(def));
        }
    }
    for (const auto& c : j.at("constraints")) {
        SketchConstraintDef d;
        auto type = sketchConstraintTypeFromString(c.at("type").get<std::string>());
        if (!type) throw std::invalid_argument("unknown sketch constraint '" + c.at("type").get<std::string>() + "'");
        d.type = *type;
        d.a = integerValue<int>(c, "a", -1);
        d.b = integerValue<int>(c, "b", -1);
        d.c = integerValue<int>(c, "c", -1);
        d.value = c.value("value", std::string("0"));
        d.driven = c.value("driven", false);
        s.constraints.push_back(std::move(d));
    }
    s.regions = integerArray<SketchEntityId>(j, "regions");
    return s;
}

// Splits "<a>|<b>|..." at the top level (outside brackets and parentheses).
std::vector<std::string> splitTopLevel(const std::string& text) {
    std::vector<std::string> out;
    int depth = 0;
    std::string cur;
    for (char c : text) {
        if (c == '(' || c == '[') ++depth;
        if (c == ')' || c == ']') --depth;
        if (c == '|' && depth == 0) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

// Derived names list their components in sorted order (element_map.cpp, joinSorted); after a
// component is renamed the order is restored so that the name stays the one the map builds.
std::string resortDerived(const std::string& name) {
    if (name.size() < 4 || (name[0] != 'E' && name[0] != 'V' && name[0] != 'F') || name[1] != '(') return name;
    int depth = 0;
    std::size_t close = std::string::npos;
    for (std::size_t i = 1; i < name.size(); ++i) {
        if (name[i] == '(' || name[i] == '[') ++depth;
        if (name[i] == ')' || name[i] == ']') {
            if (--depth == 0 && name[i] == ')') {
                close = i;
                break;
            }
        }
    }
    if (close == std::string::npos) return name;
    auto parts = splitTopLevel(name.substr(2, close - 2));
    std::sort(parts.begin(), parts.end());
    std::string joined;
    for (const auto& p : parts) joined += (joined.empty() ? "" : "|") + p;
    return name.substr(0, 2) + joined + name.substr(close);
}

std::string replaceAll(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t pos = text.find(from); pos != std::string::npos; pos = text.find(from, pos + to.size())) {
        text.replace(pos, from.size(), to);
    }
    return text;
}

// v2 had a parametric prism cut ("PrismCut": rectangle or circle on a planar face). v3 builds
// it from a sketch on that face and a cut extrusion; the extrusion keeps the id, the sketch is
// "<id>Sketch", and element names of the old roles are rewritten to the names the extrusion
// gives the same faces.
json migrateV2(json doc) {
    json features = json::array();
    std::vector<std::pair<std::string, std::string>> renames;
    for (const auto& f : doc.at("features")) {
        if (f.at("type").get<std::string>() != "PrismCut") {
            features.push_back(f);
            continue;
        }
        const std::string id = f.at("id").get<std::string>();
        const std::string sid = id + "Sketch";
        const auto params = f.value("parameters", std::map<std::string, std::string>());
        auto param = [&](const char* name, const char* def) {
            auto it = params.find(name);
            return "(" + (it == params.end() ? std::string(def) : it->second) + ")";
        };
        const auto options = f.value("options", std::map<std::string, std::string>());
        const bool circle = options.count("profile") && options.at("profile") == "circle";
        const bool through = options.count("extent") && options.at("extent") == "through";
        SketchBuilder b;
        if (circle) {
            b.fixedCircle("0", "0", param("radius", "2"));
            renames.emplace_back(id + ":Side", "G[" + id + "](" + sid + ":E1)");
        } else {
            const std::string u = param("sizeU", "5") + " / 2", v = param("sizeV", "5") + " / 2";
            b.fixedPolygon({{"-" + u, "-" + v}, {u, "-" + v}, {u, v}, {"-" + u, v}});
            const char* sides[4] = {"Side-V", "Side+U", "Side+V", "Side-U"};
            for (int k = 0; k < 4; ++k) {
                renames.emplace_back(id + ":" + sides[k], "G[" + id + "](" + sid + ":E" + std::to_string(k + 1) + ")");
            }
        }
        renames.emplace_back(id + ":Start", sid + ":R1");
        renames.emplace_back(id + ":Floor", "G[" + id + "](" + sid + ":R1)");
        json sketch{{"id", sid},
                    {"type", "Sketch"},
                    {"label", sid},
                    {"suppressed", f.value("suppressed", false)},
                    {"parameters",
                     {{"originX", param("centerX", "0")}, {"originY", param("centerY", "0")}, {"originZ", param("centerZ", "0")}}},
                    {"options", {{"plane", "face"}}},
                    {"references", {{"face", f.value("references", json::object()).value("face", json::array())}}},
                    {"links", json::object()},
                    {"sketch", sketchToJson(b.build())}};
        json extrude{{"id", id},
                     {"type", "Extrude"},
                     {"label", f.value("label", id)},
                     {"suppressed", f.value("suppressed", false)},
                     {"parameters", {{"distance", params.count("depth") ? params.at("depth") : std::string("5")}}},
                     {"options", {{"mode", "cut"}, {"extent", through ? "throughAll" : "blind"}, {"reversed", "true"}}},
                     {"references", json::object()},
                     {"links", {{"sketch", sid}}}};
        features.push_back(sketch);
        features.push_back(extrude);
    }
    // Rewrite names that referred to the old roles; a reference whose name no longer matches
    // falls back to its stored signature at the first rebuild.
    for (auto& f : features) {
        if (!f.contains("references")) continue;
        for (auto& [slot, arr] : f.at("references").items()) {
            for (auto& r : arr) {
                std::string name = r.at("name").get<std::string>();
                const std::string before = name;
                for (const auto& [from, to] : renames) name = replaceAll(name, from, to);
                if (name != before) r["name"] = resortDerived(name);
            }
        }
    }
    // The rollback marker counted the old features: each PrismCut became two nodes.
    if (doc.contains("rollback") && !doc.at("rollback").is_null()) {
        const std::size_t rb = checkedInteger<std::size_t>(doc.at("rollback"), "rollback");
        std::size_t extra = 0, k = 0;
        for (const auto& f : doc.at("features")) {
            if (k++ >= rb) break;
            if (f.at("type").get<std::string>() == "PrismCut") ++extra;
        }
        doc["rollback"] = rb + extra;
    }
    doc["features"] = features;
    doc["version"] = 3;
    doc.erase("cache");  // cached shapes of v2 carry the old names
    return doc;
}

// Does the feature use a mode of fillet, chamfer or shell of level 2 (docs/modeling/PART_LEVEL2_PLAN.md, A2)?
// Such a document is written as v7, so that older versions refuse a file whose modes they would drop.
bool usesDressUpLevel2(const NodeDefinition& n) {
    auto option = [&](const char* name, const char* plain) {
        const auto it = n.options.find(name);
        return it != n.options.end() && it->second != plain;
    };
    auto has = [&](const char* slot) {
        const auto it = n.references.find(slot);
        return it != n.references.end() && !it->second.empty();
    };
    const bool chained = n.links.count("feature") != 0 && !n.links.at("feature").empty();
    if (n.type == "Fillet")
        return option("type", "edges") || option("radiusType", "constant") || option("profile", "circular") ||
               has("faces") || has("vertices") || has("facesA") || has("facesB") || has("side1") || has("middle") ||
               has("side2") || chained;
    if (n.type == "Chamfer") return option("target", "edges") || option("flip", "false") || has("faces") || has("vertices") || chained;
    if (n.type == "Shell") return has("thickFaces");
    return false;
}

// Does the feature use a mode of extrude, revolve or sweep of level 2 (docs/modeling/PART_LEVEL2_PLAN.md,
// A3)? Such a document is written as v10: an older reader would drop the start/end conditions, the
// second-direction draft, the ends of a revolve or the twist, and rebuild another body.
bool usesBaseLevel2(const NodeDefinition& n) {
    auto option = [&](const char* name) -> std::string {
        const auto it = n.options.find(name);
        return it == n.options.end() ? std::string() : it->second;
    };
    auto parameter = [&](const char* name) -> std::string {
        const auto it = n.parameters.find(name);
        return it == n.parameters.end() ? std::string("0") : it->second;
    };
    auto isZero = [](const std::string& e) { return e.empty() || e == "0" || e == "0.0"; };
    if (n.type == "Extrude") {
        const std::string extent = option("extent");
        const bool twoDirections = extent == "symmetric" || extent == "twoSided" || extent == "throughAllBoth";
        const std::string start = option("start");
        return (!start.empty() && start != "sketchPlane") || extent == "upToVertex" || extent == "upToBody" ||
               extent == "offsetFromFace" || !isZero(parameter("draftAngle2")) ||
               (twoDirections && !isZero(parameter("draftAngle")));
    }
    if (n.type == "Revolve") {
        const std::string extent = option("extent"), extent2 = option("extent2");
        return extent == "upToVertex" || extent == "upToSurface" || (!extent2.empty() && extent2 != "none");
    }
    if (n.type == "Sweep") {
        const std::string twist = option("twist");
        return option("orientation") == "support" || (!twist.empty() && twist != "none");
    }
    return false;
}

// Loft of level 2 and the boundary operation (docs/modeling/LOFT_BOUNDARY.md, B3): guide curves, a centre
// line, end conditions, a table of matched vertices or the Boundary feature make the document v16, so
// that older versions refuse a file whose loft or boundary surface they would not reproduce.
bool usesLoftLevel2(const NodeDefinition& n) {
    if (n.type == "Boundary") return true;
    if (n.type != "Loft") return false;
    auto option = [&](const char* name) -> std::string {
        const auto it = n.options.find(name);
        return it == n.options.end() ? std::string() : it->second;
    };
    for (const char* c : {"startCondition", "endCondition"}) {
        const std::string v = option(c);
        if (!v.empty() && v != "none") return true;
    }
    const std::string center = option("centerline");
    if (!center.empty() && center != "none") return true;
    for (const auto& [slot, list] : n.references)
        if (!list.empty() && slot.rfind("guideEdges", 0) == 0) return true;
    for (const auto& [slot, target] : n.links)
        if (!target.empty() && slot.rfind("guide", 0) == 0) return true;
    for (const auto& [name, t] : n.tables)
        if (!t.rows.empty()) return true;
    return false;
}

// Holes of level 2 (docs/modeling/HOLES.md, A4): HoleWizard, SteppedHole and CosmeticThread make the
// document v11, so that older versions refuse a file whose holes and cosmetic threads they would not know.
bool usesHoleLevel2(const NodeDefinition& n) {
    return n.type == "HoleWizard" || n.type == "SteppedHole" || n.type == "CosmeticThread";
}

// Patterns of level 2 (docs/modeling/PATTERNS_LEVEL2.md, A5): the features CurvePattern, SketchPointPattern,
// TablePattern, FillPattern and VariationalPattern, a table (points, skipped and mirrored instances,
// the values of a variational pattern) or mirrored instances of a linear, circular or body pattern make the
// document v13, so that older versions refuse a file whose instances they would not reproduce.
bool usesPatternLevel2(const NodeDefinition& n) {
    if (n.type == "CurvePattern" || n.type == "SketchPointPattern" || n.type == "TablePattern" ||
        n.type == "FillPattern" || n.type == "VariationalPattern")
        return true;
    for (const auto& [name, t] : n.tables)
        if (!t.rows.empty()) return true;
    const auto mirror = n.options.find("mirror");
    return mirror != n.options.end() && mirror->second != "none";
}

// Bodies of level 2 (docs/modeling/BODIES_LEVEL2.md, A6): SplitBody, MoveBody, ScaleBody, MirrorPart and
// DerivedPart make the document v14, so that older versions refuse a file whose bodies they would not
// know. The condition follows v12 (parametrics): a v14 reader reads every earlier version, and a
// document with both is v14.
bool usesBodiesLevel2(const NodeDefinition& n) {
    return n.type == "SplitBody" || n.type == "MoveBody" || n.type == "ScaleBody" || n.type == "MirrorPart" ||
           n.type == "DerivedPart";
}

// Curves of level 2 (docs/modeling/CURVES_LEVEL2.md, B2a): the curve nodes (Helix, CurveThroughPoints,
// ProjectedCurve, IntersectionCurve, CompositeCurve, EquationCurve), SplitLine, Spring, ModeledThread and
// a Sweep or CurvePattern along a curve node (path or guide "curve", binormal "axis") make the document
// v15, so that older versions refuse a file whose curves they would not know.
bool usesCurvesLevel2(const NodeDefinition& n) {
    if (n.type == "Helix" || n.type == "CurveThroughPoints" || n.type == "ProjectedCurve" || n.type == "IntersectionCurve" ||
        n.type == "CompositeCurve" || n.type == "EquationCurve" || n.type == "SplitLine" || n.type == "Spring" ||
        n.type == "ModeledThread")
        return true;
    if (n.type != "Sweep" && n.type != "CurvePattern") return false;
    for (const char* name : {"path", "guide"}) {
        const auto it = n.options.find(name);
        if (it != n.options.end() && it->second == "curve") return true;
    }
    const auto binormal = n.options.find("binormal");
    return binormal != n.options.end() && binormal->second == "axis";
}

// Surface bodies of level 2 (docs/modeling/SURFACES.md, B4a): the surface features and a surface result of
// Extrude, Revolve, Sweep or Loft make the document v18, so that older versions refuse a file whose surfaces
// they would not reproduce (they would build a solid or fail). The condition follows v16: a v18 reader reads
// every earlier version.
bool usesSurfacesLevel2(const NodeDefinition& n) {
    if (n.type == "PlanarSurface" || n.type == "FillSurface" || n.type == "OffsetSurface" || n.type == "ExtendSurface" ||
        n.type == "KnitSurface" || n.type == "ThickenSurface")
        return true;
    if (n.type != "Extrude" && n.type != "Revolve" && n.type != "Sweep" && n.type != "Loft") return false;
    const auto it = n.options.find("result");
    return it != n.options.end() && it->second == "surface";
}
// Surface operations on bodies (docs/modeling/SURFACES.md, B4b): trim, cut with a surface, replace face, ruled
// surface, delete face and mid surface make the document v20 (a v20 reader reads every earlier version).
bool usesSurfacesLevel2b(const NodeDefinition& n) {
    return n.type == "TrimSurface" || n.type == "CutWithSurface" || n.type == "ReplaceFace" || n.type == "RuledSurface" ||
           n.type == "DeleteFace" || n.type == "MidSurface";
}
// Direct editing (docs/modeling/DIRECT_EDIT.md, B5): the nodes ImportBody, DeleteFaceHeal, OffsetFaces, MoveFace,
// ChangeFilletRadius, ChangeChamfer, EditHole, EditBoss and FaceDimension make the document v21, so that older versions
// refuse a file whose face edits they would not reproduce. Version 20 is written by another stage; a v21 reader reads
// every earlier version.
bool usesDirectEdit(const NodeDefinition& n) {
    return n.type == "ImportBody" || n.type == "DeleteFaceHeal" || n.type == "OffsetFaces" || n.type == "MoveFace" ||
           n.type == "ChangeFilletRadius" || n.type == "ChangeChamfer" || n.type == "EditHole" || n.type == "EditBoss" ||
           n.type == "FaceDimension";
}
// Text, wrapping and embossing (docs/modeling/TEXT_WRAP.md, C1): a sketch with a text, and the nodes Wrap and Emboss
// make the document v22, so that older versions refuse a file whose text, wrapped faces or relief they would not
// reproduce. A v22 reader reads every earlier version.
bool usesTextWrap(const NodeDefinition& n) {
    if (n.type == "Wrap" || n.type == "Emboss") return true;
    if (!n.sketch) return false;
    return std::any_of(n.sketch->geometry.begin(), n.sketch->geometry.end(),
                       [](const SketchGeometryDef& g) { return g.type == SketchGeometryType::Text; });
}
// Frames (docs/modeling/FRAMES.md, C2a): the nodes Frame and TrimExtendMember make the document v23, so that older
// versions refuse a file whose members they would not reproduce. A v23 reader reads every earlier version.
// Mesh nodes (docs/modeling/MESH_TO_BREP.md, D2) make the document v26 (24 and 25 belong to other stages).
bool usesMeshBody(const NodeDefinition& n) { return n.type == "MeshToBody" || n.type == "MeshFitSurfaces" || n.type == "MeshBoolean"; }
// Weldments (C2b): the nodes EndCap, Gusset, Plate and Weld make the document v24.
bool usesWeldments(const NodeDefinition& n) { return n.type == "EndCap" || n.type == "Gusset" || n.type == "Plate" || n.type == "Weld"; }
bool usesFrame(const NodeDefinition& n) { return n.type == "Frame" || n.type == "TrimExtendMember"; }
// Mould nodes (docs/modeling/MOLDS.md, D1): shrinkage, parting line and surface, split into the matrix and the punch
// make the document v25; an older reader refuses it.
bool usesMold(const NodeDefinition& n) {
    return n.type == "MoldScale" || n.type == "PartingLine" || n.type == "PartingSurface" || n.type == "MoldSplit";
}
// Saved geometry analyses (docs/modeling/ANALYSIS_LEVEL2.md, B6) make the document v19: an older reader
// would drop them. Version 17 (B2b) and 18 (B4a) are written by other stages; a v19 reader reads them.
bool usesAnalysisLevel2(const std::vector<SavedAnalysis>& analyses) { return !analyses.empty(); }
bool usesMateReferences(const std::vector<SavedMateReference>& references) { return !references.empty(); }

// Options as written: the options of external references (B1a) are left out while empty, so that a document that does not use
// them is the same as before.
std::map<std::string, std::string> writtenOptions(std::map<std::string, std::string> options) {
    for (const char* name : {"limitExternal", "external", "externalRefs"}) {
        const auto it = options.find(name);
        if (it != options.end() && it->second.empty()) options.erase(it);
    }
    return options;
}
// 3D sketch (docs/modeling/SKETCH3D.md, B2b): a Sketch3D node and a Loft whose guides or centre line are curves
// (options guides/centerline = "curve") make the document v17, so that older versions refuse a file whose 3D
// sketch or curve guides they would not reproduce.
bool usesSketch3D(const NodeDefinition& n) {
    if (n.type == "Sketch3D" || n.sketch3d.has_value()) return true;
    if (n.type != "Loft") return false;
    for (const char* name : {"guides", "centerline"}) {
        const auto it = n.options.find(name);
        if (it != n.options.end() && it->second == "curve") return true;
    }
    return false;
}

}  // namespace

std::string sketchDataToJson(const SketchData& data) { return sketchToJson(data).dump(); }

Result<SketchData> sketchDataFromJson(std::string_view text) {
    try {
        const json j = json::parse(text);
        return sketchFromJson(j);
    } catch (const std::exception& e) {
        return Error{ErrorCode::ParseError, std::string("sketch: ") + e.what()};
    }
}

Result<std::string> PartDocument::toJson(const SaveOptions& options) const {
    try {
        // Without a configuration table the document is written as v3, readable by older versions.
        // ...and without reference meshes as v4, so that older versions refuse a file whose meshes
        // they would drop; likewise with saved sections and measurements as v6.
        // Fillet, chamfer or shell of level 2 (A2) makes it v7; sheet metal settings or features
        // (type "Sheet…") make it v8; sketches of level 2 (splines through points, conics, blocks,
        // derived curves, curvature and length constraints) make it v9; extrude, revolve or sweep of level 2 (A3: start
        // from an offset/vertex/surface, end to a vertex/body/offset from a surface, draft in both
        // directions, revolve to a vertex or surface, twist, support surface) make it v10; holes of level 2 (HoleWizard,
        // SteppedHole, CosmeticThread) make it v11; measure variables, rules or
        // project variables (parametrization level 2, C3) make it v12; patterns of level 2 (A5: by
        // curve, by sketch points, by table, fill, variational; skipped and mirrored instances) make
        // it v13; the bodies of level 2 (A6: split, move, scale, mirror part, derived
        // part, derived sources) make it v14; curves of level 2 (B2a: helix, curve through points,
        // projection, intersection, composite and equation curves, split line, spring, modeled thread,
        // a sweep or a pattern along a curve) make it v15; surface bodies of level 2 (B4a) make it v18; the surface operations on bodies (B4b) make it v20. A reader of version N
        // reads all content of lower versions.
        bool dressUp2 = false;
        for (const auto& n : nodes_) dressUp2 = dressUp2 || usesDressUpLevel2(*n);
        const bool hasSheet = sheetMetal_.has_value() ||
                              std::any_of(nodes_.begin(), nodes_.end(), [](const auto& n) { return n->type.rfind("Sheet", 0) == 0; });
        bool level2 = false, baseLevel2 = false;
        for (const auto& n : nodes_) level2 = level2 || (n->sketch && usesSketchLevel2(*n->sketch));
        for (const auto& n : nodes_) baseLevel2 = baseLevel2 || usesBaseLevel2(*n);
        bool holes2 = false;
        for (const auto& n : nodes_) holes2 = holes2 || usesHoleLevel2(*n);
        const bool parametrics = !measureVariables_.empty() || !rules_.empty() || project_.has_value();
        bool patterns2 = false;
        for (const auto& n : nodes_) patterns2 = patterns2 || usesPatternLevel2(*n);
        bool loft2 = false;
        for (const auto& n : nodes_) loft2 = loft2 || usesLoftLevel2(*n);
        bool bodies2 = !derived_.empty();
        for (const auto& n : nodes_) bodies2 = bodies2 || usesBodiesLevel2(*n);
        bool curves2 = false;
        for (const auto& n : nodes_) curves2 = curves2 || usesCurvesLevel2(*n);
        bool sketch3d = false;
        for (const auto& n : nodes_) sketch3d = sketch3d || usesSketch3D(*n);
        bool surfaces2 = !hiddenSurfaces_.empty();
        for (const auto& n : nodes_) surfaces2 = surfaces2 || usesSurfacesLevel2(*n);
        bool surfaces2b = false;
        for (const auto& n : nodes_) surfaces2b = surfaces2b || usesSurfacesLevel2b(*n);
        bool directEdit = false;
        for (const auto& n : nodes_) directEdit = directEdit || usesDirectEdit(*n);
        bool mold = false;
        for (const auto& n : nodes_) mold = mold || usesMold(*n);
        bool textWrap = false;
        for (const auto& n : nodes_) textWrap = textWrap || usesTextWrap(*n);
        bool meshBodies = false;
        for (const auto& n : nodes_) meshBodies = meshBodies || usesMeshBody(*n);
        bool frames = false;
        for (const auto& n : nodes_) frames = frames || usesFrame(*n);
        bool weldments = false;
        for (const auto& n : nodes_) weldments = weldments || usesWeldments(*n);
        json doc{{"format", kFormatName},
                 {"version", usesSeriesLinks() ? 31 : usesPublishedGeometry() ? 30 : usesAdaptiveParameters() ? 29 : usesExternalReferences() ? 28 : usesMateReferences(mateReferences_) ? 27 : meshBodies ? 26 : mold ? 25 : weldments ? 24 : frames ? 23 : textWrap ? 22 : directEdit ? 21 : surfaces2b ? 20 : usesAnalysisLevel2(analyses_) ? 19 : surfaces2 ? 18 : sketch3d ? 17 : loft2 ? 16 : curves2 ? 15 : bodies2 ? 14 : patterns2 ? 13 : parametrics ? 12 : holes2 ? 11 : baseLevel2 ? 10 : level2 ? 9 : hasSheet ? 8 : dressUp2 ? 7 : (!sections_.empty() || !measurements_.empty()) ? 6 : !meshes_.empty() ? 5 : !table_.empty() ? 4 : 3}};
        json vars = json::array();
        for (const auto& [name, expr] : variables_) vars.push_back(json{{"name", name}, {"expression", expr}});
        doc["variables"] = vars;
        doc["rollback"] = rollback_ ? json(*rollback_) : json();
        json features = json::array();
        json cache = json::object();
        for (const auto& n : nodes_) {
            json refs = json::object();
            for (const auto& [slot, list] : n->references) {
                json arr = json::array();
                for (const auto& r : list) arr.push_back(referenceToJson(r));
                refs[slot] = arr;
            }
            json f{{"id", n->id},
                   {"type", n->type},
                   {"label", n->label},
                   {"suppressed", n->suppressed},
                   {"parameters", n->parameters},
                   {"options", writtenOptions(n->options)},
                   {"references", refs},
                   {"links", n->links}};
            if (n->sketch) f["sketch"] = sketchToJson(*n->sketch);
            if (n->sketch3d) f["sketch3d"] = json::parse(sketch3dToJson(*n->sketch3d));
            json tables = json::object();
            for (const auto& [name, t] : n->tables)
                if (!t.rows.empty()) tables[name] = json{{"columns", t.columns}, {"rows", t.rows}};
            if (!tables.empty()) f["tables"] = std::move(tables);
            features.push_back(std::move(f));
            if (options.includeCache && n->output && n->hash && !n->frame && !n->meshResult) {
                auto bytes = kernel::writeBrepBinary(kernel::Shape(n->output->shape()));
                if (!bytes) return Result<std::string>::failure(bytes.error().code, "cache of " + n->id + ": " + bytes.error().message);
                json reports = json::array();
                for (const auto& rep : n->reports) reports.push_back(resolutionToJson(rep));
                json entry = elementsToJson(*n->output);
                entry["hash"] = hex64(*n->hash);
                entry["state"] = toString(n->state);
                entry["messages"] = n->messages;
                entry["values"] = n->values;
                entry["reports"] = reports;
                entry["brep"] = base64Encode(bytes.value());
                if (n->orientation != 1) entry["orientation"] = n->orientation;
                if (!n->copies.empty()) {
                    // Pattern copies (FeatureInfo::copies): rows of the 3×4 matrix of each transform.
                    json copies = json::array();
                    for (const gp_Trsf& t : n->copies) {
                        json m = json::array();
                        for (int r = 1; r <= 3; ++r)
                            for (int c = 1; c <= 4; ++c) m.push_back(t.Value(r, c));
                        copies.push_back(std::move(m));
                    }
                    entry["copies"] = std::move(copies);
                }
                if (!n->tool.IsNull() && n->toolMode) {
                    auto toolBytes = kernel::writeBrepBinary(kernel::Shape(n->tool));
                    if (!toolBytes) {
                        return Result<std::string>::failure(toolBytes.error().code,
                                                            "tool cache of " + n->id + ": " + toolBytes.error().message);
                    }
                    entry["tool"] = base64Encode(toolBytes.value());
                    entry["toolMode"] = toString(*n->toolMode);
                }
                cache[n->id] = std::move(entry);
            }
        }
        doc["features"] = features;
        if (!table_.empty()) {
            json columns = json::array();
            for (const auto& c : table_.columns) columns.push_back(json{{"kind", toString(c.kind)}, {"target", c.target}});
            json rows = json::array();
            for (const auto& r : table_.rows) {
                rows.push_back(json{{"designation", r.designation}, {"name", r.name}, {"cells", r.cells}});
            }
            doc["configurations"] = json{{"columns", columns}, {"rows", rows}, {"active", table_.active}};
        }
        if (!meshes_.empty()) {
            json meshes = json::array();
            for (const MeshEntry& e : meshes_) {
                meshes.push_back(json{{"id", e.id},
                                      {"label", e.label},
                                      {"fileName", e.fileName},
                                      {"format", kernel::toString(e.format)},
                                      {"unit", e.unit},
                                      {"rotation", e.rotationDegrees},
                                      {"translation", e.translation},
                                      {"visible", e.visible},
                                      {"opacity", e.opacity},
                                      {"data", base64Encode(std::vector<std::uint8_t>(e.data->begin(), e.data->end()))}});
            }
            doc["referenceMeshes"] = meshes;
        }
        if (!hiddenSurfaces_.empty()) doc["hiddenSurfaces"] = hiddenSurfaces_;
        if (!sections_.empty()) {
            json arr = json::array();
            for (const SectionInfo& i : sections()) {
                const SavedSection& e = i.saved;
                json o{{"id", e.id}, {"name", e.name}, {"plane", toString(e.axis)}, {"offset", e.offset},
                       {"flip", e.flip}, {"visible", e.visible}};
                if (e.axis == SectionAxis::Datum) o["datum"] = e.datum;
                arr.push_back(std::move(o));
            }
            doc["sections"] = arr;
        }
        if (!measurements_.empty()) {
            json arr = json::array();
            // The value of a measurement that no longer resolves is the last one found.
            for (const MeasurementInfo& i : measurements()) {
                const SavedMeasurement& e = i.saved;
                json o{{"id", e.id}, {"label", e.label}, {"type", toString(e.type)}, {"a", referenceToJson(e.a)},
                       {"value", i.value}, {"unit", i.unit}};
                if (e.b) o["b"] = referenceToJson(*e.b);
                arr.push_back(std::move(o));
            }
            doc["measurements"] = arr;
        }
        if (!externalReferences_.empty()) {
            json arr = json::array();
            for (const SavedExternalReference& e : externalReferences_) {
                json o{{"id", e.id}, {"name", e.name}, {"kind", toString(e.kind)}, {"brep", e.brep}, {"stamp", e.stamp}};
                if (!e.sourcePath.empty()) o["sourcePath"] = e.sourcePath;
                if (!e.hostPath.empty()) o["hostPath"] = e.hostPath;
                if (!e.sourceName.empty()) o["sourceName"] = e.sourceName;
                json elements = json::array();
                for (const TopoReference& r : e.elements) elements.push_back(referenceToJson(r));
                if (!elements.empty()) o["elements"] = std::move(elements);
                if (!e.publication.empty()) o["publication"] = e.publication;
                if (e.frozen) o["frozen"] = true;
                if (e.locked) o["locked"] = true;
                if (e.broken) o["broken"] = true;
                if (e.lost) {
                    o["lost"] = true;
                    o["lostReason"] = e.lostReason;
                }
                arr.push_back(std::move(o));
            }
            doc["externalReferences"] = std::move(arr);
        }
        if (!publications_.empty()) {
            json arr = json::array();
            for (const SavedPublication& e : publications_) {
                json o{{"id", e.id}, {"name", e.name}, {"kind", toString(e.kind)}};
                if (e.kind == PublicationKind::Face || e.kind == PublicationKind::Edge) o["element"] = referenceToJson(e.element);
                else o["feature"] = e.feature;
                arr.push_back(std::move(o));
            }
            doc["publications"] = std::move(arr);
        }
        if (!seriesLinks_.empty()) {
            json arr = json::array();
            for (const SavedSeriesLink& l : seriesLinks_)
                arr.push_back(json{{"feature", l.feature}, {"series", l.series}, {"role", l.role}});
            doc["seriesLinks"] = std::move(arr);
        }
        if (const auto adaptive = adaptiveParameters(); !adaptive.empty()) {
            json arr = json::array();
            for (const AdaptiveParameter& a : adaptive) {
                json o{{"variable", a.variable}};
                if (a.min) o["min"] = *a.min;
                if (a.max) o["max"] = *a.max;
                arr.push_back(std::move(o));
            }
            doc["adaptiveParameters"] = std::move(arr);
        }
        if (usesMateReferences(mateReferences_)) {
            json arr = json::array();
            for (const SavedMateReference& e : mateReferences_)
                arr.push_back({{"id", e.id}, {"name", e.name}, {"use", toString(e.use)}, {"element", referenceToJson(e.element)}});
            doc["mateReferences"] = std::move(arr);
        }
        if (usesAnalysisLevel2(analyses_)) {
            json arr = json::array();
            for (const SavedAnalysis& e : analyses_) {
                json o{{"id", e.id}, {"name", e.name}, {"kind", toString(e.kind)}, {"numbers", json::object()}, {"texts", json::object()}};
                for (const auto& [key, value] : e.numbers) o["numbers"][key] = value;
                for (const auto& [key, value] : e.texts) o["texts"][key] = value;
                json elements = json::array();
                for (const TopoReference& r : e.elements) elements.push_back(referenceToJson(r));
                o["elements"] = std::move(elements);
                arr.push_back(std::move(o));
            }
            doc["analyses"] = std::move(arr);
        }
        if (!measureVariables_.empty()) {
            json arr = json::array();
            for (const MeasureVariable& m : measureVariables_) {
                json o{{"name", m.name}, {"quantity", toString(m.quantity)}, {"after", m.after}};
                if (m.a) o["a"] = referenceToJson(*m.a);
                if (m.b) o["b"] = referenceToJson(*m.b);
                arr.push_back(std::move(o));
            }
            doc["measureVariables"] = std::move(arr);
        }
        if (!rules_.empty()) {
            json arr = json::array();
            for (const ParameterRule& r : rules_) {
                arr.push_back(json{{"id", r.id}, {"condition", r.condition}, {"message", r.message},
                                   {"messageEn", r.messageEn}, {"severity", toString(r.severity)}});
            }
            doc["rules"] = std::move(arr);
        }
        if (!derived_.empty()) {
            json arr = json::array();
            for (const DerivedSource& d : derived_) {
                json o{{"id", d.id}, {"name", d.name}, {"revision", d.revision}, {"source", d.json}};
                if (!d.configuration.empty()) o["configuration"] = d.configuration;
                arr.push_back(std::move(o));
            }
            doc["derivedSources"] = std::move(arr);
        }
        if (project_) {
            json vars = json::array();
            for (const ProjectVariable& v : project_->file.variables) {
                json item{{"name", v.name}, {"expression", v.expression}};
                if (!v.comment.empty()) item["comment"] = v.comment;
                vars.push_back(std::move(item));
            }
            doc["projectVariables"] = json{{"source", project_->source}, {"name", project_->file.name},
                                           {"revision", project_->file.revision}, {"variables", vars}};
        }
        if (sheetMetal_) {
            const SheetMetalSettings& m = *sheetMetal_;
            json o{{"thickness", m.thickness},   {"radius", m.radius},         {"kFactor", m.kFactor},
                   {"kSource", m.kSource},       {"relief", m.relief},         {"reliefWidth", m.reliefWidth},
                   {"reliefDepth", m.reliefDepth}, {"material", m.material}};
            if (m.flatFixedFace) o["flatFixedFace"] = referenceToJson(*m.flatFixedFace);
            doc["sheetMetal"] = std::move(o);
        }
        // Document properties: optional fields, readers of v3-v5 without them ignore them; the
        // material keeps the shape the page has written since v3 ({"id", "density"}).
        json props = json::object();
        const std::pair<const char*, const std::string*> fields[] = {{"designation", &properties_.designation},
                                                                     {"name", &properties_.name},
                                                                     {"developer", &properties_.developer},
                                                                     {"organization", &properties_.organization},
                                                                     {"note", &properties_.note}};
        for (const auto& [key, value] : fields)
            if (!value->empty()) props[key] = *value;
        if (!props.empty()) doc["properties"] = std::move(props);
        if (!properties_.material.empty() || properties_.density) {
            json m = json::object();
            m["id"] = properties_.material.empty() ? std::string("custom") : properties_.material;
            if (properties_.density) m["density"] = *properties_.density;
            doc["material"] = std::move(m);
        }
        if (options.includeCache) doc["cache"] = cache;
        return doc.dump(1);
    } catch (const std::exception& e) {
        return Result<std::string>::failure(ErrorCode::OperationFailed, std::string("save failed: ") + e.what());
    }
}

Result<PartDocument> PartDocument::fromJson(std::string_view text, std::shared_ptr<const FeatureRegistry> registry,
                                            RebuildReport* report) {
    using R = Result<PartDocument>;
    if (!registry) return R::failure(ErrorCode::InvalidInput, "registry is null");
    json doc;
    try {
        doc = json::parse(text);
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::ParseError, std::string("not JSON: ") + e.what());
    }
    try {
        if (!doc.is_object() || doc.value("format", std::string()) != kFormatName) {
            return R::failure(ErrorCode::ParseError, std::string("not a ") + kFormatName + " document");
        }
        const int version = checkedInteger<int>(doc.at("version"), "version");
        if (version > kFormatVersion) {
            return R::failure(ErrorCode::Unsupported, "format version " + std::to_string(version) +
                                                          " is newer than the supported " +
                                                          std::to_string(kFormatVersion));
        }
        if (version < 1) return R::failure(ErrorCode::ParseError, "invalid format version " + std::to_string(version));
        if (version == 1) doc = migrateV1(doc, *registry);
        if (checkedInteger<int>(doc.at("version"), "version") == 2) doc = migrateV2(std::move(doc));

        PartDocument part(registry);
        for (const auto& v : doc.at("variables")) {
            auto st = part.setVariable(v.at("name").get<std::string>(), v.at("expression").get<std::string>());
            if (!st) return R::failure(ErrorCode::ParseError, "variable: " + st.error().message);
        }
        for (const auto& f : doc.at("features")) {
            FeatureSpec spec;
            spec.type = f.at("type").get<std::string>();
            spec.id = f.at("id").get<std::string>();
            spec.label = f.value("label", std::string());
            spec.suppressed = f.value("suppressed", false);
            spec.parameters = f.value("parameters", std::map<std::string, std::string>());
            spec.options = f.value("options", std::map<std::string, std::string>());
            if (f.contains("references")) {
                for (const auto& [slot, arr] : f.at("references").items()) {
                    auto& list = spec.references[slot];
                    for (const auto& r : arr) list.push_back(referenceFromJson(r));
                }
            }
            spec.links = f.value("links", std::map<std::string, std::string>());
            if (f.contains("sketch")) spec.sketch = sketchFromJson(f.at("sketch"));
            if (f.contains("sketch3d")) {
                auto d = sketch3dFromJson(f.at("sketch3d").dump());
                if (!d) return R::failure(ErrorCode::ParseError, "feature '" + spec.id + "', 3D sketch data: " + d.error().message);
                spec.sketch3d = std::move(d).value();
            }
            if (f.contains("tables")) {
                if (!f.at("tables").is_object()) return R::failure(ErrorCode::ParseError, "feature '" + spec.id + "': tables must be an object");
                for (const auto& [name, t] : f.at("tables").items()) {
                    FeatureTable table;
                    table.columns = t.value("columns", std::vector<std::string>());
                    table.rows = t.value("rows", std::vector<std::vector<std::string>>());
                    spec.tables[name] = std::move(table);
                }
            }
            if (!registry->contains(spec.type)) {
                return R::failure(ErrorCode::Unsupported, "unknown feature type '" + spec.type + "'");
            }
            auto id = part.addFeature(std::move(spec), part.size());
            if (!id) return R::failure(ErrorCode::ParseError, "feature: " + id.error().message);
        }
        const json& rb = doc.value("rollback", json());
        if (!rb.is_null()) {
            auto st = part.setRollback(checkedInteger<std::size_t>(rb, "rollback"));
            if (!st) return R::failure(ErrorCode::ParseError, st.error().message);
        }
        if (doc.contains("configurations")) {
            const json& cj = doc.at("configurations");
            ConfigurationTable table;
            for (const auto& c : cj.at("columns")) {
                const std::string kind = c.at("kind").get<std::string>();
                auto k = configurationColumnKindFromString(kind);
                if (!k) return R::failure(ErrorCode::ParseError, "configurations: unknown column kind '" + kind + "'");
                table.columns.push_back({*k, c.value("target", std::string())});
            }
            for (const auto& r : cj.at("rows")) {
                table.rows.push_back({r.at("designation").get<std::string>(), r.value("name", std::string()),
                                      r.at("cells").get<std::vector<std::string>>()});
            }
            table.active = cj.value("active", std::string());
            auto st = part.setConfigurationTable(std::move(table));
            if (!st) return R::failure(ErrorCode::ParseError, "configurations: " + st.error().message);
        }
        {
            DocumentProperties props;
            if (doc.contains("properties")) {
                const json& pj = doc.at("properties");
                if (!pj.is_object()) return R::failure(ErrorCode::ParseError, "properties: expected an object");
                for (auto [key, target] : {std::pair<const char*, std::string*>{"designation", &props.designation},
                                           {"name", &props.name},
                                           {"developer", &props.developer},
                                           {"organization", &props.organization},
                                           {"note", &props.note}}) {
                    if (!pj.contains(key)) continue;
                    if (!pj.at(key).is_string())
                        return R::failure(ErrorCode::ParseError, std::string("properties: '") + key + "' must be a string");
                    *target = pj.at(key).get<std::string>();
                }
            }
            // The material written by the page since v3; a malformed field is ignored as the
            // page does (docs/ui/PART_MODELING_UI.md, "Материал").
            if (doc.contains("material") && doc.at("material").is_object()) {
                const json& mj = doc.at("material");
                if (mj.contains("id") && mj.at("id").is_string()) props.material = mj.at("id").get<std::string>();
                if (mj.contains("density") && mj.at("density").is_number()) {
                    const double rho = mj.at("density").get<double>();
                    if (std::isfinite(rho) && rho > 0) props.density = rho;
                }
            }
            if (auto st = part.setProperties(std::move(props)); !st)
                return R::failure(ErrorCode::ParseError, "properties: " + st.error().message);
        }
        if (doc.contains("sheetMetal")) {
            const json& sj = doc.at("sheetMetal");
            if (!sj.is_object()) return R::failure(ErrorCode::ParseError, "sheetMetal: expected an object");
            SheetMetalSettings m;
            for (auto [key, target] : {std::pair<const char*, std::string*>{"thickness", &m.thickness},
                                       {"radius", &m.radius},
                                       {"kFactor", &m.kFactor},
                                       {"kSource", &m.kSource},
                                       {"relief", &m.relief},
                                       {"reliefWidth", &m.reliefWidth},
                                       {"reliefDepth", &m.reliefDepth},
                                       {"material", &m.material}}) {
                if (!sj.contains(key)) continue;
                if (!sj.at(key).is_string()) return R::failure(ErrorCode::ParseError, std::string("sheetMetal: '") + key + "' must be a string");
                *target = sj.at(key).get<std::string>();
            }
            if (sj.contains("flatFixedFace")) m.flatFixedFace = referenceFromJson(sj.at("flatFixedFace"));
            if (auto st = part.validateSheetMetal(m); !st) return R::failure(ErrorCode::ParseError, "sheetMetal: " + st.error().message);
            part.sheetMetal_ = std::move(m);
        }
        if (doc.contains("referenceMeshes")) {
            for (const auto& m : doc.at("referenceMeshes")) {
                ReferenceMeshSpec spec;
                spec.id = m.at("id").get<std::string>();
                spec.label = m.value("label", std::string());
                spec.fileName = m.value("fileName", std::string());
                const std::string format = m.value("format", std::string("stl"));
                const auto f = kernel::meshFileFormatFromString(format);
                if (!f) return R::failure(ErrorCode::ParseError, "reference mesh '" + spec.id + "': unknown format '" + format + "'");
                spec.format = *f;
                spec.unit = m.value("unit", std::string("mm"));
                spec.rotationDegrees = m.value("rotation", kernel::Point3{0, 0, 0});
                spec.translation = m.value("translation", kernel::Point3{0, 0, 0});
                spec.visible = m.value("visible", true);
                spec.opacity = m.value("opacity", 0.5);
                auto bytes = base64Decode(m.at("data").get<std::string>());
                if (!bytes) return R::failure(ErrorCode::ParseError, "reference mesh '" + spec.id + "': invalid base64");
                spec.data.assign(bytes->begin(), bytes->end());
                auto id = part.addReferenceMesh(std::move(spec));
                if (!id) return R::failure(id.error().code, "reference mesh: " + id.error().message);
            }
        }
        if (doc.contains("hiddenSurfaces")) part.hiddenSurfaces_ = doc.at("hiddenSurfaces").get<std::vector<std::string>>();
        if (doc.contains("sections")) {
            for (const auto& j : doc.at("sections")) {
                SavedSection e;
                e.id = j.at("id").get<std::string>();
                e.name = j.value("name", e.id);
                const std::string axis = j.value("plane", std::string("X"));
                const auto a = sectionAxisFromString(axis);
                if (!a) return R::failure(ErrorCode::ParseError, "section '" + e.id + "': unknown plane '" + axis + "'");
                e.axis = *a;
                e.datum = j.value("datum", std::string());
                e.offset = j.value("offset", 0.0);
                e.flip = j.value("flip", false);
                e.visible = j.value("visible", true);
                if (!std::isfinite(e.offset)) return R::failure(ErrorCode::ParseError, "section '" + e.id + "': offset is not finite");
                part.sections_.push_back(std::move(e));
            }
        }
        if (doc.contains("measurements")) {
            for (const auto& j : doc.at("measurements")) {
                SavedMeasurement e;
                e.id = j.at("id").get<std::string>();
                e.label = j.value("label", e.id);
                const std::string type = j.at("type").get<std::string>();
                const auto t = measurementTypeFromString(type);
                if (!t) return R::failure(ErrorCode::ParseError, "measurement '" + e.id + "': unknown type '" + type + "'");
                e.type = *t;
                e.a = referenceFromJson(j.at("a"));
                if (j.contains("b")) e.b = referenceFromJson(j.at("b"));
                if (measurementOperands(e.type) == 2 && !e.b)
                    return R::failure(ErrorCode::ParseError, "measurement '" + e.id + "': the second element is missing");
                e.value = j.value("value", 0.0);
                e.unit = j.value("unit", std::string(measurementUnit(e.type)));
                part.measurements_.push_back(std::move(e));
            }
        }
        if (doc.contains("externalReferences")) {
            for (const auto& j : doc.at("externalReferences")) {
                SavedExternalReference e;
                e.id = j.at("id").get<std::string>();
                e.name = j.value("name", std::string());
                const std::string kind = j.value("kind", std::string("face"));
                const auto k = externalGeometryKindFromString(kind);
                if (!k) return R::failure(ErrorCode::ParseError, "external reference '" + e.id + "': unknown kind '" + kind + "'");
                e.kind = *k;
                if (j.contains("sourcePath")) e.sourcePath = j.at("sourcePath").get<std::vector<std::uint32_t>>();
                if (j.contains("hostPath")) e.hostPath = j.at("hostPath").get<std::vector<std::uint32_t>>();
                e.sourceName = j.value("sourceName", std::string());
                if (j.contains("elements"))
                    for (const auto& r : j.at("elements")) e.elements.push_back(referenceFromJson(r));
                e.brep = j.value("brep", std::string());
                e.stamp = j.value("stamp", std::string());
                e.frozen = j.value("frozen", false);
                e.locked = j.value("locked", false);
                e.broken = j.value("broken", false);
                e.lost = j.value("lost", false);
                e.lostReason = j.value("lostReason", std::string());
                e.publication = j.value("publication", std::string());
                e.shape = externalBrepShape(e.brep);
                if (e.shape.IsNull()) return R::failure(ErrorCode::ParseError, "external reference '" + e.id + "': no geometry");
                e.liveStamp = e.stamp;
                part.externalReferences_.push_back(std::move(e));
            }
        }
        if (doc.contains("publications")) {
            for (const auto& j : doc.at("publications")) {
                SavedPublication e;
                e.id = j.at("id").get<std::string>();
                e.name = j.at("name").get<std::string>();
                const auto k = publicationKindFromString(j.at("kind").get<std::string>());
                if (!k) return R::failure(ErrorCode::ParseError, "publication '" + e.id + "': unknown kind");
                e.kind = *k;
                if (e.kind == PublicationKind::Face || e.kind == PublicationKind::Edge) e.element = referenceFromJson(j.at("element"));
                else e.feature = j.at("feature").get<std::string>();
                part.publications_.push_back(std::move(e));
            }
        }
        if (doc.contains("seriesLinks")) {
            for (const auto& j : doc.at("seriesLinks")) {
                SavedSeriesLink l{j.at("feature").get<std::string>(), j.at("series").get<std::string>(), j.at("role").get<std::string>()};
                if (l.series.empty() || (l.role != "clearance" && l.role != "tapped"))
                    return R::failure(ErrorCode::ParseError, "hole series link of '" + l.feature + "' is not valid");
                part.seriesLinks_.push_back(std::move(l));
            }
        }
        if (doc.contains("adaptiveParameters")) {
            for (const auto& j : doc.at("adaptiveParameters")) {
                AdaptiveParameter a;
                a.variable = j.at("variable").get<std::string>();
                if (j.contains("min")) a.min = j.at("min").get<double>();
                if (j.contains("max")) a.max = j.at("max").get<double>();
                if ((a.min && !std::isfinite(*a.min)) || (a.max && !std::isfinite(*a.max)) || (a.min && a.max && *a.min > *a.max))
                    return R::failure(ErrorCode::ParseError, "adaptive parameter '" + a.variable + "': invalid bounds");
                part.adaptive_.push_back(std::move(a));
            }
        }
        if (doc.contains("mateReferences")) {
            for (const auto& j : doc.at("mateReferences")) {
                SavedMateReference e;
                e.id = j.at("id").get<std::string>();
                e.name = j.at("name").get<std::string>();
                const std::string use = j.value("use", std::string("auto"));
                const auto u = mateReferenceUseFromString(use);
                if (!u) return R::failure(ErrorCode::ParseError, "mate reference '" + e.id + "': unknown use '" + use + "'");
                e.use = *u;
                e.element = referenceFromJson(j.at("element"));
                if (e.name.empty()) return R::failure(ErrorCode::ParseError, "mate reference '" + e.id + "': empty name");
                part.mateReferences_.push_back(std::move(e));
            }
        }
        if (doc.contains("analyses")) {
            for (const auto& j : doc.at("analyses")) {
                SavedAnalysis e;
                e.id = j.at("id").get<std::string>();
                e.name = j.value("name", e.id);
                const std::string kind = j.at("kind").get<std::string>();
                const auto k = analysisKindFromString(kind);
                if (!k) return R::failure(ErrorCode::ParseError, "analysis '" + e.id + "': unknown kind '" + kind + "'");
                e.kind = *k;
                if (j.contains("numbers"))
                    for (const auto& [key, value] : j.at("numbers").items()) e.numbers[key] = value.get<double>();
                if (j.contains("texts"))
                    for (const auto& [key, value] : j.at("texts").items()) e.texts[key] = value.get<std::string>();
                if (j.contains("elements"))
                    for (const auto& r : j.at("elements")) e.elements.push_back(referenceFromJson(r));
                auto valid = validateAnalysis(e);
                if (!valid) return R::failure(ErrorCode::ParseError, "analysis '" + e.id + "': " + valid.error().message);
                part.analyses_.push_back(std::move(e));
            }
        }
        if (doc.contains("measureVariables")) {
            for (const auto& j : doc.at("measureVariables")) {
                MeasureVariable m;
                m.name = j.at("name").get<std::string>();
                const std::string q = j.at("quantity").get<std::string>();
                const auto quantity = measureQuantityFromString(q);
                if (!quantity) return R::failure(ErrorCode::ParseError, "measure variable '" + m.name + "': unknown quantity '" + q + "'");
                m.quantity = *quantity;
                m.after = j.value("after", std::string());
                if (j.contains("a")) m.a = referenceFromJson(j.at("a"));
                if (j.contains("b")) m.b = referenceFromJson(j.at("b"));
                if (m.quantity == MeasureQuantity::Distance && (!m.a || !m.b))
                    return R::failure(ErrorCode::ParseError, "measure variable '" + m.name + "': a distance needs two elements");
                part.measureVariables_.push_back(std::move(m));
            }
        }
        if (doc.contains("rules")) {
            for (const auto& j : doc.at("rules")) {
                ParameterRule r;
                r.id = j.at("id").get<std::string>();
                r.condition = j.at("condition").get<std::string>();
                r.message = j.value("message", std::string());
                r.messageEn = j.value("messageEn", std::string());
                const std::string sev = j.value("severity", std::string("error"));
                const auto severity = ruleSeverityFromString(sev);
                if (!severity) return R::failure(ErrorCode::ParseError, "rule '" + r.id + "': unknown severity '" + sev + "'");
                r.severity = *severity;
                part.rules_.push_back(std::move(r));
            }
        }
        if (doc.contains("derivedSources")) {
            for (const auto& j : doc.at("derivedSources")) {
                DerivedSource d;
                d.id = j.at("id").get<std::string>();
                d.name = j.value("name", std::string());
                d.revision = j.value("revision", std::uint64_t(1));
                d.json = j.at("source").get<std::string>();
                d.configuration = j.value("configuration", std::string());
                part.derived_.push_back(std::move(d));
            }
        }
        if (doc.contains("projectVariables")) {
            const auto& j = doc.at("projectVariables");
            ProjectVariablesLink link;
            link.source = j.at("source").get<std::string>();
            link.file.name = j.value("name", std::string());
            link.file.revision = j.value("revision", std::uint64_t(1));
            for (const auto& item : j.at("variables")) {
                link.file.variables.push_back(ProjectVariable{item.at("name").get<std::string>(),
                                                              item.at("expression").get<std::string>(),
                                                              item.value("comment", std::string())});
            }
            part.project_ = std::move(link);
        }
        if (doc.contains("cache")) {
            for (const auto& [id, entry] : doc.at("cache").items()) {
                Node* n = part.node(id);
                if (!n) continue;
                auto named = namedShapeFromJson(entry.at("brep").get<std::string>(), entry);
                // A hardware fault in the BRep reader (ErrorCode::Fault) fails the load: the
                // process state is suspect (docs/kernel/KERNEL_CORE.md, "Повреждённые файлы").
                if (!named && named.error().code == ErrorCode::Fault) return R::failure(ErrorCode::Fault, named.error().message);
                if (!named) continue;  // unusable cache entry: the feature is recomputed
                auto state = featureStateFromString(entry.at("state").get<std::string>());
                if (!state) continue;
                CachedResult c;
                c.hash = parseHex64(entry.at("hash").get<std::string>());
                c.state = *state;
                c.messages = entry.at("messages").get<std::vector<std::string>>();
                c.values = entry.at("values").get<std::map<std::string, double>>();
                for (const auto& rep : entry.at("reports")) c.reports.push_back(resolutionFromJson(rep));
                c.output = std::make_shared<const NamedShape>(std::move(named).value());
                c.orientation = entry.value("orientation", 1);
                bool copiesOk = true;
                if (entry.contains("copies")) {
                    for (const auto& m : entry.at("copies")) {
                        if (!m.is_array() || m.size() != 12) {
                            copiesOk = false;
                            break;
                        }
                        gp_Trsf t;
                        try {
                          t.SetValues(m[0].get<double>(), m[1].get<double>(), m[2].get<double>(), m[3].get<double>(),
                                    m[4].get<double>(), m[5].get<double>(), m[6].get<double>(), m[7].get<double>(),
                                    m[8].get<double>(), m[9].get<double>(), m[10].get<double>(), m[11].get<double>());
                        } catch (const Standard_Failure&) {
                            copiesOk = false;
                            break;
                        }
                        c.copies.push_back(t);
                    }
                }
                if (!copiesOk) continue;  // unusable cache entry: the feature is recomputed
                if (entry.contains("tool")) {
                    auto toolBytes = base64Decode(entry.at("tool").get<std::string>());
                    if (!toolBytes) continue;
                    auto tool = kernel::readBrepBinary(*toolBytes);
                    if (!tool && tool.error().code == ErrorCode::Fault) {
                        return R::failure(ErrorCode::Fault, "cache: " + tool.error().message);
                    }
                    if (!tool) continue;
                    auto toolNamed = nameTool(n->id, tool.value().occt(), c.output.get());
                    if (!toolNamed) continue;
                    c.tool = tool.value().occt();
                    // toString(FeatureMode): "Boss", "Cut", "NewBody".
                    auto mode = featureModeFromString(entry.at("toolMode").get<std::string>());
                    if (!mode) continue;
                    c.toolMode = *mode;
                    c.toolNamed = std::make_shared<const NamedShape>(std::move(toolNamed).value());
                }
                n->cache = std::move(c);
            }
        }
        part.clearHistory();
        RebuildReport r = part.rebuild();
        if (report) *report = std::move(r);
        return R(std::move(part));
    } catch (const std::domain_error& e) {
        return R::failure(ErrorCode::Unsupported, e.what());
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::ParseError, std::string("malformed document: ") + e.what());
    }
}

}  // namespace bendcore::modeling
