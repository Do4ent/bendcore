// Segmentation of a mesh into planes, cylinders, spheres and cones, and analytic faces from the regions
// (docs/modeling/MESH_TO_BREP.md). The method is the sequential RANSAC of the "efficient RANSAC" family
// (Schnabel, Wahl, Klein 2007): a model is hypothesised from a small patch of facets around a random seed,
// its inliers are grown over the facet adjacency, the largest region wins and is removed, and so on. The
// code is written for bendcore; no source of another library is copied (THIRD_PARTY_NOTICES.md).

#include <bendcore/modeling/mesh_body.hpp>

#include "mesh_internal.hpp"

#include <bendcore/kernel/reference_mesh.hpp>

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <Geom_ConicalSurface.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_SphericalSurface.hxx>
#include <ShapeFix_Face.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <numeric>

namespace bendcore::modeling {

namespace {

using Vec = std::array<double, 3>;
constexpr double kPi = 3.14159265358979323846;

Vec sub(const Vec& a, const Vec& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec add(const Vec& a, const Vec& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec mul(const Vec& a, double s) { return {a[0] * s, a[1] * s, a[2] * s}; }
double dot(const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec cross(const Vec& a, const Vec& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double norm(const Vec& a) { return std::sqrt(dot(a, a)); }
Vec unit(const Vec& a) {
    const double l = norm(a);
    return l > 0.0 ? mul(a, 1.0 / l) : Vec{0, 0, 1};
}

struct Mat3 {
    double m[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    void addOuter(const Vec& a, double w) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) m[i][j] += w * a[i] * a[j];
    }
    double trace() const { return m[0][0] + m[1][1] + m[2][2]; }
};

// Jacobi eigen decomposition of a symmetric matrix: ascending eigenvalues, unit eigenvectors.
void eigen3(Mat3 a, double w[3], Vec v[3]) {
    double q[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int sweep = 0; sweep < 60; ++sweep) {
        const double off = std::abs(a.m[0][1]) + std::abs(a.m[0][2]) + std::abs(a.m[1][2]);
        if (off < 1.0e-300) break;
        for (int p = 0; p < 2; ++p)
            for (int r = p + 1; r < 3; ++r) {
                if (std::abs(a.m[p][r]) < 1.0e-300) continue;
                const double theta = (a.m[r][r] - a.m[p][p]) / (2.0 * a.m[p][r]);
                const double t = (theta >= 0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1.0));
                const double c = 1.0 / std::sqrt(t * t + 1.0);
                const double s = t * c;
                for (int k = 0; k < 3; ++k) {
                    const double akp = a.m[k][p], akr = a.m[k][r];
                    a.m[k][p] = c * akp - s * akr;
                    a.m[k][r] = s * akp + c * akr;
                }
                for (int k = 0; k < 3; ++k) {
                    const double apk = a.m[p][k], ark = a.m[r][k];
                    a.m[p][k] = c * apk - s * ark;
                    a.m[r][k] = s * apk + c * ark;
                }
                for (int k = 0; k < 3; ++k) {
                    const double qkp = q[k][p], qkr = q[k][r];
                    q[k][p] = c * qkp - s * qkr;
                    q[k][r] = s * qkp + c * qkr;
                }
            }
    }
    int order[3] = {0, 1, 2};
    std::sort(order, order + 3, [&](int x, int y) { return a.m[x][x] < a.m[y][y]; });
    for (int i = 0; i < 3; ++i) {
        w[i] = a.m[order[i]][order[i]];
        v[i] = unit({q[0][order[i]], q[1][order[i]], q[2][order[i]]});
    }
}

// ---------------------------------------------------------------- models

struct Model {
    MeshSurfaceKind kind = MeshSurfaceKind::Plane;
    Vec origin{0, 0, 0};
    Vec axis{0, 0, 1};
    double radius = 0.0;
    double halfAngle = 0.0;
};

Vec radialOf(const Model& m, const Vec& p, double* h = nullptr, double* r = nullptr) {
    const Vec d = sub(p, m.origin);
    const double hh = dot(d, m.axis);
    const Vec rad = sub(d, mul(m.axis, hh));
    const double rr = norm(rad);
    if (h) *h = hh;
    if (r) *r = rr;
    if (rr > 1.0e-12) return mul(rad, 1.0 / rr);
    // On the axis: any direction perpendicular to it.
    const Vec t = std::abs(m.axis[0]) < 0.9 ? Vec{1, 0, 0} : Vec{0, 1, 0};
    return unit(cross(m.axis, t));
}

double distanceTo(const Model& m, const Vec& p) {
    switch (m.kind) {
        case MeshSurfaceKind::Plane: return std::abs(dot(sub(p, m.origin), m.axis));
        case MeshSurfaceKind::Cylinder: {
            double h, r;
            radialOf(m, p, &h, &r);
            return std::abs(r - m.radius);
        }
        case MeshSurfaceKind::Sphere: return std::abs(norm(sub(p, m.origin)) - m.radius);
        case MeshSurfaceKind::Cone: {
            double h, r;
            radialOf(m, p, &h, &r);
            return std::abs(r * std::cos(m.halfAngle) - h * std::sin(m.halfAngle));
        }
    }
    return 0.0;
}

// Unit normal of the surface at the point (its sign is not defined).
Vec normalAt(const Model& m, const Vec& p) {
    switch (m.kind) {
        case MeshSurfaceKind::Plane: return m.axis;
        case MeshSurfaceKind::Cylinder: return radialOf(m, p);
        case MeshSurfaceKind::Sphere: {
            const Vec d = sub(p, m.origin);
            return norm(d) > 1.0e-12 ? unit(d) : Vec{0, 0, 1};
        }
        case MeshSurfaceKind::Cone:
            return unit(sub(mul(radialOf(m, p), std::cos(m.halfAngle)), mul(m.axis, std::sin(m.halfAngle))));
    }
    return m.axis;
}

struct Facets {
    const TriangleMesh& mesh;
    std::vector<Vec> normal;
    std::vector<double> area;
    std::vector<Vec> centroid;
    std::vector<std::vector<std::uint32_t>> neighbours;
    double diagonal = 0.0;

    explicit Facets(const TriangleMesh& m) : mesh(m) {
        const std::size_t n = m.triangles.size();
        normal.resize(n);
        area.resize(n);
        centroid.resize(n);
        neighbours.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto& t = m.triangles[i];
            const Vec c = cross(sub(m.vertices[t[1]], m.vertices[t[0]]), sub(m.vertices[t[2]], m.vertices[t[0]]));
            area[i] = 0.5 * norm(c);
            normal[i] = area[i] > 0.0 ? mul(c, 1.0 / (2.0 * area[i])) : Vec{0, 0, 1};
            centroid[i] = mul(add(add(m.vertices[t[0]], m.vertices[t[1]]), m.vertices[t[2]]), 1.0 / 3.0);
        }
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>> edges;
        for (std::size_t i = 0; i < n; ++i)
            for (int k = 0; k < 3; ++k) {
                const auto a = m.triangles[i][k], b = m.triangles[i][(k + 1) % 3];
                edges[{std::min(a, b), std::max(a, b)}].push_back(static_cast<std::uint32_t>(i));
            }
        for (const auto& [key, list] : edges)
            for (std::uint32_t x : list)
                for (std::uint32_t y : list)
                    if (x != y) neighbours[x].push_back(y);
        Vec lo = m.vertices.at(0), hi = lo;
        for (const auto& v : m.vertices)
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], v[k]);
                hi[k] = std::max(hi[k], v[k]);
            }
        diagonal = norm(sub(hi, lo));
    }
};

