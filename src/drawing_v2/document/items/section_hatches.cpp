// Manual hatching of the figure of a section (format v9; section, half section, cutaway and local sections - docs/drawing/SECTIONS_LEVEL2.md; GOST 2.306): the angle, the pitch, the
// shift of the lines and the material of the whole view, of the region that a seed point lies in or of the regions of one part;
// a region may also be left without hatching. The element has no drawing slot: the resolve step writes the overrides into the
// computed view (ComputedView::hatchOverrides) and the view draws its own hatching with them.

#include "item_kind.hpp"

#include <bendcore/drawing_v2/sheet_items.hpp>

#include <cmath>

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

const char* targetName(SectionHatchTarget t) {
    switch (t) {
        case SectionHatchTarget::View: return "view";
        case SectionHatchTarget::Seed: return "seed";
        case SectionHatchTarget::Part: return "part";
    }
    return "view";
}

void toJson(const SheetDef& s, json& js) {
    if (s.sectionHatches.empty()) return;
    json items = json::array();
    for (const SectionHatchItem& h : s.sectionHatches) {
        json jh = {{"id", h.id}, {"view", h.view}, {"target", targetName(h.target)}};
        if (h.target == SectionHatchTarget::Seed && h.seed)
            jh["seed"] = {{"anchor", anchorsJson({h.seed->anchor})}, {"dx", h.seed->offset.x}, {"dy", h.seed->offset.y}};
        if (h.target == SectionHatchTarget::Part) jh["part"] = h.part;
        if (h.angleDeg) jh["angleDeg"] = *h.angleDeg;
        if (h.spacing) jh["spacing"] = *h.spacing;
        if (h.shift) jh["shift"] = *h.shift;
        if (h.material) jh["material"] = toString(*h.material);
        if (!h.hatched) jh["hatched"] = false;
        if (!h.layer.empty()) jh["layer"] = h.layer;
        items.push_back(std::move(jh));
    }
    js["sectionHatches"] = std::move(items);
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (!js.contains("sectionHatches")) return;
    if (version < kFmtSectionsStage) fail("section hatching needs format version " + std::to_string(kFmtSectionsStage));
    if (!js.at("sectionHatches").is_array()) fail("sectionHatches must be an array");
    for (const json& jh : js.at("sectionHatches")) {
        SectionHatchItem h;
        h.id = str(jh, "id");
        h.view = str(jh, "view");
        const std::string target = str(jh, "target", "view");
        if (target == "view") h.target = SectionHatchTarget::View;
        else if (target == "seed") h.target = SectionHatchTarget::Seed;
        else if (target == "part") h.target = SectionHatchTarget::Part;
        else fail("unknown section hatching target '" + target + "' (view, seed, part)");
        if (jh.contains("seed") && !jh.at("seed").is_null()) {
            const json& sd = jh.at("seed");
            auto as = anchorsFrom(field(sd, "anchor"), version);
            if (as.size() != 1) fail("the seed of section hatching has exactly one anchor");
            h.seed = AreaHatchSeed{as[0], {num(sd, "dx", 0), num(sd, "dy", 0)}};
        }
        h.part = int(num(jh, "part", 0));
        if (jh.contains("angleDeg") && !jh.at("angleDeg").is_null()) h.angleDeg = num(jh, "angleDeg", 0);
        if (jh.contains("spacing") && !jh.at("spacing").is_null()) h.spacing = num(jh, "spacing", 0);
        if (jh.contains("shift") && !jh.at("shift").is_null()) h.shift = num(jh, "shift", 0);
        if (jh.contains("material") && !jh.at("material").is_null()) {
            const auto m = jh.at("material").is_string() ? hatchMaterialFromString(jh.at("material").get<std::string>()) : std::nullopt;
            if (!m) fail("unknown hatch material (metal, nonmetal, wood, glass, concrete, liquid, stone, ceramic, soil)");
            h.material = *m;
        }
        h.hatched = jh.contains("hatched") ? jh.at("hatched").is_boolean() && jh.at("hatched").get<bool>() : true;
        h.layer = str(jh, "layer");
        s.sectionHatches.push_back(std::move(h));
    }
}

