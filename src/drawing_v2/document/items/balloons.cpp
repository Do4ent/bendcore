// Manual positions of the parts list (GOST 2.109).

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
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
}

void fromJson(const json& js, SheetDef& s, int /*version*/) {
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
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    auto& seen = env.views;
    auto& annIds = env.annotationIds;
    for (const BalloonItem& b : s.balloons) {
        if (b.id.empty() || !annIds.insert(b.id).second) return invalid("drawing: empty or duplicate annotation id '" + b.id + "'");
        if (!seen.count(b.view)) return invalid("drawing: position '" + b.id + "' refers to unknown view '" + b.view + "'");
        if (b.edge.kind != modeling::ElementKind::Edge) return invalid("drawing: position '" + b.id + "' must reference an edge");
        if (b.at && (!std::isfinite(b.at->x) || !std::isfinite(b.at->y)))
            return invalid("drawing: position '" + b.id + "' has a non-finite shelf point");
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& indexOf = c.indexOf;
    auto& manualDefinitions = c.manualDefinitions;
    auto& arrangedManual = c.arrangedManual;
    auto& edgePosition = c.edgePosition;
    const ModelSnapshot& model = u.model;
    UpdateReport& report = u.report;
    const ModelBinding& binding = u.binding;
    const annotations::Specification* spec = u.spec;
    // 7. Позиции по спецификации (ГОСТ 2.109). Сначала ручные: точка выноски на видимой линии
    // выбранного ребра, номер — позиция детали, которой принадлежит ребро.
    // Определение с позицией для каждого ребра (0 — нет): деталь или подсборка-сборочная единица.
    if (model.kind == ModelKind::Assembly && spec) {
        edgePosition.assign(model.edgeOwner.size(), assembly_v2::DefinitionId(0));
        for (std::uint32_t e = 0; e < edgePosition.size(); ++e)
            if (auto o = positionOwner(model, e, *spec)) edgePosition[e] = *o;
    }
    if (!sd.balloons.empty() && model.kind != ModelKind::Assembly)
        return invalid("sheet '" + sd.id + "': positions need an assembly model");
    for (BalloonItem& bi : sd.balloons) {
        const ComputedView& cv = cs.views[indexOf.at(bi.view)];
        ModelRef ref;
        ref.kind = annotations::RefKind::Edge;
        ref.persistent = bi.edge;
        auto rb = annotations::rebindRef(ref, binding);
        std::optional<std::pair<Point2, double>> best;
        if (rb.ok) {
            for (const ViewEdge& e : cv.sheetView.view.edges) {
                if (e.visibility != Visibility::Visible || !e.edgeIndex || *e.edgeIndex != ref.index) continue;
                auto p = pickShown(cv.sheetView, e.curve);
                if (p && (!best || p->second > best->second)) best = p;
            }
        }
        std::optional<int> position;
        std::optional<assembly_v2::DefinitionId> owner;
        if (rb.ok) {
            owner = positionOwner(model, ref.index, *spec);
            if (owner) position = spec->positionOf(*owner);
        }
        if (!rb.ok || !best || !position) {
            report.dangling.push_back(sd.id + "/" + bi.id + ": " +
                                      (!rb.ok   ? "reference is broken: " + rb.detail
                                       : !best ? "edge is not shown as a visible line in view '" + bi.view + "'"
                                               : "the part of the edge has no position in the specification"));
            cs.manualBalloons.emplace_back(std::nullopt);
            continue;
        }
        bi.edge = ref.persistent;
        annotations::Balloon b;
        b.definition = *owner;
        b.target = cv.sheetView.toSheet(best->first);
        b.at = bi.at && !bi.arranged ? *bi.at : Point2{b.target.x + 12.0, b.target.y + 8.0};
        b.text = std::to_string(*position);
        manualDefinitions.insert(*owner);
        if (bi.arranged) arrangedManual.push_back({cs.manualBalloons.size(), bi.view});
        cs.manualBalloons.emplace_back(std::move(b));
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const SheetDef& sd = e.sd;
    const annotations::AnnotationStyle& style = e.style;
    for (const annotations::Balloon& b : cs.balloons) {
        auto g = annotations::balloonGeometry(b, {}, style);
        if (!g) return g.error();
        if (auto st = annotations::renderSymbol(d, g.value(), style); !st) return st.error();
    }
    for (std::size_t i = 0; i < cs.manualBalloons.size(); ++i) {
        if (!cs.manualBalloons[i]) continue;
        auto g = annotations::balloonGeometry(*cs.manualBalloons[i], {}, style);
        if (!g) return Error{g.error().code, "sheet '" + cs.id + "', position '" + sd.balloons[i].id + "': " + g.error().message};
        if (auto st = annotations::renderSymbol(d, g.value(), style); !st) return st.error();
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.balloons) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.balloons, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.balloons, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind balloonsKind;
const SheetItemKind balloonsKind = {
    "balloons", toJson, fromJson, validate,
    ResolveStage::Positions, 0, resolve,
    RenderSlot::Positions, 0, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