struct Context {
    const Facets& f;
    double tol;
    double cosAngle;
};

bool inlier(const Context& c, const Model& m, std::uint32_t t) {
    const auto& tri = c.f.mesh.triangles[t];
    for (int k = 0; k < 3; ++k)
        if (distanceTo(m, c.f.mesh.vertices[tri[k]]) > c.tol) return false;
    return std::abs(dot(c.f.normal[t], normalAt(m, c.f.centroid[t]))) >= c.cosAngle;
}

// ---------------------------------------------------------------- fitting

struct Sample {
    std::vector<Vec> points;   // vertices (with repeats)
    std::vector<Vec> normals;  // per facet
    std::vector<Vec> centres;  // per facet
    std::vector<double> weights;
};

Sample sampleOf(const Facets& f, const std::vector<std::uint32_t>& tris) {
    Sample s;
    for (std::uint32_t t : tris) {
        for (int k = 0; k < 3; ++k) s.points.push_back(f.mesh.vertices[f.mesh.triangles[t][k]]);
        s.normals.push_back(f.normal[t]);
        s.centres.push_back(f.centroid[t]);
        s.weights.push_back(f.area[t]);
    }
    return s;
}

Vec meanOf(const std::vector<Vec>& pts) {
    Vec m{0, 0, 0};
    for (const auto& p : pts) m = add(m, p);
    return mul(m, 1.0 / static_cast<double>(pts.size()));
}

