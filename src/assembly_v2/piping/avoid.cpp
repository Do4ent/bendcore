// Obstacle avoidance of a pipeline (docs/assembly/PIPING.md): A* on a rectilinear grid between the ends of
// the port straights. The obstacles are the boxes of the components; straight runs and the rounded corners
// keep the margin from them.

#include <bendcore/assembly_v2/piping.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <queue>
#include <utility>

namespace bendcore::assembly_v2::piping {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kEps = 1e-6;
constexpr std::size_t kMaxNodes = 200000;
constexpr int kArcSamples = 16;

Error fail(const std::string& message) { return Error{ErrorCode::InvalidInput, message}; }

// Directions 0..5: +X, -X, +Y, -Y, +Z, -Z.
Vec3 axisDirection(int d) {
    Vec3 v = Vec3::Zero();
    v[d / 2] = d % 2 ? -1.0 : 1.0;
    return v;
}

double distanceToBox(const Vec3& p, const Box3& b) {
    return (b.lo - p).cwiseMax(p - b.hi).cwiseMax(Vec3::Zero()).norm();
}

struct Grid {
    std::array<std::vector<double>, 3> line;
    std::array<int, 3> n{1, 1, 1};
    std::size_t size() const { return static_cast<std::size_t>(n[0]) * n[1] * n[2]; }
    std::size_t index(const std::array<int, 3>& c) const {
        return (static_cast<std::size_t>(c[2]) * n[1] + c[1]) * n[0] + c[0];
    }
    std::array<int, 3> cell(std::size_t i) const {
        return {static_cast<int>(i % n[0]), static_cast<int>(i / n[0] % n[1]), static_cast<int>(i / n[0] / n[1])};
    }
    Vec3 point(const std::array<int, 3>& c) const { return {line[0][c[0]], line[1][c[1]], line[2][c[2]]}; }
};

// The arc of radius R that turns from `u` into `v` at `corner` keeps the margin from every box.
bool arcClear(const Vec3& corner, const Vec3& u, const Vec3& v, double R, double margin, const std::vector<Box3>& boxes) {
    const double angle = std::atan2(u.cross(v).norm(), u.dot(v));
    if (angle < kEps || R <= 0) return true;
    const Vec3 start = corner - u * (R * std::tan(angle / 2)), n = (v - u * u.dot(v)).normalized();
    for (int k = 0; k <= kArcSamples; ++k) {
        const double a = angle * k / kArcSamples;
        const Vec3 p = start + u * (R * std::sin(a)) + n * (R * (1 - std::cos(a)));
        for (const Box3& b : boxes)
            if (distanceToBox(p, b) < margin - kEps) return false;
    }
    return true;
}

}  // namespace

