// Level-2 sketch tools: regular polygon, automatic constraints, automatic dimensions
// (docs/modeling/SKETCH.md, "Эскиз уровня 2").

#include <bendcore/modeling/sketch_auto.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <stdexcept>

namespace bendcore::modeling {

namespace {

namespace s2 = sketch2d;
using K = BoundSketch::EntityKind;
using sketch2d::Id;
constexpr double kPi = std::numbers::pi;

template <typename T>
Result<T> fail(const std::string& message) {
    return Result<T>::failure(ErrorCode::InvalidInput, message);
}

Point2 P(const BoundSketch& s, Id p) {
    const auto q = s.sketch().point(p);
    return {q.x, q.y};
}
double dist(Point2 a, Point2 b) { return std::hypot(b.x - a.x, b.y - a.y); }

double sketchSize(const BoundSketch& s) {
    double m = 1.0;
    for (std::size_t i = 0; i < s.sketch().point_count(); ++i) {
        const Id id = static_cast<Id>(i);
        if (s.sketch().is_removed(s2::point_geo(id))) continue;
        const auto p = s.sketch().point(id);
        m = std::max({m, std::abs(p.x), std::abs(p.y)});
    }
    return m;
}

// Trial of one constraint: kept when the sketch still solves without conflicts and without
// more redundancy than before; otherwise removed and the points are put back.
class Trial {
public:
    explicit Trial(BoundSketch& bs) : bs_(bs) {
        base_ = bs.sketch().solve();
        baseRedundant_ = base_.redundant.size() + base_.partially_redundant.size();
    }
    const s2::Report& base() const { return base_; }

