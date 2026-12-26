// Собственный формат документа сборки (JSON, docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 10):
// сохранение, загрузка с миграцией v1 → v2, внешние подсборки, диагностика перемещённых и
// изменённых источников по каждому затронутому сопряжению.

#include "external_sources.hpp"
#include "patterns_internal.hpp"

#include <bendcore/modeling/part_sketch.hpp>
#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/motion.hpp>

#include <bendcore/kernel/brep_io.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS_TShape.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using json = nlohmann::json;

namespace {

constexpr const char* kFormatName = "bendcore-assembly";
// Допуск совпадения сигнатуры элемента при загрузке (signatureDistance, безразмерный).
constexpr double kSignatureTolerance = 1e-6;
// Относительный допуск отпечатка геометрии детали.
constexpr double kFingerprintTolerance = 1e-6;

// Ошибка разбора внутри загрузчика; на границе превращается в ParseError, а аппаратный сбой
// читателя ядра (ErrorCode::Fault, docs/kernel/KERNEL_CORE.md) — в Fault: код не теряется.
struct FormatError : std::runtime_error {
    explicit FormatError(const std::string& message, ErrorCode errorCode = ErrorCode::ParseError)
        : std::runtime_error(message), code(errorCode) {}
    ErrorCode code;
};

[[noreturn]] void bad(const std::string& message) { throw FormatError(message); }
[[noreturn]] void bad(ErrorCode code, const std::string& message) {
    throw FormatError(message, code == ErrorCode::Fault ? ErrorCode::Fault : ErrorCode::ParseError);
}

// ---------------------------------------------------------------- base64

constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64Encode(const std::vector<std::uint8_t>& data) {
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < data.size(); i += 3) {
        const std::uint32_t v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += kB64[(v >> 6) & 63];
        out += kB64[v & 63];
    }
    if (i + 1 == data.size()) {
        const std::uint32_t v = data[i] << 16;
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == data.size()) {
        const std::uint32_t v = (data[i] << 16) | (data[i + 1] << 8);
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += kB64[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

std::vector<std::uint8_t> base64Decode(const std::string& text) {
    int table[256];
    std::fill(std::begin(table), std::end(table), -1);
    for (int k = 0; k < 64; ++k) table[static_cast<unsigned char>(kB64[k])] = k;
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4 * 3);
    std::uint32_t acc = 0;
    int bits = 0;
    std::size_t pad = 0;
    for (char ch : text) {
        if (ch == '=') {
            ++pad;
            continue;
        }
        if (pad > 0) bad("base64: data after padding");
        const int v = table[static_cast<unsigned char>(ch)];
        if (v < 0) bad("base64: invalid character");
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((acc >> bits) & 0xFF));
        }
    }
    if (pad > 2 || (text.size() % 4) != 0) bad("base64: invalid length");
    return out;
}

// ---------------------------------------------------------------- значения

const json& field(const json& j, const char* key) {
    if (!j.is_object() || !j.contains(key)) bad(std::string("missing field '") + key + "'");
    return j.at(key);
}

double number(const json& j, const char* key) {
    const json& v = field(j, key);
    if (!v.is_number()) bad(std::string("field '") + key + "' must be a number");
    return v.get<double>();
}

std::uint32_t uid(const json& v, const char* what) {
    if (!v.is_number_unsigned() && !(v.is_number_integer() && v.get<long long>() >= 0))
        bad(std::string(what) + " must be a non-negative integer");
    const auto x = v.get<unsigned long long>();
    if (x > std::numeric_limits<std::uint32_t>::max()) bad(std::string(what) + " is out of range");
    return static_cast<std::uint32_t>(x);
}

std::string text(const json& j, const char* key, const std::string& fallback = {}) {
    if (!j.contains(key) || j.at(key).is_null()) return fallback;
    if (!j.at(key).is_string()) bad(std::string("field '") + key + "' must be a string");
    return j.at(key).get<std::string>();
}

bool flag(const json& j, const char* key) {
    if (!j.contains(key)) return false;
    if (!j.at(key).is_boolean()) bad(std::string("field '") + key + "' must be true or false");
    return j.at(key).get<bool>();
}

json vec(const Vec3& v) { return json::array({v.x(), v.y(), v.z()}); }

Vec3 vecFrom(const json& j) {
    if (!j.is_array() || j.size() != 3) bad("vector must have 3 numbers");
    for (const json& x : j)
        if (!x.is_number()) bad("vector must have 3 numbers");
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}

json point(const kernel::Point3& p) { return json::array({p[0], p[1], p[2]}); }

kernel::Point3 pointFrom(const json& j) {
    const Vec3 v = vecFrom(j);
    return {v.x(), v.y(), v.z()};
}

json placementJson(const Transform& t) {
    return {{"position", vec(t.position)},
            {"rotation", json::array({t.rotation.w(), t.rotation.x(), t.rotation.y(), t.rotation.z()})}};
}

// v2: {"position": [x, y, z], "rotation": [w, x, y, z]};
// v1: {"matrix": [r00, r01, r02, tx, r10, r11, r12, ty, r20, r21, r22, tz]}.
Transform placementFrom(const json& j, int version) {
    Transform t;
    if (version == 1) {
        const json& m = field(j, "matrix");
        if (!m.is_array() || m.size() != 12) bad("v1 placement matrix must have 12 numbers");
        Mat3 r;
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) r(row, col) = m[row * 4 + col].get<double>();
            t.position[row] = m[row * 4 + 3].get<double>();
        }
        if ((r.transpose() * r - Mat3::Identity()).norm() > 1e-9 || r.determinant() < 0.0)
            bad("v1 placement matrix is not a rotation");
        t.rotation = Quat(r).normalized();
        return t;
    }
    t.position = vecFrom(field(j, "position"));
    const json& q = field(j, "rotation");
    if (!q.is_array() || q.size() != 4) bad("rotation must be a quaternion [w, x, y, z]");
    t.rotation = Quat(q[0].get<double>(), q[1].get<double>(), q[2].get<double>(), q[3].get<double>());
    if (!(t.rotation.norm() > 0.0)) bad("rotation quaternion is zero");
    // Сохранённый кватернион уже нормирован; повторная нормировка не меняет его более чем на ulp.
    t.rotation.normalize();
    return t;
}

json colorJson(const std::optional<kernel::AssemblyColor>& c) {
    if (!c) return nullptr;
    return json::array({c->r, c->g, c->b, c->alpha});
}

std::optional<kernel::AssemblyColor> colorFrom(const json& j) {
    if (j.is_null()) return std::nullopt;
    if (!j.is_array() || j.size() != 4) bad("colour must be [r, g, b, alpha]");
    kernel::AssemblyColor c{j[0].get<double>(), j[1].get<double>(), j[2].get<double>(), j[3].get<double>()};
    for (double v : {c.r, c.g, c.b, c.alpha})
        if (!(v >= 0.0 && v <= 1.0)) bad("colour component outside [0, 1]");
    return c;
}

json propertiesJson(const PartProperties& p) {
    json j = {{"designation", p.designation}, {"name", p.name}, {"material", p.material}};
    j["density"] = p.density ? json(*p.density) : json(nullptr);
    if (p.sectionCut) j["sectionCut"] = *p.sectionCut;  // необязательное поле (чертёж, ГОСТ 2.305)
    if (!p.note.empty()) j["note"] = p.note;             // необязательное поле (спецификация, «Примечание»)
    if (p.massOverride) j["massOverride"] = *p.massOverride;  // v8: покупное изделие, кг
    if (p.centerOfMassOverride) j["centerOfMass"] = json::array({(*p.centerOfMassOverride)[0], (*p.centerOfMassOverride)[1], (*p.centerOfMassOverride)[2]});
    return j;
}

PartProperties propertiesFrom(const json& j) {
    PartProperties p;
    if (j.is_null()) return p;
    p.designation = text(j, "designation");
    p.name = text(j, "name");
    p.material = text(j, "material");
    if (j.contains("density") && !j.at("density").is_null()) {
        p.density = number(j, "density");
        if (!(*p.density >= 0.0)) bad("density must be >= 0");
    }
    if (j.contains("sectionCut") && !j.at("sectionCut").is_null()) {
        if (!j.at("sectionCut").is_boolean()) bad("sectionCut must be a boolean");
        p.sectionCut = j.at("sectionCut").get<bool>();
    }
    if (j.contains("note") && !j.at("note").is_null()) p.note = text(j, "note");
    if (j.contains("massOverride") && !j.at("massOverride").is_null()) {
        p.massOverride = number(j, "massOverride");
        if (!(*p.massOverride > 0.0) || !std::isfinite(*p.massOverride)) bad("massOverride must be > 0");
    }
    if (j.contains("centerOfMass") && !j.at("centerOfMass").is_null()) {
        const json& c = j.at("centerOfMass");
        if (!c.is_array() || c.size() != 3) bad("centerOfMass must be [x, y, z]");
        std::array<double, 3> v{};
        for (int i = 0; i < 3; ++i) {
            if (!c[i].is_number()) bad("centerOfMass must be numbers");
            v[i] = c[i].get<double>();
            if (!std::isfinite(v[i])) bad("centerOfMass must be finite");
        }
        if (!p.massOverride) bad("centerOfMass is set without massOverride");
        p.centerOfMassOverride = v;
    }
    return p;
}

ElementKind kindFrom(const std::string& s) {
    auto k = modeling::elementKindFromString(s);
    if (!k) bad("unknown element kind '" + s + "'");
    return *k;
}

json signatureJson(const modeling::GeometricSignature& s) {
    return {{"valid", s.valid},           {"kind", modeling::toString(s.kind)},
            {"geometry", s.geometry},     {"center", point(s.center)},
            {"hasDirection", s.hasDirection}, {"direction", point(s.direction)},
            {"radius", s.radius},         {"size", s.size}};
}

modeling::GeometricSignature signatureFrom(const json& j) {
    modeling::GeometricSignature s;
    s.valid = flag(j, "valid");
    s.kind = kindFrom(text(j, "kind", "face"));
    s.geometry = text(j, "geometry");
    s.center = pointFrom(field(j, "center"));
    s.hasDirection = flag(j, "hasDirection");
    s.direction = pointFrom(field(j, "direction"));
    s.radius = number(j, "radius");
    s.size = number(j, "size");
    return s;
}

template <typename E, std::size_t N>
E enumFrom(const std::string& s, const E (&values)[N], const char* what) {
    for (E v : values)
        if (s == toString(v)) return v;
    bad(std::string("unknown ") + what + " '" + s + "'");
}

constexpr MateType kMateTypes[] = {MateType::Coincident, MateType::Concentric, MateType::Distance,
                                   MateType::Angle,      MateType::Parallel,   MateType::Perpendicular,
                                   MateType::Tangent,    MateType::Rigid,      MateType::Gear,
                                   MateType::LimitDistance, MateType::LimitAngle, MateType::Symmetric,
                                   MateType::Width,      MateType::Cam,        MateType::Slot,
                                   MateType::Path,       MateType::Screw,      MateType::RackPinion,
                                   MateType::Hinge,      MateType::Universal,  MateType::LinearCoupling};
constexpr EntityUse kUses[] = {EntityUse::Auto, EntityUse::Axis, EntityUse::Point};
constexpr PatternKind kPatternKinds[] = {PatternKind::Linear, PatternKind::Circular, PatternKind::Feature,
                                         PatternKind::Curve,  PatternKind::Chain,    PatternKind::Points,
                                         PatternKind::Table};

const char* alignmentName(Alignment a) {
    switch (a) {
        case Alignment::Aligned: return "Aligned";
        case Alignment::AntiAligned: return "AntiAligned";
        case Alignment::Closest: return "Closest";
    }
    return "Closest";
}

Alignment alignmentFrom(const std::string& s) {
    for (Alignment a : {Alignment::Aligned, Alignment::AntiAligned, Alignment::Closest})
        if (s == alignmentName(a)) return a;
    bad("unknown alignment '" + s + "'");
}

// ---------------------------------------------------------------- карта имён

json elementMapJson(const modeling::NamedShape& map) {
    json j;
    for (ElementKind kind : {ElementKind::Face, ElementKind::Edge, ElementKind::Vertex}) {
        json list = json::array();
        for (const modeling::ElementRecord& r : map.records(kind)) {
            json e{{"name", r.name},
                   {"origin", modeling::toString(r.origin)},
                   {"feature", r.feature},
                   {"aliases", r.aliases},
                   {"signature", signatureJson(r.signature)}};
            // Атрибуты элемента (резьба, зубчатый венец, подшипник, шпонка: «thread.*», «gear.*»,
            // «bearing.*», «key.*») — по ним чертёж строит условные изображения встроенных деталей.
            if (!r.attributes.empty()) {
                json attrs = json::array();
                for (const auto& [k, v] : r.attributes) attrs.push_back(json::array({k, v}));
                e["attributes"] = std::move(attrs);
            }
            list.push_back(std::move(e));
        }
        j[modeling::toString(kind)] = std::move(list);
    }
    json del = json::object();
    for (const auto& [name, d] : map.deletions()) del[name] = {{"feature", d.feature}, {"successors", d.successors}};
    j["deletions"] = std::move(del);
    j["bodies"] = map.bodyNames();
    return j;
}

Result<modeling::NamedShape> elementMapFrom(const json& j, const TopoDS_Shape& shape) {
    std::array<std::vector<modeling::ElementRecord>, 3> records;
    for (ElementKind kind : {ElementKind::Face, ElementKind::Edge, ElementKind::Vertex}) {
        for (const json& r : field(j, modeling::toString(kind))) {
            modeling::ElementRecord rec;
            rec.name = text(r, "name");
            auto origin = modeling::nameOriginFromString(text(r, "origin"));
            if (!origin) bad("unknown name origin '" + text(r, "origin") + "'");
            rec.origin = *origin;
            rec.feature = text(r, "feature");
            if (r.contains("aliases")) rec.aliases = r.at("aliases").get<std::vector<std::string>>();
            rec.signature = signatureFrom(field(r, "signature"));
            if (r.contains("attributes"))
                for (const json& kv : r.at("attributes")) {
                    if (!kv.is_array() || kv.size() != 2 || !kv.at(0).is_string() || !kv.at(1).is_string())
                        bad("element attribute must be a pair of strings");
                    rec.attributes.emplace_back(kv.at(0).get<std::string>(), kv.at(1).get<std::string>());
                }
            records[static_cast<std::size_t>(kind)].push_back(std::move(rec));
        }
    }
    std::map<std::string, modeling::DeletionRecord> deletions;
    if (j.contains("deletions"))
        for (const auto& [name, d] : j.at("deletions").items())
            deletions[name] = {text(d, "feature"), field(d, "successors").get<std::vector<std::string>>()};
    std::vector<std::string> bodies;
    if (j.contains("bodies")) bodies = j.at("bodies").get<std::vector<std::string>>();
    return modeling::NamedShape::fromRecords(shape, std::move(records), std::move(deletions), std::move(bodies));
}

// ---------------------------------------------------------------- отпечаток геометрии

// Встроенный BRep детали в каноническом виде (ASSEMBLY_DOCUMENT.md, раздел 10, «Встроенный
// BRep»): BinTools пишет флаги TShape, и из них Checked и Modified — служебные пометки OCCT, а не
// геометрия. Checked — «UV-точки грани обновлены» (BRepTools::Update ставит, BRepMesh и любой
// BRep_Builder::Update* снимают), Modified ставит любой Update*. Тесселяция, которую редактор
// запрашивает между правками (вызов «только чтение», в журнал правок не входит), снимает Checked у
// граней детали из STEP/IGES, и текст документа зависел от того, рисовалась ли сборка: повтор
// журнала после сбоя воркера давал другой текст (docs/ui/APP_SHELL.md, «Восстановление»).
// Пишутся Checked = false и Modified = true — состояние после любой правки, при чтении оно лишь
// заставляет BRepTools::Update пересчитать UV-точки; флаги фигуры после записи возвращаются как
// были (сохранение документ не меняет).
Result<std::vector<std::uint8_t>> canonicalBrep(const TopoDS_Shape& shape) {
    TopTools_IndexedMapOfShape all;
    TopExp::MapShapes(shape, all);
    std::vector<std::pair<Handle(TopoDS_TShape), std::pair<bool, bool>>> saved;
    saved.reserve(static_cast<std::size_t>(all.Extent()));
    struct Restore {
        decltype(saved)& flags;
        ~Restore() {
            // В обратном порядке: TShape, встреченная с разными положениями, записана не раз.
            for (auto it = flags.rbegin(); it != flags.rend(); ++it) {
                const auto& [t, f] = *it;
                t->Modified(f.second);
                t->Checked(f.first);  // после Modified: Modified(true) сбрасывает Checked
            }
        }
    } restore{saved};
    for (int i = 1; i <= all.Extent(); ++i) {
        const Handle(TopoDS_TShape)& t = all(i).TShape();
        saved.push_back({t, {t->Checked(), t->Modified()}});
        t->Modified(true);
        t->Checked(false);
    }
    return kernel::writeBrepBinary(kernel::Shape(shape));
}

// ---- geometry cache (format v23, docs/assembly/LARGE_ASSEMBLIES.md)

json cacheJson(const GeometryCache& c) {
    const CachedProperties& p = c.properties;
    json lods = json::array();
    for (const kernel::Mesh& m : c.lods) lods.push_back(encodeMesh(m));
    return {{"properties",
             {{"volume", p.volume}, {"area", p.area}, {"centroid", p.centroid}, {"min", p.min}, {"max", p.max},
              {"faces", p.faces}, {"edges", p.edges}, {"vertices", p.vertices}, {"fastener", p.fastener}}},
            {"faceTypes", c.faceTypes},
            {"edgeTypes", c.edgeTypes},
            {"lods", std::move(lods)}};
}

Result<std::shared_ptr<GeometryCache>> cacheFrom(const json& j) {
    auto c = std::make_shared<GeometryCache>();
    try {
        const json& p = j.at("properties");
        CachedProperties& out = c->properties;
        out.volume = p.at("volume").get<double>();
        out.area = p.at("area").get<double>();
        out.centroid = p.at("centroid").get<std::array<double, 3>>();
        out.min = p.at("min").get<std::array<double, 3>>();
        out.max = p.at("max").get<std::array<double, 3>>();
        out.faces = p.at("faces").get<std::uint32_t>();
        out.edges = p.at("edges").get<std::uint32_t>();
        out.vertices = p.at("vertices").get<std::uint32_t>();
        out.fastener = p.at("fastener").get<bool>();
        c->faceTypes = j.at("faceTypes").get<std::vector<std::string>>();
        c->edgeTypes = j.at("edgeTypes").get<std::vector<std::string>>();
        for (const json& l : j.at("lods")) {
            auto mesh = decodeMesh(l.get<std::string>());
            if (!mesh) return mesh.error();
            c->lods.push_back(std::move(mesh).value());
        }
    } catch (const json::exception& e) {
        return Error{ErrorCode::ParseError, std::string("geometry cache: ") + e.what()};
    }
    if (c->lods.empty()) return Error{ErrorCode::ParseError, "geometry cache: no levels of detail"};
    return c;
}

json fingerprintJson(const Definition& d) {
    json j;
    j["faces"] = d.topology->faces().size();
    j["edges"] = d.topology->edges().size();
    j["vertices"] = d.topology->vertices().size();
    const kernel::Shape s(d.shape);
    if (auto a = s.surfaceProperties()) j["area"] = a.value().area;
    if (auto v = s.volumeProperties()) j["volume"] = v.value().volume;
    if (auto b = s.boundingBox())
        j["box"] = {b.value().min[0], b.value().min[1], b.value().min[2],
                    b.value().max[0], b.value().max[1], b.value().max[2]};
    return j;
}

// Пусто — геометрия совпадает с сохранённой; иначе — описание первого различия.
std::string fingerprintDifference(const json& saved, const json& current) {
    for (const char* k : {"faces", "edges", "vertices"})
        if (saved.value(k, -1LL) != current.value(k, -1LL))
            return std::string(k) + " " + std::to_string(saved.value(k, -1LL)) + " -> " +
                   std::to_string(current.value(k, -1LL));
    double scale = 1.0;
    if (saved.contains("box")) {
        const auto& b = saved.at("box");
        scale = std::max(1.0, std::hypot(b[3].get<double>() - b[0].get<double>(), b[4].get<double>() - b[1].get<double>(),
                                         b[5].get<double>() - b[2].get<double>()));
    }
    for (const char* k : {"area", "volume"}) {
        if (saved.contains(k) != current.contains(k)) return std::string(k) + " appeared or disappeared";
        if (!saved.contains(k)) continue;
        const double a = saved.at(k).get<double>(), b = current.at(k).get<double>();
        if (std::abs(a - b) > kFingerprintTolerance * std::max(1.0, std::abs(a))) {
            std::ostringstream s;
            s << k << " " << a << " -> " << b;
            return s.str();
        }
    }
    if (saved.contains("box") && current.contains("box"))
        for (int i = 0; i < 6; ++i)
            if (std::abs(saved.at("box")[i].get<double>() - current.at("box")[i].get<double>()) >
                kFingerprintTolerance * scale)
                return "bounding box changed";
    return {};
}

