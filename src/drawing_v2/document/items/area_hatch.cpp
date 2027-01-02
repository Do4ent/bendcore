// Hatching of a closed area of a view (format v8; GOST 2.306): the area of a seed point (the closed region of the visible edges
// of the view, rebuilt at every update) or a free contour; angle, pitch, the material mark (table 1) and the layer.

#include "item_kind.hpp"

#include <cmath>

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    if (s.areaHatches.empty()) return;
    json items = json::array();
    for (const AreaHatchItem& h : s.areaHatches) {
        json jh = {{"id", h.id}, {"view", h.view}, {"angleDeg", h.angleDeg}};
        if (h.seed) {
            jh["seed"] = {{"anchor", anchorsJson({h.seed->anchor})}, {"dx", h.seed->offset.x}, {"dy", h.seed->offset.y}};
        } else {
            json loop = json::array();
            for (const Point2& p : h.loop) loop.push_back(pt(p));
            jh["loop"] = std::move(loop);
        }
        jh["spacing"] = h.spacing ? json(*h.spacing) : json(nullptr);
        jh["material"] = h.material ? json(toString(*h.material)) : json(nullptr);
        if (h.shift) jh["shift"] = *h.shift;  // v9 (kFmtSectionsStage)
        if (!h.layer.empty()) jh["layer"] = h.layer;
        items.push_back(std::move(jh));
    }
    js["areaHatches"] = std::move(items);
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (!js.contains("areaHatches")) return;
    if (version < kFmtManualCenters) fail("area hatching needs format version " + std::to_string(kFmtManualCenters));
    for (const json& jh : js.at("areaHatches")) {
        AreaHatchItem h;
        h.id = str(jh, "id");
        h.view = str(jh, "view");
        h.angleDeg = num(jh, "angleDeg", 45.0);
        if (jh.contains("seed") && !jh.at("seed").is_null()) {
            const json& sd = jh.at("seed");
            auto as = anchorsFrom(field(sd, "anchor"), version);
            if (as.size() != 1) fail("the seed of area hatching has exactly one anchor");
            h.seed = AreaHatchSeed{as[0], {num(sd, "dx", 0), num(sd, "dy", 0)}};
        }
        if (jh.contains("loop")) {
            if (!jh.at("loop").is_array()) fail("the loop of area hatching must be an array of points");
            for (const json& p : jh.at("loop")) h.loop.push_back(ptFrom(p));
        }
        if (jh.contains("spacing") && !jh.at("spacing").is_null()) h.spacing = num(jh, "spacing", 0);
        if (jh.contains("material") && !jh.at("material").is_null()) {
            const auto m = jh.at("material").is_string() ? hatchMaterialFromString(jh.at("material").get<std::string>()) : std::nullopt;
            if (!m) fail("unknown hatch material (metal, nonmetal, wood, glass, concrete, liquid, stone, ceramic, soil)");
            if (isSectionsStageMaterial(*m) && version < kFmtSectionsStage)
                fail("this hatch material needs format version " + std::to_string(kFmtSectionsStage));
            h.material = *m;
        }
        if (jh.contains("shift") && !jh.at("shift").is_null()) {
            if (version < kFmtSectionsStage) fail("the shift of hatching needs format version " + std::to_string(kFmtSectionsStage));
            h.shift = num(jh, "shift", 0.0);
        }
        h.layer = str(jh, "layer");
        s.areaHatches.push_back(std::move(h));
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    for (const AreaHatchItem& h : s.areaHatches) {
        if (h.id.empty() || !env.annotationIds.insert(h.id).second)
            return invalid("drawing: empty or duplicate annotation id '" + h.id + "'");
        auto it = env.views.find(h.view);
        if (it == env.views.end()) return invalid("drawing: area hatching '" + h.id + "' refers to unknown view '" + h.view + "'");
        if (it->second->kind == ViewKind::Axonometric)
            return invalid("drawing: area hatching '" + h.id + "': the view '" + h.view + "' is an axonometric view");
        if (h.seed.has_value() == !h.loop.empty() || (!h.seed && h.loop.size() < 3))
            return invalid("drawing: area hatching '" + h.id + "' needs a seed point or a contour of at least three points");
        for (const Point2& p : h.loop)
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return invalid("drawing: area hatching '" + h.id + "': a point is not finite");
        if (h.seed && (!std::isfinite(h.seed->offset.x) || !std::isfinite(h.seed->offset.y)))
            return invalid("drawing: area hatching '" + h.id + "': the seed offset is not finite");
        if (!std::isfinite(h.angleDeg)) return invalid("drawing: area hatching '" + h.id + "': the angle is not finite");
        if (h.spacing && !(*h.spacing >= 1.0 && *h.spacing <= 10.0))
            return invalid("drawing: area hatching '" + h.id + "': the pitch must be 1...10 mm");
        if (h.shift && !std::isfinite(*h.shift)) return invalid("drawing: area hatching '" + h.id + "': the shift is not finite");
        if (!layerNameOk(h.layer)) return invalid("drawing: area hatching '" + h.id + "': the layer name must be ASCII letters, digits, '_' or '-' (31 characters at most)");
    }
    return okStatus();
}

