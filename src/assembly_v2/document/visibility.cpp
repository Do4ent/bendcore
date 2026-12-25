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

// Side of a tile of the hierarchical depth: a tile keeps the farthest of the depths of its pixels, so a triangle that is
// entirely behind that depth is skipped for the whole tile (the overdraw of a dense assembly costs a test per tile
// instead of a test per pixel).
constexpr long kTile = 16;

// A triangle in pixels: its edge function constants, the window of the pixel centres inside its box and its nearest depth.
struct Raster {
    Projected p0, p1, p2;
    double inv = 0.0;
    double zNear = 0.0;
    long x0 = 0, x1 = -1, y0 = 0, y1 = -1;  // pixel centres inside the box of the triangle, clipped to the buffer
    // The pixels the box overlaps (for the conservative test of a triangle smaller than a pixel).
    long bx0 = 0, bx1 = -1, by0 = 0, by1 = -1;
    bool outside = true;  // the box misses the buffer
    bool degenerate = true;  // edge-on or empty: covers no centre

    Raster(const View& view, const V& a, const V& b, const V& c) : p0(view.project(a)), p1(view.project(b)), p2(view.project(c)) {
        const long n = static_cast<long>(view.resolution);
        const double minX = std::min({p0.x, p1.x, p2.x}), maxX = std::max({p0.x, p1.x, p2.x});
        const double minY = std::min({p0.y, p1.y, p2.y}), maxY = std::max({p0.y, p1.y, p2.y});
        zNear = std::max({p0.z, p1.z, p2.z});
        outside = maxX < 0.0 || maxY < 0.0 || minX >= static_cast<double>(n) || minY >= static_cast<double>(n);
        if (outside) return;
        bx0 = std::max(0L, static_cast<long>(std::floor(minX)));
        bx1 = std::min(n - 1, static_cast<long>(std::floor(maxX)));
        by0 = std::max(0L, static_cast<long>(std::floor(minY)));
        by1 = std::min(n - 1, static_cast<long>(std::floor(maxY)));
        const double area = (p1.x - p0.x) * (p2.y - p0.y) - (p2.x - p0.x) * (p1.y - p0.y);
        degenerate = !(std::abs(area) > 1e-12);
        if (degenerate) return;
        inv = 1.0 / area;
        x0 = std::max(0L, static_cast<long>(std::ceil(minX - 0.5)));
        x1 = std::min(n - 1, static_cast<long>(std::floor(maxX - 0.5)));
        y0 = std::max(0L, static_cast<long>(std::ceil(minY - 0.5)));
        y1 = std::min(n - 1, static_cast<long>(std::floor(maxY - 0.5)));
    }

    bool pixelSized() const { return (bx1 - bx0 + 1) * (by1 - by0 + 1) <= 4; }