double modelScale(const TopoDS_Shape& shape) {
    auto b = kernel::Shape(shape).boundingBox();
    if (!b) return 1.0;
    const auto& x = b.value();
    const double d = std::hypot(x.max[0] - x.min[0], x.max[1] - x.min[1], x.max[2] - x.min[2]);
    return d > 0.0 ? d : 1.0;
}

std::shared_ptr<const kernel::TopologyIndex> topologyOf(const TopoDS_Shape& shape) {
    auto index = kernel::TopologyIndex::build(kernel::Shape(shape));
    if (!index) bad("cannot index part shape: " + index.error().message);
    return std::make_shared<const kernel::TopologyIndex>(std::move(index).value());
}

// ---------------------------------------------------------------- пути источников

}  // namespace

namespace detail {

std::string joinSource(const std::string& dir, const std::string& source) {
    if (dir.empty() || source.empty()) return source;
    const std::filesystem::path p(source);
    if (p.is_absolute()) return source;
    return (std::filesystem::path(dir) / p).lexically_normal().generic_string();
}

std::string directoryOf(const std::string& source) {
    return std::filesystem::path(source).parent_path().generic_string();
}

std::string geometryFingerprint(const TopoDS_Shape& shape, const kernel::TopologyIndex& topology) {
    Definition d;
    d.shape = shape;
    d.topology = std::make_shared<const kernel::TopologyIndex>(topology);
    return fingerprintJson(d).dump();
}

std::string geometryFingerprintDifference(const std::string& saved, const std::string& current) {
    const json a = json::parse(saved, nullptr, false), b = json::parse(current, nullptr, false);
    if (a.is_discarded() || b.is_discarded()) return "fingerprint is not readable";
    return fingerprintDifference(a, b);
}

// Цепочка загружаемых внешних подсборок (пути относительно документа верхнего уровня).
thread_local std::vector<std::string> g_loadStack;
thread_local std::string g_loadPrefix;

LoadOptions nestedOptions(const LoadOptions& outer, const std::string& dir) {
    LoadOptions o;
    if (outer.parts) o.parts = [p = outer.parts, dir](const std::string& s) { return p(joinSource(dir, s)); };
    if (outer.assemblies)
        o.assemblies = [a = outer.assemblies, dir](const std::string& s) { return a(joinSource(dir, s)); };
    if (outer.partText) o.partText = [p = outer.partText, dir](const std::string& s) { return p(joinSource(dir, s)); };
    return o;
}

// Документ внешней подсборки по источнику «<путь>[#<исполнение>]»: с исполнением — оно
// активируется в загруженном документе (подстановка и решение его сопряжений).
Result<LoadedAssembly> loadExternal(const std::string& sourceWithConfiguration, const LoadOptions& options) {
    if (!options.assemblies) return Error{ErrorCode::InvalidInput, "no reader for subassembly documents"};
    const auto [source, configuration] = splitConfigurationSource(sourceWithConfiguration);
    const std::string key = joinSource(g_loadPrefix, source);
    if (std::find(g_loadStack.begin(), g_loadStack.end(), key) != g_loadStack.end()) {
        std::string chain;
        for (const std::string& s : g_loadStack) chain += s + " -> ";
        return Error{ErrorCode::InvalidInput, "cycle of external subassemblies: " + chain + key};
    }
    auto text = options.assemblies(source);
    if (!text) return Error{text.error().code, "cannot read subassembly '" + source + "': " + text.error().message};
    const std::string savedPrefix = g_loadPrefix;
    g_loadStack.push_back(key);
    g_loadPrefix = directoryOf(key);
    const std::uint64_t hash = sourceTextHash(text.value());
    auto loaded = AssemblyDocument::fromJson(text.value(), nestedOptions(options, directoryOf(source)));
    if (!loaded) {
        g_loadStack.pop_back();
        g_loadPrefix = savedPrefix;
        return Error{loaded.error().code, "subassembly '" + source + "': " + loaded.error().message};
    }
    if (!configuration.empty()) {
        auto a = loaded.value().document.activateConfiguration(configuration, nestedOptions(options, directoryOf(source)));
        if (!a) {
            g_loadStack.pop_back();
            g_loadPrefix = savedPrefix;
            return Error{a.error().code, "subassembly '" + source + "', configuration '" + configuration +
                                             "': " + a.error().message};
        }
    }
    g_loadStack.pop_back();
    g_loadPrefix = savedPrefix;
    loaded.value().sourceHash = hash;
    return loaded;
}

}  // namespace detail

using detail::directoryOf;
using detail::joinSource;
using detail::loadExternal;
using detail::nestedOptions;

Result<std::shared_ptr<const DeferredGeometry::Parsed>> DeferredGeometry::parse() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (parsed_) return parsed_;
    try {
        auto shape = kernel::readBrepBinary(base64Decode(brep_));
        if (!shape) return Error{shape.error().code, "embedded BRep: " + shape.error().message};
        auto parsed = std::make_shared<Parsed>();
        parsed->shape = shape.value().occt();
        if (!elementMap_.empty()) {
            auto map = elementMapFrom(json::parse(elementMap_), parsed->shape);
            if (map) parsed->elementMap = std::make_shared<const modeling::NamedShape>(std::move(map).value());
        }
        parsed_ = std::move(parsed);
        return parsed_;
    } catch (const std::exception& e) {
        return Error{ErrorCode::ParseError, std::string("embedded BRep: ") + e.what()};
    }
}

std::uint64_t sourceTextHash(std::string_view text) noexcept {
    std::uint64_t h = 1469598103934665603ull;
    for (const char ch : text) {
        h ^= static_cast<unsigned char>(ch);
        h *= 1099511628211ull;
    }
    return h;
}

const char* toString(ExternalSourceState state) noexcept {
    switch (state) {
        case ExternalSourceState::Unchanged: return "Unchanged";
        case ExternalSourceState::Changed: return "Changed";
        case ExternalSourceState::LocalEdits: return "LocalEdits";
        case ExternalSourceState::Conflict: return "Conflict";
        case ExternalSourceState::Missing: return "Missing";
    }
    return "Unknown";
}

Result<TopoDS_Shape> canonicalPartShape(const TopoDS_Shape& shape) {
    auto bytes = canonicalBrep(shape);
    if (!bytes) return bytes.error();
    auto read = kernel::readBrepBinary(bytes.value());
    if (!read) return read.error();
    return read.value().occt();
}

const char* toString(SourceStatus status) noexcept {
    switch (status) {
        case SourceStatus::Embedded: return "Embedded";
        case SourceStatus::Loaded: return "Loaded";
        case SourceStatus::Changed: return "Changed";
        case SourceStatus::MissingEmbedded: return "MissingEmbedded";
        case SourceStatus::Missing: return "Missing";
        case SourceStatus::AssemblyLoaded: return "AssemblyLoaded";
        case SourceStatus::AssemblyMissing: return "AssemblyMissing";
    }
    return "Unknown";
}

const char* toString(MateOutcome outcome) noexcept {
    switch (outcome) {
        case MateOutcome::Kept: return "Kept";
        case MateOutcome::Remapped: return "Remapped";
        case MateOutcome::Broken: return "Broken";
    }
    return "Unknown";
}

// ---------------------------------------------------------------- внешние подсборки

Status AssemblyDocument::mergeExternal(DefinitionId target, const AssemblyDocument& sub, const std::string& subSource) {
    return mergeExternalImpl(target, sub, subSource, false, nullptr);
}

// reuseIds — перечитывание состава: вхождения target, оставшиеся в sub (по sourceId), сохраняют ID.
// shareParts — sub получен от встроенной подсборки: её детали остаются теми же определениями.
Status AssemblyDocument::mergeExternalImpl(DefinitionId target, const AssemblyDocument& sub, const std::string& subSource,
                                           bool reuseIds, const SubassemblyOrigin* shareParts) {
    const std::string dir = directoryOf(subSource);
    std::vector<DefinitionId> map(sub.definitions_.size(), 0);
    map[0] = target;
    std::map<OccurrenceId, OccurrenceId> reuse;  // sourceId → ID вхождения target
    if (reuseIds) {
        for (const Occurrence& o : definitions_[target].occurrences) reuse[o.sourceId.value_or(o.id)] = o.id;
        definitions_[target].occurrences.clear();
        definitions_[target].mates.clear();
    }
    for (std::size_t i = 1; i < sub.definitions_.size(); ++i) {
        const Definition& sd = sub.definitions_[i];
        if (sd.removed) continue;
        if (shareParts && sd.kind == DefinitionKind::Part && i < shareParts->parentDefinition.size() &&
            shareParts->parentDefinition[i]) {
            map[i] = *shareParts->parentDefinition[i];
            continue;
        }
        const std::string source = joinSource(dir, sd.source);
        if (sd.kind == DefinitionKind::Part && !source.empty()) {
            // Деталь из того же файла уже есть в документе — одно определение (BOM, замена).
            auto same = std::find_if(definitions_.begin(), definitions_.end(), [&](const Definition& d) {
                return d.kind == DefinitionKind::Part && d.source == source;
            });
            if (same != definitions_.end()) {
                map[i] = same->id;
                continue;
            }
        }
        Definition d = sd;
        d.id = static_cast<DefinitionId>(definitions_.size());
        d.source = source;
        d.external = true;
        d.occurrences.clear();
        d.mates.clear();  // сопряжения переносятся ниже с новыми номерами вхождений
        d.patterns.clear();
        d.configurations.reset();
        d.variant.reset();
        d.sourceHash = 0;
        map[i] = d.id;
        definitions_.push_back(std::move(d));
    }
    std::map<OccurrenceId, OccurrenceId> idMap;  // вхождение файла подсборки → вхождение документа
    for (std::size_t i = 0; i < sub.definitions_.size(); ++i) {
        if (sub.definitions_[i].kind != DefinitionKind::Assembly) continue;
        for (const Occurrence& so : sub.definitions_[i].occurrences) {
            Occurrence o;
            const auto reused = i == 0 ? reuse.find(so.sourceId.value_or(so.id)) : reuse.end();
            o.id = reused != reuse.end() ? reused->second : nextOccurrence_++;
            idMap[so.id] = o.id;
            o.name = so.name;
            o.definition = map[so.definition];
            o.placement = so.placement;
            o.color = so.color;
            o.suppressed = so.suppressed;
            o.designation = so.designation;
            o.sourceId = so.sourceId.value_or(so.id);
            definitions_[map[i]].occurrences.push_back(std::move(o));
        }
    }
    // Гибкие вхождения состава: флаг и положения их деталей переносятся (ключи — по новым ID), иначе
    // детали вложенной гибкой подсборки вернулись бы в положения определения. Решаются такие
    // вхождения только в документе-источнике (в этом документе они вложены), здесь положения хранятся.
    for (std::size_t i = 0; i < sub.definitions_.size(); ++i) {
        if (sub.definitions_[i].kind != DefinitionKind::Assembly) continue;
        for (const Occurrence& so : sub.definitions_[i].occurrences) {
            if (!so.flexible) continue;
            auto self = idMap.find(so.id);
            if (self == idMap.end()) continue;
            Occurrence* o = findOccurrenceMutable(self->second);
            if (!o || definitions_[o->definition].kind != DefinitionKind::Assembly) continue;
            o->flexible = true;
            for (const auto& [key, pose] : so.flexComponents) {
                OccurrencePath mapped;
                bool known = true;
                for (OccurrenceId id : key) {
                    auto it = idMap.find(id);
                    if (it == idMap.end()) known = false;
                    else mapped.push_back(it->second);
                }
                if (known) o->flexComponents[std::move(mapped)] = pose;
            }
            syncFlexible(*o);
        }
    }
    // Сопряжения подсборки (её файла и вложенных определений) — сопряжения определения: решаются,
    // когда вхождение подсборки гибкое. Только для чтения, в файл документа не пишутся.
    auto importMates = [&](const std::vector<DocumentMate>& from, DefinitionId into) {
        for (const DocumentMate& sm : from) {
            DocumentMate m = sm;
            bool known = true;
            for (std::size_t side = 0; side < m.spec.sideCount(); ++side) {
                GeometryRef* r = &m.spec.side(side);
                r->instance.reset();
                for (OccurrenceId& id : r->path) {
                    auto it = idMap.find(id);
                    if (it == idMap.end()) known = false;
                    else id = it->second;
                }
            }
            if (!known) continue;
            for (BoundElement& b : m.bound)
                if (b.definition < map.size()) b.definition = map[b.definition];
            for (BoundElement& b : m.extraBound)
                if (b.definition < map.size()) b.definition = map[b.definition];
            m.id = nextExternalMate_++;
            definitions_[into].mates.push_back(std::move(m));
        }
    };
    importMates(sub.mates_, target);
    for (std::size_t i = 1; i < sub.definitions_.size(); ++i)
        if (sub.definitions_[i].kind == DefinitionKind::Assembly && !sub.definitions_[i].mates.empty() &&
            map[i] != target && definitions_[map[i]].external)
            importMates(sub.definitions_[i].mates, map[i]);
    ReplaceReport ignored;
    revalidateList(definitions_[target].mates, ignored);
    for (std::size_t i = 1; i < sub.definitions_.size(); ++i)
        if (sub.definitions_[i].kind == DefinitionKind::Assembly && map[i] != target && definitions_[map[i]].external)
            revalidateList(definitions_[map[i]].mates, ignored);
    return std::monostate{};
}

Result<DefinitionId> AssemblyDocument::addSubassemblyFromSource(std::string name, std::string source,
                                                                const LoadOptions& options, PartProperties properties) {
    if (source.empty()) return Error{ErrorCode::InvalidInput, "subassembly source is empty"};
    auto loaded = loadExternal(source, effectiveOptions(options));
    if (!loaded) return loaded.error();
    const AssemblyDocument& sub = loaded.value().document;
    if (properties.designation.empty() && properties.name.empty() && properties.material.empty() &&
        !properties.density)
        properties = sub.configurationProperties();
    auto id = addSubassembly(name.empty() ? sub.name() : std::move(name), std::move(properties));
    if (!id) return id;
    definitions_[id.value()].source = source;
    definitions_[id.value()].color = sub.definitions_[0].color;
    if (auto m = mergeExternal(id.value(), sub, source); !m) return m.error();
    definitions_[id.value()].sourceHash = loaded.value().sourceHash;
    return id;
}

Result<ReplaceReport> AssemblyDocument::setOccurrenceConfiguration(OccurrenceId id, const std::string& configuration,
                                                                 const LoadOptions& options) {
    if (auto e = checkEditable(id); !e) return e.error();
    const Occurrence* o = findOccurrence(id);
    if (definitions_[o->definition].kind == DefinitionKind::Part)
        return setOccurrenceConfiguration(id, configuration, options.parts);
    if (o->pattern) return Error{ErrorCode::InvalidInput, "occurrence " + std::to_string(id) + " is a pattern instance; set the configuration of the seed"};
    const Definition& old = definitions_[o->definition];
    if (old.source.empty() && (!old.external || old.variant)) return setEmbeddedConfiguration(id, configuration, options);
    if (old.source.empty() || old.external)
        return Error{ErrorCode::InvalidInput, "occurrence " + std::to_string(id) +
                                                  " is a subassembly without a source document: configurations need one"};
    const std::string path = splitConfigurationSource(old.source).first;
    const std::string source = configurationSource(path, configuration);
    if (source == old.source) return ReplaceReport{};
    std::optional<DefinitionId> target;
    for (const Definition& d : definitions_)
        if (d.kind == DefinitionKind::Assembly && d.source == source && !d.external) target = d.id;
    if (!target) {
        auto loaded = loadExternal(source, effectiveOptions(options));
        if (!loaded) return loaded.error();
        const AssemblyDocument& sub = loaded.value().document;
        // Свойства исполнения подсборки (обозначение и наименование строки её таблицы) поверх
        // свойств прежнего определения; материал и плотность сборки — прежние.
        PartProperties props = old.properties;
        const PartProperties from = configuration.empty() ? sub.definitions_[0].properties : sub.configurationProperties();
        if (!from.designation.empty()) props.designation = from.designation;
        if (!from.name.empty()) props.name = from.name;
        std::string name = splitConfigurationSource(old.name).first;
        if (!configuration.empty()) name += "#" + configuration;
        const std::optional<kernel::AssemblyColor> color = old.color;
        auto added = addSubassembly(std::move(name), std::move(props));
        if (!added) return added.error();
        definitions_[added.value()].source = source;
        definitions_[added.value()].color = color;
        if (auto m = mergeExternal(added.value(), sub, source); !m) return m.error();
        definitions_[added.value()].sourceHash = loaded.value().sourceHash;
        target = added.value();
    }
    // Ссылки сопряжений внутрь подсборки — на вхождения нового состава (по ID в файле).
    for (DocumentMate& m : mates_)
        for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
            GeometryRef* r = &m.spec.side(k);
            if (r->path.size() > 1 && r->path[0] == id)
                if (auto p = remapPathInto(r->path, *target)) r->path = std::move(*p);
        }
    for (ComponentPattern& p : patterns_)
        if (auto* f = std::get_if<FeaturePatternSpec>(&p.spec))
            if (f->seedHole.path.size() > 1 && f->seedHole.path[0] == id)
                if (auto np = remapPathInto(f->seedHole.path, *target)) f->seedHole.path = std::move(*np);
    return replaceOccurrenceDefinition(id, *target);
}

// ---------------------------------------------------------------- сохранение

