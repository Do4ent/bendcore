// WebAssembly module of the drawing document (bendcore_drawing_wasm, docs/ui/DRAWING_UI.md).
//
// A drawing session holds the model document (a part document rebuilt from its JSON, or an
// assembly document with embedded geometry), the drawing document
// (bendcore::drawing_v2::document::DrawingDocument), the specification document of an assembly
// and a view cache. Sessions live in a registry and are addressed from JS by an integer handle.
//
// Arguments and results cross the boundary as JSON text: every entry point takes JSON strings
// and returns {"ok":true,"value":...} or {"ok":false,"code":...,"message":...} with the kernel
// ErrorCode; binary exports return a JS object {ok, value: Uint8Array}. The ES wrapper
// (bendcore_drawing_api.mjs) parses the text and throws KernelError on failure.
//
// Every edit of the drawing is a transaction: the sheet definitions are copied, the edit is
// applied and the document is updated against the model snapshot the drawing currently shows;
// if the update fails, the copy is restored and the error is returned. Changing the model (a
// part variable) does not touch the drawing: updateFromModel() takes a fresh snapshot and
// returns the update report (changed and dangling dimensions).
//
// Text needs a TrueType font (metrics for dimensions and title block, embedding into PDF). The
// module has no file system: JS passes the bytes of the font file with setFont() before the
// first session is created (docs/ui/DRAWING_UI.md, section "Font").

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/drawing_v2/drawing_document.hpp>
#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/kernel/material.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <Standard_Failure.hxx>
#include <Standard_Version.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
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
using nlohmann::json;
namespace k = bendcore::kernel;
namespace m = bendcore::modeling;
namespace dv = bendcore::drawing_v2;
namespace dd = bendcore::drawing_v2::document;
namespace vw = bendcore::drawing_v2::views;
namespace an = bendcore::drawing_v2::annotations;
namespace asmv = bendcore::assembly_v2;

namespace {

// Malformed argument from JS (wrong type, missing field, unknown value) -> InvalidInput.
struct InputError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
// Failure of a kernel call that carries its own code.
struct KernelFailure {
    k::Error error;
};

[[noreturn]] void raise(const k::Error& e) { throw KernelFailure{e}; }

template <typename T>
T take(k::Result<T> r) {
    if (!r) raise(r.error());
    return std::move(r).value();
}

std::string okText(const json& value) { return json{{"ok", true}, {"value", value}}.dump(); }
std::string failText(const std::string& code, const std::string& message) {
    return json{{"ok", false}, {"code", code}, {"message", message}}.dump();
}

template <typename Body>
std::string guarded(Body&& body) {
    try {
        return okText(body());
    } catch (const InputError& e) {
        return failText("InvalidInput", e.what());
    } catch (const KernelFailure& f) {
        return failText(k::toString(f.error.code), f.error.message);
    } catch (const json::exception& e) {
        return failText("InvalidInput", std::string("JSON: ") + e.what());
    } catch (const Standard_Failure& e) {
        return failText("OperationFailed", std::string("OCCT: ") + e.what());
    } catch (const std::exception& e) {
        return failText("OperationFailed", e.what());
    }
}

json parseArg(const std::string& text, const char* what) {
    try {
        return json::parse(text);
    } catch (const json::parse_error& e) {
        throw InputError(std::string(what) + ": not JSON: " + e.what());
    }
}

const std::shared_ptr<const m::FeatureRegistry>& registry() {
    static const std::shared_ptr<const m::FeatureRegistry> r = m::partRegistry();
    return r;
}

std::optional<dv::TrueTypeFont>& font() {
    static std::optional<dv::TrueTypeFont> f;
    return f;
}

const dv::TrueTypeFont& requireFont() {
    if (!font()) raise({k::ErrorCode::InvalidInput, "drawing: no font - call setFont() with the bytes of a TrueType font first"});
    return *font();
}

// ------------------------------------------------------------------ enums

template <typename E>
using Table = std::vector<std::pair<E, const char*>>;

template <typename E>
E enumFrom(const json& j, const Table<E>& table, const char* what) {
    if (!j.is_string()) throw InputError(std::string(what) + " must be a string");
    const std::string s = j.get<std::string>();
    for (const auto& [e, n] : table)
        if (s == n) return e;
    throw InputError(std::string("unknown ") + what + " '" + s + "'");
}
template <typename E>
std::string enumName(E v, const Table<E>& table) {
    for (const auto& [e, n] : table)
        if (e == v) return n;
    return table.front().second;
}

const Table<dv::GostFormat> kFormats = {{dv::GostFormat::A0, "A0"}, {dv::GostFormat::A1, "A1"}, {dv::GostFormat::A2, "A2"},
                                        {dv::GostFormat::A3, "A3"}, {dv::GostFormat::A4, "A4"}};
const Table<dv::Orientation> kOrient = {{dv::Orientation::Portrait, "portrait"}, {dv::Orientation::Landscape, "landscape"}};
const Table<dd::ViewKind> kViewKinds = {{dd::ViewKind::Base, "base"},
                                        {dd::ViewKind::Projected, "projected"},
                                        {dd::ViewKind::Axonometric, "axonometric"},
                                        {dd::ViewKind::Section, "section"},
                                        {dd::ViewKind::Detail, "detail"},
                                        {dd::ViewKind::Auxiliary, "auxiliary"},
                                        {dd::ViewKind::Flat, "flat"}};
const Table<an::HoleMarking> kHoleMarkings = {{an::HoleMarking::PerHole, "perHole"}, {an::HoleMarking::ByType, "byType"}};
const Table<vw::ProjectionMethod> kProjection = {{vw::ProjectionMethod::FirstAngle, "firstAngle"},
                                                 {vw::ProjectionMethod::ThirdAngle, "thirdAngle"}};
const Table<dd::SheetStyle> kSheetStyles = {{dd::SheetStyle::Eskd, "eskd"}, {dd::SheetStyle::Iso7200, "iso7200"}};
const Table<vw::SheetSide> kSides = {{vw::SheetSide::Above, "above"},
                                     {vw::SheetSide::Below, "below"},
                                     {vw::SheetSide::LeftOf, "leftOf"},
                                     {vw::SheetSide::RightOf, "rightOf"}};
const Table<vw::StandardView> kStandard = {{vw::StandardView::Front, "front"}, {vw::StandardView::Top, "top"},
                                           {vw::StandardView::Left, "left"},   {vw::StandardView::Right, "right"},
                                           {vw::StandardView::Bottom, "bottom"}, {vw::StandardView::Rear, "rear"}};
const Table<vw::Axonometry> kAxo = {{vw::Axonometry::Isometric, "isometric"}, {vw::Axonometry::Dimetric, "dimetric"}};
const Table<vw::SectionKind> kSecKinds = {{vw::SectionKind::Cut, "cut"}, {vw::SectionKind::Slice, "slice"}};
const Table<an::DimensionType> kDimTypes = {{an::DimensionType::Horizontal, "horizontal"}, {an::DimensionType::Vertical, "vertical"},
                                            {an::DimensionType::Aligned, "aligned"},       {an::DimensionType::Radius, "radius"},
                                            {an::DimensionType::Diameter, "diameter"},     {an::DimensionType::Angle, "angle"}};
const Table<an::ToleranceDisplay> kTolDisp = {{an::ToleranceDisplay::ClassOnly, "classOnly"},
                                              {an::ToleranceDisplay::Deviations, "deviations"},
                                              {an::ToleranceDisplay::ClassAndDeviations, "classAndDeviations"}};
const Table<an::RoughnessMethod> kRoughMethods = {{an::RoughnessMethod::Unspecified, "unspecified"},
                                                  {an::RoughnessMethod::MaterialRemoval, "materialRemoval"},
                                                  {an::RoughnessMethod::NoMaterialRemoval, "noMaterialRemoval"}};
const Table<an::GeometricCharacteristic> kGeomChars = {
    {an::GeometricCharacteristic::Straightness, "straightness"},
    {an::GeometricCharacteristic::Flatness, "flatness"},
    {an::GeometricCharacteristic::Roundness, "roundness"},
    {an::GeometricCharacteristic::Cylindricity, "cylindricity"},
    {an::GeometricCharacteristic::LineProfile, "lineProfile"},
    {an::GeometricCharacteristic::SurfaceProfile, "surfaceProfile"},
    {an::GeometricCharacteristic::Parallelism, "parallelism"},
    {an::GeometricCharacteristic::Perpendicularity, "perpendicularity"},
    {an::GeometricCharacteristic::Angularity, "angularity"},
    {an::GeometricCharacteristic::Position, "position"},
    {an::GeometricCharacteristic::Coaxiality, "coaxiality"},
    {an::GeometricCharacteristic::Symmetry, "symmetry"},
    {an::GeometricCharacteristic::CircularRunout, "circularRunout"},
    {an::GeometricCharacteristic::TotalRunout, "totalRunout"}};
const Table<vw::EdgeClass> kEdgeClasses = {{vw::EdgeClass::Sharp, "sharp"},
                                           {vw::EdgeClass::Smooth, "smooth"},
                                           {vw::EdgeClass::Silhouette, "silhouette"},
                                           {vw::EdgeClass::SectionCut, "sectionCut"}};
const Table<an::SpecSection> kSpecSections = {{an::SpecSection::Documentation, "documentation"},
                                              {an::SpecSection::Complexes, "complexes"},
                                              {an::SpecSection::AssemblyUnits, "assemblyUnits"},
                                              {an::SpecSection::Parts, "parts"},
                                              {an::SpecSection::StandardProducts, "standardProducts"},
                                              {an::SpecSection::OtherProducts, "otherProducts"},
                                              {an::SpecSection::Materials, "materials"},
                                              {an::SpecSection::Kits, "kits"}};

// ------------------------------------------------------------------ JSON helpers

std::string strOr(const json& j, const char* name, const std::string& def = {}) {
    if (!j.is_object() || !j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_string()) throw InputError(std::string(name) + " must be a string");
    return j.at(name).get<std::string>();
}
double numOr(const json& j, const char* name, double def) {
    if (!j.is_object() || !j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_number()) throw InputError(std::string(name) + " must be a number");
    const double v = j.at(name).get<double>();
    if (!std::isfinite(v)) throw InputError(std::string(name) + " must be finite");
    return v;
}
bool boolOr(const json& j, const char* name, bool def) {
    if (!j.is_object() || !j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_boolean()) throw InputError(std::string(name) + " must be a boolean");
    return j.at(name).get<bool>();
}
const json& need(const json& j, const char* name) {
    if (!j.is_object() || !j.contains(name) || j.at(name).is_null()) throw InputError(std::string("missing field '") + name + "'");
    return j.at(name);
}
vw::Vec3 vec3From(const json& j, const char* what) {
    if (!j.is_array() || j.size() != 3) throw InputError(std::string(what) + " must be [x, y, z]");
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}
dv::Point2 point2From(const json& j, const char* what) {
    if (j.is_array() && j.size() == 2) return {j[0].get<double>(), j[1].get<double>()};
    if (j.is_object()) return {numOr(j, "x", 0.0), numOr(j, "y", 0.0)};
    throw InputError(std::string(what) + " must be [x, y] or {x, y}");
}
json vec3Json(const vw::Vec3& v) { return json::array({v.x, v.y, v.z}); }
json pointJson(dv::Point2 p) { return json::array({p.x, p.y}); }

std::optional<vw::ScaleRatio> scaleFrom(const json& j) {
    if (j.is_null()) return std::nullopt;
    if (!j.is_array() || j.size() != 2 || !j[0].is_number_integer() || !j[1].is_number_integer())
        throw InputError("scale must be [num, den] or null");
    const vw::ScaleRatio s{j[0].get<int>(), j[1].get<int>()};
    for (const vw::ScaleRatio& g : vw::gostScales())
        if (g.num == s.num && g.den == s.den) return s;
    throw InputError("scale " + std::to_string(s.num) + ":" + std::to_string(s.den) + " is not in the GOST 2.302 series");
}
json scaleJson(const std::optional<vw::ScaleRatio>& s) {
    if (!s) return nullptr;
    return {{"ratio", json::array({s->num, s->den})}, {"label", s->label()}};
}

dd::SheetFormat formatFrom(const json& j, const dd::SheetFormat& base = {}) {
    dd::SheetFormat f = base;
    if (j.contains("format")) f.base = enumFrom(j.at("format"), kFormats, "sheet format");
    if (j.contains("multiplier")) f.multiplier = j.at("multiplier").get<int>();
    if (j.contains("orientation")) f.orientation = enumFrom(j.at("orientation"), kOrient, "orientation");
    take(dv::gostSheet(f.base, f.multiplier, f.orientation));  // checks the combination
    return f;
}

json titleJson(const dd::TitleFields& t) {
    auto row = [](const dv::SignatureRow& r) { return json{{"surname", r.surname}, {"date", r.date}}; };
    return {{"designation", t.designation}, {"name", t.name},         {"material", t.material},
            {"mass", t.mass},               {"litera", t.litera},     {"organization", t.organization},
            {"developer", row(t.developer)}, {"checker", row(t.checker)}, {"techControl", row(t.techControl)},
            {"normControl", row(t.normControl)}, {"approver", row(t.approver)},
            // ISO 7200 fields (the shared ones are the ESKD fields above).
            {"documentType", t.documentType}, {"documentStatus", t.documentStatus}, {"revision", t.revision},
            {"issueDate", t.issueDate}, {"language", t.language}, {"department", t.department}};
}
// Only the fields present in j are changed.
void titleApply(dd::TitleFields& t, const json& j) {
    if (!j.is_object()) throw InputError("title fields must be an object");
    for (auto [name, field] : std::initializer_list<std::pair<const char*, std::string*>>{
             {"designation", &t.designation}, {"name", &t.name}, {"material", &t.material},
             {"mass", &t.mass}, {"litera", &t.litera}, {"organization", &t.organization},
             {"documentType", &t.documentType}, {"documentStatus", &t.documentStatus}, {"revision", &t.revision},
             {"issueDate", &t.issueDate}, {"language", &t.language}, {"department", &t.department}}) {
        if (j.contains(name)) *field = strOr(j, name);
    }
    for (auto [name, row] : std::initializer_list<std::pair<const char*, dv::SignatureRow*>>{
             {"developer", &t.developer}, {"checker", &t.checker}, {"techControl", &t.techControl},
             {"normControl", &t.normControl}, {"approver", &t.approver}}) {
        if (!j.contains(name)) continue;
        const json& r = j.at(name);
        if (r.contains("surname")) row->surname = strOr(r, "surname");
        if (r.contains("date")) row->date = strOr(r, "date");
    }
}

an::RoughnessSpec roughFrom(const json& j) {
    an::RoughnessSpec r;
    if (j.contains("method")) r.method = enumFrom(j.at("method"), kRoughMethods, "roughness method");
    r.parameter = strOr(j, "parameter", "Ra");
    r.value = strOr(j, "value");
    r.process = strOr(j, "process");
    r.heightFactor = numOr(j, "heightFactor", 2.5);
    return r;
}
json roughJson(const an::RoughnessSpec& r) {
    return {{"method", enumName(r.method, kRoughMethods)}, {"parameter", r.parameter}, {"value", r.value}, {"process", r.process}};
}

json propertiesJson(const dd::ModelProperties& p) {
    return {{"designation", p.designation}, {"name", p.name}, {"material", p.material},
            {"density", p.density ? json(*p.density) : json(nullptr)}, {"developer", p.developer},
            {"organization", p.organization}};
}
void propertiesApply(dd::ModelProperties& p, const json& j) {
    if (!j.is_object()) throw InputError("model properties must be an object");
    if (j.contains("designation")) p.designation = strOr(j, "designation");
    if (j.contains("name")) p.name = strOr(j, "name");
    if (j.contains("material")) p.material = strOr(j, "material");
    if (j.contains("developer")) p.developer = strOr(j, "developer");
    if (j.contains("organization")) p.organization = strOr(j, "organization");
    if (j.contains("density")) {
        if (j.at("density").is_null()) {
            p.density.reset();
        } else {
            const double d = numOr(j, "density", 0.0);
            if (d <= 0) throw InputError("density must be > 0 kg/m3");
            p.density = d;
        }
    }
}

// ------------------------------------------------------------------ sessions

// A change of the model recorded in the undo history of the drawing (docs/ui/DRAWING_UI.md,
// "Отмена и модель"). The history entry (a DrawingEditState and a label "<method>@<serial>") holds
// the drawing as it was; this record holds the rest of what the change touched:
//   - setVariable / setConfigurationCell: the part document before and after (JSON text);
//   - updateFromModel: the model snapshot the drawing showed before and after.
// Undo and redo apply it next to the drawing state and then update the drawing against the
// snapshot it shows.
struct ModelStep {
    std::string partBefore, partAfter;
    std::optional<dd::ModelSnapshot> shownBefore, shownAfter;
};

struct Session {
    dd::ModelKind kind = dd::ModelKind::Part;
    std::unique_ptr<m::PartDocument> part;
    std::shared_ptr<asmv::AssemblyDocument> assembly;
    dd::DrawingDocument doc;
    std::optional<dd::SpecificationDocument> spec;
    // Views in parallel with pthreads (bendcore::wasm::viewCacheThreads, wasm_threads.hpp).
    std::unique_ptr<vw::ViewCache> cache = std::make_unique<vw::ViewCache>(64, bendcore::wasm::viewCacheThreads());
    std::optional<dd::ModelSnapshot> shown;  // the model state the drawing shows (last update)
    // Assembly drawn exploded (setAssemblyExplode): the snapshot options of DrawingSettings::assemblyExplode.
    dd::AssemblySnapshotOptions explode;
    dd::UpdateReport lastReport;
    dd::DrawingHistory history{100};  // undo/redo of the drawing edits (transactions)
    // Changes of the model that the history carries next to the drawing edits (see ModelStep).
    std::map<std::uint64_t, ModelStep> modelSteps;
    std::uint64_t nextModelStep = 1;
};

std::map<std::uint32_t, std::unique_ptr<Session>>& sessions() {
    static std::map<std::uint32_t, std::unique_ptr<Session>> s;
    return s;
}
std::uint32_t& nextHandle() {
    static std::uint32_t n = 1;
    return n;
}

Session& session(std::uint32_t handle) {
    auto it = sessions().find(handle);
    if (it == sessions().end())
        throw InputError("unknown drawing handle " + std::to_string(handle) + " (never created or already disposed)");
    return *it->second;
}

// Snapshot of the rebuilt part: a group drawing (GOST 2.113) needs every configuration of the
// part's configuration table, a plain drawing - the active configuration only.
dd::ModelSnapshot partSnapshot(Session& s) {
    if (s.doc.settings().group.enabled) return take(dd::snapshotPartConfigurations(*s.part, s.doc.model().properties));
    return take(dd::snapshotPart(*s.part, s.doc.model().properties));
}

dd::ModelSnapshot currentSnapshot(Session& s) {
    if (s.kind == dd::ModelKind::Part) {
        const m::RebuildReport rep = s.part->rebuild();
        if (!rep.failed.empty())
            raise({k::ErrorCode::OperationFailed, "part rebuild failed: feature '" + rep.failed.front() + "'"});
        return partSnapshot(s);
    }
    return take(dd::snapshotAssembly(s.assembly, s.explode));
}

// Updates the drawing against snapshot; the specification document of an assembly first.
dd::UpdateReport runUpdate(Session& s, const dd::ModelSnapshot& snap) {
    const an::Specification* spec = nullptr;
    if (s.spec) {
        // The specification sheets use the text font of the drawing.
        s.spec->settings().textFont = s.doc.settings().textFont;
        // Mass of the parts in the "Note" column: a setting kept in the drawing file.
        s.spec->settings().massInNote = s.doc.settings().specificationMassInNote;
        take(s.spec->update(snap));
        spec = s.spec->specification();
    }
    dd::UpdateReport rep = take(s.doc.update(snap, *s.cache, spec));
    // Graph "Zone" of the specification (GOST 2.106): zones of the position numbers on the sheets.
    if (s.spec) s.spec->setPositionZones(s.doc.positionZones());
    s.shown = snap;
    s.lastReport = rep;
    return rep;
}

// Label of a history entry that carries a ModelStep: "<method>@<serial>".
std::string stepLabel(const std::string& method, std::uint64_t serial) { return method + "@" + std::to_string(serial); }

// The method name of a label and the serial of its ModelStep (0 when the entry has none).
std::string splitStepLabel(const std::string& label, std::uint64_t& serial) {
    serial = 0;
    const std::size_t at = label.rfind('@');
    if (at == std::string::npos || at + 1 >= label.size()) return label;
    for (std::size_t i = at + 1; i < label.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(label[i]))) return label;
    serial = std::stoull(label.substr(at + 1));
    return label.substr(0, at);
}

