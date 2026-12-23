// Разнесённые виды уровня 2 (шаги с поворотом, радиальный разнос, автоматический разнос по
// сопряжениям, линии разноса, анимация) и состояния отображения сборки
// (docs/assembly/EXPLODE.md; раздел 7 docs/assembly/ASSEMBLY_DOCUMENT.md).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/motion.hpp>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>

#include <algorithm>
#include <cmath>
#include <deque>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kPi = 3.14159265358979323846;

Status ok() { return std::monostate{}; }
Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }
std::string occName(OccurrenceId id) { return "occurrence " + std::to_string(id); }

bool finite(const Vec3& v) { return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z()); }

bool startsWith(const OccurrencePath& p, const OccurrencePath& prefix) {
    return p.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), p.begin());
}

// Step fraction done at `progress`: sequential steps run one after another.
double stepFraction(const ExplodedView& view, std::size_t s, double progress) {
    return view.sequential ? std::clamp(progress - static_cast<double>(s), 0.0, 1.0) : std::clamp(progress, 0.0, 1.0);
}

Status checkStep(const ExplodeStep& step, std::size_t s) {
    const std::string what = "explode step " + std::to_string(s);
    if (!std::isfinite(step.distance)) return fail(ErrorCode::InvalidInput, what + " has an invalid distance");
    switch (step.kind) {
        case ExplodeKind::Linear: {
            const double n = step.direction.norm();
            if (!finite(step.direction) || !(n > 0.0) || !std::isfinite(n))
                return fail(ErrorCode::InvalidInput, what + " has an invalid direction or distance");
            break;
        }
        case ExplodeKind::Rotate:
            if (!std::isfinite(step.angle)) return fail(ErrorCode::InvalidInput, what + " has an invalid angle");
            [[fallthrough]];
        case ExplodeKind::Radial:
            if (!finite(step.pivot) || !finite(step.axis) || !(step.axis.norm() > 0.0))
                return fail(ErrorCode::InvalidInput, what + " has an invalid axis");
            break;
    }
    return ok();
}

// Reference points of occurrences: the centre of the bounding box of the assembled occurrence.
class References {
public:
    explicit References(const AssemblyDocument& document) : document_(document) {}

    Result<Vec3> center(const OccurrencePath& path) {
        if (auto s = load(); !s) return s.error();
        Bnd_Box box;
        for (const Item& it : items_)
            if (startsWith(it.path, path)) box.Add(it.box);
        if (box.IsVoid()) return Error{ErrorCode::InvalidInput, occName(path.back()) + " has no geometry"};
        return boxCenter(box);
    }

    // Half-sizes of the box along the world axes.
    Result<Vec3> size(const OccurrencePath& path) {
        if (auto s = load(); !s) return s.error();
        Bnd_Box box;
        for (const Item& it : items_)
            if (startsWith(it.path, path)) box.Add(it.box);
        if (box.IsVoid()) return Error{ErrorCode::InvalidInput, occName(path.back()) + " has no geometry"};
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        return Vec3(x1 - x0, y1 - y0, z1 - z0);
    }

private:
    struct Item {
        OccurrencePath path;
        Bnd_Box box;
    };