    // Pixel centres of the window (clipped to the box) inside the triangle (the border counts: adjacent triangles of a
    // mesh leave no crack); `visit(index, depth)` returns true to stop.
    template <class F>
    bool centres(long wx0, long wx1, long wy0, long wy1, std::size_t resolution, F&& visit) const {
        wx0 = std::max(wx0, x0);
        wx1 = std::min(wx1, x1);
        wy0 = std::max(wy0, y0);
        wy1 = std::min(wy1, y1);
        const double tol = -1e-9;
        for (long y = wy0; y <= wy1; ++y) {
            const double py = static_cast<double>(y) + 0.5;
            for (long x = wx0; x <= wx1; ++x) {
                const double px = static_cast<double>(x) + 0.5;
                const double w1 = ((px - p0.x) * (p2.y - p0.y) - (p2.x - p0.x) * (py - p0.y)) * inv;
                const double w2 = ((p1.x - p0.x) * (py - p0.y) - (px - p0.x) * (p1.y - p0.y)) * inv;
                const double w0 = 1.0 - w1 - w2;
                if (w0 < tol || w1 < tol || w2 < tol) continue;
                if (visit(static_cast<std::size_t>(y) * resolution + static_cast<std::size_t>(x), w0 * p0.z + w1 * p1.z + w2 * p2.z))
                    return true;
            }
        }
        return false;
    }
};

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

    // Boxes of the surfaces (the scene box and the extent of a view come from them: no pass over the triangles) and the
    // depth tolerance: two surfaces closer than this along the view count as the same depth (flush faces).
    struct Box {
        V lo, hi;
    };
    std::vector<Box> boxes;
    boxes.reserve(surfaces.size());
    V lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    V hi{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
    for (const auto& s : surfaces) {
        Box b{{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()},
              {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()}};
        for (const Triangle& t : s)
            for (const V* p : {&t.a, &t.b, &t.c})
                for (int k = 0; k < 3; ++k) {
                    b.lo[k] = std::min(b.lo[k], (*p)[k]);
                    b.hi[k] = std::max(b.hi[k], (*p)[k]);
                }
        if (!s.empty())
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], b.lo[k]);
                hi[k] = std::max(hi[k], b.hi[k]);
            }
        boxes.push_back(b);
    }
    const double diagonal = std::sqrt(static_cast<double>(dot({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]},
                                                              {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]})));
    const double eps = std::max(1e-6, 1e-5 * diagonal);

    const long n = static_cast<long>(resolution);
    const long tiles = (n + kTile - 1) / kTile;
    std::vector<float> depth(resolution * resolution);
    std::vector<float> tileMin(static_cast<std::size_t>(tiles * tiles));
    std::vector<std::size_t> order(surfaces.size());
    std::vector<double> nearest(surfaces.size());
    std::vector<std::size_t> dirty;
    std::vector<char> isDirty(static_cast<std::size_t>(tiles * tiles));
    constexpr float kEmpty = -std::numeric_limits<float>::max();
    for (const V& d : directions26()) {
        if (remaining == 0) break;
        View view;
        view.basis = basisOf(d);
        view.resolution = resolution;
        // Extent of the scene in the image plane and the nearest depth of every surface: the corners of the boxes of the
        // surfaces (the extent is exact along the axes).
        double minU = std::numeric_limits<double>::max(), minV = minU, maxU = -minU, maxV = -minU;
        for (std::size_t k = 0; k < surfaces.size(); ++k) {
            nearest[k] = -std::numeric_limits<double>::max();
            if (surfaces[k].empty()) continue;
            for (int c = 0; c < 8; ++c) {
                const V corner{c & 1 ? boxes[k].hi[0] : boxes[k].lo[0], c & 2 ? boxes[k].hi[1] : boxes[k].lo[1],
                               c & 4 ? boxes[k].hi[2] : boxes[k].lo[2]};
                const double u = dot(corner, view.basis.u), v = dot(corner, view.basis.v);
                minU = std::min(minU, u);
                maxU = std::max(maxU, u);
                minV = std::min(minV, v);
                maxV = std::max(maxV, v);
                nearest[k] = std::max(nearest[k], static_cast<double>(dot(corner, view.basis.d)));
            }
        }
        const double side = std::max(maxU - minU, maxV - minV);
        view.minU = minU - 1e-6 * side;
        view.minV = minV - 1e-6 * side;
        view.pixel = side > 0.0 ? side * (1.0 + 4e-6) / static_cast<double>(resolution) : 1.0;

        // Nearest first: what is drawn first hides the rest through the depth of the tiles. The order only speeds
        // the buffer up; the result does not depend on it.
        for (std::size_t k = 0; k < order.size(); ++k) order[k] = k;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return nearest[a] > nearest[b]; });

        std::fill(depth.begin(), depth.end(), kEmpty);
        std::fill(tileMin.begin(), tileMin.end(), kEmpty);
        for (std::size_t k : order) {
            dirty.clear();
            for (const Triangle& t : surfaces[k]) {
                const Raster r(view, t.a, t.b, t.c);
                if (r.outside || r.degenerate) continue;
                for (long ty = r.y0 / kTile; ty <= r.y1 / kTile; ++ty)
                    for (long tx = r.x0 / kTile; tx <= r.x1 / kTile; ++tx) {
                        const std::size_t tile = static_cast<std::size_t>(ty * tiles + tx);
                        if (r.zNear <= tileMin[tile]) continue;  // behind every pixel of the tile
                        bool wrote = false;
                        r.centres(tx * kTile, tx * kTile + kTile - 1, ty * kTile, ty * kTile + kTile - 1, resolution,
                                  [&](std::size_t i, double z) {
                                      if (z > depth[i]) {
                                          depth[i] = static_cast<float>(z);
                                          wrote = true;
                                      }
                                      return false;
                                  });
                        if (wrote && !isDirty[tile]) {
                            isDirty[tile] = 1;
                            dirty.push_back(tile);
                        }
                    }
            }
            for (std::size_t tile : dirty) {
                isDirty[tile] = 0;
                const long ty = static_cast<long>(tile) / tiles, tx = static_cast<long>(tile) % tiles;
                float m = std::numeric_limits<float>::max();
                for (long y = ty * kTile; y < std::min(n, (ty + 1) * kTile); ++y)
                    for (long x = tx * kTile; x < std::min(n, (tx + 1) * kTile); ++x)
                        m = std::min(m, depth[static_cast<std::size_t>(y) * resolution + static_cast<std::size_t>(x)]);
                tileMin[tile] = m;
            }
        }

        for (std::size_t k = 0; k < surfaces.size() && remaining; ++k) {
            if (visible[k]) continue;
            bool seen = false;
            for (const Triangle& t : surfaces[k]) {
                const Raster r(view, t.a, t.b, t.c);
                if (r.outside) continue;
                if (r.pixelSized()) {
                    // Smaller than about a pixel: every pixel it overlaps, at its nearest depth.
                    for (long y = r.by0; y <= r.by1 && !seen; ++y)
                        for (long x = r.bx0; x <= r.bx1; ++x)
                            if (r.zNear >= depth[static_cast<std::size_t>(y) * resolution + static_cast<std::size_t>(x)] - eps) {
                                seen = true;
                                break;
                            }
                } else if (!r.degenerate) {
                    for (long ty = r.y0 / kTile; ty <= r.y1 / kTile && !seen; ++ty)
                        for (long tx = r.x0 / kTile; tx <= r.x1 / kTile && !seen; ++tx) {
                            if (r.zNear < tileMin[static_cast<std::size_t>(ty * tiles + tx)] - eps) continue;  // hidden in the tile
                            seen = r.centres(tx * kTile, tx * kTile + kTile - 1, ty * kTile, ty * kTile + kTile - 1, resolution,
                                             [&](std::size_t i, double z) { return z >= depth[i] - eps; });
                        }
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