// Records a model change in the history; the oldest steps are dropped with their entries (the
// history keeps 100 entries).
void recordModelStep(Session& s, dd::DrawingEditState before, const std::string& method, ModelStep step) {
    const std::uint64_t serial = s.nextModelStep++;
    s.modelSteps[serial] = std::move(step);
    s.history.record(std::move(before), stepLabel(method, serial));
    while (s.modelSteps.size() > 120) s.modelSteps.erase(s.modelSteps.begin());
}

// Replaces the part by the document `text` (rebuilt); the drawing is not touched.
void replacePart(Session& s, const std::string& text) {
    m::RebuildReport rep;
    auto doc = std::make_unique<m::PartDocument>(take(m::PartDocument::fromJson(text, registry(), &rep)));
    if (!rep.failed.empty()) raise({k::ErrorCode::OperationFailed, "part rebuild failed: feature '" + rep.failed.front() + "'"});
    s.part = std::move(doc);
}

// Puts the model to the state before (undo) or after (redo) the step.
void applyModelStep(Session& s, const ModelStep& st, bool forward) {
    const std::string& text = forward ? st.partAfter : st.partBefore;
    if (!text.empty() && s.kind == dd::ModelKind::Part) replacePart(s, text);
    const std::optional<dd::ModelSnapshot>& shown = forward ? st.shownAfter : st.shownBefore;
    if (shown) s.shown = *shown;
}

json updateReportJson(const dd::UpdateReport& r) {
    json dims = json::array();
    for (const dd::DimensionReport& d : r.dimensions) {
        dims.push_back({{"sheet", d.sheet},
                        {"id", d.id},
                        {"state", d.state == an::DimensionState::Ok ? "ok" : "dangling"},
                        {"oldValue", d.oldValue ? json(*d.oldValue) : json(nullptr)},
                        {"newValue", d.newValue},
                        {"changed", d.changed},
                        {"method", m::toString(d.method)},
                        {"reason", d.reason}});
    }
    json balloons = json::array();
    for (const dd::BalloonReport& b : r.balloons) {
        json placed = json::array();
        for (const auto& [pos, def] : b.placed) placed.push_back({{"position", pos}, {"definition", def}});
        json moved = json::array();
        for (const auto& [def, view] : b.movedTo) moved.push_back({{"definition", def}, {"view", view}});
        balloons.push_back({{"sheet", b.sheet}, {"view", b.view}, {"placed", placed}, {"withoutBalloon", b.withoutBalloon},
                            {"movedTo", moved}, {"line", an::toString(b.line)}, {"ordered", b.ordered}, {"crossings", b.crossings},
                            {"shelfHits", b.shelfHits}, {"lineCount", b.lineCount}, {"outOfOrder", b.outOfOrder}});
    }
    return {{"modelChanged", r.modelChanged}, {"previousHash", r.previousHash}, {"currentHash", r.currentHash},
            {"revision", r.revision},         {"viewsComputed", r.viewsComputed}, {"viewsFromCache", r.viewsFromCache},
            {"dimensions", dims},             {"stale", r.stale},               {"dangling", r.dangling},
            {"balloons", balloons},           {"warnings", r.warnings}};
}

// Applies edit to the sheet definitions and updates against the shown snapshot; restores the
// definitions if the edit or the update fails. Returns the warnings of the update.
// A successful edit is recorded in the undo history under label.
template <typename Edit>
json transaction(Session& s, const char* label, Edit&& edit) {
    if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
    const std::vector<dd::SheetDef> backup = s.doc.sheets();
    dd::DrawingEditState before = dd::captureEditState(s.doc);
    json result;
    try {
        result = edit();
        dd::UpdateReport rep = runUpdate(s, *s.shown);
        if (result.is_null()) result = json::object();
        result["warnings"] = rep.warnings;
        result["dangling"] = rep.dangling;
        s.history.record(std::move(before), label);
    } catch (...) {
        s.doc.sheets() = backup;
        // The restored definitions were valid: recompute them so that the computed state matches.
        if (auto r = s.doc.update(*s.shown, *s.cache, s.spec ? s.spec->specification() : nullptr); r) s.lastReport = r.value();
        throw;
    }
    return result;
}

dd::SheetDef& sheetOf(Session& s, const std::string& id) {
    dd::SheetDef* sh = s.doc.findSheet(id);
    if (!sh) throw InputError("unknown sheet '" + id + "'");
    return *sh;
}
const dd::ComputedSheet& computedSheetOf(Session& s, const std::string& id) {
    for (const dd::ComputedSheet& cs : s.doc.computedSheets())
        if (cs.id == id) return cs;
    throw InputError("sheet '" + id + "' is not computed");
}
const dd::ComputedView& computedViewOf(const dd::ComputedSheet& cs, const std::string& id) {
    for (const dd::ComputedView& v : cs.views)
        if (v.id == id) return v;
    throw InputError("unknown view '" + id + "' on sheet '" + cs.id + "'");
}

// Underlay of a sheet as the UI sees it: placement, source, entity count and the bounds in
// sheet mm (DXF bounds moved by position and scale).
json underlayJson(const dd::UnderlayItem& u) {
    json j = {{"id", u.id}, {"source", u.source}, {"position", json::array({u.position.x, u.position.y})},
              {"scale", u.scale}, {"entities", u.entities.size()}};
    if (auto b = dd::underlayBounds(u))
        j["bounds"] = {{"min", json::array({u.position.x + u.scale * b->x0, u.position.y + u.scale * b->y0})},
                       {"max", json::array({u.position.x + u.scale * b->x1, u.position.y + u.scale * b->y1})}};
    return j;
}

// Identifier not used by any sheet, view or annotation of the document: prefix + number.
std::string freshId(const dd::DrawingDocument& doc, const std::string& prefix) {
    std::set<std::string> used;
    for (const dd::SheetDef& s : doc.sheets()) {
        used.insert(s.id);
        for (const auto& v : s.views) used.insert(v.id);
        for (const auto& d : s.dimensions) used.insert(d.id);
        for (const auto& r : s.roughness) used.insert(r.id);
        for (const auto& t : s.tolerances) used.insert(t.id);
        for (const auto& d : s.datums) used.insert(d.id);
        for (const auto& b : s.balloons) used.insert(b.id);
        for (const auto& t : s.threadNotes) used.insert(t.id);
        for (const auto& u : s.underlays) used.insert(u.id);
    }
    for (int i = 1;; ++i) {
        std::string id = prefix + std::to_string(i);
        if (!used.count(id)) return id;
    }
}

// ------------------------------------------------------------------ description of the document

json tableJson(const an::TableSpec& t) {
    return {{"caption", t.caption}, {"header", t.header}, {"rows", t.rows}};
}

json viewDefJson(const dd::ViewDef& v) {
    json j = {{"id", v.id},
              {"kind", enumName(v.kind, kViewKinds)},
              {"parent", v.parent},
              {"side", v.side ? json(enumName(*v.side, kSides)) : json(nullptr)},
              {"toward", vec3Json(v.toward)},
              {"right", vec3Json(v.right)},
              {"scale", scaleJson(v.scale)},
              {"position", v.position ? pointJson(*v.position) : json(nullptr)},
              {"hidden", v.hidden},
              {"centerLines", v.centerLines},
              {"welds", v.welds},
              {"autoBalloons", v.autoBalloons},
              {"balloonLine", an::toString(v.balloonLine)},
              {"bearings", v.bearings},
              {"bearingSymbol", v.bearingSymbol == an::BearingSymbol::RollingElement ? "rollingElement" : "diagonals"},
              {"hatchMaterial", v.hatchMaterial ? json(vw::toString(*v.hatchMaterial)) : json(nullptr)}};
    if (v.kind == dd::ViewKind::Axonometric) j["axonometry"] = enumName(v.axonometry, kAxo);
    if (v.kind == dd::ViewKind::Section) {
        j["planePoint"] = vec3Json(v.planePoint);
        j["sectionKind"] = enumName(v.sectionKind, kSecKinds);
        j["markView"] = v.markView;
        json sp = json::array();
        for (const vw::Vec3& p : v.stepPoints) sp.push_back(vec3Json(p));
        j["stepPoints"] = sp;
    }
    json ls = json::array();
    for (const vw::LocalSection& c : v.localSections) {
        json pts = json::array();
        for (const dv::Point2& p : c.boundary.points) pts.push_back(pointJson(p));
        ls.push_back({{"points", pts}, {"spline", c.boundary.spline}, {"depth", c.depth}});
    }
    j["localSections"] = ls;
    if (v.kind == dd::ViewKind::Detail) {
        j["detailCenter"] = pointJson(v.detailCenter);
        j["detailRadius"] = v.detailRadius;
    }
    if (v.kind == dd::ViewKind::Auxiliary) j["rotated"] = v.rotated;
    if (v.kind == dd::ViewKind::Flat) {
        j["flatRotation"] = v.flatRotation;
        j["flatFlip"] = v.flatFlip;
        j["bendLines"] = v.bendLines;
    }
    return j;
}

bool inGroup(const dd::ViewDef& v) { return v.kind == dd::ViewKind::Base || v.side.has_value(); }

std::string plainLabel(const std::string& label) {
    std::uint64_t serial = 0;
    return splitStepLabel(label, serial);
}

json historyJson(const Session& s) {
    return {{"canUndo", s.history.canUndo()}, {"canRedo", s.history.canRedo()},
            {"undoLabel", plainLabel(s.history.undoLabel())}, {"redoLabel", plainLabel(s.history.redoLabel())},
            {"undoDepth", s.history.undoDepth()}, {"redoDepth", s.history.redoDepth()}};
}

// Group drawing (GOST 2.113): settings and, after an update in group mode, the table of
// configurations (columns with their keys, rows, lettered dimensions).
json groupJson(const Session& s) {
    const dd::GroupDrawingSettings& g = s.doc.settings().group;
    json out = {{"enabled", g.enabled}, {"mass", g.mass}, {"material", g.material}, {"headers", g.headers},
                {"available", s.kind == dd::ModelKind::Part}, {"configurations", 0}, {"table", nullptr}};
    if (s.kind == dd::ModelKind::Part) out["configurations"] = s.part->configurationTable().rows.size();
    if (const dd::GroupDrawingResult* r = s.doc.groupDrawing()) {
        json columns = json::array();
        for (const dd::GroupColumn& c : r->columns)
            columns.push_back({{"key", c.key}, {"header", c.header}, {"defaultHeader", c.defaultHeader}});
        json dims = json::array();
        for (const dd::GroupDimension& d : r->dimensions) {
            json values = json::array();
            for (const auto& v : d.values) values.push_back(v ? json(*v) : json(nullptr));
            dims.push_back({{"sheet", d.sheet}, {"id", d.id}, {"letter", d.letter}, {"values", values}, {"texts", d.texts}});
        }
        out["table"] = {{"designations", r->designations}, {"baseDesignation", r->baseDesignation}, {"columns", columns},
                        {"rows", r->table.rows}, {"dimensions", dims}};
    }
    return out;
}

