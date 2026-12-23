#pragma once

// Visibility from outside by rays against triangle soups (docs/assembly/LARGE_ASSEMBLIES.md).

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bendcore::assembly_v2 {

struct Triangle {
    std::array<float, 3> a, b, c;
};

// Bounding volume hierarchy of a triangle soup; hit() is an any-hit query.
class TriangleBvh {
public:
    explicit TriangleBvh(std::vector<Triangle> triangles);
    bool hit(const std::array<float, 3>& origin, const std::array<float, 3>& direction) const;
    // Diagonal of the box of all triangles.
    float diagonal() const;

private:
    struct Node {
        std::array<float, 3> min, max;
        std::uint32_t first = 0, count = 0;  // leaf: triangles; inner: left child = first, right = first + 1
    };
    void build(std::size_t node, std::size_t begin, std::size_t end);
    std::vector<Triangle> triangles_;
    std::vector<Node> nodes_;
};

// The 26 directions of the neighbours of a cube cell, unit vectors.
const std::vector<std::array<float, 3>>& directions26();

// True if a ray from one of the sample points (moved along the normal) escapes along one of the
// 26 directions of the outer side of the triangle. `samples` limits the triangles tried.
bool visibleFromOutside(const TriangleBvh& scene, const std::vector<Triangle>& surface, std::size_t samples);

}  // namespace bendcore::assembly_v2
