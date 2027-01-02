#include <bendcore/kernel/material.hpp>

#include <bendcore/kernel/json_schema.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <set>
#include <utility>

namespace bendcore::embedded {
const std::vector<std::pair<std::string_view, std::string_view>>& materialSets();
std::string_view materialSetsSchema();
}  // namespace bendcore::embedded

namespace bendcore::kernel {

namespace {

using nlohmann::json;

constexpr const char* kFormat = "bendcore-materials";
constexpr int kVersion = 2;
constexpr const char* kSetFormat = "bendcore-material-set";

std::string hexColor(Rgb c) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "#%02X%02X%02X", c.r, c.g, c.b);
    return buf;
}

std::optional<Rgb> parseHexColor(const std::string& text) {
    if (text.size() != 7 || text[0] != '#') return std::nullopt;
    auto nibble = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    int v[6];
    for (int i = 0; i < 6; ++i) {
        v[i] = nibble(text[1 + i]);
        if (v[i] < 0) return std::nullopt;
    }
    return Rgb{static_cast<std::uint8_t>(v[0] * 16 + v[1]), static_cast<std::uint8_t>(v[2] * 16 + v[3]),
               static_cast<std::uint8_t>(v[4] * 16 + v[5])};
}

json toJsonValue(const Material& m) {
    json j;
    j["id"] = m.id;
    j["name"] = m.name;
    j["category"] = toString(m.category);
    j["density_kg_m3"] = m.density;
    if (m.youngModulus) j["young_modulus_mpa"] = *m.youngModulus;
    if (m.poissonRatio) j["poisson_ratio"] = *m.poissonRatio;
    if (m.yieldStrength) j["yield_strength_mpa"] = *m.yieldStrength;
    if (m.thermalConductivity) j["thermal_conductivity_w_mk"] = *m.thermalConductivity;
    j["color"] = hexColor(m.color);
    j["source"] = m.source;
    j["verified"] = m.verified;
    if (!m.designation.empty()) j["designation"] = m.designation;
    if (!m.standard.empty()) j["standard"] = m.standard;
    if (!m.edition.empty()) j["edition"] = m.edition;
    j["version"] = m.version;
    if (!m.verifiedBy.empty()) j["verifiedBy"] = m.verifiedBy;
    if (!m.verifiedAt.empty()) j["verifiedAt"] = m.verifiedAt;
    if (!m.clause.empty()) j["clause"] = m.clause;
    return j;
}