// Solves the n x n system (n <= 4) by Gaussian elimination with pivoting; false when singular.
bool solve(double a[4][5], int n, double x[4]) {
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r)
            if (std::abs(a[r][c]) > std::abs(a[piv][c])) piv = r;
        if (std::abs(a[piv][c]) < 1.0e-14) return false;
        for (int k = 0; k <= n; ++k) std::swap(a[c][k], a[piv][k]);
        for (int r = 0; r < n; ++r) {
            if (r == c) continue;
            const double q = a[r][c] / a[c][c];
            for (int k = c; k <= n; ++k) a[r][k] -= q * a[c][k];
        }
    }
    for (int i = 0; i < n; ++i) x[i] = a[i][n] / a[i][i];
    return true;
}

bool fitPlane(const Sample& s, Model& out) {
    const Vec m = meanOf(s.points);
    Mat3 cov;
    for (const auto& p : s.points) cov.addOuter(sub(p, m), 1.0);
    double w[3];
    Vec v[3];
    eigen3(cov, w, v);
    Vec n = v[0];
    Vec facing{0, 0, 0};
    for (std::size_t i = 0; i < s.normals.size(); ++i) facing = add(facing, mul(s.normals[i], s.weights[i]));
    if (dot(n, facing) < 0.0) n = mul(n, -1.0);
    out = Model{MeshSurfaceKind::Plane, m, n, 0.0, 0.0};
    return true;
}

bool fitCylinder(const Sample& s, double diagonal, Model& out) {
    Mat3 nn;
    for (std::size_t i = 0; i < s.normals.size(); ++i) nn.addOuter(s.normals[i], s.weights[i]);
    double w[3];
    Vec v[3];
    eigen3(nn, w, v);
    const double total = nn.trace();
    if (!(total > 0.0) || w[0] / total > 0.02 || w[1] / total < 0.01) return false;
    const Vec axis = v[0];
    const Vec e1 = v[1], e2 = v[2];  // perpendicular to the axis
    const Vec m = meanOf(s.points);
    // Algebraic circle fit (Kasa) in the plane perpendicular to the axis, in coordinates centred at m.
    double a[4][5] = {};
    for (const auto& p : s.points) {
        const Vec d = sub(p, m);
        const double x = dot(d, e1), y = dot(d, e2), z = x * x + y * y;
        const double row[3] = {x, y, 1.0};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) a[i][j] += row[i] * row[j];
            a[i][3] += row[i] * (-z);
        }
    }
    // The unknowns are D, E, F in x^2 + y^2 + D x + E y + F = 0; the right-hand side sits in column 3.
    double sys[4][5] = {};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) sys[i][j] = a[i][j];
        sys[i][3] = a[i][3];
    }
    double sol[4];
    if (!solve(sys, 3, sol)) return false;
    const double cx = -0.5 * sol[0], cy = -0.5 * sol[1];
    const double r2 = cx * cx + cy * cy - sol[2];
    if (!(r2 > 0.0)) return false;
    const double r = std::sqrt(r2);
    if (!std::isfinite(r) || r > 50.0 * diagonal) return false;
    out = Model{MeshSurfaceKind::Cylinder, add(m, add(mul(e1, cx), mul(e2, cy))), axis, r, 0.0};
    return true;
}

bool fitSphere(const Sample& s, double diagonal, Model& out) {
    const Vec m = meanOf(s.points);
    // |p|^2 = 2 c.p + k  (p centred at m): unknowns cx, cy, cz, k.
    double a[4][5] = {};
    for (const auto& p : s.points) {
        const Vec d = sub(p, m);
        const double row[4] = {d[0], d[1], d[2], 1.0};
        const double rhs = dot(d, d);
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) a[i][j] += row[i] * row[j];
            a[i][4] += row[i] * rhs;
        }
    }
    // c = x/2 in the model |d|^2 - 2 c.d - k = 0 -> unknown vector (2c, k) solves a * u = rhs with u = (2c_x, 2c_y, 2c_z, k).
    double sol[4];
    if (!solve(a, 4, sol)) return false;
    const Vec c = {0.5 * sol[0], 0.5 * sol[1], 0.5 * sol[2]};
    const double r2 = sol[3] + dot(c, c);
    if (!(r2 > 0.0)) return false;
    const double r = std::sqrt(r2);
    if (!std::isfinite(r) || r > 50.0 * diagonal) return false;
    out = Model{MeshSurfaceKind::Sphere, add(m, c), {0, 0, 1}, r, 0.0};
    return true;
}

