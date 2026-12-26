// DXF underlays (underlay.hpp).

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    if (!s.underlays.empty()) {
        json us = json::array();
        for (const UnderlayItem& u : s.underlays) us.push_back(underlayJson(u));
        js["underlays"] = std::move(us);
    }
}

void fromJson(const json& js, SheetDef& s, int /*version*/) {
    if (js.contains("underlays"))
        for (const json& ju : js.at("underlays")) s.underlays.push_back(underlayFrom(ju));
}

Status validate(const SheetDef& s, ValidateEnv& /*env*/) {
    std::set<std::string> underlayIds;
    for (const UnderlayItem& u : s.underlays) {
        if (u.id.empty() || !underlayIds.insert(u.id).second) return invalid("drawing: empty or duplicate underlay id '" + u.id + "'");
        if (!(std::isfinite(u.scale) && u.scale > 0)) return invalid("drawing: underlay '" + u.id + "': scale must be positive");
        if (!std::isfinite(u.position.x) || !std::isfinite(u.position.y))
            return invalid("drawing: underlay '" + u.id + "' has a non-finite position");
        if (u.entities.empty()) return invalid("drawing: underlay '" + u.id + "' has no entities");
    }
    return okStatus();
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const SheetDef& sd = e.sd;
    const TextMetrics* metrics = e.metrics;
    // Подложки DXF — первыми после рамки: виды и аннотации ложатся поверх (underlay.hpp).
    for (const UnderlayItem& u : sd.underlays)
        if (auto st = addUnderlay(d, u, metrics); !st) return Error{st.error().code, "sheet '" + cs.id + "': " + st.error().message};
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.underlays) ids.push_back(item.id);
}

}  // namespace

extern const SheetItemKind underlaysKind;
const SheetItemKind underlaysKind = {
    "underlays", toJson, fromJson, validate,
    ResolveStage::None, 0, nullptr,
    RenderSlot::Underlays, 0, render,
    collectIds,
    nullptr,
    nullptr};

}  // namespace bendcore::drawing_v2::document::items