Result<Material> fromJsonValue(const json& j) {
    if (!j.is_object()) return Result<Material>::failure(ErrorCode::ParseError, "material is not a JSON object");
    Material m;
    auto needString = [&](const char* key, std::string& out) -> std::optional<Error> {
        auto it = j.find(key);
        if (it == j.end() || !it->is_string())
            return Error{ErrorCode::ParseError, std::string("material: '") + key + "' must be a string"};
        out = it->get<std::string>();
        return std::nullopt;
    };
    auto optNumber = [&](const char* key, std::optional<double>& out) -> std::optional<Error> {
        auto it = j.find(key);
        if (it == j.end() || it->is_null()) return std::nullopt;
        if (!it->is_number())
            return Error{ErrorCode::ParseError, std::string("material: '") + key + "' must be a number"};
        out = it->get<double>();
        return std::nullopt;
    };
    if (auto e = needString("id", m.id)) return *e;
    if (auto e = needString("name", m.name)) return *e;
    std::string category;
    if (auto e = needString("category", category)) return *e;
    auto parsedCategory = materialCategoryFromString(category);
    if (!parsedCategory)
        return Result<Material>::failure(ErrorCode::ParseError, "material: unknown category '" + category + "'");
    m.category = *parsedCategory;
    std::optional<double> density;
    if (auto e = optNumber("density_kg_m3", density)) return *e;
    if (!density) return Result<Material>::failure(ErrorCode::ParseError, "material: 'density_kg_m3' is required");
    m.density = *density;
    if (auto e = optNumber("young_modulus_mpa", m.youngModulus)) return *e;
    if (auto e = optNumber("poisson_ratio", m.poissonRatio)) return *e;
    if (auto e = optNumber("yield_strength_mpa", m.yieldStrength)) return *e;
    if (auto e = optNumber("thermal_conductivity_w_mk", m.thermalConductivity)) return *e;
    if (auto it = j.find("color"); it != j.end()) {
        if (!it->is_string()) return Result<Material>::failure(ErrorCode::ParseError, "material: 'color' must be \"#RRGGBB\"");
        auto color = parseHexColor(it->get<std::string>());
        if (!color) return Result<Material>::failure(ErrorCode::ParseError, "material: 'color' must be \"#RRGGBB\"");
        m.color = *color;
    }
    if (auto it = j.find("source"); it != j.end() && it->is_string()) m.source = it->get<std::string>();
    if (auto it = j.find("verified"); it != j.end()) {
        if (!it->is_boolean()) return Result<Material>::failure(ErrorCode::ParseError, "material: 'verified' must be a boolean");
        m.verified = it->get<bool>();
    }
    for (auto [key, field] : {std::pair{"designation", &m.designation}, {"standard", &m.standard}, {"edition", &m.edition},
                              {"verifiedBy", &m.verifiedBy}, {"verifiedAt", &m.verifiedAt}, {"clause", &m.clause}}) {
        const auto it = j.find(key);
        if (it == j.end() || it->is_null()) continue;
        if (!it->is_string()) return Result<Material>::failure(ErrorCode::ParseError, std::string("material: '") + key + "' must be a string");
        *field = it->get<std::string>();
    }
    if (const auto it = j.find("version"); it != j.end()) {
        if (!it->is_number_integer()) return Result<Material>::failure(ErrorCode::ParseError, "material: 'version' must be an integer");
        m.version = it->get<int>();
    }
    m.builtIn = false;
    return validateMaterial(std::move(m));
}

}  // namespace

const char* toString(MaterialCategory category) noexcept {
    switch (category) {
        case MaterialCategory::Steel: return "steel";
        case MaterialCategory::StainlessSteel: return "stainless_steel";
        case MaterialCategory::Aluminum: return "aluminum";
        case MaterialCategory::Titanium: return "titanium";
        case MaterialCategory::Plastic: return "plastic";
        case MaterialCategory::Other: return "other";
    }
    return "other";
}

std::optional<MaterialCategory> materialCategoryFromString(std::string_view text) noexcept {
    for (MaterialCategory c : {MaterialCategory::Steel, MaterialCategory::StainlessSteel, MaterialCategory::Aluminum,
                               MaterialCategory::Titanium, MaterialCategory::Plastic, MaterialCategory::Other}) {
        if (text == toString(c)) return c;
    }
    return std::nullopt;
}

Result<Material> validateMaterial(Material m) {
    auto bad = [&](const std::string& what) {
        return Result<Material>::failure(ErrorCode::InvalidInput, "material '" + m.id + "': " + what);
    };
    if (m.id.empty()) return bad("id is empty");
    if (m.name.empty()) return bad("name is empty");
    if (!std::isfinite(m.density) || m.density <= 0.0 || m.density > 30000.0)
        return bad("density must be in (0, 30000] kg/m^3");
    if (m.youngModulus && (!std::isfinite(*m.youngModulus) || *m.youngModulus <= 0.0))
        return bad("Young's modulus must be positive");
    if (m.poissonRatio && (!std::isfinite(*m.poissonRatio) || *m.poissonRatio <= 0.0 || *m.poissonRatio >= 0.5))
        return bad("Poisson's ratio must be in (0, 0.5)");
    if (m.yieldStrength && (!std::isfinite(*m.yieldStrength) || *m.yieldStrength <= 0.0))
        return bad("yield strength must be positive");
    if (m.thermalConductivity && (!std::isfinite(*m.thermalConductivity) || *m.thermalConductivity <= 0.0))
        return bad("thermal conductivity must be positive");
    if (!m.edition.empty() && (m.edition.size() != 4 || m.edition.find_first_not_of("0123456789") != std::string::npos))
        return bad("edition must be a year");
    if (m.version < 1) return bad("version must be 1 or more");
    return m;
}