bool fitCone(const Sample& s, Model& out) {
    double wsum = 0.0;
    Vec mean{0, 0, 0};
    for (std::size_t i = 0; i < s.normals.size(); ++i) {
        mean = add(mean, mul(s.normals[i], s.weights[i]));
        wsum += s.weights[i];
    }
    if (!(wsum > 0.0)) return false;
    mean = mul(mean, 1.0 / wsum);
    Mat3 cov;
    for (std::size_t i = 0; i < s.normals.size(); ++i) cov.addOuter(sub(s.normals[i], mean), s.weights[i]);
    double w[3];
    Vec v[3];
    eigen3(cov, w, v);
    const double total = cov.trace();
    if (!(total > 0.0) || w[0] / total > 0.02 || w[1] / total < 0.01) return false;
    Vec axis = v[0];
    const double k = dot(mean, axis);
    const double sinA = std::abs(k);
    if (sinA < 0.02 || sinA > 0.9995) return false;  // a cylinder (handled apart) or a plane
    // Apex: the tangent planes of the facets meet there: sum w n n^T P = sum w n (n . X).
    Mat3 nn;
    Vec rhs{0, 0, 0};
    for (std::size_t i = 0; i < s.normals.size(); ++i) {
        nn.addOuter(s.normals[i], s.weights[i]);
        rhs = add(rhs, mul(s.normals[i], s.weights[i] * dot(s.normals[i], s.centres[i])));
    }
    double e[3];
    Vec ev[3];
    eigen3(nn, e, ev);
    if (e[0] / nn.trace() < 1.0e-4) return false;
    Vec apex{0, 0, 0};
    for (int i = 0; i < 3; ++i) apex = add(apex, mul(ev[i], dot(ev[i], rhs) / e[i]));
    // The axis points from the apex into the surface.
    Vec towards{0, 0, 0};
    for (const auto& p : s.points) towards = add(towards, sub(p, apex));
    if (dot(towards, axis) < 0.0) axis = mul(axis, -1.0);
    out = Model{MeshSurfaceKind::Cone, apex, axis, 0.0, std::asin(sinA)};
    return true;
}

bool fitModel(MeshSurfaceKind kind, const Sample& s, double diagonal, Model& out) {
    if (s.points.size() < 3) return false;
    switch (kind) {
        case MeshSurfaceKind::Plane: return fitPlane(s, out);
        case MeshSurfaceKind::Cylinder: return fitCylinder(s, diagonal, out);
        case MeshSurfaceKind::Sphere: return fitSphere(s, diagonal, out);
        case MeshSurfaceKind::Cone: return fitCone(s, out);
    }
    return false;
}

// ---------------------------------------------------------------- RANSAC

std::vector<std::uint32_t> grow(const Context& c, const Model& m, std::uint32_t seed, const std::vector<char>& taken,
                                std::vector<std::uint32_t>& stamp, std::uint32_t mark) {
    std::vector<std::uint32_t> region;
    if (taken[seed] || !inlier(c, m, seed)) return region;
    std::deque<std::uint32_t> queue{seed};
    stamp[seed] = mark;
    while (!queue.empty()) {
        const std::uint32_t t = queue.front();
        queue.pop_front();
        region.push_back(t);
        for (std::uint32_t u : c.f.neighbours[t]) {
            if (taken[u] || stamp[u] == mark) continue;
            stamp[u] = mark;
            if (inlier(c, m, u)) queue.push_back(u);
        }
    }
    return region;
}

std::vector<std::uint32_t> patchAround(const Facets& f, std::uint32_t seed, const std::vector<char>& taken, std::size_t count) {
    std::vector<std::uint32_t> patch;
    std::vector<char> seen(f.mesh.triangles.size(), 0);
    std::deque<std::uint32_t> queue{seed};
    seen[seed] = 1;
    while (!queue.empty() && patch.size() < count) {
        const std::uint32_t t = queue.front();
        queue.pop_front();
        patch.push_back(t);
        for (std::uint32_t u : f.neighbours[t])
            if (!taken[u] && !seen[u] && dot(f.normal[t], f.normal[u]) >= 0.8) {  // not across a sharp edge (37 degrees)
                seen[u] = 1;
                queue.push_back(u);
            }
    }
    return patch;
}

