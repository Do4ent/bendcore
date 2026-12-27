// Elements of the model on the drawing (W2-5): the list of the items of the part document, their transfer to the
// views, the change of a value from the drawing, automatic dimensioning and the completeness report
// (docs/drawing/ANNOTATIONS.md, "Элементы модели", "Автообразмеривание", "Полнота").

#include "drawing_internal.hpp"

namespace dw {

namespace {

json itemJson(const dd::ModelItem& it) {
    json j = {{"id", it.id},
              {"kind", dd::toString(it.kind)},
              {"nodeId", it.nodeId.empty() ? json(nullptr) : json(it.nodeId)},
              {"key", it.key},
              {"label", it.label},
              {"value", it.value},
              {"scale", it.scale},
              {"expression", it.expression},
              {"variable", it.variable.empty() ? json(nullptr) : json(it.variable)},
              {"variables", it.variables},
              {"dimension", it.geometry == dd::ModelItemGeometry::None ? json(nullptr) : json(enumName(it.dimension, kDimTypes))},
              {"hasGeometry", it.geometry != dd::ModelItemGeometry::None},
              {"note", it.note}};
    return j;
}

json skippedJson(const std::vector<dd::ModelSkipped>& v) {
    json out = json::array();
    for (const dd::ModelSkipped& k : v) out.push_back({{"item", k.item}, {"reason", k.reason}, {"text", k.text}});
    return out;
}

const dd::ModelItem& itemOf(const dd::ModelSnapshot& snap, const std::string& id) {
    for (const dd::ModelItem& it : snap.items)
        if (it.id == id) return it;
    throw InputError("the model has no item '" + id + "'");
}

// Arranges the views that got new dimensions (the arrangement lays out the types it knows and keeps the rest).
void arrangeViews(Session& s, const std::string& sheetId, const std::set<std::string>& viewIds) {
    for (const std::string& v : viewIds) {
        auto r = s.doc.arrangeDimensions(*s.shown, sheetId, v);
        (void)r;  // a view that cannot be arranged keeps the offsets it was made with
    }
}

}  // namespace

json modelItemsJson(const dd::ModelSnapshot& snap) {
    json items = json::array();
    for (const dd::ModelItem& it : snap.items) items.push_back(itemJson(it));
    json features = json::array();
    for (const auto& f : snap.features) features.push_back({{"id", f.id}, {"type", f.type}, {"label", f.label}, {"sketch", f.sketch}});
    return {{"items", items}, {"features", features}};
}

// The items of the part of the drawing (as the drawing shows it): sketch dimensions, parameters of operations,
// variables; the operations of the tree.
std::string modelItems(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
        return modelItemsJson(*s.shown);
    });
}

// Puts model items on the views of a sheet: opts {views?: [id], items?: [id], offset?}. Returns {transferred, skipped}.
std::string transferModelItems(std::uint32_t handle, std::string sheetId, std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "transferModelItems", [&]() -> json {
            dd::ModelTransferRequest rq;
            rq.sheet = sheetId;
            if (j.contains("views"))
                for (const json& v : j.at("views")) rq.views.push_back(v.get<std::string>());
            if (j.contains("items"))
                for (const json& v : j.at("items")) rq.items.push_back(v.get<std::string>());
            rq.offset = numOr(j, "offset", 10.0);
            const dd::ModelTransferReport rep = take(s.doc.transferModelItems(*s.shown, rq));
            std::set<std::string> viewIds;
            json transferred = json::array();
            for (const dd::ModelTransferred& t : rep.transferred) {
                transferred.push_back({{"item", t.item}, {"dimension", t.dimension}, {"view", t.view}});
                viewIds.insert(t.view);
            }
            if (j.contains("arrange") ? boolOr(j, "arrange", true) : true) arrangeViews(s, sheetId, viewIds);
            return {{"transferred", transferred}, {"skipped", skippedJson(rep.skipped)}};
        });
    });
}

