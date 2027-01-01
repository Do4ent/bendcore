// Registry of the kinds of sheet elements (dimensions, roughness signs, tolerances, datums, positions,
// thread dimensions, tables, underlays). One kind is one file in this directory plus one line in
// registry.cpp; the document, the file format and the editor bindings walk the registry instead of
// naming each kind (docs/drawing/DRAWING_DOCUMENT.md, "Sheet element kinds"). Internal header.
#pragma once

#include "../document_internal.hpp"
#include "../serialization_common.hpp"

#include <cctype>

namespace bendcore::drawing_v2::document::items {

// Checks shared by the kinds: views of the sheet by id (declared before the element) and the ids
// used by the annotations of the sheet so far (an id is unique within a sheet).
struct ValidateEnv {
    std::map<std::string, const ViewDef*>& views;
    std::set<std::string>& annotationIds;
};

// When the kind is computed while a sheet is updated (DrawingDocument::update phases).
enum class ResolveStage {
    None,        // nothing to compute
    Tables,      // before the layout: the tables reserve room on the sheet
    Dimensions,  // phase 5
    Marks,       // phase 6: roughness, tolerances, datums
    Positions    // phase 7: manual positions, gear table, thread dimensions
};

// Where the kind is drawn (DrawingDocument::render): before the views, after them (marks), with the
// tables in the top right corner, or last (positions).
enum class RenderSlot { None, Underlays, Marks, Tables, Positions };

// State of rendering one sheet shared by the kinds of the Tables slot.
struct RenderEnv {
    Drawing& d;
    const ComputedSheet& cs;
    const SheetDef& sd;
    const TextMetrics* metrics;
    const annotations::AnnotationStyle& style;
    const TitleBlockLayout& layout;
    const std::map<std::string, const ComputedView*>& byId;
    Rect cornerFrame;  // free frame of the corner sign, narrowed by the tables
    double tableTop;   // top of the next table in the top right corner
};

// Layer names of the output: ASCII letters, digits, '_' and '-', 31 characters at most (Layer::name). Empty: the default layer of the kind.
inline bool layerNameOk(const std::string& n) {
    if (n.size() > 31) return false;
    for (char ch : n)
        if (!(std::isalnum(static_cast<unsigned char>(ch)) && static_cast<unsigned char>(ch) < 128) && ch != '_' && ch != '-') return false;
    return true;
}

struct SheetItemKind {
    const char* key;  // key in the sheet object of the file; name of the kind
    void (*toJson)(const SheetDef& s, json& js);
    void (*fromJson)(const json& js, SheetDef& s, int version);
    Status (*validate)(const SheetDef& s, ValidateEnv& env);  // nullptr: nothing to check
    ResolveStage resolveStage = ResolveStage::None;
    int resolveOrder = 0;  // within the stage
    Status (*resolve)(UpdateCtx& u, SheetCtx& c) = nullptr;
    RenderSlot renderSlot = RenderSlot::None;
    int renderOrder = 0;  // within the slot
    Status (*render)(RenderEnv& env) = nullptr;
    // Ids of the elements that share the annotation id space (nullptr: the kind has none).
    void (*collectIds)(const SheetDef& s, std::vector<std::string>& ids) = nullptr;
    // Removes the elements of the views `views` (nullptr: they do not depend on views). Returns the count.
    std::size_t (*eraseByView)(SheetDef& s, const std::set<std::string>& views) = nullptr;
    // Removes the element with the id (nullptr: not removable by id). Returns the count.
    std::size_t (*eraseById)(SheetDef& s, const std::string& id) = nullptr;
};

// All kinds, in the order of the file and of the checks.
const std::vector<const SheetItemKind*>& registry();

// Helpers that walk the registry (items/registry.cpp).
void writeItems(const SheetDef& s, json& js);
void readItems(const json& js, SheetDef& s, int version);
Status validateItems(const SheetDef& s, ValidateEnv& env);
Status resolveStage(ResolveStage stage, UpdateCtx& u, SheetCtx& c);
Status renderSlot(RenderSlot slot, RenderEnv& env);
std::vector<std::string> annotationIds(const SheetDef& s);
std::size_t eraseItemsOfViews(SheetDef& s, const std::set<std::string>& views);
std::size_t eraseItemById(SheetDef& s, const std::string& id);

}  // namespace bendcore::drawing_v2::document::items
