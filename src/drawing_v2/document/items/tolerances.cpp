// Tolerances of form and position (GOST 2.308).

#include "edge_placement.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    json ts = json::array();
    for (const ToleranceItem& t : s.tolerances)
        ts.push_back({{"id", t.id}, {"view", t.view}, {"edge", refJson(t.edge)}, {"at", t.at},
                      {"characteristic", enumName(t.frame.characteristic, kGeomChars)},
                      {"tolerance", t.frame.tolerance}, {"diameterZone", t.frame.diameterZone},
                      {"datums", t.frame.datums}});
    js["tolerances"] = std::move(ts);
}

void fromJson(const json& js, SheetDef& s, int /*version*/) {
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
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    auto& seen = env.views;
    auto& annIds = env.annotationIds;
    for (const ToleranceItem& t : s.tolerances) {
        if (t.id.empty() || !annIds.insert(t.id).second) return invalid("drawing: empty or duplicate annotation id '" + t.id + "'");
        if (!seen.count(t.view)) return invalid("drawing: tolerance '" + t.id + "' refers to unknown view '" + t.view + "'");
        if (t.edge.kind != modeling::ElementKind::Edge) return invalid("drawing: tolerance '" + t.id + "' must reference an edge");
        if (t.frame.tolerance.empty()) return invalid("drawing: tolerance '" + t.id + "' has no value");
        // Базы допуска проверяет featureControlFrame при обновлении (ISO 1101, табл. 2).
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& indexOf = c.indexOf;
    UpdateReport& report = u.report;
    annotations::AnnotationStyle& style = u.style;
    const ModelBinding& binding = u.binding;
    // 6а. Допуски формы и расположения (ГОСТ 2.308): рамка снаружи вида на расстоянии 12 мм
    // от линии, соединительная линия от ближней стороны рамки к линии со стрелкой.
    for (ToleranceItem& ti : sd.tolerances) {
        const ComputedView& cv = cs.views[indexOf.at(ti.view)];
        std::string reason;
        auto pl = placeOnEdge(binding, cv, ti.edge, ti.at, reason);
        if (!pl) {
            report.dangling.push_back(sd.id + "/" + ti.id + ": " + reason);
            cs.tolerances.emplace_back(std::nullopt);
            continue;
        }
        auto fail = [&](const Error& e) { return Error{e.code, "sheet '" + sd.id + "', tolerance '" + ti.id + "': " + e.message}; };
        // Пробная рамка в начале координат — для габарита.
        auto probe = annotations::featureControlFrame({0, 0}, ti.frame, style);
        if (!probe) return fail(probe.error());
        const double fw = probe.value().box.width(), fh = probe.value().box.height();
        const double out = 12.0;
        const Point2 knee{pl->tip.x + out * pl->outward.x, pl->tip.y + out * pl->outward.y};
        // Рамка — горизонтально; конец соединительной линии — середина ближней к линии стороны.
        Point2 origin, attach;
        if (std::abs(pl->outward.y) >= std::abs(pl->outward.x)) {
            origin = {knee.x - 0.5 * fw, pl->outward.y > 0 ? knee.y : knee.y - fh};
            attach = {knee.x, pl->outward.y > 0 ? origin.y : origin.y + fh};
        } else {
            origin = {pl->outward.x > 0 ? knee.x : knee.x - fw, knee.y - 0.5 * fh};
            attach = {pl->outward.x > 0 ? origin.x : origin.x + fw, knee.y};
        }
        auto frame = annotations::featureControlFrame(origin, ti.frame, style);
        if (!frame) return fail(frame.error());
        auto lead = annotations::frameLeader({attach, pl->tip}, style);
        if (!lead) return fail(lead.error());
        annotations::SymbolGeometry g = std::move(frame).value().geometry;
        g.append(lead.value());
        cs.tolerances.emplace_back(std::move(g));
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const annotations::AnnotationStyle& style = e.style;
    for (const auto& g : cs.tolerances) {
        if (!g) continue;
        if (auto st = annotations::renderSymbol(d, *g, style); !st) return st.error();
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.tolerances) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.tolerances, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.tolerances, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind tolerancesKind;
const SheetItemKind tolerancesKind = {
    "tolerances", toJson, fromJson, validate,
    ResolveStage::Marks, 1, resolve,
    RenderSlot::Marks, 3, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