json describe(Session& s) {
    json sheets = json::array();
    const auto& computed = s.doc.computedSheets();
    for (std::size_t si = 0; si < s.doc.sheets().size(); ++si) {
        const dd::SheetDef& sd = s.doc.sheets()[si];
        const dd::ComputedSheet* cs = si < computed.size() ? &computed[si] : nullptr;
        json views = json::array();
        for (std::size_t vi = 0; vi < sd.views.size(); ++vi) {
            json v = viewDefJson(sd.views[vi]);
            v["inGroup"] = inGroup(sd.views[vi]);
            if (cs && vi < cs->views.size()) {
                const dd::ComputedView& cv = cs->views[vi];
                v["computedScale"] = scaleJson(cv.scale);
                v["label"] = cv.label;
                const vw::Box2 b = cv.sheetView.sheetBounds();
                v["bounds"] = {{"minX", b.minX}, {"minY", b.minY}, {"maxX", b.maxX}, {"maxY", b.maxY}};
                v["fromCache"] = cv.fromCache;
                if (cv.section) {
                    // Material symbols of the section figures (GOST 2.306), by part or set by hand.
                    std::set<std::string> used;
                    for (std::size_t ri = 0; ri < cv.section->regions.size(); ++ri) {
                        const int owner = ri < cv.section->regionOwner.size() ? cv.section->regionOwner[ri] : 0;
                        used.insert(vw::toString(owner >= 0 && std::size_t(owner) < cv.ownerMaterials.size()
                                                     ? cv.ownerMaterials[std::size_t(owner)]
                                                     : vw::HatchMaterial::Metal));
                    }
                    v["hatchMaterialsShown"] = used;
                }
                if (cv.kind == dd::ViewKind::Auxiliary) {
                    v["letter"] = cv.letter;
                    v["rotationDeg"] = cv.rotationDeg;
                    if (cv.arrow)
                        v["arrow"] = {{"tip", pointJson(cv.arrow->tip)}, {"tail", pointJson(cv.arrow->shaft.a)},
                                      {"direction", pointJson(cv.arrow->direction)}, {"letterPosition", pointJson(cv.arrow->letterPos)}};
                }
            }
            views.push_back(std::move(v));
        }
        json dims = json::array();
        for (std::size_t di = 0; di < sd.dimensions.size(); ++di) {
            const dd::DimensionItem& d = sd.dimensions[di];
            json j = {{"id", d.id},
                      {"view", d.view},
                      {"type", enumName(d.def.type, kDimTypes)},
                      {"offset", d.def.offset},
                      {"tolerance", d.def.tolerance ? json(d.def.tolerance->label()) : json(nullptr)},
                      {"toleranceDisplay", enumName(d.def.toleranceDisplay, kTolDisp)},
                      {"textOverride", d.def.textOverride ? json(*d.def.textOverride) : json(nullptr)},
                      {"decimals", d.def.decimals},
                      {"lastValue", d.lastValue ? json(*d.lastValue) : json(nullptr)},
                      {"group", d.group.empty() ? json(nullptr) : json(d.group)},
                      {"groupLetter", d.groupLetter},
                      // Reference dimension (GOST 2.307 «*», ISO 129-1 parentheses) and its source measurement.
                      {"reference", d.def.reference},
                      {"supplementary", d.def.supplementary},
                      {"measurement", d.measurement.empty() ? json(nullptr) : json(d.measurement)}};
            if (!d.group.empty()) {
                j["groupMode"] = dd::toString(d.groupMode);
                j["groupSpacing"] = d.groupSpacing;
            }
            if (cs && di < cs->dimensions.size()) {
                const an::DimensionResult& r = cs->dimensions[di];
                j["state"] = r.state == an::DimensionState::Ok ? "ok" : "dangling";
                j["value"] = r.value;
                j["text"] = r.text;
                j["reason"] = r.reason;
                if (!r.geometry.labels.empty()) j["labelPosition"] = pointJson(r.geometry.labels.front().position);
                // Размерная линия (первый отрезок) — для проверки цепочки и шага от базы.
                if (!r.geometry.dimensionLines.empty())
                    j["dimensionLine"] = json::array({pointJson(r.geometry.dimensionLines.front().a), pointJson(r.geometry.dimensionLines.front().b)});
            }
            dims.push_back(std::move(j));
        }
        auto symbolState = [&](const std::vector<std::optional<an::SymbolGeometry>>* list, std::size_t i) -> json {
            if (!cs || i >= list->size()) return nullptr;
            return (*list)[i] ? "ok" : "dangling";
        };
        json rough = json::array();
        for (std::size_t i = 0; i < sd.roughness.size(); ++i) {
            const auto& r = sd.roughness[i];
            rough.push_back({{"id", r.id}, {"view", r.view}, {"at", r.at}, {"spec", roughJson(r.spec)},
                             {"state", symbolState(cs ? &cs->roughness : nullptr, i)}});
        }
        json tols = json::array();
        for (std::size_t i = 0; i < sd.tolerances.size(); ++i) {
            const auto& t = sd.tolerances[i];
            tols.push_back({{"id", t.id}, {"view", t.view}, {"at", t.at},
                            {"characteristic", enumName(t.frame.characteristic, kGeomChars)},
                            {"tolerance", t.frame.tolerance}, {"diameterZone", t.frame.diameterZone},
                            {"datums", t.frame.datums}, {"state", symbolState(cs ? &cs->tolerances : nullptr, i)}});
        }
        json datums = json::array();
        for (std::size_t i = 0; i < sd.datums.size(); ++i) {
            const auto& d = sd.datums[i];
            datums.push_back({{"id", d.id}, {"view", d.view}, {"at", d.at}, {"letter", d.letter},
                              {"state", symbolState(cs ? &cs->datums : nullptr, i)}});
        }
        // Every position shown on the sheet: automatic ones of the views (id null) and the manual
        // ones (id of the BalloonItem), with the number from the specification.
        json balloons = json::array();
        if (cs)
            for (std::size_t i = 0; i < cs->balloons.size(); ++i) {
                const an::Balloon& b = cs->balloons[i];
                balloons.push_back({{"id", nullptr},
                                    {"view", i < cs->balloonViews.size() ? json(cs->balloonViews[i]) : json(nullptr)},
                                    {"moved", i < cs->balloonMoved.size() && cs->balloonMoved[i]},
                                    {"definition", b.definition},
                                    {"text", b.text},
                                    {"at", pointJson(b.at)},
                                    {"target", pointJson(b.target)}});
            }
        json positions = json::array();
        for (std::size_t i = 0; i < sd.balloons.size(); ++i) {
            const auto& b = sd.balloons[i];
            json p = {{"id", b.id}, {"view", b.view}, {"at", b.at ? pointJson(*b.at) : json(nullptr)}, {"arranged", b.arranged}, {"state", nullptr}};
            if (cs && i < cs->manualBalloons.size()) {
                const auto& c = cs->manualBalloons[i];
                p["state"] = c ? "ok" : "dangling";
                if (c) {
                    p["definition"] = c->definition;
                    p["text"] = c->text;
                    p["target"] = pointJson(c->target);
                    p["shelf"] = pointJson(c->at);
                    balloons.push_back({{"id", b.id}, {"view", b.view}, {"definition", c->definition}, {"text", c->text}, {"at", pointJson(c->at)}, {"target", pointJson(c->target)}});
                }
            }
            positions.push_back(std::move(p));
        }
        json threadNotes = json::array();
        for (std::size_t i = 0; i < sd.threadNotes.size(); ++i) {
            const auto& t = sd.threadNotes[i];
            json tj = {{"id", t.id}, {"view", t.view}, {"toleranceField", t.def.toleranceField}, {"offset", t.def.offset},
                       {"leaderAngle", t.def.leaderAngleDeg}, {"leader", t.def.leader}, {"leaderLength", t.def.leaderLength}, {"state", nullptr}};
            if (cs && i < cs->threadNotes.size()) {
                const an::DimensionResult& r = cs->threadNotes[i];
                tj["state"] = r.state == an::DimensionState::Ok ? "ok" : "dangling";
                tj["text"] = r.text;
                tj["reason"] = r.reason;
                if (!r.geometry.labels.empty()) tj["labelPosition"] = pointJson(r.geometry.labels.front().position);
            }
            threadNotes.push_back(std::move(tj));
        }
        json bendTable = nullptr, holeTables = json::array();
        if (sd.bendTable) {
            bendTable = {{"view", sd.bendTable->view}, {"state", nullptr}};
            if (cs && cs->bendTable) {
                bendTable["state"] = "ok";
                bendTable["table"] = tableJson(*cs->bendTable);
            } else if (cs) {
                bendTable["state"] = "dangling";
            }
        }
        for (std::size_t i = 0; i < sd.holeTables.size(); ++i) {
            const an::HoleTableDef& h = sd.holeTables[i];
            json hj = {{"id", h.id}, {"view", h.view}, {"marking", enumName(h.marking, kHoleMarkings)}, {"marks", h.marks},
                       {"decimals", h.decimals}, {"threadTolerance", h.threadTolerance}, {"originShift", pointJson(h.originShift)},
                       {"hasFace", h.face.has_value()}, {"hasOrigin", h.origin.has_value()}, {"state", nullptr}};
            if (cs && i < cs->holeTables.size()) {
                hj["state"] = cs->holeTables[i] ? "ok" : "dangling";
                if (cs->holeTables[i]) {
                    hj["table"] = tableJson(cs->holeTables[i]->spec);
                    hj["count"] = cs->holeTables[i]->holes.size();
                    hj["origin"] = pointJson(cs->holeTables[i]->origin);
                }
            }
            holeTables.push_back(std::move(hj));
        }
        json sheet = {{"id", sd.id},
                      {"bendTable", bendTable},
                      {"holeTables", holeTables},
                      {"format", enumName(sd.format.base, kFormats)},
                      {"multiplier", sd.format.multiplier},
                      {"orientation", enumName(sd.format.orientation, kOrient)},
                      {"scale", scaleJson(sd.scale)},
                      {"title", titleJson(sd.title)},
                      {"views", views},
                      {"dimensions", dims},
                      {"roughness", rough},
                      {"tolerances", tols},
                      {"datums", datums},
                      {"roughnessRemainder", sd.roughnessRemainder ? roughJson(*sd.roughnessRemainder) : json(nullptr)},
                      {"technicalRequirements", sd.technicalRequirements},
                      {"partsList", sd.partsList},
                      {"balloons", balloons},
                      {"positions", positions},
                      {"threadNotes", threadNotes}};
        json underlays = json::array();
        for (const dd::UnderlayItem& u : sd.underlays) underlays.push_back(underlayJson(u));
        sheet["underlays"] = std::move(underlays);
        if (cs) {
            sheet["name"] = cs->sheet.name;
            sheet["width"] = cs->sheet.widthMm;
            sheet["height"] = cs->sheet.heightMm;
            sheet["computedScale"] = scaleJson(cs->scale);
            const dv::TitleBlockData& td = cs->title;
            sheet["titleShown"] = {{"designation", td.designation}, {"name", td.name}, {"material", td.material},
                                   {"mass", td.mass}, {"scale", td.scale}, {"sheet", td.sheet}, {"sheets", td.sheets},
                                   {"organization", td.organization}, {"developer", td.developer.surname}};
            const dv::Iso7200Data& iso = cs->isoTitle;
            sheet["isoTitleShown"] = {{"legalOwner", iso.legalOwner}, {"identification", iso.identification}, {"title", iso.title},
                                      {"documentType", iso.documentType}, {"documentStatus", iso.documentStatus},
                                      {"revision", iso.revision}, {"issueDate", iso.issueDate}, {"sheet", iso.sheet},
                                      {"sheets", iso.sheets}, {"language", iso.language}, {"creator", iso.creator},
                                      {"approver", iso.approver}, {"department", iso.department}, {"scale", iso.scale},
                                      {"projectionSymbol", iso.projection == dv::ProjectionSymbol::ThirdAngle ? "thirdAngle" : "firstAngle"}};
        }
        sheets.push_back(std::move(sheet));
    }
    // Saved measurements of the shown model (part / assembly document): the source of reference
    // dimensions (addReferenceDimension).
    json measurements = json::array();
    if (s.shown)
        for (const dd::ModelMeasurement& mm : s.shown->measurements)
            measurements.push_back({{"id", mm.id},
                                    {"label", mm.label.empty() ? mm.id : mm.label},
                                    {"type", bendcore::modeling::toString(mm.type)},
                                    {"value", mm.value},
                                    {"diameter", mm.diameter},
                                    {"unit", mm.unit},
                                    {"dangling", mm.dangling},
                                    {"reason", mm.dangling ? mm.reason : mm.unresolved}});
    const dd::ModelLink& ml = s.doc.model();
    return {{"measurements", measurements},
            {"model", {{"kind", dd::toString(ml.kind)}, {"path", ml.path}, {"resultHash", ml.resultHash},
                       {"revision", ml.revision}, {"properties", propertiesJson(ml.properties)}}},
            {"projection", enumName(s.doc.settings().projection, kProjection)},
            {"sheetStyle", enumName(s.doc.settings().sheetStyle, kSheetStyles)},
            {"zones", {{"enabled", s.doc.settings().zones.enabled}, {"fieldLength", s.doc.settings().zones.fieldLength}}},
            {"textFont", dv::toString(s.doc.settings().textFont)},
            {"dissolvedAssemblies", s.spec ? json(s.spec->settings().dissolved) : json::array()},
            {"specificationMassInNote", s.doc.settings().specificationMassInNote},
            {"assemblyExplode", s.doc.settings().assemblyExplode
                                    ? json({{"name", s.doc.settings().assemblyExplode->name},
                                            {"view", s.explode.explodedView ? json(*s.explode.explodedView) : json(nullptr)}})
                                    : json(nullptr)},
            {"group", groupJson(s)},
            {"groupSpecification", s.spec ? json({{"enabled", s.spec->settings().group.enabled},
                                                  {"layout", an::toString(s.spec->settings().group.layout)},
                                                  {"columnHeaders", s.spec->settings().group.columnHeaders}})
                                          : json(nullptr)},
            {"sheets", sheets},
            {"history", historyJson(s)}};
}

// ------------------------------------------------------------------ creation

dd::SheetDef newSheet(const dd::DrawingDocument& doc, const json& opts) {
    dd::SheetDef sd;
    sd.id = strOr(opts, "id");
    if (sd.id.empty()) sd.id = freshId(doc, "S");
    dd::SheetFormat f;
    f.base = dv::GostFormat::A3;
    f.orientation = dv::Orientation::Landscape;
    sd.format = formatFrom(opts, f);
    if (opts.contains("scale")) sd.scale = scaleFrom(opts.at("scale"));
    if (opts.contains("title")) titleApply(sd.title, opts.at("title"));
    return sd;
}

std::uint32_t registerSession(std::unique_ptr<Session> s) {
    const std::uint32_t h = nextHandle()++;
    sessions()[h] = std::move(s);
    return h;
}

// Common part of create and load: snapshot, specification document of an assembly, first update.
void initialise(Session& s, bool forceSpec) {
    s.doc.setFont(&requireFont());
    if (s.kind == dd::ModelKind::Assembly || forceSpec) {
        if (!s.spec) {
            s.spec.emplace();
            s.spec->model() = s.doc.model();
        }
    }
    const dd::ModelSnapshot snap = currentSnapshot(s);
    runUpdate(s, snap);
}

std::unique_ptr<Session> sessionForModel(const std::string& kind, const std::string& modelJson, const json& opts) {
    auto s = std::make_unique<Session>();
    if (kind == "part") {
        s->kind = dd::ModelKind::Part;
        m::RebuildReport rep;
        s->part = std::make_unique<m::PartDocument>(take(m::PartDocument::fromJson(modelJson, registry(), &rep)));
        if (!rep.failed.empty()) raise({k::ErrorCode::OperationFailed, "part rebuild failed: feature '" + rep.failed.front() + "'"});
    } else if (kind == "assembly") {
        s->kind = dd::ModelKind::Assembly;
        asmv::LoadedAssembly loaded = take(asmv::AssemblyDocument::fromJson(modelJson, asmv::LoadOptions{}));
        s->assembly = std::make_shared<asmv::AssemblyDocument>(std::move(loaded.document));
    } else {
        throw InputError("model kind must be 'part' or 'assembly'");
    }
    (void)opts;
    return s;
}

std::string createDrawing(std::string kind, std::string modelJson, std::string optionsText) {
    return guarded([&]() -> json {
        const json opts = optionsText.empty() ? json::object() : parseArg(optionsText, "options");
        auto s = sessionForModel(kind, modelJson, opts);
        dd::ModelLink& link = s->doc.model();
        link.kind = s->kind;
        link.path = strOr(opts, "path", s->kind == dd::ModelKind::Part ? "part.json" : "assembly.json");
        if (opts.contains("properties")) propertiesApply(link.properties, opts.at("properties"));
        s->doc.sheets().push_back(newSheet(s->doc, opts.contains("sheet") ? opts.at("sheet") : json::object()));
        initialise(*s, false);
        const std::uint32_t h = registerSession(std::move(s));
        return {{"handle", h}};
    });
}

std::string loadDrawing(std::string drawingJson, std::string modelJson) {
    return guarded([&]() -> json {
        dd::DrawingDocument doc = take(dd::DrawingDocument::fromJson(drawingJson));
        const std::string kind = doc.model().kind == dd::ModelKind::Part ? "part" : "assembly";
        auto s = sessionForModel(kind, modelJson, json::object());
        s->doc = std::move(doc);
        std::vector<std::string> explodeWarnings;
        if (s->assembly) s->explode = dd::assemblyExplodeOptions(*s->assembly, s->doc.settings().assemblyExplode, explodeWarnings);
        initialise(*s, false);
        for (std::string& w : explodeWarnings) s->lastReport.warnings.push_back(std::move(w));
        const json report = updateReportJson(s->lastReport);
        const std::uint32_t h = registerSession(std::move(s));
        return {{"handle", h}, {"report", report}};
    });
}

