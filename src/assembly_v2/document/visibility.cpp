#include "visibility.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace bendcore::assembly_v2 {

namespace {

using V = std::array<float, 3>;

V sub(const V& a, const V& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V cross(const V& a, const V& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
float dot(const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

bool rayTriangle(const V& o, const V& d, const Triangle& t) {
    const V e1 = sub(t.b, t.a), e2 = sub(t.c, t.a);
    const V p = cross(d, e2);
    const float det = dot(e1, p);
    if (std::abs(det) < 1e-12f) return false;
    const float inv = 1.0f / det;
    const V s = sub(o, t.a);
    const float u = dot(s, p) * inv;
    if (u < -1e-6f || u > 1.0f + 1e-6f) return false;
    const V q = cross(s, e1);
    const float v = dot(d, q) * inv;
    if (v < -1e-6f || u + v > 1.0f + 1e-6f) return false;
    return dot(e2, q) * inv > 0.0f;
}

bool rayBox(const V& o, const V& inv, const V& mn, const V& mx) {
    float t0 = 0.0f, t1 = std::numeric_limits<float>::max();
    for (int i = 0; i < 3; ++i) {
        float a = (mn[i] - o[i]) * inv[i], b = (mx[i] - o[i]) * inv[i];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1) return false;
    }
    return true;
}

}  // namespace

TriangleBvh::TriangleBvh(std::vector<Triangle> triangles) : triangles_(std::move(triangles)) {
    nodes_.reserve(triangles_.size() / 2 + 2);
    nodes_.push_back({});
    build(0, 0, triangles_.size());
}

void TriangleBvh::build(std::size_t node, std::size_t begin, std::size_t end) {
    V mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f}, cmn = mn, cmx = mx;
    for (std::size_t i = begin; i < end; ++i) {
        const Triangle& t = triangles_[i];
        for (int k = 0; k < 3; ++k) {
            mn[k] = std::min({mn[k], t.a[k], t.b[k], t.c[k]});
            mx[k] = std::max({mx[k], t.a[k], t.b[k], t.c[k]});
            const float c = t.a[k] + t.b[k] + t.c[k];
            cmn[k] = std::min(cmn[k], c);
            cmx[k] = std::max(cmx[k], c);
        }
    }
    // A small margin: a ray along a face of a flat box must not be lost.
    for (int k = 0; k < 3; ++k) {
        nodes_[node].min[k] = mn[k] - 1e-4f;
        nodes_[node].max[k] = mx[k] + 1e-4f;
    }
    int axis = 0;
    for (int k = 1; k < 3; ++k)
        if (cmx[k] - cmn[k] > cmx[axis] - cmn[axis]) axis = k;
    if (end - begin <= 4 || !(cmx[axis] > cmn[axis])) {
        nodes_[node].first = static_cast<std::uint32_t>(begin);
        nodes_[node].count = static_cast<std::uint32_t>(end - begin);
        return;
    }
    const std::size_t mid = (begin + end) / 2;
    std::nth_element(triangles_.begin() + static_cast<std::ptrdiff_t>(begin),
                     triangles_.begin() + static_cast<std::ptrdiff_t>(mid),
                     triangles_.begin() + static_cast<std::ptrdiff_t>(end), [axis](const Triangle& x, const Triangle& y) {
                         return x.a[axis] + x.b[axis] + x.c[axis] < y.a[axis] + y.b[axis] + y.c[axis];
                     });
    const std::size_t child = nodes_.size();
    nodes_[node].first = static_cast<std::uint32_t>(child);
    nodes_[node].count = 0;
    nodes_.push_back({});
    nodes_.push_back({});
    build(child, begin, mid);
    build(child + 1, mid, end);
}

bool TriangleBvh::hit(const V& origin, const V& direction) const {
    if (triangles_.empty()) return false;
    V inv;
    for (int i = 0; i < 3; ++i) inv[i] = 1.0f / (std::abs(direction[i]) > 1e-9f ? direction[i] : 1e-9f);
    std::uint32_t stack[128];
    int top = 0;
    stack[top++] = 0;
    while (top) {
        const Node& n = nodes_[stack[--top]];
        if (!rayBox(origin, inv, n.min, n.max)) continue;
        if (n.count) {
            for (std::uint32_t i = 0; i < n.count; ++i)
                if (rayTriangle(origin, direction, triangles_[n.first + i])) return true;
        } else if (top + 2 <= 128) {
            stack[top++] = n.first;
            stack[top++] = n.first + 1;
        }
    }
    return false;
}

float TriangleBvh::diagonal() const {
    if (triangles_.empty()) return 0.0f;
    const V d = sub(nodes_[0].max, nodes_[0].min);
    return std::sqrt(dot(d, d));
}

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

bool visibleFromOutside(const TriangleBvh& scene, const std::vector<Triangle>& surface, std::size_t samples) {
    if (surface.empty() || samples == 0) return false;
    const float offset = std::max(1e-4f, scene.diagonal() * 1e-6f);
    const std::size_t step = std::max<std::size_t>(1, surface.size() / samples);
    for (std::size_t i = 0; i < surface.size(); i += step) {
        const Triangle& t = surface[i];
        V n = cross(sub(t.b, t.a), sub(t.c, t.a));
        const float len = std::sqrt(dot(n, n));
        if (!(len > 0.0f)) continue;
        for (float& v : n) v /= len;
        V p;
        for (int k = 0; k < 3; ++k) p[k] = (t.a[k] + t.b[k] + t.c[k]) / 3.0f + n[k] * offset;
        for (const V& d : directions26())
            if (dot(n, d) > 0.05f && !scene.hit(p, d)) return true;
    }
    return false;
}

}  // namespace bendcore::assembly_v2