double areaOf(const Facets& f, const std::vector<std::uint32_t>& tris) {
    double a = 0.0;
    for (std::uint32_t t : tris) a += f.area[t];
    return a;
}

double biasOf(MeshSurfaceKind k) {
    switch (k) {
        case MeshSurfaceKind::Plane: return 1.02;
        case MeshSurfaceKind::Cylinder: return 1.01;
        case MeshSurfaceKind::Cone: return 1.0;
        case MeshSurfaceKind::Sphere: return 1.0;
    }
    return 1.0;
}

struct Candidate {
    Model model;
    std::vector<std::uint32_t> tris;
    double score = 0.0;
};

// Largest extent of the facet normals of a region, in degrees (a flat patch has none).
double normalSpread(const Facets& f, const std::vector<std::uint32_t>& tris) {
    double widest = 1.0;
    const Vec n0 = f.normal[tris.front()];
    for (std::uint32_t t : tris) widest = std::min(widest, dot(n0, f.normal[t]));
    return std::acos(std::max(-1.0, widest)) * 180.0 / kPi;
}

}  // namespace

Result<MeshSegmentation> segmentMesh(const TriangleMesh& mesh, const MeshSegmentParams& params) {
    using R = Result<MeshSegmentation>;
    if (mesh.triangles.empty()) return R::failure(ErrorCode::InvalidInput, "segment mesh: the mesh has no triangle");
    for (const auto& t : mesh.triangles)
        for (int k = 0; k < 3; ++k)
            if (t[k] >= mesh.vertices.size()) return R::failure(ErrorCode::InvalidInput, "segment mesh: a triangle index is out of range");
    if (!std::isfinite(params.tolerance) || params.tolerance < 0.0)
        return R::failure(ErrorCode::InvalidInput, "segment mesh: the tolerance must not be negative");
    if (!(params.angleDegrees > 0.0) || !(params.angleDegrees < 90.0))
        return R::failure(ErrorCode::InvalidInput, "segment mesh: the angle must be between 0 and 90 degrees");

    const Facets f(mesh);
    const Context ctx{f, params.tolerance > 0.0 ? params.tolerance : std::max(1.0e-9, 2.0e-3 * f.diagonal),
                      std::cos(params.angleDegrees * kPi / 180.0)};
    const std::size_t n = mesh.triangles.size();
    std::vector<char> taken(n, 0);
    for (std::size_t i = 0; i < n; ++i)
        if (!(f.area[i] > 1.0e-12 * f.diagonal * f.diagonal)) taken[i] = 1;  // degenerate facets stay out
    std::vector<std::uint32_t> stamp(n, 0);
    std::uint32_t mark = 0;

    std::vector<MeshSurfaceKind> kinds;
    if (params.planes) kinds.push_back(MeshSurfaceKind::Plane);
    if (params.cylinders) kinds.push_back(MeshSurfaceKind::Cylinder);
    if (params.cones) kinds.push_back(MeshSurfaceKind::Cone);
    if (params.spheres) kinds.push_back(MeshSurfaceKind::Sphere);

    MeshSegmentation seg;
    seg.tolerance = ctx.tol;
    seg.triangleRegion.assign(n, -1);
    std::uint64_t rng = 0x9E3779B97F4A7C15ull;  // fixed seed: the result is deterministic
    auto next = [&rng]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return rng;
    };

    std::size_t seeds = 40;
    for (int round = 0; round < 4 && seg.regions.size() < 512;) {
        std::vector<std::uint32_t> pool;
        for (std::uint32_t i = 0; i < n; ++i)
            if (!taken[i]) pool.push_back(i);
        const std::size_t minNeeded = std::min(params.minPlaneTriangles, params.minCurvedTriangles);
        if (pool.size() < std::max<std::size_t>(minNeeded, 1)) break;
        // Seeds: the largest facet and random ones.
        std::vector<std::uint32_t> picks;
        picks.push_back(*std::max_element(pool.begin(), pool.end(), [&](auto a, auto b) { return f.area[a] < f.area[b]; }));
        for (std::size_t i = 0; i < std::min(seeds, pool.size()); ++i) picks.push_back(pool[next() % pool.size()]);

        Candidate best;
        for (std::uint32_t seed : picks) {
          for (std::size_t patchSize : {std::size_t{16}, std::size_t{5}}) {
            const auto patch = patchAround(f, seed, taken, patchSize);
            const Sample sample = sampleOf(f, patch);
            for (MeshSurfaceKind kind : kinds) {
                Model m;
                if (!fitModel(kind, sample, f.diagonal, m)) continue;
                auto region = grow(ctx, m, seed, taken, stamp, ++mark);
                for (int pass = 0; pass < 2 && region.size() >= 3; ++pass) {
                    Model refit;
                    if (!fitModel(kind, sampleOf(f, region), f.diagonal, refit)) break;
                    auto again = grow(ctx, refit, seed, taken, stamp, ++mark);
                    if (again.size() < region.size()) break;
                    m = refit;
                    region = std::move(again);
                }
                if (region.empty()) continue;
                const std::size_t need = kind == MeshSurfaceKind::Plane ? params.minPlaneTriangles : params.minCurvedTriangles;
                if (region.size() < need) continue;
                if (kind != MeshSurfaceKind::Plane && normalSpread(f, region) < 8.0) continue;  // a flat patch
                const double score = areaOf(f, region) * biasOf(kind);
                if (score > best.score) best = Candidate{m, std::move(region), score};
            }
          }
        }
        if (best.tris.empty()) {
            ++round;
            seeds *= 2;
            continue;
        }
        round = 0;
        MeshRegion r;
        r.kind = best.model.kind;
        r.origin = best.model.origin;
        r.axis = best.model.axis;
        r.radius = best.model.radius;
        r.halfAngle = best.model.halfAngle;
        r.triangles = std::move(best.tris);
        std::sort(r.triangles.begin(), r.triangles.end());
        r.area = areaOf(f, r.triangles);
        double sq = 0.0;
        std::size_t cnt = 0;
        for (std::uint32_t t : r.triangles) {
            taken[t] = 1;
            seg.triangleRegion[t] = static_cast<std::int32_t>(seg.regions.size());
            for (int k = 0; k < 3; ++k) {
                const double d = distanceTo(best.model, mesh.vertices[mesh.triangles[t][k]]);
                r.maxError = std::max(r.maxError, d);
                sq += d * d;
                ++cnt;
            }
        }
        r.rmsError = std::sqrt(sq / static_cast<double>(cnt));
        seg.regions.push_back(std::move(r));
    }
    // Largest first.
    std::vector<std::size_t> order(seg.regions.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return seg.regions[a].area > seg.regions[b].area; });
    std::vector<MeshRegion> sorted;
    std::vector<std::int32_t> newIndex(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        newIndex[order[i]] = static_cast<std::int32_t>(i);
        sorted.push_back(std::move(seg.regions[order[i]]));
    }
    seg.regions = std::move(sorted);
    seg.facets = 0;
    for (auto& r : seg.triangleRegion) {
        if (r >= 0) r = newIndex[static_cast<std::size_t>(r)];
        else ++seg.facets;
    }
    return seg;
}

