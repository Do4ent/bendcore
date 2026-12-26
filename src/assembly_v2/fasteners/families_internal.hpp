#pragma once

// Internal interface between the standard part registry (standard_parts.cpp) and the families of
// stage D1b (hardware.cpp, springs.cpp, shaft_connections.cpp). Not part of the public API.

#include <bendcore/assembly_v2/standard_parts.hpp>

#include "part_model.hpp"

#include <gp_Pnt.hxx>

#include <string>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2::fasteners::detail {

using Dims = std::vector<std::pair<std::string, double>>;

// Catalogue and model of one family.
struct FamilyModel {
    StandardFamily family;
    std::vector<std::string> (*designations)();
    // Table values of a designation; empty — the designation is not in the catalogue.
    Dims (*dimensions)(const std::string& key);
    // Length series of a designation (nullptr — no length parameter).
    std::vector<double> (*lengths)(const std::string& key);
    double (*defaultLength)(const std::string& key);
    // Fills shape, element map, properties, mate references and dimensions; the key is in the
    // catalogue and the length (0 without a length parameter) is in the series.
    void (*build)(StandardPart& part, const std::string& key, double length);
};

const std::vector<FamilyModel>& hardwareFamilies();
const std::vector<FamilyModel>& springFamilies();
const std::vector<FamilyModel>& shaftConnectionFamilies();

// Shared helpers (standard_parts.cpp).
PartMateReference faceReference(const modeling::NamedShape& map, const std::string& name, const std::string& face);
void finishPart(StandardPart& part, const std::string& name, const std::string& designation, const std::string& equivalent,
                const std::string& material, double density);
std::string numberKey(double v);

// Attributes of the faces of a standard part ("standard.*": type, designation, dimensions).
modeling::ElementAttributes partAttributes(const std::string& type, const std::string& designation, const Dims& dims);

inline double dimOf(const Dims& dims, const std::string& key) {
    const auto v = findDimension(dims, key);
    if (!v) partFail(kernel::ErrorCode::OperationFailed, "standard part table has no value " + key);
    return *v;
}

}  // namespace bendcore::assembly_v2::fasteners::detail