Result<std::string> AssemblyDocument::toJson(const SaveOptions& options) const {
    try {
        // Определения, достижимые без захода внутрь внешних подсборок.
        std::set<DefinitionId> reachable;
        std::function<void(DefinitionId)> visit = [&](DefinitionId id) {
            if (!reachable.insert(id).second) return;
            if (isReadOnlyAssembly(id)) return;
            for (const Occurrence& o : definitions_[id].occurrences) visit(o.definition);
        };
        visit(root());

        // Локальный ID вхождения в пути: в составе внешней подсборки — ID из её файла.
        auto localId = [&](OccurrenceId id) -> OccurrenceId {
            const Occurrence* o = findOccurrence(id);
            return o && o->sourceId ? *o->sourceId : id;
        };
        auto refJson = [&](const GeometryRef& r) {
            json path = json::array();
            for (std::size_t k = 0; k < r.path.size(); ++k) path.push_back(k == 0 ? r.path[0] : localId(r.path[k]));
            json j = {{"path", path}, {"kind", modeling::toString(r.element.kind)}, {"use", toString(r.use)}};
            if (r.element.index) j["index"] = *r.element.index;
            if (!r.element.name.empty()) j["name"] = r.element.name;
            // Ссылка через экземпляр массива — по ключу (path[0] — его вхождение при сохранении).
            if (r.instance) j["instance"] = {{"pattern", r.instance->pattern}, {"key", r.instance->key}};
            return j;
        };
        auto boundJson = [](const BoundElement& b) {
            return json{{"index", b.index}, {"signature", signatureJson(b.signature)}};
        };
        auto occurrenceJson = [&](const Occurrence& o) {
            json j = {{"id", o.id},           {"name", o.name},       {"definition", o.definition},
                      {"placement", placementJson(o.placement)},     {"fixed", o.fixed},
                      {"color", colorJson(o.color)}, {"suppressed", o.suppressed}, {"designation", o.designation}};
            if (o.pattern) j["pattern"] = *o.pattern;
            if (o.flexible) {
                // Гибкая подсборка (v7): положения и фиксация деталей этого вхождения, полный состав.
                j["flexible"] = true;
                json flex = json::array();
                for (const auto& [path, pose] : flexiblePoseList(o, false)) {
                    json p = json::array();
                    for (std::size_t k = 0; k < path.size(); ++k) p.push_back(k == 0 ? path[0] : localId(path[k]));
                    flex.push_back({{"path", std::move(p)}, {"placement", placementJson(pose.placement)}, {"fixed", pose.fixed}});
                }
                j["flex"] = std::move(flex);
            }
            return j;
        };
        auto mateJson = [&](const DocumentMate& m) {
            json j = {{"id", m.id},
                      {"type", toString(m.spec.type)},
                      {"name", m.spec.name},
                      {"a", refJson(m.spec.a)},
                      {"b", refJson(m.spec.b)},
                      {"value", m.spec.value},
                      {"alignment", alignmentName(m.spec.alignment)},
                      {"internalTangency", m.spec.internalTangency},
                      {"suppressed", m.suppressed},
                      {"bound", json::array({boundJson(m.bound[0]), boundJson(m.bound[1])})}};
            // v6: сопряжения уровня 2. Поля пишутся только когда задействованы.
            if (m.spec.type == MateType::LimitDistance || m.spec.type == MateType::LimitAngle ||
                m.spec.type == MateType::Hinge || m.spec.type == MateType::Path)
                j["valueMax"] = m.spec.valueMax;
            // v11: механические сопряжения.
            if (m.spec.leftHanded) j["leftHanded"] = true;
            if (m.spec.followTangent) j["followTangent"] = true;
            if (!m.mechPhase.empty()) j["mechPhase"] = m.mechPhase;
            if (m.spec.lockRotation) j["lockRotation"] = true;
            if (m.lockPhase) j["lockPhase"] = *m.lockPhase;
            if (!m.spec.extra.empty()) {
                json extra = json::array(), extraBound = json::array();
                for (std::size_t k = 0; k < m.spec.extra.size(); ++k) {
                    extra.push_back(refJson(m.spec.extra[k]));
                    extraBound.push_back(boundJson(m.extraBound[k]));
                }
                j["extra"] = std::move(extra);
                j["extraBound"] = std::move(extraBound);
            }
            if (m.rigidRelative) j["rigidRelative"] = placementJson(*m.rigidRelative);
            if (m.gearPhase) j["gearPhase"] = json::array({(*m.gearPhase)(0), (*m.gearPhase)(1)});
            if (m.broken()) j["broken"] = m.brokenReason;
            return j;
        };

        // Таблица исполнений: столбцы, строки, базовые значения и положения других исполнений
        // (положения деталей гибких подсборок — с формата v12; пути — локальные ID).
        auto configurationJson = [&](const AssemblyConfigurationTable& table, const std::vector<std::string>& base,
                                     const std::map<std::string, std::map<OccurrenceId, Transform>>& placementsOf,
                                     const std::map<std::string, std::map<OccurrenceId, std::map<OccurrencePath, FlexiblePose>>>& flexOf) {
            json cols = json::array();
            for (const AssemblyConfigurationColumn& c : table.columns) {
                json col{{"kind", toString(c.kind)}, {"target", c.target}};
                if (c.kind == AssemblyColumnKind::FeatureParameter) col["parameter"] = c.parameter;
                cols.push_back(std::move(col));
            }
            json rows = json::array();
            for (const AssemblyConfiguration& r : table.rows)
                rows.push_back({{"designation", r.designation}, {"name", r.name}, {"cells", r.cells}});
            std::set<std::string> keys;
            for (const auto& [designation, poses] : placementsOf) keys.insert(designation);
            for (const auto& [designation, poses] : flexOf) keys.insert(designation);
            json placements = json::array();
            for (const std::string& designation : keys) {
                if (designation == table.active) continue;  // положения активного — в вхождениях
                json list = json::array();
                if (auto it = placementsOf.find(designation); it != placementsOf.end())
                    for (const auto& [id, t] : it->second) list.push_back({{"occurrence", id}, {"placement", placementJson(t)}});
                json entry = {{"configuration", designation}, {"occurrences", std::move(list)}};
                json flex = json::array();
                if (auto it = flexOf.find(designation); it != flexOf.end())
                    for (const auto& [id, poses] : it->second)
                        for (const auto& [path, pose] : poses) {
                            json pj = json::array();
                            for (OccurrenceId k : path) pj.push_back(localId(k));
                            flex.push_back({{"occurrence", id}, {"path", std::move(pj)},
                                            {"placement", placementJson(pose.placement)}, {"fixed", pose.fixed}});
                        }
                if (!flex.empty()) entry["flex"] = std::move(flex);
                placements.push_back(std::move(entry));
            }
            return json{{"columns", std::move(cols)}, {"rows", std::move(rows)}, {"active", table.active},
                        {"base", base}, {"placements", std::move(placements)}};
        };

        auto patternJson = [&](const ComponentPattern& p) {
            json j = {{"id", p.id}, {"kind", toString(p.kind)}, {"seed", p.seed}, {"instances", p.instances},
                      {"keys", p.keys}};
            j["reference"] = p.reference ? json(*p.reference) : json(nullptr);
            const auto curveJson = [&](const PatternCurve& c) {
                json cj = json::object();
                json segs = json::array();
                for (const CurveSegment& sg : c.segments) {
                    if (sg.kind == CurveSegment::Kind::Line)
                        segs.push_back({{"kind", "line"}, {"p0", vec(sg.p0)}, {"p1", vec(sg.p1)}});
                    else
                        segs.push_back({{"kind", "arc"}, {"center", vec(sg.center)}, {"axis", vec(sg.axis)},
                                        {"start", vec(sg.p0)}, {"sweep", sg.sweep}});
                }
                cj["segments"] = std::move(segs);
                if (c.edge) cj["edge"] = refJson(*c.edge);
                if (c.normal) cj["normal"] = vec(*c.normal);
                return cj;
            };
            if (const auto* l = std::get_if<LinearPatternSpec>(&p.spec)) {
                j["spec"] = {{"direction", vec(l->direction)}, {"spacing", l->spacing},     {"count", l->count},
                             {"direction2", vec(l->direction2)}, {"spacing2", l->spacing2}, {"count2", l->count2}};
            } else if (const auto* c = std::get_if<CircularPatternSpec>(&p.spec)) {
                j["spec"] = {{"axisPoint", vec(c->axisPoint)}, {"axisDirection", vec(c->axisDirection)},
                             {"angleStep", c->angleStep},      {"count", c->count}};
            } else if (const auto* cv = std::get_if<CurvePatternSpec>(&p.spec)) {
                j["spec"] = {{"curve", curveJson(cv->curve)}, {"count", cv->count}, {"step", cv->step},
                             {"offset", cv->offset},          {"orient", cv->orient}};
            } else if (const auto* ch = std::get_if<ChainPatternSpec>(&p.spec)) {
                j["spec"] = {{"curve", curveJson(ch->curve)}, {"pitch", ch->pitch}, {"count", ch->count},
                             {"offset", ch->offset},          {"alternateAngle", ch->alternateAngle}};
            } else if (const auto* pt = std::get_if<PointsPatternSpec>(&p.spec)) {
                json pts = json::array();
                for (const PatternPoint& q : pt->points) {
                    json qj = {{"position", vec(q.position)}};
                    if (q.vertex) qj["vertex"] = refJson(*q.vertex);
                    pts.push_back(std::move(qj));
                }
                j["spec"] = {{"points", std::move(pts)}};
                if (pt->anchor) j["spec"]["anchor"] = vec(*pt->anchor);
            } else if (const auto* tb = std::get_if<TablePatternSpec>(&p.spec)) {
                json rows = json::array();
                for (const TableRow& r : tb->rows)
                    rows.push_back({{"key", r.key}, {"position", vec(r.position)}, {"rotation", vec(r.rotationDegrees)}});
                j["spec"] = {{"rows", std::move(rows)}};
                if (tb->anchor) j["spec"]["anchor"] = vec(*tb->anchor);
            } else {
                const auto& f = std::get<FeaturePatternSpec>(p.spec);
                j["spec"] = {{"seedHole", refJson(f.seedHole)}, {"tolerance", f.tolerance}};
                j["spec"]["radius"] = f.radius ? json(*f.radius) : json(nullptr);
                if (!f.partPattern.empty()) j["spec"]["partPattern"] = f.partPattern;
                if (p.holeBound) j["holeBound"] = boundJson(*p.holeBound);
            }
            if (!skipOf(p.spec).empty()) j["skip"] = skipOf(p.spec);
            return j;
        };

        json doc;
        doc["format"] = kFormatName;
        doc["version"] = kFormatVersion;
        doc["name"] = name();
        doc["properties"] = propertiesJson(definitions_[0].properties);
        doc["color"] = colorJson(definitions_[0].color);
        doc["next"] = {{"occurrence", nextOccurrence_}, {"mate", nextMate_}, {"pattern", nextPattern_}, {"referenceMesh", nextMesh_}};
        if (nextGenerator_ > 1) doc["next"]["generator"] = nextGenerator_;
        if (nextPipeRoute_ > 1) doc["next"]["pipeRoute"] = nextPipeRoute_;
        if (nextConnector_ > 1) doc["next"]["connector"] = nextConnector_;
        if (nextHarness_ > 1) doc["next"]["harness"] = nextHarness_;

        json defs = json::array();
        for (std::size_t i = 1; i < definitions_.size(); ++i) {
            const Definition& d = definitions_[i];
            if (d.removed) continue;
            if (d.external && !reachable.count(d.id)) continue;  // принадлежит файлу внешней подсборки
            json j = {{"id", d.id},
                      {"kind", d.kind == DefinitionKind::Part ? "part" : "assembly"},
                      {"name", d.name},
                      {"properties", propertiesJson(d.properties)},
                      {"color", colorJson(d.color)}};
            if (!d.source.empty()) j["source"] = d.source;
            // v36: FNV-1a of the source text the geometry was taken from (changes of the file are found by it).
            if (d.kind == DefinitionKind::Part && !d.source.empty() && d.sourceHash != 0)
                j["sourceHash"] = std::to_string(d.sourceHash);
            // v36: what a shrinkwrap shell was made from and its stamp (the stale shell is found by it).
            if (d.kind == DefinitionKind::Part && d.shrinkwrap)
                j["shrinkwrap"] = {{"source", d.shrinkwrap->source},
                                   {"minFeature", d.shrinkwrap->minFeature},
                                   {"removeInvisible", d.shrinkwrap->removeInvisible},
                                   {"stamp", std::to_string(d.shrinkwrap->stamp)},
                                   {"rules",
                                    {{"minSize", d.shrinkwrap->rules.minSize},
                                     {"fasteners", d.shrinkwrap->rules.excludeFasteners},
                                     {"internal", d.shrinkwrap->rules.excludeInternal},
                                     {"exclude", d.shrinkwrap->rules.exclude},
                                     {"keep", d.shrinkwrap->rules.keep}}}};
            if (d.frame) j["frame"] = {{"source", d.frame->source}, {"document", d.frame->document}};
            if (d.kind == DefinitionKind::Part) {
                j["revision"] = d.revision;
                if (d.skeleton) j["skeleton"] = true;
                if (d.skeleton && d.skeletonSize) j["skeletonSize"] = *d.skeletonSize;
                if (d.mirror) {
                    j["mirror"] = {{"source", d.mirror->source}, {"plane", d.mirror->plane}};
                    if (!d.mirror->document.empty()) j["mirror"]["document"] = d.mirror->document;
                }
                if (!d.mateReferences.empty()) {
                    json refs = json::array();
                    for (const PartMateReference& r : d.mateReferences)
                        refs.push_back({{"name", r.name}, {"kind", modeling::toString(r.kind)}, {"index", r.index},
                                        {"use", toString(r.use)}});
                    j["mateReferences"] = std::move(refs);
                }
                // v17: the document of a part made in the assembly (no source file) with its external references.
                if (d.source.empty() && d.partDocument) j["partDocument"] = *d.partDocument;
                // v21: the document of a part with a file that was edited in the context and is not saved to its file yet.
                if (!d.source.empty() && d.partDocument && splitConfigurationSource(d.source).second.empty()) {
                    const auto pending = pendingSources_.find(d.source);
                    if (pending != pendingSources_.end() && pending->second && (pending->second == d.partDocument || *pending->second == *d.partDocument))
                        j["pendingPartDocument"] = *d.partDocument;
                }
                if (!d.stock.empty()) {
                    json sp = json::array();
                    for (const StockPiece& p : d.stock)
                        sp.push_back({{"profile", p.profile}, {"length", p.length}, {"quantity", p.quantity}, {"linearMass", p.linearMass}});
                    j["stock"] = std::move(sp);
                }
                if (d.standard) {
                    const StandardSource& s = *d.standard;
                    j["standard"] = {{"table", s.table}, {"designation", s.designation}, {"tableVersion", s.tableVersion},
                                     {"digest", s.digest}};
                    if (s.length != 0.0) j["standard"]["length"] = s.length;
                    if (s.pitch != 0.0) j["standard"]["pitch"] = s.pitch;
                    if (s.chamfer != 0.0) j["standard"]["chamfer"] = s.chamfer;
                    if (s.execution != 0) j["standard"]["execution"] = s.execution;
                    if (!s.strengthClass.empty()) j["standard"]["strengthClass"] = s.strengthClass;
                }
                if (!d.partPatterns.empty()) {
                    json pp = json::array();
                    for (const PartFeaturePattern& p : d.partPatterns) {
                        json tr = json::array();
                        for (const Transform& t : p.transforms) tr.push_back(placementJson(t));
                        pp.push_back({{"feature", p.feature}, {"label", p.label}, {"type", p.type}, {"keys", p.keys},
                                      {"transforms", tr}});
                    }
                    j["partPatterns"] = std::move(pp);
                }
                json fc = json::array();
                for (const kernel::FaceColor& f : d.faceColors) fc.push_back({{"face", f.faceIndex}, {"color", colorJson(f.color)}});
                j["faceColors"] = std::move(fc);
                if (d.deferred) {
                    // Lightweight mode: the text of the file as it was read.
                    if (!d.deferred->fingerprintJson().empty()) j["fingerprint"] = json::parse(d.deferred->fingerprintJson());
                    if (options.embedGeometry && (options.embedSourcedGeometry || d.source.empty())) {
                        j["brep"] = d.deferred->brep();
                        if (!d.deferred->elementMapJson().empty()) j["elementMap"] = json::parse(d.deferred->elementMapJson());
                    }
                }
                if (options.geometryCache && !d.shape.IsNull()) geometryCache(d.id);
                if (d.cache && d.cache->revision == d.revision) j["cache"] = cacheJson(*d.cache);
                else if (options.geometryCache && d.deferred) {
                    if (auto c = geometryCache(d.id)) j["cache"] = cacheJson(*c);
                }
                if (!d.shape.IsNull()) {
                    j["fingerprint"] = fingerprintJson(d);
                    if (options.embedGeometry && (options.embedSourcedGeometry || d.source.empty())) {
                        auto bytes = canonicalBrep(d.shape);
                        if (!bytes) return Error{bytes.error().code, "part '" + d.name + "': " + bytes.error().message};
                        j["brep"] = base64Encode(bytes.value());
                        if (d.elementMap) j["elementMap"] = elementMapJson(*d.elementMap);
                    }
                }
            } else if (d.variant) {
                // Исполнение встроенной подсборки (v12): состав получается активацией исполнения.
                j["variantOf"] = {{"definition", d.variant->base}, {"designation", d.variant->designation}};
            } else if (!isReadOnlyAssembly(d.id) || d.source.empty()) {
                json occ = json::array();
                for (const Occurrence& o : d.occurrences) occ.push_back(occurrenceJson(o));
                j["occurrences"] = std::move(occ);
                if (!d.mates.empty()) {
                    json dm = json::array();
                    for (const DocumentMate& m : d.mates) dm.push_back(mateJson(m));
                    j["mates"] = std::move(dm);
                }
                if (!d.patterns.empty()) {
                    json dp = json::array();
                    for (const ComponentPattern& p : d.patterns) dp.push_back(patternJson(p));
                    j["patterns"] = std::move(dp);
                }
                if (d.configurations && !d.configurations->table.empty())
                    j["configurations"] = configurationJson(d.configurations->table, d.configurations->base,
                                                            d.configurations->placements, d.configurations->flexPlacements);
            }
            defs.push_back(std::move(j));
        }
        doc["definitions"] = std::move(defs);
        json top = json::array();
        for (const Occurrence& o : topLevel()) top.push_back(occurrenceJson(o));
        doc["occurrences"] = std::move(top);

        if (!representations_.empty()) {
            json list = json::array();
            for (const SimplifiedRepresentation& r : representations_)
                list.push_back({{"id", r.id},
                                {"name", r.name},
                                {"rules",
                                 {{"minSize", r.rules.minSize},
                                  {"fasteners", r.rules.excludeFasteners},
                                  {"internal", r.rules.excludeInternal},
                                  {"exclude", r.rules.exclude},
                                  {"keep", r.rules.keep}}}});
            doc["representations"] = std::move(list);
        }

        json mates = json::array();
        for (const DocumentMate& m : mates_) mates.push_back(mateJson(m));
        doc["mates"] = std::move(mates);
        if (!mateFolders_.empty()) {
            json folders = json::array();
            for (const MateFolder& f : mateFolders_) folders.push_back({{"id", f.id}, {"name", f.name}, {"mates", f.mates}});
            doc["mateFolders"] = std::move(folders);
        }

        json patterns = json::array();
        for (const ComponentPattern& p : patterns_) patterns.push_back(patternJson(p));
        doc["patterns"] = std::move(patterns);

        json views = json::array();
        for (const ExplodedView& v : views_) {
            json steps = json::array();
            for (const ExplodeStep& s : v.steps) {
                json step = {{"occurrences", s.occurrences}, {"direction", vec(s.direction)}, {"distance", s.distance}};
                if (s.kind != ExplodeKind::Linear) {
                    step["kind"] = toString(s.kind);
                    step["pivot"] = vec(s.pivot);
                    step["axis"] = vec(s.axis);
                    if (s.kind == ExplodeKind::Rotate) step["angle"] = s.angle;
                }
                if (!s.nested.empty()) {
                    json nested = json::array();
                    for (const OccurrencePath& path : s.nested) {
                        json p = json::array();
                        for (std::size_t k = 0; k < path.size(); ++k) p.push_back(k == 0 ? path[0] : localId(path[k]));
                        nested.push_back(std::move(p));
                    }
                    step["nested"] = std::move(nested);
                    if (s.frame == ExplodeFrame::Parent) step["frame"] = toString(s.frame);
                }
                if (s.kind == ExplodeKind::Radial && s.reference == ExplodeReference::MassCenter)
                    step["reference"] = toString(s.reference);
                steps.push_back(std::move(step));
            }
            json view = {{"name", v.name}, {"steps", std::move(steps)}};
            if (!v.sequential) view["sequential"] = false;
            if (!v.showLines) view["showLines"] = false;
            if (!(v.animation == ExplodeAnimation{}))
                view["animation"] = {{"duration", v.animation.duration}, {"easing", toString(v.animation.easing)}};
            views.push_back(std::move(view));
        }
        doc["explodedViews"] = std::move(views);

        // Display states (v20): independent of the configurations, stored by name.
        if (!displayStates_.empty()) {
            json states = json::array();
            for (const DisplayState& st : displayStates_) {
                json entries = json::array();
                for (const DisplayEntry& e : st.entries) {
                    json p = json::array();
                    for (std::size_t k = 0; k < e.path.size(); ++k) p.push_back(k == 0 ? e.path[0] : localId(e.path[k]));
                    json ej = {{"path", std::move(p)}};
                    if (e.visible) ej["visible"] = *e.visible;
                    if (e.color) ej["color"] = colorJson(e.color);
                    if (e.opacity) ej["opacity"] = *e.opacity;
                    if (e.style) ej["style"] = toString(*e.style);
                    entries.push_back(std::move(ej));
                }
                states.push_back({{"name", st.name}, {"entries", std::move(entries)}});
            }
            doc["displayStates"] = std::move(states);
            if (!activeDisplay_.empty()) doc["activeDisplayState"] = activeDisplay_;
        }

        if (!meshes_.empty()) {
            json meshes = json::array();
            for (const ReferenceMeshComponent& m : meshes_) {
                meshes.push_back({{"id", m.id},
                                  {"name", m.name},
                                  {"fileName", m.fileName},
                                  {"format", kernel::toString(m.format)},
                                  {"unit", m.unit},
                                  {"placement", placementJson(m.placement)},
                                  {"visible", m.visible},
                                  {"opacity", m.opacity},
                                  {"data", base64Encode(std::vector<std::uint8_t>(m.data->begin(), m.data->end()))}});
            }
            doc["referenceMeshes"] = std::move(meshes);
        }

        if (!(analysis_ == AnalysisSettings{})) {
            doc["analysis"] = {{"clearanceThreshold", analysis_.clearanceThreshold},
                               {"coaxialityTolerance", analysis_.coaxialityTolerance},
                               {"coaxialityAngle", analysis_.coaxialityAngle},
                               {"diameterTolerance", analysis_.diameterTolerance},
                               {"interferenceVolumeTolerance", analysis_.interferenceVolumeTolerance},
                               {"fastenerFilter", analysis_.fastenerFilter},
                               {"separateCoincidentFaces", analysis_.separateCoincidentFaces}};
        }
        if (!sensors_.empty()) {
            auto pathJson = [&](const OccurrencePath& p) {
                json path = json::array();
                for (std::size_t k = 0; k < p.size(); ++k) path.push_back(k == 0 ? p[0] : localId(p[k]));
                return path;
            };
            json arr = json::array();
            for (const AssemblySensor& e : sensors_) {
                json o = {{"id", e.id},   {"name", e.name},           {"kind", toString(e.kind)},
                          {"condition", toString(e.condition)},       {"threshold", e.threshold},
                          {"enabled", e.enabled}};
                if (e.condition == SensorCondition::OutsideRange) o["thresholdMax"] = e.thresholdMax;
                if (e.kind != SensorKind::Distance) {
                    json a = json::array();
                    for (const OccurrencePath& p : e.a) a.push_back(pathJson(p));
                    o["a"] = std::move(a);
                }
                if (e.kind == SensorKind::Clearance) {
                    json b = json::array();
                    for (const OccurrencePath& p : e.b) b.push_back(pathJson(p));
                    o["b"] = std::move(b);
                }
                if (e.kind == SensorKind::Distance) o["measurement"] = e.measurement;
                arr.push_back(std::move(o));
            }
            doc["sensors"] = std::move(arr);
        }
        if (!features_.empty() || !series_.empty()) {
            auto encode = [&](const OccurrencePath& path) {
                json out = json::array();
                for (std::size_t k = 0; k < path.size(); ++k) out.push_back(k == 0 ? path[0] : localId(path[k]));
                return out;
            };
            auto encodeList = [&](const std::vector<OccurrencePath>& paths) {
                json out = json::array();
                for (const OccurrencePath& path : paths) out.push_back(encode(path));
                return out;
            };
            auto placementOf = [&](const FeaturePlacement& pl) {
                json out{{"u", pl.u}, {"v", pl.v}, {"origin", vec(pl.origin)}, {"normal", vec(pl.normal)}, {"x", vec(pl.xAxis)}};
                if (pl.face) out["face"] = refJson(*pl.face);
                return out;
            };
            json features = json::array();
            for (const AssemblyFeature& f : features_) {
                json edges = json::array();
                for (const GeometryRef& e : f.edges) edges.push_back(refJson(e));
                features.push_back({{"id", f.id},
                                    {"name", f.name},
                                    {"kind", toString(f.kind)},
                                    {"suppressed", f.suppressed},
                                    {"targets", encodeList(f.targets)},
                                    {"placement", placementOf(f.placement)},
                                    {"profile", f.profile == CutProfile::Circle   ? "circle"
                                                : f.profile == CutProfile::Sketch ? "sketch"
                                                                                  : "rectangle"},
                                    {"width", f.width},
                                    {"height", f.height},
                                    {"diameter", f.diameter},
                                    {"depth", f.depth},
                                    {"holeType", f.holeType == AssemblyHoleType::Counterbore   ? "counterbore"
                                                 : f.holeType == AssemblyHoleType::Countersink ? "countersink"
                                                                                               : "simple"},
                                    {"headDiameter", f.headDiameter},
                                    {"headDepth", f.headDepth},
                                    {"headAngle", f.headAngle},
                                    {"edges", std::move(edges)},
                                    {"radius", f.radius},
                                    {"distance", f.distance}});
                if (f.sketch) features.back()["sketch"] = json::parse(modeling::sketchDataToJson(*f.sketch));
            }
            if (!features_.empty()) doc["assemblyFeatures"] = std::move(features);
            json series = json::array();
            for (const HoleSeries& h : series_) {
                json members = json::array();
                for (const HoleSeriesMember& m : h.members)
                    members.push_back({{"path", encode(m.path)},
                                       {"role", m.role == SeriesHoleRole::Tapped ? "tapped" : "clearance"},
                                       {"feature", m.featureId},
                                       {"stamp", m.stamp}});
                json o{{"id", h.id},
                       {"name", h.spec.name},
                       {"thread", h.spec.thread},
                       {"pitch", h.spec.pitch},
                       {"standard", h.spec.standard},
                       {"row", h.spec.row},
                       {"tappedLast", h.spec.tappedLast},
                       {"threadDepth", h.spec.threadDepth},
                       {"start", placementOf(h.spec.start)},
                       {"parts", encodeList(h.spec.parts)},
                       {"members", std::move(members)},
                       {"autoUpdate", h.autoUpdate}};
                if (h.fastener) {
                    const SeriesFastener& x = *h.fastener;
                    o["fastener"] = {{"screw", x.screwStandard},
                                     {"nut", x.nutStandard},
                                     {"headWasher", x.headWasherStandard},
                                     {"nutWasher", x.nutWasherStandard},
                                     {"protrusionPitches", x.protrusionPitches},
                                     {"engagement", x.engagement},
                                     {"strengthClass", x.strengthClass},
                                     {"length", x.length},
                                     {"occurrences", x.occurrences}};
                }
                series.push_back(std::move(o));
            }
            if (!series_.empty()) doc["holeSeries"] = std::move(series);
        }
        if (strictPublications_) doc["strictPublications"] = true;
        if (layout_) {
            auto sketch = modeling::sketchDataToJson(layout_->data);
            json layout{{"sketch", json::parse(sketch)}, {"thickness", layout_->thickness}};
            json parts = json::array();
            for (const LayoutBlockPart& p : layout_->parts) parts.push_back({{"block", p.block}, {"definition", p.definition}});
            json bindings = json::array();
            for (const LayoutBinding& b : layout_->bindings) {
                json item{{"instance", b.instance}, {"occurrence", b.occurrence}, {"level", b.level}};
                if (!b.path.empty()) item["path"] = b.path;
                bindings.push_back(std::move(item));
            }
            layout["parts"] = std::move(parts);
            layout["bindings"] = std::move(bindings);
            doc["layout"] = std::move(layout);
        }
        if (const std::vector<GeneratorRecord> records = generators(); !records.empty()) {
            json list = json::array();
            for (const GeneratorRecord& g : records) {
                list.push_back({{"id", g.id}, {"kind", g.kind}, {"name", g.name}, {"occurrence", g.occurrence}, {"params", json::parse(g.params)}});
                if (!g.owned.empty()) list.back()["owned"] = json::parse(g.owned);
            }
            doc["generators"] = std::move(list);
        }
        if (const std::vector<PipeRouteRecord> routes = pipeRoutes(); !routes.empty()) {
            json list = json::array();
            for (const PipeRouteRecord& r : routes)
                list.push_back({{"id", r.id}, {"name", r.name}, {"occurrence", r.occurrence}, {"params", json::parse(r.params)}});
            doc["pipeRoutes"] = std::move(list);
        }
        if (const std::vector<ConnectorRecord> records = connectors(); !records.empty()) {
            json list = json::array();
            for (const ConnectorRecord& r : records)
                list.push_back({{"id", r.id}, {"name", r.name}, {"type", r.type}, {"occurrence", r.occurrence}});
            doc["connectors"] = std::move(list);
        }
        if (const std::vector<HarnessRecord> records = harnesses(); !records.empty()) {
            json list = json::array();
            for (const HarnessRecord& r : records)
                list.push_back({{"id", r.id}, {"name", r.name}, {"occurrence", r.occurrence}, {"params", json::parse(r.params)}});
            doc["harnesses"] = std::move(list);
        }
        if (!toleranceChains_.empty()) {
            auto toleranceJson = [](const ChainTolerance& t) {
                json o = {{"kind", t.kind == ChainToleranceKind::Class    ? "class"
                                   : t.kind == ChainToleranceKind::Limits ? "limits"
                                   : t.kind == ChainToleranceKind::Contact ? "contact"
                                                                           : "none"}};
                if (t.kind == ChainToleranceKind::Class) o["class"] = t.cls;
                if (t.kind == ChainToleranceKind::Limits) o["upper"] = t.upper, o["lower"] = t.lower;
                return o;
            };
            json list = json::array();
            for (const ToleranceChain& c : toleranceChains_) {
                json links = json::array();
                for (const ChainLink& l : c.links) {
                    json o = {{"name", l.name},
                              {"kind", l.kind == ChainLinkKind::Mate ? "mate" : l.kind == ChainLinkKind::Part ? "part" : "manual"},
                              {"from", refJson(l.from)}, {"to", refJson(l.to)}, {"tolerance", toleranceJson(l.tolerance)},
                              {"lambda", l.law.lambda}, {"alpha", l.law.alpha}};
                    if (l.mate != 0) o["mate"] = l.mate;
                    if (!l.dimension.empty()) o["dimension"] = l.dimension;
                    if (l.angle) o["angle"] = toleranceJson(*l.angle);
                    links.push_back(std::move(o));
                }
                json o = {{"id", c.id}, {"name", c.name}, {"a", refJson(c.a)}, {"b", refJson(c.b)},
                          {"risk", c.risk}, {"links", std::move(links)}};
                if (c.required) o["required"] = {{"upper", c.required->upper}, {"lower", c.required->lower}};
                if (c.type != ChainType::Linear) o["type"] = toString(c.type);
                list.push_back(std::move(o));
            }
            doc["toleranceChains"] = std::move(list);
        }
        if (!dimensionTolerances_.empty()) {
            json list = json::array();
            for (const DimensionTolerance& d : dimensionTolerances_) {
                json o = {{"definition", d.definition}, {"dimension", d.dimension},
                          {"kind", d.tolerance.kind == ChainToleranceKind::Class    ? "class"
                                   : d.tolerance.kind == ChainToleranceKind::Limits ? "limits"
                                                                                    : "contact"}};
                if (d.tolerance.kind == ChainToleranceKind::Class) o["class"] = d.tolerance.cls;
                if (d.tolerance.kind == ChainToleranceKind::Limits)
                    o["upper"] = d.tolerance.upper, o["lower"] = d.tolerance.lower;
                list.push_back(std::move(o));
            }
            doc["dimensionTolerances"] = std::move(list);
        }
        if (!(visualization_ == VisualizationSettings{})) {
            doc["visualization"] = {{"mode", toString(visualization_.mode)},
                                    {"property", visualization_.property},
                                    {"descending", visualization_.descending}};
        }
        if (!(collision_ == CollisionSettings{})) {
            doc["collision"] = {{"mode", toString(collision_.mode)}, {"physical", collision_.physical}, {"sound", collision_.sound}};
        }
        if (!motors_.empty()) {
            json arr = json::array();
            for (const AssemblyMotor& e : motors_) {
                json law = {{"kind", toString(e.law.kind)}};
                if (e.law.kind == MotionLawKind::Constant) {
                    law["start"] = e.law.start;
                    law["speed"] = e.law.speed;
                } else if (e.law.kind == MotionLawKind::Table) {
                    json rows = json::array();
                    for (const MotionTablePoint& p : e.law.table) rows.push_back(json::array({p.time, p.value}));
                    law["table"] = std::move(rows);
                    law["smooth"] = e.law.smooth;
                } else {
                    law["expression"] = e.law.expression;
                }
                arr.push_back({{"id", e.id}, {"name", e.name}, {"mate", e.mate}, {"law", std::move(law)}, {"enabled", e.enabled}});
            }
            doc["motors"] = std::move(arr);
        }
        if (!(motionStudy_ == MotionStudySettings{})) {
            json probes = json::array();
            for (const MotionProbe& p : motionStudy_.probes) {
                json path = json::array();
                for (std::size_t k = 0; k < p.path.size(); ++k) path.push_back(k == 0 ? p.path[0] : localId(p.path[k]));
                probes.push_back({{"id", p.id}, {"name", p.name}, {"path", std::move(path)}, {"point", vec(p.point)}});
            }
            doc["motionStudy"] = {{"duration", motionStudy_.duration}, {"steps", motionStudy_.steps}, {"probes", std::move(probes)}};
        }
        if (!(animation_ == AssemblyAnimation{})) {
            json frames = json::array();
            for (const AnimationKeyframe& f : animation_.keyframes) {
                json o = {{"time", f.time}, {"label", f.label}, {"ease", toString(f.ease)}};
                if (!f.placements.empty()) {
                    json list = json::array();
                    for (const auto& [id, t] : f.placements) list.push_back({{"occurrence", id}, {"placement", placementJson(t)}});
                    o["placements"] = std::move(list);
                }
                if (!f.visibility.empty()) {
                    json list = json::array();
                    for (const auto& [id, v] : f.visibility) list.push_back({{"occurrence", id}, {"visible", v}});
                    o["visibility"] = std::move(list);
                }
                if (f.camera)
                    o["camera"] = {{"position", vec(f.camera->position)}, {"target", vec(f.camera->target)},
                                   {"up", vec(f.camera->up)}, {"fov", f.camera->fov}};
                if (f.explode) o["explode"] = {{"view", f.explode->view}, {"progress", f.explode->progress}};
                frames.push_back(std::move(o));
            }
            doc["animation"] = {{"fps", animation_.fps}, {"keyframes", std::move(frames)}};
        }
        if (!sections_.empty()) {
            json arr = json::array();
            for (const modeling::SavedSection& e : sections_) {
                arr.push_back({{"id", e.id}, {"name", e.name}, {"plane", modeling::toString(e.axis)},
                               {"offset", e.offset}, {"flip", e.flip}, {"visible", e.visible}});
            }
            doc["sections"] = std::move(arr);
        }
        if (!measurements_.empty()) {
            json arr = json::array();
            // Значение висячего измерения — последнее найденное.
            for (const AssemblyMeasurementInfo& i : measurements()) {
                const SavedAssemblyMeasurement& e = i.saved;
                json o = {{"id", e.id}, {"label", e.label}, {"type", modeling::toString(e.type)},
                          {"a", refJson(e.a)}, {"value", i.value}, {"unit", i.unit}};
                if (e.b) o["b"] = refJson(*e.b);
                arr.push_back(std::move(o));
            }
            doc["measurements"] = std::move(arr);
        }

        if (!configurations_.empty()) {
            const AssemblyConfigurationTable table = configurationTable();
            doc["configurations"] = configurationJson(table, configurationBase(), configurationPlacements_, configurationFlexPlacements_);
        }
        return doc.dump(options.indent);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception while saving: ") + e.what()};
    } catch (const json::exception& e) {
        return Error{ErrorCode::OperationFailed, std::string("JSON error while saving: ") + e.what()};
    }
}