    // make() creates the constraint and returns its tag; it may throw.
    bool attempt(const std::function<Id()>& make, int requireDofDrop = 0) {
        s2::Sketch& s = bs_.sketch();
        std::vector<std::pair<Id, s2::Point2>> saved;
        for (std::size_t i = 0; i < s.point_count(); ++i) {
            const Id id = static_cast<Id>(i);
            if (s.is_removed(s2::point_geo(id)) || s.is_point_fixed(id)) continue;
            saved.emplace_back(id, s.point(id));
        }
        Id tag = 0;
        try {
            tag = make();
        } catch (const std::exception&) {
            return false;
        }
        s2::Report r;
        try {
            r = s.solve();
        } catch (const std::exception&) {
            s.remove_constraint(tag);
            restore(saved);
            return false;
        }
        const bool good = r.converged && r.conflicting.empty() &&
                          r.redundant.size() + r.partially_redundant.size() <= baseRedundant_ &&
                          (requireDofDrop == 0 || r.dof <= base_.dof - requireDofDrop);
        if (!good) {
            s.remove_constraint(tag);
            restore(saved);
            return false;
        }
        base_ = std::move(r);
        added_.push_back(tag);
        return true;
    }
    const std::vector<Id>& added() const { return added_; }

private:
    void restore(const std::vector<std::pair<Id, s2::Point2>>& saved) {
        for (const auto& [id, p] : saved) bs_.sketch().set_point(id, p.x, p.y);
        // The solver state is rebuilt from the restored points at the next solve.
    }
    BoundSketch& bs_;
    s2::Report base_;
    std::size_t baseRedundant_ = 0;
    std::vector<Id> added_;
};

void finish(BoundSketch& bs, const Trial& t, AutoConstrainResult& out) {
    out.constraints = t.added();
    std::map<std::string, int> counts;
    std::vector<std::string> order;
    for (Id tag : t.added()) {
        const std::string name = s2::to_string(bs.sketch().constraint(tag).kind);
        if (!counts.count(name)) order.push_back(name);
        ++counts[name];
    }
    for (const auto& n : order) out.kinds.emplace_back(n, counts[n]);
    const s2::Report r = bs.sketch().solve();
    out.dof = r.dof;
    out.definition = s2::to_string(r.definition);
}

std::vector<const BoundSketch::Entity*> liveEntities(const BoundSketch& bs, const std::set<SketchEntityId>& exclude) {
    std::vector<const BoundSketch::Entity*> out;
    for (const auto& e : bs.entities()) {
        if (e.removed || exclude.count(e.id)) continue;
        out.push_back(&e);
    }
    return out;
}

}  // namespace

Result<SketchEditResult> addPolygon(BoundSketch& bs, const PolygonOptions& o) {
    using R = SketchEditResult;
    if (o.sides < 3 || o.sides > 256) return fail<R>("polygon: the number of sides must be 3..256, is " + std::to_string(o.sides));
    if (!(o.radius > 0) || !std::isfinite(o.radius)) return fail<R>("polygon: the radius must be positive");
    if (!std::isfinite(o.center.x) || !std::isfinite(o.center.y) || !std::isfinite(o.rotationDegrees)) {
        return fail<R>("polygon: the centre and the rotation must be finite");
    }
    s2::Sketch& s = bs.sketch();
    const int n = o.sides;
    const double a0 = o.rotationDegrees * kPi / 180.0;
    const bool inscribed = o.kind == PolygonKind::Inscribed;
    const double rv = inscribed ? o.radius : o.radius / std::cos(kPi / n);  // vertex radius
    SketchEditResult r;
    const Id centre = s.add_point(o.center.x, o.center.y);
    r.points.push_back(centre);
    const SketchEntityId circle = bs.addCircle(centre, o.radius, true);
    r.created.push_back(circle);
    std::vector<Id> v;
    for (int k = 0; k < n; ++k) {
        const double ang = inscribed ? a0 + 2 * kPi * k / n : a0 + (2.0 * k - 1.0) * kPi / n;
        v.push_back(s.add_point(o.center.x + rv * std::cos(ang), o.center.y + rv * std::sin(ang)));
        r.points.push_back(v.back());
    }
    std::vector<SketchEntityId> lines;
    for (int k = 0; k < n; ++k) {
        lines.push_back(bs.addLine(v[static_cast<std::size_t>(k)], v[static_cast<std::size_t>((k + 1) % n)]));
        r.created.push_back(lines.back());
    }
    if (o.constrain) {
        // Regular: all vertices on a circle about the centre and equal sides. A circumscribed
        // polygon has that circle as a second construction circle (equal sides tangent to a circle
        // alone give a rhombus for an even number of sides); the given circle then touches one
        // side, by symmetry all of them.
        SketchEntityId vertexCircle = circle;
        if (!inscribed) {
            vertexCircle = bs.addCircle(centre, rv, true);
            r.created.push_back(vertexCircle);
            r.constraints.push_back(s.constrain_tangent(bs.entity(lines[0]).geo, bs.entity(circle).geo));
        }
        const auto& ve = bs.entity(vertexCircle);
        for (int k = 0; k < n; ++k) r.constraints.push_back(s.constrain_point_on(v[static_cast<std::size_t>(k)], ve.geo));
        for (int k = 1; k < n; ++k) {
            r.constraints.push_back(s.constrain_equal_length(bs.entity(lines[0]).line, bs.entity(lines[static_cast<std::size_t>(k)]).line));
        }
    }
    return r;
}

Result<AutoConstrainResult> autoConstrain(BoundSketch& bs, const AutoConstrainOptions& opt) {
    using R = AutoConstrainResult;
    s2::Sketch& s = bs.sketch();
    const double size = sketchSize(bs);
    const double tol = opt.distanceTolerance > 0 ? opt.distanceTolerance : 1e-4 * size;
    const double angTol = opt.angleToleranceDegrees * kPi / 180.0;
    Trial trial(bs);
    if (!trial.base().converged || !trial.base().conflicting.empty()) {
        return fail<R>("auto-constrain: the sketch must be solved without conflicts first (status " + trial.base().status + ")");
    }
    const auto ents = liveEntities(bs, opt.excludeEntities);

    // Existing relations are not repeated: coincident points are one point already, and a
    // constraint kind between the same operands is skipped.
    std::set<std::tuple<int, int, int>> have;
    for (std::size_t c = 1; c <= s.constraint_count(); ++c) {
        const s2::ConstraintInfo& ci = s.constraint(static_cast<Id>(c));
        if (ci.removed) continue;
        have.insert({static_cast<int>(ci.kind), ci.a.id * 8 + static_cast<int>(ci.a.kind), ci.b.id * 8 + static_cast<int>(ci.b.kind)});
        have.insert({static_cast<int>(ci.kind), ci.b.id * 8 + static_cast<int>(ci.b.kind), ci.a.id * 8 + static_cast<int>(ci.a.kind)});
    }
    auto has = [&](s2::ConstraintKind k, s2::Geo a, s2::Geo b) {
        return have.count({static_cast<int>(k), a.id * 8 + static_cast<int>(a.kind), b.id * 8 + static_cast<int>(b.kind)}) > 0;
    };

    // 1. Coincident points (distinct points at the same place).
    std::vector<Id> pts;
    for (std::size_t i = 0; i < s.point_count(); ++i) {
        const Id id = static_cast<Id>(i);
        if (!s.is_removed(s2::point_geo(id)) && !opt.exclude.count(id)) pts.push_back(id);
    }
    for (std::size_t i = 0; i < pts.size(); ++i) {
        for (std::size_t j = i + 1; j < pts.size(); ++j) {
            if (dist(P(bs, pts[i]), P(bs, pts[j])) > tol) continue;
            if (s.is_point_fixed(pts[i]) && s.is_point_fixed(pts[j])) continue;
            const Id a = pts[i], b = pts[j];
            trial.attempt([&] { return s.constrain_coincident(a, b); });
        }
    }

    // 2. Lines: horizontal, vertical.
    std::vector<const BoundSketch::Entity*> lines, circles, arcs, others;
    for (const auto* e : ents) {
        if (e->kind == K::Line) lines.push_back(e);
        if (e->kind == K::Circle) circles.push_back(e);
        if (e->kind == K::Arc) arcs.push_back(e);
    }
    auto dir = [&](const BoundSketch::Entity* l) {
        const Point2 a = P(bs, l->start), b = P(bs, l->end);
        return Point2{b.x - a.x, b.y - a.y};
    };
    auto len = [&](const BoundSketch::Entity* l) { return std::hypot(dir(l).x, dir(l).y); };
    for (const auto* l : lines) {
        if (len(l) < tol) continue;
        const Point2 d = dir(l);
        const double ang = std::atan2(d.y, d.x);
        if (std::abs(std::sin(ang)) <= std::sin(angTol) && !has(s2::ConstraintKind::Horizontal, s2::point_geo(l->start), s2::point_geo(l->end))) {
            trial.attempt([&] { return s.constrain_horizontal(l->start, l->end); });
        } else if (std::abs(std::cos(ang)) <= std::sin(angTol) && !has(s2::ConstraintKind::Vertical, s2::point_geo(l->start), s2::point_geo(l->end))) {
            trial.attempt([&] { return s.constrain_vertical(l->start, l->end); });
        }
    }

    // 3. Pairs of lines: collinear / parallel / perpendicular, equal length.
    for (std::size_t i = 0; i < lines.size(); ++i) {
        for (std::size_t j = i + 1; j < lines.size(); ++j) {
            const auto *a = lines[i], *b = lines[j];
            if (len(a) < tol || len(b) < tol) continue;
            const Point2 da = dir(a), db = dir(b);
            const double c = (da.x * db.y - da.y * db.x) / (len(a) * len(b));
            const double d = (da.x * db.x + da.y * db.y) / (len(a) * len(b));
            const bool par = std::abs(c) <= std::sin(angTol);
            const bool perp = std::abs(d) <= std::sin(angTol);
            if (par) {
                const Point2 p = P(bs, a->start), q = P(bs, b->start);
                const double off = std::abs((q.x - p.x) * da.y - (q.y - p.y) * da.x) / len(a);
                if (off <= tol) {
                    trial.attempt([&] { return s.constrain_collinear(a->line, b->line); });
                } else if (!has(s2::ConstraintKind::Parallel, a->geo, b->geo)) {
                    trial.attempt([&] { return s.constrain_parallel(a->line, b->line); });
                }
            } else if (perp && !has(s2::ConstraintKind::Perpendicular, a->geo, b->geo)) {
                trial.attempt([&] { return s.constrain_perpendicular(a->line, b->line); });
            }
            if (std::abs(len(a) - len(b)) <= tol && !has(s2::ConstraintKind::Equal, a->geo, b->geo)) {
                trial.attempt([&] { return s.constrain_equal_length(a->line, b->line); });
            }
        }
    }

    // 4. Circles and arcs: equal radius, concentric.
    std::vector<const BoundSketch::Entity*> round;
    for (const auto* e : ents) {
        if (e->kind == K::Circle || e->kind == K::Arc) round.push_back(e);
    }
    auto radius = [&](const BoundSketch::Entity* e) {
        return e->kind == K::Circle ? s.circle(e->circle).radius : dist(P(bs, s.arc(e->arc).center), P(bs, s.arc(e->arc).start));
    };
    for (std::size_t i = 0; i < round.size(); ++i) {
        for (std::size_t j = i + 1; j < round.size(); ++j) {
            const auto *a = round[i], *b = round[j];
            if (std::abs(radius(a) - radius(b)) <= tol && !has(s2::ConstraintKind::Equal, a->geo, b->geo)) {
                trial.attempt([&] { return s.constrain_equal(a->geo, b->geo); });
            }
            if (a->center != b->center && dist(P(bs, a->center), P(bs, b->center)) <= tol &&
                !has(s2::ConstraintKind::Concentric, a->geo, b->geo)) {
                trial.attempt([&] { return s.constrain_concentric(a->geo, b->geo); });
            }
        }
    }

    // 5. Tangency: line - circle/arc (distance from the centre equals the radius), circle/arc
    //    pairs (distance between the centres equals the sum or difference of the radii).
    for (const auto* l : lines) {
        if (len(l) < tol) continue;
        for (const auto* c : round) {
            const Point2 a = P(bs, l->start), o = P(bs, c->center), d = dir(l);
            const double h = std::abs((o.x - a.x) * d.y - (o.y - a.y) * d.x) / len(l);
            if (std::abs(h - radius(c)) > tol || has(s2::ConstraintKind::Tangent, l->geo, c->geo)) continue;
            // Only where the line really touches the arc/circle nearby: at a shared end point or
            // with the foot of the centre inside the line.
            const double t = ((o.x - a.x) * d.x + (o.y - a.y) * d.y) / (len(l) * len(l));
            const bool shared = l->start == c->start || l->start == c->end || l->end == c->start || l->end == c->end;
            if (!shared && (t < -1e-9 || t > 1 + 1e-9)) continue;
            trial.attempt([&] { return s.constrain_tangent(l->geo, c->geo); });
        }
    }
    for (std::size_t i = 0; i < round.size(); ++i) {
        for (std::size_t j = i + 1; j < round.size(); ++j) {
            const auto *a = round[i], *b = round[j];
            const double dc = dist(P(bs, a->center), P(bs, b->center)), ra = radius(a), rb = radius(b);
            if ((std::abs(dc - (ra + rb)) > tol && std::abs(dc - std::abs(ra - rb)) > tol) || dc < tol) continue;
            if (has(s2::ConstraintKind::Tangent, a->geo, b->geo)) continue;
            trial.attempt([&] { return s.constrain_tangent(a->geo, b->geo); });
        }
    }

    // 6. Points on curves: midpoint of a line, else a point on a line / circle / arc.
    auto onLine = [&](Id p, const BoundSketch::Entity* l) {
        if (p == l->start || p == l->end || len(l) < tol) return false;
        const Point2 a = P(bs, l->start), q = P(bs, p), d = dir(l);
        const double h = std::abs((q.x - a.x) * d.y - (q.y - a.y) * d.x) / len(l);
        const double t = ((q.x - a.x) * d.x + (q.y - a.y) * d.y) / (len(l) * len(l));
        return h <= tol && t >= -1e-9 && t <= 1 + 1e-9;
    };
    for (Id p : pts) {
        for (const auto* l : lines) {
            if (!onLine(p, l)) continue;
            const Point2 a = P(bs, l->start), b = P(bs, l->end), q = P(bs, p);
            const bool mid = dist(q, {(a.x + b.x) / 2, (a.y + b.y) / 2}) <= tol;
            if (mid) {
                trial.attempt([&] { return s.constrain_midpoint(p, l->geo); });
            } else if (!has(s2::ConstraintKind::PointOn, s2::point_geo(p), l->geo)) {
                trial.attempt([&] { return s.constrain_point_on_line(p, l->line); });
            }
        }
        for (const auto* c : round) {
            if (p == c->center || p == c->start || p == c->end) continue;
            if (std::abs(dist(P(bs, p), P(bs, c->center)) - radius(c)) > tol) continue;
            if (c->kind == K::Arc) {
                // Only within the arc: the angle of the point lies between the ends.
                const double a0 = s.arc_start_angle(c->arc), sw = s.arc_sweep(c->arc);
                const Point2 o = P(bs, c->center), q = P(bs, p);
                double t = std::atan2(q.y - o.y, q.x - o.x) - a0;
                if (!s.arc(c->arc).ccw) t = -t;
                t = std::fmod(std::fmod(t, 2 * kPi) + 2 * kPi, 2 * kPi);
                if (t > sw + 1e-9) continue;
            }
            if (has(s2::ConstraintKind::PointOn, s2::point_geo(p), c->geo)) continue;
            trial.attempt([&] { return s.constrain_point_on(p, c->geo); });
        }
    }

    AutoConstrainResult out;
    finish(bs, trial, out);
    return out;
}

Result<AutoConstrainResult> autoDimension(BoundSketch& bs, const AutoDimensionOptions& opt) {
    using R = AutoConstrainResult;
    s2::Sketch& s = bs.sketch();
    Trial trial(bs);
    if (!trial.base().converged || !trial.base().conflicting.empty()) {
        return fail<R>("auto-dimension: the sketch must be solved without conflicts first (status " + trial.base().status + ")");
    }
    AutoConstrainResult out;
    if (trial.base().dof == 0 && trial.base().definition == s2::Definition::Fully) {
        finish(bs, trial, out);
        return out;
    }
    // Origin: a fixed point at (0, 0), created when no point is pinned at the origin.
    Id origin = -1;
    for (std::size_t i = 0; i < s.point_count() && origin < 0; ++i) {
        const Id id = static_cast<Id>(i);
        if (s.is_removed(s2::point_geo(id)) || !s.is_point_fixed(id) || opt.exclude.count(id)) continue;
        const auto p = s.point(id);
        if (std::hypot(p.x, p.y) < 1e-12) origin = id;
    }
    auto ensureOrigin = [&] {
        if (origin >= 0) return;
        origin = s.add_point(0.0, 0.0);
        s.fix_point(origin);
        out.points.push_back(origin);
    };
    int count = 0;
    auto live = [&](Id id) { return !s.is_removed(s2::point_geo(id)) && !opt.exclude.count(id); };
    for (int sweep = 0; sweep < 8 && count < opt.maxDimensions; ++sweep) {
        const int before = static_cast<int>(trial.added().size());
        // Shape dimensions.
        for (const auto* e : liveEntities(bs, opt.excludeEntities)) {
            if (trial.base().fully_defined(e->geo)) continue;
            auto keep = [&](const std::function<Id()>& make) {
                if (count >= opt.maxDimensions) return;
                if (trial.attempt(make, 1)) ++count;
            };
            switch (e->kind) {
                case K::Line: {
                    const Point2 a = P(bs, e->start), b = P(bs, e->end);
                    const double l = dist(a, b);
                    if (!(l > 1e-9)) break;
                    const Id st = e->start, en = e->end;
                    if (!s.is_point_fixed(st) || !s.is_point_fixed(en)) {
                        keep([&] { return s.constrain_distance(st, en, l); });
                        const double ang = std::atan2(b.y - a.y, b.x - a.x) * 180.0 / kPi;
                        keep([&] { return s.constrain_axis_angle(e->line, 0, ang); });
                    }
                    break;
                }
                case K::Circle: {
                    const double r = s.circle(e->circle).radius;
                    keep([&] { return s.constrain_radius_of(e->geo, r); });
                    break;
                }
                case K::Arc: {
                    const double r = dist(P(bs, s.arc(e->arc).center), P(bs, s.arc(e->arc).start));
                    keep([&] { return s.constrain_radius_of(e->geo, r); });
                    break;
                }
                case K::Ellipse:
                case K::EllipticalArc: {
                    const double a = s.ellipse_major_radius(e->geo);
                    const double b = e->kind == K::Ellipse ? s.ellipse(e->geo.id).minor_radius : s.ellipse_arc(e->geo.id).minor_radius;
                    keep([&] { return s.constrain_major_radius(e->geo, a); });
                    keep([&] { return s.constrain_minor_radius(e->geo, b); });
                    break;
                }
                case K::BSpline: break;
            }
        }
        // Positions of points from the origin.
        for (std::size_t i = 0; i < s.point_count() && count < opt.maxDimensions; ++i) {
            const Id p = static_cast<Id>(i);
            if (!live(p) || p == origin || trial.base().fully_defined(s2::point_geo(p)) || s.is_point_fixed(p)) continue;
            ensureOrigin();
            const auto q = s.point(p);
            if (trial.attempt([&] { return s.constrain_distance_x(origin, p, q.x); }, 1)) ++count;
            const auto q2 = s.point(p);
            if (trial.attempt([&] { return s.constrain_distance_y(origin, p, q2.y); }, 1)) ++count;
        }
        const s2::Report& r = trial.base();
        if (r.definition == s2::Definition::Fully && r.dof == 0) break;
        if (static_cast<int>(trial.added().size()) == before) break;
    }
    finish(bs, trial, out);
    return out;
}

}  // namespace bendcore::modeling
