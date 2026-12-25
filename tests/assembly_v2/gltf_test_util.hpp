// Reading a glTF file in tests (JSON text): nodes of the tree with their world matrices and the
// POSITION bounds of the meshes. The files hold millimetres of the model as metres with the Y axis up:
// (x, y, z) of the model is (x, z, -y) / 1000 in the file.
#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <functional>
#include <vector>

namespace bendcore::assembly_v2::testing {

using GltfMatrix = std::array<double, 16>;  // column-major, as in glTF

inline GltfMatrix gltfNodeMatrix(const nlohmann::json& n) {
    GltfMatrix m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (n.contains("matrix")) {
        for (int i = 0; i < 16; ++i) m[i] = n["matrix"][i].get<double>();
        return m;
    }
    std::array<double, 4> q{0, 0, 0, 1};
    if (n.contains("rotation"))
        for (int i = 0; i < 4; ++i) q[i] = n["rotation"][i].get<double>();
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    m = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
         2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
         2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
         0, 0, 0, 1};
    if (n.contains("translation"))
        for (int i = 0; i < 3; ++i) m[12 + i] = n["translation"][i].get<double>();
    return m;
}

inline GltfMatrix gltfMultiply(const GltfMatrix& a, const GltfMatrix& b) {
    GltfMatrix r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row)
            for (int i = 0; i < 4; ++i) r[c * 4 + row] += a[i * 4 + row] * b[c * 4 + i];
    return r;
}

struct GltfMeshNode {
    int node = 0;
    int mesh = 0;
    GltfMatrix world{};
    std::array<double, 3> origin() const { return {world[12], world[13], world[14]}; }
};

// Every node that carries a mesh, with its world matrix, in the order of the tree walk of the scene.
inline std::vector<GltfMeshNode> gltfMeshNodes(const nlohmann::json& g) {
    std::vector<GltfMeshNode> out;
    std::function<void(int, const GltfMatrix&)> visit = [&](int index, const GltfMatrix& parent) {
        const nlohmann::json& n = g["nodes"][index];
        const GltfMatrix world = gltfMultiply(parent, gltfNodeMatrix(n));
        if (n.contains("mesh")) out.push_back({index, n["mesh"].get<int>(), world});
        if (n.contains("children"))
            for (const nlohmann::json& c : n["children"]) visit(c.get<int>(), world);
    };
    for (const nlohmann::json& root : g["scenes"][0]["nodes"])
        visit(root.get<int>(), {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    return out;
}

struct GltfBounds {
    std::array<double, 3> lo{1e300, 1e300, 1e300};
    std::array<double, 3> hi{-1e300, -1e300, -1e300};
    double extent(int axis) const { return hi[axis] - lo[axis]; }
};

// Union of the POSITION accessor min/max of the primitives of a mesh (the bounds the file declares).
inline GltfBounds gltfMeshBounds(const nlohmann::json& g, int mesh) {
    GltfBounds b;
    for (const nlohmann::json& primitive : g["meshes"][mesh]["primitives"]) {
        const nlohmann::json& accessor = g["accessors"][primitive["attributes"]["POSITION"].get<int>()];
        for (int i = 0; i < 3; ++i) {
            b.lo[i] = std::min(b.lo[i], accessor["min"][i].get<double>());
            b.hi[i] = std::max(b.hi[i], accessor["max"][i].get<double>());
        }
    }
    return b;
}

// Model millimetres -> the file: metres, Y up.
inline std::array<double, 3> toGltf(double x, double y, double z) { return {x / 1000, z / 1000, -y / 1000}; }

}  // namespace bendcore::assembly_v2::testing