// ---------------------------------------------------------------- загрузка

class JsonLoader {
public:
    explicit JsonLoader(const LoadOptions& options) : options_(options) {}

    Result<LoadedAssembly> load(std::string_view textIn) {
        json j;
        try {
            j = json::parse(textIn);
        } catch (const json::exception& e) {  // parse_error и out_of_range (переполнение числа: 1e999)
            return Error{ErrorCode::ParseError, std::string("assembly document is not JSON: ") + e.what()};
        }
        try {
            if (!j.is_object() || text(j, "format") != kFormatName)
                return Error{ErrorCode::ParseError, "not a bendcore assembly document (format != 'bendcore-assembly')"};
            const json& v = field(j, "version");
            if (!v.is_number_integer()) bad("version must be an integer");
            version_ = v.get<int>();
            if (version_ > AssemblyDocument::kFormatVersion)
                return Error{ErrorCode::Unsupported, "assembly document version " + std::to_string(version_) +
                                                         " is newer than supported " +
                                                         std::to_string(AssemblyDocument::kFormatVersion)};
            if (version_ < 1) bad("invalid version " + std::to_string(version_));
            LoadedAssembly out{AssemblyDocument(text(j, "name", "Assembly")), {}};
            doc_ = &out.document;
            report_ = &out.report;
            report_->fileVersion = version_;
            report_->migrated = version_ < AssemblyDocument::kFormatVersion;
            if (j.contains("properties")) doc_->definitions_[0].properties = propertiesFrom(j.at("properties"));
            if (j.contains("color")) doc_->definitions_[0].color = colorFrom(j.at("color"));
            readDefinitions(j);
            readExternals();
            readDefinitionData(j);
            readVariants();
            readFlexible();
            readMates(j);
            readPatterns(j);
            readViews(j);
            readDisplayStates(j);
            readMeshes(j);
            readSavedViews(j);
            readAnalysis(j);
            readSensors(j);
            readMotion(j);
            readLayout(j);
            readStrictPublications(j);
            readAssemblyFeatures(j);  // before the configurations: their columns name features
            readConfigurations(j);
            readRepresentations(j);
            readGenerators(j);
            readPipeRoutes(j);
            readHarnesses(j);
            readToleranceChains(j);
            finish();
            return out;
        } catch (const FormatError& e) {
            return Error{e.code, std::string("assembly document: ") + e.what()};
        } catch (const json::exception& e) {
            return Error{ErrorCode::ParseError, std::string("assembly document: ") + e.what()};
        } catch (const Standard_Failure& e) {
            return Error{ErrorCode::OperationFailed, std::string("OCCT exception while loading: ") + e.what()};
        }
    }

private:
    DefinitionId mapDefinition(const json& v) {
        const std::uint32_t saved = uid(v, "definition id");
        auto it = defMap_.find(saved);
        if (it == defMap_.end()) bad("unknown definition id " + std::to_string(saved));
        return it->second;
    }