    static Vec3 boxCenter(const Bnd_Box& box) {
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        return Vec3((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
    }

    Status load() {
        if (loaded_) return ok();
        auto placed = document_.placedParts();
        if (!placed) return placed.error();
        try {
            for (const PlacedOccurrence& p : placed.value()) {
                if (p.shape.IsNull()) continue;
                Item it;
                it.path = p.path;
                BRepBndLib::AddOptimal(p.shape, it.box, false, false);
                if (!it.box.IsVoid()) items_.push_back(std::move(it));
            }
        } catch (const Standard_Failure& e) {
            return fail(ErrorCode::OperationFailed, std::string("OCCT exception while measuring parts: ") + e.what());
        }
        loaded_ = true;
        return ok();
    }

    const AssemblyDocument& document_;
    std::vector<Item> items_;
    bool loaded_ = false;
};

// Rigid motion of one occurrence by the step at fraction f; `ref` — its reference point (Radial).
Result<Transform> stepMotion(const ExplodeStep& step, double f, std::size_t s, References& refs, const OccurrencePath& path) {
    switch (step.kind) {
        case ExplodeKind::Linear:
            return Transform::fromTranslation(step.direction.normalized() * (step.distance * f));
        case ExplodeKind::Rotate: {
            const Vec3 a = step.axis.normalized();
            const Quat r(Eigen::AngleAxisd(step.angle * f, a));
            Transform t;
            t.rotation = r;
            t.position = step.pivot - r * step.pivot + a * (step.distance * f);
            return t;
        }
        case ExplodeKind::Radial: {
            auto c = refs.center(path);
            if (!c) return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + c.error().message};
            const Vec3 a = step.axis.normalized();
            Vec3 v = c.value() - step.pivot;
            v -= a * a.dot(v);
            const double n = v.norm();
            if (!(n > 1e-9))
                return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + occName(path.back()) +
                                                          " lies on the radial axis"};
            return Transform::fromTranslation(v / n * (step.distance * f));
        }
    }
    return Error{ErrorCode::InvalidInput, "unknown explode step kind"};
}

}  // namespace

// ---------------------------------------------------------------- names

const char* toString(ExplodeKind kind) noexcept {
    switch (kind) {
        case ExplodeKind::Linear: return "linear";
        case ExplodeKind::Rotate: return "rotate";
        case ExplodeKind::Radial: return "radial";
    }
    return "linear";
}

std::optional<ExplodeKind> explodeKindFromString(std::string_view text) noexcept {
    for (auto k : {ExplodeKind::Linear, ExplodeKind::Rotate, ExplodeKind::Radial})
        if (text == toString(k)) return k;
    return std::nullopt;
}

const char* toString(ExplodeEasing easing) noexcept { return easing == ExplodeEasing::Linear ? "linear" : "easeInOut"; }

std::optional<ExplodeEasing> explodeEasingFromString(std::string_view text) noexcept {
    for (auto k : {ExplodeEasing::Linear, ExplodeEasing::EaseInOut})
        if (text == toString(k)) return k;
    return std::nullopt;
}

const char* toString(DisplayStyle style) noexcept {
    switch (style) {
        case DisplayStyle::Shaded: return "shaded";
        case DisplayStyle::ShadedWithEdges: return "shadedWithEdges";
        case DisplayStyle::Wireframe: return "wireframe";
        case DisplayStyle::HiddenLinesRemoved: return "hiddenLinesRemoved";
        case DisplayStyle::HiddenLinesVisible: return "hiddenLinesVisible";
    }
    return "shaded";
}

std::optional<DisplayStyle> displayStyleFromString(std::string_view text) noexcept {
    for (auto k : {DisplayStyle::Shaded, DisplayStyle::ShadedWithEdges, DisplayStyle::Wireframe,
                   DisplayStyle::HiddenLinesRemoved, DisplayStyle::HiddenLinesVisible})
        if (text == toString(k)) return k;
    return std::nullopt;
}

// ---------------------------------------------------------------- views

std::size_t AssemblyDocument::addExplodedView(ExplodedView view) {
    views_.push_back(std::move(view));
    return views_.size() - 1;
}

Status AssemblyDocument::removeExplodedView(std::size_t index) {
    if (index >= views_.size()) return fail(ErrorCode::InvalidInput, "unknown exploded view " + std::to_string(index));
    views_.erase(views_.begin() + static_cast<std::ptrdiff_t>(index));
    return ok();
}

