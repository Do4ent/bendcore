// Motion study: the sequence of solutions in time, derivatives, trajectories, collisions along the motion and the
// keyframe animation (C2, docs/assembly/MOTION.md).

#include <bendcore/assembly_v2/motion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <optional>
#include <numbers>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kDegToRad = std::numbers::pi / 180.0;

struct Drive {
    std::string id;
    MateId mate = 0;
    MotorKind kind = MotorKind::Rotary;
    MotionLaw law;
};

struct StepOutcome {
    bool ok = true;
    std::string why;
    DocumentSolveReport report;
};

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

class Runner {
public:
    Runner(AssemblyDocument& doc, const std::vector<Drive>& drives, const MotionOptions& options, std::size_t& solves)
        : doc_(doc), drives_(drives), options_(options), solves_(solves) {}

    Result<std::vector<double>> valuesAt(double t) const {
        std::vector<double> out;
        out.reserve(drives_.size());
        for (const Drive& d : drives_) {
            auto v = evaluateLaw(d.law, t);
            if (!v) return v.error();
            out.push_back(v.value());
        }
        return out;
    }

    // Solves `d` for the driven values moving from `from` to `to` in equal substeps (continuation of the solution).
    StepOutcome step(AssemblyDocument& d, const std::vector<double>& from, const std::vector<double>& to) const {
        StepOutcome out;
        int n = 1;
        for (std::size_t i = 0; i < drives_.size(); ++i) {
            const double limit = drives_[i].kind == MotorKind::Rotary ? options_.maxAngleStep : options_.maxLinearStep;
            if (limit > 0.0) n = std::max(n, static_cast<int>(std::ceil(std::abs(to[i] - from[i]) / limit - 1e-9)));
        }
        n = std::min(n, 100000);
        for (int s = 1; s <= n; ++s) {
            const double u = static_cast<double>(s) / n;
            for (std::size_t i = 0; i < drives_.size(); ++i) {
                const double v = from[i] + (to[i] - from[i]) * u;
                const double internal = drives_[i].kind == MotorKind::Rotary ? v * kDegToRad : v;
                if (auto st = d.setMateValue(drives_[i].mate, internal); !st) {
                    out.ok = false;
                    out.why = st.error().message;
                    return out;
                }
            }
            auto r = d.solve(options_.solver);
            ++solves_;
            if (!r) {
                out.ok = false;
                out.why = r.error().message;
                return out;
            }
            out.report = std::move(r).value();
            if (auto st = d.rebaseGearPhases(); !st) {
                out.ok = false;
                out.why = st.error().message;
                return out;
            }
            for (const Drive& dr : drives_) {
                const DocumentMate* m = d.findMate(dr.mate);
                if (!m || m->broken()) {
                    out.ok = false;
                    out.why = "the mate of motor '" + dr.id + "' is rejected: " + (m ? m->brokenReason : std::string("it does not exist"));
                    return out;
                }
            }
            if (!out.report.success) {
                out.ok = false;
                out.why = "the solution does not converge (residual " + std::to_string(out.report.residualNorm) + ")";
                return out;
            }
        }
        return out;
    }

    AssemblyDocument& doc_;
    const std::vector<Drive>& drives_;
    const MotionOptions& options_;
    std::size_t& solves_;
};

Vec3 probePosition(const AssemblyDocument& d, const MotionProbe& p) {
    auto w = d.worldPlacement(p.path);
    return w ? w.value().applyToPoint(p.point) : Vec3::Constant(std::nan(""));
}

using Pair = std::pair<std::size_t, std::size_t>;

}  // namespace