    void loadPart(const json& d, Definition& def) {
        const std::uint32_t savedRevision = d.contains("revision") ? uid(d.at("revision"), "revision") : 0;
        // Массивы операций детали (для массивов компонентов «по массиву детали»); источник,
        // который загрузится, заменяет их своими.
        if (d.contains("partPatterns")) {
            for (const json& pj : d.at("partPatterns")) {
                PartFeaturePattern p;
                p.feature = text(pj, "feature");
                p.label = text(pj, "label");
                p.type = text(pj, "type");
                for (const json& k : field(pj, "keys")) p.keys.push_back(k.get<std::string>());
                for (const json& t : field(pj, "transforms")) p.transforms.push_back(placementFrom(t, version_));
                if (p.keys.size() != p.transforms.size())
                    bad("part '" + def.name + "': pattern '" + p.feature + "' has " + std::to_string(p.keys.size()) +
                        " keys for " + std::to_string(p.transforms.size()) + " transforms");
                def.partPatterns.push_back(std::move(p));
            }
        }
        if (d.contains("mateReferences")) {
            for (const json& rj : d.at("mateReferences")) {
                PartMateReference r;
                r.name = text(rj, "name");
                const auto kind = modeling::elementKindFromString(text(rj, "kind"));
                if (!kind || r.name.empty()) bad("part '" + def.name + "': invalid mate reference");
                r.kind = *kind;
                r.index = uid(field(rj, "index"), "mate reference index");
                const std::string use = text(rj, "use");
                if (use == "Axis") r.use = EntityUse::Axis;
                else if (use == "Point") r.use = EntityUse::Point;
                else if (use != "Auto" && !use.empty()) bad("part '" + def.name + "': unknown mate reference use '" + use + "'");
                def.mateReferences.push_back(std::move(r));
            }
        }
        if (d.contains("partDocument")) {
            if (version_ < 17) bad("part '" + def.name + "': partDocument needs format version 17");
            if (!d.at("partDocument").is_string()) bad("part '" + def.name + "': partDocument must be a string");
            def.partDocument = std::make_shared<const std::string>(d.at("partDocument").get<std::string>());
        }
        if (d.contains("mirror") && !d.at("mirror").is_null()) {
            const json& m = d.at("mirror");
            MirrorLink link;
            link.source = uid(field(m, "source"), "mirror source");
            link.plane = text(m, "plane");
            link.document = text(m, "document");
            if (link.plane != "YZ" && link.plane != "XZ" && link.plane != "XY")
                bad("part '" + def.name + "': mirror plane must be YZ, XZ or XY");
            def.mirror = std::move(link);
        }
        if (d.contains("skeleton")) {
            if (version_ < 22) bad("part '" + def.name + "': skeleton needs format version 22");
            if (!d.at("skeleton").is_boolean()) bad("part '" + def.name + "': skeleton must be a boolean");
            def.skeleton = d.at("skeleton").get<bool>();
        }
        if (d.contains("skeletonSize")) {
            if (version_ < 38) bad("part '" + def.name + "': skeletonSize needs format version 38");
            if (!def.skeleton) bad("part '" + def.name + "': skeletonSize belongs to a skeleton");
            const json& v = d.at("skeletonSize");
            if (!v.is_number() || !std::isfinite(v.get<double>()) || !(v.get<double>() > 0.0))
                bad("part '" + def.name + "': skeletonSize must be a positive number");
            def.skeletonSize = v.get<double>();
        }
        std::shared_ptr<GeometryCache> cache;
        if (d.contains("cache")) {
            if (version_ < 23) bad("part '" + def.name + "': cache needs format version 23");
            auto c = cacheFrom(d.at("cache"));
            if (!c) report_->warnings.push_back("part '" + def.name + "': " + c.error().message + " (cache ignored)");
            else cache = std::move(c).value();
        }
        std::uint64_t storedHash = 0;
        if (d.contains("sourceHash")) {
            if (version_ < 36) bad("part '" + def.name + "': sourceHash needs format version 36");
            if (!d.at("sourceHash").is_string()) bad("part '" + def.name + "': sourceHash must be a string");
            const std::string& hs = d.at("sourceHash").get<std::string>();
            if (hs.empty() || hs.size() > 20 || hs.find_first_not_of("0123456789") != std::string::npos)
                bad("part '" + def.name + "': sourceHash must be a decimal number");
            try {
                storedHash = std::stoull(hs);
            } catch (const std::exception&) {
                bad("part '" + def.name + "': sourceHash out of range");
            }
        }
        if (d.contains("shrinkwrap")) {
            if (version_ < 36) bad("part '" + def.name + "': shrinkwrap needs format version 36");
            const json& sw = d.at("shrinkwrap");
            if (!sw.is_object()) bad("part '" + def.name + "': shrinkwrap must be an object");
            ShrinkwrapRecord record;
            auto path = [&](const json& a, const char* what) {
                std::vector<std::uint32_t> out;
                if (!a.is_array() || a.empty()) bad(std::string("part '") + def.name + "': shrinkwrap " + what + " is a non-empty array of occurrence ids");
                for (const json& id : a) out.push_back(uid(id, "occurrence id"));
                return out;
            };
            auto paths = [&](const json& a, const char* what) {
                std::vector<std::vector<std::uint32_t>> out;
                if (!a.is_array()) bad(std::string("part '") + def.name + "': shrinkwrap " + what + " must be an array of occurrence paths");
                for (const json& p : a) out.push_back(path(p, what));
                return out;
            };
            record.source = path(field(sw, "source"), "source");
            record.minFeature = number(sw, "minFeature");
            record.removeInvisible = flag(sw, "removeInvisible");
            if (!std::isfinite(record.minFeature) || record.minFeature < 0.0)
                bad("part '" + def.name + "': shrinkwrap minFeature must be >= 0");
            const json& stamp = field(sw, "stamp");
            const std::string st = stamp.is_string() ? stamp.get<std::string>() : std::string();
            if (st.empty() || st.size() > 20 || st.find_first_not_of("0123456789") != std::string::npos)
                bad("part '" + def.name + "': shrinkwrap stamp must be a decimal string");
            try {
                record.stamp = std::stoull(st);
            } catch (const std::exception&) {
                bad("part '" + def.name + "': shrinkwrap stamp out of range");
            }
            const json& rules = field(sw, "rules");
            record.rules.minSize = number(rules, "minSize");
            record.rules.excludeFasteners = flag(rules, "fasteners");
            record.rules.excludeInternal = flag(rules, "internal");
            record.rules.exclude = paths(field(rules, "exclude"), "rules.exclude");
            record.rules.keep = paths(field(rules, "keep"), "rules.keep");
            if (!(record.rules.minSize >= 0.0)) bad("part '" + def.name + "': shrinkwrap rules.minSize must be >= 0");
            def.shrinkwrap = std::move(record);
        }
        if (options_.lightweight && cache && d.contains("brep") && !d.contains("pendingPartDocument") &&
            !def.skeleton) {
            // The source is not read in the lightweight mode: the hash of the file stays as it was saved.
            def.sourceHash = storedHash;
            def.deferred = std::make_shared<const DeferredGeometry>(
                text(d, "brep"), d.contains("elementMap") ? d.at("elementMap").dump() : std::string(),
                d.contains("fingerprint") ? d.at("fingerprint").dump() : std::string());
            cache->revision = savedRevision;
            def.revision = savedRevision;
            savedRevision_[def.id] = savedRevision;
            if (d.contains("faceColors")) {
                for (const json& f : d.at("faceColors")) {
                    const std::uint32_t face = uid(field(f, "face"), "face index");
                    auto c = colorFrom(field(f, "color"));
                    if (!c || face >= cache->properties.faces) bad("part '" + def.name + "': invalid face colour");
                    def.faceColors.push_back({face, *c});
                }
            }
            def.cache = std::move(cache);
            SourceDiagnostic lazy;
            lazy.definition = def.id;
            lazy.name = def.name;
            lazy.source = def.source;
            lazy.status = SourceStatus::Embedded;
            lazy.message = "lightweight: cached geometry, B-rep on demand";
            report_->sources.push_back(std::move(lazy));
            return;
        }
        TopoDS_Shape embedded;
        std::shared_ptr<const modeling::NamedShape> embeddedMap;
        if (d.contains("brep")) {
            const auto bytes = base64Decode(text(d, "brep"));
            auto shape = kernel::readBrepBinary(bytes);
            if (!shape) bad(shape.error().code, "part '" + def.name + "': embedded BRep: " + shape.error().message);
            embedded = shape.value().occt();
            if (d.contains("elementMap")) {
                auto map = elementMapFrom(d.at("elementMap"), embedded);
                if (map) embeddedMap = std::make_shared<const modeling::NamedShape>(std::move(map).value());
                else report_->warnings.push_back("part '" + def.name + "': element map ignored: " + map.error().message);
            }
        }
        SourceDiagnostic diag;
        diag.definition = def.id;
        diag.name = def.name;
        diag.source = def.source;
        bool changed = false;
        std::string sourceError;
        std::uint64_t readHash = 0;  // hash of the source text actually read
        if (!def.source.empty()) {
            Result<PartData> data = options_.parts ? options_.parts(def.source)
                                                   : Result<PartData>(Error{ErrorCode::InvalidInput, "no part resolver"});
            if (data) readHash = data.value().sourceHash;
            if (readHash == 0 && options_.partText) {
                if (auto t = options_.partText(splitConfigurationSource(def.source).first)) readHash = sourceTextHash(t.value());
            }
            if (d.contains("pendingPartDocument")) {
                // The unsaved document of the part (edited in the context): it replaces the file of the source.
                if (version_ < 21) bad("part '" + def.name + "': pendingPartDocument needs format version 21");
                if (!d.at("pendingPartDocument").is_string()) bad("part '" + def.name + "': pendingPartDocument must be a string");
                const std::string pendingText = d.at("pendingPartDocument").get<std::string>();
                auto parsed = modeling::PartDocument::fromJson(pendingText, modeling::partRegistry());
                if (!parsed) bad(parsed.error().code, "part '" + def.name + "': pendingPartDocument: " + parsed.error().message);
                auto built = partDataFromDocument(static_cast<const modeling::PartDocument&>(parsed.value()));
                if (!built) bad(built.error().code, "part '" + def.name + "': pendingPartDocument: " + built.error().message);
                built.value().document = std::make_shared<const std::string>(pendingText);
                doc_->pendingSources_[def.source] = built.value().document;
                data = std::move(built);
            }
            if (data && def.skeleton && def.skeletonSize && data.value().skeleton) {
                // The size is applied before the fingerprint is compared: a sized skeleton is not "changed".
                if (auto st = applySkeletonSize(data.value(), *def.skeletonSize); !st) {
                    sourceError = st.error().message;
                    data = Result<PartData>(st.error());
                }
            }
            if (data && checkShape(data.value())) {
                def.shape = data.value().shape;
                def.elementMap = data.value().elementMap;
                def.partPatterns = data.value().patterns;
                def.mateReferences = data.value().mateReferences;
                def.stock = data.value().stock;  // the current part, not the stored copy
                def.partDocument = data.value().document;
                def.skeleton = data.value().skeleton;
                def.topology = topologyOf(def.shape);
                const json now = fingerprintJson(def);
                const std::string diff = d.contains("fingerprint") ? fingerprintDifference(d.at("fingerprint"), now) : "";
                changed = !diff.empty();
                diag.status = changed ? SourceStatus::Changed : SourceStatus::Loaded;
                diag.message = changed ? "geometry of '" + def.source + "' changed since the document was saved: " + diff
                                       : "loaded";
            } else {
                // A hardware fault while reading the source leaves the process state suspect:
                // the whole load fails with Fault instead of falling back to embedded geometry.
                if (!data && data.error().code == ErrorCode::Fault) {
                    bad(ErrorCode::Fault, "part '" + def.name + "': source '" + def.source + "': " + data.error().message);
                }
                sourceError = data ? "the source has no shape" : data.error().message;
            }
        }
        if (def.shape.IsNull()) {
            if (!embedded.IsNull()) {
                def.shape = embedded;
                def.elementMap = embeddedMap;
                def.topology = topologyOf(embedded);
                if (def.source.empty()) {
                    diag.status = SourceStatus::Embedded;
                    diag.message = "embedded geometry";
                } else {
                    diag.status = SourceStatus::MissingEmbedded;
                    diag.message = "cannot load '" + def.source + "' (" + sourceError + "); embedded geometry used";
                }
            } else if (!def.source.empty()) {
                diag.status = SourceStatus::Missing;
                def.loadError = "cannot load '" + def.source + "': " + sourceError;
                diag.message = def.loadError + "; no embedded geometry";
                changed = true;
            } else {
                bad("part '" + def.name + "' has neither a source nor embedded geometry");
            }
        }
        if (!def.source.empty()) def.sourceHash = readHash != 0 ? readHash : storedHash;
        def.revision = savedRevision + (changed ? 1u : 0u);
        savedRevision_[def.id] = savedRevision;
        if (cache && !changed) {
            cache->revision = def.revision;
            def.cache = std::move(cache);
        }
        if (diag.status != SourceStatus::Embedded && diag.status != SourceStatus::Loaded) affected_.insert(def.id);
        if (d.contains("faceColors") && !changed) {
            for (const json& f : d.at("faceColors")) {
                const std::uint32_t face = uid(field(f, "face"), "face index");
                auto c = colorFrom(field(f, "color"));
                if (!c || face >= def.topology->faces().size()) bad("part '" + def.name + "': invalid face colour");
                def.faceColors.push_back({face, *c});
            }
        }
        report_->sources.push_back(std::move(diag));
    }

    static bool checkShape(const PartData& data) { return !data.shape.IsNull(); }

    void readOccurrences(const json& list, DefinitionId parent) {
        if (!list.is_array()) bad("occurrences must be an array");
        for (const json& o : list) {
            Occurrence occ;
            occ.id = uid(field(o, "id"), "occurrence id");
            if (occ.id == 0 || !occurrenceIds_.insert(occ.id).second) bad("duplicate occurrence id " + std::to_string(occ.id));
            occ.name = text(o, "name");
            occ.definition = mapDefinition(field(o, "definition"));
            if (occ.definition == 0) bad("occurrence " + std::to_string(occ.id) + " inserts the root assembly");
            occ.placement = placementFrom(field(o, "placement"), version_);
            occ.fixed = flag(o, "fixed");  // v12: also in embedded subassemblies (grounded when edited in place)
            if (o.contains("color")) occ.color = colorFrom(o.at("color"));
            if (o.contains("pattern") && !o.at("pattern").is_null()) occ.pattern = uid(o.at("pattern"), "pattern id");
            occ.suppressed = flag(o, "suppressed");
            occ.designation = text(o, "designation");
            // Гибкая подсборка (v7): положения компонентов читаются после внешних подсборок.
            occ.flexible = version_ >= 7 && (parent == 0 || version_ >= 20) && flag(o, "flexible");
            if (occ.flexible && o.contains("flex")) pendingFlex_[occ.id] = &o.at("flex");
            doc_->definitions_[parent].occurrences.push_back(std::move(occ));
        }
    }

    void readDefinitions(const json& j) {
        defMap_[0] = 0;
        std::vector<std::pair<DefinitionId, const json*>> assemblies;
        std::vector<std::pair<DefinitionId, const json*>> pendingVariants;
        for (const json& d : field(j, "definitions")) {
            const std::uint32_t saved = uid(field(d, "id"), "definition id");
            if (saved == 0 || defMap_.count(saved)) bad("duplicate or root definition id " + std::to_string(saved));
            Definition def;
            def.id = static_cast<DefinitionId>(doc_->definitions_.size());
            const std::string kind = text(d, "kind");
            if (kind != "part" && kind != "assembly") bad("unknown definition kind '" + kind + "'");
            def.kind = kind == "part" ? DefinitionKind::Part : DefinitionKind::Assembly;
            def.name = text(d, "name");
            if (d.contains("properties")) def.properties = propertiesFrom(d.at("properties"));
            if (d.contains("color")) def.color = colorFrom(d.at("color"));
            def.source = text(d, "source");
            if (def.kind == DefinitionKind::Assembly && d.contains("variantOf")) {
                if (version_ < 12) bad("definition variantOf needs format version 12");
                def.external = true;  // состав получен от исходного определения, не пишется
                pendingVariants.emplace_back(def.id, &d.at("variantOf"));
            }
            if (d.contains("stock")) {
                if (version_ < 31) bad("part '" + def.name + "': stock needs format version 31");
                if (def.kind != DefinitionKind::Part || !d.at("stock").is_array()) bad("'" + def.name + "': invalid stock");
                for (const json& p : d.at("stock")) {
                    StockPiece piece{text(p, "profile"), number(p, "length"), static_cast<int>(uid(field(p, "quantity"), "stock quantity")),
                                     number(p, "linearMass")};
                    if (piece.profile.empty() || !(piece.length > 0.0) || piece.quantity < 1 || !(piece.linearMass >= 0.0))
                        bad("part '" + def.name + "': invalid stock piece");
                    def.stock.push_back(std::move(piece));
                }
            }
            if (d.contains("standard")) {
                if (version_ < 33) bad("part '" + def.name + "': standard needs format version 33");
                const json& j = d.at("standard");
                if (def.kind != DefinitionKind::Part || !j.is_object()) bad("'" + def.name + "': invalid standard record");
                StandardSource s;
                s.table = text(j, "table");
                s.designation = text(j, "designation");
                s.tableVersion = static_cast<int>(uid(field(j, "tableVersion"), "standard tableVersion"));
                s.digest = text(j, "digest");
                if (j.contains("length")) s.length = number(j, "length");
                if (j.contains("pitch")) s.pitch = number(j, "pitch");
                if (j.contains("chamfer")) s.chamfer = number(j, "chamfer");
                if (j.contains("execution")) s.execution = static_cast<int>(uid(field(j, "execution"), "standard execution"));
                if (j.contains("strengthClass")) s.strengthClass = text(j, "strengthClass");
                if (s.table.empty() || s.designation.empty()) bad("part '" + def.name + "': invalid standard record");
                def.standard = std::move(s);
            }
            if (d.contains("frame")) {
                if (version_ < 31) bad("'" + def.name + "': frame needs format version 31");
                if (def.kind != DefinitionKind::Assembly) bad("'" + def.name + "': only a subassembly has a frame origin");
                def.frame = Definition::FrameOrigin{text(d.at("frame"), "source"), text(d.at("frame"), "document")};
            }
            if (def.kind == DefinitionKind::Part) loadPart(d, def);
            else assemblies.emplace_back(def.id, &d);
            defMap_[saved] = def.id;
            doc_->definitions_.push_back(std::move(def));
        }
        for (const auto& [id, v] : pendingVariants) {
            const DefinitionId base = mapDefinition(field(*v, "definition"));
            const Definition& b = doc_->definitions_[base];
            if (b.kind != DefinitionKind::Assembly || !b.source.empty() || b.external || b.variant)
                bad("variantOf must refer to an embedded subassembly");
            doc_->definitions_[id].variant = VariantLink{base, text(*v, "designation")};
            variants_.push_back(id);
        }
        readOccurrences(field(j, "occurrences"), 0);
        for (const auto& [id, d] : assemblies)
            // No ternary here: it would copy the list, and pendingFlex_ keeps pointers into it.
            if (doc_->definitions_[id].source.empty() && d->contains("occurrences")) readOccurrences(d->at("occurrences"), id);
        // Циклы подсборок (повреждённый файл).
        for (const Definition& d : doc_->definitions_)
            for (const Occurrence& o : d.occurrences)
                if (doc_->definitions_[o.definition].kind == DefinitionKind::Assembly &&
                    doc_->containsDefinition(o.definition, d.id))
                    bad("subassembly cycle through '" + doc_->definitions_[o.definition].name + "'");
        OccurrenceId maxId = 0;
        for (OccurrenceId id : occurrenceIds_) maxId = std::max(maxId, id);
        const json next = j.contains("next") ? j.at("next") : json::object();
        doc_->nextOccurrence_ = std::max<OccurrenceId>(maxId + 1, next.contains("occurrence") ? uid(next.at("occurrence"), "next") : 1);
        nextMate_ = next.contains("mate") ? uid(next.at("mate"), "next") : 1;
        nextPattern_ = next.contains("pattern") ? uid(next.at("pattern"), "next") : 1;
    }

    void readExternals() {
        const std::size_t own = doc_->definitions_.size();
        for (std::size_t i = 1; i < own; ++i) {
            Definition& d = doc_->definitions_[i];
            if (d.kind != DefinitionKind::Assembly || d.source.empty()) continue;
            SourceDiagnostic diag;
            diag.definition = d.id;
            diag.name = d.name;
            diag.source = d.source;
            auto loaded = loadExternal(d.source, options_);
            if (!loaded) {
                diag.status = SourceStatus::AssemblyMissing;
                diag.message = loaded.error().message + "; the subassembly is empty";
                affected_.insert(d.id);
                report_->sources.push_back(std::move(diag));
                continue;
            }
            const std::string source = d.source;
            doc_->mergeExternal(static_cast<DefinitionId>(i), loaded.value().document, source);
            doc_->definitions_[i].sourceHash = loaded.value().sourceHash;
            diag.status = SourceStatus::AssemblyLoaded;
            diag.message = "loaded";
            report_->sources.push_back(std::move(diag));
            // Диагностика источников внутри подсборки — с указанием файла подсборки.
            for (SourceDiagnostic s : loaded.value().report.sources) {
                if (s.status == SourceStatus::Loaded || s.status == SourceStatus::Embedded ||
                    s.status == SourceStatus::AssemblyLoaded)
                    continue;
                s.definition = static_cast<DefinitionId>(i);
                s.message = "in '" + source + "': " + s.message;
                report_->sources.push_back(std::move(s));
                affected_.insert(static_cast<DefinitionId>(i));
            }
            for (const std::string& w : loaded.value().report.warnings) report_->warnings.push_back("in '" + source + "': " + w);
        }
    }

    // Положения компонентов гибких вхождений; состав приводится к определению (новые детали — из
    // определения, исчезнувшие отбрасываются).
    void readFlexible() {
        for (const auto& [id, flex] : pendingFlex_) {
            Occurrence* top = doc_->findOccurrenceMutable(id);
            if (!top) continue;
            if (!flex->is_array()) bad("flex of occurrence " + std::to_string(id) + " must be an array");
            // A flexible occurrence inside an embedded subassembly (v20): its path starts in that definition.
            const DefinitionId container = doc_->parentOf(id).value_or(0);
            for (const json& c : *flex) {
                std::string error;
                OccurrencePath path = decodePath(field(c, "path"), error, container);
                if (!error.empty() || path.size() < 2 || path[0] != id) continue;  // компонента больше нет
                FlexiblePose pose;
                pose.placement = placementFrom(field(c, "placement"), version_);
                pose.fixed = flag(c, "fixed");
                top->flexComponents[OccurrencePath(path.begin() + 1, path.end())] = pose;
            }
            doc_->syncFlexible(*top);
        }
    }

    // Путь: path[0] — ID вхождения верхнего уровня (container = 0) или вхождения в определении
    // container, далее — локальные ID в составе родителя.
    OccurrencePath decodePath(const json& raw, std::string& error, DefinitionId container = 0) {
        OccurrencePath path;
        if (!raw.is_array() || raw.empty()) bad("reference path must be a non-empty array");
        DefinitionId current = container;
        bool lost = false;
        for (const json& v : raw) {
            const OccurrenceId local = uid(v, "path element");
            if (lost) {
                path.push_back(local);
                continue;
            }
            const auto& occs = doc_->definitions_[current].occurrences;
            auto it = std::find_if(occs.begin(), occs.end(), [&](const Occurrence& o) {
                return o.sourceId.value_or(o.id) == local;
            });
            if (it == occs.end()) {
                if (current == container)
                    bad("reference to unknown " + std::string(container == 0 ? "top-level occurrence " : "occurrence ") +
                        std::to_string(local));
                error = "occurrence " + std::to_string(local) + " no longer exists in '" +
                        doc_->definitions_[current].name + "'";
                lost = true;
                path.push_back(local);
                continue;
            }
            path.push_back(it->id);
            current = it->definition;
        }
        return path;
    }

    GeometryRef readRef(const json& r, std::string& error, DefinitionId container = 0) {
        GeometryRef ref;
        ref.path = decodePath(field(r, "path"), error, container);
        ref.element.kind = kindFrom(text(r, "kind", "face"));
        if (r.contains("index") && !r.at("index").is_null()) ref.element.index = uid(r.at("index"), "element index");
        ref.element.name = text(r, "name");
        ref.use = enumFrom(text(r, "use", "Auto"), kUses, "entity use");
        if (r.contains("instance") && !r.at("instance").is_null()) {
            const json& i = r.at("instance");
            ref.instance = PatternInstanceRef{uid(field(i, "pattern"), "instance pattern"), text(i, "key")};
        }
        return ref;
    }

    // Привязка из файла; при несовпадении сигнатуры ревизия сбрасывается, и revalidateMates
    // ищет элемент заново.
    BoundElement readBound(const json& b, const GeometryRef& ref, std::set<DefinitionId>& touched) {
        BoundElement bound;
        bound.index = uid(field(b, "index"), "bound index");
        bound.signature = signatureFrom(field(b, "signature"));
        auto def = doc_->terminalDefinition(ref.path);
        if (!def) return bound;
        const Definition& d = doc_->definitions_[def.value()];
        bound.definition = d.id;
        auto saved = savedRevision_.find(d.id);
        bound.revision = saved != savedRevision_.end() ? saved->second : d.revision;
        if (affected_.count(d.id)) touched.insert(d.id);
        if (d.kind != DefinitionKind::Part || !d.topology) return bound;
        bool same = bound.index < elementCount(*d.topology, ref.element.kind);
        if (same && bound.signature.valid) {
            auto sig = modeling::computeSignature(elementAt(*d.topology, ref.element.kind, bound.index));
            same = sig && modeling::signatureDistance(bound.signature, sig.value(), modelScale(d.shape)) <=
                              kSignatureTolerance;
        }
        if (!same) {
            bound.revision = std::numeric_limits<std::uint32_t>::max();
            touched.insert(d.id);
        }
        return bound;
    }