Status AssemblyDocument::checkExplodedView(const ExplodedView& view) const {
    if (!(view.animation.duration > 0.0) || !std::isfinite(view.animation.duration))
        return fail(ErrorCode::InvalidInput, "animation duration must be positive");
    for (std::size_t s = 0; s < view.steps.size(); ++s) {
        const ExplodeStep& step = view.steps[s];
        if (auto c = checkStep(step, s); !c) return c;
        if (step.occurrences.empty() && step.nested.empty())
            return fail(ErrorCode::InvalidInput, "explode step " + std::to_string(s) + " moves no occurrence");
        for (OccurrenceId id : step.occurrences)
            if (parentOf(id) != std::optional<DefinitionId>(root()))
                return fail(ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + occName(id) +
                                                         " is not a top-level occurrence");
        for (const OccurrencePath& p : step.nested) {
            if (p.size() < 2)
                return fail(ErrorCode::InvalidInput, "explode step " + std::to_string(s) +
                                                         ": a nested occurrence path has at least two elements");
            if (auto t = placementInTopLevel(p); !t)
                return fail(ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + t.error().message);
            if (parentOf(p[0]) != std::optional<DefinitionId>(root()))
                return fail(ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + occName(p[0]) +
                                                         " is not a top-level occurrence");
        }
    }
    return ok();
}

Status AssemblyDocument::setExplodedView(std::size_t index, ExplodedView view) {
    if (index >= views_.size()) return fail(ErrorCode::InvalidInput, "unknown exploded view " + std::to_string(index));
    if (auto c = checkExplodedView(view); !c) return c;
    views_[index] = std::move(view);
    return ok();
}

Result<std::map<OccurrenceId, Transform>> explodedPlacements(const AssemblyDocument& document, const ExplodedView& view,
                                                             double progress) {
    if (!std::isfinite(progress)) return Error{ErrorCode::InvalidInput, "progress must be finite"};
    std::map<OccurrenceId, Transform> out;
    for (const Occurrence& o : document.topLevel()) out[o.id] = o.placement;
    References refs(document);
    for (std::size_t s = 0; s < view.steps.size(); ++s) {
        const ExplodeStep& step = view.steps[s];
        if (auto c = checkStep(step, s); !c) return c.error();
        const double f = stepFraction(view, s, progress);
        for (OccurrenceId id : step.occurrences) {
            auto it = out.find(id);
            if (it == out.end())
                return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + occName(id) +
                                                          " is not a top-level occurrence"};
            auto d = stepMotion(step, f, s, refs, {id});
            if (!d) return d.error();
            it->second = d.value() * it->second;
            it->second.rotation.normalize();
        }
    }
    return out;
}

Result<std::map<OccurrencePath, Transform>> explodedNestedMotions(const AssemblyDocument& document,
                                                                  const ExplodedView& view, double progress) {
    if (!std::isfinite(progress)) return Error{ErrorCode::InvalidInput, "progress must be finite"};
    std::map<OccurrencePath, Transform> out;
    References refs(document);
    for (std::size_t s = 0; s < view.steps.size(); ++s) {
        const ExplodeStep& step = view.steps[s];
        if (step.nested.empty()) continue;
        if (auto c = checkStep(step, s); !c) return c.error();
        const double f = stepFraction(view, s, progress);
        for (const OccurrencePath& path : step.nested) {
            if (path.size() < 2)
                return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) +
                                                          ": a nested occurrence path has at least two elements"};
            if (auto t = document.placementInTopLevel(path); !t)
                return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + t.error().message};
            if (document.parentOf(path[0]) != std::optional<DefinitionId>(document.root()))
                return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + occName(path[0]) +
                                                          " is not a top-level occurrence"};
            auto d = stepMotion(step, f, s, refs, path);
            if (!d) return d.error();
            auto it = out.find(path);
            if (it == out.end()) out[path] = d.value();
            else it->second = d.value() * it->second;
        }
    }
    return out;
}

// ---------------------------------------------------------------- lines