Result<MotionResult> runMotion(const AssemblyDocument& source, const MotionOptions& options) {
    const double duration = options.duration > 0.0 ? options.duration : source.motionStudy().duration;
    const int steps = options.steps > 0 ? options.steps : source.motionStudy().steps;
    if (!std::isfinite(duration) || !(duration > 0.0)) return invalid("motion: the duration must be positive");
    if (steps < 1 || steps > 100000) return invalid("motion: the number of steps must be 1..100000");
    const double dt = duration / steps;

    std::vector<Drive> drives;
    for (const AssemblyMotor& m : source.motors()) {
        if (!m.enabled) continue;
        const DocumentMate* mate = source.findMate(m.mate);
        if (!mate) return invalid("motor '" + m.id + "': the mate no longer exists");
        if (mate->suppressed || mate->broken())
            return invalid("motor '" + m.id + "': the mate is " + (mate->suppressed ? "suppressed" : "broken: " + mate->brokenReason));
        const auto kind = motorKindOf(mate->spec);
        if (!kind) return invalid("motor '" + m.id + "': the mate cannot be driven");
        if (auto st = validateLaw(m.law); !st) return invalid("motor '" + m.id + "': " + st.error().message);
        drives.push_back({m.id, m.mate, *kind, m.law});
    }
    if (drives.empty()) return invalid("motion: the assembly has no enabled motor");
    const std::vector<MotionProbe>& probes = source.motionStudy().probes;
    for (const MotionProbe& p : probes)
        if (!source.worldPlacement(p.path)) return invalid("probe '" + p.id + "' is on a component that no longer exists");

    MotionResult result;
    result.duration = duration;
    result.steps = steps;
    for (const Drive& d : drives) result.motors.push_back(d.id);
    for (const MotionProbe& p : probes) result.probes.push_back(p.id);

    AssemblyDocument doc = source;
    // A motor measures the angle in the + direction about the reference: Closest picks the sign from the pose, which
    // would flip when the angle crosses 0 or 180 degrees.
    for (const Drive& d : drives) {
        if (d.kind != MotorKind::Rotary) continue;
        MateSpec spec = doc.findMate(d.mate)->spec;
        if (spec.alignment != Alignment::Closest) continue;
        spec.alignment = Alignment::Aligned;
        if (auto st = doc.editMate(d.mate, spec); !st) return invalid("motor '" + d.id + "': " + st.error().message);
    }

    Runner run(doc, drives, options, result.solves);

    // The start: the current values of the driven mates (unwrapped to the law) -> the law at the first time.
    auto first = run.valuesAt(0.0);
    if (!first) return first.error();
    std::vector<double> current(drives.size());
    for (std::size_t i = 0; i < drives.size(); ++i) {
        auto v = measureMate(doc, drives[i].mate);
        if (!v) return invalid("motor '" + drives[i].id + "': " + v.error().message);
        double x = v.value();
        if (drives[i].kind == MotorKind::Rotary) x += 360.0 * std::round((first.value()[i] - x) / 360.0);
        current[i] = x;
    }
    StepOutcome start = run.step(doc, current, first.value());
    if (!start.ok) {
        result.completed = false;
        result.failedAt = 0.0;
        result.failure = start.why;
        return result;
    }

    auto placed = doc.placedParts();
    if (!placed) return placed.error();
    for (const PlacedOccurrence& p : placed.value()) result.parts.push_back(p.path);

    std::optional<CollisionScene> scene;
    if (options.collisions) {
        auto built = CollisionScene::build(doc, options.collision);
        if (!built) return built.error();
        scene = std::move(built).value();
    }
    const double collisionTol = options.collisionTimeTolerance > 0.0 ? options.collisionTimeTolerance : dt * 1e-5;

    auto record = [&](double t, const std::vector<double>& vals, const AssemblyDocument& d, const DocumentSolveReport& rep) {
        MotionSample s;
        s.time = t;
        s.motorValues = vals;
        s.residual = rep.residualNorm;
        s.dof = rep.totalDof;
        for (const MotionProbe& p : probes) {
            MotionProbeSample ps;
            ps.position = probePosition(d, p);
            s.probes.push_back(ps);
        }
        if (options.recordPoses)
            for (const OccurrencePath& path : result.parts) {
                auto w = d.worldPlacement(path);
                s.poses.push_back(w ? w.value() : Transform::identity());
            }
        return s;
    };

    // Collisions: pairs colliding now with their events.
    std::map<Pair, std::size_t> active;
    auto contactPairs = [&](std::map<Pair, CollisionContact>& out) -> Status {
        out.clear();
        auto cs = scene->findContacts();
        if (!cs) return cs.error();
        for (const CollisionContact& c : cs.value()) out[{std::min(c.a, c.b), std::max(c.a, c.b)}] = c;
        return std::monostate{};
    };
    // The time inside (lo, hi) at which the pair changes its state (the state at hi is `hiColliding`), from the state
    // `base` at the time `lo`: the first colliding time for an onset, the last colliding one for an end.
    auto bisect = [&](const Pair& pair, const AssemblyDocument& base, double lo, double hi, bool hiColliding) {
        const std::vector<double> baseVals = run.valuesAt(lo).value();
        while (hi - lo > collisionTol) {
            const double mid = 0.5 * (lo + hi);
            auto mv = run.valuesAt(mid);
            AssemblyDocument br = base;
            const StepOutcome o = run.step(br, baseVals, mv.value());
            bool collides = hiColliding;
            if (o.ok && scene->sync(br)) {
                auto c = scene->pairCollides(pair.first, pair.second);
                if (c) collides = c.value();
            }
            if (collides == hiColliding) hi = mid;
            else lo = mid;
        }
        return hiColliding ? hi : lo;
    };
    auto updateCollisions = [&](int k, double t, const AssemblyDocument* prev, double tPrev) -> Status {
        if (!scene) return std::monostate{};
        if (auto s = scene->sync(doc); !s) return s;
        std::map<Pair, CollisionContact> now;
        if (auto s = contactPairs(now); !s) return s;
        for (const auto& [pair, c] : now) {
            if (active.count(pair)) continue;
            MotionCollisionEvent e;
            e.pathA = scene->part(pair.first).path;
            e.pathB = scene->part(pair.second).path;
            e.nameA = c.nameA;
            e.nameB = c.nameB;
            e.atStart = k == 0;
            e.start = k == 0 || !prev ? t : bisect(pair, *prev, tPrev, t, true);
            e.end = t;
            active[pair] = result.collisions.size();
            result.collisions.push_back(std::move(e));
        }
        for (auto it = active.begin(); it != active.end();) {
            if (now.count(it->first)) {
                result.collisions[it->second].end = t;
                ++it;
                continue;
            }
            MotionCollisionEvent& e = result.collisions[it->second];
            e.end = prev ? bisect(it->first, *prev, tPrev, t, false) : tPrev;
            it = active.erase(it);
        }
        return scene->sync(doc);
    };

    // Derivatives of the probe positions at the time t from the state `base` with the driven values `vals`.
    auto differentiate = [&](const AssemblyDocument& base, double t, const std::vector<double>& vals, MotionSample& sample) {
        if (probes.empty()) return;
        // The first step is half the time step; when the tolerance is not reached the steps 2h, h/2, 4h, h/4 are tried
        // (a larger step lowers the noise of the solutions, a smaller one the truncation error of the formulas).
        const double h0 = options.derivativeStep > 0.0 ? options.derivativeStep : dt / 2.0;
        const std::size_t np = probes.size();
        std::vector<MotionProbeSample> best(np);
        double bestScore = std::numeric_limits<double>::infinity();
        bool bestOk = false;
        static constexpr double kFactors[] = {1.0, 2.0, 0.5, 4.0, 0.25, 8.0, 0.125};
        for (int attempt = 0; attempt <= std::min(std::max(0, options.derivativeRefinements), 6); ++attempt) {
            const double h = h0 * kFactors[attempt];
            std::vector<std::vector<Vec3>> at;  // +h, -h, +h/2, -h/2
            bool solved = true;
            for (const double off : {h, -h, h / 2, -h / 2}) {
                auto target = run.valuesAt(t + off);
                if (!target) {
                    solved = false;
                    break;
                }
                AssemblyDocument br = base;
                const StepOutcome o = run.step(br, vals, target.value());
                if (!o.ok) {
                    solved = false;
                    break;
                }
                std::vector<Vec3> pos;
                for (const MotionProbe& p : probes) pos.push_back(probePosition(br, p));
                at.push_back(std::move(pos));
            }
            if (!solved) break;
            std::vector<MotionProbeSample> cur(np);
            bool allOk = true;
            double worst = 0.0;
            for (std::size_t p = 0; p < np; ++p) {
                const Vec3 p0 = sample.probes[p].position;
                const Vec3 f1h = (at[0][p] - at[1][p]) / (2 * h);
                const Vec3 f1h2 = (at[2][p] - at[3][p]) / h;
                const Vec3 f2h = (at[0][p] - 2 * p0 + at[1][p]) / (h * h);
                const Vec3 f2h2 = (at[2][p] - 2 * p0 + at[3][p]) / ((h / 2) * (h / 2));
                cur[p].velocity = (4 * f1h2 - f1h) / 3;
                cur[p].acceleration = (4 * f2h2 - f2h) / 3;
                cur[p].position = p0;
                const double e1 = (f1h2 - f1h).norm() / 3;  // the Richardson correction
                const double e2 = (f2h2 - f2h).norm() / 3;
                cur[p].derivativeError = e1;
                const double r1 = e1 / std::max(1.0, cur[p].velocity.norm());
                const double r2 = e2 / std::max(1.0, cur[p].acceleration.norm());
                cur[p].derivativesOk = r1 <= options.derivativeTolerance && r2 <= options.derivativeTolerance;
                allOk = allOk && cur[p].derivativesOk;
                worst = std::max(worst, std::max(r1, r2));
            }
            if (worst < bestScore) {
                bestScore = worst;
                best = cur;
                bestOk = allOk;
            }
            if (allOk) break;
        }
        for (std::size_t p = 0; p < np; ++p) {
            sample.probes[p].velocity = best[p].velocity;
            sample.probes[p].acceleration = best[p].acceleration;
            sample.probes[p].derivativeError = best[p].derivativeError;
            sample.probes[p].derivativesOk = bestOk && best[p].derivativesOk;
        }
    };

    std::vector<double> vals = first.value();
    MotionSample s0 = record(0.0, vals, doc, start.report);
    if (options.derivatives) differentiate(doc, 0.0, vals, s0);
    result.samples.push_back(std::move(s0));
    if (auto st = updateCollisions(0, 0.0, nullptr, 0.0); !st) return st.error();

    std::optional<AssemblyDocument> prev;
    for (int k = 1; k <= steps; ++k) {
        const double t = k * dt;
        auto next = run.valuesAt(t);
        if (!next) return next.error();
        if (scene) prev = doc;
        const double tPrev = (k - 1) * dt;
        StepOutcome o = run.step(doc, vals, next.value());
        if (!o.ok) {
            result.completed = false;
            result.failedAt = t;
            result.failure = o.why;
            break;
        }
        vals = next.value();
        MotionSample s = record(t, vals, doc, o.report);
        if (options.derivatives) differentiate(doc, t, vals, s);
        result.samples.push_back(std::move(s));
        if (auto st = updateCollisions(k, t, prev ? &*prev : nullptr, tPrev); !st) return st.error();
    }
    const double tEnd = result.samples.back().time;
    for (const auto& [pair, index] : active) {
        MotionCollisionEvent& e = result.collisions[index];
        e.end = tEnd;
        e.open = true;
    }
    std::stable_sort(result.collisions.begin(), result.collisions.end(),
                     [](const MotionCollisionEvent& a, const MotionCollisionEvent& b) { return a.start < b.start; });
    return result;
}