// ------------------------------------------------------------------ entry points

std::string drawingInfo() {
    return guarded([]() -> json {
        return {{"occtVersion", OCC_VERSION_COMPLETE},
                {"liveDrawings", sessions().size()},
                {"formatVersion", dd::DrawingDocument::kFormatVersion},
                {"threads", bendcore::wasm::threadCount()},
                {"font", font() ? json({{"postScriptName", font()->postScriptName()}, {"source", font()->source()}}) : json(nullptr)}};
    });
}

// Built-in material library of the kernel (the list of the part page): the drawing picks the
// material of the model and the title block from it (docs/drawing/DRAWING_DOCUMENT.md).
std::string drawMaterialLibrary() {
    return guarded([]() -> json {
        json out = json::array();
        for (const bendcore::kernel::Material& m : bendcore::kernel::materialCatalogue())
            out.push_back({{"id", m.id},
                           {"name", m.name},
                           {"category", bendcore::kernel::toString(m.category)},
                           {"density", m.density},
                           {"color", {m.color.r, m.color.g, m.color.b}},
                           {"source", m.source},
                           {"verified", m.verified}});
        return out;
    });
}

// Materials of the user or of the project over the built-in ones (title block and specification);
// an empty text clears the level.
std::string drawLoadMaterials(std::string level, std::string text) {
    return guarded([&]() -> json {
        if (level != "user" && level != "project") throw std::invalid_argument("level must be 'user' or 'project'");
        const auto at = level == "user" ? bendcore::kernel::MaterialLevel::User : bendcore::kernel::MaterialLevel::Project;
        if (text.empty()) {
            bendcore::kernel::clearMaterialLevel(at);
            return 0;
        }
        return take(bendcore::kernel::loadMaterialLevel(at, text));
    });
}

std::string setFont(std::string bytes, std::string source) {
    return guarded([&]() -> json {
        std::vector<std::uint8_t> data(bytes.begin(), bytes.end());
        dv::TrueTypeFont f = take(dv::TrueTypeFont::fromBytes(std::move(data), source));
        font() = std::move(f);
        // Sessions keep a pointer to the font: rebind them to the new object.
        for (auto& [h, s] : sessions()) s->doc.setFont(&*font());
        return {{"postScriptName", font()->postScriptName()}, {"glyphs", font()->numGlyphs()}};
    });
}

std::string dispose(std::uint32_t handle) {
    return guarded([&]() -> json {
        session(handle);
        sessions().erase(handle);
        return nullptr;
    });
}

std::string documentDescribe(std::uint32_t handle) {
    return guarded([&]() -> json { return describe(session(handle)); });
}

std::string documentSave(std::uint32_t handle) {
    return guarded([&]() -> json { return take(session(handle).doc.toJson()); });
}

std::string modelSave(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind == dd::ModelKind::Part) return take(s.part->toJson());
        return take(s.assembly->toJson());
    });
}

json stalenessJson(const dd::StalenessReport& r);

// Configuration table of the part (docs/modeling/PART_DOCUMENT.md, "Таблица параметров"): the
// source of the group drawing (GOST 2.113).
json configurationTableJson(const m::PartDocument& part) {
    const m::ConfigurationTable& t = part.configurationTable();
    json columns = json::array();
    for (const m::ConfigurationColumn& c : t.columns)
        columns.push_back({{"kind", m::toString(c.kind)}, {"target", c.target}, {"title", m::columnTitle(c)}});
    json rows = json::array();
    for (std::size_t r = 0; r < t.rows.size(); ++r)
        rows.push_back({{"designation", t.rows[r].designation}, {"fullDesignation", part.configurationDesignation(r)},
                        {"name", t.rows[r].name}, {"cells", t.rows[r].cells}});
    return {{"columns", columns}, {"rows", rows}, {"active", t.active}};
}

std::string modelConfigurations(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "configurations: the drawing model is an assembly"});
        return configurationTableJson(*s.part);
    });
}

// Sets one cell of the part's configuration table and rebuilds the part; the drawing is not
// updated (see checkModel / updateFromModel). A configuration that does not build restores the cell.
std::string modelSetConfigurationCell(std::uint32_t handle, int row, int column, std::string value) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "configurations: the drawing model is an assembly"});
        const m::ConfigurationTable before = s.part->configurationTable();
        const std::string partBefore = take(s.part->toJson());
        if (row < 0 || std::size_t(row) >= before.rows.size()) throw InputError("no configuration row " + std::to_string(row));
        if (column < 0 || std::size_t(column) >= before.columns.size()) throw InputError("no configuration column " + std::to_string(column));
        if (auto st = s.part->setConfigurationCell(std::size_t(row), std::size_t(column), value); !st) raise(st.error());
        s.part->rebuild();
        for (const m::ConfigurationCheck& c : s.part->checkConfigurations()) {
            if (c.ok) continue;
            s.part->setConfigurationTable(before);
            s.part->rebuild();
            raise({k::ErrorCode::OperationFailed, "configuration '" + c.designation + "' does not build: " +
                                                      (c.problems.empty() ? std::string("unknown problem") : c.problems.front())});
        }
        json out = stalenessJson(s.doc.checkModel(partSnapshot(s)));
        out["configurations"] = configurationTableJson(*s.part);
        recordModelStep(s, dd::captureEditState(s.doc), "setConfigurationCell", ModelStep{partBefore, take(s.part->toJson()), std::nullopt, std::nullopt});
        return out;
    });
}

std::string modelVariables(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "variables: the drawing model is an assembly"});
        json out = json::array();
        for (const auto& [name, expr] : s.part->variables()) {
            auto v = s.part->variableValue(name);
            out.push_back({{"name", name}, {"expression", expr}, {"value", v ? json(v.value()) : json(nullptr)},
                           {"error", v ? json(nullptr) : json(v.error().message)}});
        }
        return out;
    });
}

json stalenessJson(const dd::StalenessReport& r) {
    return {{"modelChanged", r.modelChanged}, {"storedHash", r.storedHash}, {"currentHash", r.currentHash},
            {"staleViews", r.staleViews}, {"dimensions", r.dimensions}};
}

// Sets a part variable and rebuilds the part; the drawing is not updated (see checkModel).
std::string modelSetVariable(std::uint32_t handle, std::string name, std::string expression) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "variables: the drawing model is an assembly"});
        std::string previous;
        for (const auto& [n, e] : s.part->variables())
            if (n == name) previous = e;
        if (previous.empty()) throw InputError("unknown variable '" + name + "'");
        const std::string partBefore = take(s.part->toJson());
        if (auto st = s.part->setVariable(name, expression); !st) raise(st.error());
        const m::RebuildReport rep = s.part->rebuild();
        if (!rep.failed.empty()) {
            // Restore the variable: a drawing needs a valid model.
            s.part->setVariable(name, previous);
            s.part->rebuild();
            raise({k::ErrorCode::OperationFailed,
                   "variable " + name + " = " + expression + ": the part does not rebuild (feature '" + rep.failed.front() + "')"});
        }
        const dd::ModelSnapshot snap = partSnapshot(s);
        json out = stalenessJson(s.doc.checkModel(snap));
        recordModelStep(s, dd::captureEditState(s.doc), "setVariable", ModelStep{partBefore, take(s.part->toJson()), std::nullopt, std::nullopt});
        return out;
    });
}

std::string checkModel(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return stalenessJson(s.doc.checkModel(currentSnapshot(s)));
    });
}

// Draws the assembly exploded: {view: index | null, progress?: number} (null: assembled; progress omitted: the
// full course). The views show the explode lines (GOST 2.303 thin dash-dot) when the view has them on.
std::string setAssemblyExplode(std::uint32_t handle, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Assembly) raise({k::ErrorCode::Unsupported, "an exploded view belongs to an assembly drawing"});
        const json j = parseArg(text, "options");
        dd::AssemblySnapshotOptions options;
        if (j.contains("view") && !j.at("view").is_null()) {
            if (!j.at("view").is_number_unsigned()) throw InputError("options.view must be a view index or null");
            options.explodedView = j.at("view").get<std::uint32_t>();
        }
        if (j.contains("progress")) {
            if (!j.at("progress").is_number()) throw InputError("options.progress must be a number");
            options.progress = j.at("progress").get<double>();
        }
        std::optional<dd::AssemblyExplodeSetting> setting;
        if (options.explodedView) {
            const auto& views = s.assembly->explodedViews();
            if (*options.explodedView < views.size()) {
                setting = dd::AssemblyExplodeSetting{views[*options.explodedView].name, *options.explodedView, std::nullopt};
                if (options.progress >= 0.0) setting->progress = options.progress;
            }
        }
        const dd::AssemblySnapshotOptions backup = s.explode;
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        const auto previous = s.doc.settings().assemblyExplode;
        try {
            s.explode = options;
            s.doc.settings().assemblyExplode = setting;
            const dd::ModelSnapshot snap = currentSnapshot(s);
            json rep = updateReportJson(runUpdate(s, snap));
            s.history.record(std::move(before), "setAssemblyExplode");
            return rep;
        } catch (...) {
            s.explode = backup;
            s.doc.settings().assemblyExplode = previous;
            throw;
        }
    });
}

std::string updateFromModel(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const dd::ModelSnapshot snap = currentSnapshot(s);
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        std::optional<dd::ModelSnapshot> shownBefore = s.shown;
        const dd::UpdateReport rep = runUpdate(s, snap);
        // An update that changed the shown model is a step of the history: the drawing and the
        // snapshot it shows go back together.
        if (rep.modelChanged) recordModelStep(s, std::move(before), "updateFromModel", ModelStep{"", "", std::move(shownBefore), s.shown});
        return updateReportJson(rep);
    });
}

std::string setModelProperties(std::uint32_t handle, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "properties");
        if (s.kind != dd::ModelKind::Part)
            raise({k::ErrorCode::Unsupported, "model properties of an assembly come from its root definition"});
        const dd::ModelProperties backup = s.doc.model().properties;
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        try {
            propertiesApply(s.doc.model().properties, j);
            const dd::ModelSnapshot snap = partSnapshot(s);
            json rep = updateReportJson(runUpdate(s, snap));
            s.history.record(std::move(before), "setModelProperties");
            return rep;
        } catch (...) {
            s.doc.model().properties = backup;
            throw;
        }
    });
}

// ---- document settings

// {textFont: "gost2304" | "truetype", projection: "firstAngle" | "thirdAngle" (projected views move
// to the opposite side of their parent), sheetStyle: "eskd" | "iso7200", zones: {enabled, fieldLength}} (undoable, part of the
// edit state) and, for an assembly,
// {dissolvedAssemblies: [component keys]} - sub-assemblies listed by their parts (GOST 2.106).
std::string setSettings(std::uint32_t handle, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
        const json j = parseArg(text, "settings");
        const dd::DrawingSettings backup = s.doc.settings();
        const std::set<std::string> dissolvedBackup = s.spec ? s.spec->settings().dissolved : std::set<std::string>{};
        const dd::GroupSpecificationSettings groupSpecBackup = s.spec ? s.spec->settings().group : dd::GroupSpecificationSettings{};
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        bool resnap = false;
        try {
            if (j.contains("group")) {
                // Group drawing of a part (GOST 2.113): {enabled, mass, material, headers: {key: text}}.
                const json& g = j.at("group");
                if (!g.is_object()) throw InputError("group must be an object");
                dd::GroupDrawingSettings& gs = s.doc.settings().group;
                if (g.contains("enabled")) {
                    const bool on = boolOr(g, "enabled", gs.enabled);
                    if (on && s.kind != dd::ModelKind::Part)
                        raise({k::ErrorCode::Unsupported, "group drawing: only a part drawing can be a group drawing (GOST 2.113)"});
                    resnap = resnap || on != gs.enabled;
                    gs.enabled = on;
                }
                gs.mass = boolOr(g, "mass", gs.mass);
                gs.material = boolOr(g, "material", gs.material);
                if (g.contains("headers")) {
                    const json& h = g.at("headers");
                    if (!h.is_object()) throw InputError("group headers must be an object {key: text}");
                    for (const auto& [key, value] : h.items()) {
                        if (value.is_null() || (value.is_string() && value.get<std::string>().empty())) {
                            gs.headers.erase(key);
                        } else {
                            if (!value.is_string()) throw InputError("group header '" + key + "' must be a string");
                            gs.headers[key] = value.get<std::string>();
                        }
                    }
                }
            }
            if (j.contains("groupSpecification")) {
                // Group specification of an assembly (GOST 2.113): {enabled, layout, columnHeaders}.
                if (!s.spec) raise({k::ErrorCode::Unsupported, "a group specification needs an assembly model"});
                const json& g = j.at("groupSpecification");
                if (!g.is_object()) throw InputError("groupSpecification must be an object");
                dd::GroupSpecificationSettings& gs = s.spec->settings().group;
                gs.enabled = boolOr(g, "enabled", gs.enabled);
                if (g.contains("layout")) {
                    const std::string l = strOr(g, "layout");
                    if (l == "columns") gs.layout = an::GroupSpecLayout::Columns;
                    else if (l == "variableData") gs.layout = an::GroupSpecLayout::VariableData;
                    else throw InputError("group specification layout must be 'columns' or 'variableData'");
                }
                if (g.contains("columnHeaders")) {
                    std::vector<std::string> headers;
                    for (const json& h : g.at("columnHeaders")) {
                        if (!h.is_string()) throw InputError("columnHeaders must be strings");
                        headers.push_back(h.get<std::string>());
                    }
                    gs.columnHeaders = std::move(headers);
                }
            }
            if (j.contains("textFont")) {
                if (!j.at("textFont").is_string()) throw InputError("textFont must be a string");
                auto f = dv::textFontFromString(j.at("textFont").get<std::string>());
                if (!f) throw InputError("textFont must be 'gost2304' or 'truetype'");
                s.doc.settings().textFont = *f;
            }
            if (j.contains("sheetStyle")) s.doc.settings().sheetStyle = enumFrom(j.at("sheetStyle"), kSheetStyles, "sheet style");
            if (j.contains("zones")) {
                // Zone marking on the sheet margins (GOST 2.104, ISO 5457): {enabled, fieldLength}.
                const json& z = j.at("zones");
                if (!z.is_object()) throw InputError("zones must be an object {enabled, fieldLength}");
                dd::ZoneSettings& zs = s.doc.settings().zones;
                zs.enabled = boolOr(z, "enabled", zs.enabled);
                if (z.contains("fieldLength")) {
                    if (!z.at("fieldLength").is_number()) throw InputError("zones: fieldLength must be a number");
                    const double l = z.at("fieldLength").get<double>();
                    if (!(l >= 25.0 && l <= 75.0)) throw InputError("zones: the field length must be 25..75 mm");
                    zs.fieldLength = l;
                }
            }
            if (j.contains("projection")) s.doc.setProjectionMethod(enumFrom(j.at("projection"), kProjection, "projection method"));
            if (j.contains("dissolvedAssemblies")) {
                if (!s.spec) raise({k::ErrorCode::Unsupported, "dissolved sub-assemblies need an assembly model"});
                std::set<std::string> keys;
                for (const json& k : j.at("dissolvedAssemblies")) {
                    if (!k.is_string()) throw InputError("dissolvedAssemblies must be strings");
                    keys.insert(k.get<std::string>());
                }
                s.spec->settings().dissolved = std::move(keys);
            }
            if (j.contains("specificationMassInNote")) {
                // Mass of the parts in the "Note" column of the specification (GOST 2.106).
                if (!s.spec) raise({k::ErrorCode::Unsupported, "the mass in the specification notes needs an assembly model"});
                if (!j.at("specificationMassInNote").is_boolean()) throw InputError("specificationMassInNote must be a boolean");
                s.doc.settings().specificationMassInNote = j.at("specificationMassInNote").get<bool>();
            }
            // Switching the group drawing changes what the snapshot holds (every configuration).
            const dd::ModelSnapshot snap = resnap ? currentSnapshot(s) : *s.shown;
            json rep = updateReportJson(runUpdate(s, snap));
            s.history.record(std::move(before), "setSettings");
            return rep;
        } catch (...) {
            dd::restoreEditState(s.doc, before);
            s.doc.settings() = backup;
            if (s.spec) s.spec->settings().dissolved = dissolvedBackup;
            if (s.spec) s.spec->settings().group = groupSpecBackup;
            if (resnap) {
                try {
                    s.shown = currentSnapshot(s);
                } catch (...) {
                }
            }
            try {
                runUpdate(s, *s.shown);
            } catch (...) {
            }
            throw;
        }
    });
}