    void readMates(const json& j) {
        if (j.contains("mates")) readMateList(j.at("mates"), 0, doc_->mates_);
        MateId maxId = 0;
        for (MateId id : mateIds_) maxId = std::max(maxId, id);
        doc_->nextMate_ = std::max(nextMate_, maxId + 1);
        // Mate folders (v13): top-level mates only; a mate that does not exist is dropped from the folder.
        if (j.contains("mateFolders")) {
            std::set<MateFolderId> folderIds;
            std::set<MateId> placed;
            for (const json& f : j.at("mateFolders")) {
                MateFolder folder;
                folder.id = uid(field(f, "id"), "mate folder id");
                if (folder.id == 0 || !folderIds.insert(folder.id).second)
                    bad("duplicate or invalid mate folder id " + std::to_string(folder.id));
                folder.name = text(f, "name");
                if (folder.name.empty()) bad("mate folder " + std::to_string(folder.id) + " has no name");
                for (const json& m : field(f, "mates")) {
                    const MateId id = uid(m, "mate folder entry");
                    if (!placed.count(id) && doc_->findMate(id) &&
                        doc_->mateContainer(id) == std::optional<DefinitionId>(doc_->root())) {
                        placed.insert(id);
                        folder.mates.push_back(id);
                    }
                }
                doc_->nextMateFolder_ = std::max(doc_->nextMateFolder_, folder.id + 1);
                doc_->mateFolders_.push_back(std::move(folder));
            }
        }
    }

    void readMateList(const json& list, DefinitionId container, std::vector<DocumentMate>& out) {
        std::set<MateId>& ids = mateIds_;
        for (const json& m : list) {
            DocumentMate dm;
            dm.id = uid(field(m, "id"), "mate id");
            if (dm.id == 0 || dm.id >= 0x80000000u || !ids.insert(dm.id).second)
                bad("duplicate or invalid mate id " + std::to_string(dm.id));
            std::string pathError;
            dm.spec.type = enumFrom(text(m, "type"), kMateTypes, "mate type");
            dm.spec.name = text(m, "name");
            dm.spec.a = readRef(field(m, "a"), pathError, container);
            dm.spec.b = readRef(field(m, "b"), pathError, container);
            dm.spec.value = m.contains("value") ? number(m, "value") : 0.0;
            dm.spec.alignment = alignmentFrom(text(m, "alignment", "Closest"));
            dm.spec.internalTangency = flag(m, "internalTangency");
            // v6: сопряжения уровня 2 (в v1–v5 полей нет — значения по умолчанию).
            dm.spec.valueMax = m.contains("valueMax") ? number(m, "valueMax") : 0.0;
            dm.spec.lockRotation = flag(m, "lockRotation");
            // v11: механические сопряжения (в v1–v10 полей нет).
            dm.spec.leftHanded = flag(m, "leftHanded");
            dm.spec.followTangent = flag(m, "followTangent");
            if (m.contains("mechPhase")) {
                const json& ph = m.at("mechPhase");
                if (!ph.is_array() || ph.size() > 8) bad("mate mechPhase must be an array of up to eight numbers");
                for (const json& v : ph) {
                    if (!v.is_number()) bad("mate mechPhase must contain numbers");
                    dm.mechPhase.push_back(v.get<double>());
                }
            }
            if (m.contains("lockPhase")) dm.lockPhase = number(m, "lockPhase");
            if (dm.spec.lockRotation && !dm.lockPhase)
                bad("mate " + std::to_string(dm.id) + " locks rotation but has no lockPhase");
            if (m.contains("extra")) {
                const json& extra = m.at("extra");
                if (!extra.is_array()) bad("mate extra must be an array");
                for (const json& e : extra) dm.spec.extra.push_back(readRef(e, pathError, container));
            }
            const bool needsExtra = dm.spec.type == MateType::Symmetric || dm.spec.type == MateType::Width ||
                                    dm.spec.type == MateType::Hinge;
            const bool chain = dm.spec.type == MateType::Cam || dm.spec.type == MateType::Slot || dm.spec.type == MateType::Path;
            if (needsExtra && dm.spec.extra.size() != (dm.spec.type == MateType::Symmetric ? 1u : 2u))
                bad("mate " + std::to_string(dm.id) + " has a wrong number of extra references");
            if (!needsExtra && !chain && dm.spec.type != MateType::Angle && !dm.spec.extra.empty())
                bad("mate " + std::to_string(dm.id) + " must not have extra references");
            const MateType mt = dm.spec.type;
            const std::size_t phaseSize = mt == MateType::Screw || mt == MateType::RackPinion || mt == MateType::Universal ? 2
                                          : mt == MateType::Hinge ? 1 : mt == MateType::LinearCoupling ? 8 : 0;
            if (dm.mechPhase.size() != phaseSize)
                bad("mate " + std::to_string(dm.id) + " has a wrong mechPhase size");
            dm.extraBound.resize(dm.spec.extra.size());
            dm.suppressed = flag(m, "suppressed");
            dm.brokenReason = text(m, "broken");
            if (m.contains("rigidRelative")) dm.rigidRelative = placementFrom(m.at("rigidRelative"), version_);
            if (m.contains("gearPhase")) {
                const json& g = m.at("gearPhase");
                if (!g.is_array() || g.size() != 2 || !g[0].is_number() || !g[1].is_number())
                    bad("mate gearPhase must be two numbers");
                dm.gearPhase = Eigen::Vector2d(g[0].get<double>(), g[1].get<double>());
            } else if (dm.spec.type == MateType::Gear) {
                bad("gear mate " + std::to_string(dm.id) + " has no gearPhase");
            }
            std::set<DefinitionId> touched;
            const bool rigid = dm.spec.type == MateType::Rigid;
            if (!pathError.empty()) {
                dm.brokenReason = pathError;
                touched.insert(0);
            } else if (version_ >= 2 && m.contains("bound") && !rigid) {
                const json& b = m.at("bound");
                if (!b.is_array() || b.size() != 2) bad("mate bound must have two sides");
                dm.bound[0] = readBound(b[0], dm.spec.a, touched);
                dm.bound[1] = readBound(b[1], dm.spec.b, touched);
                if (!dm.spec.extra.empty()) {
                    const json eb = m.contains("extraBound") ? m.at("extraBound") : json::array();
                    if (!eb.is_array() || eb.size() != dm.spec.extra.size()) bad("mate extraBound must match extra");
                    for (std::size_t k = 0; k < dm.spec.extra.size(); ++k)
                        dm.extraBound[k] = readBound(eb[k], dm.spec.extra[k], touched);
                }
            } else {
                // v1 (без сигнатур) и жёсткие сопряжения: привязка по текущей геометрии.
                for (std::size_t k = 0; k < dm.spec.sideCount(); ++k) {
                    const GeometryRef& ref = dm.spec.side(k);
                    if (auto s = doc_->bindSide(ref, dm.boundAt(k), !rigid); !s && dm.brokenReason.empty())
                        dm.brokenReason = s.error().message;
                    if (auto def = doc_->terminalDefinition(ref.path); def && affected_.count(def.value()))
                        touched.insert(def.value());
                }
                if (rigid && !dm.rigidRelative) {
                    const Occurrence* oa = doc_->findOccurrence(dm.spec.a.path[0]);
                    const Occurrence* ob = doc_->findOccurrence(dm.spec.b.path[0]);
                    dm.rigidRelative = oa->placement.inverse() * ob->placement;
                }
            }
            if (!touched.empty()) touched_[dm.id] = std::move(touched);
            out.push_back(std::move(dm));
        }
    }

    PatternCurve readCurve(const json& c, PatternId pattern) {
        PatternCurve out;
        for (const json& sg : field(c, "segments")) {
            const std::string kind = text(sg, "kind");
            if (kind == "line") {
                out.segments.push_back(CurveSegment::line(vecFrom(field(sg, "p0")), vecFrom(field(sg, "p1"))));
            } else if (kind == "arc") {
                out.segments.push_back(CurveSegment::arc(vecFrom(field(sg, "center")), vecFrom(field(sg, "axis")),
                                                         vecFrom(field(sg, "start")), number(sg, "sweep")));
            } else {
                bad("pattern " + std::to_string(pattern) + ": unknown curve segment kind '" + kind + "'");
            }
        }
        if (c.contains("edge") && !c.at("edge").is_null()) {
            std::string err;
            out.edge = readRef(c.at("edge"), err);
            if (!err.empty()) report_->warnings.push_back("pattern " + std::to_string(pattern) + ": " + err);
        }
        if (c.contains("normal") && !c.at("normal").is_null()) out.normal = vecFrom(c.at("normal"));
        return out;
    }

    // Массивы документа (container = 0) или определения встроенной подсборки (v12).
    void readPatternList(const json& list, DefinitionId container, std::vector<ComponentPattern>& out) {
        PatternId& maxId = maxPatternId_;
        {
            for (const json& p : list) {
                ComponentPattern cp;
                cp.id = uid(field(p, "id"), "pattern id");
                maxId = std::max(maxId, cp.id);
                cp.kind = enumFrom(text(p, "kind"), kPatternKinds, "pattern kind");
                cp.seed = uid(field(p, "seed"), "pattern seed");
                if (p.contains("reference") && !p.at("reference").is_null()) cp.reference = uid(p.at("reference"), "pattern reference");
                for (const json& i : field(p, "instances")) cp.instances.push_back(uid(i, "pattern instance"));
                // Ключи экземпляров (с версии 4 без смены номера: необязательное поле); без них —
                // по порядку экземпляров при первом пересчёте массива.
                if (p.contains("keys")) {
                    for (const json& k : p.at("keys")) {
                        if (!k.is_string()) bad("pattern " + std::to_string(cp.id) + ": keys must be strings");
                        cp.keys.push_back(k.get<std::string>());
                    }
                    if (cp.keys.size() != cp.instances.size())
                        bad("pattern " + std::to_string(cp.id) + ": " + std::to_string(cp.keys.size()) + " keys for " +
                            std::to_string(cp.instances.size()) + " instances");
                }
                for (OccurrenceId id : cp.instances) {
                    const Occurrence* o = doc_->findOccurrence(id);
                    if (!o || o->pattern != std::optional<PatternId>(cp.id))
                        bad("pattern " + std::to_string(cp.id) + ": instance " + std::to_string(id) + " is not its occurrence");
                }
                if (!doc_->findOccurrence(cp.seed)) bad("pattern " + std::to_string(cp.id) + ": unknown seed");
                const json& s = field(p, "spec");
                if (cp.kind == PatternKind::Linear) {
                    LinearPatternSpec l;
                    l.seed = cp.seed;
                    l.reference = cp.reference;
                    l.direction = vecFrom(field(s, "direction"));
                    l.spacing = number(s, "spacing");
                    l.count = static_cast<int>(number(s, "count"));
                    l.direction2 = vecFrom(field(s, "direction2"));
                    l.spacing2 = number(s, "spacing2");
                    l.count2 = static_cast<int>(number(s, "count2"));
                    cp.spec = l;
                } else if (cp.kind == PatternKind::Circular) {
                    CircularPatternSpec c;
                    c.seed = cp.seed;
                    c.reference = cp.reference;
                    c.axisPoint = vecFrom(field(s, "axisPoint"));
                    c.axisDirection = vecFrom(field(s, "axisDirection"));
                    c.angleStep = number(s, "angleStep");
                    c.count = static_cast<int>(number(s, "count"));
                    cp.spec = c;
                } else if (cp.kind == PatternKind::Curve) {
                    CurvePatternSpec c;
                    c.seed = cp.seed;
                    c.reference = cp.reference;
                    c.curve = readCurve(field(s, "curve"), cp.id);
                    c.count = static_cast<int>(number(s, "count"));
                    c.step = number(s, "step");
                    c.offset = number(s, "offset");
                    c.orient = flag(s, "orient");
                    cp.spec = c;
                } else if (cp.kind == PatternKind::Chain) {
                    ChainPatternSpec c;
                    c.seed = cp.seed;
                    c.reference = cp.reference;
                    c.curve = readCurve(field(s, "curve"), cp.id);
                    c.pitch = number(s, "pitch");
                    c.count = static_cast<int>(number(s, "count"));
                    c.offset = number(s, "offset");
                    c.alternateAngle = number(s, "alternateAngle");
                    cp.spec = c;
                } else if (cp.kind == PatternKind::Points) {
                    PointsPatternSpec pp;
                    pp.seed = cp.seed;
                    pp.reference = cp.reference;
                    for (const json& q : field(s, "points")) {
                        PatternPoint pt;
                        pt.position = vecFrom(field(q, "position"));
                        if (q.contains("vertex") && !q.at("vertex").is_null()) {
                            std::string err;
                            pt.vertex = readRef(q.at("vertex"), err, container);
                            if (!err.empty()) report_->warnings.push_back("pattern " + std::to_string(cp.id) + ": " + err);
                        }
                        pp.points.push_back(std::move(pt));
                    }
                    if (s.contains("anchor") && !s.at("anchor").is_null()) pp.anchor = vecFrom(s.at("anchor"));
                    cp.spec = pp;
                } else if (cp.kind == PatternKind::Table) {
                    TablePatternSpec tp;
                    tp.seed = cp.seed;
                    tp.reference = cp.reference;
                    for (const json& r : field(s, "rows")) {
                        TableRow row;
                        row.key = text(r, "key");
                        row.position = vecFrom(field(r, "position"));
                        row.rotationDegrees = vecFrom(field(r, "rotation"));
                        tp.rows.push_back(std::move(row));
                    }
                    if (s.contains("anchor") && !s.at("anchor").is_null()) tp.anchor = vecFrom(s.at("anchor"));
                    cp.spec = tp;
                } else {
                    FeaturePatternSpec f;
                    f.seed = cp.seed;
                    std::string pathError;
                    f.seedHole = readRef(field(s, "seedHole"), pathError, container);
                    f.tolerance = number(s, "tolerance");
                    if (s.contains("radius") && !s.at("radius").is_null()) f.radius = number(s, "radius");
                    f.partPattern = text(s, "partPattern");
                    if (!pathError.empty()) report_->warnings.push_back("pattern " + std::to_string(cp.id) + ": " + pathError);
                    std::set<DefinitionId> touched;
                    if (p.contains("holeBound")) cp.holeBound = readBound(p.at("holeBound"), f.seedHole, touched);
                    cp.spec = f;
                }
                if (p.contains("skip")) {
                    std::vector<std::string> skip;
                    for (const json& k : p.at("skip")) {
                        if (!k.is_string()) bad("pattern " + std::to_string(cp.id) + ": skip keys must be strings");
                        skip.push_back(k.get<std::string>());
                    }
                    std::visit([&](auto& sp) { sp.skip = skip; }, cp.spec);
                }
                std::vector<Transform> transforms(cp.instances.size());
                cp.transforms = std::move(transforms);
                out.push_back(std::move(cp));
            }
        }
    }

    void readPatterns(const json& j) {
        if (j.contains("patterns")) readPatternList(j.at("patterns"), 0, doc_->patterns_);
        doc_->nextPattern_ = std::max(nextPattern_, maxPatternId_ + 1);
        std::set<PatternId> known;
        for (const ComponentPattern& p : doc_->patterns_) known.insert(p.id);
        for (const Definition& d : doc_->definitions_)
            for (const ComponentPattern& p : d.patterns) known.insert(p.id);
        for (const Definition& d : doc_->definitions_)
            for (const Occurrence& o : d.occurrences)
                if (o.pattern && !known.count(*o.pattern))
                    bad("occurrence " + std::to_string(o.id) + " refers to unknown pattern " + std::to_string(*o.pattern));
    }

    void readViews(const json& j) {
        if (!j.contains("explodedViews")) return;
        for (const json& v : j.at("explodedViews")) {
            ExplodedView view;
            view.name = text(v, "name");
            for (const json& s : field(v, "steps")) {
                ExplodeStep step;
                for (const json& o : field(s, "occurrences")) step.occurrences.push_back(uid(o, "explode occurrence"));
                if (s.contains("nested")) {
                    for (const json& p : s.at("nested")) {
                        std::string error;
                        OccurrencePath path = decodePath(p, error);
                        if (!error.empty()) {
                            report_->warnings.push_back("exploded view '" + view.name + "': " + error);
                            continue;
                        }
                        step.nested.push_back(std::move(path));
                    }
                }
                step.direction = vecFrom(field(s, "direction"));
                step.distance = number(s, "distance");
                if (s.contains("kind")) {
                    if (version_ < 20) bad("exploded view '" + view.name + "': step kinds need format version 20");
                    const std::string kind = text(s, "kind");
                    const auto k = explodeKindFromString(kind);
                    if (!k) bad("exploded view '" + view.name + "': unknown step kind '" + kind + "'");
                    step.kind = *k;
                    step.pivot = vecFrom(field(s, "pivot"));
                    step.axis = vecFrom(field(s, "axis"));
                    if (step.kind == ExplodeKind::Rotate) step.angle = number(s, "angle");
                }
                // v34: files without the keys keep the world frame and the box centre.
                step.frame = ExplodeFrame::World;
                if (s.contains("frame")) {
                    if (version_ < 34) bad("exploded view '" + view.name + "': the frame of a step needs format version 34");
                    const auto frame = explodeFrameFromString(text(s, "frame"));
                    if (!frame) bad("exploded view '" + view.name + "': unknown step frame '" + text(s, "frame") + "'");
                    step.frame = *frame;
                }
                if (s.contains("reference")) {
                    if (version_ < 34) bad("exploded view '" + view.name + "': the reference of a step needs format version 34");
                    const auto reference = explodeReferenceFromString(text(s, "reference"));
                    if (!reference) bad("exploded view '" + view.name + "': unknown step reference '" + text(s, "reference") + "'");
                    step.reference = *reference;
                }
                view.steps.push_back(std::move(step));
            }
            if (v.contains("sequential") || v.contains("showLines") || v.contains("animation")) {
                if (version_ < 20) bad("exploded view '" + view.name + "': animation settings need format version 20");
                if (v.contains("sequential")) view.sequential = !v.at("sequential").is_boolean() || v.at("sequential").get<bool>();
                if (v.contains("showLines")) view.showLines = !v.at("showLines").is_boolean() || v.at("showLines").get<bool>();
                if (v.contains("animation")) {
                    const json& a = v.at("animation");
                    view.animation.duration = number(a, "duration");
                    const std::string easing = text(a, "easing", "easeInOut");
                    const auto e = explodeEasingFromString(easing);
                    if (!e) bad("exploded view '" + view.name + "': unknown easing '" + easing + "'");
                    view.animation.easing = *e;
                    if (!(view.animation.duration > 0.0)) bad("exploded view '" + view.name + "': animation duration must be positive");
                }
            }
            doc_->views_.push_back(std::move(view));
        }
    }

    void readDisplayStates(const json& j) {
        if (!j.contains("displayStates")) return;
        if (version_ < 20) bad("display states need format version 20");
        for (const json& st : j.at("displayStates")) {
            DisplayState state;
            state.name = text(st, "name");
            if (state.name.empty()) bad("a display state has no name");
            for (const DisplayState& other : doc_->displayStates_)
                if (other.name == state.name) bad("repeated display state '" + state.name + "'");
            for (const json& e : field(st, "entries")) {
                DisplayEntry entry;
                std::string error;
                // An empty path is the whole assembly.
                if (!field(e, "path").is_array() || !field(e, "path").empty()) entry.path = decodePath(field(e, "path"), error);
                if (!error.empty()) {
                    report_->warnings.push_back("display state '" + state.name + "': " + error);
                    continue;
                }
                if (e.contains("visible")) entry.visible = flag(e, "visible");
                if (e.contains("color")) entry.color = colorFrom(e.at("color"));
                if (e.contains("opacity")) {
                    entry.opacity = number(e, "opacity");
                    if (!(*entry.opacity >= 0.0 && *entry.opacity <= 1.0)) bad("display state '" + state.name + "': opacity outside [0, 1]");
                }
                if (e.contains("style")) {
                    const std::string style = text(e, "style");
                    const auto k = displayStyleFromString(style);
                    if (!k) bad("display state '" + state.name + "': unknown style '" + style + "'");
                    entry.style = *k;
                }
                state.entries.push_back(std::move(entry));
            }
            doc_->displayStates_.push_back(std::move(state));
        }
        doc_->activeDisplay_ = text(j, "activeDisplayState");
        if (!doc_->activeDisplay_.empty() &&
            std::none_of(doc_->displayStates_.begin(), doc_->displayStates_.end(),
                         [&](const DisplayState& d) { return d.name == doc_->activeDisplay_; }))
            bad("unknown active display state '" + doc_->activeDisplay_ + "'");
    }