// ---------------------------------------------------------------- trajectory

MotionTrace traceFromPoints(std::vector<double> times, std::vector<Vec3> points) {
    MotionTrace t;
    t.points = std::move(points);
    t.times = std::move(times);
    if (t.times.size() != t.points.size()) {
        t.times.resize(t.points.size());
        for (std::size_t i = 0; i < t.times.size(); ++i) t.times[i] = static_cast<double>(i);
    }
    Vec3 lo = Vec3::Zero(), hi = Vec3::Zero();
    if (!t.points.empty()) lo = hi = t.points.front();
    for (std::size_t i = 0; i < t.points.size(); ++i) {
        lo = lo.cwiseMin(t.points[i]);
        hi = hi.cwiseMax(t.points[i]);
        if (i > 0) t.length += (t.points[i] - t.points[i - 1]).norm();
    }
    const double extent = (hi - lo).norm();
    t.closed = t.points.size() >= 3 && t.length > 0.0 && (t.points.back() - t.points.front()).norm() <= 1e-6 * std::max(1.0, extent);
    return t;
}

MotionTrace motionTrace(const MotionResult& result, std::size_t probe) {
    std::vector<double> times;
    std::vector<Vec3> points;
    for (const MotionSample& s : result.samples) {
        if (probe >= s.probes.size()) continue;
        times.push_back(s.time);
        points.push_back(s.probes[probe].position);
    }
    return traceFromPoints(std::move(times), std::move(points));
}