// ---- sheets

std::string addSheet(std::uint32_t handle, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = text.empty() ? json::object() : parseArg(text, "sheet");
        return transaction(s, "addSheet", [&]() -> json {
            dd::SheetDef sd = newSheet(s.doc, j);
            const std::string id = sd.id;
            if (s.doc.findSheet(id)) throw InputError("sheet '" + id + "' already exists");
            s.doc.sheets().push_back(std::move(sd));
            return {{"id", id}};
        });
    });
}

std::string removeSheet(std::uint32_t handle, std::string id) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeSheet", [&]() -> json {
            auto& sh = s.doc.sheets();
            if (sh.size() == 1) throw InputError("the last sheet of a drawing cannot be removed");
            for (auto it = sh.begin(); it != sh.end(); ++it) {
                if (it->id == id) {
                    sh.erase(it);
                    return nullptr;
                }
            }
            throw InputError("unknown sheet '" + id + "'");
        });
    });
}

std::string setSheet(std::uint32_t handle, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "sheet");
        return transaction(s, "setSheet", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, id);
            if (j.contains("format") || j.contains("multiplier") || j.contains("orientation")) sd.format = formatFrom(j, sd.format);
            if (j.contains("scale")) sd.scale = scaleFrom(j.at("scale"));
            if (j.contains("title")) titleApply(sd.title, j.at("title"));
            if (j.contains("technicalRequirements")) {
                std::vector<std::string> items;
                for (const json& t : j.at("technicalRequirements")) {
                    if (!t.is_string()) throw InputError("technical requirements must be strings");
                    if (!t.get<std::string>().empty()) items.push_back(t.get<std::string>());
                }
                sd.technicalRequirements = std::move(items);
            }
            if (j.contains("roughnessRemainder"))
                sd.roughnessRemainder = j.at("roughnessRemainder").is_null() ? std::nullopt
                                                                             : std::optional(roughFrom(j.at("roughnessRemainder")));
            if (j.contains("partsList")) sd.partsList = boolOr(j, "partsList", false);
            return nullptr;
        });
    });
}

// ---- views

void flatApply(dd::ViewDef& v, const json& j) {
    if (j.contains("flatRotation")) {
        const int deg = static_cast<int>(std::lround(numOr(j, "flatRotation", 0.0)));
        if (deg % 90 != 0) throw InputError("flatRotation must be a multiple of 90 degrees");
        v.flatRotation = ((deg % 360) + 360) % 360;
    }
    if (j.contains("flatFlip")) v.flatFlip = boolOr(j, "flatFlip", false);
    if (j.contains("bendLines")) v.bendLines = boolOr(j, "bendLines", true);
}

// Orientation of a base view from a standard view name relative to the default front view.
void orientBase(dd::ViewDef& v, const json& j) {
    if (j.contains("toward") || j.contains("right")) {
        v.toward = vec3From(need(j, "toward"), "toward");
        v.right = vec3From(need(j, "right"), "right");
        return;
    }
    const vw::StandardView sv = j.contains("standard") ? enumFrom(j.at("standard"), kStandard, "standard view") : vw::StandardView::Front;
    const vw::ViewFrame f = vw::standardFrame(vw::defaultFrontFrame(), sv);
    v.toward = f.toward;
    v.right = f.right;
}

std::string addView(std::uint32_t handle, std::string sheetId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "view");
        return transaction(s, "addView", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::ViewDef v;
            v.kind = enumFrom(need(j, "kind"), kViewKinds, "view kind");
            v.id = strOr(j, "id");
            if (v.id.empty()) v.id = freshId(s.doc, "V");
            v.parent = strOr(j, "parent");
            v.hidden = boolOr(j, "hidden", true);
            v.centerLines = boolOr(j, "centerLines", true);
            v.welds = boolOr(j, "welds", true);
            v.autoBalloons = boolOr(j, "autoBalloons", false);
            if (j.contains("scale")) v.scale = scaleFrom(j.at("scale"));
            if (j.contains("position") && !j.at("position").is_null()) v.position = point2From(j.at("position"), "position");
            if (v.parent.empty() && v.kind != dd::ViewKind::Base && v.kind != dd::ViewKind::Flat) {
                // Default parent: the base view of the sheet.
                for (const auto& o : sd.views)
                    if (o.kind == dd::ViewKind::Base) v.parent = o.id;
                if (v.parent.empty()) throw InputError("add a base view first");
            }
            switch (v.kind) {
                case dd::ViewKind::Base:
                    for (const auto& o : sd.views)
                        if (o.kind == dd::ViewKind::Base) throw InputError("sheet '" + sd.id + "' already has a base view");
                    orientBase(v, j);
                    break;
                case dd::ViewKind::Projected:
                    if (j.contains("standard")) {
                        // Standard view relative to the base view: side by GOST 2.305 placement.
                        const vw::StandardView st = enumFrom(j.at("standard"), kStandard, "standard view");
                        auto side = vw::standardPlacement(st, s.doc.settings().projection);
                        if (!side) throw InputError("the front view is the base view, not a projected one");
                        std::string base;
                        for (const auto& o : sd.views)
                            if (o.kind == dd::ViewKind::Base) base = o.id;
                        if (base.empty()) throw InputError("add a base view first");
                        if (st == vw::StandardView::Rear) {
                            // Beside the left (first angle) or right (third angle) view.
                            const vw::StandardView next = s.doc.settings().projection == vw::ProjectionMethod::FirstAngle
                                                              ? vw::StandardView::Left : vw::StandardView::Right;
                            const vw::SheetSide ns = *vw::standardPlacement(next, s.doc.settings().projection);
                            std::string neighbour;
                            for (const auto& o : sd.views)
                                if (o.kind == dd::ViewKind::Projected && o.parent == base && o.side && *o.side == ns) neighbour = o.id;
                            if (neighbour.empty()) throw InputError("the rear view is placed beside the " + enumName(next, kStandard) + " view: add it first");
                            v.parent = neighbour;
                        } else {
                            v.parent = base;
                        }
                        v.side = *side;
                    } else {
                        v.side = enumFrom(need(j, "side"), kSides, "side");
                    }
                    for (const auto& o : sd.views)
                        if (o.parent == v.parent && o.side && *o.side == *v.side && inGroup(o))
                            throw InputError("view '" + o.id + "' already stands " + enumName(*v.side, kSides) + " '" + v.parent + "'");
                    break;
                case dd::ViewKind::Axonometric:
                    if (j.contains("axonometry")) v.axonometry = enumFrom(j.at("axonometry"), kAxo, "axonometry");
                    break;
                case dd::ViewKind::Section: {
                    v.planePoint = vec3From(need(j, "planePoint"), "planePoint");
                    if (j.contains("sectionKind")) v.sectionKind = enumFrom(j.at("sectionKind"), kSecKinds, "section kind");
                    v.markView = strOr(j, "markView", v.parent);
                    if (j.contains("stepPoints")) {
                        if (!j.at("stepPoints").is_array()) throw InputError("stepPoints must be an array of [x, y, z]");
                        for (const json& p : j.at("stepPoints")) v.stepPoints.push_back(vec3From(p, "stepPoints[]"));
                    }
                    if (j.contains("side") && !j.at("side").is_null()) v.side = enumFrom(j.at("side"), kSides, "side");
                    else orientBase(v, j);
                    break;
                }
                case dd::ViewKind::Detail:
                    v.detailCenter = point2From(need(j, "detailCenter"), "detailCenter");
                    v.detailRadius = numOr(j, "detailRadius", 0.0);
                    if (v.detailRadius <= 0) throw InputError("detailRadius must be > 0");
                    break;
                case dd::ViewKind::Flat:
                    // A flat pattern of a sheet metal part: no parent, no projection relation.
                    flatApply(v, j);
                    break;
                case dd::ViewKind::Auxiliary: {
                    // Direction: toward (model, to the viewer) or the arrow angle on the parent view
                    // (degrees counter-clockwise from the parent's x axis; the sight lies in its plane).
                    v.rotated = boolOr(j, "rotated", false);
                    if (j.contains("toward")) {
                        v.toward = vec3From(j.at("toward"), "toward");
                    } else {
                        const double deg = numOr(j, "arrowAngle", std::nan(""));
                        if (!std::isfinite(deg)) throw InputError("an auxiliary view needs toward or arrowAngle");
                        const dd::ComputedView* parent = nullptr;
                        for (const auto& cs : s.doc.computedSheets())
                            if (cs.id == sd.id)
                                for (const auto& cv : cs.views)
                                    if (cv.id == v.parent) parent = &cv;
                        if (!parent) throw InputError("view '" + v.parent + "' is not computed yet");
                        const vw::ViewFrame& pf = parent->sheetView.view.frame;
                        const double a = deg * 3.14159265358979323846 / 180.0;
                        const vw::Vec3 sight = std::cos(a) * pf.right + std::sin(a) * pf.up();
                        v.toward = -1.0 * sight;
                    }
                    break;
                }
            }
            const std::string id = v.id;
            sd.views.push_back(std::move(v));
            return {{"id", id}};
        });
    });
}

// Views and annotations that depend on view id (children, section marks, annotations).
void collectDependents(const dd::SheetDef& sd, const std::string& id, std::set<std::string>& out) {
    out.insert(id);
    for (const auto& v : sd.views)
        if (!out.count(v.id) && (v.parent == id || v.markView == id)) collectDependents(sd, v.id, out);
}

std::string removeView(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeView", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            bool found = false;
            for (const auto& v : sd.views) found = found || v.id == viewId;
            if (!found) throw InputError("unknown view '" + viewId + "'");
            std::set<std::string> gone;
            collectDependents(sd, viewId, gone);
            auto erase = [&](auto& list) {
                std::erase_if(list, [&](const auto& item) { return gone.count(item.view) > 0; });
            };
            std::erase_if(sd.views, [&](const dd::ViewDef& v) { return gone.count(v.id) > 0; });
            erase(sd.dimensions);
            erase(sd.roughness);
            erase(sd.tolerances);
            erase(sd.datums);
            erase(sd.balloons);
            erase(sd.threadNotes);
            erase(sd.holeTables);
            if (sd.bendTable && gone.count(sd.bendTable->view)) sd.bendTable.reset();
            return {{"removed", std::vector<std::string>(gone.begin(), gone.end())}};
        });
    });
}

// Moves a view so that the centre of its sheet bounds lands at (x, y). A view in projection
// relation moves its whole group (the base view position): the relation is kept by construction.
std::string moveView(std::uint32_t handle, std::string sheetId, std::string viewId, double x, double y) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!std::isfinite(x) || !std::isfinite(y)) throw InputError("view position must be finite");
        return transaction(s, "moveView", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedSheet& cs = computedSheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(cs, viewId);
            const vw::Box2 b = cv.sheetView.sheetBounds();
            const double dx = x - 0.5 * (b.minX + b.maxX), dy = y - 0.5 * (b.minY + b.maxY);
            dd::ViewDef* target = nullptr;
            for (auto& v : sd.views)
                if (v.id == viewId) target = &v;
            std::string moved = viewId;
            if (inGroup(*target)) {
                // Centre of the group (base position): the current centre of all group views.
                vw::Box2 all;
                for (const dd::ComputedView& o : cs.views) {
                    if (!inGroup(o.def)) continue;
                    const vw::Box2 ob = o.sheetView.sheetBounds();
                    all.add({ob.minX, ob.minY});
                    all.add({ob.maxX, ob.maxY});
                }
                for (auto& v : sd.views) {
                    if (v.kind != dd::ViewKind::Base) continue;
                    const dv::Point2 c = v.position ? *v.position : dv::Point2{0.5 * (all.minX + all.maxX), 0.5 * (all.minY + all.maxY)};
                    v.position = dv::Point2{c.x + dx, c.y + dy};
                    moved = v.id;
                }
            } else {
                // A view outside the projection link goes where it is dropped, not limited by its
                // auto-layout cell; the position is the centre of the picture with the room of its
                // label ("A-A") above, so the picture's centre lands at (x, y).
                const double room = target->kind == dd::ViewKind::Axonometric ? 0.0 : dd::kViewLabelRoom;
                target->position = dv::Point2{x, y + room / 2.0};
            }
            return {{"moved", moved}, {"group", inGroup(*target)}};
        });
    });
}

std::string setView(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "view");
        return transaction(s, "setView", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::ViewDef* v = nullptr;
            for (auto& o : sd.views)
                if (o.id == viewId) v = &o;
            if (!v) throw InputError("unknown view '" + viewId + "'");
            if (j.contains("scale")) {
                if (inGroup(*v) && !j.at("scale").is_null())
                    throw InputError("view '" + viewId + "' is in projection relation: its scale is the sheet scale (change the sheet scale)");
                v->scale = scaleFrom(j.at("scale"));
            }
            if (v->kind == dd::ViewKind::Flat) flatApply(*v, j);
            if (j.contains("hidden")) v->hidden = boolOr(j, "hidden", true);
            if (j.contains("centerLines")) v->centerLines = boolOr(j, "centerLines", true);
            if (j.contains("welds")) v->welds = boolOr(j, "welds", true);
            if (j.contains("autoBalloons")) v->autoBalloons = boolOr(j, "autoBalloons", false);
            if (j.contains("bearings")) v->bearings = boolOr(j, "bearings", true);
            if (j.contains("hatchMaterial")) {
                // null - by the material of the part; otherwise one of the GOST 2.306 symbols.
                if (j.at("hatchMaterial").is_null()) {
                    v->hatchMaterial.reset();
                } else {
                    const std::string name = strOr(j, "hatchMaterial");
                    const auto m = vw::hatchMaterialFromString(name);
                    if (!m) throw InputError("unknown hatch material '" + name + "'");
                    v->hatchMaterial = *m;
                }
            }
            if (j.contains("bearingSymbol")) {
                const std::string sym = strOr(j, "bearingSymbol");
                if (sym == "diagonals") v->bearingSymbol = an::BearingSymbol::Diagonals;
                else if (sym == "rollingElement") v->bearingSymbol = an::BearingSymbol::RollingElement;
                else throw InputError("unknown bearing symbol '" + sym + "'");
            }
            if (j.contains("balloonLine")) {
                const std::string line = strOr(j, "balloonLine");
                bool known = false;
                for (an::BalloonLine l : {an::BalloonLine::Auto, an::BalloonLine::Right, an::BalloonLine::Left, an::BalloonLine::Above,
                                          an::BalloonLine::Below})
                    if (line == an::toString(l)) {
                        v->balloonLine = l;
                        known = true;
                    }
                if (!known) throw InputError("unknown balloon line '" + line + "'");
            }
            if (j.contains("position")) {
                if (j.at("position").is_null()) v->position.reset();
                else v->position = point2From(j.at("position"), "position");
            }
            if (j.contains("detailRadius") && v->kind == dd::ViewKind::Detail) v->detailRadius = numOr(j, "detailRadius", v->detailRadius);
            if (j.contains("rotated")) {
                if (v->kind != dd::ViewKind::Auxiliary) throw InputError("only an auxiliary view can be rotated");
                v->rotated = boolOr(j, "rotated", false);
            }
            return nullptr;
        });
    });
}

// ---- annotations

an::Anchor anchorTo(const Session& s, an::RefKind kind, std::uint32_t index, an::AnchorKind ak) {
    an::Anchor a;
    a.kind = ak;
    a.ref.kind = kind;
    a.ref.index = index;
    const m::ElementKind ek = kind == an::RefKind::Face ? m::ElementKind::Face
                              : kind == an::RefKind::Edge ? m::ElementKind::Edge : m::ElementKind::Vertex;
    a.ref.persistent = take(dd::elementReference(*s.shown, ek, index));
    return a;
}

const vw::ViewEdge& pickedEdge(const dd::ComputedView& cv, const json& pick) {
    if (!pick.is_number_integer()) throw InputError("a picked edge is the integer index of a view edge");
    const long long i = pick.get<long long>();
    if (i < 0 || i >= (long long)cv.sheetView.view.edges.size())
        throw InputError("view '" + cv.id + "' has no edge " + std::to_string(i));
    return cv.sheetView.view.edges[std::size_t(i)];
}

