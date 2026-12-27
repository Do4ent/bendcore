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
    // W2-5: the operations that need no dimension on the sheet (the completeness report); written only when set.
    if (!s.completenessIgnored.empty()) js["completeness"] = {{"ignored", s.completenessIgnored}};
    if (s.generalTolerances) {
        const annotations::GeneralTolerances& g = *s.generalTolerances;
        json jg = {{"linear", std::string(1, annotations::classLetter(g.linear))}};
        if (g.withGeometric) jg["geometric"] = std::string(1, annotations::classLetter(g.geometric));
        if (g.includeIt14Line) jg["it14"] = true;
        js["generalTolerances"] = std::move(jg);
    }
}

void itemsFromJson(const json& js, SheetDef& s, int version) {
    items::readItems(js, s, version);
    if (js.contains("roughnessRemainder") && !js.at("roughnessRemainder").is_null())
        s.roughnessRemainder = roughFrom(js.at("roughnessRemainder"));
    if (js.contains("technicalRequirements"))
        s.technicalRequirements = js.at("technicalRequirements").get<std::vector<std::string>>();
    s.partsList = flag(js, "partsList", false);
    if (js.contains("completeness") && !js.at("completeness").is_null()) {
        if (version < DrawingDocument::kFmtModelItems)
            fail("completeness needs format version " + std::to_string(DrawingDocument::kFmtModelItems));
        const json& jc = js.at("completeness");
        if (jc.contains("ignored")) s.completenessIgnored = jc.at("ignored").get<std::vector<std::string>>();
    }
    if (js.contains("generalTolerances") && !js.at("generalTolerances").is_null()) {
        if (version < 5) fail("general tolerances need format version 5");
        const json& jg = js.at("generalTolerances");
        annotations::GeneralTolerances g;
        const std::string lin = str(jg, "linear");
        if (lin == "f") g.linear = annotations::LinearToleranceClass::F;
        else if (lin == "m") g.linear = annotations::LinearToleranceClass::M;
        else if (lin == "c") g.linear = annotations::LinearToleranceClass::C;
        else if (lin == "v") g.linear = annotations::LinearToleranceClass::V;
        else fail("unknown general tolerance class '" + lin + "' (f, m, c, v)");
        if (jg.contains("geometric")) {
            const std::string geo = str(jg, "geometric");
            g.withGeometric = true;
            if (geo == "H") g.geometric = annotations::GeometricToleranceClass::H;
            else if (geo == "K") g.geometric = annotations::GeometricToleranceClass::K;
            else if (geo == "L") g.geometric = annotations::GeometricToleranceClass::L;
            else fail("unknown geometric tolerance class '" + geo + "' (H, K, L)");
        }
        g.includeIt14Line = flag(jg, "it14", false);
        s.generalTolerances = g;
    }
}

}  // namespace ser

}  // namespace bendcore::drawing_v2::document
