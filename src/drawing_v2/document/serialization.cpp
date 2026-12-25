// Формат файла документа чертежа ("bendcore-drawing", версия 2, миграция с версии 1) и
// документа спецификации ("bendcore-specification", версия 1). docs/drawing/DRAWING_DOCUMENT.md,
// раздел «Формат файла».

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

namespace {

struct ParseFailure {
    std::string message;
};

[[noreturn]] void fail(const std::string& m) { throw ParseFailure{m}; }

template <typename E>
std::string enumName(E v, const std::vector<std::pair<E, const char*>>& table) {
    for (const auto& [e, n] : table)
        if (e == v) return n;
    return table.front().second;
}
template <typename E>
E enumValue(const json& j, const std::vector<std::pair<E, const char*>>& table, const char* what) {
    if (!j.is_string()) fail(std::string("'") + what + "' must be a string");
    const std::string s = j.get<std::string>();
    for (const auto& [e, n] : table)
        if (s == n) return e;
    fail(std::string("unknown ") + what + " '" + s + "'");
}

const std::vector<std::pair<ModelKind, const char*>> kModelKinds = {{ModelKind::Part, "part"}, {ModelKind::Assembly, "assembly"}};
const std::vector<std::pair<GostFormat, const char*>> kFormats = {
    {GostFormat::A0, "A0"}, {GostFormat::A1, "A1"}, {GostFormat::A2, "A2"}, {GostFormat::A3, "A3"}, {GostFormat::A4, "A4"}};
const std::vector<std::pair<Orientation, const char*>> kOrient = {{Orientation::Portrait, "portrait"},
                                                                  {Orientation::Landscape, "landscape"}};
const std::vector<std::pair<ViewKind, const char*>> kViewKinds = {{ViewKind::Base, "base"},
                                                                  {ViewKind::Projected, "projected"},
                                                                  {ViewKind::Axonometric, "axonometric"},
                                                                  {ViewKind::Section, "section"},
                                                                  {ViewKind::Detail, "detail"},
                                                                  {ViewKind::Auxiliary, "auxiliary"},
                                                                  {ViewKind::Flat, "flat"}};
const std::vector<std::pair<annotations::HoleMarking, const char*>> kHoleMarkings = {{annotations::HoleMarking::PerHole, "perHole"},
                                                                                    {annotations::HoleMarking::ByType, "byType"}};
const std::vector<std::pair<SheetStyle, const char*>> kSheetStyles = {{SheetStyle::Eskd, "eskd"},
                                                                     {SheetStyle::Iso7200, "iso7200"}};
const std::vector<std::pair<SheetSide, const char*>> kSides = {
    {SheetSide::Above, "above"}, {SheetSide::Below, "below"}, {SheetSide::LeftOf, "leftOf"}, {SheetSide::RightOf, "rightOf"}};
const std::vector<std::pair<Axonometry, const char*>> kAxo = {{Axonometry::Isometric, "isometric"},
                                                              {Axonometry::Dimetric, "dimetric"}};
const std::vector<std::pair<SectionKind, const char*>> kSecKinds = {{SectionKind::Cut, "cut"}, {SectionKind::Slice, "slice"}};
const std::vector<std::pair<HlrMethod, const char*>> kHlr = {{HlrMethod::Exact, "exact"}, {HlrMethod::Polygonal, "polygonal"}};
const std::vector<std::pair<ProjectionMethod, const char*>> kProj = {{ProjectionMethod::FirstAngle, "firstAngle"},
                                                                     {ProjectionMethod::ThirdAngle, "thirdAngle"}};
const std::vector<std::pair<annotations::DimensionType, const char*>> kDimTypes = {
    {annotations::DimensionType::Horizontal, "horizontal"}, {annotations::DimensionType::Vertical, "vertical"},
    {annotations::DimensionType::Aligned, "aligned"},       {annotations::DimensionType::Radius, "radius"},
    {annotations::DimensionType::Diameter, "diameter"},     {annotations::DimensionType::Angle, "angle"}};
const std::vector<std::pair<annotations::AnchorKind, const char*>> kAnchorKinds = {
    {annotations::AnchorKind::Start, "start"}, {annotations::AnchorKind::End, "end"},
    {annotations::AnchorKind::Center, "center"}, {annotations::AnchorKind::Point, "point"},
    {annotations::AnchorKind::Section, "section"}};
const std::vector<std::pair<annotations::ToleranceDisplay, const char*>> kTolDisp = {
    {annotations::ToleranceDisplay::ClassOnly, "classOnly"},
    {annotations::ToleranceDisplay::Deviations, "deviations"},
    {annotations::ToleranceDisplay::ClassAndDeviations, "classAndDeviations"}};
const std::vector<std::pair<annotations::RoughnessMethod, const char*>> kRoughMethods = {
    {annotations::RoughnessMethod::Unspecified, "unspecified"},
    {annotations::RoughnessMethod::MaterialRemoval, "materialRemoval"},
    {annotations::RoughnessMethod::NoMaterialRemoval, "noMaterialRemoval"}};
const std::vector<std::pair<modeling::ElementKind, const char*>> kElemKinds = {
    {modeling::ElementKind::Face, "face"}, {modeling::ElementKind::Edge, "edge"}, {modeling::ElementKind::Vertex, "vertex"}};
const std::vector<std::pair<annotations::SpecSection, const char*>> kSpecSections = {
    {annotations::SpecSection::Documentation, "documentation"}, {annotations::SpecSection::Complexes, "complexes"},
    {annotations::SpecSection::AssemblyUnits, "assemblyUnits"}, {annotations::SpecSection::Parts, "parts"},
    {annotations::SpecSection::StandardProducts, "standardProducts"}, {annotations::SpecSection::OtherProducts, "otherProducts"},
    {annotations::SpecSection::Materials, "materials"},         {annotations::SpecSection::Kits, "kits"}};

const json& field(const json& j, const char* name) {
    if (!j.is_object() || !j.contains(name)) fail(std::string("missing field '") + name + "'");
    return j.at(name);
}
std::string str(const json& j, const char* name, const std::string& def = {}) {
    if (!j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_string()) fail(std::string("'") + name + "' must be a string");
    return j.at(name).get<std::string>();
}
double num(const json& j, const char* name, double def) {
    if (!j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_number()) fail(std::string("'") + name + "' must be a number");
    return j.at(name).get<double>();
}
// Целое значение в [lo, hi]. Вещественное принимается, только если оно целое и в диапазоне:
// приведение double вне диапазона к int (1e308 → int) — неопределённое поведение.
long long integerOf(const json& v, const char* name, long long lo, long long hi) {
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
int integer(const json& j, const char* name, int def) {
    if (!j.contains(name) || j.at(name).is_null()) return def;
    return int(integerOf(j.at(name), name, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
}
bool flag(const json& j, const char* name, bool def) {
    if (!j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_boolean()) fail(std::string("'") + name + "' must be a boolean");
    return j.at(name).get<bool>();
}
TextFont textFontFrom(const json& j) {
    if (!j.is_string()) fail("'textFont' must be a string");
    auto f = textFontFromString(j.get<std::string>());
    if (!f) fail("unknown text font '" + j.get<std::string>() + "' (gost2304, truetype)");
    return *f;
}

json vec(const Vec3& v) { return json::array({v.x, v.y, v.z}); }
Vec3 vecFrom(const json& j) {
    if (!j.is_array() || j.size() != 3) fail("a vector must be an array of 3 numbers");
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}
json pt(const Point2& p) { return json::array({p.x, p.y}); }
Point2 ptFrom(const json& j) {
    if (!j.is_array() || j.size() != 2) fail("a point must be an array of 2 numbers");
    return {j[0].get<double>(), j[1].get<double>()};
}
json point3(const kernel::Point3& p) { return json::array({p[0], p[1], p[2]}); }
kernel::Point3 point3From(const json& j) {
    if (!j.is_array() || j.size() != 3) fail("a point must be an array of 3 numbers");
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}

json scaleJson(const std::optional<ScaleRatio>& s) {
    if (!s) return nullptr;
    return json::array({s->num, s->den});
}
std::optional<ScaleRatio> scaleFrom(const json& j) {
    if (j.is_null()) return std::nullopt;
    if (!j.is_array() || j.size() != 2) fail("a scale must be [num, den]");
    ScaleRatio s{int(integerOf(j[0], "scale", 1, 1000000)), int(integerOf(j[1], "scale", 1, 1000000))};
    for (const ScaleRatio& g : gostScales())
        if ((long long)g.num * s.den == (long long)s.num * g.den) return g;
    fail("scale " + std::to_string(s.num) + ":" + std::to_string(s.den) + " is not in the GOST 2.302 series");
}

json refJson(const modeling::TopoReference& r) {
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
modeling::TopoReference refFrom(const json& j) {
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

annotations::RefKind refKind(modeling::ElementKind k) {
    switch (k) {
        case modeling::ElementKind::Face: return annotations::RefKind::Face;
        case modeling::ElementKind::Edge: return annotations::RefKind::Edge;
        case modeling::ElementKind::Vertex: return annotations::RefKind::Vertex;
    }
    return annotations::RefKind::Edge;
}

json anchorsJson(const std::vector<annotations::Anchor>& as) {
    json a = json::array();
    for (const auto& x : as) {
        json o = {{"anchor", enumName(x.kind, kAnchorKinds)}, {"ref", refJson(x.ref.persistent)}};
        if (x.kind == annotations::AnchorKind::Section) o["at"] = pt(x.at);  // точка контура сечения, мм вида
        a.push_back(std::move(o));
    }
    return a;
}
std::vector<annotations::Anchor> anchorsFrom(const json& j, int version) {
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

json signatureRow(const SignatureRow& r) { return {{"surname", r.surname}, {"date", r.date}}; }
SignatureRow signatureRowFrom(const json& j, const char* name) {
    SignatureRow r;
    if (!j.contains(name)) return r;
    r.surname = str(j.at(name), "surname");
    r.date = str(j.at(name), "date");
    return r;
}
json titleJson(const TitleFields& t) {
    return {{"designation", t.designation}, {"name", t.name},           {"material", t.material},
            {"mass", t.mass},               {"litera", t.litera},       {"organization", t.organization},
            {"developer", signatureRow(t.developer)}, {"checker", signatureRow(t.checker)},
            {"techControl", signatureRow(t.techControl)}, {"normControl", signatureRow(t.normControl)},
            {"approver", signatureRow(t.approver)}};
}
// Поля ISO 7200 — необязательные (пишутся, если заданы; версия формата не меняется).
void isoTitleJson(json& j, const TitleFields& t) {
    for (const auto& [k, v] : {std::pair<const char*, const std::string*>{"documentType", &t.documentType},
                               {"documentStatus", &t.documentStatus}, {"revision", &t.revision},
                               {"issueDate", &t.issueDate}, {"language", &t.language}, {"department", &t.department}})
        if (!v->empty()) j[k] = *v;
}
TitleFields titleFrom(const json& j) {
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

const std::vector<std::pair<annotations::GeometricCharacteristic, const char*>> kGeomChars = {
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

json roughJson(const annotations::RoughnessSpec& r) {
    return {{"method", enumName(r.method, kRoughMethods)}, {"parameter", r.parameter}, {"value", r.value},
            {"process", r.process}, {"heightFactor", r.heightFactor}};
}
annotations::RoughnessSpec roughFrom(const json& j) {
    annotations::RoughnessSpec r;
    r.method = enumValue(field(j, "method"), kRoughMethods, "roughness method");
    r.parameter = str(j, "parameter", "Ra");
    r.value = str(j, "value");
    r.process = str(j, "process");
    r.heightFactor = num(j, "heightFactor", 2.5);
    return r;
}

// Подложка DXF (underlay.hpp): примитивы в мм DXF, тип — "t".
const std::vector<std::pair<LineType, const char*>> kUnderlayLineTypes = {
    {LineType::SolidThin, "solidThin"}, {LineType::Dashed, "dashed"}, {LineType::DashDotThin, "dashDot"},
    {LineType::DashDotDot, "dashDotDot"}};
const std::vector<std::pair<HAlign, const char*>> kHAligns = {{HAlign::Left, "left"}, {HAlign::Center, "center"}, {HAlign::Right, "right"}};
const std::vector<std::pair<VAlign, const char*>> kVAligns = {{VAlign::Baseline, "baseline"}, {VAlign::Middle, "middle"}, {VAlign::Top, "top"}};

json underlayJson(const UnderlayItem& u) {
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

UnderlayItem underlayFrom(const json& j) {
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

json linkJson(const ModelLink& m) {
    json p{{"designation", m.properties.designation}, {"name", m.properties.name}, {"material", m.properties.material},
           {"density", m.properties.density ? json(*m.properties.density) : json(nullptr)}};
    if (!m.properties.developer.empty()) p["developer"] = m.properties.developer;
    if (!m.properties.organization.empty()) p["organization"] = m.properties.organization;
    return {{"kind", enumName(m.kind, kModelKinds)}, {"path", m.path}, {"resultHash", m.resultHash},
            {"revision", m.revision}, {"properties", p}};
}
ModelLink linkFrom(const json& j) {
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
SheetFormat formatFromV1(const std::string& s) {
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

json specItemJson(const annotations::SpecItem& it) {
    return {{"format", it.format}, {"designation", it.designation}, {"name", it.name}, {"note", it.note}};
}

}  // namespace

// ------------------------------------------------------------------ чертёж

Result<std::string> DrawingDocument::toJson() const {
    json j;
    j["format"] = "bendcore-drawing";
    j["version"] = kFormatVersion;
    j["model"] = linkJson(model_);
    j["settings"] = {{"lineThickness", settings_.lineThickness},
                     {"projection", enumName(settings_.projection, kProj)},
                     {"viewGap", settings_.viewGap},
                     {"margin", settings_.margin},
                     {"maxScale", scaleJson(settings_.maxScale)},
                     {"reducedAxonometry", settings_.reducedAxonometry},
                     {"textFont", toString(settings_.textFont)}};
    if (settings_.sheetStyle != SheetStyle::Eskd) j["settings"]["sheetStyle"] = enumName(settings_.sheetStyle, kSheetStyles);
    {
        // Групповой чертёж ГОСТ 2.113 — только не по умолчанию (прежние версии файл прочтут).
        const GroupDrawingSettings& g = settings_.group;
        const GroupDrawingSettings def;
        if (g.enabled != def.enabled || g.mass != def.mass || g.material != def.material || !g.headers.empty())
            j["settings"]["group"] = {{"enabled", g.enabled}, {"mass", g.mass}, {"material", g.material}, {"headers", g.headers}};
    }
    // Разметка зон — только включённая (прежние версии файл прочтут).
    if (settings_.specificationMassInNote) j["settings"]["specificationMassInNote"] = true;
    if (settings_.zones.enabled || settings_.zones.fieldLength != kZoneFieldLength)
        j["settings"]["zones"] = {{"enabled", settings_.zones.enabled}, {"fieldLength", settings_.zones.fieldLength}};
    if (const auto& e = settings_.assemblyExplode) {
        j["settings"]["assemblyExplode"] = {{"name", e->name}, {"index", e->index}};
        if (e->progress) j["settings"]["assemblyExplode"]["progress"] = *e->progress;
    }
    json sheets = json::array();
    for (const SheetDef& s : sheets_) {
        json js;
        js["id"] = s.id;
        js["format"] = {{"base", enumName(s.format.base, kFormats)},
                        {"multiplier", s.format.multiplier},
                        {"orientation", enumName(s.format.orientation, kOrient)}};
        js["scale"] = scaleJson(s.scale);
        js["title"] = titleJson(s.title);
        isoTitleJson(js["title"], s.title);
        json vs = json::array();
        for (const ViewDef& v : s.views) {
            json jv{{"id", v.id},
                    {"kind", enumName(v.kind, kViewKinds)},
                    {"toward", vec(v.toward)},
                    {"right", vec(v.right)},
                    {"parent", v.parent},
                    {"side", v.side ? json(enumName(*v.side, kSides)) : json(nullptr)},
                    {"axonometry", enumName(v.axonometry, kAxo)},
                    {"planePoint", vec(v.planePoint)},
                    {"sectionKind", enumName(v.sectionKind, kSecKinds)},
                    {"markView", v.markView},
                    {"detailCenter", pt(v.detailCenter)},
                    {"detailRadius", v.detailRadius},
                    {"letter", v.letter},
                    {"scale", scaleJson(v.scale)},
                    {"position", v.position ? pt(*v.position) : json(nullptr)},
                    {"hidden", v.hidden},
                    {"centerLines", v.centerLines},
                    {"threads", v.threads},
                    {"welds", v.welds},
                    {"gears", v.gears},
                    {"autoBalloons", v.autoBalloons},
                    {"method", enumName(v.method, kHlr)},
                    {"autoMethod", v.autoMethod}};
            // Необязательные поля (версия формата не меняется: прежние файлы их не содержат).
            if (!v.bearings) jv["bearings"] = false;
            if (v.rotated) jv["rotated"] = true;
            if (v.flatRotation != 0) jv["flatRotation"] = v.flatRotation;
            if (v.flatFlip) jv["flatFlip"] = true;
            if (!v.bendLines) jv["bendLines"] = false;
            if (v.bearingSymbol == annotations::BearingSymbol::RollingElement) jv["bearingSymbol"] = "rollingElement";
            if (v.hatchMaterial) jv["hatchMaterial"] = toString(*v.hatchMaterial);
            if (v.balloonLine != annotations::BalloonLine::Auto) jv["balloonLine"] = annotations::toString(v.balloonLine);
            if (!v.balloonShelves.empty()) {
                json bs = json::array();
                for (const auto& [def, at] : v.balloonShelves) bs.push_back({{"definition", def}, {"at", pt(at)}});
                jv["balloonShelves"] = std::move(bs);
            }
            if (!v.stepPoints.empty()) {
                json sp = json::array();
                for (const Vec3& p : v.stepPoints) sp.push_back(vec(p));
                jv["stepPoints"] = std::move(sp);
            }
            if (!v.localSections.empty()) {
                json ls = json::array();
                for (const LocalSection& c : v.localSections) {
                    json pts = json::array();
                    for (const Point2& p : c.boundary.points) pts.push_back(pt(p));
                    ls.push_back({{"points", std::move(pts)}, {"spline", c.boundary.spline}, {"depth", c.depth}});
                }
                jv["localSections"] = std::move(ls);
            }
            vs.push_back(std::move(jv));
        }
        js["views"] = std::move(vs);
        json ds = json::array();
        for (const DimensionItem& d : s.dimensions) {
            const auto& def = d.def;
            ds.push_back({{"id", d.id},
                          {"view", d.view},
                          {"type", enumName(def.type, kDimTypes)},
                          {"anchors", anchorsJson(def.anchors)},
                          {"offsetFrom", anchorsJson(def.offsetFrom)},
                          {"offset", def.offset},
                          {"leaderAngleDeg", def.leaderAngleDeg},
                          {"textShift", def.textShift},
                          {"textOverride", def.textOverride ? json(*def.textOverride) : json(nullptr)},
                          {"tolerance", def.tolerance ? json(def.tolerance->label()) : json(nullptr)},
                          {"toleranceDisplay", enumName(def.toleranceDisplay, kTolDisp)},
                          {"prefix", def.prefix},
                          {"suffix", def.suffix},
                          {"decimals", def.decimals},
                          {"lastValue", d.lastValue ? json(*d.lastValue) : json(nullptr)}});
            if (!d.groupLetter.empty()) ds.back()["groupLetter"] = d.groupLetter;
            // Справочный размер и дополнительный угол — только если заданы: файлы без полей
            // читаются как прежде (обычный размер).
            if (def.reference) ds.back()["reference"] = true;
            if (def.supplementary) ds.back()["supplementary"] = true;
            if (!d.measurement.empty()) ds.back()["measurement"] = d.measurement;
            if (!d.group.empty()) {
                ds.back()["group"] = d.group;
                ds.back()["groupMode"] = toString(d.groupMode);
                if (d.groupMode == DimensionGroupMode::Baseline) ds.back()["groupSpacing"] = d.groupSpacing;
            }
        }
        js["dimensions"] = std::move(ds);
        json rs = json::array();
        for (const RoughnessItem& r : s.roughness)
            rs.push_back({{"id", r.id}, {"view", r.view}, {"edge", refJson(r.edge)}, {"at", r.at}, {"spec", roughJson(r.spec)}});
        js["roughness"] = std::move(rs);
        json ts = json::array();
        for (const ToleranceItem& t : s.tolerances)
            ts.push_back({{"id", t.id}, {"view", t.view}, {"edge", refJson(t.edge)}, {"at", t.at},
                          {"characteristic", enumName(t.frame.characteristic, kGeomChars)},
                          {"tolerance", t.frame.tolerance}, {"diameterZone", t.frame.diameterZone},
                          {"datums", t.frame.datums}});
        js["tolerances"] = std::move(ts);
        json dms = json::array();
        for (const DatumItem& dm : s.datums)
            dms.push_back({{"id", dm.id}, {"view", dm.view}, {"edge", refJson(dm.edge)}, {"at", dm.at}, {"letter", dm.letter}});
        js["datums"] = std::move(dms);
        if (!s.balloons.empty()) {
            json bs = json::array();
            for (const BalloonItem& b : s.balloons)
            {
                json jb = {{"id", b.id}, {"view", b.view}, {"edge", refJson(b.edge)}, {"at", b.at ? pt(*b.at) : json(nullptr)}};
                if (b.arranged) jb["arranged"] = true;
                bs.push_back(std::move(jb));
            }
            js["balloons"] = std::move(bs);
        }
        if (!s.threadNotes.empty()) {
            json tn = json::array();
            for (const ThreadNoteItem& t : s.threadNotes)
                tn.push_back({{"id", t.id}, {"view", t.view}, {"face", refJson(t.face)}, {"offset", t.def.offset},
                              {"toleranceField", t.def.toleranceField}, {"leaderAngleDeg", t.def.leaderAngleDeg},
                              {"textShift", t.def.textShift}});
            for (std::size_t i = 0; i < s.threadNotes.size(); ++i)
                if (s.threadNotes[i].def.leader) {
                    tn[i]["leader"] = true;
                    tn[i]["leaderLength"] = s.threadNotes[i].def.leaderLength;
                }
            js["threadNotes"] = std::move(tn);
        }
        if (s.gearTable)
            js["gearTable"] = {{"gear", s.gearTable->gear},
                               {"accuracy", s.gearTable->accuracy},
                               {"matingTeeth", s.gearTable->matingTeeth},
                               {"matingDesignation", s.gearTable->matingDesignation},
                               {"centerDistance", s.gearTable->centerDistance},
                               {"commonNormal", s.gearTable->commonNormal}};
        // Таблица гибов развёртки и таблицы отверстий — необязательные поля (версия формата не меняется).
        if (s.bendTable) js["bendTable"] = {{"view", s.bendTable->view}};
        if (!s.holeTables.empty()) {
            json hs = json::array();
            for (const annotations::HoleTableDef& h : s.holeTables) {
                json jh = {{"id", h.id}, {"view", h.view}, {"marking", enumName(h.marking, kHoleMarkings)},
                           {"threadTolerance", h.threadTolerance}, {"decimals", h.decimals}, {"marks", h.marks}};
                if (h.face) jh["face"] = refJson(*h.face);
                if (h.origin) jh["origin"] = anchorsJson({*h.origin});
                if (h.originShift.x != 0.0 || h.originShift.y != 0.0) jh["originShift"] = pt(h.originShift);
                hs.push_back(std::move(jh));
            }
            js["holeTables"] = std::move(hs);
        }
        js["roughnessRemainder"] = s.roughnessRemainder ? roughJson(*s.roughnessRemainder) : json(nullptr);
        js["technicalRequirements"] = s.technicalRequirements;
        js["partsList"] = s.partsList;
        if (!s.underlays.empty()) {
            json us = json::array();
            for (const UnderlayItem& u : s.underlays) us.push_back(underlayJson(u));
            js["underlays"] = std::move(us);
        }
        sheets.push_back(std::move(js));
    }
    j["sheets"] = std::move(sheets);
    return j.dump(1);
}

Result<DrawingDocument> DrawingDocument::fromJson(std::string_view text, int* loadedVersion) {
    json j = json::parse(text.begin(), text.end(), nullptr, false);
    if (j.is_discarded()) return Error{ErrorCode::ParseError, "drawing: not a JSON document"};
    try {
        if (str(j, "format") != "bendcore-drawing") return Error{ErrorCode::ParseError, "drawing: not a bendcore-drawing file"};
        const json& ver = field(j, "version");
        if (!ver.is_number_integer()) fail("'version' must be an integer");
        const int version = int(integerOf(ver, "version", std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        if (version > kFormatVersion)
            return Error{ErrorCode::Unsupported, "drawing: file version " + std::to_string(version) + " is newer than " +
                                                     std::to_string(kFormatVersion)};
        if (version < 1) fail("unknown version " + std::to_string(version));
        if (loadedVersion) *loadedVersion = version;
        DrawingDocument d;
        if (version == 1) {
            // Миграция v1 → v2: модель — строка пути и "modelKind".
            d.model_.path = str(j, "model");
            d.model_.kind = enumValue(field(j, "modelKind"), kModelKinds, "model kind");
            d.model_.resultHash = str(j, "modelHash");
        } else {
            d.model_ = linkFrom(field(j, "model"));
        }
        if (j.contains("settings")) {
            const json& s = j.at("settings");
            d.settings_.lineThickness = num(s, "lineThickness", 0.5);
            if (s.contains("projection")) d.settings_.projection = enumValue(s.at("projection"), kProj, "projection");
            d.settings_.viewGap = num(s, "viewGap", 30);
            d.settings_.margin = num(s, "margin", 15);
            if (s.contains("maxScale") && !s.at("maxScale").is_null()) d.settings_.maxScale = *scaleFrom(s.at("maxScale"));
            d.settings_.reducedAxonometry = flag(s, "reducedAxonometry", true);
            if (s.contains("textFont")) d.settings_.textFont = textFontFrom(s.at("textFont"));
            if (s.contains("sheetStyle")) d.settings_.sheetStyle = enumValue(s.at("sheetStyle"), kSheetStyles, "sheet style");
            if (s.contains("group")) {
                const json& g = s.at("group");
                if (!g.is_object()) fail("'group' must be an object");
                d.settings_.group.enabled = flag(g, "enabled", false);
                d.settings_.group.mass = flag(g, "mass", true);
                d.settings_.group.material = flag(g, "material", false);
                d.settings_.group.headers = g.value("headers", std::map<std::string, std::string>{});
            }
            d.settings_.specificationMassInNote = flag(s, "specificationMassInNote", false);
            if (s.contains("assemblyExplode")) {
                if (version < 3) fail("the exploded view of the assembly needs format version 3");
                const json& e = s.at("assemblyExplode");
                if (!e.is_object()) fail("'assemblyExplode' must be an object");
                AssemblyExplodeSetting setting;
                setting.name = str(e, "name");
                const int index = integer(e, "index", 0);
                if (index < 0) fail("assemblyExplode: the view index must not be negative");
                setting.index = static_cast<std::uint32_t>(index);
                if (e.contains("progress")) {
                    setting.progress = num(e, "progress", 0.0);
                    if (!(*setting.progress >= 0.0)) fail("assemblyExplode: the progress must not be negative");
                }
                d.settings_.assemblyExplode = std::move(setting);
            }
            if (s.contains("zones")) {
                const json& z = s.at("zones");
                if (!z.is_object()) fail("'zones' must be an object");
                d.settings_.zones.enabled = flag(z, "enabled", false);
                d.settings_.zones.fieldLength = num(z, "fieldLength", kZoneFieldLength);
                if (!(d.settings_.zones.fieldLength >= 25.0 && d.settings_.zones.fieldLength <= 75.0))
                    fail("zones: the field length must be 25..75 mm");
            }
        }
        for (const json& js : field(j, "sheets")) {
            SheetDef s;
            s.id = str(js, "id");
            if (version == 1) {
                s.format = formatFromV1(str(js, "format"));
            } else {
                const json& f = field(js, "format");
                s.format.base = enumValue(field(f, "base"), kFormats, "sheet format");
                s.format.multiplier = integer(f, "multiplier", 1);
                s.format.orientation = enumValue(field(f, "orientation"), kOrient, "orientation");
            }
            if (js.contains("scale")) s.scale = scaleFrom(js.at("scale"));
            if (js.contains("title")) s.title = titleFrom(js.at("title"));
            for (const json& jv : field(js, "views")) {
                ViewDef v;
                v.id = str(jv, "id");
                v.kind = enumValue(field(jv, "kind"), kViewKinds, "view kind");
                if (jv.contains("toward")) v.toward = vecFrom(jv.at("toward"));
                if (jv.contains("right")) v.right = vecFrom(jv.at("right"));
                v.parent = str(jv, "parent");
                if (jv.contains("side") && !jv.at("side").is_null()) v.side = enumValue(jv.at("side"), kSides, "side");
                if (jv.contains("axonometry")) v.axonometry = enumValue(jv.at("axonometry"), kAxo, "axonometry");
                if (jv.contains("planePoint")) v.planePoint = vecFrom(jv.at("planePoint"));
                if (jv.contains("sectionKind")) v.sectionKind = enumValue(jv.at("sectionKind"), kSecKinds, "section kind");
                v.markView = str(jv, "markView");
                if (jv.contains("detailCenter")) v.detailCenter = ptFrom(jv.at("detailCenter"));
                v.detailRadius = num(jv, "detailRadius", 0);
                v.letter = str(jv, "letter");
                if (jv.contains("scale")) {
                    // v1: масштаб вида — число (масштабный коэффициент).
                    if (version == 1 && jv.at("scale").is_number()) {
                        const double k = jv.at("scale").get<double>();
                        bool found = false;
                        for (const ScaleRatio& g : gostScales())
                            if (std::abs(g.value() - k) < 1e-9) v.scale = g, found = true;
                        if (!found) fail("v1 view scale is not in the GOST 2.302 series");
                    } else {
                        v.scale = scaleFrom(jv.at("scale"));
                    }
                }
                if (jv.contains("position") && !jv.at("position").is_null()) v.position = ptFrom(jv.at("position"));
                v.hidden = flag(jv, "hidden", true);
                v.centerLines = flag(jv, "centerLines", true);
                v.threads = flag(jv, "threads", true);
                v.welds = flag(jv, "welds", true);
                v.gears = flag(jv, "gears", true);
                v.rotated = flag(jv, "rotated", false);
                v.flatRotation = integer(jv, "flatRotation", 0);
                v.flatFlip = flag(jv, "flatFlip", false);
                v.bendLines = flag(jv, "bendLines", true);
                v.autoBalloons = flag(jv, "autoBalloons", false);
                v.bearings = flag(jv, "bearings", true);
                if (jv.contains("bearingSymbol")) {
                    const std::string bsym = jv.at("bearingSymbol").is_string() ? jv.at("bearingSymbol").get<std::string>() : "";
                    if (bsym == "diagonals") v.bearingSymbol = annotations::BearingSymbol::Diagonals;
                    else if (bsym == "rollingElement") v.bearingSymbol = annotations::BearingSymbol::RollingElement;
                    else fail("unknown bearing symbol '" + bsym + "'");
                }
                if (jv.contains("balloonLine")) {
                    const std::string bl = jv.at("balloonLine").is_string() ? jv.at("balloonLine").get<std::string>() : "";
                    bool known = false;
                    for (auto l : {annotations::BalloonLine::Auto, annotations::BalloonLine::Right, annotations::BalloonLine::Left,
                                   annotations::BalloonLine::Above, annotations::BalloonLine::Below})
                        if (bl == annotations::toString(l)) {
                            v.balloonLine = l;
                            known = true;
                        }
                    if (!known) fail("unknown balloon line '" + bl + "'");
                }
                if (jv.contains("balloonShelves")) {
                    const json& bs = jv.at("balloonShelves");
                    if (!bs.is_array()) fail("balloonShelves must be an array");
                    for (const json& jb : bs) {
                        if (!jb.is_object() || !jb.contains("definition") || !jb.at("definition").is_number_unsigned())
                            fail("balloonShelves: definition must be a non-negative integer");
                        v.balloonShelves[jb.at("definition").get<std::uint32_t>()] = ptFrom(field(jb, "at"));
                    }
                }
                if (jv.contains("method")) v.method = enumValue(jv.at("method"), kHlr, "HLR method");
                v.autoMethod = flag(jv, "autoMethod", false);
                if (jv.contains("hatchMaterial") && !jv.at("hatchMaterial").is_null()) {
                    const json& hm = jv.at("hatchMaterial");
                    const auto m = hm.is_string() ? hatchMaterialFromString(hm.get<std::string>()) : std::nullopt;
                    if (!m) fail("unknown hatch material (metal, nonmetal, wood, glass, concrete, liquid)");
                    v.hatchMaterial = *m;
                }
                if (jv.contains("stepPoints")) {
                    if (!jv.at("stepPoints").is_array()) fail("stepPoints must be an array");
                    for (const json& p : jv.at("stepPoints")) v.stepPoints.push_back(vecFrom(p));
                }
                if (jv.contains("localSections")) {
                    if (!jv.at("localSections").is_array()) fail("localSections must be an array");
                    for (const json& jc : jv.at("localSections")) {
                        LocalSection c;
                        const json& pts = field(jc, "points");
                        if (!pts.is_array()) fail("local section points must be an array");
                        for (const json& p : pts) c.boundary.points.push_back(ptFrom(p));
                        c.boundary.spline = flag(jc, "spline", false);
                        c.depth = num(jc, "depth", 0);
                        v.localSections.push_back(std::move(c));
                    }
                }
                s.views.push_back(std::move(v));
            }
            if (js.contains("dimensions")) {
                for (const json& jd : js.at("dimensions")) {
                    DimensionItem di;
                    di.id = str(jd, "id");
                    di.view = str(jd, "view");
                    auto& def = di.def;
                    def.type = enumValue(field(jd, "type"), kDimTypes, "dimension type");
                    def.anchors = anchorsFrom(field(jd, "anchors"), version);
                    if (jd.contains("offsetFrom")) def.offsetFrom = anchorsFrom(jd.at("offsetFrom"), version);
                    def.offset = num(jd, "offset", 10);
                    def.leaderAngleDeg = num(jd, "leaderAngleDeg", 45);
                    def.textShift = num(jd, "textShift", 0);
                    if (jd.contains("textOverride") && !jd.at("textOverride").is_null())
                        def.textOverride = jd.at("textOverride").get<std::string>();
                    if (jd.contains("tolerance") && !jd.at("tolerance").is_null()) {
                        auto t = annotations::parseToleranceClass(jd.at("tolerance").get<std::string>());
                        if (!t) fail(t.error().message);
                        def.tolerance = t.value();
                    }
                    if (jd.contains("toleranceDisplay"))
                        def.toleranceDisplay = enumValue(jd.at("toleranceDisplay"), kTolDisp, "tolerance display");
                    def.prefix = str(jd, "prefix");
                    def.suffix = str(jd, "suffix");
                    def.decimals = integer(jd, "decimals", 2);
                    if (jd.contains("lastValue") && !jd.at("lastValue").is_null()) di.lastValue = jd.at("lastValue").get<double>();
                    di.groupLetter = str(jd, "groupLetter");
                    def.reference = flag(jd, "reference", false);
                    def.supplementary = flag(jd, "supplementary", false);
                    di.measurement = str(jd, "measurement");
                    if (def.reference && def.tolerance) fail("dimension '" + di.id + "': a reference dimension has no tolerance");
                    if (def.supplementary && def.type != annotations::DimensionType::Angle)
                        fail("dimension '" + di.id + "': only an angle can be supplementary");
                    di.group = str(jd, "group");
                    if (!di.group.empty()) {
                        const std::string mode = str(jd, "groupMode");
                        if (mode == "baseline") di.groupMode = DimensionGroupMode::Baseline;
                        else if (mode == "chain" || mode.empty()) di.groupMode = DimensionGroupMode::Chain;
                        else fail("unknown dimension group mode '" + mode + "'");
                        di.groupSpacing = num(jd, "groupSpacing", 7.0);
                        if (!(di.groupSpacing >= 7.0 - 1e-9)) fail("dimension group spacing must be at least 7 mm (GOST 2.307)");
                    }
                    s.dimensions.push_back(std::move(di));
                }
            }
            if (js.contains("roughness")) {
                for (const json& jr : js.at("roughness")) {
                    RoughnessItem r;
                    r.id = str(jr, "id");
                    r.view = str(jr, "view");
                    if (version == 1) {
                        r.edge.name = str(jr, "edge");
                        r.edge.kind = modeling::ElementKind::Edge;
                    } else {
                        r.edge = refFrom(field(jr, "edge"));
                    }
                    r.at = num(jr, "at", 0.5);
                    r.spec = roughFrom(field(jr, "spec"));
                    s.roughness.push_back(std::move(r));
                }
            }
            // Допуски формы и базы (необязательны: файлы версии 2 без них читаются).
            if (js.contains("tolerances")) {
                for (const json& jt : js.at("tolerances")) {
                    ToleranceItem t;
                    t.id = str(jt, "id");
                    t.view = str(jt, "view");
                    t.edge = refFrom(field(jt, "edge"));
                    t.at = num(jt, "at", 0.5);
                    t.frame.characteristic = enumValue(field(jt, "characteristic"), kGeomChars, "geometric characteristic");
                    t.frame.tolerance = str(jt, "tolerance");
                    t.frame.diameterZone = flag(jt, "diameterZone", false);
                    if (jt.contains("datums")) t.frame.datums = jt.at("datums").get<std::vector<std::string>>();
                    s.tolerances.push_back(std::move(t));
                }
            }
            if (js.contains("datums")) {
                for (const json& jdm : js.at("datums")) {
                    DatumItem dm;
                    dm.id = str(jdm, "id");
                    dm.view = str(jdm, "view");
                    dm.edge = refFrom(field(jdm, "edge"));
                    dm.at = num(jdm, "at", 0.5);
                    dm.letter = str(jdm, "letter");
                    s.datums.push_back(std::move(dm));
                }
            }
            if (js.contains("balloons")) {
                for (const json& jb : js.at("balloons")) {
                    BalloonItem b;
                    b.id = str(jb, "id");
                    b.view = str(jb, "view");
                    b.edge = refFrom(field(jb, "edge"));
                    if (jb.contains("at") && !jb.at("at").is_null()) b.at = ptFrom(jb.at("at"));
                    b.arranged = flag(jb, "arranged", false);
                    s.balloons.push_back(std::move(b));
                }
            }
            if (js.contains("threadNotes")) {
                for (const json& jt : js.at("threadNotes")) {
                    ThreadNoteItem t;
                    t.id = str(jt, "id");
                    t.view = str(jt, "view");
                    t.face = refFrom(field(jt, "face"));
                    t.def.offset = num(jt, "offset", 10.0);
                    if (jt.contains("toleranceField")) t.def.toleranceField = str(jt, "toleranceField");
                    t.def.leaderAngleDeg = num(jt, "leaderAngleDeg", 45.0);
                    t.def.textShift = num(jt, "textShift", 0.0);
                    t.def.leader = flag(jt, "leader", false);
                    t.def.leaderLength = num(jt, "leaderLength", 12.0);
                    s.threadNotes.push_back(std::move(t));
                }
            }
            if (js.contains("gearTable") && !js.at("gearTable").is_null()) {
                const json& jg = js.at("gearTable");
                annotations::GearTableDef g;
                const int index = integer(jg, "gear", 0);
                if (index < 0) fail("'gear' must be a non-negative integer");
                g.gear = static_cast<std::size_t>(index);
                if (jg.contains("accuracy")) g.accuracy = str(jg, "accuracy");
                g.matingTeeth = integer(jg, "matingTeeth", 0);
                if (jg.contains("matingDesignation")) g.matingDesignation = str(jg, "matingDesignation");
                g.centerDistance = num(jg, "centerDistance", 0.0);
                g.commonNormal = flag(jg, "commonNormal", true);
                s.gearTable = std::move(g);
            }
            if (js.contains("bendTable") && !js.at("bendTable").is_null()) s.bendTable = BendTableDef{str(js.at("bendTable"), "view")};
            if (js.contains("holeTables")) {
                for (const json& jh : js.at("holeTables")) {
                    annotations::HoleTableDef h;
                    h.id = str(jh, "id");
                    h.view = str(jh, "view");
                    if (jh.contains("marking")) h.marking = enumValue(jh.at("marking"), kHoleMarkings, "hole marking");
                    if (jh.contains("face") && !jh.at("face").is_null()) h.face = refFrom(jh.at("face"));
                    if (jh.contains("origin") && !jh.at("origin").is_null()) {
                        auto as = anchorsFrom(jh.at("origin"), kFormatVersion);
                        if (as.size() != 1) fail("hole table origin must be a single anchor");
                        h.origin = as.front();
                    }
                    if (jh.contains("originShift")) h.originShift = ptFrom(jh.at("originShift"));
                    if (jh.contains("threadTolerance")) h.threadTolerance = str(jh, "threadTolerance");
                    h.decimals = integer(jh, "decimals", 2);
                    h.marks = flag(jh, "marks", true);
                    s.holeTables.push_back(std::move(h));
                }
            }
            if (js.contains("roughnessRemainder") && !js.at("roughnessRemainder").is_null())
                s.roughnessRemainder = roughFrom(js.at("roughnessRemainder"));
            if (js.contains("technicalRequirements"))
                s.technicalRequirements = js.at("technicalRequirements").get<std::vector<std::string>>();
            s.partsList = flag(js, "partsList", false);
            if (js.contains("underlays"))
                for (const json& ju : js.at("underlays")) s.underlays.push_back(underlayFrom(ju));
            d.sheets_.push_back(std::move(s));
        }
        if (auto st = d.validate(); !st) return Error{ErrorCode::ParseError, st.error().message};
        return d;
    } catch (const ParseFailure& e) {
        return Error{ErrorCode::ParseError, "drawing: " + e.message};
    } catch (const json::exception& e) {
        return Error{ErrorCode::ParseError, std::string("drawing: ") + e.what()};
    } catch (const std::exception& e) {
        return Error{ErrorCode::ParseError, std::string("drawing: ") + e.what()};
    }
}

Status DrawingDocument::saveFile(const std::string& path) const {
    auto text = toJson();
    if (!text) return text.error();
    auto n = saveToFile(path, text.value());
    if (!n) return n.error();
    return okStatus();
}

Result<DrawingDocument> DrawingDocument::loadFile(const std::string& path, int* loadedVersion) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return Error{ErrorCode::IoError, "drawing: cannot open '" + path + "'"};
    std::ostringstream s;
    s << in.rdbuf();
    return fromJson(s.str(), loadedVersion);
}

// ------------------------------------------------------------------ спецификация

Result<std::string> SpecificationDocument::toJson() const {
    json j;
    j["format"] = "bendcore-specification";
    j["version"] = kFormatVersion;
    j["model"] = linkJson(model_);
    j["title"] = titleJson(title_);
    json sections = json::object();
    for (const auto& [k, v] : settings_.sections) sections[k] = enumName(v, kSpecSections);
    json docs = json::array();
    for (const auto& d : settings_.documents) docs.push_back(specItemJson(d));
    j["settings"] = {{"formats", settings_.formats},
                     {"notes", settings_.notes},
                     {"sections", sections},
                     {"documents", docs},
                     {"addAssemblyDrawing", settings_.addAssemblyDrawing},
                     {"assemblyDrawingFormat", settings_.assemblyDrawingFormat},
                     {"reservePositions", settings_.reservePositions},
                     {"dissolvedAssemblies", settings_.dissolved},
                     {"textFont", toString(settings_.textFont)}};
    if (settings_.massInNote) j["settings"]["massInNote"] = true;
    if (settings_.group.enabled || settings_.group.layout != annotations::GroupSpecLayout::Columns ||
        !settings_.group.columnHeaders.empty())
        j["settings"]["group"] = {{"enabled", settings_.group.enabled},
                                  {"layout", annotations::toString(settings_.group.layout)},
                                  {"columnHeaders", settings_.group.columnHeaders}};
    return j.dump(1);
}

Result<SpecificationDocument> SpecificationDocument::fromJson(std::string_view text) {
    json j = json::parse(text.begin(), text.end(), nullptr, false);
    if (j.is_discarded()) return Error{ErrorCode::ParseError, "specification: not a JSON document"};
    try {
        if (str(j, "format") != "bendcore-specification")
            return Error{ErrorCode::ParseError, "specification: not a bendcore-specification file"};
        const int version = int(integerOf(field(j, "version"), "version", std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        if (version > kFormatVersion)
            return Error{ErrorCode::Unsupported, "specification: file version " + std::to_string(version) + " is newer"};
        SpecificationDocument d;
        d.model_ = linkFrom(field(j, "model"));
        if (d.model_.kind != ModelKind::Assembly) fail("a specification references an assembly");
        if (j.contains("title")) d.title_ = titleFrom(j.at("title"));
        const json& s = field(j, "settings");
        d.settings_.formats = s.value("formats", std::map<std::string, std::string>{});
        d.settings_.notes = s.value("notes", std::map<std::string, std::string>{});
        if (s.contains("sections"))
            for (const auto& [k, v] : s.at("sections").items()) d.settings_.sections[k] = enumValue(v, kSpecSections, "section");
        if (s.contains("documents")) {
            for (const json& x : s.at("documents")) {
                annotations::SpecItem it;
                it.format = str(x, "format");
                it.designation = str(x, "designation");
                it.name = str(x, "name");
                it.note = str(x, "note");
                d.settings_.documents.push_back(std::move(it));
            }
        }
        d.settings_.addAssemblyDrawing = flag(s, "addAssemblyDrawing", true);
        d.settings_.assemblyDrawingFormat = str(s, "assemblyDrawingFormat", "А3");
        d.settings_.reservePositions = integer(s, "reservePositions", 0);
        d.settings_.massInNote = flag(s, "massInNote", false);
        d.settings_.dissolved = s.value("dissolvedAssemblies", std::set<std::string>{});
        if (s.contains("textFont")) d.settings_.textFont = textFontFrom(s.at("textFont"));
        if (s.contains("group")) {
            const json& g = s.at("group");
            if (!g.is_object()) fail("'group' must be an object");
            d.settings_.group.enabled = flag(g, "enabled", false);
            const std::string layout = str(g, "layout", "columns");
            if (layout == "columns") d.settings_.group.layout = annotations::GroupSpecLayout::Columns;
            else if (layout == "variableData") d.settings_.group.layout = annotations::GroupSpecLayout::VariableData;
            else fail("unknown group specification layout '" + layout + "'");
            d.settings_.group.columnHeaders = g.value("columnHeaders", std::vector<std::string>{});
        }
        return d;
    } catch (const ParseFailure& e) {
        return Error{ErrorCode::ParseError, "specification: " + e.message};
    } catch (const std::exception& e) {
        return Error{ErrorCode::ParseError, std::string("specification: ") + e.what()};
    }
}

}  // namespace bendcore::drawing_v2::document