// Direction of a straight view edge in sheet coordinates (unit), nullopt for curves.
std::optional<dv::Point2> lineDirection(const vw::ViewEdge& e) {
    dv::Point2 a, b;
    if (const auto* l = std::get_if<dv::LineSeg>(&e.curve)) {
        a = l->a;
        b = l->b;
    } else if (const auto* p = std::get_if<dv::Polyline>(&e.curve)) {
        // A polyline is straight when all its points lie on the chord.
        if (p->points.size() < 2) return std::nullopt;
        a = p->points.front();
        b = p->points.back();
        const double L = std::hypot(b.x - a.x, b.y - a.y);
        if (L < 1e-9) return std::nullopt;
        for (const dv::Point2& q : p->points)
            if (std::abs((b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x)) / L > 1e-6) return std::nullopt;
    } else {
        return std::nullopt;
    }
    const double L = std::hypot(b.x - a.x, b.y - a.y);
    if (L < 1e-12) return std::nullopt;
    return dv::Point2{(b.x - a.x) / L, (b.y - a.y) / L};
}

// Point of a picked edge for a linear dimension: a vertex of a straight edge, the centre of a
// circle or arc. Returns the anchor and its position in view coordinates.
std::pair<an::Anchor, dv::Point2> featurePoint(const Session& s, const vw::ViewEdge& e) {
    // A line of a section figure made by a model face (GOST 2.305, sections 6, 7): a point of the
    // section contour of that face - the middle of a line, the middle of an arc.
    if (!e.edgeIndex && e.faceIndex && e.cls == vw::EdgeClass::SectionCut) {
        dv::Point2 at;
        if (const auto* l = std::get_if<dv::LineSeg>(&e.curve)) {
            at = {0.5 * (l->a.x + l->b.x), 0.5 * (l->a.y + l->b.y)};
        } else if (const auto* a = std::get_if<dv::Arc>(&e.curve)) {
            double sweep = a->endDeg - a->startDeg;
            while (sweep <= 0) sweep += 360.0;
            const double mid = (a->startDeg + sweep / 2.0) * 3.14159265358979323846 / 180.0;
            at = {a->center.x + a->radius * std::cos(mid), a->center.y + a->radius * std::sin(mid)};
        } else if (const auto* c = std::get_if<dv::Circle>(&e.curve)) {
            at = {c->center.x, c->center.y - c->radius};
        } else if (const auto* p = std::get_if<dv::Polyline>(&e.curve)) {
            if (p->points.empty()) throw InputError("empty section line");
            at = p->points[p->points.size() / 2];
        }
        an::Anchor anchor = anchorTo(s, an::RefKind::Face, *e.faceIndex, an::AnchorKind::Section);
        anchor.at = at;
        return {anchor, at};
    }
    if (!e.edgeIndex) throw InputError("the picked line is a silhouette of a curved face, not a model edge: pick an edge or a circle");
    if (const auto* c = std::get_if<dv::Circle>(&e.curve))
        return {anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Center), c->center};
    if (const auto* a = std::get_if<dv::Arc>(&e.curve))
        return {anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Center), a->center};
    if (const auto* l = std::get_if<dv::LineSeg>(&e.curve))
        return {anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Start), l->a};
    if (const auto* p = std::get_if<dv::Polyline>(&e.curve))
        return {anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Start), p->points.front()};
    throw InputError("unsupported edge curve");
}

// Dimension definition from one or two picked view edges:
//   circle -> diameter, arc -> radius; two silhouettes of one cylinder -> diameter;
//   two straight edges: parallel and vertical on the sheet -> horizontal distance, parallel and
//   horizontal -> vertical distance, not parallel -> angle; a line and a circle / two circles ->
//   distance across the line (centre to centre along the larger offset).
an::DimensionDef dimensionFromPicks(const Session& s, const dd::ComputedView& cv, const json& picks, const json& opts) {
    if (!picks.is_array() || picks.empty() || picks.size() > 2) throw InputError("pick one or two edges of the view");
    an::DimensionDef def;
    const vw::Box2 vb = cv.sheetView.view.bounds;
    const dv::Point2 centre{0.5 * (vb.minX + vb.maxX), 0.5 * (vb.minY + vb.maxY)};
    const double offset = numOr(opts, "offset", 10.0);
    if (picks.size() == 1) {
        const vw::ViewEdge& e = pickedEdge(cv, picks[0]);
        if (!e.edgeIndex && e.faceIndex && e.cls == vw::EdgeClass::SectionCut &&
            (std::holds_alternative<dv::Circle>(e.curve) || std::holds_alternative<dv::Arc>(e.curve))) {
            // A circle or an arc of a section figure: the cylinder face that made it.
            def.type = std::holds_alternative<dv::Circle>(e.curve) ? an::DimensionType::Diameter : an::DimensionType::Radius;
            def.anchors.push_back(anchorTo(s, an::RefKind::Face, *e.faceIndex, an::AnchorKind::Center));
            def.leaderAngleDeg = numOr(opts, "leaderAngle", 45.0);
            return def;
        }
        if (!e.edgeIndex) throw InputError("the picked line is a silhouette: pick both silhouettes of the cylinder for its diameter");
        if (std::holds_alternative<dv::Circle>(e.curve)) {
            def.type = an::DimensionType::Diameter;
        } else if (std::holds_alternative<dv::Arc>(e.curve)) {
            def.type = an::DimensionType::Radius;
        } else {
            throw InputError("one picked edge gives a dimension only for a circle (diameter) or an arc (radius); pick two lines for a distance");
        }
        def.anchors.push_back(anchorTo(s, an::RefKind::Edge, *e.edgeIndex, an::AnchorKind::Center));
        def.leaderAngleDeg = numOr(opts, "leaderAngle", 45.0);
        return def;
    }
    const vw::ViewEdge& e1 = pickedEdge(cv, picks[0]);
    const vw::ViewEdge& e2 = pickedEdge(cv, picks[1]);
    if (&e1 == &e2) throw InputError("the two picked edges are the same");
    if (!e1.edgeIndex && !e2.edgeIndex && e1.faceIndex && e2.faceIndex && *e1.faceIndex == *e2.faceIndex) {
        def.type = an::DimensionType::Diameter;
        def.anchors.push_back(anchorTo(s, an::RefKind::Face, *e1.faceIndex, an::AnchorKind::Center));
        def.offset = 8.0;  // overshoot of the dimension line past the end of the silhouettes, sheet mm
        return def;
    }
    const auto d1 = lineDirection(e1), d2 = lineDirection(e2);
    if (d1 && d2) {
        const double cr = d1->x * d2->y - d1->y * d2->x;
        if (std::abs(cr) > 1e-6) {
            if (!e1.edgeIndex || !e2.edgeIndex) throw InputError("an angle is measured between model edges, not silhouettes");
            def.type = an::DimensionType::Angle;
            def.anchors.push_back(anchorTo(s, an::RefKind::Edge, *e1.edgeIndex, an::AnchorKind::Start));
            def.anchors.push_back(anchorTo(s, an::RefKind::Edge, *e2.edgeIndex, an::AnchorKind::Start));
            def.offset = std::max(std::abs(offset), 15.0);
            return def;
        }
    }
    // Distance: the measuring axis is across the lines.
    const auto [a1, p1] = featurePoint(s, e1);
    const auto [a2, p2] = featurePoint(s, e2);
    const auto dir = d1 ? d1 : d2;
    bool horizontal;  // measure along x of the sheet
    if (dir) {
        if (std::abs(dir->x) < 1e-6) horizontal = true;
        else if (std::abs(dir->y) < 1e-6) horizontal = false;
        else throw InputError("the picked lines are inclined: distances are measured between vertical or horizontal lines of the view");
    } else {
        horizontal = std::abs(p2.x - p1.x) >= std::abs(p2.y - p1.y);
    }
    def.type = horizontal ? an::DimensionType::Horizontal : an::DimensionType::Vertical;
    def.anchors = {a1, a2};
    // Outside the view: above/below (horizontal) or left/right (vertical) of the nearer side.
    if (horizontal) {
        const double my = 0.5 * (p1.y + p2.y);
        def.offset = my >= centre.y ? std::abs(offset) : -std::abs(offset);
    } else {
        const double mx = 0.5 * (p1.x + p2.x);
        def.offset = mx <= centre.x ? std::abs(offset) : -std::abs(offset);
    }
    return def;
}

std::string addDimension(std::uint32_t handle, std::string sheetId, std::string viewId, std::string picksText, std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json picks = parseArg(picksText, "picks");
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "addDimension", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            dd::DimensionItem item;
            item.id = strOr(opts, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "D");
            item.view = viewId;
            item.def = dimensionFromPicks(s, cv, picks, opts);
            if (opts.contains("tolerance") && !opts.at("tolerance").is_null())
                item.def.tolerance = take(an::parseToleranceClass(strOr(opts, "tolerance")));
            const std::string id = item.id;
            sd.dimensions.push_back(std::move(item));
            return {{"id", id}};
        });
    });
}

// Reference dimension on a view from a saved measurement of the model (DrawingDocument::
// addReferenceDimension): options {id?, diameter?, offset?}. A measurement that cannot be shown on
// the view is refused with the kernel's reason (Unsupported), the drawing is unchanged.
std::string addReferenceDimension(std::uint32_t handle, std::string sheetId, std::string viewId, std::string measurementId,
                                  std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "addReferenceDimension", [&]() -> json {
            dd::DrawingDocument::ReferenceDimensionRequest rq;
            rq.sheet = sheetId;
            rq.view = viewId;
            rq.measurement = measurementId;
            rq.id = strOr(opts, "id");
            if (rq.id.empty()) rq.id = freshId(s.doc, "D");
            rq.diameter = opts.contains("diameter") && opts.at("diameter").is_boolean() && opts.at("diameter").get<bool>();
            rq.offset = numOr(opts, "offset", 10.0);
            return {{"id", take(s.doc.addReferenceDimension(*s.shown, rq))}};
        });
    });
}

std::string setDimension(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "dimension");
        return transaction(s, "setDimension", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (auto& d : sd.dimensions) {
                if (d.id != id) continue;
                if (j.contains("offset")) d.def.offset = numOr(j, "offset", d.def.offset);
                if (j.contains("textShift")) d.def.textShift = numOr(j, "textShift", d.def.textShift);
                if (j.contains("decimals")) d.def.decimals = int(numOr(j, "decimals", d.def.decimals));
                if (j.contains("tolerance"))
                    d.def.tolerance = j.at("tolerance").is_null() || strOr(j, "tolerance").empty()
                                          ? std::nullopt
                                          : std::optional(take(an::parseToleranceClass(strOr(j, "tolerance"))));
                if (j.contains("toleranceDisplay")) d.def.toleranceDisplay = enumFrom(j.at("toleranceDisplay"), kTolDisp, "tolerance display");
                if (j.contains("textOverride"))
                    d.def.textOverride = j.at("textOverride").is_null() || strOr(j, "textOverride").empty()
                                             ? std::nullopt : std::optional(strOr(j, "textOverride"));
                if (j.contains("prefix")) d.def.prefix = strOr(j, "prefix");
                if (j.contains("suffix")) d.def.suffix = strOr(j, "suffix");
                // Group drawing (GOST 2.113): letter of a dimension that differs between configurations.
                if (j.contains("groupLetter")) d.groupLetter = strOr(j, "groupLetter");
                return nullptr;
            }
            throw InputError("unknown dimension '" + id + "'");
        });
    });
}

// Edge reference of a picked straight model edge (roughness, tolerance, datum).
m::TopoReference edgeReferenceOfPick(const Session& s, const dd::ComputedView& cv, const json& pick) {
    const vw::ViewEdge& e = pickedEdge(cv, pick);
    if (!e.edgeIndex) throw InputError("the picked line is a silhouette: pick a model edge");
    if (!lineDirection(e)) throw InputError("pick a straight edge: the symbol stands on the line of a surface");
    return take(dd::elementReference(*s.shown, m::ElementKind::Edge, *e.edgeIndex));
}

std::string addSymbol(std::uint32_t handle, std::string sheetId, std::string viewId, std::string kind, std::string pickText,
                      std::string specText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json pick = parseArg(pickText, "pick");
        const json spec = specText.empty() ? json::object() : parseArg(specText, "symbol");
        return transaction(s, "addSymbol", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            const double at = numOr(spec, "at", 0.5);
            if (at < 0 || at > 1) throw InputError("at must be within 0..1");
            std::string id = strOr(spec, "id");
            if (kind == "roughness") {
                dd::RoughnessItem r;
                r.id = id.empty() ? freshId(s.doc, "R") : id;
                r.view = viewId;
                r.edge = edgeReferenceOfPick(s, cv, pick);
                r.at = at;
                r.spec = roughFrom(spec);
                id = r.id;
                sd.roughness.push_back(std::move(r));
            } else if (kind == "tolerance") {
                dd::ToleranceItem t;
                t.id = id.empty() ? freshId(s.doc, "T") : id;
                t.view = viewId;
                t.edge = edgeReferenceOfPick(s, cv, pick);
                t.at = at;
                t.frame.characteristic = enumFrom(need(spec, "characteristic"), kGeomChars, "geometric characteristic");
                t.frame.tolerance = strOr(spec, "tolerance");
                t.frame.diameterZone = boolOr(spec, "diameterZone", false);
                if (spec.contains("datums"))
                    for (const json& d : spec.at("datums"))
                        if (d.is_string() && !d.get<std::string>().empty()) t.frame.datums.push_back(d.get<std::string>());
                id = t.id;
                sd.tolerances.push_back(std::move(t));
            } else if (kind == "datum") {
                dd::DatumItem d;
                d.id = id.empty() ? freshId(s.doc, "B") : id;
                d.view = viewId;
                d.edge = edgeReferenceOfPick(s, cv, pick);
                d.at = at;
                d.letter = strOr(spec, "letter");
                id = d.id;
                sd.datums.push_back(std::move(d));
            } else {
                throw InputError("symbol kind must be 'roughness', 'tolerance' or 'datum'");
            }
            return {{"id", id}};
        });
    });
}

// Manual position (ГОСТ 2.109) on a picked model edge of an assembly view; spec: { id?, at?: [x, y]
// sheet point of the shelf }. The number comes from the specification at every update.
std::string addBalloon(std::uint32_t handle, std::string sheetId, std::string viewId, std::string pickText, std::string specText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json pick = parseArg(pickText, "pick");
        const json spec = specText.empty() ? json::object() : parseArg(specText, "position");
        return transaction(s, "addBalloon", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            const vw::ViewEdge& e = pickedEdge(cv, pick);
            if (!e.edgeIndex) throw InputError("the picked line is a silhouette: pick a model edge of a part");
            dd::BalloonItem b;
            b.id = strOr(spec, "id");
            if (b.id.empty()) b.id = freshId(s.doc, "P");
            b.view = viewId;
            b.edge = take(dd::elementReference(*s.shown, m::ElementKind::Edge, *e.edgeIndex));
            if (spec.contains("at") && !spec.at("at").is_null()) b.at = point2From(spec.at("at"), "at");
            const std::string id = b.id;
            sd.balloons.push_back(std::move(b));
            return {{"id", id}};
        });
    });
}

// Moves the shelf of a manual position (at: [x, y]) or puts it back to the default place (null).
std::string setBalloon(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "position");
        return transaction(s, "setBalloon", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (auto& b : sd.balloons) {
                if (b.id != id) continue;
                if (j.contains("at")) {
                    b.at = j.at("at").is_null() ? std::nullopt : std::optional(point2From(j.at("at"), "at"));
                    b.arranged = false;  // the shelf is placed by hand again
                }
                return nullptr;
            }
            throw InputError("unknown position '" + id + "'");
        });
    });
}

// Moves the shelf of an automatic position (part definition on view viewId) to at: [x, y] — it
// leaves the line of shelves — or puts it back on the line (null); DrawingDocument::setAutoBalloon.
std::string setAutoBalloon(std::uint32_t handle, std::string sheetId, std::string viewId, std::uint32_t definition, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "position");
        return transaction(s, "setAutoBalloon", [&]() -> json {
            std::optional<dv::Point2> at;
            if (j.contains("at") && !j.at("at").is_null()) at = point2From(j.at("at"), "at");
            take(s.doc.setAutoBalloon(sheetId, viewId, definition, at));
            return nullptr;
        });
    });
}

std::string removeAnnotation(std::uint32_t handle, std::string sheetId, std::string id) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeAnnotation", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            std::size_t n = 0;
            n += std::erase_if(sd.dimensions, [&](const auto& x) { return x.id == id; });
            n += std::erase_if(sd.roughness, [&](const auto& x) { return x.id == id; });
            n += std::erase_if(sd.tolerances, [&](const auto& x) { return x.id == id; });
            n += std::erase_if(sd.datums, [&](const auto& x) { return x.id == id; });
            n += std::erase_if(sd.balloons, [&](const auto& x) { return x.id == id; });
            n += std::erase_if(sd.threadNotes, [&](const auto& x) { return x.id == id; });
            n += std::erase_if(sd.holeTables, [&](const auto& x) { return x.id == id; });
            if (n == 0) throw InputError("unknown annotation '" + id + "'");
            return nullptr;
        });
    });
}