Result<std::vector<ExplodeLine>> explodeLines(const AssemblyDocument& document, const ExplodedView& view, double progress,
                                              const ExplodeLineOptions& options) {
    if (!std::isfinite(progress)) return Error{ErrorCode::InvalidInput, "progress must be finite"};
    if (options.arcSegments < 2) return Error{ErrorCode::InvalidInput, "arcSegments must be at least 2"};
    if (!view.showLines) return std::vector<ExplodeLine>{};
    References refs(document);
    // Items in the order of the first appearance: top-level occurrences, then nested paths.
    std::vector<OccurrencePath> items;
    const auto add = [&](const OccurrencePath& p) {
        if (std::find(items.begin(), items.end(), p) == items.end()) items.push_back(p);
    };
    for (const ExplodeStep& st : view.steps) {
        for (OccurrenceId id : st.occurrences) add({id});
        for (const OccurrencePath& p : st.nested) add(p);
    }
    std::vector<ExplodeLine> out;
    for (const OccurrencePath& item : items) {
        auto c0 = refs.center(item);
        if (!c0) return c0.error();
        ExplodeLine line;
        line.path = item;
        {
            std::string name;
            for (OccurrenceId id : item) {
                const Occurrence* o = document.findOccurrence(id);
                name += (name.empty() ? "" : "/") + (o ? o->name : std::to_string(id));
            }
            line.pathName = name;
        }
        line.points.push_back(c0.value());
        Vec3 p = c0.value();
        // The top-level motions come first, then the motions of the nested path (see placedParts).
        for (int pass = 0; pass < 2; ++pass) {
            if (pass == 1 && item.size() < 2) break;
            for (std::size_t s = 0; s < view.steps.size(); ++s) {
                const ExplodeStep& st = view.steps[s];
                bool hit;
                if (pass == 0) hit = std::find(st.occurrences.begin(), st.occurrences.end(), item[0]) != st.occurrences.end();
                else hit = std::find(st.nested.begin(), st.nested.end(), item) != st.nested.end();
                if (!hit) continue;
                if (auto c = checkStep(st, s); !c) return c.error();
                const double f = stepFraction(view, s, progress);
                if (!(f > 0.0)) continue;
                int segments = 1;
                if (st.kind == ExplodeKind::Rotate)
                    segments = std::max(1, static_cast<int>(std::ceil(options.arcSegments * std::abs(st.angle * f) / (2.0 * kPi))));
                const OccurrencePath key = pass == 0 ? OccurrencePath{item[0]} : item;
                Vec3 end = p;
                for (int k = 1; k <= segments; ++k) {
                    auto d = stepMotion(st, f * k / segments, s, refs, key);
                    if (!d) return d.error();
                    end = d.value().applyToPoint(p);
                    line.points.push_back(end);
                }
                p = end;
            }
        }
        // Zero-length trajectory (progress 0 or a step of no distance): no line.
        double length = 0.0;
        for (std::size_t k = 1; k < line.points.size(); ++k) length += (line.points[k] - line.points[k - 1]).norm();
        if (!(length > 1e-9)) continue;
        if (options.extension > 0.0 && line.points.size() == 2) {
            const Vec3 dir = (line.points[1] - line.points[0]).normalized();
            line.points[0] -= dir * options.extension;
            line.points[1] += dir * options.extension;
        }
        out.push_back(std::move(line));
    }
    return out;
}

// ---------------------------------------------------------------- animation

double explodeProgressAt(const ExplodedView& view, double t, bool assemble) {
    const double duration = view.animation.duration > 0.0 ? view.animation.duration : 1.0;
    double u = std::isfinite(t) ? std::clamp(t / duration, 0.0, 1.0) : 0.0;
    if (view.animation.easing == ExplodeEasing::EaseInOut) u = easeSmooth(u);  // the same curve as the keyframes
    return view.fullProgress() * (assemble ? 1.0 - u : u);
}

std::vector<double> explodeAnimationFrames(const ExplodedView& view, int fps, bool assemble) {
    fps = std::max(1, fps);
    const double duration = view.animation.duration > 0.0 ? view.animation.duration : 1.0;
    const int n = std::max(1, static_cast<int>(std::ceil(duration * fps)));
    std::vector<double> frames;
    frames.reserve(static_cast<std::size_t>(n) + 1);
    for (int k = 0; k <= n; ++k) frames.push_back(explodeProgressAt(view, duration * k / n, assemble));
    return frames;
}

// ---------------------------------------------------------------- automatic explode