    // Справочные сетки (v4): файл встроен, читается и проверяется заново.
    void readMeshes(const json& j) {
        const json next = j.contains("next") ? j.at("next") : json::object();
        ReferenceMeshId maxId = 0;
        if (j.contains("referenceMeshes")) {
            for (const json& m : j.at("referenceMeshes")) {
                const ReferenceMeshId id = uid(field(m, "id"), "reference mesh id");
                if (doc_->findReferenceMesh(id)) bad("duplicate reference mesh id " + std::to_string(id));
                const std::string format = text(m, "format", "stl");
                const auto f = kernel::meshFileFormatFromString(format);
                if (!f) bad("reference mesh " + std::to_string(id) + ": unknown format '" + format + "'");
                const auto bytes = base64Decode(text(m, "data"));
                doc_->nextMesh_ = id;
                auto added = doc_->addReferenceMesh(text(m, "name"), text(m, "fileName"), *f,
                                                    std::string(bytes.begin(), bytes.end()), text(m, "unit", "mm"),
                                                    placementFrom(field(m, "placement"), version_));
                if (!added) throw FormatError("reference mesh " + std::to_string(id) + ": " + added.error().message,
                                              added.error().code);
                const double opacity = m.contains("opacity") ? number(m, "opacity") : 0.5;
                if (auto d = doc_->setReferenceMeshDisplay(id, m.contains("visible") ? flag(m, "visible") : true, opacity); !d)
                    bad("reference mesh " + std::to_string(id) + ": " + d.error().message);
                maxId = std::max(maxId, id);
            }
        }
        doc_->nextMesh_ = std::max<ReferenceMeshId>(maxId + 1, next.contains("referenceMesh") ? uid(next.at("referenceMesh"), "next") : 1);
    }

    // Сохранённые сечения и измерения (v5). Ссылка на исчезнувшее вхождение — не ошибка файла:
    // измерение читается висячим.
    // Пороги анализа (v8); у файла старее v8 поля нет — значения по умолчанию.
    void readAnalysis(const json& j) {
        if (!j.contains("analysis") || j.at("analysis").is_null()) return;
        const json& a = j.at("analysis");
        if (!a.is_object()) bad("analysis must be an object");
        AnalysisSettings s;
        auto num = [&](const char* key, double& v) {
            if (!a.contains(key)) return;
            v = number(a, key);
            if (!(v >= 0.0) || !std::isfinite(v)) bad(std::string("analysis.") + key + " must be finite and >= 0");
        };
        num("clearanceThreshold", s.clearanceThreshold);
        num("coaxialityTolerance", s.coaxialityTolerance);
        num("coaxialityAngle", s.coaxialityAngle);
        num("diameterTolerance", s.diameterTolerance);
        num("interferenceVolumeTolerance", s.interferenceVolumeTolerance);
        if (a.contains("fastenerFilter")) s.fastenerFilter = flag(a, "fastenerFilter");
        if (a.contains("separateCoincidentFaces")) s.separateCoincidentFaces = flag(a, "separateCoincidentFaces");
        doc_->analysis_ = s;
    }

    // Датчики и настройки визуализации (v10); у файла старее v10 полей нет. Путь компонента, которого
    // больше нет, сохраняется как есть: датчик читается висячим.
    void readSensors(const json& j) {
        if (j.contains("sensors") && !j.at("sensors").is_null()) {
            if (!j.at("sensors").is_array()) bad("sensors must be an array");
            auto readPath = [&](const json& raw) {
                std::string ignored;
                try {
                    return decodePath(raw, ignored);
                } catch (const FormatError&) {
                    OccurrencePath p;
                    if (!raw.is_array()) bad("sensor path must be an array");
                    for (const json& v : raw) p.push_back(uid(v, "path element"));
                    return p;
                }
            };
            for (const json& e : j.at("sensors")) {
                AssemblySensor s;
                s.id = text(e, "id");
                if (s.id.empty()) bad("sensor without an id");
                s.name = text(e, "name", s.id);
                const std::string kind = text(e, "kind");
                const auto k = sensorKindFromString(kind);
                if (!k) bad("sensor '" + s.id + "': unknown kind '" + kind + "'");
                s.kind = *k;
                const std::string cond = text(e, "condition", "less");
                const auto c = sensorConditionFromString(cond);
                if (!c) bad("sensor '" + s.id + "': unknown condition '" + cond + "'");
                s.condition = *c;
                s.threshold = number(e, "threshold");
                s.thresholdMax = e.contains("thresholdMax") ? number(e, "thresholdMax") : 0.0;
                if (!std::isfinite(s.threshold) || !std::isfinite(s.thresholdMax)) bad("sensor '" + s.id + "': thresholds must be finite");
                s.enabled = e.contains("enabled") ? flag(e, "enabled") : true;
                if (e.contains("a"))
                    for (const json& p : e.at("a")) s.a.push_back(readPath(p));
                if (e.contains("b"))
                    for (const json& p : e.at("b")) s.b.push_back(readPath(p));
                s.measurement = text(e, "measurement");
                doc_->sensors_.push_back(std::move(s));
            }
        }
        if (j.contains("visualization") && !j.at("visualization").is_null()) {
            const json& v = j.at("visualization");
            if (!v.is_object()) bad("visualization must be an object");
            VisualizationSettings s;
            const std::string mode = text(v, "mode", "none");
            const auto m = visualizationModeFromString(mode);
            if (!m) bad("visualization: unknown mode '" + mode + "'");
            s.mode = *m;
            s.property = text(v, "property", s.property);
            s.descending = v.contains("descending") ? flag(v, "descending") : true;
            doc_->visualization_ = s;
        }
        if (j.contains("collision") && !j.at("collision").is_null()) {
            const json& v = j.at("collision");
            if (!v.is_object()) bad("collision must be an object");
            CollisionSettings s;
            const std::string mode = text(v, "mode", "off");
            const auto m = collisionModeFromString(mode);
            if (!m) bad("collision: unknown mode '" + mode + "'");
            s.mode = *m;
            s.physical = v.contains("physical") && flag(v, "physical");
            s.sound = v.contains("sound") ? flag(v, "sound") : true;
            doc_->collision_ = s;
        }
    }

    // Motion study (v19): motors, probes and the keyframe animation; a file older than v19 has none of them.
    void readMotion(const json& j) {
        const bool known = version_ >= 19;
        if (!known && (j.contains("motors") || j.contains("motionStudy") || j.contains("animation")))
            bad("motors, motionStudy and animation need format version 19");
        if (j.contains("motors") && !j.at("motors").is_null()) {
            if (!j.at("motors").is_array()) bad("motors must be an array");
            for (const json& e : j.at("motors")) {
                AssemblyMotor m;
                m.id = text(e, "id");
                if (m.id.empty()) bad("motor without an id");
                m.name = text(e, "name", m.id);
                const double mate = number(e, "mate");
                if (!(mate >= 1 && mate == std::floor(mate))) bad("motor '" + m.id + "': invalid mate");
                m.mate = static_cast<MateId>(mate);
                m.enabled = e.contains("enabled") ? flag(e, "enabled") : true;
                const json& l = field(e, "law");
                if (!l.is_object()) bad("motor '" + m.id + "': law must be an object");
                const std::string kind = text(l, "kind", "constant");
                const auto k = motionLawKindFromString(kind);
                if (!k) bad("motor '" + m.id + "': unknown law '" + kind + "'");
                m.law.kind = *k;
                if (*k == MotionLawKind::Constant) {
                    m.law.start = l.contains("start") ? number(l, "start") : 0.0;
                    m.law.speed = number(l, "speed");
                } else if (*k == MotionLawKind::Table) {
                    for (const json& row : field(l, "table")) {
                        if (!row.is_array() || row.size() != 2 || !row[0].is_number() || !row[1].is_number()) bad("motor '" + m.id + "': table rows are [time, value]");
                        m.law.table.push_back({row[0].get<double>(), row[1].get<double>()});
                    }
                    m.law.smooth = l.contains("smooth") && flag(l, "smooth");
                } else {
                    m.law.expression = text(l, "expression");
                }
                if (auto st = validateLaw(m.law); !st) bad("motor '" + m.id + "': " + st.error().message);
                doc_->motors_.push_back(std::move(m));
            }
        }
        if (j.contains("motionStudy") && !j.at("motionStudy").is_null()) {
            const json& v = j.at("motionStudy");
            if (!v.is_object()) bad("motionStudy must be an object");
            MotionStudySettings st;
            st.duration = number(v, "duration");
            const double steps = number(v, "steps");
            if (!(st.duration > 0.0) || !(steps >= 1 && steps <= 100000 && steps == std::floor(steps))) bad("motionStudy: invalid duration or steps");
            st.steps = static_cast<int>(steps);
            if (v.contains("probes")) {
                for (const json& e : v.at("probes")) {
                    MotionProbe p;
                    p.id = text(e, "id");
                    if (p.id.empty()) bad("probe without an id");
                    p.name = text(e, "name", p.id);
                    std::string ignored;
                    try {
                        p.path = decodePath(field(e, "path"), ignored);
                    } catch (const FormatError&) {
                        p.path.clear();
                        for (const json& x : field(e, "path")) p.path.push_back(uid(x, "path element"));
                    }
                    p.point = vecFrom(field(e, "point"));
                    st.probes.push_back(std::move(p));
                }
            }
            doc_->motionStudy_ = std::move(st);
        }
        if (j.contains("animation") && !j.at("animation").is_null()) {
            const json& v = j.at("animation");
            if (!v.is_object()) bad("animation must be an object");
            AssemblyAnimation an;
            an.fps = number(v, "fps");
            double last = -1.0;
            for (const json& e : field(v, "keyframes")) {
                AnimationKeyframe f;
                f.time = number(e, "time");
                if (!std::isfinite(f.time) || !(f.time > last)) bad("animation: keyframe times must increase");
                last = f.time;
                f.label = text(e, "label");
                const std::string ease = text(e, "ease", "linear");
                const auto ez = animationEaseFromString(ease);
                if (!ez) bad("animation: unknown ease '" + ease + "'");
                f.ease = *ez;
                if (e.contains("placements"))
                    for (const json& p : e.at("placements")) f.placements.emplace_back(uid(field(p, "occurrence"), "occurrence"), placementFrom(field(p, "placement"), version_));
                if (e.contains("visibility"))
                    for (const json& p : e.at("visibility")) f.visibility.emplace_back(uid(field(p, "occurrence"), "occurrence"), flag(p, "visible"));
                if (e.contains("camera")) {
                    const json& c = e.at("camera");
                    AnimationCamera cam;
                    cam.position = vecFrom(field(c, "position"));
                    cam.target = vecFrom(field(c, "target"));
                    cam.up = vecFrom(field(c, "up"));
                    cam.fov = number(c, "fov");
                    f.camera = cam;
                }
                if (e.contains("explode")) {
                    const json& c = e.at("explode");
                    AnimationExplode ex;
                    ex.view = static_cast<int>(number(c, "view"));
                    ex.progress = number(c, "progress");
                    f.explode = ex;
                }
                an.keyframes.push_back(std::move(f));
            }
            if (!std::isfinite(an.fps) || !(an.fps > 0.0) || an.fps > 240.0) bad("animation: fps must lie in (0, 240]");
            doc_->animation_ = std::move(an);
        }
    }

    void readSavedViews(const json& j) {
        if (j.contains("sections")) {
            for (const json& e : j.at("sections")) {
                modeling::SavedSection s;
                s.id = text(e, "id");
                s.name = text(e, "name", s.id);
                const std::string plane = text(e, "plane", "X");
                const auto axis = modeling::sectionAxisFromString(plane);
                if (!axis || *axis == modeling::SectionAxis::Datum) bad("section '" + s.id + "': unknown plane '" + plane + "'");
                s.axis = *axis;
                s.offset = e.contains("offset") ? number(e, "offset") : 0.0;
                if (!std::isfinite(s.offset)) bad("section '" + s.id + "': offset is not finite");
                s.flip = e.contains("flip") ? flag(e, "flip") : false;
                s.visible = e.contains("visible") ? flag(e, "visible") : true;
                doc_->sections_.push_back(std::move(s));
            }
        }
        if (j.contains("measurements")) {
            for (const json& e : j.at("measurements")) {
                SavedAssemblyMeasurement m;
                m.id = text(e, "id");
                m.label = text(e, "label", m.id);
                const std::string type = text(e, "type");
                const auto t = modeling::measurementTypeFromString(type);
                if (!t) bad("measurement '" + m.id + "': unknown type '" + type + "'");
                m.type = *t;
                auto readOne = [&](const json& r) {
                    std::string ignored;
                    try {
                        return readRef(r, ignored);
                    } catch (const FormatError&) {
                        // Вхождения верхнего уровня больше нет: путь сохраняется как есть.
                        GeometryRef ref;
                        for (const json& v : field(r, "path")) ref.path.push_back(uid(v, "path element"));
                        ref.element.kind = kindFrom(text(r, "kind", "face"));
                        if (r.contains("index") && !r.at("index").is_null()) ref.element.index = uid(r.at("index"), "element index");
                        ref.element.name = text(r, "name");
                        return ref;
                    }
                };
                m.a = readOne(field(e, "a"));
                if (e.contains("b")) m.b = readOne(e.at("b"));
                if (modeling::measurementOperands(m.type) == 2 && !m.b)
                    bad("measurement '" + m.id + "': the second element is missing");
                m.value = e.contains("value") ? number(e, "value") : 0.0;
                m.unit = text(e, "unit", modeling::measurementUnit(m.type));
                doc_->measurements_.push_back(std::move(m));
            }
        }
    }

    // Таблица исполнений (v3). Состояние вхождений и сопряжений в файле — активного
    // исполнения; base — значения без исполнения, placements — положения других исполнений.
    // Таблица исполнений из JSON: столбцы, строки, базовые значения, положения (v12 — и деталей
    // гибких подсборок). base — только если записан (hasBase).
    ConfigurationState readConfigurationState(const json& c, bool& hasBase) {
        if (!c.is_object()) bad("configurations must be an object");
        ConfigurationState st;
        AssemblyConfigurationTable& table = st.table;
        for (const json& col : field(c, "columns")) {
            AssemblyConfigurationColumn column;
            const std::string kind = text(col, "kind");
            const auto k = assemblyColumnKindFromString(kind);
            if (!k) bad("configurations: unknown column kind '" + kind + "'");
            if (version_ < 20 && (*k == AssemblyColumnKind::Fixed || *k == AssemblyColumnKind::Placement ||
                                  *k == AssemblyColumnKind::Color || *k == AssemblyColumnKind::PatternCount))
                bad("configurations: column kind '" + kind + "' needs format version 20");
            const bool featureColumn =
                *k == AssemblyColumnKind::FeatureSuppression || *k == AssemblyColumnKind::FeatureParameter;
            if (version_ < 32 && (featureColumn || col.contains("parameter")))
                bad("configurations: column kind '" + kind + "' needs format version 32");
            column.kind = *k;
            if (*k == AssemblyColumnKind::FeatureParameter) column.parameter = text(col, "parameter");
            column.target = uid(field(col, "target"), "configuration column target");
            table.columns.push_back(column);
        }
        for (const json& r : field(c, "rows")) {
            AssemblyConfiguration row;
            row.designation = text(r, "designation");
            row.name = text(r, "name");
            for (const json& cell : field(r, "cells")) {
                if (!cell.is_string()) bad("configurations: cells must be strings");
                row.cells.push_back(cell.get<std::string>());
            }
            table.rows.push_back(std::move(row));
        }
        table.active = text(c, "active");
        hasBase = c.contains("base");
        if (hasBase) {
            for (const json& cell : c.at("base")) {
                if (!cell.is_string()) bad("configurations: base values must be strings");
                st.base.push_back(cell.get<std::string>());
            }
            if (st.base.size() != table.columns.size())
                bad("configurations: base has " + std::to_string(st.base.size()) + " values, the table has " +
                    std::to_string(table.columns.size()) + " columns");
        }
        if (c.contains("placements")) {
            for (const json& p : c.at("placements")) {
                const std::string designation = text(p, "configuration");
                auto& poses = st.placements[designation];
                for (const json& o : field(p, "occurrences"))
                    poses[uid(field(o, "occurrence"), "occurrence id")] = placementFrom(field(o, "placement"), version_);
                if (version_ >= 12 && p.contains("flex")) {
                    for (const json& f : p.at("flex")) {
                        OccurrencePath path;
                        for (const json& e : field(f, "path")) path.push_back(uid(e, "path element"));
                        FlexiblePose pose;
                        pose.placement = placementFrom(field(f, "placement"), version_);
                        pose.fixed = flag(f, "fixed");
                        flexPending_.push_back({designation, uid(field(f, "occurrence"), "occurrence id"), std::move(path), pose});
                    }
                }
            }
        }
        return st;
    }

    // Положения деталей гибких подсборок исполнений: локальные ID пути переводятся в ID вхождений
    // загруженного состава (как положения активного исполнения, readFlexible).
    void resolveConfigurationFlex(ConfigurationState& st) {
        for (const PendingConfigFlex& f : flexPending_) {
            const Occurrence* top = doc_->findOccurrence(f.occurrence);
            if (!top) continue;
            OccurrencePath path;
            DefinitionId current = top->definition;
            bool lost = false;
            for (OccurrenceId local : f.path) {
                const auto& occs = doc_->definitions_[current].occurrences;
                auto it = std::find_if(occs.begin(), occs.end(), [&](const Occurrence& o) { return o.sourceId.value_or(o.id) == local; });
                if (it == occs.end()) {
                    lost = true;
                    break;
                }
                path.push_back(it->id);
                current = it->definition;
            }
            if (!lost) st.flexPlacements[f.designation][f.occurrence][path] = f.pose;
        }
        flexPending_.clear();
    }

    void readConfigurations(const json& j) {
        if (!j.contains("configurations")) return;
        bool hasBase = false;
        ConfigurationState st = readConfigurationState(j.at("configurations"), hasBase);
        resolveConfigurationFlex(st);
        if (auto s = doc_->checkConfigurationTable(st.table); !s) bad("configurations: " + s.error().message);
        doc_->configurationPlacements_ = std::move(st.placements);
        doc_->configurationFlexPlacements_ = std::move(st.flexPlacements);
        doc_->configurations_ = std::move(st.table);
        doc_->configurationBase_ = std::move(st.base);
        // Без base (файл записан не этой программой): базовые значения — состояние в файле.
        doc_->captureConfiguration();
    }

    void readGenerators(const json& j) {
        if (j.contains("next") && j.at("next").contains("generator")) doc_->nextGenerator_ = uid(j.at("next").at("generator"), "next");
        if (!j.contains("generators")) return;
        if (version_ < 25) bad("generators need format version 25");
        for (const json& g : field(j, "generators")) {
            GeneratorRecord r;
            r.id = uid(field(g, "id"), "generator id");
            r.kind = text(g, "kind");
            r.name = text(g, "name");
            r.occurrence = uid(field(g, "occurrence"), "generator occurrence");
            if (!field(g, "params").is_object()) bad("generator parameters must be an object");
            r.params = field(g, "params").dump();
            if (g.contains("owned")) {
                if (version_ < 35) bad("owned of a generator needs format version 35");
                if (!g.at("owned").is_object()) bad("owned of a generator must be an object");
                r.owned = g.at("owned").dump();
            }
            for (const GeneratorRecord& other : doc_->generators_)
                if (other.id == r.id) bad("repeated generator id");
            doc_->nextGenerator_ = std::max<GeneratorId>(doc_->nextGenerator_, r.id + 1);
            doc_->generators_.push_back(std::move(r));
        }
    }

    ChainTolerance readChainTolerance(const json& o) {
        ChainTolerance t;
        const std::string kind = text(o, "kind", "none");
        if (kind == "class") t.kind = ChainToleranceKind::Class, t.cls = text(o, "class");
        else if (kind == "limits") {
            t.kind = ChainToleranceKind::Limits;
            t.upper = number(o, "upper");
            t.lower = number(o, "lower");
        } else if (kind == "contact") t.kind = ChainToleranceKind::Contact;
        else if (kind != "none") bad("unknown tolerance kind '" + kind + "'");
        return t;
    }

