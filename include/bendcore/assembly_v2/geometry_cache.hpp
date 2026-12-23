#pragma once

// Geometry cache of a part definition and deferred B-rep (lightweight mode of large assemblies,
// docs/assembly/LARGE_ASSEMBLIES.md). The cache holds tessellations with several deflections
// (levels of detail) and the properties of the solid; it is written into the assembly file
// (format v23, field "cache"). A lightweight load keeps the B-rep as the text of the file and
// parses it on demand.

#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/tessellation.hpp>
#include <bendcore/modeling/naming.hpp>

#include <TopoDS_Shape.hxx>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

// Deflections of the levels of detail: linear deflection as a fraction of the diagonal of the
// bounding box (level 0 is the finest) and the angular deflection in radians.
struct LodSetting {
    double relativeDeflection = 0.002;
    double angularDeflection = 0.25;
};
const std::vector<LodSetting>& defaultLodSettings();

struct CachedProperties {
    double volume = 0.0;  // mm^3
    double area = 0.0;    // mm^2
    std::array<double, 3> centroid{0.0, 0.0, 0.0};
    std::array<double, 3> min{0.0, 0.0, 0.0};
    std::array<double, 3> max{0.0, 0.0, 0.0};
    std::uint32_t faces = 0, edges = 0, vertices = 0;
    bool fastener = false;  // a face named "Fastener:<role>"
    double diagonal() const noexcept;
};

struct GeometryCache {
    std::uint32_t revision = 0;  // Definition::revision the cache was built from
    CachedProperties properties;
    std::vector<kernel::Mesh> lods;  // finest first; never empty
    std::vector<std::string> faceTypes, edgeTypes;
};

// Tessellates the shape with `settings` and reads its properties. The triangulation of the shape
// is replaced.
kernel::Result<std::shared_ptr<const GeometryCache>> buildGeometryCache(
    const TopoDS_Shape& shape, const modeling::NamedShape* elementMap = nullptr,
    const std::vector<LodSetting>& settings = defaultLodSettings(), bool parallel = false);

// Base64 text of the binary form of one mesh and back.
std::string encodeMesh(const kernel::Mesh& mesh);
kernel::Result<kernel::Mesh> decodeMesh(const std::string& base64);

// B-rep of a lightweight definition: the file text, parsed once on demand and shared by all copies
// of the document (history snapshots).
class DeferredGeometry {
public:
    struct Parsed {
        TopoDS_Shape shape;
        std::shared_ptr<const modeling::NamedShape> elementMap;
    };
    DeferredGeometry(std::string brepBase64, std::string elementMapJson, std::string fingerprintJson)
        : brep_(std::move(brepBase64)), elementMap_(std::move(elementMapJson)), fingerprint_(std::move(fingerprintJson)) {}
    const std::string& brep() const noexcept { return brep_; }
    const std::string& elementMapJson() const noexcept { return elementMap_; }  // empty: none
    const std::string& fingerprintJson() const noexcept { return fingerprint_; }  // empty: none
    // Parses the B-rep (implemented in serialization.cpp).
    kernel::Result<std::shared_ptr<const Parsed>> parse() const;

private:
    std::string brep_, elementMap_, fingerprint_;
    mutable std::mutex mutex_;
    mutable std::shared_ptr<const Parsed> parsed_;
};

}  // namespace bendcore::assembly_v2