Result<ExplodedView> autoExplodedView(const AssemblyDocument& document, const AutoExplodeOptions& options) {
    if (!(options.gap >= 0.0) || !std::isfinite(options.gap) || !(options.minDistance >= 0.0))
        return Error{ErrorCode::InvalidInput, "gap and minimum distance must not be negative"};
    References refs(document);
    std::vector<OccurrenceId> nodes;
    std::map<OccurrenceId, Vec3> center;
    std::map<OccurrenceId, Vec3> size;
    for (const Occurrence& o : document.topLevel()) {
        if (o.suppressed) continue;
        auto c = refs.center({o.id});
        if (!c) continue;  // an occurrence without geometry stays where it is
        auto sz = refs.size({o.id});
        if (!sz) continue;
        nodes.push_back(o.id);
        center[o.id] = c.value();
        size[o.id] = sz.value();
    }
    if (nodes.empty()) return Error{ErrorCode::InvalidInput, "the assembly has no occurrence with geometry to explode"};

    ExplodedView view;
    view.name = options.name;

    if (options.mode == AutoExplodeOptions::Mode::Radial) {
        if (!finite(options.axis) || !(options.axis.norm() > 0.0) || !finite(options.pivot) || !std::isfinite(options.radialDistance))
            return Error{ErrorCode::InvalidInput, "invalid radial axis or distance"};
        const Vec3 a = options.axis.normalized();
        ExplodeStep step;
        step.kind = ExplodeKind::Radial;
        step.pivot = options.pivot;
        step.axis = a;
        step.distance = options.radialDistance;
        for (OccurrenceId id : nodes) {
            Vec3 v = center[id] - options.pivot;
            v -= a * a.dot(v);
            if (v.norm() > 1e-9) step.occurrences.push_back(id);
        }
        if (step.occurrences.empty()) return Error{ErrorCode::InvalidInput, "every occurrence lies on the radial axis"};
        view.steps.push_back(std::move(step));
        return view;
    }

    // Graph of the mates between top-level occurrences.
    struct Edge {
        OccurrenceId other;
        std::optional<Vec3> axis;    // a mate on axes or cylinders
        std::optional<Vec3> normal;  // a mate on planes
    };
    std::map<OccurrenceId, std::vector<Edge>> graph;
    for (const DocumentMate& m : document.mates()) {
        if (m.suppressed || m.broken() || m.spec.a.path.empty() || m.spec.b.path.empty()) continue;
        const OccurrenceId a = m.spec.a.path[0];
        const OccurrenceId b = m.spec.b.path[0];
        if (a == b || !center.count(a) || !center.count(b)) continue;
        Edge e;
        for (const GeometryRef* r : {&m.spec.a, &m.spec.b}) {
            auto ent = document.worldEntity(*r);
            if (!ent) continue;
            const Vec3 d = ent.value().direction;
            if (!(d.norm() > 0.0)) continue;
            if (ent.value().type == EntityType::Axis || ent.value().type == EntityType::Cylinder) {
                if (!e.axis) e.axis = d.normalized();
            } else if (ent.value().type == EntityType::Plane) {
                if (!e.normal) e.normal = d.normalized();
            }
        }
        graph[a].push_back({b, e.axis, e.normal});
        graph[b].push_back({a, e.axis, e.normal});
    }

    OccurrenceId anchor = nodes.front();
    for (OccurrenceId id : nodes)
        if (document.findOccurrence(id)->fixed) {
            anchor = id;
            break;
        }
    std::map<OccurrenceId, OccurrenceId> parent;
    std::map<OccurrenceId, std::optional<Vec3>> direction;
    std::vector<OccurrenceId> order;
    std::set<OccurrenceId> seen{anchor};
    std::deque<OccurrenceId> queue{anchor};
    while (!queue.empty()) {
        const OccurrenceId cur = queue.front();
        queue.pop_front();
        for (const Edge& e : graph[cur]) {
            if (!seen.insert(e.other).second) continue;
            parent[e.other] = cur;
            // Edges between the child and the parent: the axis of a mate beats a plane normal.
            std::optional<Vec3> d;
            for (const Edge& f : graph[e.other])
                if (f.other == cur && f.axis) {
                    d = f.axis;
                    break;
                }
            if (!d)
                for (const Edge& f : graph[e.other])
                    if (f.other == cur && f.normal) {
                        d = f.normal;
                        break;
                    }
            direction[e.other] = d;
            order.push_back(e.other);
            queue.push_back(e.other);
        }
    }
    // Occurrences with no mate path to the anchor go straight away from its centre.
    for (OccurrenceId id : nodes)
        if (id != anchor && !seen.count(id)) {
            parent[id] = anchor;
            direction[id] = std::nullopt;
            order.push_back(id);
        }

    std::map<OccurrenceId, std::vector<OccurrenceId>> children;
    for (OccurrenceId id : order) children[parent[id]].push_back(id);
    const std::function<void(OccurrenceId, std::vector<OccurrenceId>&)> subtree = [&](OccurrenceId id, std::vector<OccurrenceId>& out) {
        out.push_back(id);
        for (OccurrenceId c : children[id]) subtree(c, out);
    };

    for (OccurrenceId id : order) {
        const OccurrenceId p = parent[id];
        const Vec3 delta = center[id] - center[p];
        Vec3 d = direction[id].value_or(Vec3::Zero());
        if (!(d.norm() > 0.0)) {
            d = delta.norm() > 1e-9 ? Vec3(delta.normalized()) : Vec3(Vec3::UnitZ());
        } else if (d.dot(delta) < -1e-9) {
            d = -d;
        }
        const auto extent = [&](OccurrenceId o) {
            const Vec3& sz = size[o];
            return std::abs(d.x()) * sz.x() + std::abs(d.y()) * sz.y() + std::abs(d.z()) * sz.z();
        };
        const double required = (extent(id) + extent(p)) / 2.0 + options.gap;
        const double distance = std::max(options.minDistance, required - d.dot(delta));
        ExplodeStep step;
        step.direction = d;
        step.distance = distance;
        subtree(id, step.occurrences);
        view.steps.push_back(std::move(step));
    }
    if (view.steps.empty()) return Error{ErrorCode::InvalidInput, "the assembly has a single occurrence: nothing to explode"};
    return view;
}

