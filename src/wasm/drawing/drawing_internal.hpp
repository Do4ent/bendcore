// Internal declarations shared by the files of the drawing WebAssembly module (src/wasm/drawing/*.cpp):
// helpers, the session registry, the tables of names and every entry point. Not a public API.
#pragma once


#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/drawing_v2/drawing_document.hpp>
#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/sheet_items.hpp>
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

#include "../wasm_threads.hpp"

using emscripten::val;
using nlohmann::json;
namespace k = bendcore::kernel;
namespace m = bendcore::modeling;
namespace dv = bendcore::drawing_v2;
namespace dd = bendcore::drawing_v2::document;
namespace vw = bendcore::drawing_v2::views;
namespace an = bendcore::drawing_v2::annotations;
namespace asmv = bendcore::assembly_v2;

namespace dw {

// Malformed argument from JS (wrong type, missing field, unknown value) -> InvalidInput.
struct InputError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Failure of a kernel call that carries its own code.
struct KernelFailure {
    k::Error error;
};

template <typename E>
using Table = std::vector<std::pair<E, const char*>>;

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

[[noreturn]] void raise(const k::Error& e);
std::string okText(const json& value);
std::string failText(const std::string& code, const std::string& message);
json parseArg(const std::string& text, const char* what);
const std::shared_ptr<const m::FeatureRegistry>& registry();
std::optional<dv::TrueTypeFont>& font();
const dv::TrueTypeFont& requireFont();
extern const Table<dv::GostFormat> kFormats;
extern const Table<dv::Orientation> kOrient;
extern const Table<dd::ViewKind> kViewKinds;
extern const Table<an::HoleMarking> kHoleMarkings;
extern const Table<vw::ProjectionMethod> kProjection;
extern const Table<dd::SheetStyle> kSheetStyles;
extern const Table<vw::SheetSide> kSides;
extern const Table<vw::StandardView> kStandard;
extern const Table<vw::Axonometry> kAxo;
extern const Table<vw::SectionKind> kSecKinds;
extern const Table<an::DimensionType> kDimTypes;
extern const Table<an::CircleDistanceMode> kCircleModes;
extern const Table<an::ArrowPlacement> kArrowPlacements;
extern const Table<an::TextPlacement> kTextPlacements;
extern const Table<an::DimensionNotation> kNotations;
extern const Table<an::ToleranceDisplay> kTolDisp;
extern const Table<an::RoughnessMethod> kRoughMethods;
extern const Table<an::GeometricCharacteristic> kGeomChars;
extern const Table<vw::EdgeClass> kEdgeClasses;
extern const Table<an::SpecSection> kSpecSections;
std::string strOr(const json& j, const char* name, const std::string& def = {});
double numOr(const json& j, const char* name, double def);
bool boolOr(const json& j, const char* name, bool def);
const json& need(const json& j, const char* name);
vw::Vec3 vec3From(const json& j, const char* what);
dv::Point2 point2From(const json& j, const char* what);
json vec3Json(const vw::Vec3& v);
json pointJson(dv::Point2 p);
std::optional<vw::ScaleRatio> scaleFrom(const json& j);
json scaleJson(const std::optional<vw::ScaleRatio>& s);
dd::SheetFormat formatFrom(const json& j, const dd::SheetFormat& base = {});
json titleJson(const dd::TitleFields& t);
void titleApply(dd::TitleFields& t, const json& j);
an::RoughnessSpec roughFrom(const json& j);
json roughJson(const an::RoughnessSpec& r);
json propertiesJson(const dd::ModelProperties& p);
void propertiesApply(dd::ModelProperties& p, const json& j);
std::map<std::uint32_t, std::unique_ptr<Session>>& sessions();
std::uint32_t& nextHandle();
Session& session(std::uint32_t handle);
dd::ModelSnapshot partSnapshot(Session& s);
dd::ModelSnapshot currentSnapshot(Session& s);
dd::UpdateReport runUpdate(Session& s, const dd::ModelSnapshot& snap);
std::string stepLabel(const std::string& method, std::uint64_t serial);
std::string splitStepLabel(const std::string& label, std::uint64_t& serial);
void recordModelStep(Session& s, dd::DrawingEditState before, const std::string& method, ModelStep step);
void replacePart(Session& s, const std::string& text);
void applyModelStep(Session& s, const ModelStep& st, bool forward);
json updateReportJson(const dd::UpdateReport& r);
dd::SheetDef& sheetOf(Session& s, const std::string& id);
const dd::ComputedSheet& computedSheetOf(Session& s, const std::string& id);
const dd::ComputedView& computedViewOf(const dd::ComputedSheet& cs, const std::string& id);
json underlayJson(const dd::UnderlayItem& u);
std::string freshId(const dd::DrawingDocument& doc, const std::string& prefix);
json tableJson(const an::TableSpec& t);
json viewDefJson(const dd::ViewDef& v);
bool inGroup(const dd::ViewDef& v);
std::string plainLabel(const std::string& label);
json historyJson(const Session& s);
json groupJson(const Session& s);
json describe(Session& s);
json modelItemsJson(const dd::ModelSnapshot& snap);
dd::SheetDef newSheet(const dd::DrawingDocument& doc, const json& opts);
std::uint32_t registerSession(std::unique_ptr<Session> s);
void initialise(Session& s, bool forceSpec);
std::unique_ptr<Session> sessionForModel(const std::string& kind, const std::string& modelJson, const json& opts);
std::string createDrawing(std::string kind, std::string modelJson, std::string optionsText);
std::string loadDrawing(std::string drawingJson, std::string modelJson);
std::string drawingInfo();
std::string drawMaterialLibrary();
std::string drawLoadMaterials(std::string level, std::string text);
std::string setFont(std::string bytes, std::string source);
std::string dispose(std::uint32_t handle);
std::string documentDescribe(std::uint32_t handle);
std::string documentSave(std::uint32_t handle);
std::string modelSave(std::uint32_t handle);
json configurationTableJson(const m::PartDocument& part);
std::string modelConfigurations(std::uint32_t handle);
std::string modelSetConfigurationCell(std::uint32_t handle, int row, int column, std::string value);
std::string modelVariables(std::uint32_t handle);
json stalenessJson(const dd::StalenessReport& r);
std::string modelSetVariable(std::uint32_t handle, std::string name, std::string expression);
std::string checkModel(std::uint32_t handle);
std::string setAssemblyExplode(std::uint32_t handle, std::string text);
std::string updateFromModel(std::uint32_t handle);
std::string setModelProperties(std::uint32_t handle, std::string text);
std::string setSettings(std::uint32_t handle, std::string text);
std::string addSheet(std::uint32_t handle, std::string text);
std::string removeSheet(std::uint32_t handle, std::string id);
std::string setSheet(std::uint32_t handle, std::string id, std::string text);
void flatApply(dd::ViewDef& v, const json& j);
void orientBase(dd::ViewDef& v, const json& j);
std::string addView(std::uint32_t handle, std::string sheetId, std::string text);
void collectDependents(const dd::SheetDef& sd, const std::string& id, std::set<std::string>& out);
std::string removeView(std::uint32_t handle, std::string sheetId, std::string viewId);
std::string moveView(std::uint32_t handle, std::string sheetId, std::string viewId, double x, double y);
std::string setView(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text);
an::Anchor anchorTo(const Session& s, an::RefKind kind, std::uint32_t index, an::AnchorKind ak);
const vw::ViewEdge& pickedEdge(const dd::ComputedView& cv, const json& pick);
std::optional<dv::Point2> lineDirection(const vw::ViewEdge& e);
std::pair<an::Anchor, dv::Point2> featurePoint(const Session& s, const vw::ViewEdge& e);
// Point of the view (mm of the model in the view plane) of a point of the sheet (mm); a representative point of a view edge; the
// optional "layer" of an item (null - the default layer). Shared by the items that are placed on a view (center_items.cpp).
dv::Point2 viewPointOf(const dd::ComputedView& cv, dv::Point2 p);
dv::Point2 representativePoint(const vw::ViewEdge& e);
void applyLayer(std::string& layer, const json& j);
an::DimensionDef dimensionFromPicks(const Session& s, const dd::ComputedView& cv, const json& picks, const json& opts);
std::string addDimension(std::uint32_t handle, std::string sheetId, std::string viewId, std::string picksText, std::string optsText);
std::string addReferenceDimension(std::uint32_t handle, std::string sheetId, std::string viewId, std::string measurementId,
                                  std::string optsText);
std::string setDimension(std::uint32_t handle, std::string sheetId, std::string id, std::string text);
m::TopoReference edgeReferenceOfPick(const Session& s, const dd::ComputedView& cv, const json& pick);
std::string addSymbol(std::uint32_t handle, std::string sheetId, std::string viewId, std::string kind, std::string pickText,
                      std::string specText);
std::string addBalloon(std::uint32_t handle, std::string sheetId, std::string viewId, std::string pickText, std::string specText);
std::string setBalloon(std::uint32_t handle, std::string sheetId, std::string id, std::string text);
std::string setAutoBalloon(std::uint32_t handle, std::string sheetId, std::string viewId, std::uint32_t definition, std::string text);
std::string removeAnnotation(std::uint32_t handle, std::string sheetId, std::string id);
an::ModelBinding shownBinding(const Session& s);
dd::ViewDef& viewDefOf(dd::SheetDef& sd, const std::string& id);
std::string addLocalSection(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text);
std::string removeLocalSection(std::uint32_t handle, std::string sheetId, std::string viewId, int index);
std::string addUnderlay(std::uint32_t handle, std::string sheetId, std::string bytes, std::string text);
std::string setUnderlay(std::uint32_t handle, std::string sheetId, std::string id, std::string text);
std::string removeUnderlay(std::uint32_t handle, std::string sheetId, std::string id);
std::string moveDimension(std::uint32_t handle, std::string sheetId, std::string id, double x, double y);
std::string arrangeDimensions(std::uint32_t handle, std::string sheetId, std::string viewId);
std::string arrangeBalloons(std::uint32_t handle, std::string sheetId, std::string viewId);
std::string addDimensionGroup(std::uint32_t handle, std::string sheetId, std::string viewId, std::string picksText, std::string optsText);
double segmentDistance(dv::Point2 p, dv::Point2 a, dv::Point2 b);
void threadDefApply(an::ThreadDimensionDef& def, const json& j);
std::string setBendTable(std::uint32_t handle, std::string sheetId, std::string viewId);
void holeTableApply(an::HoleTableDef& def, const json& j);
std::string addHoleTable(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text);
std::string setHoleTable(std::uint32_t handle, std::string sheetId, std::string id, std::string text);
std::string addThreadNote(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text);
std::string setThreadNote(std::uint32_t handle, std::string sheetId, std::string id, std::string text);
std::string undoRedo(std::uint32_t handle, bool undo);
std::string undoEdit(std::uint32_t handle);
std::string redoEdit(std::uint32_t handle);
json curveJson(const vw::Curve2& c, const vw::SheetView& sv);
std::vector<dv::Drawing> renderAll(Session& s);
std::size_t sheetIndex(Session& s, const std::string& id);
std::string sheetPicture(std::uint32_t handle, std::string sheetId);
std::string specification(std::uint32_t handle);
val bytesResult(const std::string& bytes);
val bytesFailure(const std::string& text);
val exportPdf(std::uint32_t handle, std::string optsText);
val exportSheet(std::uint32_t handle, std::string sheetId, std::string format);

template <typename T>
T take(k::Result<T> r) {
    if (!r) raise(r.error());
    return std::move(r).value();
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
        if (rep.tableSheetsNeeded > 0) result["tableSheetsNeeded"] = rep.tableSheetsNeeded;
        s.history.record(std::move(before), label);
    } catch (...) {
        s.doc.sheets() = backup;
        // The restored definitions were valid: recompute them so that the computed state matches.
        if (auto r = s.doc.update(*s.shown, *s.cache, s.spec ? s.spec->specification() : nullptr); r) s.lastReport = r.value();
        throw;
    }
    return result;
}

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

void register_creation();
void register_entry_points();
void register_settings();
void register_sheets();
void register_views();
void register_annotations();
void register_sections();
void register_underlay();
void register_dimensions_edit();
void register_tables();
void register_free_tables();
// The free tables of a sheet for describe() (free_tables.cpp).
json freeTablesJson(const Session& s, const dd::SheetDef& sd);
void register_center_items();
void register_section_hatches();
void register_sheet_shapes();
// Name of the line type of a free shape of the sheet in the JS API (solidThick, solidThin, dashed, dashDotThin, dashDotThick, dashDotDot).
const char* shapeLineTypeName(dv::LineType t);
void register_model_items();
void register_history();
void register_picture();
void register_specification();
void register_export();

}  // namespace dw