bool layerNameOk(const std::string& n) {
    if (n.size() > 31) return false;
    for (char ch : n)
        if (!(std::isalnum(static_cast<unsigned char>(ch)) && static_cast<unsigned char>(ch) < 128) && ch != '_' && ch != '-') return false;
    return true;
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    for (const SectionHatchItem& h : s.sectionHatches) {
        const std::string tag = "drawing: section hatching '" + h.id + "'";
        if (h.id.empty() || !env.annotationIds.insert(h.id).second)
            return invalid("drawing: empty or duplicate annotation id '" + h.id + "'");
        auto it = env.views.find(h.view);
        if (it == env.views.end()) return invalid(tag + " refers to unknown view '" + h.view + "'");
        if (!hasSectionFigure(*it->second)) return invalid(tag + ": the view '" + h.view + "' is not a section");
        if (h.target == SectionHatchTarget::Seed) {
            if (!h.seed) return invalid(tag + " needs a seed point");
            if (!std::isfinite(h.seed->offset.x) || !std::isfinite(h.seed->offset.y)) return invalid(tag + ": the seed offset is not finite");
        } else if (h.seed) {
            return invalid(tag + ": only a hatching of a seed point has a seed");
        }
        if (h.target == SectionHatchTarget::Part && h.part < 0) return invalid(tag + ": the part number is negative");
        if (h.angleDeg && !std::isfinite(*h.angleDeg)) return invalid(tag + ": the angle is not finite");
        if (h.shift && !std::isfinite(*h.shift)) return invalid(tag + ": the shift is not finite");
        if (h.spacing && !(*h.spacing >= 1.0 && *h.spacing <= 10.0)) return invalid(tag + ": the pitch must be 1...10 mm");
        if (!layerNameOk(h.layer))
            return invalid(tag + ": the layer name must be ASCII letters, digits, '_' or '-' (31 characters at most)");
    }
    return okStatus();
}

bool insideRegion(const std::vector<std::vector<Point2>>& loops, Point2 p) {
    bool in = false;
    for (const auto& l : loops)
        for (std::size_t i = 0, j = l.size() - 1; i < l.size(); j = i++) {
            const Point2& a = l[i];
            const Point2& b = l[j];
            if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
        }
    return in;
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    for (SectionHatchItem& item : c.sd.sectionHatches) {
        const std::string tag = c.sd.id + "/" + item.id;
        ComputedView& cv = c.cs.views[c.indexOf.at(item.view)];
        auto dangling = [&](const std::string& why) {
            u.report.dangling.push_back(tag + ": " + why);
            c.cs.sectionHatches.emplace_back(std::nullopt);
        };
        if (!cv.section) {
            dangling("the view has no figure of a section");
            continue;
        }
        const views::SectionView& sec = *cv.section;
        std::vector<std::size_t> regions;
        if (item.target == SectionHatchTarget::View) {
            for (std::size_t ri = 0; ri < sec.regions.size(); ++ri) regions.push_back(ri);
        } else if (item.target == SectionHatchTarget::Part) {
            for (std::size_t ri = 0; ri < sec.regions.size(); ++ri) {
                const int owner = ri < sec.regionOwner.size() ? sec.regionOwner[ri] : 0;
                if (owner == item.part) regions.push_back(ri);
            }
            if (regions.empty()) {
                dangling("the section has no figure of the part " + std::to_string(item.part));
                continue;
            }
        } else {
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
            for (std::size_t ri = 0; ri < sec.regions.size(); ++ri)
                if (insideRegion(sec.regions[ri], seed)) {
                    regions.push_back(ri);
                    break;
                }
            if (regions.empty()) {
                dangling("the seed point is not inside a figure of the section");
                continue;
            }
        }
        if (cv.hatchOverrides.size() < sec.regions.size()) cv.hatchOverrides.resize(sec.regions.size());
        for (std::size_t ri : regions) {
            views::RegionHatchOverride& o = cv.hatchOverrides[ri];
            if (item.angleDeg) o.angleDeg = item.angleDeg;
            if (item.spacing) o.spacing = item.spacing;
            if (item.shift) o.shift = item.shift;
            if (item.material) o.material = item.material;
            if (!item.layer.empty()) o.layer = item.layer;
            o.hatched = item.hatched;
        }
        c.cs.sectionHatches.emplace_back(ComputedSheet::SectionHatchResult{std::move(regions)});
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.sectionHatches) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.sectionHatches, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.sectionHatches, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind sectionHatchKind;
const SheetItemKind sectionHatchKind = {
    "sectionHatches", toJson, fromJson, validate,
    ResolveStage::Marks, 5, resolve,
    RenderSlot::None, 0, nullptr,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items

namespace bendcore::drawing_v2::document {

bool hasSectionFigure(const ViewDef& view) {
    return view.kind == ViewKind::Section || view.halfSection || view.cutaway || !view.localSections.empty();
}

std::size_t eraseSectionHatchesWithoutFigure(SheetDef& sheet) {
    return std::erase_if(sheet.sectionHatches, [&](const SectionHatchItem& h) {
        for (const ViewDef& v : sheet.views)
            if (v.id == h.view) return !hasSectionFigure(v);
        return false;
    });
}

}  // namespace bendcore::drawing_v2::document