// ---------------------------------------------------------------- display states

namespace {

Status checkEntry(const AssemblyDocument& doc, const DisplayEntry& e) {
    if (!e.path.empty()) {
        for (OccurrenceId id : e.path)
            if (!doc.findOccurrence(id)) return fail(ErrorCode::InvalidInput, "display state: unknown " + occName(id));
        if (auto t = doc.worldPlacement(e.path); !t)
            return fail(ErrorCode::InvalidInput, "display state: " + t.error().message);
    }
    if (e.opacity && !(*e.opacity >= 0.0 && *e.opacity <= 1.0))
        return fail(ErrorCode::InvalidInput, "display state: opacity must be between 0 and 1");
    if (e.color) {
        for (double c : {e.color->r, e.color->g, e.color->b})
            if (!(c >= 0.0 && c <= 1.0)) return fail(ErrorCode::InvalidInput, "display state: colour components must be between 0 and 1");
    }
    return ok();
}

// Merged entries: the same path once, later entries override earlier fields.
std::vector<DisplayEntry> mergedEntries(const std::vector<DisplayEntry>& entries) {
    std::vector<DisplayEntry> out;
    for (const DisplayEntry& e : entries) {
        auto it = std::find_if(out.begin(), out.end(), [&](const DisplayEntry& x) { return x.path == e.path; });
        if (it == out.end()) {
            out.push_back(e);
            continue;
        }
        if (e.visible) it->visible = e.visible;
        if (e.color) it->color = e.color;
        if (e.opacity) it->opacity = e.opacity;
        if (e.style) it->style = e.style;
    }
    return out;
}

Status checkState(const AssemblyDocument& doc, const DisplayState& s) {
    if (s.name.empty()) return fail(ErrorCode::InvalidInput, "display state needs a name");
    for (const DisplayEntry& e : s.entries)
        if (auto c = checkEntry(doc, e); !c) return c;
    return ok();
}

}  // namespace