    // v30: tolerance chains. A path to a component that is gone is kept as written (the chain is diagnosed).
    void readToleranceChains(const json& j) {
        if (!j.contains("toleranceChains") && !j.contains("dimensionTolerances")) return;
        if (version_ < 30) bad("tolerance chains need format version 30");
        auto readOne = [&](const json& r) {
            std::string ignored;
            try {
                return readRef(r, ignored);
            } catch (const FormatError&) {
                GeometryRef ref;
                for (const json& v : field(r, "path")) ref.path.push_back(uid(v, "path element"));
                ref.element.kind = kindFrom(text(r, "kind", "face"));
                if (r.contains("index") && !r.at("index").is_null()) ref.element.index = uid(r.at("index"), "element index");
                ref.element.name = text(r, "name");
                return ref;
            }
        };
        if (j.contains("toleranceChains"))
            for (const json& e : j.at("toleranceChains")) {
                ToleranceChain c;
                c.id = text(e, "id");
                if (c.id.empty()) bad("tolerance chain without an id");
                c.name = text(e, "name", c.id);
                c.a = readOne(field(e, "a"));
                c.b = readOne(field(e, "b"));
                c.risk = number(e, "risk");
                if (e.contains("required"))
                    c.required = ChainRequirement{number(e.at("required"), "upper"), number(e.at("required"), "lower")};
                if (e.contains("type")) {
                    if (version_ < 39) bad("tolerance chain type needs format version 39");
                    const std::string type = text(e, "type");
                    if (type == "planar") c.type = ChainType::Planar;
                    else if (type == "angular") c.type = ChainType::Angular;
                    else if (type != "linear") bad("unknown tolerance chain type '" + type + "'");
                }
                for (const json& o : field(e, "links")) {
                    ChainLink l;
                    l.name = text(o, "name");
                    const std::string kind = text(o, "kind", "manual");
                    l.kind = kind == "mate" ? ChainLinkKind::Mate : kind == "part" ? ChainLinkKind::Part : ChainLinkKind::Manual;
                    if (o.contains("mate")) l.mate = uid(o.at("mate"), "link mate");
                    l.dimension = text(o, "dimension");
                    l.from = readOne(field(o, "from"));
                    l.to = readOne(field(o, "to"));
                    l.tolerance = readChainTolerance(field(o, "tolerance"));
                    l.law = {number(o, "lambda"), number(o, "alpha")};
                    if (o.contains("angle")) {
                        if (version_ < 39) bad("angular tolerance of a chain link needs format version 39");
                        l.angle = readChainTolerance(o.at("angle"));
                    }
                    c.links.push_back(std::move(l));
                }
                for (const ToleranceChain& other : doc_->toleranceChains_)
                    if (other.id == c.id) bad("repeated tolerance chain id");
                doc_->toleranceChains_.push_back(std::move(c));
            }
        if (j.contains("dimensionTolerances"))
            for (const json& e : j.at("dimensionTolerances"))
                doc_->dimensionTolerances_.push_back(
                    {uid(field(e, "definition"), "definition"), text(e, "dimension"), readChainTolerance(e)});
    }

    void readPipeRoutes(const json& j) {
        if (j.contains("next") && j.at("next").contains("pipeRoute")) doc_->nextPipeRoute_ = uid(j.at("next").at("pipeRoute"), "next");
        if (!j.contains("pipeRoutes")) return;
        if (version_ < 28) bad("pipeline routes need format version 28");
        for (const json& g : field(j, "pipeRoutes")) {
            PipeRouteRecord r;
            r.id = uid(field(g, "id"), "route id");
            r.name = text(g, "name");
            r.occurrence = uid(field(g, "occurrence"), "route occurrence");
            if (!field(g, "params").is_object()) bad("route parameters must be an object");
            r.params = field(g, "params").dump();
            for (const PipeRouteRecord& other : doc_->pipeRoutes_)
                if (other.id == r.id) bad("repeated route id");
            doc_->nextPipeRoute_ = std::max<PipeRouteId>(doc_->nextPipeRoute_, r.id + 1);
            doc_->pipeRoutes_.push_back(std::move(r));
        }
    }

    void readHarnesses(const json& j) {
        const bool next = j.contains("next");
        if (next && j.at("next").contains("connector")) doc_->nextConnector_ = uid(j.at("next").at("connector"), "next");
        if (next && j.at("next").contains("harness")) doc_->nextHarness_ = uid(j.at("next").at("harness"), "next");
        if (version_ < 29 && (j.contains("connectors") || j.contains("harnesses"))) bad("connectors and harnesses need format version 29");
        if (j.contains("connectors"))
            for (const json& g : field(j, "connectors")) {
                ConnectorRecord r;
                r.id = uid(field(g, "id"), "connector id");
                r.name = text(g, "name");
                r.type = text(g, "type");
                r.occurrence = uid(field(g, "occurrence"), "connector occurrence");
                for (const ConnectorRecord& other : doc_->connectors_)
                    if (other.id == r.id || other.name == r.name) bad("repeated connector");
                doc_->nextConnector_ = std::max<ConnectorId>(doc_->nextConnector_, r.id + 1);
                doc_->connectors_.push_back(std::move(r));
            }
        if (j.contains("harnesses"))
            for (const json& g : field(j, "harnesses")) {
                HarnessRecord r;
                r.id = uid(field(g, "id"), "harness id");
                r.name = text(g, "name");
                r.occurrence = uid(field(g, "occurrence"), "harness occurrence");
                if (!field(g, "params").is_object()) bad("harness parameters must be an object");
                r.params = field(g, "params").dump();
                for (const HarnessRecord& other : doc_->harnesses_)
                    if (other.id == r.id) bad("repeated harness id");
                doc_->nextHarness_ = std::max<HarnessId>(doc_->nextHarness_, r.id + 1);
                doc_->harnesses_.push_back(std::move(r));
            }
    }

    void readStrictPublications(const json& j) {
        if (!j.contains("strictPublications")) return;
        if (version_ < 38) bad("strictPublications needs format version 38");
        if (!j.at("strictPublications").is_boolean()) bad("strictPublications must be a boolean");
        doc_->strictPublications_ = j.at("strictPublications").get<bool>();
    }

    void readLayout(const json& j) {
        if (!j.contains("layout")) return;
        if (version_ < 22) bad("layout needs format version 22");
        const json& l = j.at("layout");
        if (!l.is_object() || !l.contains("sketch")) bad("layout needs a sketch");
        auto sketch = modeling::sketchDataFromJson(l.at("sketch").dump());
        if (!sketch) bad(sketch.error().code, "layout sketch: " + sketch.error().message);
        LayoutSketch layout;
        layout.data = std::move(sketch).value();
        const json& t = field(l, "thickness");
        if (!t.is_number() || !(t.get<double>() > 0.0)) bad("layout: thickness must be > 0");
        layout.thickness = t.get<double>();
        for (const json& p : field(l, "parts")) {
            const DefinitionId definition = mapDefinition(field(p, "definition"));
            if (definition == 0) bad("layout: a part cannot be the root assembly");
            layout.parts.push_back({text(p, "block"), definition});
        }
        for (const json& b : field(l, "bindings")) {
            LayoutBinding binding;
            binding.instance = uid(field(b, "instance"), "layout instance");
            binding.occurrence = uid(field(b, "occurrence"), "layout occurrence");
            const json& level = field(b, "level");
            if (!level.is_number_integer()) bad("layout: level must be an integer");
            binding.level = level.get<int>();
            if (b.contains("path")) {
                if (version_ < 38) bad("layout: a binding path needs format version 38");
                if (!b.at("path").is_array() || b.at("path").size() < 2) bad("layout: a binding path is a list of at least two component ids");
                for (const json& id : b.at("path")) binding.path.push_back(uid(id, "layout binding path"));
                if (binding.path.back() != binding.occurrence) bad("layout: a binding path ends at the bound component");
            }
            layout.bindings.push_back(binding);
        }
        doc_->layout_ = std::move(layout);
    }

    // Данные определений встроенных подсборок: сопряжения и массивы (v7/v12), исполнения (v12).
    void readDefinitionData(const json& j) {
        if (!j.contains("definitions")) return;
        for (const json& d : j.at("definitions")) {
            if (!d.contains("mates") && !d.contains("patterns") && !d.contains("configurations")) continue;
            const DefinitionId container = mapDefinition(field(d, "id"));
            Definition& def = doc_->definitions_[container];
            if (def.kind != DefinitionKind::Assembly || !def.source.empty() || def.variant)
                bad("mates, patterns and configurations are written only for embedded subassemblies");
            if (d.contains("mates")) readMateList(d.at("mates"), container, def.mates);
            if (d.contains("patterns")) {
                if (version_ < 12) bad("definition patterns need format version 12");
                readPatternList(d.at("patterns"), container, def.patterns);
            }
            if (d.contains("configurations")) {
                if (version_ < 12) bad("definition configurations need format version 12");
                bool hasBase = false;
                ConfigurationState st = readConfigurationState(d.at("configurations"), hasBase);
                resolveConfigurationFlex(st);
                def.configurations = std::move(st);
            }
        }
    }

    // Определения-исполнения встроенных подсборок: состав строится активацией исполнения.
    void readVariants() {
        for (DefinitionId id : variants_) {
            if (auto s = doc_->refillVariant(id, options_); !s) {
                Definition& d = doc_->definitions_[id];
                SourceDiagnostic diag;
                diag.definition = id;
                diag.name = d.name;
                diag.source = d.variant ? d.name : std::string();
                diag.status = SourceStatus::AssemblyMissing;
                diag.message = s.error().message + "; the configuration is empty";
                affected_.insert(id);
                report_->sources.push_back(std::move(diag));
            }
        }
    }

    // Перепроверка сопряжений, затронутых изменёнными/отсутствующими источниками, и отчёт.
    void readAssemblyFeatures(const json& j) {
        std::string ignored;
        auto paths = [&](const json& a) {
            if (!a.is_array()) bad("component paths must be an array");
            std::vector<OccurrencePath> out;
            for (const json& p : a) out.push_back(decodePath(p, ignored));
            return out;
        };
        auto placementFromJson = [&](const json& a) {
            FeaturePlacement out;
            out.u = number(a, "u");
            out.v = number(a, "v");
            out.origin = vecFrom(field(a, "origin"));
            out.normal = vecFrom(field(a, "normal"));
            out.xAxis = vecFrom(field(a, "x"));
            if (a.contains("face")) out.face = readRef(a.at("face"), ignored);
            return out;
        };
        if (j.contains("assemblyFeatures")) {
            if (version_ < 24) bad("assembly features need format version 24");
            if (!j.at("assemblyFeatures").is_array()) bad("assemblyFeatures must be an array");
            for (const json& a : j.at("assemblyFeatures")) {
                AssemblyFeature f;
                f.id = text(a, "id");
                f.name = text(a, "name");
                const auto kind = assemblyFeatureKindFromString(text(a, "kind"));
                if (f.id.empty() || !kind) bad("invalid assembly feature");
                f.kind = *kind;
                f.suppressed = flag(a, "suppressed");
                f.targets = paths(field(a, "targets"));
                f.placement = placementFromJson(field(a, "placement"));
                const std::string profile = text(a, "profile");
                f.profile = profile == "circle"   ? CutProfile::Circle
                            : profile == "sketch" ? CutProfile::Sketch
                                                  : CutProfile::Rectangle;
                if (version_ < 32 && (f.profile == CutProfile::Sketch || a.contains("sketch")))
                    bad("a cut by a sketch needs format version 32");
                if (a.contains("sketch")) {
                    auto sketch = modeling::sketchDataFromJson(a.at("sketch").dump());
                    if (!sketch) bad(sketch.error().code, "assembly feature sketch: " + sketch.error().message);
                    f.sketch = std::move(sketch).value();
                }
                if (f.profile == CutProfile::Sketch && !f.sketch) bad("assembly feature: the cut by a sketch has no sketch");
                f.width = number(a, "width");
                f.height = number(a, "height");
                f.diameter = number(a, "diameter");
                f.depth = number(a, "depth");
                const std::string hole = text(a, "holeType");
                f.holeType = hole == "counterbore"   ? AssemblyHoleType::Counterbore
                             : hole == "countersink" ? AssemblyHoleType::Countersink
                                                     : AssemblyHoleType::Simple;
                f.headDiameter = number(a, "headDiameter");
                f.headDepth = number(a, "headDepth");
                f.headAngle = number(a, "headAngle");
                for (const json& e : field(a, "edges")) f.edges.push_back(readRef(e, ignored));
                f.radius = number(a, "radius");
                f.distance = number(a, "distance");
                for (const AssemblyFeature& other : doc_->features_)
                    if (other.id == f.id) bad("duplicate assembly feature " + f.id);
                doc_->features_.push_back(std::move(f));
            }
        }
        if (!j.contains("holeSeries")) return;
        if (version_ < 24) bad("hole series need format version 24");
        if (!j.at("holeSeries").is_array()) bad("holeSeries must be an array");
        for (const json& a : j.at("holeSeries")) {
            HoleSeries h;
            h.id = text(a, "id");
            if (h.id.empty() || doc_->findHoleSeries(h.id)) bad("invalid hole series id");
            h.spec.name = text(a, "name");
            h.spec.thread = static_cast<int>(uid(field(a, "thread"), "thread size"));
            h.spec.pitch = number(a, "pitch");
            h.spec.standard = text(a, "standard");
            h.spec.row = static_cast<int>(uid(field(a, "row"), "clearance row"));
            h.spec.tappedLast = flag(a, "tappedLast");
            h.spec.threadDepth = number(a, "threadDepth");
            h.spec.start = placementFromJson(field(a, "start"));
            h.spec.parts = paths(field(a, "parts"));
            // A file without the key (v31 and older) keeps its series manual: opening it, or activating a
            // configuration, must not rewrite holes in the part documents by itself.
            h.autoUpdate = false;
            if (a.contains("autoUpdate")) {
                if (version_ < 32) bad("autoUpdate of a hole series needs format version 32");
                h.autoUpdate = flag(a, "autoUpdate");
            }
            for (const json& m : field(a, "members")) {
                HoleSeriesMember member;
                member.path = decodePath(field(m, "path"), ignored);
                member.role = text(m, "role") == "tapped" ? SeriesHoleRole::Tapped : SeriesHoleRole::Clearance;
                member.featureId = text(m, "feature");
                member.stamp = text(m, "stamp");
                if (auto def = doc_->terminalDefinition(member.path)) member.definition = def.value();
                h.members.push_back(std::move(member));
            }
            if (a.contains("fastener")) {
                const json& x = a.at("fastener");
                SeriesFastener f;
                f.screwStandard = text(x, "screw");
                f.nutStandard = text(x, "nut");
                f.headWasherStandard = text(x, "headWasher");
                f.nutWasherStandard = text(x, "nutWasher");
                f.protrusionPitches = number(x, "protrusionPitches");
                f.engagement = number(x, "engagement");
                f.strengthClass = text(x, "strengthClass");
                f.length = number(x, "length");
                for (const json& id : field(x, "occurrences")) f.occurrences.push_back(uid(id, "occurrence id"));
                h.fastener = std::move(f);
            }
            doc_->series_.push_back(std::move(h));
        }
    }

    void readRepresentations(const json& j) {
        if (!j.contains("representations")) return;
        if (version_ < 23) bad("representations need format version 23");
        const json& list = j.at("representations");
        if (!list.is_array()) bad("representations must be an array");
        auto paths = [&](const json& a, const char* what) {
            std::vector<std::vector<std::uint32_t>> out;
            if (!a.is_array()) bad(std::string(what) + " must be an array of occurrence paths");
            for (const json& p : a) {
                if (!p.is_array() || p.empty()) bad(std::string(what) + ": an occurrence path is a non-empty array");
                std::vector<std::uint32_t> path;
                for (const json& id : p) path.push_back(uid(id, "occurrence id"));
                out.push_back(std::move(path));
            }
            return out;
        };
        for (const json& r : list) {
            SimplifiedRepresentation x;
            x.id = uid(field(r, "id"), "representation id");
            x.name = text(r, "name");
            const json& rules = field(r, "rules");
            x.rules.minSize = number(rules, "minSize");
            x.rules.excludeFasteners = flag(rules, "fasteners");
            x.rules.excludeInternal = flag(rules, "internal");
            x.rules.exclude = paths(field(rules, "exclude"), "exclude");
            x.rules.keep = paths(field(rules, "keep"), "keep");
            if (x.id == 0 || x.rules.minSize < 0.0) bad("invalid representation");
            for (const SimplifiedRepresentation& other : doc_->representations_)
                if (other.id == x.id) bad("duplicate representation id " + std::to_string(x.id));
            doc_->nextRepresentation_ = std::max(doc_->nextRepresentation_, x.id + 1);
            doc_->representations_.push_back(std::move(x));
        }
    }

    void finish() {
        for (Definition& def : doc_->definitions_)
            if (def.kind == DefinitionKind::Part) doc_->updateLinkSummary(def);
        ReplaceReport rr;
        doc_->revalidateMates(rr);
        std::map<MateId, std::string> broken(rr.broken.begin(), rr.broken.end());
        std::set<MateId> remapped(rr.remapped.begin(), rr.remapped.end());
        std::vector<const DocumentMate*> all;
        for (const auto* list : doc_->mateLists())
            for (const DocumentMate& m : *list)
                if (m.id < 0x80000000u) all.push_back(&m);  // сопряжения внешних подсборок — не из этого файла
        for (const DocumentMate* mp : all) {
            const DocumentMate& m = *mp;
            const auto t = touched_.find(m.id);
            const bool isBroken = broken.count(m.id) > 0;
            if (t == touched_.end() && !isBroken && !remapped.count(m.id)) continue;
            MateLoadDiagnostic diag;
            diag.mate = m.id;
            diag.name = m.spec.name;
            if (t != touched_.end())
                for (DefinitionId d : t->second)
                    if (d != 0) diag.definitions.push_back(d);
            std::string sources;
            for (DefinitionId d : diag.definitions) {
                if (!sources.empty()) sources += ", ";
                const Definition& def = doc_->definitions_[d];
                sources += "'" + def.name + "'" + (def.source.empty() ? std::string() : " (" + def.source + ")");
            }
            if (isBroken) {
                diag.outcome = MateOutcome::Broken;
                diag.message = "broken: " + broken.at(m.id);
            } else if (remapped.count(m.id)) {
                diag.outcome = MateOutcome::Remapped;
                diag.message = "references found again on the changed geometry of " + sources;
            } else {
                diag.outcome = MateOutcome::Kept;
                diag.message = "references unchanged; geometry of " + sources + " is the saved one";
            }
            report_->mates.push_back(std::move(diag));
        }
        // Lightweight load with nothing changed: the pattern instances are the saved ones.
        if (doc_->pendingGeometry() == 0 || !affected_.empty())
            if (auto u = doc_->updatePatterns(); !u) report_->warnings.push_back(u.error().message);
    }

    const LoadOptions& options_;
    AssemblyDocument* doc_ = nullptr;
    LoadReport* report_ = nullptr;
    int version_ = 0;
    std::map<std::uint32_t, DefinitionId> defMap_;
    std::map<DefinitionId, std::uint32_t> savedRevision_;
    std::set<DefinitionId> affected_;  // источник изменён или не загрузился
    std::map<MateId, std::set<DefinitionId>> touched_;
    std::set<OccurrenceId> occurrenceIds_;
    std::set<MateId> mateIds_;
    std::map<OccurrenceId, const json*> pendingFlex_;
    MateId nextMate_ = 1;
    PatternId nextPattern_ = 1;
    PatternId maxPatternId_ = 0;
    std::vector<DefinitionId> variants_;
    struct PendingConfigFlex {
        std::string designation;
        OccurrenceId occurrence = 0;
        OccurrencePath path;
        FlexiblePose pose;
    };
    std::vector<PendingConfigFlex> flexPending_;
};

Result<LoadedAssembly> AssemblyDocument::fromJson(std::string_view json, const LoadOptions& options) {
    JsonLoader loader(options);
    return loader.load(json);
}

Status AssemblyDocument::saveFile(const std::string& path, const SaveOptions& options) const {
    auto text = toJson(options);
    if (!text) return text.error();
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return Status::failure(ErrorCode::IoError, "cannot open '" + path + "' for writing");
    out << text.value();
    out.close();
    if (!out) return Status::failure(ErrorCode::IoError, "cannot write '" + path + "'");
    return std::monostate{};
}

LoadOptions fileLoadOptions(std::shared_ptr<const modeling::FeatureRegistry> registry, std::string baseDirectory) {
    LoadOptions o;
    o.parts = filePartResolver(std::move(registry), baseDirectory);
    o.assemblies = [base = std::move(baseDirectory)](const std::string& source) -> Result<std::string> {
        std::filesystem::path p(source);
        if (p.is_relative() && !base.empty()) p = std::filesystem::path(base) / p;
        std::ifstream in(p, std::ios::binary);
        if (!in) return Error{ErrorCode::IoError, "cannot open '" + p.string() + "'"};
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (in.bad()) return Error{ErrorCode::IoError, "cannot read '" + p.string() + "'"};
        return text;
    };
    o.partText = o.assemblies;  // part files are read the same way: relative to the base directory
    return o;
}

Result<LoadedAssembly> AssemblyDocument::loadFile(const std::string& path,
                                                  std::shared_ptr<const modeling::FeatureRegistry> registry) {
    const LoadOptions options =
        fileLoadOptions(std::move(registry), std::filesystem::path(path).parent_path().string());
    auto text = options.assemblies(std::filesystem::path(path).filename().string());
    if (!text) return text.error();
    return fromJson(text.value(), options);
}

}  // namespace bendcore::assembly_v2
