// Helpers of the drawing file format shared by the serialization_*.cpp files. Not part of the public API.
#pragma once


#include <bendcore/drawing_v2/drawing_document.hpp>
#include <bendcore/drawing_v2/export.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <sstream>


namespace bendcore::drawing_v2::document {

using nlohmann::json;
using namespace views;

namespace ser {

// Format version that introduced manual centre lines, the area hatching and ViewDef::centerSuppressed. The merge takes the next
// free number: only this constant (and kFormatVersion) change.
inline constexpr int kFmtManualCenters = 8;
// Format version of the sections of level 2 (docs/drawing/SECTIONS_LEVEL2.md): one number for the whole stage, defined with the
// document (DrawingDocument::kFmtSectionsStage); a merge takes the maximum of the free numbers.
inline constexpr int kFmtSectionsStage = DrawingDocument::kFmtSectionsStage;
// Format version of the free geometry of the sheet (W2-2, DrawingDocument::kFmtSheetShapes).
inline constexpr int kFmtSheetShapes = DrawingDocument::kFmtSheetShapes;
// Format version of the broken and cropped views (W2-3, DrawingDocument::kFmtBrokenViews).
inline constexpr int kFmtBrokenViews = DrawingDocument::kFmtBrokenViews;
// Format version of the free tables (W2-6, DrawingDocument::kFmtFreeTables).
inline constexpr int kFmtFreeTables = DrawingDocument::kFmtFreeTables;


struct ParseFailure {
    std::string message;
};

[[noreturn]] inline void fail(const std::string& m) { throw ParseFailure{m}; }

template <typename E>
inline std::string enumName(E v, const std::vector<std::pair<E, const char*>>& table) {
    for (const auto& [e, n] : table)
        if (e == v) return n;
    return table.front().second;
}
template <typename E>
inline E enumValue(const json& j, const std::vector<std::pair<E, const char*>>& table, const char* what) {
    if (!j.is_string()) fail(std::string("'") + what + "' must be a string");
    const std::string s = j.get<std::string>();
    for (const auto& [e, n] : table)
        if (s == n) return e;
    fail(std::string("unknown ") + what + " '" + s + "'");
}

inline const std::vector<std::pair<ModelKind, const char*>> kModelKinds = {{ModelKind::Part, "part"}, {ModelKind::Assembly, "assembly"}};
inline const std::vector<std::pair<GostFormat, const char*>> kFormats = {
    {GostFormat::A0, "A0"}, {GostFormat::A1, "A1"}, {GostFormat::A2, "A2"}, {GostFormat::A3, "A3"}, {GostFormat::A4, "A4"}};
inline const std::vector<std::pair<Orientation, const char*>> kOrient = {{Orientation::Portrait, "portrait"},
                                                                  {Orientation::Landscape, "landscape"}};
inline const std::vector<std::pair<ViewKind, const char*>> kViewKinds = {{ViewKind::Base, "base"},
                                                                  {ViewKind::Projected, "projected"},
                                                                  {ViewKind::Axonometric, "axonometric"},
                                                                  {ViewKind::Section, "section"},
                                                                  {ViewKind::Detail, "detail"},
                                                                  {ViewKind::Auxiliary, "auxiliary"},
                                                                  {ViewKind::Flat, "flat"}};
inline const std::vector<std::pair<annotations::HoleMarking, const char*>> kHoleMarkings = {{annotations::HoleMarking::PerHole, "perHole"},
                                                                                    {annotations::HoleMarking::ByType, "byType"}};
inline const std::vector<std::pair<SheetStyle, const char*>> kSheetStyles = {{SheetStyle::Eskd, "eskd"},
                                                                     {SheetStyle::Iso7200, "iso7200"}};
inline const std::vector<std::pair<SheetSide, const char*>> kSides = {
    {SheetSide::Above, "above"}, {SheetSide::Below, "below"}, {SheetSide::LeftOf, "leftOf"}, {SheetSide::RightOf, "rightOf"}};
inline const std::vector<std::pair<Axonometry, const char*>> kAxo = {{Axonometry::Isometric, "isometric"},
                                                              {Axonometry::Dimetric, "dimetric"}};
inline const std::vector<std::pair<SectionKind, const char*>> kSecKinds = {{SectionKind::Cut, "cut"}, {SectionKind::Slice, "slice"}};
inline const std::vector<std::pair<HlrMethod, const char*>> kHlr = {{HlrMethod::Exact, "exact"}, {HlrMethod::Polygonal, "polygonal"}};
inline const std::vector<std::pair<ProjectionMethod, const char*>> kProj = {{ProjectionMethod::FirstAngle, "firstAngle"},
                                                                     {ProjectionMethod::ThirdAngle, "thirdAngle"}};
inline const std::vector<std::pair<annotations::DimensionType, const char*>> kDimTypes = {
    {annotations::DimensionType::Horizontal, "horizontal"}, {annotations::DimensionType::Vertical, "vertical"},
    {annotations::DimensionType::Aligned, "aligned"},       {annotations::DimensionType::Radius, "radius"},
    {annotations::DimensionType::Diameter, "diameter"},     {annotations::DimensionType::Angle, "angle"},
    // Format v5 (dimension level 2).
    {annotations::DimensionType::Chamfer, "chamfer"},       {annotations::DimensionType::ArcLength, "arcLength"},
    {annotations::DimensionType::CircleDistance, "circleDistance"}, {annotations::DimensionType::Ordinate, "ordinate"},
    {annotations::DimensionType::Taper, "taper"},           {annotations::DimensionType::Slope, "slope"}};
inline const std::vector<std::pair<annotations::CircleDistanceMode, const char*>> kCircleModes = {
    {annotations::CircleDistanceMode::Centers, "centers"}, {annotations::CircleDistanceMode::Nearest, "nearest"},
    {annotations::CircleDistanceMode::Farthest, "farthest"}};
inline const std::vector<std::pair<annotations::ArrowPlacement, const char*>> kArrowPlacements = {
    {annotations::ArrowPlacement::Auto, "auto"}, {annotations::ArrowPlacement::Inside, "inside"},
    {annotations::ArrowPlacement::Outside, "outside"}};
inline const std::vector<std::pair<annotations::TextPlacement, const char*>> kTextPlacements = {
    {annotations::TextPlacement::Auto, "auto"}, {annotations::TextPlacement::Between, "between"},
    {annotations::TextPlacement::Extension, "extension"}, {annotations::TextPlacement::Shelf, "shelf"}};
inline const std::vector<std::pair<annotations::DimensionNotation, const char*>> kNotations = {
    {annotations::DimensionNotation::None, "none"}, {annotations::DimensionNotation::Sphere, "sphere"},
    {annotations::DimensionNotation::Square, "square"}, {annotations::DimensionNotation::Thickness, "thickness"},
    {annotations::DimensionNotation::Depth, "depth"}};
inline const std::vector<std::pair<annotations::AnchorKind, const char*>> kAnchorKinds = {
    {annotations::AnchorKind::Start, "start"}, {annotations::AnchorKind::End, "end"},
    {annotations::AnchorKind::Center, "center"}, {annotations::AnchorKind::Point, "point"},
    {annotations::AnchorKind::Section, "section"}};
inline const std::vector<std::pair<annotations::ToleranceDisplay, const char*>> kTolDisp = {
    {annotations::ToleranceDisplay::ClassOnly, "classOnly"},
    {annotations::ToleranceDisplay::Deviations, "deviations"},
    {annotations::ToleranceDisplay::ClassAndDeviations, "classAndDeviations"}};
inline const std::vector<std::pair<annotations::RoughnessMethod, const char*>> kRoughMethods = {
    {annotations::RoughnessMethod::Unspecified, "unspecified"},
    {annotations::RoughnessMethod::MaterialRemoval, "materialRemoval"},
    {annotations::RoughnessMethod::NoMaterialRemoval, "noMaterialRemoval"}};
inline const std::vector<std::pair<modeling::ElementKind, const char*>> kElemKinds = {
    {modeling::ElementKind::Face, "face"}, {modeling::ElementKind::Edge, "edge"}, {modeling::ElementKind::Vertex, "vertex"}};
inline const std::vector<std::pair<annotations::SpecSection, const char*>> kSpecSections = {
    {annotations::SpecSection::Documentation, "documentation"}, {annotations::SpecSection::Complexes, "complexes"},
    {annotations::SpecSection::AssemblyUnits, "assemblyUnits"}, {annotations::SpecSection::Parts, "parts"},
    {annotations::SpecSection::StandardProducts, "standardProducts"}, {annotations::SpecSection::OtherProducts, "otherProducts"},
    {annotations::SpecSection::Materials, "materials"},         {annotations::SpecSection::Kits, "kits"}};

inline const json& field(const json& j, const char* name) {
    if (!j.is_object() || !j.contains(name)) fail(std::string("missing field '") + name + "'");
    return j.at(name);
}
inline std::string str(const json& j, const char* name, const std::string& def = {}) {
    if (!j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_string()) fail(std::string("'") + name + "' must be a string");
    return j.at(name).get<std::string>();
}
inline double num(const json& j, const char* name, double def) {
    if (!j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_number()) fail(std::string("'") + name + "' must be a number");
    return j.at(name).get<double>();
}
// Целое значение в [lo, hi]. Вещественное принимается, только если оно целое и в диапазоне:
// приведение double вне диапазона к int (1e308 → int) — неопределённое поведение.
inline long long integerOf(const json& v, const char* name, long long lo, long long hi) {
    if (v.is_number_unsigned()) {
        const auto x = v.get<std::uint64_t>();
        if (x <= static_cast<std::uint64_t>(hi)) {
            if (static_cast<long long>(x) >= lo) return static_cast<long long>(x);
        }
    } else if (v.is_number_integer()) {
        const auto x = v.get<std::int64_t>();
        if (x >= lo && x <= hi) return x;
    } else if (v.is_number_float()) {
        const double x = v.get<double>();
        if (std::isfinite(x) && x == std::floor(x) && x >= double(lo) && x <= double(hi)) return static_cast<long long>(x);
    }
    fail(std::string("'") + name + "' must be an integer in [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
}
inline int integer(const json& j, const char* name, int def) {
    if (!j.contains(name) || j.at(name).is_null()) return def;
    return int(integerOf(j.at(name), name, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
}
inline bool flag(const json& j, const char* name, bool def) {
    if (!j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_boolean()) fail(std::string("'") + name + "' must be a boolean");
    return j.at(name).get<bool>();
}
inline TextFont textFontFrom(const json& j) {
    if (!j.is_string()) fail("'textFont' must be a string");
    auto f = textFontFromString(j.get<std::string>());
    if (!f) fail("unknown text font '" + j.get<std::string>() + "' (gost2304, truetype)");
    return *f;
}

inline json vec(const Vec3& v) { return json::array({v.x, v.y, v.z}); }
inline Vec3 vecFrom(const json& j) {
    if (!j.is_array() || j.size() != 3) fail("a vector must be an array of 3 numbers");
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}
inline json pt(const Point2& p) { return json::array({p.x, p.y}); }
inline Point2 ptFrom(const json& j) {
    if (!j.is_array() || j.size() != 2) fail("a point must be an array of 2 numbers");
    return {j[0].get<double>(), j[1].get<double>()};
}
inline json point3(const kernel::Point3& p) { return json::array({p[0], p[1], p[2]}); }
inline kernel::Point3 point3From(const json& j) {
    if (!j.is_array() || j.size() != 3) fail("a point must be an array of 3 numbers");
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}

inline json scaleJson(const std::optional<ScaleRatio>& s) {
    if (!s) return nullptr;
    return json::array({s->num, s->den});
}
inline std::optional<ScaleRatio> scaleFrom(const json& j) {
    if (j.is_null()) return std::nullopt;
    if (!j.is_array() || j.size() != 2) fail("a scale must be [num, den]");
    ScaleRatio s{int(integerOf(j[0], "scale", 1, 1000000)), int(integerOf(j[1], "scale", 1, 1000000))};
    for (const ScaleRatio& g : gostScales())
        if ((long long)g.num * s.den == (long long)s.num * g.den) return g;
    fail("scale " + std::to_string(s.num) + ":" + std::to_string(s.den) + " is not in the GOST 2.302 series");
}

inline json refJson(const modeling::TopoReference& r) {
    json j{{"name", r.name}, {"kind", enumName(r.kind, kElemKinds)}};
    if (r.signature.valid) {
        const auto& s = r.signature;
        j["signature"] = {{"geometry", s.geometry},           {"center", point3(s.center)}, {"hasDirection", s.hasDirection},
                          {"direction", point3(s.direction)}, {"radius", s.radius},         {"size", s.size}};
    } else {
        j["signature"] = nullptr;
    }
    return j;
}
inline modeling::TopoReference refFrom(const json& j) {
    modeling::TopoReference r;
    r.name = str(j, "name");
    r.kind = enumValue(field(j, "kind"), kElemKinds, "element kind");
    if (j.contains("signature") && !j.at("signature").is_null()) {
        const json& s = j.at("signature");
        r.signature.valid = true;
        r.signature.kind = r.kind;
        r.signature.geometry = str(s, "geometry");
        r.signature.center = point3From(field(s, "center"));
        r.signature.hasDirection = flag(s, "hasDirection", false);
        r.signature.direction = point3From(field(s, "direction"));
        r.signature.radius = num(s, "radius", 0);
        r.signature.size = num(s, "size", 0);
    }
    if (r.name.empty() && !r.signature.valid) fail("a reference needs a name or a signature");
    return r;
}

inline annotations::RefKind refKind(modeling::ElementKind k) {
    switch (k) {
        case modeling::ElementKind::Face: return annotations::RefKind::Face;
        case modeling::ElementKind::Edge: return annotations::RefKind::Edge;
        case modeling::ElementKind::Vertex: return annotations::RefKind::Vertex;
    }
    return annotations::RefKind::Edge;
}

inline json anchorsJson(const std::vector<annotations::Anchor>& as) {
    json a = json::array();
    for (const auto& x : as) {
        json o = {{"anchor", enumName(x.kind, kAnchorKinds)}, {"ref", refJson(x.ref.persistent)}};
        if (x.kind == annotations::AnchorKind::Section) o["at"] = pt(x.at);  // точка контура сечения, мм вида
        a.push_back(std::move(o));
    }
    return a;
}
inline std::vector<annotations::Anchor> anchorsFrom(const json& j, int version) {
    std::vector<annotations::Anchor> out;
    if (!j.is_array()) fail("anchors must be an array");
    for (const json& x : j) {
        annotations::Anchor a;
        a.kind = enumValue(field(x, "anchor"), kAnchorKinds, "anchor kind");
        if (version == 1) {
            // v1: ссылка — только имя элемента и вид («edge»/«face»/«vertex»).
            a.ref.persistent.name = str(x, "ref");
            a.ref.persistent.kind = enumValue(field(x, "refKind"), kElemKinds, "element kind");
            if (a.ref.persistent.name.empty()) fail("v1 reference without a name");
        } else {
            a.ref.persistent = refFrom(field(x, "ref"));
        }
        a.ref.kind = refKind(a.ref.persistent.kind);
        if (a.kind == annotations::AnchorKind::Section) a.at = ptFrom(field(x, "at"));
        out.push_back(std::move(a));
    }
    return out;
}

inline json signatureRow(const SignatureRow& r) { return {{"surname", r.surname}, {"date", r.date}}; }
inline SignatureRow signatureRowFrom(const json& j, const char* name) {
    SignatureRow r;
    if (!j.contains(name)) return r;
    r.surname = str(j.at(name), "surname");
    r.date = str(j.at(name), "date");
    return r;
}
inline json titleJson(const TitleFields& t) {
    return {{"designation", t.designation}, {"name", t.name},           {"material", t.material},
            {"mass", t.mass},               {"litera", t.litera},       {"organization", t.organization},
            {"developer", signatureRow(t.developer)}, {"checker", signatureRow(t.checker)},
            {"techControl", signatureRow(t.techControl)}, {"normControl", signatureRow(t.normControl)},
            {"approver", signatureRow(t.approver)}};
}
// Поля ISO 7200 — необязательные (пишутся, если заданы; версия формата не меняется).
inline void isoTitleJson(json& j, const TitleFields& t) {
    for (const auto& [k, v] : {std::pair<const char*, const std::string*>{"documentType", &t.documentType},
                               {"documentStatus", &t.documentStatus}, {"revision", &t.revision},
                               {"issueDate", &t.issueDate}, {"language", &t.language}, {"department", &t.department}})
        if (!v->empty()) j[k] = *v;
}
inline TitleFields titleFrom(const json& j) {
    TitleFields t;
    if (j.is_null()) return t;
    t.designation = str(j, "designation");
    t.name = str(j, "name");
    t.material = str(j, "material");
    t.mass = str(j, "mass");
    t.litera = str(j, "litera");
    t.organization = str(j, "organization");
    t.developer = signatureRowFrom(j, "developer");
    t.checker = signatureRowFrom(j, "checker");
    t.techControl = signatureRowFrom(j, "techControl");
    t.normControl = signatureRowFrom(j, "normControl");
    t.approver = signatureRowFrom(j, "approver");
    t.documentType = str(j, "documentType");
    t.documentStatus = str(j, "documentStatus");
    t.revision = str(j, "revision");
    t.issueDate = str(j, "issueDate");
    t.language = str(j, "language");
    t.department = str(j, "department");
    return t;
}

inline const std::vector<std::pair<annotations::GeometricCharacteristic, const char*>> kGeomChars = {
    {annotations::GeometricCharacteristic::Straightness, "straightness"},
    {annotations::GeometricCharacteristic::Flatness, "flatness"},
    {annotations::GeometricCharacteristic::Roundness, "roundness"},
    {annotations::GeometricCharacteristic::Cylindricity, "cylindricity"},
    {annotations::GeometricCharacteristic::LineProfile, "lineProfile"},
    {annotations::GeometricCharacteristic::SurfaceProfile, "surfaceProfile"},
    {annotations::GeometricCharacteristic::Parallelism, "parallelism"},
    {annotations::GeometricCharacteristic::Perpendicularity, "perpendicularity"},
    {annotations::GeometricCharacteristic::Angularity, "angularity"},
    {annotations::GeometricCharacteristic::Position, "position"},
    {annotations::GeometricCharacteristic::Coaxiality, "coaxiality"},
    {annotations::GeometricCharacteristic::Symmetry, "symmetry"},
    {annotations::GeometricCharacteristic::CircularRunout, "circularRunout"},
    {annotations::GeometricCharacteristic::TotalRunout, "totalRunout"}};

inline json roughJson(const annotations::RoughnessSpec& r) {
    return {{"method", enumName(r.method, kRoughMethods)}, {"parameter", r.parameter}, {"value", r.value},
            {"process", r.process}, {"heightFactor", r.heightFactor}};
}
inline annotations::RoughnessSpec roughFrom(const json& j) {
    annotations::RoughnessSpec r;
    r.method = enumValue(field(j, "method"), kRoughMethods, "roughness method");
    r.parameter = str(j, "parameter", "Ra");
    r.value = str(j, "value");
    r.process = str(j, "process");
    r.heightFactor = num(j, "heightFactor", 2.5);
    return r;
}

// Подложка DXF (underlay.hpp): примитивы в мм DXF, тип — "t".
inline const std::vector<std::pair<LineType, const char*>> kUnderlayLineTypes = {
    {LineType::SolidThin, "solidThin"}, {LineType::Dashed, "dashed"}, {LineType::DashDotThin, "dashDot"},
    {LineType::DashDotDot, "dashDotDot"}};
inline const std::vector<std::pair<HAlign, const char*>> kHAligns = {{HAlign::Left, "left"}, {HAlign::Center, "center"}, {HAlign::Right, "right"}};
inline const std::vector<std::pair<VAlign, const char*>> kVAligns = {{VAlign::Baseline, "baseline"}, {VAlign::Middle, "middle"}, {VAlign::Top, "top"}};

inline json underlayJson(const UnderlayItem& u) {
    json es = json::array();
    for (const Entity& e : u.entities) {
        json o;
        std::visit(
            [&](const auto& g) {
                using T = std::decay_t<decltype(g)>;
                if constexpr (std::is_same_v<T, LineSeg>) {
                    o = {{"t", "line"}, {"a", pt(g.a)}, {"b", pt(g.b)}};
                } else if constexpr (std::is_same_v<T, Arc>) {
                    o = {{"t", "arc"}, {"c", pt(g.center)}, {"r", g.radius}, {"start", g.startDeg}, {"end", g.endDeg}};
                } else if constexpr (std::is_same_v<T, Circle>) {
                    o = {{"t", "circle"}, {"c", pt(g.center)}, {"r", g.radius}};
                } else if constexpr (std::is_same_v<T, Polyline>) {
                    json ps = json::array();
                    for (const Point2& p : g.points) ps.push_back(pt(p));
                    o = {{"t", "polyline"}, {"points", std::move(ps)}, {"closed", g.closed}};
                } else if constexpr (std::is_same_v<T, Text>) {
                    o = {{"t", "text"}, {"at", pt(g.position)}, {"text", g.utf8}, {"h", g.height}, {"rot", g.rotationDeg},
                         {"slanted", g.slanted}, {"width", g.widthFactor}, {"hAlign", enumName(g.hAlign, kHAligns)},
                         {"vAlign", enumName(g.vAlign, kVAligns)}};
                } else {
                    fail("underlay '" + u.id + "': unsupported entity");
                }
            },
            e.geometry);
        o["layer"] = e.layer;
        if (e.lineType != LineType::SolidThin) o["lt"] = enumName(e.lineType, kUnderlayLineTypes);
        es.push_back(std::move(o));
    }
    return {{"id", u.id}, {"source", u.source}, {"position", pt(u.position)}, {"scale", u.scale}, {"entities", std::move(es)}};
}

inline UnderlayItem underlayFrom(const json& j) {
    UnderlayItem u;
    u.id = str(j, "id");
    u.source = str(j, "source");
    if (j.contains("position")) u.position = ptFrom(j.at("position"));
    u.scale = num(j, "scale", 1.0);
    const json& es = field(j, "entities");
    if (!es.is_array()) fail("underlay '" + u.id + "': 'entities' must be an array");
    for (const json& o : es) {
        Entity e;
        e.layer = str(o, "layer", "0");
        e.lineType = o.contains("lt") ? enumValue(o.at("lt"), kUnderlayLineTypes, "underlay line type") : LineType::SolidThin;
        const std::string t = str(o, "t");
        if (t == "line") {
            e.geometry = LineSeg{ptFrom(field(o, "a")), ptFrom(field(o, "b"))};
        } else if (t == "arc") {
            e.geometry = Arc{ptFrom(field(o, "c")), num(o, "r", 0.0), num(o, "start", 0.0), num(o, "end", 0.0)};
        } else if (t == "circle") {
            e.geometry = Circle{ptFrom(field(o, "c")), num(o, "r", 0.0)};
        } else if (t == "polyline") {
            Polyline g;
            for (const json& p : field(o, "points")) g.points.push_back(ptFrom(p));
            g.closed = flag(o, "closed", false);
            e.geometry = std::move(g);
        } else if (t == "text") {
            Text g;
            g.position = ptFrom(field(o, "at"));
            g.utf8 = str(o, "text");
            g.height = num(o, "h", 3.5);
            if (!(g.height > 0)) fail("underlay '" + u.id + "': text height must be positive");
            g.rotationDeg = num(o, "rot", 0.0);
            g.slanted = flag(o, "slanted", false);
            g.widthFactor = num(o, "width", 1.0);
            if (o.contains("hAlign")) g.hAlign = enumValue(o.at("hAlign"), kHAligns, "hAlign");
            if (o.contains("vAlign")) g.vAlign = enumValue(o.at("vAlign"), kVAligns, "vAlign");
            e.geometry = std::move(g);
        } else {
            fail("underlay '" + u.id + "': unknown entity type '" + t + "'");
        }
        u.entities.push_back(std::move(e));
    }
    return u;
}

inline json linkJson(const ModelLink& m) {
    json p{{"designation", m.properties.designation}, {"name", m.properties.name}, {"material", m.properties.material},
           {"density", m.properties.density ? json(*m.properties.density) : json(nullptr)}};
    if (!m.properties.developer.empty()) p["developer"] = m.properties.developer;
    if (!m.properties.organization.empty()) p["organization"] = m.properties.organization;
    return {{"kind", enumName(m.kind, kModelKinds)}, {"path", m.path}, {"resultHash", m.resultHash},
            {"revision", m.revision}, {"properties", p}};
}
inline ModelLink linkFrom(const json& j) {
    ModelLink m;
    m.kind = enumValue(field(j, "kind"), kModelKinds, "model kind");
    m.path = str(j, "path");
    m.resultHash = str(j, "resultHash");
    m.revision = j.contains("revision") && !j.at("revision").is_null()
                     ? std::uint32_t(integerOf(j.at("revision"), "revision", 0, std::numeric_limits<std::uint32_t>::max()))
                     : 0u;
    if (j.contains("properties") && !j.at("properties").is_null()) {
        const json& p = j.at("properties");
        m.properties.designation = str(p, "designation");
        m.properties.name = str(p, "name");
        m.properties.material = str(p, "material");
        if (p.contains("density") && !p.at("density").is_null()) m.properties.density = p.at("density").get<double>();
        m.properties.developer = str(p, "developer");
        m.properties.organization = str(p, "organization");
    }
    return m;
}

// v1: формат листа строкой «A3L» / «A4P» / «A4x3P» (основной формат, кратность, ориентация).
inline SheetFormat formatFromV1(const std::string& s) {
    SheetFormat f;
    if (s.size() < 3 || s[0] != 'A') fail("v1 sheet format '" + s + "' must look like A3L or A4x3P");
    const char o = s.back();
    if (o != 'L' && o != 'P') fail("v1 sheet format '" + s + "': orientation must be L or P");
    f.orientation = o == 'L' ? Orientation::Landscape : Orientation::Portrait;
    const std::string body = s.substr(0, s.size() - 1);
    const auto x = body.find('x');
    f.base = enumValue(json(body.substr(0, x)), kFormats, "sheet format");
    f.multiplier = x == std::string::npos ? 1 : std::stoi(body.substr(x + 1));
    return f;
}

inline json specItemJson(const annotations::SpecItem& it) {
    return {{"format", it.format}, {"designation", it.designation}, {"name", it.name}, {"note", it.note}};
}

// Sections of the file that are written by serialization_views.cpp and serialization_items.cpp.
json viewToJson(const ViewDef& v);
ViewDef viewFromJson(const json& jv, int version);
void itemsToJson(const SheetDef& s, json& js);
void itemsFromJson(const json& js, SheetDef& s, int version);

}  // namespace ser

}  // namespace bendcore::drawing_v2::document