// ---------------------------------------------------------------- analytic faces

namespace {

Model modelOf(const MeshRegion& r) { return Model{r.kind, r.origin, r.axis, r.radius, r.halfAngle}; }

gp_Pnt pnt(const Vec& v) { return gp_Pnt(v[0], v[1], v[2]); }
gp_Dir dir(const Vec& v) { return gp_Dir(v[0], v[1], v[2]); }

// Boundary loops of a region: vertex index sequences following the facet direction (the region lies to the left).
// Empty result with `open` set when an outline does not close.
std::vector<std::vector<std::uint32_t>> loopsOf(const TriangleMesh& mesh, const MeshRegion& region, bool& open) {
    open = false;
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> count;
    for (std::uint32_t t : region.triangles)
        for (int k = 0; k < 3; ++k) {
            const auto a = mesh.triangles[t][k], b = mesh.triangles[t][(k + 1) % 3];
            ++count[{std::min(a, b), std::max(a, b)}];
        }
    std::map<std::uint32_t, std::vector<std::uint32_t>> out;
    for (std::uint32_t t : region.triangles)
        for (int k = 0; k < 3; ++k) {
            const auto a = mesh.triangles[t][k], b = mesh.triangles[t][(k + 1) % 3];
            if (count[{std::min(a, b), std::max(a, b)}] == 1) out[a].push_back(b);
        }
    std::vector<std::vector<std::uint32_t>> loops;
    while (!out.empty()) {
        const std::uint32_t start = out.begin()->first;
        std::vector<std::uint32_t> loop;
        std::uint32_t cur = start;
        for (;;) {
            auto at = out.find(cur);
            if (at == out.end()) {
                open = true;
                return {};
            }
            loop.push_back(cur);
            const std::uint32_t nxt = at->second.back();
            at->second.pop_back();
            if (at->second.empty()) out.erase(at);
            cur = nxt;
            if (cur == start) break;
        }
        if (loop.size() < 3) {
            open = true;
            return {};
        }
        loops.push_back(std::move(loop));
    }
    return loops;
}

TopoDS_Wire wireOf(const TriangleMesh& mesh, const std::vector<std::uint32_t>& loop) {
    BRepBuilderAPI_MakePolygon poly;
    for (std::uint32_t v : loop) poly.Add(pnt(mesh.vertices[v]));
    poly.Close();
    return poly.Wire();
}

double loopArea(const TriangleMesh& mesh, const std::vector<std::uint32_t>& loop, const Vec& axis) {
    Vec sum{0, 0, 0};
    for (std::size_t i = 0; i < loop.size(); ++i)
        sum = add(sum, cross(mesh.vertices[loop[i]], mesh.vertices[loop[(i + 1) % loop.size()]]));
    return 0.5 * dot(sum, axis);
}

bool validFace(const TopoDS_Face& f) {
    try {
        return !f.IsNull() && BRepCheck_Analyzer(f).IsValid();
    } catch (const Standard_Failure&) {
        return false;
    }
}

// The analytic face of a region, or a null face (reason in `why`).
TopoDS_Face analyticFace(const TriangleMesh& mesh, const Facets& facets, const MeshRegion& region, double tol, std::string& why) {
    const Model model = modelOf(region);
    bool open = false;
    const auto loops = loopsOf(mesh, region, open);
    if (open) {
        why = "the outline of the region does not close";
        return {};
    }
    try {
        TopoDS_Face face;
        if (region.kind == MeshSurfaceKind::Plane) {
            if (loops.empty()) {
                why = "a plane region without an outline";
                return {};
            }
            std::size_t outer = 0;
            for (std::size_t i = 1; i < loops.size(); ++i)
                if (loopArea(mesh, loops[i], region.axis) > loopArea(mesh, loops[outer], region.axis)) outer = i;
            BRepBuilderAPI_MakeFace mf(gp_Pln(pnt(region.origin), dir(region.axis)), wireOf(mesh, loops[outer]), true);
            for (std::size_t i = 0; i < loops.size(); ++i)
                if (i != outer) mf.Add(wireOf(mesh, loops[i]));
            if (!mf.IsDone()) {
                why = "the plane face could not be made";
                return {};
            }
            face = mf.Face();
            ShapeFix_Face fix(face);
            fix.Perform();
            face = fix.Face();
            if (!validFace(face)) {
                why = "the plane face is not valid";
                return {};
            }
            return face;
        }
        opencascade::handle<Geom_Surface> surface;
        const gp_Ax3 ax(pnt(region.origin), dir(region.axis));
        if (region.kind == MeshSurfaceKind::Cylinder) surface = new Geom_CylindricalSurface(ax, region.radius);
        else if (region.kind == MeshSurfaceKind::Sphere) surface = new Geom_SphericalSurface(ax, region.radius);
        else surface = new Geom_ConicalSurface(ax, region.halfAngle, 0.0);
        if (loops.empty()) {
            if (region.kind != MeshSurfaceKind::Sphere) {
                why = "a region without an outline that is not a sphere";
                return {};
            }
            BRepBuilderAPI_MakeFace mf(surface, 0.0, 2.0 * kPi, -0.5 * kPi, 0.5 * kPi, 1.0e-7);
            if (!mf.IsDone()) {
                why = "the sphere face could not be made";
                return {};
            }
            face = mf.Face();
        } else {
            BRep_Builder bb;
            bb.MakeFace(face, surface, 1.0e-7);
            for (const auto& loop : loops) bb.Add(face, wireOf(mesh, loop));
            ShapeFix_Face fix(face);
            fix.SetPrecision(tol);
            fix.SetMaxTolerance(std::max(tol * 4.0, 1.0e-3 * facets.diagonal));
            fix.Perform();
            face = fix.Face();
        }
        if (!validFace(face)) {
            why = "the face on the fitted surface is not valid";
            return {};
        }
        // The face must look the way the facets do.
        double ub0, ub1, vb0, vb1;
        BRepTools::UVBounds(face, ub0, ub1, vb0, vb1);
        BRepGProp_Face gf(face);
        gp_Pnt p;
        gp_Vec nv;
        gf.Normal(0.5 * (ub0 + ub1), 0.5 * (vb0 + vb1), p, nv);
        double facing = 0.0;
        for (std::uint32_t t : region.triangles) facing += facets.area[t] * dot(facets.normal[t], normalAt(model, facets.centroid[t]));
        const double side = dot({nv.X(), nv.Y(), nv.Z()}, normalAt(model, {p.X(), p.Y(), p.Z()}));
        if (facing * side < 0.0) face.Reverse();
        return face;
    } catch (const Standard_Failure& e) {
        why = std::string("OCCT: ") + e.what();
        return {};
    }
}

}  // namespace