namespace {

void simplify(const std::vector<std::array<double, 2>>& p, std::size_t a, std::size_t b, double tol, std::vector<bool>& keep) {
    if (b <= a + 1) return;
    const double ax = p[a][0], ay = p[a][1], bx = p[b][0], by = p[b][1];
    const double dx = bx - ax, dy = by - ay;
    const double len = std::hypot(dx, dy);
    double worst = -1.0;
    std::size_t at = a;
    for (std::size_t i = a + 1; i < b; ++i) {
        const double d = len > 1e-15 ? std::abs(dy * (p[i][0] - ax) - dx * (p[i][1] - ay)) / len : std::hypot(p[i][0] - ax, p[i][1] - ay);
        if (d > worst) {
            worst = d;
            at = i;
        }
    }
    if (worst > tol) {
        keep[at] = true;
        simplify(p, a, at, tol, keep);
        simplify(p, at, b, tol, keep);
    }
}

}  // namespace

Result<TraceSketch> traceToSketch(const MotionTrace& trace, const Vec3& origin, const Vec3& xAxis, const Vec3& normal, double tolerance) {
    if (trace.points.size() < 2) return invalid("trace: at least two points are needed");
    if (!(tolerance >= 0.0) || !std::isfinite(tolerance)) return invalid("trace: the tolerance must not be negative");
    if (!origin.allFinite() || !xAxis.allFinite() || !normal.allFinite() || normal.norm() < 1e-12) return invalid("trace: the plane is not valid");
    TraceSketch out;
    out.origin = origin;
    out.normal = normal.normalized();
    Vec3 x = xAxis - out.normal * out.normal.dot(xAxis);
    if (x.norm() < 1e-9) return invalid("trace: the x axis is parallel to the normal");
    out.xAxis = x.normalized();
    out.yAxis = out.normal.cross(out.xAxis);
    out.closed = trace.closed;
    std::vector<std::array<double, 2>> pts;
    std::vector<double> times;
    for (std::size_t i = 0; i < trace.points.size(); ++i) {
        const Vec3 d = trace.points[i] - origin;
        out.planeDeviation = std::max(out.planeDeviation, std::abs(d.dot(out.normal)));
        const std::array<double, 2> q{d.dot(out.xAxis), d.dot(out.yAxis)};
        if (!pts.empty() && std::hypot(q[0] - pts.back()[0], q[1] - pts.back()[1]) < 1e-12) continue;
        pts.push_back(q);
        times.push_back(i < trace.times.size() ? trace.times[i] : static_cast<double>(i));
    }
    if (pts.size() < 2) return invalid("trace: the point does not move");
    if (out.closed) pts.back() = pts.front();
    std::vector<bool> keep(pts.size(), false);
    keep.front() = keep.back() = true;
    simplify(pts, 0, pts.size() - 1, tolerance, keep);
    for (std::size_t i = 0; i < pts.size(); ++i)
        if (keep[i]) {
            out.points.push_back(pts[i]);
            out.times.push_back(times[i]);
        }
    return out;
}

