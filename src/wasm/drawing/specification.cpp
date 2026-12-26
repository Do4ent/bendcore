// Drawing WebAssembly module: specification (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

std::string specification(std::uint32_t handle) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!s.spec || !s.spec->specification())
            raise({k::ErrorCode::Unsupported, "a specification (GOST 2.106) is made for an assembly, the drawing model is a part"});
        const an::Specification& sp = *s.spec->specification();
        json sections = json::array();
        for (const an::SpecSectionData& sec : sp.sections) {
            json items = json::array();
            for (const an::SpecItem& it : sec.items)
                items.push_back({{"format", it.format}, {"zone", it.zone}, {"position", it.position},
                                 {"designation", it.designation}, {"name", it.name},
                                 {"quantity", it.quantity ? json(*it.quantity) : json(nullptr)}, {"note", it.note},
                                 {"amount", it.amount ? json(*it.amount) : json(nullptr)},
                                 {"mass", it.mass ? json(*it.mass) : json(nullptr)}});
            sections.push_back({{"section", enumName(sec.section, kSpecSections)}, {"title", an::sectionTitle(sec.section)}, {"items", items}});
        }
        json out = {{"designation", sp.designation}, {"name", sp.name}, {"sections", sections}, {"group", nullptr}};
        if (const an::GroupSpecification* g = s.spec->groupSpecification()) {
            // Group specification (GOST 2.113): quantities per configuration.
            json gs = json::array();
            for (const an::GroupSpecSection& sec : g->sections) {
                json items = json::array();
                for (const an::GroupSpecItem& it : sec.items)
                    items.push_back({{"format", it.item.format}, {"position", it.item.position},
                                     {"designation", it.item.designation}, {"name", it.item.name},
                                     {"quantities", it.quantities}, {"amounts", it.amounts}, {"constant", it.constant()}, {"note", it.item.note}});
                gs.push_back({{"section", enumName(sec.section, kSpecSections)}, {"title", an::sectionTitle(sec.section)}, {"items", items}});
            }
            out["group"] = {{"designation", g->designation}, {"name", g->name}, {"layout", an::toString(g->layout)},
                            {"configurations", g->configurations}, {"columnHeaders", g->columnHeaders}, {"sections", gs}};
        }
        return out;
    });
}

void register_specification() {
    emscripten::function("specification", &specification);
}

}  // namespace dw