Status AssemblyDocument::addDisplayState(DisplayState state) {
    if (auto c = checkState(*this, state); !c) return c;
    if (std::any_of(displayStates_.begin(), displayStates_.end(), [&](const DisplayState& d) { return d.name == state.name; }))
        return fail(ErrorCode::InvalidInput, "display state '" + state.name + "' already exists");
    state.entries = mergedEntries(state.entries);
    displayStates_.push_back(std::move(state));
    return ok();
}

Status AssemblyDocument::setDisplayState(const std::string& name, DisplayState state) {
    auto it = std::find_if(displayStates_.begin(), displayStates_.end(), [&](const DisplayState& d) { return d.name == name; });
    if (it == displayStates_.end()) return fail(ErrorCode::InvalidInput, "no display state '" + name + "'");
    if (auto c = checkState(*this, state); !c) return c;
    if (state.name != name &&
        std::any_of(displayStates_.begin(), displayStates_.end(), [&](const DisplayState& d) { return d.name == state.name; }))
        return fail(ErrorCode::InvalidInput, "display state '" + state.name + "' already exists");
    state.entries = mergedEntries(state.entries);
    if (activeDisplay_ == name) activeDisplay_ = state.name;
    *it = std::move(state);
    return ok();
}

Status AssemblyDocument::removeDisplayState(const std::string& name) {
    auto it = std::find_if(displayStates_.begin(), displayStates_.end(), [&](const DisplayState& d) { return d.name == name; });
    if (it == displayStates_.end()) return fail(ErrorCode::InvalidInput, "no display state '" + name + "'");
    displayStates_.erase(it);
    if (activeDisplay_ == name) activeDisplay_.clear();
    return ok();
}

Status AssemblyDocument::activateDisplayState(const std::string& name) {
    if (!name.empty() &&
        std::none_of(displayStates_.begin(), displayStates_.end(), [&](const DisplayState& d) { return d.name == name; }))
        return fail(ErrorCode::InvalidInput, "no display state '" + name + "'");
    activeDisplay_ = name;
    return ok();
}

void AssemblyDocument::pruneDisplayStates() {
    for (DisplayState& s : displayStates_) {
        s.entries.erase(std::remove_if(s.entries.begin(), s.entries.end(),
                                       [&](const DisplayEntry& e) {
                                           if (e.path.empty()) return false;
                                           for (OccurrenceId id : e.path)
                                               if (!findOccurrence(id)) return true;
                                           return !worldPlacement(e.path);
                                       }),
                        s.entries.end());
    }
}

Result<std::vector<ResolvedDisplay>> AssemblyDocument::resolveDisplay(const std::string& name) const {
    const std::string use = name.empty() ? activeDisplay_ : name;
    const DisplayState* state = nullptr;
    if (!use.empty()) {
        auto it = std::find_if(displayStates_.begin(), displayStates_.end(), [&](const DisplayState& d) { return d.name == use; });
        if (it == displayStates_.end()) return Error{ErrorCode::InvalidInput, "no display state '" + use + "'"};
        state = &*it;
    }
    auto placed = placedParts();
    if (!placed) return placed.error();
    std::vector<ResolvedDisplay> out;
    for (const PlacedOccurrence& p : placed.value()) {
        ResolvedDisplay r;
        r.path = p.path;
        r.pathName = p.pathName;
        if (state) {
            // Shorter paths first: the entry deeper along the path overrides the one above it.
            std::vector<const DisplayEntry*> hits;
            for (const DisplayEntry& e : state->entries)
                if (startsWith(p.path, e.path)) hits.push_back(&e);
            std::stable_sort(hits.begin(), hits.end(), [](const DisplayEntry* a, const DisplayEntry* b) { return a->path.size() < b->path.size(); });
            for (const DisplayEntry* e : hits) {
                if (e->visible) r.visible = *e->visible;
                if (e->color) r.color = e->color;
                if (e->opacity) r.opacity = *e->opacity;
                if (e->style) r.style = *e->style;
            }
        }
        out.push_back(std::move(r));
    }
    return out;
}

}  // namespace bendcore::assembly_v2