namespace {

// A number for an expression of the sketch: decimal without an exponent (the expression engine has none), 9 decimals.
std::string number(double v) {
    if (std::abs(v) < 5e-10) return "0";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.9f", v);
    std::string text = buf;
    while (!text.empty() && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    return text;
}

}  // namespace

modeling::SketchData traceSketchData(const TraceSketch& s) {
    modeling::SketchBuilder b;
    std::vector<std::array<double, 2>> p = s.points;
    const bool closed = s.closed && p.size() >= 5;
    if (s.closed && !p.empty() && p.front() == p.back()) p.pop_back();
    std::vector<int> ids;
    for (const auto& q : p) ids.push_back(b.point(number(q[0]), number(q[1]), true));
    if (!closed) {
        // An open curve is no profile (a sketch profile must be closed): it is construction geometry, a guide curve.
        if (ids.size() >= 2) b.interpolated(ids, {}, true);
        return b.build();
    }
    const std::size_t n = ids.size(), m = n / 2;
    auto angle = [&](std::size_t i) {
        const auto& a = p[(i + n - 1) % n];
        const auto& c = p[(i + 1) % n];
        return number(std::atan2(c[1] - a[1], c[0] - a[0]) * 180.0 / std::numbers::pi);
    };
    std::vector<int> first(ids.begin(), ids.begin() + static_cast<std::ptrdiff_t>(m) + 1);
    std::vector<int> second(ids.begin() + static_cast<std::ptrdiff_t>(m), ids.end());
    second.push_back(ids.front());
    b.interpolated(first, {{0, angle(0), "1"}, {static_cast<int>(m), angle(m), "1"}});
    b.interpolated(second, {{0, angle(m), "1"}, {static_cast<int>(second.size()) - 1, angle(0), "1"}});
    return b.build();
}

// ---------------------------------------------------------------- animation

double easeSmooth(double u) noexcept {
    u = std::clamp(u, 0.0, 1.0);
    return u * u * (3.0 - 2.0 * u);
}

double animationDuration(const AssemblyAnimation& animation) {
    return animation.keyframes.empty() ? 0.0 : animation.keyframes.back().time;
}

namespace {

// The keyframes that set a value (the pointer to it), in time order, around the time t: the pair to interpolate
// between (the same keyframe twice when t is outside).
template <class Has>
bool bracket(const AssemblyAnimation& a, double t, Has has, const AnimationKeyframe*& k0, const AnimationKeyframe*& k1) {
    k0 = k1 = nullptr;
    const AnimationKeyframe* before = nullptr;
    const AnimationKeyframe* after = nullptr;
    for (const AnimationKeyframe& f : a.keyframes) {
        if (!has(f)) continue;
        if (f.time <= t) before = &f;
        else if (!after) after = &f;
    }
    if (!before && !after) return false;
    k0 = before ? before : after;
    k1 = after ? after : before;
    return true;
}

double factor(const AnimationKeyframe& k0, const AnimationKeyframe& k1, double t) {
    if (&k0 == &k1 || k1.time <= k0.time) return 0.0;
    const double u = std::clamp((t - k0.time) / (k1.time - k0.time), 0.0, 1.0);
    return k0.ease == AnimationEase::Smooth ? easeSmooth(u) : u;
}

const Transform* placementOf(const AnimationKeyframe& f, OccurrenceId id) {
    for (const auto& [o, t] : f.placements)
        if (o == id) return &t;
    return nullptr;
}

}  // namespace

AnimationFrame sampleAnimation(const AssemblyAnimation& animation, double t) {
    AnimationFrame frame;
    frame.time = t;
    std::vector<OccurrenceId> placed, shown;
    for (const AnimationKeyframe& f : animation.keyframes) {
        for (const auto& [id, tr] : f.placements)
            if (std::find(placed.begin(), placed.end(), id) == placed.end()) placed.push_back(id);
        for (const auto& [id, v] : f.visibility)
            if (std::find(shown.begin(), shown.end(), id) == shown.end()) shown.push_back(id);
    }
    for (OccurrenceId id : placed) {
        const AnimationKeyframe *k0, *k1;
        if (!bracket(animation, t, [&](const AnimationKeyframe& f) { return placementOf(f, id) != nullptr; }, k0, k1)) continue;
        const Transform& a = *placementOf(*k0, id);
        const Transform& b = *placementOf(*k1, id);
        const double u = factor(*k0, *k1, t);
        Transform r;
        r.position = a.position + (b.position - a.position) * u;
        r.rotation = a.rotation.slerp(u, b.rotation).normalized();
        frame.placements.emplace_back(id, r);
    }
    for (OccurrenceId id : shown) {
        // The last keyframe at or before t that sets the visibility, else the first one after t.
        std::optional<bool> value, firstAfter;
        for (const AnimationKeyframe& f : animation.keyframes)
            for (const auto& [o, v] : f.visibility)
                if (o == id) {
                    if (f.time <= t) value = v;
                    else if (!firstAfter) firstAfter = v;
                }
        if (!value) value = firstAfter;
        if (value) frame.visibility.emplace_back(id, *value);
    }
    const AnimationKeyframe *c0, *c1;
    if (bracket(animation, t, [](const AnimationKeyframe& f) { return f.camera.has_value(); }, c0, c1)) {
        const double u = factor(*c0, *c1, t);
        const AnimationCamera &a = *c0->camera, &b = *c1->camera;
        AnimationCamera r;
        r.position = a.position + (b.position - a.position) * u;
        r.target = a.target + (b.target - a.target) * u;
        Vec3 up = a.up.normalized() + (b.up.normalized() - a.up.normalized()) * u;
        r.up = up.norm() > 1e-12 ? up.normalized() : a.up.normalized();
        r.fov = a.fov + (b.fov - a.fov) * u;
        frame.camera = r;
    }
    const AnimationKeyframe *e0, *e1;
    if (bracket(animation, t, [](const AnimationKeyframe& f) { return f.explode.has_value(); }, e0, e1)) {
        const double u = factor(*e0, *e1, t);
        AnimationExplode r = *e0->explode;
        r.progress = e0->explode->progress + (e1->explode->progress - e0->explode->progress) * u;
        frame.explode = r;
    }
    return frame;
}

}  // namespace bendcore::assembly_v2
