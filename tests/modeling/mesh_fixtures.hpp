#pragma once

// Analytic test meshes (independent of the code under test): cube, cylinder, sphere and cone as triangle meshes
// whose vertices lie exactly on the surfaces, counter-clockwise seen from outside.

#include <bendcore/kernel/mesh_export.hpp>

#include <cmath>

namespace bendcore::test {

using Mesh = bendcore::kernel::TriangleMesh;

inline Mesh cubeMesh(double a, double ox = 0, double oy = 0, double oz = 0) {
    Mesh m;
    for (int i = 0; i < 8; ++i) m.vertices.push_back({ox + ((i & 1) ? a : 0), oy + ((i & 2) ? a : 0), oz + ((i & 4) ? a : 0)});
    // Faces as quads with outward normals; vertex bits: x = 1, y = 2, z = 4.
    const int quads[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    for (const auto& q : quads) {
        m.triangles.push_back({static_cast<std::uint32_t>(q[0]), static_cast<std::uint32_t>(q[1]), static_cast<std::uint32_t>(q[2])});
        m.triangles.push_back({static_cast<std::uint32_t>(q[0]), static_cast<std::uint32_t>(q[2]), static_cast<std::uint32_t>(q[3])});
    }
    return m;
}

// Cylinder about the axis through (cx, cy) parallel to Z, from z = 0 to z = h; caps are fans from their centres.
inline Mesh cylinderMesh(double r, double h, int n, double cx = 0, double cy = 0) {
    Mesh m;
    for (int i = 0; i < n; ++i) {
        const double t = 2.0 * M_PI * i / n;
        m.vertices.push_back({cx + r * std::cos(t), cy + r * std::sin(t), 0});
    }
    for (int i = 0; i < n; ++i) {
        const double t = 2.0 * M_PI * i / n;
        m.vertices.push_back({cx + r * std::cos(t), cy + r * std::sin(t), h});
    }
    const std::uint32_t c0 = m.vertices.size();
    m.vertices.push_back({cx, cy, 0});
    const std::uint32_t c1 = m.vertices.size();
    m.vertices.push_back({cx, cy, h});
    for (int i = 0; i < n; ++i) {
        const std::uint32_t j = (i + 1) % n;
        m.triangles.push_back({std::uint32_t(i), j, std::uint32_t(n + i)});
        m.triangles.push_back({j, std::uint32_t(n + j), std::uint32_t(n + i)});
        m.triangles.push_back({c0, j, std::uint32_t(i)});                    // bottom, facing -Z
        m.triangles.push_back({c1, std::uint32_t(n + i), std::uint32_t(n + j)});  // top, facing +Z
    }
    return m;
}

// UV sphere: `lon` meridians, `lat` rings between the poles.
inline Mesh sphereMesh(double r, int lon, int lat, double cx = 0, double cy = 0, double cz = 0) {
    Mesh m;
    m.vertices.push_back({cx, cy, cz + r});  // north pole
    for (int j = 1; j < lat; ++j) {
        const double phi = M_PI * j / lat;
        for (int i = 0; i < lon; ++i) {
            const double t = 2.0 * M_PI * i / lon;
            m.vertices.push_back({cx + r * std::sin(phi) * std::cos(t), cy + r * std::sin(phi) * std::sin(t), cz + r * std::cos(phi)});
        }
    }
    m.vertices.push_back({cx, cy, cz - r});
    const std::uint32_t south = m.vertices.size() - 1;
    auto ring = [&](int j, int i) { return std::uint32_t(1 + (j - 1) * lon + (i % lon)); };
    for (int i = 0; i < lon; ++i) m.triangles.push_back({0, ring(1, i), ring(1, i + 1)});
    for (int j = 1; j + 1 < lat; ++j)
        for (int i = 0; i < lon; ++i) {
            m.triangles.push_back({ring(j, i), ring(j + 1, i), ring(j + 1, i + 1)});
            m.triangles.push_back({ring(j, i), ring(j + 1, i + 1), ring(j, i + 1)});
        }
    for (int i = 0; i < lon; ++i) m.triangles.push_back({south, ring(lat - 1, i + 1), ring(lat - 1, i)});
    return m;
}

// Cone with the apex at (0, 0, h), base circle of radius r at z = 0 (centre fan).
inline Mesh coneMesh(double r, double h, int n) {
    Mesh m;
    for (int i = 0; i < n; ++i) {
        const double t = 2.0 * M_PI * i / n;
        m.vertices.push_back({r * std::cos(t), r * std::sin(t), 0});
    }
    const std::uint32_t apex = m.vertices.size();
    m.vertices.push_back({0, 0, h});
    const std::uint32_t c0 = m.vertices.size();
    m.vertices.push_back({0, 0, 0});
    for (int i = 0; i < n; ++i) {
        const std::uint32_t j = (i + 1) % n;
        m.triangles.push_back({std::uint32_t(i), j, apex});
        m.triangles.push_back({c0, j, std::uint32_t(i)});
    }
    return m;
}

}  // namespace bendcore::test
