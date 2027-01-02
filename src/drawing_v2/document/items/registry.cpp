// The registry of the kinds of sheet elements. Adding a kind: a file in this directory and one line here.

#include "item_kind.hpp"

#include <bendcore/drawing_v2/sheet_items.hpp>

namespace bendcore::drawing_v2::document::items {

extern const SheetItemKind dimensionsKind;
extern const SheetItemKind bendTableKind;
extern const SheetItemKind holeTablesKind;
extern const SheetItemKind coordinateTablesKind;
extern const SheetItemKind holeNotesKind;
extern const SheetItemKind roughnessKind;
extern const SheetItemKind tolerancesKind;
extern const SheetItemKind datumsKind;
extern const SheetItemKind threadNotesKind;
extern const SheetItemKind balloonsKind;
extern const SheetItemKind gearTableKind;
extern const SheetItemKind underlaysKind;
extern const SheetItemKind centerItemsKind;
extern const SheetItemKind areaHatchKind;
extern const SheetItemKind sectionHatchKind;
extern const SheetItemKind sheetShapesKind;
extern const SheetItemKind freeTablesKind;

namespace {

// The kinds of a resolve stage or render slot, ordered by their order numbers (stable).
template <typename Key, typename Pick, typename Order>
std::vector<const SheetItemKind*> ordered(Key key, Pick pick, Order order) {
    std::vector<const SheetItemKind*> out;
    for (const SheetItemKind* k : registry())
        if (pick(*k) == key) out.push_back(k);
    std::stable_sort(out.begin(), out.end(), [&](const SheetItemKind* a, const SheetItemKind* b) { return order(*a) < order(*b); });
    return out;
}

}  // namespace

const std::vector<const SheetItemKind*>& registry() {
    static const std::vector<const SheetItemKind*> kinds = {
        &dimensionsKind,
        &bendTableKind,
        &holeTablesKind,
        &coordinateTablesKind,
        &holeNotesKind,
        &roughnessKind,
        &tolerancesKind,
        &datumsKind,
        &threadNotesKind,
        &balloonsKind,
        &gearTableKind,
        &underlaysKind,
        &centerItemsKind,
        &areaHatchKind,
        &sectionHatchKind,
        &sheetShapesKind,
        &freeTablesKind
    };
    return kinds;
}

void writeItems(const SheetDef& s, json& js) {
    for (const SheetItemKind* k : registry()) k->toJson(s, js);
}

void readItems(const json& js, SheetDef& s, int version) {
    for (const SheetItemKind* k : registry()) k->fromJson(js, s, version);
}

Status validateItems(const SheetDef& s, ValidateEnv& env) {
    for (const SheetItemKind* k : registry())
        if (k->validate)
            if (auto st = k->validate(s, env); !st) return st;
    return okStatus();
}

Status resolveStage(ResolveStage stage, UpdateCtx& u, SheetCtx& c) {
    const auto kinds = ordered(stage, [](const SheetItemKind& k) { return k.resolveStage; },
                               [](const SheetItemKind& k) { return k.resolveOrder; });
    for (const SheetItemKind* k : kinds)
        if (k->resolve)
            if (auto st = k->resolve(u, c); !st) return st;
    return okStatus();
}

Status renderSlot(RenderSlot slot, RenderEnv& env) {
    const auto kinds = ordered(slot, [](const SheetItemKind& k) { return k.renderSlot; },
                               [](const SheetItemKind& k) { return k.renderOrder; });
    for (const SheetItemKind* k : kinds)
        if (k->render)
            if (auto st = k->render(env); !st) return st;
    return okStatus();
}

std::vector<std::string> annotationIds(const SheetDef& s) {
    std::vector<std::string> ids;
    for (const SheetItemKind* k : registry())
        if (k->collectIds) k->collectIds(s, ids);
    return ids;
}

std::size_t eraseItemsOfViews(SheetDef& s, const std::set<std::string>& views) {
    std::size_t n = 0;
    for (const SheetItemKind* k : registry())
        if (k->eraseByView) n += k->eraseByView(s, views);
    return n;
}

std::size_t eraseItemById(SheetDef& s, const std::string& id) {
    std::size_t n = 0;
    for (const SheetItemKind* k : registry())
        if (k->eraseById) n += k->eraseById(s, id);
    return n;
}

}  // namespace bendcore::drawing_v2::document::items

namespace bendcore::drawing_v2::document {

std::vector<std::string> sheetItemIds(const SheetDef& sheet) { return items::annotationIds(sheet); }

std::size_t eraseSheetItemsOfViews(SheetDef& sheet, const std::set<std::string>& views) {
    return items::eraseItemsOfViews(sheet, views);
}

std::size_t eraseSheetItem(SheetDef& sheet, const std::string& id) { return items::eraseItemById(sheet, id); }

std::string freshItemId(const DrawingDocument& doc, const std::string& prefix) {
    std::set<std::string> used;
    for (const SheetDef& s : doc.sheets()) {
        used.insert(s.id);
        for (const ViewDef& v : s.views) used.insert(v.id);
        for (const std::string& id : items::annotationIds(s)) used.insert(id);
    }
    for (int i = 1;; ++i) {
        std::string id = prefix + std::to_string(i);
        if (!used.count(id)) return id;
    }
}

}  // namespace bendcore::drawing_v2::document
