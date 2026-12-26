// Drawing WebAssembly module: json helpers (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

std::string strOr(const json& j, const char* name, const std::string& def) {
    if (!j.is_object() || !j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_string()) throw InputError(std::string(name) + " must be a string");
    return j.at(name).get<std::string>();
}

double numOr(const json& j, const char* name, double def) {
    if (!j.is_object() || !j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_number()) throw InputError(std::string(name) + " must be a number");
    const double v = j.at(name).get<double>();
    if (!std::isfinite(v)) throw InputError(std::string(name) + " must be finite");
    return v;
}

bool boolOr(const json& j, const char* name, bool def) {
    if (!j.is_object() || !j.contains(name) || j.at(name).is_null()) return def;
    if (!j.at(name).is_boolean()) throw InputError(std::string(name) + " must be a boolean");
    return j.at(name).get<bool>();
}

const json& need(const json& j, const char* name) {
    if (!j.is_object() || !j.contains(name) || j.at(name).is_null()) throw InputError(std::string("missing field '") + name + "'");
    return j.at(name);
}

vw::Vec3 vec3From(const json& j, const char* what) {
    if (!j.is_array() || j.size() != 3) throw InputError(std::string(what) + " must be [x, y, z]");
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}

dv::Point2 point2From(const json& j, const char* what) {
    if (j.is_array() && j.size() == 2) return {j[0].get<double>(), j[1].get<double>()};
    if (j.is_object()) return {numOr(j, "x", 0.0), numOr(j, "y", 0.0)};
    throw InputError(std::string(what) + " must be [x, y] or {x, y}");
}

json vec3Json(const vw::Vec3& v) { return json::array({v.x, v.y, v.z}); }

json pointJson(dv::Point2 p) { return json::array({p.x, p.y}); }

std::optional<vw::ScaleRatio> scaleFrom(const json& j) {
    if (j.is_null()) return std::nullopt;
    if (!j.is_array() || j.size() != 2 || !j[0].is_number_integer() || !j[1].is_number_integer())
        throw InputError("scale must be [num, den] or null");
    const vw::ScaleRatio s{j[0].get<int>(), j[1].get<int>()};
    for (const vw::ScaleRatio& g : vw::gostScales())
        if (g.num == s.num && g.den == s.den) return s;
    throw InputError("scale " + std::to_string(s.num) + ":" + std::to_string(s.den) + " is not in the GOST 2.302 series");
}

json scaleJson(const std::optional<vw::ScaleRatio>& s) {
    if (!s) return nullptr;
    return {{"ratio", json::array({s->num, s->den})}, {"label", s->label()}};
}

dd::SheetFormat formatFrom(const json& j, const dd::SheetFormat& base) {
    dd::SheetFormat f = base;
    if (j.contains("format")) f.base = enumFrom(j.at("format"), kFormats, "sheet format");
    if (j.contains("multiplier")) f.multiplier = j.at("multiplier").get<int>();
    if (j.contains("orientation")) f.orientation = enumFrom(j.at("orientation"), kOrient, "orientation");
    take(dv::gostSheet(f.base, f.multiplier, f.orientation));  // checks the combination
    return f;
}

json titleJson(const dd::TitleFields& t) {
    auto row = [](const dv::SignatureRow& r) { return json{{"surname", r.surname}, {"date", r.date}}; };
    return {{"designation", t.designation}, {"name", t.name},         {"material", t.material},
            {"mass", t.mass},               {"litera", t.litera},     {"organization", t.organization},
            {"developer", row(t.developer)}, {"checker", row(t.checker)}, {"techControl", row(t.techControl)},
            {"normControl", row(t.normControl)}, {"approver", row(t.approver)},
            // ISO 7200 fields (the shared ones are the ESKD fields above).
            {"documentType", t.documentType}, {"documentStatus", t.documentStatus}, {"revision", t.revision},
            {"issueDate", t.issueDate}, {"language", t.language}, {"department", t.department}};
}

// Only the fields present in j are changed.
void titleApply(dd::TitleFields& t, const json& j) {
    if (!j.is_object()) throw InputError("title fields must be an object");
    for (auto [name, field] : std::initializer_list<std::pair<const char*, std::string*>>{
             {"designation", &t.designation}, {"name", &t.name}, {"material", &t.material},
             {"mass", &t.mass}, {"litera", &t.litera}, {"organization", &t.organization},
             {"documentType", &t.documentType}, {"documentStatus", &t.documentStatus}, {"revision", &t.revision},
             {"issueDate", &t.issueDate}, {"language", &t.language}, {"department", &t.department}}) {
        if (j.contains(name)) *field = strOr(j, name);
    }
    for (auto [name, row] : std::initializer_list<std::pair<const char*, dv::SignatureRow*>>{
             {"developer", &t.developer}, {"checker", &t.checker}, {"techControl", &t.techControl},
             {"normControl", &t.normControl}, {"approver", &t.approver}}) {
        if (!j.contains(name)) continue;
        const json& r = j.at(name);
        if (r.contains("surname")) row->surname = strOr(r, "surname");
        if (r.contains("date")) row->date = strOr(r, "date");
    }
}

an::RoughnessSpec roughFrom(const json& j) {
    an::RoughnessSpec r;
    if (j.contains("method")) r.method = enumFrom(j.at("method"), kRoughMethods, "roughness method");
    r.parameter = strOr(j, "parameter", "Ra");
    r.value = strOr(j, "value");
    r.process = strOr(j, "process");
    r.heightFactor = numOr(j, "heightFactor", 2.5);
    return r;
}

json roughJson(const an::RoughnessSpec& r) {
    return {{"method", enumName(r.method, kRoughMethods)}, {"parameter", r.parameter}, {"value", r.value}, {"process", r.process}};
}

json propertiesJson(const dd::ModelProperties& p) {
    return {{"designation", p.designation}, {"name", p.name}, {"material", p.material},
            {"density", p.density ? json(*p.density) : json(nullptr)}, {"developer", p.developer},
            {"organization", p.organization}};
}

void propertiesApply(dd::ModelProperties& p, const json& j) {
    if (!j.is_object()) throw InputError("model properties must be an object");
    if (j.contains("designation")) p.designation = strOr(j, "designation");
    if (j.contains("name")) p.name = strOr(j, "name");
    if (j.contains("material")) p.material = strOr(j, "material");
    if (j.contains("developer")) p.developer = strOr(j, "developer");
    if (j.contains("organization")) p.organization = strOr(j, "organization");
    if (j.contains("density")) {
        if (j.at("density").is_null()) {
            p.density.reset();
        } else {
            const double d = numOr(j, "density", 0.0);
            if (d <= 0) throw InputError("density must be > 0 kg/m3");
            p.density = d;
        }
    }
}

}  // namespace dw