Result<MeshFit> fitMeshSurfaces(const TriangleMesh& mesh, const MeshSegmentParams& segment, const MeshToBodyParams& bodyParams) {
    using R = Result<MeshFit>;
    auto seg = segmentMesh(mesh, segment);
    if (!seg) return R::failure(seg.error().code, seg.error().message);
    const Facets facets(mesh);
    const double diag = facets.diagonal;
    const double sewTol = bodyParams.sewTolerance > 0.0 ? bodyParams.sewTolerance : std::max(1.0e-7, diag * 1.0e-7);
    const bool meshClosed = kernel::meshProperties(mesh).closed;
    const double meshVol = std::abs(meshVolumeOf(mesh));

    MeshFit fit;
    fit.segmentation = std::move(seg).value();
    auto& regions = fit.segmentation.regions;
    std::vector<char> wanted(regions.size(), 1);

    // Attempt 1: every region that gives a face; attempt 2: planes only; attempt 3: facets only.
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::vector<TopoDS_Face> faces;
        std::vector<char> built(regions.size(), 0);
        std::vector<std::string> warnings;
        std::vector<char> covered(mesh.triangles.size(), 0);
        for (std::size_t i = 0; i < regions.size(); ++i) {
            if (attempt == 2 || (attempt == 1 && regions[i].kind != MeshSurfaceKind::Plane)) continue;
            std::string why;
            const TopoDS_Face face = analyticFace(mesh, facets, regions[i], std::max(fit.segmentation.tolerance, sewTol), why);
            if (face.IsNull()) {
                warnings.push_back(std::string("region ") + std::to_string(i) + " (" + toString(regions[i].kind) + ") stays facets: " + why);
                continue;
            }
            faces.push_back(face);
            built[i] = 1;
            for (std::uint32_t t : regions[i].triangles) covered[t] = 1;
        }
        std::size_t skipped = 0;
        for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
            if (covered[t]) continue;
            const TopoDS_Face tf = triangleFace(mesh, t, diag);
            if (tf.IsNull()) ++skipped;
            else faces.push_back(tf);
        }
        auto body = finishBody(faces, std::max(sewTol, attempt == 0 ? 2.0 * fit.segmentation.tolerance : sewTol), diag, bodyParams.unify,
                               mesh.triangles.size() - skipped, skipped);
        bool ok = body && isValidShape(body.value().shape);
        if (ok && meshClosed) {
            ok = body.value().info.closed;
            if (ok) {
                const double v = shapeVolume(body.value().shape);
                ok = meshVol > 0.0 && std::abs(v - meshVol) <= 0.08 * meshVol;
            }
        }
        if (ok || attempt == 2) {
            if (!body) return R::failure(body.error().code, body.error().message);
            fit.body = std::move(body).value();
            for (std::size_t i = 0; i < regions.size(); ++i) regions[i].built = built[i] != 0;
            fit.warnings = std::move(warnings);
            if (attempt == 1) fit.warnings.push_back("the curved faces made the result invalid or unclosed: only planar regions became faces");
            if (attempt == 2 && !ok) fit.warnings.push_back("regions give no valid body: the result is the facets");
            return fit;
        }
    }
    return R::failure(ErrorCode::OperationFailed, "fit mesh surfaces: no body could be built");
}

}  // namespace bendcore::modeling