// ---- sections on views, dimension groups, dragging, thread dimensions, undo/redo

an::ModelBinding shownBinding(const Session& s) {
    if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
    return take(s.shown->historyNames ? an::ModelBinding::fromNamedShape(*s.shown->named)
                                      : an::ModelBinding::fromShape(s.shown->shape));
}

dd::ViewDef& viewDefOf(dd::SheetDef& sd, const std::string& id) {
    for (auto& v : sd.views)
        if (v.id == id) return v;
    throw InputError("unknown view '" + id + "' on sheet '" + sd.id + "'");
}

// Local section (GOST 2.305) on a base or projected view: {points: [[x, y], ...] in sheet mm,
// spline?: bool, depth: mm from the nearest point of the model}. The points are converted to
// the coordinates of the view (model mm).
std::string addLocalSection(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "local section");
        return transaction(s, "addLocalSection", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            dd::ViewDef& v = viewDefOf(sd, viewId);
            if (v.kind != dd::ViewKind::Base && v.kind != dd::ViewKind::Projected)
                throw InputError("a local section is made on the base view or a projected view");
            const json& pts = need(j, "points");
            if (!pts.is_array() || pts.size() < 3) throw InputError("a local section needs at least 3 boundary points");
            vw::LocalSection c;
            for (const json& p : pts) {
                const dv::Point2 q = point2From(p, "points[]");
                c.boundary.points.push_back({(q.x - cv.sheetView.anchor.x) / cv.sheetView.scale,
                                             (q.y - cv.sheetView.anchor.y) / cv.sheetView.scale});
            }
            c.boundary.spline = boolOr(j, "spline", false);
            c.depth = numOr(j, "depth", 0.0);
            if (!(c.depth > 0)) throw InputError("depth must be > 0 (mm from the nearest point of the model)");
            take(vw::localBoundaryLoop(c.boundary));  // self-intersection and degenerate outlines
            v.localSections.push_back(std::move(c));
            return {{"view", viewId}, {"index", v.localSections.size() - 1}};
        });
    });
}

std::string removeLocalSection(std::uint32_t handle, std::string sheetId, std::string viewId, int index) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeLocalSection", [&]() -> json {
            dd::ViewDef& v = viewDefOf(sheetOf(s, sheetId), viewId);
            if (index < 0 || std::size_t(index) >= v.localSections.size())
                throw InputError("view '" + viewId + "' has no local section " + std::to_string(index));
            v.localSections.erase(v.localSections.begin() + index);
            return nullptr;
        });
    });
}

// ---- DXF underlay of a sheet (dd::underlayFromDxf, docs/drawing/DXF_IMPORT.md)

// addUnderlay(sheet, bytes of a DXF file, {id?, source?, unitMm?, layers?: [names], tolerance?,
// position?: [x, y], scale?}) -> {id, counts, skipped, dxfWarnings, underlay}. Without a position
// the DXF bounds, multiplied by scale, are centred in the frame of the sheet.
std::string addUnderlay(std::uint32_t handle, std::string sheetId, std::string bytes, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = text.empty() ? json::object() : parseArg(text, "underlay");
        dd::UnderlayImportOptions o;
        o.id = strOr(j, "id");
        if (o.id.empty()) o.id = freshId(s.doc, "U");
        o.source = strOr(j, "source");
        if (j.contains("unitMm") && !j.at("unitMm").is_null()) o.unitMm = numOr(j, "unitMm", 1.0);
        if (j.contains("layers") && !j.at("layers").is_null()) {
            if (!j.at("layers").is_array()) throw InputError("layers must be an array of layer names");
            for (const json& l : j.at("layers")) {
                if (!l.is_string()) throw InputError("layers must be an array of layer names");
                o.layers.insert(l.get<std::string>());
            }
        }
        o.tolerance = numOr(j, "tolerance", o.tolerance);
        dd::UnderlayImport imp = take(dd::underlayFromDxf(bytes, o));
        const double scale = numOr(j, "scale", 1.0);
        if (!(scale > 0)) throw InputError("scale must be positive");
        return transaction(s, "addUnderlay", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (const auto& u : sd.underlays)
                if (u.id == o.id) throw InputError("underlay '" + o.id + "' already exists on sheet '" + sheetId + "'");
            dd::UnderlayItem item = std::move(imp.item);
            item.scale = scale;
            if (j.contains("position") && !j.at("position").is_null()) {
                item.position = point2From(j.at("position"), "position");
            } else if (imp.bounds) {
                const dd::ComputedSheet& cs = computedSheetOf(s, sheetId);
                const double m = s.doc.settings().sheetStyle == dd::SheetStyle::Iso7200 ? 10.0 : 5.0;
                item.position = dd::centeredUnderlayPosition(*imp.bounds, scale,
                                                             {20.0, m, cs.sheet.widthMm - m, cs.sheet.heightMm - m});
            }
            json out = {{"id", item.id}, {"counts", imp.counts}, {"skipped", imp.skipped},
                        {"dxfWarnings", imp.warnings}, {"underlay", underlayJson(item)}};
            sd.underlays.push_back(std::move(item));
            return out;
        });
    });
}

// setUnderlay(sheet, id, {position?: [x, y], scale?, source?}) -> {underlay}.
std::string setUnderlay(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "underlay");
        return transaction(s, "setUnderlay", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (dd::UnderlayItem& u : sd.underlays) {
                if (u.id != id) continue;
                if (j.contains("position")) u.position = point2From(need(j, "position"), "position");
                if (j.contains("scale")) {
                    u.scale = numOr(j, "scale", u.scale);
                    if (!(u.scale > 0)) throw InputError("scale must be positive");
                }
                if (j.contains("source")) u.source = strOr(j, "source");
                return {{"underlay", underlayJson(u)}};
            }
            throw InputError("unknown underlay '" + id + "' on sheet '" + sheetId + "'");
        });
    });
}

std::string removeUnderlay(std::uint32_t handle, std::string sheetId, std::string id) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeUnderlay", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            if (std::erase_if(sd.underlays, [&](const auto& u) { return u.id == id; }) == 0)
                throw InputError("unknown underlay '" + id + "' on sheet '" + sheetId + "'");
            return nullptr;
        });
    });
}

// Dimension label dragged to the sheet point (x, y): new offset/text shift, or the leader angle
// of a radius/diameter (annotations::moveDimensionTo).
std::string moveDimension(std::uint32_t handle, std::string sheetId, std::string id, double x, double y) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!std::isfinite(x) || !std::isfinite(y)) throw InputError("dimension position must be finite");
        return transaction(s, "moveDimension", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (auto& d : sd.dimensions) {
                if (d.id != id) continue;
                if (!s.shown) throw InputError("drawing: the session has no model snapshot");
                // A dimension of a chain/baseline group moves the whole group (DrawingDocument::moveDimension).
                take(s.doc.moveDimension(*s.shown, sheetId, id, {x, y}));
                return {{"offset", d.def.offset}, {"textShift", d.def.textShift}, {"leaderAngle", d.def.leaderAngleDeg}};
            }
            throw InputError("unknown dimension '" + id + "'");
        });
    });
}

// Automatic arrangement of the dimensions of one view (GOST 2.307: 10 mm from the contour, 7 mm
// between parallel dimension lines, no overlapping texts; DrawingDocument::arrangeDimensions).
std::string arrangeDimensions(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "arrangeDimensions", [&]() -> json {
            computedViewOf(computedSheetOf(s, sheetId), viewId);
            const an::ArrangeResult r = take(s.doc.arrangeDimensions(*s.shown, sheetId, viewId));
            return {{"arranged", r.arranged}, {"crossings", r.crossings}, {"collisions", r.collisions}};
        });
    });
}

// Arranges the positions of a sheet (or of one view if viewId is not empty, GOST 2.109): the manual
// positions join the automatic ones of their view on one line of shelves, leaders not crossing,
// numbers in order (DrawingDocument::arrangeBalloons). Returns the number of manual positions and,
// per view, the line, whether the numbers are in order and the crossings left.
std::string arrangeBalloons(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        json out = transaction(s, "arrangeBalloons", [&]() -> json {
            const std::size_t n = take(s.doc.arrangeBalloons(sheetId, viewId));
            return {{"arranged", n}};
        });
        json views = json::array();
        for (const dd::BalloonReport& b : s.lastReport.balloons) {
            if (b.sheet != sheetId || (!viewId.empty() && b.view != viewId)) continue;
            views.push_back({{"view", b.view}, {"line", an::toString(b.line)}, {"ordered", b.ordered}, {"crossings", b.crossings},
                             {"shelfHits", b.shelfHits}, {"lineCount", b.lineCount}, {"outOfOrder", b.outOfOrder}});
        }
        out["views"] = views;
        return out;
    });
}

// Chain or baseline dimensions (GOST 2.307) from picked edges of one view: {mode: 'chain' |
// 'baseline', direction?: 'horizontal' | 'vertical', offset?, spacing?}. Points: a vertex of a
// straight edge, the centre of a circle or arc; the first pick is the base of a baseline group.
std::string addDimensionGroup(std::uint32_t handle, std::string sheetId, std::string viewId, std::string picksText, std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json picks = parseArg(picksText, "picks");
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "addDimensionGroup", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            if (!picks.is_array() || picks.size() < 2) throw InputError("pick at least two edges for a chain or baseline");
            const std::string mode = strOr(opts, "mode", "chain");
            if (mode != "chain" && mode != "baseline") throw InputError("mode must be 'chain' or 'baseline'");
            std::vector<an::Anchor> anchors;
            std::vector<dv::Point2> points;
            std::optional<dv::Point2> dir;
            for (const json& p : picks) {
                const vw::ViewEdge& e = pickedEdge(cv, p);
                const auto [a, q] = featurePoint(s, e);
                anchors.push_back(a);
                points.push_back(q);
                if (!dir) dir = lineDirection(e);
            }
            bool horizontal;
            if (opts.contains("direction")) {
                const std::string d = strOr(opts, "direction");
                if (d != "horizontal" && d != "vertical") throw InputError("direction must be 'horizontal' or 'vertical'");
                horizontal = d == "horizontal";
            } else if (dir && std::abs(dir->x) < 1e-6) {
                horizontal = true;
            } else if (dir && std::abs(dir->y) < 1e-6) {
                horizontal = false;
            } else {
                horizontal = std::abs(points.back().x - points.front().x) >= std::abs(points.back().y - points.front().y);
            }
            const an::DimensionType type = horizontal ? an::DimensionType::Horizontal : an::DimensionType::Vertical;
            const vw::Box2 vb = cv.sheetView.view.bounds;
            double my = 0, mx = 0;
            for (const dv::Point2& q : points) {
                my += q.y / double(points.size());
                mx += q.x / double(points.size());
            }
            const double magnitude = std::abs(numOr(opts, "offset", 10.0));
            const double offset = horizontal ? (my >= 0.5 * (vb.minY + vb.maxY) ? magnitude : -magnitude)
                                             : (mx <= 0.5 * (vb.minX + vb.maxX) ? magnitude : -magnitude);
            const an::ModelBinding binding = shownBinding(s);
            std::vector<an::DimensionDef> defs;
            if (mode == "chain") {
                defs = take(an::chainDimensions(type, anchors, binding, cv.sheetView, offset));
            } else {
                const std::vector<an::Anchor> rest(anchors.begin() + 1, anchors.end());
                defs = take(an::baselineDimensions(type, anchors.front(), rest, binding, cv.sheetView, offset,
                                                   numOr(opts, "spacing", 7.0)));
            }
            // Group id: unused among the dimension groups of the document.
            std::set<std::string> groups;
            for (const dd::SheetDef& sh : s.doc.sheets())
                for (const auto& d : sh.dimensions) groups.insert(d.group);
            std::string group;
            for (int i = 1; group.empty() || groups.count(group); ++i) group = "G" + std::to_string(i);
            json ids = json::array();
            for (an::DimensionDef& def : defs) {
                dd::DimensionItem item;
                item.id = freshId(s.doc, "D");
                item.view = viewId;
                item.def = std::move(def);
                item.group = group;
                item.groupMode = mode == "chain" ? dd::DimensionGroupMode::Chain : dd::DimensionGroupMode::Baseline;
                item.groupSpacing = numOr(opts, "spacing", 7.0);
                ids.push_back(item.id);
                sd.dimensions.push_back(std::move(item));
            }
            return {{"ids", ids}, {"group", group}};
        });
    });
}

double segmentDistance(dv::Point2 p, dv::Point2 a, dv::Point2 b) {
    const double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    const double t = l2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0.0, 1.0) : 0.0;
    return std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dy);
}

void threadDefApply(an::ThreadDimensionDef& def, const json& j) {
    if (j.contains("toleranceField")) {
        def.toleranceField = strOr(j, "toleranceField");
        for (char c : def.toleranceField)
            if (!std::isalnum(static_cast<unsigned char>(c))) throw InputError("tolerance field: letters and digits only (6H, 6g)");
    }
    if (j.contains("offset")) def.offset = numOr(j, "offset", def.offset);
    if (j.contains("leaderAngle")) def.leaderAngleDeg = numOr(j, "leaderAngle", def.leaderAngleDeg);
    if (j.contains("textShift")) def.textShift = numOr(j, "textShift", def.textShift);
    if (j.contains("leader")) def.leader = boolOr(j, "leader", false);
    if (j.contains("leaderLength")) {
        def.leaderLength = numOr(j, "leaderLength", def.leaderLength);
        if (!(def.leaderLength > 0)) throw InputError("leaderLength must be > 0");
    }
}

// ---- bend table and hole tables (flat pattern views, GOST 2.109, 2.307)

// The bend table of a sheet: view = id of a flat pattern view; an empty id removes the table.
std::string setBendTable(std::uint32_t handle, std::string sheetId, std::string viewId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "setBendTable", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            if (viewId.empty()) {
                sd.bendTable.reset();
                return nullptr;
            }
            bool flat = false;
            for (const auto& v : sd.views) flat = flat || (v.id == viewId && v.kind == dd::ViewKind::Flat);
            if (!flat) throw InputError("the bend table belongs to a flat pattern view: '" + viewId + "' is not one");
            sd.bendTable = dd::BendTableDef{viewId};
            return nullptr;
        });
    });
}

void holeTableApply(an::HoleTableDef& def, const json& j) {
    if (j.contains("marking")) def.marking = enumFrom(j.at("marking"), kHoleMarkings, "hole marking");
    if (j.contains("marks")) def.marks = boolOr(j, "marks", true);
    if (j.contains("decimals")) {
        const int d = static_cast<int>(std::lround(numOr(j, "decimals", 2.0)));
        if (d < 0 || d > 4) throw InputError("decimals must be 0..4");
        def.decimals = d;
    }
    if (j.contains("threadTolerance")) {
        def.threadTolerance = strOr(j, "threadTolerance");
        for (char c : def.threadTolerance)
            if (!std::isalnum(static_cast<unsigned char>(c))) throw InputError("tolerance field: letters and digits only (6H, 6g)");
    }
    if (j.contains("originShift")) def.originShift = point2From(j.at("originShift"), "originShift");
}

// Hole table on a view: {id?, marking?, marks?, decimals?, threadTolerance?, originShift?,
// faceEdge? (index of a view edge of the entry face's picked line: the face of the edge),
// originEdge? (index of a view edge: its centre or start is the origin of the coordinates)}.
std::string addHoleTable(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "hole table");
        return transaction(s, "addHoleTable", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            an::HoleTableDef def;
            def.id = strOr(j, "id");
            if (def.id.empty()) def.id = freshId(s.doc, "HT");
            def.view = viewId;
            holeTableApply(def, j);
            if (j.contains("faceEdge") && !j.at("faceEdge").is_null()) {
                const std::size_t i = static_cast<std::size_t>(numOr(j, "faceEdge", -1.0));
                if (i >= cv.sheetView.view.edges.size()) throw InputError("faceEdge is not an edge of view '" + viewId + "'");
                const vw::ViewEdge& e = cv.sheetView.view.edges[i];
                if (!e.faceIndex) throw InputError("the picked line has no model face");
                def.face = take(dd::elementReference(*s.shown, m::ElementKind::Face, *e.faceIndex));
            }
            if (j.contains("originEdge") && !j.at("originEdge").is_null()) {
                const std::size_t i = static_cast<std::size_t>(numOr(j, "originEdge", -1.0));
                if (i >= cv.sheetView.view.edges.size()) throw InputError("originEdge is not an edge of view '" + viewId + "'");
                def.origin = featurePoint(s, cv.sheetView.view.edges[i]).first;
            }
            const std::string id = def.id;
            sd.holeTables.push_back(std::move(def));
            return {{"id", id}};
        });
    });
}

