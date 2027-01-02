// Drawing WebAssembly module: manual hatching of the figure of a section (format v9; docs/ui/DRAWING_UI.md, "Section hatching").

#include "drawing_internal.hpp"

namespace dw {

namespace {

const char* kMaterials = "unknown hatch material (metal, nonmetal, wood, glass, concrete, liquid, stone, ceramic, soil)";

dd::SectionHatchTarget targetOf(const json& j) {
    const std::string t = strOr(j, "target", "view");
    if (t == "view") return dd::SectionHatchTarget::View;
    if (t == "seed") return dd::SectionHatchTarget::Seed;
    if (t == "part") return dd::SectionHatchTarget::Part;
    throw InputError("unknown section hatching target '" + t + "' (view, seed, part)");
}

// Reads the optional numbers, the material and the flags of the item from the arguments; null resets a value.
void applyFields(dd::SectionHatchItem& item, const json& j) {
    auto optNumber = [&](const char* key, std::optional<double>& out) {
        if (!j.contains(key)) return;
        if (j.at(key).is_null()) out.reset();
        else out = numOr(j, key, 0.0);
    };
    optNumber("angle", item.angleDeg);
    optNumber("spacing", item.spacing);
    optNumber("shift", item.shift);
    if (j.contains("material")) {
        if (j.at("material").is_null()) {
            item.material.reset();
        } else {
            const auto mat = vw::hatchMaterialFromString(strOr(j, "material"));
            if (!mat) throw InputError(kMaterials);
            item.material = *mat;
        }
    }
    if (j.contains("hatched")) item.hatched = boolOr(j, "hatched", true);
    applyLayer(item.layer, j);
}

}  // namespace

// Manual hatching of a section: {id?, target?: view | seed | part, at?: [x, y] (seed: a sheet point inside a figure), part?: number,
// angle?, spacing? (1...10 mm), shift? (mm), material?, hatched?: bool, layer?}. Returns { id }.
std::string addSectionHatch(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "section hatching");
        return transaction(s, "addSectionHatch", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            const dd::ComputedView& cv = computedViewOf(computedSheetOf(s, sheetId), viewId);
            if (!cv.section) throw InputError("view '" + viewId + "' is not a section");
            dd::SectionHatchItem item;
            item.id = strOr(j, "id");
            if (item.id.empty()) item.id = freshId(s.doc, "SH");
            item.view = viewId;
            item.target = j.contains("target") ? targetOf(j) : (j.contains("at") ? dd::SectionHatchTarget::Seed
                                                                              : j.contains("part") ? dd::SectionHatchTarget::Part
                                                                                                   : dd::SectionHatchTarget::View);
            applyFields(item, j);
            if (item.target == dd::SectionHatchTarget::Part) {
                item.part = int(std::lround(numOr(j, "part", 0.0)));
                bool found = false;
                for (std::size_t ri = 0; ri < cv.section->regions.size(); ++ri)
                    found = found || (ri < cv.section->regionOwner.size() ? cv.section->regionOwner[ri] : 0) == item.part;
                if (!found) throw InputError("the section has no figure of the part " + std::to_string(item.part));
            } else if (item.target == dd::SectionHatchTarget::Seed) {
                const dv::Point2 seed = viewPointOf(cv, point2From(need(j, "at"), "at"));
                bool inside = false;
                for (const auto& region : cv.section->regions) {
                    bool in = false;
                    for (const auto& l : region)
                        for (std::size_t i = 0, k = l.size() - 1; i < l.size(); k = i++)
                            if ((l[i].y > seed.y) != (l[k].y > seed.y) &&
                                seed.x < (l[k].x - l[i].x) * (seed.y - l[i].y) / (l[k].y - l[i].y) + l[i].x)
                                in = !in;
                    inside = inside || in;
                }
                if (!inside) throw InputError("the point is not inside a figure of the section");
                // The anchor of the seed: the model point of the view edge nearest to it that has a model element.
                std::vector<std::pair<double, const vw::ViewEdge*>> order;
                for (const vw::ViewEdge& e : cv.sheetView.view.edges) {
                    if (e.visibility != vw::Visibility::Visible || (!e.edgeIndex && !e.faceIndex)) continue;
                    const dv::Point2 q = representativePoint(e);
                    order.emplace_back(std::hypot(q.x - seed.x, q.y - seed.y), &e);
                }
                std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                std::optional<std::pair<an::Anchor, dv::Point2>> anchored;
                for (std::size_t i = 0; i < order.size() && i < 40 && !anchored; ++i) {
                    try {
                        anchored = featurePoint(s, *order[i].second);
                    } catch (const InputError&) {
                    }
                }
                if (!anchored) throw InputError("the view has no model edge to hold the seed");
                item.seed = dd::AreaHatchSeed{anchored->first, {seed.x - anchored->second.x, seed.y - anchored->second.y}};
            }
            const std::string id = item.id;
            sd.sectionHatches.push_back(std::move(item));
            return {{"id", id}};
        });
    });
}

// Changes the manual hatching: {angle, spacing, shift, material, hatched, layer}; null resets a value to the automatic one.
std::string setSectionHatch(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "section hatching");
        return transaction(s, "setSectionHatch", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (dd::SectionHatchItem& h : sd.sectionHatches) {
                if (h.id != id) continue;
                applyFields(h, j);
                return nullptr;
            }
            throw InputError("unknown section hatching '" + id + "'");
        });
    });
}

// Side faces of thin walls of a section view that are left unhatched in a longitudinal section (ViewDef::ribFaces): {faces: [model
// face index, ...]}; an empty list clears them. Each face becomes a persistent reference (name and signature).
std::string setRibFaces(std::uint32_t handle, std::string sheetId, std::string viewId, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "rib faces");
        return transaction(s, "setRibFaces", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            dd::ViewDef& vd = viewDefOf(sd, viewId);
            if (vd.kind != dd::ViewKind::Section) throw InputError("ribs left unhatched belong to a section view");
            std::vector<m::TopoReference> refs;
            if (j.contains("faces")) {
                if (!j.at("faces").is_array()) throw InputError("faces must be an array of face indices");
                for (const json& f : j.at("faces")) {
                    if (!f.is_number_integer() || f.get<long long>() < 0) throw InputError("a face index is a non-negative integer");
                    refs.push_back(take(dd::elementReference(*s.shown, m::ElementKind::Face, std::uint32_t(f.get<long long>()))));
                }
            }
            vd.ribFaces = std::move(refs);
            return {{"count", vd.ribFaces.size()}};
        });
    });
}

void register_section_hatches() {
    emscripten::function("setRibFaces", &setRibFaces);
    emscripten::function("addSectionHatch", &addSectionHatch);
    emscripten::function("setSectionHatch", &setSectionHatch);
}

}  // namespace dw