namespace {

// Entries of a "bendcore-material-set" or "bendcore-materials" document.
Result<std::vector<Material>> parseMaterials(std::string_view text) {
    using R = Result<std::vector<Material>>;
    const json doc = json::parse(text.begin(), text.end(), nullptr, false);
    if (doc.is_discarded()) return R::failure(ErrorCode::ParseError, "materials: invalid JSON");
    const std::string format = doc.is_object() && doc.contains("format") && doc["format"].is_string()
                                   ? doc["format"].get<std::string>()
                                   : std::string();
    if (format == kSetFormat) {
        const auto violations = jsonSchemaViolations(text, embedded::materialSetsSchema());
        if (!violations.empty()) return R::failure(ErrorCode::ParseError, "materials: " + violations.front());
    } else if (format != kFormat) {
        return R::failure(ErrorCode::ParseError, "materials: 'format' is not \"bendcore-materials\"");
    } else {
        if (!doc.contains("version") || !doc["version"].is_number_integer() || doc["version"].get<int>() < 1 ||
            doc["version"].get<int>() > kVersion)
            return R::failure(ErrorCode::Unsupported, "materials: only versions 1 and 2 are supported");
        if (!doc.contains("materials") || !doc["materials"].is_array())
            return R::failure(ErrorCode::ParseError, "materials: 'materials' must be an array");
    }
    std::vector<Material> parsed;
    std::set<std::string> ids;
    for (const json& entry : doc["materials"]) {
        auto m = fromJsonValue(entry);
        if (!m) return m.error();
        if (!ids.insert(m.value().id).second)
            return R::failure(ErrorCode::InvalidInput, "material id '" + m.value().id + "' already exists");
        parsed.push_back(std::move(m).value());
    }
    return parsed;
}

struct Catalogue {
    std::mutex mutex;
    std::vector<Material> levels[2];  // User, Project
    std::deque<std::vector<Material>> merged;  // the last entry is current; older ones stay referenced
    bool stale = true;
};

Catalogue& catalogue() {
    static Catalogue c;
    return c;
}

}  // namespace

const std::vector<Material>& builtInMaterials() {
    static const std::vector<Material> materials = [] {
        std::vector<Material> out;
        for (const auto& [name, text] : embedded::materialSets()) {
            auto set = parseMaterials(text);
            for (Material& m : set.value()) {
                m.builtIn = true;
                out.push_back(std::move(m));
            }
        }
        // The order of the categories (the files are sorted by name).
        std::stable_sort(out.begin(), out.end(), [](const Material& a, const Material& b) { return a.category < b.category; });
        return out;
    }();
    return materials;
}

Result<std::size_t> loadMaterialLevel(MaterialLevel level, std::string_view text) {
    auto parsed = parseMaterials(text);
    if (!parsed) return parsed.error();
    Catalogue& c = catalogue();
    const std::lock_guard<std::mutex> lock(c.mutex);
    const std::size_t count = parsed.value().size();
    c.levels[level == MaterialLevel::Project ? 1 : 0] = std::move(parsed).value();
    c.stale = true;
    return count;
}

void clearMaterialLevel(MaterialLevel level) {
    Catalogue& c = catalogue();
    const std::lock_guard<std::mutex> lock(c.mutex);
    auto& list = c.levels[level == MaterialLevel::Project ? 1 : 0];
    if (list.empty()) return;
    list.clear();
    c.stale = true;
}

const std::vector<Material>& materialCatalogue() {
    const std::vector<Material>& base = builtInMaterials();
    Catalogue& c = catalogue();
    const std::lock_guard<std::mutex> lock(c.mutex);
    if (c.stale) {
        std::vector<Material> out = base;
        for (const auto& level : c.levels)
            for (const Material& m : level) {
                const auto it = std::find_if(out.begin(), out.end(), [&](const Material& x) { return x.id == m.id; });
                if (it != out.end()) *it = m;
                else out.push_back(m);
            }
        c.merged.push_back(std::move(out));
        c.stale = false;
    }
    return c.merged.back();
}

