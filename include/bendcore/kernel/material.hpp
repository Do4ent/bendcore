#pragma once

// Engineering materials for mass properties and display: density, elastic constants, yield
// strength, thermal conductivity and a display colour. Built-in grades are data/materials/*.json,
// compiled into the program, and carry their source and verification status (docs/kernel/ANALYSIS.md,
// docs/assembly/STANDARD_DATA.md). Materials of the user and of the project are loaded at run time
// over them (priority project, user, built-in) and round-trip through JSON.

#include <bendcore/kernel/result.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::kernel {

enum class MaterialCategory { Steel, StainlessSteel, Aluminum, Titanium, Plastic, Other };

const char* toString(MaterialCategory category) noexcept;
std::optional<MaterialCategory> materialCategoryFromString(std::string_view text) noexcept;

struct Rgb {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    bool operator==(const Rgb&) const = default;
};

// Units: density kg/m^3, moduli and strengths MPa, thermal conductivity W/(m*K), all at
// room temperature (20 C). Properties the source does not give with confidence are empty.
struct Material {
    std::string id;           // unique key, e.g. "steel_s235"
    std::string name;         // display name, e.g. "S235 (EN 10025-2)"
    MaterialCategory category = MaterialCategory::Other;
    double density = 0.0;     // kg/m^3, > 0
    std::optional<double> youngModulus;         // MPa
    std::optional<double> poissonRatio;         // dimensionless, 0 < nu < 0.5
    std::optional<double> yieldStrength;        // MPa (0.2 % proof stress where no yield point)
    std::optional<double> thermalConductivity;  // W/(m*K)
    Rgb color{160, 160, 160};
    std::string source;       // where the numbers come from
    bool verified = false;    // true only after a check against the cited edition
    bool builtIn = false;     // part of builtInMaterials(); false for user materials
    std::string designation;  // grade by the standard for the title block and BOM: "Сталь 45"
    std::string standard;     // "ГОСТ 1050"
    std::string edition;      // year of the edition, "2013"; empty: not stated
    int version = 1;          // version of the data of the grade
    std::string verifiedBy, verifiedAt, clause;  // entered with verified = true

    bool operator==(const Material&) const = default;
};

// Range checks: non-empty id and name, density in (0, 30000], E > 0, 0 < nu < 0.5,
// yield > 0, conductivity > 0, edition empty or a year, version >= 1. Returns InvalidInput naming the offending field.
Result<Material> validateMaterial(Material material);

// The built-in grades (steels, stainless steels, aluminium alloys, titanium, plastics).
const std::vector<Material>& builtInMaterials();

enum class MaterialLevel { User, Project };

// Loads the materials of the user or of the project, replacing those loaded before at that level.
// `json` is a "bendcore-materials" document (version 1 or 2) or a "bendcore-material-set" table
// (schema data/materials/schema/material_set.schema.json). Nothing changes when an entry is invalid.
Result<std::size_t> loadMaterialLevel(MaterialLevel level, std::string_view json);
void clearMaterialLevel(MaterialLevel level);

// Built-in grades with those of the user and of the project over them: a material with the same id
// replaces the one below. References stay valid after later loads.
const std::vector<Material>& materialCatalogue();
// "builtin", "user" or "project": the level that supplies this id of the catalogue.
const char* materialOrigin(std::string_view id) noexcept;
// Material of the catalogue whose id, display name, designation or title is `text`; nullptr when none.
const Material* findMaterial(std::string_view text);
// "Сталь 45 ГОСТ 1050-2013": the designation with its standard and edition; empty without one.
std::string materialDesignation(const Material& material);
// Text of a part's material for the BOM and the title block: of a material of the catalogue its
// designation, else its display name; a string that names no material is returned unchanged.
std::string materialTitle(std::string_view text);

class MaterialLibrary {
public:
    // Library pre-filled with builtInMaterials().
    static MaterialLibrary withBuiltIns();

    const std::vector<Material>& materials() const noexcept { return materials_; }
    const Material* find(std::string_view id) const noexcept;

    // Adds a user material (builtIn is forced to false). InvalidInput on validation failure
    // or when the id is already taken.
    Result<const Material*> add(Material material);
    // Replaces a user material with the same id; built-in materials cannot be replaced.
    Result<const Material*> update(Material material);
    // Removes a user material; built-in materials cannot be removed.
    Result<bool> remove(std::string_view id);

    // {"format":"bendcore-materials","version":2,"materials":[...]} with only user materials.
    std::string userMaterialsToJson() const;
    // Adds every material of such a document (version 1 or 2); nothing is added when any entry is invalid.
    Result<std::size_t> addUserMaterialsFromJson(std::string_view json);

private:
    std::vector<Material> materials_;
};

std::string materialToJson(const Material& material);
Result<Material> materialFromJson(std::string_view json);

}  // namespace bendcore::kernel
