// Sheet items of a drawing file: dimensions, signs, positions, tables, notes, underlays.

#include "items/item_kind.hpp"
#include "serialization_common.hpp"

namespace bendcore::drawing_v2::document {
using namespace ser;

namespace ser {

void itemsToJson(const SheetDef& s, json& js) {
    items::writeItems(s, js);
    js["roughnessRemainder"] = s.roughnessRemainder ? roughJson(*s.roughnessRemainder) : json(nullptr);
    js["technicalRequirements"] = s.technicalRequirements;
    js["partsList"] = s.partsList;
}

void itemsFromJson(const json& js, SheetDef& s, int version) {
    items::readItems(js, s, version);
    if (js.contains("roughnessRemainder") && !js.at("roughnessRemainder").is_null())
        s.roughnessRemainder = roughFrom(js.at("roughnessRemainder"));
    if (js.contains("technicalRequirements"))
        s.technicalRequirements = js.at("technicalRequirements").get<std::vector<std::string>>();
    s.partsList = flag(js, "partsList", false);
}

}  // namespace ser

}  // namespace bendcore::drawing_v2::document