Result<std::vector<Vec3>> findPath(const PathQuery& q, const std::vector<Box3>& boxes) {
    if (!(q.step >= 1) || q.margin < 0 || q.bendRadius < 0 || !q.from.allFinite() || !q.to.allFinite())
        return fail("obstacle avoidance: bad grid step, margin or bend radius");
    const Vec3 first = q.fromDirection.normalized(), last = q.toDirection.normalized();
    std::vector<Box3> grown;
    for (const Box3& b : boxes) grown.push_back({b.lo - Vec3::Constant(q.margin), b.hi + Vec3::Constant(q.margin)});
    auto inside = [](const Vec3& p, const Box3& b) {
        return (p.array() > b.lo.array() + kEps).all() && (p.array() < b.hi.array() - kEps).all();
    };
    for (const Box3& b : grown)
        if (inside(q.from, b) || inside(q.to, b))
            return fail("a port straight ends inside the clearance zone of a component: make the straight longer");

    // The searched volume: the two ends and every zone reached from it, with room to go around.
    const double room = std::max(2 * q.step, 3 * q.bendRadius);
    Vec3 lo = q.from.cwiseMin(q.to), hi = q.from.cwiseMax(q.to);
    std::vector<bool> taken(grown.size(), false);
    for (bool grew = true; grew;) {
        grew = false;
        for (std::size_t i = 0; i < grown.size(); ++i) {
            const Box3& b = grown[i];
            if (taken[i] || (b.lo.array() > hi.array() + room).any() || (b.hi.array() < lo.array() - room).any()) continue;
            taken[i] = grew = true;
            lo = lo.cwiseMin(b.lo);
            hi = hi.cwiseMax(b.hi);
        }
    }
    lo -= Vec3::Constant(room);
    hi += Vec3::Constant(room);

    // Grid lines: multiples of the step from the start, and the coordinates of the target.
    Grid grid;
    double total = 1.0;
    for (int a = 0; a < 3; ++a) {
        const double k0 = std::floor((lo[a] - q.from[a]) / q.step), k1 = std::ceil((hi[a] - q.from[a]) / q.step);
        if (!(k1 - k0 < 100000.0)) return fail("obstacle avoidance: the grid is too large, increase the grid step");
        std::vector<double>& line = grid.line[a];
        for (double k = k0; k <= k1; ++k) line.push_back(q.from[a] + k * q.step);
        if (std::none_of(line.begin(), line.end(), [&](double x) { return std::abs(x - q.to[a]) < kEps; }))
            line.insert(std::upper_bound(line.begin(), line.end(), q.to[a]), q.to[a]);
        grid.n[a] = static_cast<int>(line.size());
        total *= static_cast<double>(line.size());
    }
    if (total > static_cast<double>(kMaxNodes))
        return fail("obstacle avoidance: the grid is too large, increase the grid step");

    // Blocked edges from a node towards +axis.
    std::vector<std::array<bool, 3>> blocked(grid.size(), {false, false, false});
    for (const Box3& b : grown)
        for (int a = 0; a < 3; ++a) {
            std::array<std::pair<int, int>, 3> range;
            for (int k = 0; k < 3; ++k) {
                const std::vector<double>& line = grid.line[k];
                // Along the edge axis: intervals that overlap the zone; across: lines strictly inside it.
                auto begin = std::upper_bound(line.begin(), line.end(), b.lo[k] + kEps) - line.begin();
                const auto end = std::lower_bound(line.begin(), line.end(), b.hi[k] - kEps) - line.begin();
                if (k == a) begin = std::max<std::ptrdiff_t>(begin - 1, 0);
                range[k] = {static_cast<int>(begin), static_cast<int>(end)};
            }
            for (int z = range[2].first; z < range[2].second; ++z)
                for (int y = range[1].first; y < range[1].second; ++y)
                    for (int x = range[0].first; x < range[0].second; ++x) blocked[grid.index({x, y, z})][a] = true;
        }

    auto find = [&](const Vec3& p) {
        std::array<int, 3> c{};
        for (int a = 0; a < 3; ++a)
            for (int i = 0; i < grid.n[a]; ++i)
                if (std::abs(grid.line[a][i] - p[a]) < std::abs(grid.line[a][c[a]] - p[a])) c[a] = i;
        return grid.index(c);
    };
    const std::size_t startNode = find(q.from), goalNode = find(q.to);
    // A state is a node and the direction of the segment that reached it; two more: the start and the goal.
    const std::size_t startState = grid.size() * 6, goalState = startState + 1;
    const double penalty = q.step * 1e-3, minRun = 2 * q.bendRadius;
    std::vector<double> cost(goalState + 1, -1.0);
    std::vector<std::size_t> parent(goalState + 1, startState);
    std::vector<bool> done(goalState + 1, false);
    using Entry = std::pair<double, std::size_t>;  // estimate, state: ties are broken by the state index
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
    auto relax = [&](std::size_t state, std::size_t from, double g, double rest) {
        if (done[state] || (cost[state] >= 0 && cost[state] <= g + 1e-9)) return;
        cost[state] = g;
        parent[state] = from;
        open.push({g + rest, state});
    };
    cost[startState] = 0;
    open.push({(q.to - q.from).cwiseAbs().sum(), startState});

    while (!open.empty()) {
        const std::size_t state = open.top().second;
        open.pop();
        if (done[state]) continue;
        done[state] = true;
        if (state == goalState) break;
        const bool start = state == startState;
        const std::size_t node = start ? startNode : state / 6;
        const std::array<int, 3> cell = grid.cell(node);
        const Vec3 here = grid.point(cell);
        const Vec3 heading = start ? first : axisDirection(static_cast<int>(state % 6));

        // Into the last port straight: straight on, or a turn of at most 90 degrees.
        if (node == goalNode && heading.dot(last) > -kEps) {
            const bool turn = heading.cross(last).norm() > kEps;
            if (!turn || (q.lead >= q.bendRadius * std::tan(std::acos(std::clamp(heading.dot(last), -1.0, 1.0)) / 2) - kEps &&
                          arcClear(here, heading, last, q.bendRadius, q.margin, boxes)))
                relax(goalState, state, cost[state] + (turn ? penalty : 0.0), 0.0);
        }
        for (int d = 0; d < 6; ++d) {
            const Vec3 direction = axisDirection(d);
            const double along = heading.dot(direction);
            const bool straight = start && heading.cross(direction).norm() < kEps && along > 0;
            if (!straight) {
                if (start ? along < -kEps : std::abs(along) > kEps) continue;
                if (start && q.lead < q.bendRadius * std::tan(std::acos(std::clamp(along, -1.0, 1.0)) / 2) - kEps) continue;
                if (!arcClear(here, heading, direction, q.bendRadius, q.margin, boxes)) continue;
            }
            const int axis = d / 2, sign = d % 2 ? -1 : 1;
            std::array<int, 3> at = cell;
            while (at[axis] + sign >= 0 && at[axis] + sign < grid.n[axis]) {
                std::array<int, 3> next = at;
                next[axis] += sign;
                if (blocked[grid.index(sign > 0 ? at : next)][axis]) break;
                at = next;
                const Vec3 there = grid.point(at);
                const double run = (there - here).norm();
                if (straight ? run + q.lead < q.bendRadius - kEps : run < minRun - kEps) continue;
                relax(grid.index(at) * 6 + d, state, cost[state] + run + (straight ? 0.0 : penalty),
                      (q.to - there).cwiseAbs().sum());
            }
        }
    }
    if (!done[goalState]) return fail("no path around the components: increase the free space or reduce the clearance or the grid step");
    std::vector<Vec3> out;
    for (std::size_t state = parent[goalState];; state = parent[state]) {
        out.push_back(grid.point(grid.cell(state == startState ? startNode : state / 6)));
        if (state == startState) break;
    }
    std::reverse(out.begin(), out.end());
    out.front() = q.from;
    out.back() = q.to;
    return out;
}

}  // namespace bendcore::assembly_v2::piping
