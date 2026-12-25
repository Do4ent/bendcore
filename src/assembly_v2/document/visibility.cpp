#include "visibility.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace bendcore::assembly_v2 {

namespace {

using V = std::array<float, 3>;

struct Basis {
    V u, v, d;
};

V cross(const V& a, const V& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
float dot(const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V normalized(V a) {
    const float n = std::sqrt(dot(a, a));
    for (float& x : a) x /= n;
    return a;
}

// u, v span the image plane, d points to the viewer. For the axis directions the basis is the axes themselves.
Basis basisOf(const V& d) {
    const V up = std::abs(d[2]) < 0.9f ? V{0, 0, 1} : V{0, 1, 0};
    const V u = normalized(cross(up, d));
    return {u, cross(d, u), d};
}

struct Projected {
    double x, y, z;  // pixels, pixels, depth along the direction (larger: nearer to the viewer)
};

struct View {
    Basis basis;
    double minU = 0.0, minV = 0.0, pixel = 1.0;
    std::size_t resolution = 0;

    Projected project(const V& p) const {
        return {(dot(p, basis.u) - minU) / pixel, (dot(p, basis.v) - minV) / pixel, static_cast<double>(dot(p, basis.d))};
    }
};

// Pixel centres inside the triangle (edge functions, the border counts: adjacent triangles of a mesh leave no
// crack). `visit(index, depth)` is called for each.
template <class F>
void forCentres(const View& view, const Projected& p0, const Projected& p1, const Projected& p2, F&& visit) {
    const double area = (p1.x - p0.x) * (p2.y - p0.y) - (p2.x - p0.x) * (p1.y - p0.y);
    if (!(std::abs(area) > 1e-12)) return;  // edge-on or empty
    const double lim = static_cast<double>(view.resolution);
    const double minX = std::min({p0.x, p1.x, p2.x}), maxX = std::max({p0.x, p1.x, p2.x});
    const double minY = std::min({p0.y, p1.y, p2.y}), maxY = std::max({p0.y, p1.y, p2.y});
    const long x0 = std::max(0L, static_cast<long>(std::ceil(minX - 0.5)));
    const long x1 = std::min(static_cast<long>(view.resolution) - 1, static_cast<long>(std::floor(maxX - 0.5)));
    const long y0 = std::max(0L, static_cast<long>(std::ceil(minY - 0.5)));
    const long y1 = std::min(static_cast<long>(view.resolution) - 1, static_cast<long>(std::floor(maxY - 0.5)));
    (void)lim;
    const double inv = 1.0 / area;
    const double tol = -1e-9;
    for (long y = y0; y <= y1; ++y) {
        const double py = static_cast<double>(y) + 0.5;
        for (long x = x0; x <= x1; ++x) {
            const double px = static_cast<double>(x) + 0.5;
            const double w1 = ((px - p0.x) * (p2.y - p0.y) - (p2.x - p0.x) * (py - p0.y)) * inv;
            const double w2 = ((p1.x - p0.x) * (py - p0.y) - (px - p0.x) * (p1.y - p0.y)) * inv;
            const double w0 = 1.0 - w1 - w2;
            if (w0 < tol || w1 < tol || w2 < tol) continue;
            visit(static_cast<std::size_t>(y) * view.resolution + static_cast<std::size_t>(x), w0 * p0.z + w1 * p1.z + w2 * p2.z);
        }
    }
}

}  // namespace

const std::vector<V>& directions26() {
    static const std::vector<V> d = [] {
        std::vector<V> out;
        for (int x = -1; x <= 1; ++x)
            for (int y = -1; y <= 1; ++y)
                for (int z = -1; z <= 1; ++z) {
                    if (!x && !y && !z) continue;
                    const float n = std::sqrt(static_cast<float>(x * x + y * y + z * z));
                    out.push_back({x / n, y / n, z / n});
                }
        return out;
    }();
    return d;
}

float visibilityPixelSize(float extent, std::size_t resolution) {
    return extent > 0.0f ? extent / static_cast<float>(resolution) : 1.0f;
}

std::vector<bool> visibleSurfaces(const std::vector<std::vector<Triangle>>& surfaces, std::size_t resolution) {
    std::vector<bool> visible(surfaces.size(), false);
    if (resolution == 0) return visible;
    std::size_t triangles = 0;
    for (const auto& s : surfaces) triangles += s.size();
    if (triangles == 0) return visible;
    std::size_t remaining = 0;
    for (std::size_t i = 0; i < surfaces.size(); ++i) remaining += !surfaces[i].empty();

    // Depth tolerance: two surfaces closer than this along the view count as the same depth (flush faces).
    V lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    V hi{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
    for (const auto& s : surfaces)
        for (const Triangle& t : s)
            for (const V* p : {&t.a, &t.b, &t.c})
                for (int k = 0; k < 3; ++k) {
                    lo[k] = std::min(lo[k], (*p)[k]);
                    hi[k] = std::max(hi[k], (*p)[k]);
                }
    const double diagonal = std::sqrt(static_cast<double>(dot({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]},
                                                              {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]})));
    const double eps = std::max(1e-6, 1e-5 * diagonal);

    std::vector<float> depth(resolution * resolution);
    for (const V& d : directions26()) {
        if (remaining == 0) break;
        View view;
        view.basis = basisOf(d);
        view.resolution = resolution;
        // Extent of the scene in the image plane.
        double minU = std::numeric_limits<double>::max(), minV = minU, maxU = -minU, maxV = -minU;
        for (const auto& s : surfaces)
            for (const Triangle& t : s)
                for (const V* p : {&t.a, &t.b, &t.c}) {
                    const double u = dot(*p, view.basis.u), v = dot(*p, view.basis.v);
                    minU = std::min(minU, u);
                    maxU = std::max(maxU, u);
                    minV = std::min(minV, v);
                    maxV = std::max(maxV, v);
                }
        const double side = std::max(maxU - minU, maxV - minV);
        view.minU = minU - 1e-6 * side;
        view.minV = minV - 1e-6 * side;
        view.pixel = side > 0.0 ? side * (1.0 + 4e-6) / static_cast<double>(resolution) : 1.0;

        std::fill(depth.begin(), depth.end(), -std::numeric_limits<float>::max());
        for (const auto& s : surfaces)
            for (const Triangle& t : s)
                forCentres(view, view.project(t.a), view.project(t.b), view.project(t.c), [&](std::size_t i, double z) {
                    if (z > depth[i]) depth[i] = static_cast<float>(z);
                });

        for (std::size_t k = 0; k < surfaces.size() && remaining; ++k) {
            if (visible[k]) continue;
            bool seen = false;
            for (const Triangle& t : surfaces[k]) {
                const Projected p0 = view.project(t.a), p1 = view.project(t.b), p2 = view.project(t.c);
                const double minX = std::min({p0.x, p1.x, p2.x}), maxX = std::max({p0.x, p1.x, p2.x});
                const double minY = std::min({p0.y, p1.y, p2.y}), maxY = std::max({p0.y, p1.y, p2.y});
                if (maxX < 0.0 || maxY < 0.0 || minX >= static_cast<double>(resolution) || minY >= static_cast<double>(resolution))
                    continue;
                const long x0 = std::max(0L, static_cast<long>(std::floor(minX)));
                const long x1 = std::min(static_cast<long>(resolution) - 1, static_cast<long>(std::floor(maxX)));
                const long y0 = std::max(0L, static_cast<long>(std::floor(minY)));
                const long y1 = std::min(static_cast<long>(resolution) - 1, static_cast<long>(std::floor(maxY)));
                if ((x1 - x0 + 1) * (y1 - y0 + 1) <= 4) {
                    // Smaller than about a pixel: every pixel it overlaps, at its nearest depth.
                    const double zNear = std::max({p0.z, p1.z, p2.z});
                    for (long y = y0; y <= y1 && !seen; ++y)
                        for (long x = x0; x <= x1; ++x)
                            if (zNear >= depth[static_cast<std::size_t>(y) * resolution + static_cast<std::size_t>(x)] - eps) {
                                seen = true;
                                break;
                            }
                } else {
                    forCentres(view, p0, p1, p2, [&](std::size_t i, double z) {
                        if (z >= depth[i] - eps) seen = true;
                    });
                }
                if (seen) break;
            }
            if (seen) {
                visible[k] = true;
                --remaining;
            }
        }
    }
    return visible;
}

}  // namespace bendcore::assembly_v2
