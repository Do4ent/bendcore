// Dimensions (GOST 2.307): references re-bound to the new shape, values recomputed from the view.

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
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
        // Level-2 fields (format v5): written only when set, so files without them keep the older shape.
        if (def.half) ds.back()["half"] = true;
        if (def.circleMode != annotations::CircleDistanceMode::Centers) ds.back()["circleMode"] = enumName(def.circleMode, kCircleModes);
        if (def.arrows != annotations::ArrowPlacement::Auto) ds.back()["arrows"] = enumName(def.arrows, kArrowPlacements);
        if (def.textPlacement != annotations::TextPlacement::Auto) ds.back()["textPlacement"] = enumName(def.textPlacement, kTextPlacements);
        if (def.ordinateY) ds.back()["ordinateY"] = true;
        if (def.notation != annotations::DimensionNotation::None) ds.back()["notation"] = enumName(def.notation, kNotations);
        if (!d.measurement.empty()) ds.back()["measurement"] = d.measurement;
        if (!d.source.empty())
            ds.back()["source"] = {{"kind", d.source.kind}, {"nodeId", d.source.nodeId}, {"key", d.source.key}};
        if (!d.group.empty()) {
            ds.back()["group"] = d.group;
            ds.back()["groupMode"] = toString(d.groupMode);
            if (d.groupMode == DimensionGroupMode::Baseline) ds.back()["groupSpacing"] = d.groupSpacing;
        }
    }
    js["dimensions"] = std::move(ds);
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (js.contains("dimensions")) {
        for (const json& jd : js.at("dimensions")) {
            DimensionItem di;
            di.id = str(jd, "id");
            di.view = str(jd, "view");
            auto& def = di.def;
            def.type = enumValue(field(jd, "type"), kDimTypes, "dimension type");
            if (version < 5 && def.type >= annotations::DimensionType::Chamfer)
                fail("dimension '" + di.id + "': dimension type '" + enumName(def.type, kDimTypes) + "' needs format version 5");
            for (const char* key : {"half", "circleMode", "arrows", "textPlacement", "ordinateY", "notation"})
                if (version < 5 && jd.contains(key)) fail("dimension '" + di.id + "': field '" + key + "' needs format version 5");
            def.half = flag(jd, "half", false);
            if (jd.contains("circleMode")) def.circleMode = enumValue(jd.at("circleMode"), kCircleModes, "circle distance mode");
            if (jd.contains("arrows")) def.arrows = enumValue(jd.at("arrows"), kArrowPlacements, "arrow placement");
            if (jd.contains("textPlacement")) def.textPlacement = enumValue(jd.at("textPlacement"), kTextPlacements, "text placement");
            def.ordinateY = flag(jd, "ordinateY", false);
            if (jd.contains("notation")) def.notation = enumValue(jd.at("notation"), kNotations, "dimension notation");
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
            if (jd.contains("source") && !jd.at("source").is_null()) {
                if (version < DrawingDocument::kFmtModelItems)
                    fail("dimension '" + di.id + "': source needs format version " + std::to_string(DrawingDocument::kFmtModelItems));
                const json& js2 = jd.at("source");
                di.source.kind = str(js2, "kind");
                di.source.nodeId = str(js2, "nodeId");
                di.source.key = str(js2, "key");
                if (di.source.kind != "sketchDimension" && di.source.kind != "featureParameter" && di.source.kind != "variable")
                    fail("dimension '" + di.id + "': unknown source kind '" + di.source.kind + "'");
            }
            if (def.reference && def.tolerance) fail("dimension '" + di.id + "': a reference dimension has no tolerance");
            if (def.supplementary && def.type != annotations::DimensionType::Angle)
                fail("dimension '" + di.id + "': only an angle can be supplementary");
            di.group = str(jd, "group");
            if (!di.group.empty()) {
                const std::string mode = str(jd, "groupMode");
                if (mode == "baseline") di.groupMode = DimensionGroupMode::Baseline;
                else if (mode == "ordinate") {
                    if (version < 5) fail("dimension '" + di.id + "': group mode 'ordinate' needs format version 5");
                    di.groupMode = DimensionGroupMode::Ordinate;
                } else if (mode == "chain" || mode.empty()) di.groupMode = DimensionGroupMode::Chain;
                else fail("unknown dimension group mode '" + mode + "'");
                di.groupSpacing = num(jd, "groupSpacing", 7.0);
                if (!(di.groupSpacing >= 7.0 - 1e-9)) fail("dimension group spacing must be at least 7 mm (GOST 2.307)");
            }
            s.dimensions.push_back(std::move(di));
        }
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    auto& seen = env.views;
    auto& annIds = env.annotationIds;
    for (const DimensionItem& d : s.dimensions) {
        if (d.id.empty() || !annIds.insert(d.id).second) return invalid("drawing: empty or duplicate annotation id '" + d.id + "'");
        if (!seen.count(d.view)) return invalid("drawing: dimension '" + d.id + "' refers to unknown view '" + d.view + "'");
        if (seen[d.view]->kind == ViewKind::Flat)
            return invalid("drawing: dimension '" + d.id + "': dimensions are not placed on a flat pattern view (its size is in the title and the bend table)");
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
    // 5. Размеры: перепривязка ссылок к новой форме и пересчёт по виду. Группы цепочкой и
    // от базы сначала перестраиваются по текущему положению своих точек (ГОСТ 2.307).
    {
        std::map<std::string, std::vector<std::size_t>> groups;
        for (std::size_t di = 0; di < sd.dimensions.size(); ++di)
            if (!sd.dimensions[di].group.empty()) groups[sd.dimensions[di].group].push_back(di);
        for (const auto& [gid, idx] : groups) {
            DimensionItem& head = sd.dimensions[idx.front()];
            const annotations::DimensionType type = head.def.type;
            if (type != annotations::DimensionType::Horizontal && type != annotations::DimensionType::Vertical) continue;
            bool same = true;
            for (std::size_t di : idx)
                same = same && sd.dimensions[di].view == head.view && sd.dimensions[di].def.type == type &&
                       sd.dimensions[di].groupMode == head.groupMode && sd.dimensions[di].def.anchors.size() == 2;
            std::vector<Anchor> pts = head.def.offsetFrom;
            if (!same || pts.size() < 2 || !indexOf.count(head.view)) continue;
            const ComputedView& gv = cs.views[indexOf.at(head.view)];
            auto coord = [&](Anchor a) -> std::optional<double> {
                if (!annotations::rebindRef(a.ref, binding).ok) return std::nullopt;
                auto p = annotations::anchorPoint(a, binding, gv.sheetView.view);
                if (!p) return std::nullopt;
                return type == annotations::DimensionType::Horizontal ? p.value().x : p.value().y;
            };
            if (head.groupMode == DimensionGroupMode::Chain) {
                if (idx.size() + 1 != pts.size()) continue;  // звено удалено — пары не перестраиваются
                std::vector<std::pair<double, std::size_t>> order;
                for (std::size_t k = 0; k < pts.size(); ++k) {
                    auto c = coord(pts[k]);
                    if (!c) break;
                    order.emplace_back(*c, k);
                }
                if (order.size() != pts.size()) continue;  // висячая точка — размер сообщит сам
                std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                for (std::size_t k = 0; k < idx.size(); ++k)
                    sd.dimensions[idx[k]].def.anchors = {pts[order[k].second], pts[order[k + 1].second]};
            } else {
                auto base = coord(pts.front());
                if (!base) continue;
                // Меньший размер — на ближнюю к контуру линию: линии группы (|offset|) остаются
                // те же, по ним заново раздаются размеры в порядке длины.
                std::vector<std::pair<double, std::size_t>> order;
                std::vector<double> lines;
                for (std::size_t di : idx) {
                    auto c = coord(sd.dimensions[di].def.anchors[1]);
                    if (!c) break;
                    order.emplace_back(std::abs(*c - *base), di);
                    lines.push_back(std::abs(sd.dimensions[di].def.offset));
                }
                if (order.size() != idx.size()) continue;
                std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                std::sort(lines.begin(), lines.end());
                const double sign = head.def.offset >= 0 ? 1.0 : -1.0;
                for (std::size_t r = 0; r < order.size(); ++r) sd.dimensions[order[r].second].def.offset = sign * lines[r];
            }
        }
    }
    cs.dimensions.resize(sd.dimensions.size());
    for (std::size_t di = 0; di < sd.dimensions.size(); ++di) {
        DimensionItem& item = sd.dimensions[di];
        const ComputedView& cv = cs.views[indexOf.at(item.view)];
        DimensionReport dr;
        dr.sheet = sd.id;
        dr.id = item.id;
        dr.oldValue = item.lastValue;
        annotations::DimensionDef def = item.def;
        def.letter = u.groupLetter(sd.id, item.id);
        std::string broken;
        modeling::ResolveMethod worst = modeling::ResolveMethod::Exact;
        auto rebindAll = [&](std::vector<Anchor>& anchors) {
            for (Anchor& a : anchors) {
                const std::string label = a.ref.persistent.name.empty() ? "unnamed element" : "'" + a.ref.persistent.name + "'";
                auto rb = annotations::rebindRef(a.ref, binding);
                if (rank(rb.method) > rank(worst)) worst = rb.method;
                if (!rb.ok && broken.empty()) broken = "reference " + label + " is broken: " + rb.detail;
            }
        };
        rebindAll(def.anchors);
        rebindAll(def.offsetFrom);
        dr.method = worst;
        DimensionResult res;
        if (!broken.empty()) {
            res.state = DimensionState::Dangling;
            res.reason = broken;
        } else {
            auto ev = annotations::evaluateDimension(def, binding, cv.sheetView, style);
            if (!ev) return Error{ev.error().code, "sheet '" + sd.id + "', dimension '" + item.id + "': " + ev.error().message};
            res = std::move(ev).value();
            // Ссылки «следуют» за элементами: сохраняются новые имена и сигнатуры.
            item.def.anchors = def.anchors;
            item.def.offsetFrom = def.offsetFrom;
            // Точки контура сечения следуют за линиями сечения: подсказка — найденная точка.
            if (res.state == DimensionState::Ok) {
                for (auto* list : {&item.def.anchors, &item.def.offsetFrom})
                    for (Anchor& a : *list)
                        if (a.kind == annotations::AnchorKind::Section)
                            if (auto p = annotations::anchorPoint(a, binding, cv.sheetView.view)) a.at = p.value();
            }
        }
        dr.state = res.state;
        dr.reason = res.reason;
        if (res.state == DimensionState::Ok) {
            dr.newValue = res.value;
            dr.changed = item.lastValue && std::abs(*item.lastValue - res.value) > 1e-9;
            if (dr.changed) {
                report.stale.push_back(sd.id + "/" + item.id + ": " + annotations::formatNumber(*item.lastValue, 4) +
                                       " → " + annotations::formatNumber(res.value, 4));
            }
            item.lastValue = res.value;
        } else {
            report.dangling.push_back(sd.id + "/" + item.id + ": " + res.reason);
        }
        report.dimensions.push_back(dr);
        cs.dimensions[di] = std::move(res);
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const SheetDef& sd = e.sd;
    const annotations::AnnotationStyle& style = e.style;
    for (std::size_t di = 0; di < cs.dimensions.size(); ++di) {
        if (cs.dimensions[di].state != DimensionState::Ok) continue;
        if (auto st = annotations::renderDimension(d, cs.dimensions[di], style); !st)
            return Error{st.error().code, "sheet '" + cs.id + "', dimension '" + sd.dimensions[di].id + "': " + st.error().message};
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.dimensions) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.dimensions, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.dimensions, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind dimensionsKind;
const SheetItemKind dimensionsKind = {
    "dimensions", toJson, fromJson, validate,
    ResolveStage::Dimensions, 0, resolve,
    RenderSlot::Marks, 0, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