// Basic automatic dimensioning of a view: opts {overall?, holes?, holeNotes?, positions?: "none"|"ordinate"|"table",
// offset?, arrange?}. Returns {dimensions, items, skipped}.
std::string autoDimension(std::uint32_t handle, std::string sheetId, std::string viewId, std::string optsText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = optsText.empty() ? json::object() : parseArg(optsText, "options");
        return transaction(s, "autoDimension", [&]() -> json {
            dd::AutoDimensionRequest rq;
            rq.sheet = sheetId;
            rq.view = viewId;
            rq.overall = boolOr(j, "overall", true);
            rq.holes = boolOr(j, "holes", true);
            rq.holeNotes = boolOr(j, "holeNotes", false);
            const std::string pos = strOr(j, "positions", "ordinate");
            if (pos == "none") rq.positions = dd::AutoDimensionRequest::Positions::None;
            else if (pos == "ordinate") rq.positions = dd::AutoDimensionRequest::Positions::Ordinate;
            else if (pos == "table") rq.positions = dd::AutoDimensionRequest::Positions::Table;
            else throw InputError("positions must be 'none', 'ordinate' or 'table'");
            rq.offset = numOr(j, "offset", 10.0);
            rq.arrange = boolOr(j, "arrange", true);
            const dd::AutoDimensionReport rep = take(s.doc.autoDimension(*s.shown, rq));
            return {{"dimensions", rep.dimensions}, {"items", rep.items}, {"skipped", skippedJson(rep.skipped)}};
        });
    });
}

// The report of the completeness of a sheet: {missing: [{feature, type, label, text}], withoutModelItem, ignored, notChecked}.
std::string completenessReport(std::uint32_t handle, std::string sheetId) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
        const dd::CompletenessReport rep = take(s.doc.completenessReport(*s.shown, sheetId));
        json missing = json::array();
        for (const dd::MissingDimension& m : rep.missing)
            missing.push_back({{"feature", m.feature}, {"type", m.type}, {"label", m.label}, {"text", m.text}});
        return {{"missing", missing}, {"withoutModelItem", rep.withoutModelItem}, {"ignored", rep.ignored}, {"notChecked", rep.notChecked}};
    });
}

// Operations that need no dimension on the sheet: a list of feature ids.
std::string setCompletenessIgnored(std::uint32_t handle, std::string sheetId, std::string listText) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(listText, "ignored");
        if (!j.is_array()) throw InputError("ignored must be an array of feature ids");
        return transaction(s, "setCompletenessIgnored", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            std::vector<std::string> ids;
            for (const json& v : j) {
                if (!v.is_string()) throw InputError("ignored must be an array of feature ids");
                ids.push_back(v.get<std::string>());
            }
            sd.completenessIgnored = std::move(ids);
            return {{"ignored", sd.completenessIgnored}};
        });
    });
}

// Changes the value of a model item in the part document and updates the drawing against the rebuilt part (one step of
// the history, the part and the drawing go back together). A formula of variables is refused with the names; a value
// the part does not rebuild with is taken back. Returns the update report.
std::string setModelItemValue(std::uint32_t handle, std::string itemId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (s.kind != dd::ModelKind::Part) raise({k::ErrorCode::Unsupported, "model items: the drawing model is an assembly"});
        if (!s.shown) raise({k::ErrorCode::InvalidInput, "drawing: the session has no model snapshot"});
        const dd::ModelItem item = itemOf(*s.shown, itemId);
        const std::string partBefore = take(s.part->toJson());
        dd::DrawingEditState before = dd::captureEditState(s.doc);
        std::optional<dd::ModelSnapshot> shownBefore = s.shown;
        if (auto st = dd::setModelItemValue(*s.part, item, text); !st) {
            // The document is as before (the rollback is in setModelItemValue); restore it from the text to be sure.
            replacePart(s, partBefore);
            raise(st.error());
        }
        try {
            const dd::ModelSnapshot snap = partSnapshot(s);
            json rep = updateReportJson(runUpdate(s, snap));
            recordModelStep(s, std::move(before), "setModelItemValue", ModelStep{partBefore, take(s.part->toJson()), std::move(shownBefore), s.shown});
            return rep;
        } catch (...) {
            replacePart(s, partBefore);
            throw;
        }
    });
}

void register_model_items() {
    emscripten::function("modelItems", &modelItems);
    emscripten::function("transferModelItems", &transferModelItems);
    emscripten::function("autoDimension", &autoDimension);
    emscripten::function("completenessReport", &completenessReport);
    emscripten::function("setCompletenessIgnored", &setCompletenessIgnored);
    emscripten::function("setModelItemValue", &setModelItemValue);
}

}  // namespace dw