constexpr double kSheetSagitta = 0.01;  // mm of the sheet: the arcs of a region are polylines within this distance

Status resolve(UpdateCtx& u, SheetCtx& c) {
    for (AreaHatchItem& item : c.sd.areaHatches) {
        const std::string tag = c.sd.id + "/" + item.id;
        const ComputedView& cv = c.cs.views[c.indexOf.at(item.view)];
        auto dangling = [&](const std::string& why) {
            u.report.dangling.push_back(tag + ": " + why);
            c.cs.areaHatches.emplace_back(std::nullopt);
        };
        ComputedSheet::AreaHatchResult result;
        if (item.seed) {
            annotations::ModelRef r = item.seed->anchor.ref;
            auto rb = annotations::rebindRef(r, u.binding);
            if (!rb.ok) {
                dangling("reference is broken: " + rb.detail);
                continue;
            }
            item.seed->anchor.ref = r;
            auto p = annotations::anchorPoint(item.seed->anchor, u.binding, cv.sheetView.view);
            if (!p) {
                dangling("the seed point is lost: " + p.error().message);
                continue;
            }
            const Point2 seed{p.value().x + item.seed->offset.x, p.value().y + item.seed->offset.y};
            auto region = regionAtPoint(cv.sheetView.view.edges, seed, kSheetSagitta / cv.sheetView.scale);
            if (!region) {
                dangling(region.error().message);
                continue;
            }
            result.loops = std::move(region).value().loops;
            result.areaMm2 = 0.0;
            for (const auto& loop : result.loops) {
                double a = 0;
                for (std::size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) a += loop[j].x * loop[i].y - loop[i].x * loop[j].y;
                result.areaMm2 += 0.5 * a;
            }
        } else {
            result.loops.push_back(item.loop);
            double a = 0;
            for (std::size_t i = 0, j = item.loop.size() - 1; i < item.loop.size(); j = i++)
                a += item.loop[j].x * item.loop[i].y - item.loop[i].x * item.loop[j].y;
            result.areaMm2 = 0.5 * a;
        }
        result.areaMm2 = std::abs(result.areaMm2);
        if (result.areaMm2 * cv.sheetView.scale * cv.sheetView.scale < 1.0) {
            dangling("the area is smaller than 1 mm2 on the sheet");
            continue;
        }
        result.spacingMm = item.spacing.value_or(gostHatchSpacing(result.areaMm2 * cv.sheetView.scale * cv.sheetView.scale));
        // GOST 2.306 hatches the figure of a section; a hatching of a plain view is allowed here but flagged.
        if (cv.kind != ViewKind::Section)
            u.report.warnings.push_back(tag + ": hatching outside a section: check it against GOST 2.306");
        c.cs.areaHatches.emplace_back(std::move(result));
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    for (std::size_t i = 0; i < e.cs.areaHatches.size(); ++i) {
        if (!e.cs.areaHatches[i]) continue;
        const AreaHatchItem& item = e.sd.areaHatches[i];
        const SheetView& placed = e.byId.at(item.view)->sheetView;
        SheetView sv = placed;  // the linear transform; breaks and crop cut the finished hatching
        sv.breaks.clear();
        sv.crop.clear();
        const std::size_t first = e.d.entities().size();
        std::vector<std::vector<Point2>> loops;
        for (const auto& loop : e.cs.areaHatches[i]->loops) {
            std::vector<Point2> sheet;
            for (const Point2& p : loop) sheet.push_back(sv.toSheet(p));
            loops.push_back(std::move(sheet));
        }
        if (auto st = renderRegionHatch(e.d, loops, item.material.value_or(HatchMaterial::Metal), item.angleDeg,
                                        e.cs.areaHatches[i]->spacingMm, item.layer.empty() ? "HATCH" : item.layer,
                                        item.shift.value_or(0.0));
            !st)
            return Error{st.error().code, "sheet '" + e.cs.id + "', area hatching '" + item.id + "': " + st.error().message};
        if (auto st = applyViewCuts(e.d, first, placed); !st)
            return Error{st.error().code, "sheet '" + e.cs.id + "', area hatching '" + item.id + "': " + st.error().message};
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.areaHatches) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.areaHatches, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.areaHatches, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind areaHatchKind;
const SheetItemKind areaHatchKind = {
    "areaHatches", toJson, fromJson, validate,
    ResolveStage::Marks, 4, resolve,
    RenderSlot::Marks, 5, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