std::string setHoleTable(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "hole table");
        return transaction(s, "setHoleTable", [&]() -> json {
            for (auto& t : sheetOf(s, sheetId).holeTables) {
                if (t.id != id) continue;
                holeTableApply(t, j);
                if (j.contains("resetOrigin") && boolOr(j, "resetOrigin", false)) t.origin.reset();
                if (j.contains("resetFace") && boolOr(j, "resetFace", false)) t.face.reset();
                return nullptr;
            }
            throw InputError("unknown hole table '" + id + "'");
        });
    });
}

// Thread dimension (GOST 2.311, p. 5) on a view: the thread nearest to the sheet point `at`
// ([x, y]); {at, toleranceField?, offset?, leaderAngle?, textShift?, id?}.
std::string addThreadNote(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "thread dimension");
        return transaction(s, "addThreadNote", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            // Thread dimensions are placed on side and end views only (not on axonometry, GOST 2.317).
            const bool any = std::any_of(cv.threads.begin(), cv.threads.end(),
                                         [](const an::ThreadImage& t) { return t.aspect != an::ThreadAspect::Oblique; });
            if (!any) throw InputError("view '" + viewId + "' shows no thread to dimension");
            const dv::Point2 at = point2From(need(j, "at"), "at");
            const an::ThreadImage* best = nullptr;
            double bestD = 1e300;
            for (const an::ThreadImage& t : cv.threads) {
                if (t.aspect == an::ThreadAspect::Oblique) continue;
                double d;
                if (t.aspect == an::ThreadAspect::End) {
                    const dv::Point2 c = cv.sheetView.toSheet(t.majorArc.center);
                    d = std::abs(std::hypot(at.x - c.x, at.y - c.y) - t.majorArc.radius * cv.sheetView.scale);
                } else {
                    d = std::min(segmentDistance(at, cv.sheetView.toSheet(t.majorLines[0].a), cv.sheetView.toSheet(t.majorLines[0].b)),
                                 segmentDistance(at, cv.sheetView.toSheet(t.majorLines[1].a), cv.sheetView.toSheet(t.majorLines[1].b)));
                }
                if (d < bestD) {
                    bestD = d;
                    best = &t;
                }
            }
            if (best->faces.empty()) throw InputError("the thread has no face");
            dd::ThreadNoteItem item;
            item.id = strOr(j, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "TH");
            item.view = viewId;
            item.face = take(dd::elementReference(*s.shown, m::ElementKind::Face, best->faces.front()));
            threadDefApply(item.def, j);
            const std::string id = item.id;
            sd.threadNotes.push_back(std::move(item));
            return {{"id", id}, {"thread", an::threadDesignationText(best->thread)}};
        });
    });
}

std::string setThreadNote(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "thread dimension");
        return transaction(s, "setThreadNote", [&]() -> json {
            for (auto& t : sheetOf(s, sheetId).threadNotes) {
                if (t.id != id) continue;
                threadDefApply(t.def, j);
                return nullptr;
            }
            throw InputError("unknown thread dimension '" + id + "'");
        });
    });
}

// Undo/redo of the drawing edits: the definitions are restored and the drawing is updated
// against the shown model snapshot; if the update fails, the step is reverted.
std::string undoRedo(std::uint32_t handle, bool undo) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
        const std::string entry = take(undo ? s.history.undo(s.doc) : s.history.redo(s.doc));
        std::uint64_t serial = 0;
        const std::string label = splitStepLabel(entry, serial);
        const auto step = s.modelSteps.find(serial);
        const bool hasStep = serial != 0 && step != s.modelSteps.end();
        // The model before the step, to put back when the step cannot be applied.
        const std::string partNow = hasStep && s.kind == dd::ModelKind::Part && !step->second.partBefore.empty() ? take(s.part->toJson()) : std::string();
        const std::optional<dd::ModelSnapshot> shownNow = s.shown;
        const dd::AssemblySnapshotOptions explodeNow = s.explode;
        const auto revert = [&] {
            (void)(undo ? s.history.redo(s.doc) : s.history.undo(s.doc));
            s.explode = explodeNow;
            if (!partNow.empty()) replacePart(s, partNow);
            s.shown = shownNow;
            if (auto r = s.doc.update(*s.shown, *s.cache, s.spec ? s.spec->specification() : nullptr); r) s.lastReport = r.value();
        };
        try {
            if (hasStep) applyModelStep(s, step->second, !undo);
            // Undo and redo restore the exploded view of the drawing together with its settings.
            if (label == "setAssemblyExplode" && s.assembly) {
                std::vector<std::string> ignored;  // the same setting was applied when the step was made
                s.explode = dd::assemblyExplodeOptions(*s.assembly, s.doc.settings().assemblyExplode, ignored);
                s.shown = currentSnapshot(s);
            }
            dd::UpdateReport rep = runUpdate(s, *s.shown);
            return {{"label", label}, {"warnings", rep.warnings}, {"dangling", rep.dangling}, {"history", historyJson(s)}};
        } catch (...) {
            revert();
            throw;
        }
    });
}
std::string undoEdit(std::uint32_t handle) { return undoRedo(handle, true); }
std::string redoEdit(std::uint32_t handle) { return undoRedo(handle, false); }

// ---- picture

json curveJson(const vw::Curve2& c, const vw::SheetView& sv) {
    auto P = [&](dv::Point2 p) { return pointJson(sv.toSheet(p)); };
    if (const auto* l = std::get_if<dv::LineSeg>(&c)) return {{"type", "line"}, {"points", json::array({P(l->a), P(l->b)})}};
    if (const auto* a = std::get_if<dv::Arc>(&c))
        return {{"type", "arc"}, {"center", P(a->center)}, {"radius", a->radius * sv.scale},
                {"startDeg", a->startDeg}, {"endDeg", a->endDeg}};
    if (const auto* ci = std::get_if<dv::Circle>(&c))
        return {{"type", "circle"}, {"center", P(ci->center)}, {"radius", ci->radius * sv.scale}};
    const auto& pl = std::get<dv::Polyline>(c);
    json pts = json::array();
    for (const dv::Point2& p : pl.points) pts.push_back(P(p));
    return {{"type", "polyline"}, {"points", pts}, {"closed", pl.closed}};
}

std::vector<dv::Drawing> renderAll(Session& s) { return take(s.doc.render(&requireFont())); }

std::size_t sheetIndex(Session& s, const std::string& id) {
    for (std::size_t i = 0; i < s.doc.sheets().size(); ++i)
        if (s.doc.sheets()[i].id == id) return i;
    throw InputError("unknown sheet '" + id + "'");
}

// Sheet as SVG text (the export writer) plus the view edges in sheet coordinates for picking.
std::string sheetPicture(std::uint32_t handle, std::string sheetId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const std::size_t si = sheetIndex(s, sheetId);
        std::vector<dv::Drawing> drawings = renderAll(s);
        dv::SvgOptions so;
        so.font = &requireFont();
        so.title = s.doc.computedSheets()[si].title.designation;
        const std::string svg = take(dv::writeSvg(drawings[si], so));
        const dd::ComputedSheet& cs = s.doc.computedSheets()[si];
        json views = json::array();
        for (const dd::ComputedView& cv : cs.views) {
            json edges = json::array();
            for (std::size_t i = 0; i < cv.sheetView.view.edges.size(); ++i) {
                const vw::ViewEdge& e = cv.sheetView.view.edges[i];
                json je = curveJson(e.curve, cv.sheetView);
                je["index"] = i;
                je["visible"] = e.visibility == vw::Visibility::Visible;
                je["class"] = enumName(e.cls, kEdgeClasses);
                je["edgeIndex"] = e.edgeIndex ? json(*e.edgeIndex) : json(nullptr);
                je["faceIndex"] = e.faceIndex ? json(*e.faceIndex) : json(nullptr);
                edges.push_back(std::move(je));
            }
            const vw::Box2 b = cv.sheetView.sheetBounds();
            views.push_back({{"id", cv.id},
                             {"kind", enumName(cv.kind, kViewKinds)},
                             {"inGroup", inGroup(cv.def)},
                             {"label", cv.label},
                             {"scale", cv.scale.label()},
                             {"bounds", {{"minX", b.minX}, {"minY", b.minY}, {"maxX", b.maxX}, {"maxY", b.maxY}}},
                             // Sheet point = anchor + factor · (view point); view point = (P·right, P·up).
                             {"anchor", pointJson(cv.sheetView.anchor)},
                             {"factor", cv.sheetView.scale},
                             {"frame", {{"toward", vec3Json(cv.sheetView.view.frame.toward)},
                                        {"right", vec3Json(cv.sheetView.view.frame.right)},
                                        {"up", vec3Json(cv.sheetView.view.frame.up())}}},
                             {"edges", edges}});
        }
        return {{"sheet", sheetId}, {"width", cs.sheet.widthMm}, {"height", cs.sheet.heightMm}, {"svg", svg}, {"views", views}};
    });
}

// ---- specification

std::string specification(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!s.spec || !s.spec->specification())
            raise({k::ErrorCode::Unsupported, "a specification (GOST 2.106) is made for an assembly, the drawing model is a part"});
        const an::Specification& sp = *s.spec->specification();
        json sections = json::array();
        for (const an::SpecSectionData& sec : sp.sections) {
            json items = json::array();
            for (const an::SpecItem& it : sec.items)
                items.push_back({{"format", it.format}, {"zone", it.zone}, {"position", it.position},
                                 {"designation", it.designation}, {"name", it.name},
                                 {"quantity", it.quantity ? json(*it.quantity) : json(nullptr)}, {"note", it.note},
                                 {"amount", it.amount ? json(*it.amount) : json(nullptr)},
                                 {"mass", it.mass ? json(*it.mass) : json(nullptr)}});
            sections.push_back({{"section", enumName(sec.section, kSpecSections)}, {"title", an::sectionTitle(sec.section)}, {"items", items}});
        }
        json out = {{"designation", sp.designation}, {"name", sp.name}, {"sections", sections}, {"group", nullptr}};
        if (const an::GroupSpecification* g = s.spec->groupSpecification()) {
            // Group specification (GOST 2.113): quantities per configuration.
            json gs = json::array();
            for (const an::GroupSpecSection& sec : g->sections) {
                json items = json::array();
                for (const an::GroupSpecItem& it : sec.items)
                    items.push_back({{"format", it.item.format}, {"position", it.item.position},
                                     {"designation", it.item.designation}, {"name", it.item.name},
                                     {"quantities", it.quantities}, {"amounts", it.amounts}, {"constant", it.constant()}, {"note", it.item.note}});
                gs.push_back({{"section", enumName(sec.section, kSpecSections)}, {"title", an::sectionTitle(sec.section)}, {"items", items}});
            }
            out["group"] = {{"designation", g->designation}, {"name", g->name}, {"layout", an::toString(g->layout)},
                            {"configurations", g->configurations}, {"columnHeaders", g->columnHeaders}, {"sections", gs}};
        }
        return out;
    });
}

// ---- export

val bytesResult(const std::string& bytes) {
    val out = val::object();
    out.set("ok", true);
    val view(emscripten::typed_memory_view(bytes.size(), reinterpret_cast<const unsigned char*>(bytes.data())));
    out.set("value", view.call<val>("slice"));  // copy out of the module memory
    return out;
}
val bytesFailure(const std::string& text) { return val::global("JSON").call<val>("parse", text); }

template <typename Body>
val exported(Body&& body) {
    std::string bytes;
    const std::string status = guarded([&]() -> json {
        bytes = body();
        return nullptr;
    });
    if (status.rfind("{\"ok\":true", 0) != 0) return bytesFailure(status);
    return bytesResult(bytes);
}

// PDF of all drawing sheets and, for an assembly, the specification sheets after them.
val exportPdf(std::uint32_t handle, std::string optsText) {
    return exported([&]() -> std::string {
        Session& s = session(handle);
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        std::vector<dv::Drawing> drawings = renderAll(s);
        std::optional<an::SpecDocument> spec;
        if (s.spec && boolOr(opts, "specification", true)) spec = take(s.spec->render(&requireFont()));
        std::vector<const dv::Drawing*> pages;
        for (const auto& d : drawings) pages.push_back(&d);
        if (spec)
            for (const auto& d : spec->sheets) pages.push_back(&d);
        dv::PdfOptions po;
        po.font = &requireFont();
        po.title = s.doc.computedSheets().front().title.designation;
        return take(dv::writePdfPages(pages, po));
    });
}

val exportSheet(std::uint32_t handle, std::string sheetId, std::string format) {
    return exported([&]() -> std::string {
        Session& s = session(handle);
        const std::size_t si = sheetIndex(s, sheetId);
        std::vector<dv::Drawing> drawings = renderAll(s);
        if (format == "dxf") return take(dv::writeDxf(drawings[si]));
        if (format == "svg") {
            dv::SvgOptions so;
            so.font = &requireFont();
            return take(dv::writeSvg(drawings[si], so));
        }
        if (format == "pdf") {
            dv::PdfOptions po;
            po.font = &requireFont();
            return take(dv::writePdf(drawings[si], po));
        }
        throw InputError("sheet export format must be 'pdf', 'dxf' or 'svg'");
    });
}

}  // namespace

EMSCRIPTEN_BINDINGS(bendcore_drawing) {
    emscripten::function("drawingInfo", &drawingInfo);
    emscripten::function("drawMaterialLibrary", &drawMaterialLibrary);
    emscripten::function("drawLoadMaterials", &drawLoadMaterials);
    emscripten::function("setFont", &setFont);
    emscripten::function("createDrawing", &createDrawing);
    emscripten::function("loadDrawing", &loadDrawing);
    emscripten::function("dispose", &dispose);
    emscripten::function("describe", &documentDescribe);
    emscripten::function("save", &documentSave);
    emscripten::function("modelSave", &modelSave);
    emscripten::function("modelVariables", &modelVariables);
    emscripten::function("modelSetVariable", &modelSetVariable);
    emscripten::function("modelConfigurations", &modelConfigurations);
    emscripten::function("modelSetConfigurationCell", &modelSetConfigurationCell);
    emscripten::function("setModelProperties", &setModelProperties);
    emscripten::function("checkModel", &checkModel);
    emscripten::function("setAssemblyExplode", &setAssemblyExplode);
    emscripten::function("updateFromModel", &updateFromModel);
    emscripten::function("addSheet", &addSheet);
    emscripten::function("removeSheet", &removeSheet);
    emscripten::function("setSheet", &setSheet);
    emscripten::function("setSettings", &setSettings);
    emscripten::function("addView", &addView);
    emscripten::function("removeView", &removeView);
    emscripten::function("moveView", &moveView);
    emscripten::function("setView", &setView);
    emscripten::function("addDimension", &addDimension);
    emscripten::function("setDimension", &setDimension);
    emscripten::function("addReferenceDimension", &addReferenceDimension);
    emscripten::function("addSymbol", &addSymbol);
    emscripten::function("removeAnnotation", &removeAnnotation);
    emscripten::function("addBalloon", &addBalloon);
    emscripten::function("setBalloon", &setBalloon);
    emscripten::function("setAutoBalloon", &setAutoBalloon);
    emscripten::function("sheetPicture", &sheetPicture);
    emscripten::function("addLocalSection", &addLocalSection);
    emscripten::function("removeLocalSection", &removeLocalSection);
    emscripten::function("addUnderlay", &addUnderlay);
    emscripten::function("setUnderlay", &setUnderlay);
    emscripten::function("removeUnderlay", &removeUnderlay);
    emscripten::function("moveDimension", &moveDimension);
    emscripten::function("arrangeDimensions", &arrangeDimensions);
    emscripten::function("arrangeBalloons", &arrangeBalloons);
    emscripten::function("addDimensionGroup", &addDimensionGroup);
    emscripten::function("addThreadNote", &addThreadNote);
    emscripten::function("setThreadNote", &setThreadNote);
    emscripten::function("setBendTable", &setBendTable);
    emscripten::function("addHoleTable", &addHoleTable);
    emscripten::function("setHoleTable", &setHoleTable);
    emscripten::function("undo", &undoEdit);
    emscripten::function("redo", &redoEdit);
    emscripten::function("specification", &specification);
    emscripten::function("exportPdf", &exportPdf);
    emscripten::function("exportSheet", &exportSheet);
}