const char* materialOrigin(std::string_view id) noexcept {
    Catalogue& c = catalogue();
    const std::lock_guard<std::mutex> lock(c.mutex);
    for (const Material& m : c.levels[1])
        if (m.id == id) return "project";
    for (const Material& m : c.levels[0])
        if (m.id == id) return "user";
    return "builtin";
}

std::string materialDesignation(const Material& m) {
    if (m.designation.empty()) return {};
    std::string out = m.designation;
    if (!m.standard.empty()) out += " " + m.standard + (m.edition.empty() ? "" : "-" + m.edition);
    return out;
}

const Material* findMaterial(std::string_view text) {
    if (text.empty()) return nullptr;
    const std::vector<Material>& all = materialCatalogue();
    for (const Material& m : all)
        if (m.id == text) return &m;
    for (const Material& m : all)
        if (m.name == text || m.designation == text || materialDesignation(m) == text) return &m;
    return nullptr;
}

std::string materialTitle(std::string_view text) {
    const Material* m = findMaterial(text);
    if (!m) return std::string(text);
    const std::string designation = materialDesignation(*m);
    return designation.empty() ? m->name : designation;
}

MaterialLibrary MaterialLibrary::withBuiltIns() {
    MaterialLibrary library;
    library.materials_ = builtInMaterials();
    return library;
}

const Material* MaterialLibrary::find(std::string_view id) const noexcept {
    for (const Material& m : materials_)
        if (m.id == id) return &m;
    return nullptr;
}

Result<const Material*> MaterialLibrary::add(Material material) {
    material.builtIn = false;
    auto checked = validateMaterial(std::move(material));
    if (!checked) return checked.error();
    if (find(checked.value().id) != nullptr)
        return Result<const Material*>::failure(ErrorCode::InvalidInput,
                                                "material id '" + checked.value().id + "' already exists");
    materials_.push_back(std::move(checked).value());
    return &materials_.back();
}

Result<const Material*> MaterialLibrary::update(Material material) {
    material.builtIn = false;
    auto checked = validateMaterial(std::move(material));
    if (!checked) return checked.error();
    for (Material& m : materials_) {
        if (m.id != checked.value().id) continue;
        if (m.builtIn)
            return Result<const Material*>::failure(ErrorCode::InvalidInput,
                                                    "built-in material '" + m.id + "' cannot be changed");
        m = std::move(checked).value();
        return &m;
    }
    return Result<const Material*>::failure(ErrorCode::InvalidInput, "no material '" + checked.value().id + "'");
}

Result<bool> MaterialLibrary::remove(std::string_view id) {
    auto it = std::find_if(materials_.begin(), materials_.end(), [&](const Material& m) { return m.id == id; });
    if (it == materials_.end())
        return Result<bool>::failure(ErrorCode::InvalidInput, "no material '" + std::string(id) + "'");
    if (it->builtIn)
        return Result<bool>::failure(ErrorCode::InvalidInput, "built-in material '" + it->id + "' cannot be removed");
    materials_.erase(it);
    return true;
}

std::string MaterialLibrary::userMaterialsToJson() const {
    json doc;
    doc["format"] = kFormat;
    doc["version"] = kVersion;
    doc["materials"] = json::array();
    for (const Material& m : materials_)
        if (!m.builtIn) doc["materials"].push_back(toJsonValue(m));
    return doc.dump(2);
}

Result<std::size_t> MaterialLibrary::addUserMaterialsFromJson(std::string_view text) {
    auto parsed = parseMaterials(text);
    if (!parsed) return parsed.error();
    for (const Material& m : parsed.value())
        if (find(m.id) != nullptr)
            return Result<std::size_t>::failure(ErrorCode::InvalidInput, "material id '" + m.id + "' already exists");
    const std::size_t count = parsed.value().size();
    for (Material& m : parsed.value()) materials_.push_back(std::move(m));
    return count;
}

std::string materialToJson(const Material& material) { return toJsonValue(material).dump(2); }

Result<Material> materialFromJson(std::string_view text) {
    json j = json::parse(text.begin(), text.end(), nullptr, false);
    if (j.is_discarded()) return Result<Material>::failure(ErrorCode::ParseError, "material: invalid JSON");
    return fromJsonValue(j);
}

}  // namespace bendcore::kernel
