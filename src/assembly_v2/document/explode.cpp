// Разнесённые виды уровня 2 (шаги с поворотом, радиальный разнос, автоматический разнос по
// сопряжениям, линии разноса, анимация) и состояния отображения сборки
// (docs/assembly/EXPLODE.md; раздел 7 docs/assembly/ASSEMBLY_DOCUMENT.md).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/collision.hpp>
#include <bendcore/assembly_v2/motion.hpp>
#include <bendcore/kernel/mass_properties.hpp>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>
#include <TopLoc_Location.hxx>
#include <gp_Trsf.hxx>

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

    // Centre of mass of the assembled occurrence: parts weighted by volume and density (1000 kg/m^3
    // without a material) or by the mass of a purchased part.
    Result<Vec3> massCenter(const OccurrencePath& path) {
        if (auto s = load(); !s) return s.error();
        Vec3 sum = Vec3::Zero();
        double total = 0.0;
        for (const Item& it : items_) {
            if (!startsWith(it.path, path)) continue;
            const PartProperties& pr = document_.definition(it.definition).properties;
            const double density = pr.density && *pr.density > 0.0 ? *pr.density : 1000.0;
            auto m = kernel::computeMassProperties(kernel::Shape(it.shape), density);
            if (!m) return Error{m.error().code, "centre of mass of " + occName(path.back()) + ": " + m.error().message};
            double mass = m.value().mass;
            Vec3 c(m.value().centerOfMass[0], m.value().centerOfMass[1], m.value().centerOfMass[2]);
            if (pr.massOverride) {
                mass = *pr.massOverride;
                if (pr.centerOfMassOverride)
                    c = it.world.applyToPoint(
                        Vec3((*pr.centerOfMassOverride)[0], (*pr.centerOfMassOverride)[1], (*pr.centerOfMassOverride)[2]));
            }
            sum += c * mass;
            total += mass;
        }
        if (!(total > 0.0)) return center(path);
        return Vec3(sum / total);
    }

    Result<Vec3> point(const OccurrencePath& path, ExplodeReference reference) {
        return reference == ExplodeReference::MassCenter ? massCenter(path) : center(path);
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
        TopoDS_Shape shape;
        DefinitionId definition = 0;
        Transform world;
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
                it.shape = p.shape;
                it.definition = p.definition;
                it.world = p.world;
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

// Rigid motion of one occurrence by the step at fraction f, in the coordinates of the step's parameters;
// `toFrame` maps assembled world points into them (identity for world steps).
Result<Transform> stepMotion(const ExplodeStep& step, double f, std::size_t s, References& refs, const OccurrencePath& path,
                             const Transform& toFrame = Transform::identity()) {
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
            auto c = refs.point(path, step.reference);
            if (!c) return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + c.error().message};
            const Vec3 a = step.axis.normalized();
            Vec3 v = toFrame.applyToPoint(c.value()) - step.pivot;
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

// Where the parent of a nested occurrence stands in the exploded view: the exploded top-level
// placement, then the motions of the nested prefixes (outer ones first, as placedParts applies them).
Transform explodedParent(const AssemblyDocument& document, const OccurrencePath& path,
                         const std::map<OccurrenceId, Transform>& top, const std::map<OccurrencePath, Transform>& nested) {
    const OccurrencePath parent(path.begin(), path.end() - 1);
    const Occurrence* t = document.findOccurrence(path[0]);
    Transform pose = top.at(path[0]) * t->placement.inverse() * document.worldPlacement(parent).value();
    for (std::size_t n = 2; n < path.size(); ++n)
        if (auto it = nested.find(OccurrencePath(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(n))); it != nested.end())
            pose = it->second * pose;
    return pose;
}

// World motion of the nested path by one step; `parent` - the exploded pose of its parent.
Result<Transform> nestedMotion(const AssemblyDocument& document, const ExplodeStep& step, double f, std::size_t s,
                               References& refs, const OccurrencePath& path, const Transform& parent) {
    if (step.frame == ExplodeFrame::World) return stepMotion(step, f, s, refs, path);
    const OccurrencePath parentPath(path.begin(), path.end() - 1);
    auto m = stepMotion(step, f, s, refs, path, document.worldPlacement(parentPath).value().inverse());
    if (!m) return m.error();
    Transform world = parent * m.value() * parent.inverse();
    world.rotation.normalize();
    return world;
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

const char* toString(ExplodeFrame frame) noexcept { return frame == ExplodeFrame::World ? "world" : "parent"; }

std::optional<ExplodeFrame> explodeFrameFromString(std::string_view text) noexcept {
    for (auto k : {ExplodeFrame::World, ExplodeFrame::Parent})
        if (text == toString(k)) return k;
    return std::nullopt;
}

const char* toString(ExplodeReference reference) noexcept {
    return reference == ExplodeReference::MassCenter ? "massCenter" : "boxCenter";
}

std::optional<ExplodeReference> explodeReferenceFromString(std::string_view text) noexcept {
    for (auto k : {ExplodeReference::BoxCenter, ExplodeReference::MassCenter})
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
    // The steps of every path, in step order. The map puts a prefix before the paths that extend it.
    std::map<OccurrencePath, std::vector<std::size_t>> steps;
    bool parentFrames = false;
    for (std::size_t s = 0; s < view.steps.size(); ++s) {
        const ExplodeStep& step = view.steps[s];
        if (step.nested.empty()) continue;
        if (auto c = checkStep(step, s); !c) return c.error();
        for (const OccurrencePath& path : step.nested) {
            if (path.size() < 2)
                return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) +
                                                          ": a nested occurrence path has at least two elements"};
            if (auto t = document.placementInTopLevel(path); !t)
                return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + t.error().message};
            if (document.parentOf(path[0]) != std::optional<DefinitionId>(document.root()))
                return Error{ErrorCode::InvalidInput, "explode step " + std::to_string(s) + ": " + occName(path[0]) +
                                                          " is not a top-level occurrence"};
            steps[path].push_back(s);
            parentFrames = parentFrames || step.frame == ExplodeFrame::Parent;
        }
    }
    std::map<OccurrenceId, Transform> top;
    if (parentFrames) {
        auto t = explodedPlacements(document, view, progress);
        if (!t) return t.error();
        top = std::move(t).value();
    }
    std::map<OccurrencePath, Transform> out;
    References refs(document);
    for (const auto& [path, own] : steps) {
        const Transform parent = parentFrames ? explodedParent(document, path, top, out) : Transform::identity();
        for (std::size_t s : own) {
            auto d = nestedMotion(document, view.steps[s], stepFraction(view, s, progress), s, refs, path, parent);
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
    auto top = explodedPlacements(document, view, progress);
    if (!top) return top.error();
    auto nested = explodedNestedMotions(document, view, progress);
    if (!nested) return nested.error();
    std::vector<ExplodeLine> out;
    for (const OccurrencePath& item : items) {
        // The line starts in the reference point of the first radial step of the item, else in the box centre.
        ExplodeReference reference = ExplodeReference::BoxCenter;
        for (const ExplodeStep& st : view.steps) {
            if (st.kind != ExplodeKind::Radial) continue;
            if ((item.size() == 1 && std::find(st.occurrences.begin(), st.occurrences.end(), item[0]) != st.occurrences.end()) ||
                std::find(st.nested.begin(), st.nested.end(), item) != st.nested.end()) {
                reference = st.reference;
                break;
            }
        }
        auto c0 = refs.point(item, reference);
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
        // The top-level motions come first, then the motions of the nested prefixes (see placedParts).
        for (std::size_t len = 1; len <= item.size(); ++len) {
            const OccurrencePath prefix(item.begin(), item.begin() + static_cast<std::ptrdiff_t>(len));
            for (std::size_t s = 0; s < view.steps.size(); ++s) {
                const ExplodeStep& st = view.steps[s];
                const bool hit = len == 1 ? std::find(st.occurrences.begin(), st.occurrences.end(), item[0]) != st.occurrences.end()
                                          : std::find(st.nested.begin(), st.nested.end(), prefix) != st.nested.end();
                if (!hit) continue;
                if (auto c = checkStep(st, s); !c) return c.error();
                const double f = stepFraction(view, s, progress);
                if (!(f > 0.0)) continue;
                int segments = 1;
                if (st.kind == ExplodeKind::Rotate)
                    segments = std::max(1, static_cast<int>(std::ceil(options.arcSegments * std::abs(st.angle * f) / (2.0 * kPi))));
                const Transform parent =
                    len == 1 ? Transform::identity() : explodedParent(document, prefix, top.value(), nested.value());
                Vec3 end = p;
                for (int k = 1; k <= segments; ++k) {
                    auto d = len == 1 ? stepMotion(st, f * k / segments, s, refs, prefix)
                                      : nestedMotion(document, st, f * k / segments, s, refs, prefix, parent);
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

namespace {

// Intersections of the parts of an exploded view: pairs that already intersect in the assembled state
// (threads, interference fits) are not counted.
class ExplodeClashes {
public:
    static Result<ExplodeClashes> build(const AssemblyDocument& document) {
        auto scene = CollisionScene::build(document);
        if (!scene) return scene.error();
        auto base = scene.value().findContacts();
        if (!base) return base.error();
        ExplodeClashes out(std::move(scene).value());
        for (const CollisionContact& c : base.value()) out.ignored_.insert(std::minmax(c.a, c.b));
        try {
            for (std::size_t i = 0; i < out.scene_.partCount(); ++i) {
                Bnd_Box box;
                BRepBndLib::AddOptimal(out.scene_.part(i).shape, box, false, false);
                out.boxes_.push_back(box);
            }
        } catch (const Standard_Failure& e) {
            return Error{ErrorCode::OperationFailed, std::string("OCCT exception while measuring parts: ") + e.what()};
        }
        return out;
    }

    // Ignores a pair that no distance can separate.
    void ignore(std::size_t i, std::size_t j) { ignored_.insert(std::minmax(i, j)); }
    OccurrenceId topOf(std::size_t i) const { return scene_.part(i).path[0]; }
    const OccurrencePath& path(std::size_t i) const { return scene_.part(i).path; }

    static gp_Trsf trsf(const Transform& t) {
        gp_Trsf out;
        const Mat3 r = t.rotation.toRotationMatrix();
        out.SetValues(r(0, 0), r(0, 1), r(0, 2), t.position.x(), r(1, 0), r(1, 1), r(1, 2), t.position.y(), r(2, 0), r(2, 1),
                      r(2, 2), t.position.z());
        return out;
    }

    // Box of a part moved with its top-level occurrence.
    Bnd_Box movedBox(const std::map<OccurrenceId, Transform>& motion, std::size_t i) const {
        return boxes_[i].Transformed(trsf(motion.at(topOf(i))));
    }

    // Colliding pairs at the motions (of the top-level occurrences, from the assembled state).
    Result<std::vector<std::pair<std::size_t, std::size_t>>> at(const std::map<OccurrenceId, Transform>& motion) const {
        std::vector<std::pair<std::size_t, std::size_t>> out;
        try {
            for (std::size_t i = 0; i < scene_.partCount(); ++i)
                for (std::size_t j = i + 1; j < scene_.partCount(); ++j) {
                    if (!scene_.testable(i, j) || ignored_.count({i, j})) continue;
                    const Transform& a = motion.at(topOf(i));
                    const Transform& b = motion.at(topOf(j));
                    // The same motion keeps the assembled relation of the pair.
                    if ((a.position - b.position).norm() < 1e-9 && a.rotation.angularDistance(b.rotation) < 1e-9) continue;
                    if (movedBox(motion, i).IsOut(movedBox(motion, j))) continue;
                    auto hit = scene_.shapesOverlap(scene_.part(i).shape.Moved(TopLoc_Location(trsf(a))),
                                                    scene_.part(j).shape.Moved(TopLoc_Location(trsf(b))), nullptr, false);
                    if (!hit) return hit.error();
                    if (hit.value()) out.emplace_back(i, j);
                }
        } catch (const Standard_Failure& e) {
            return Error{ErrorCode::OperationFailed, std::string("OCCT exception while testing the exploded parts: ") + e.what()};
        }
        return out;
    }

private:
    explicit ExplodeClashes(CollisionScene scene) : scene_(std::move(scene)) {}
    CollisionScene scene_;
    std::vector<Bnd_Box> boxes_;
    std::set<std::pair<std::size_t, std::size_t>> ignored_;
};

Result<std::map<OccurrenceId, Transform>> topMotions(const AssemblyDocument& document, const ExplodedView& view,
                                                     double progress) {
    auto top = explodedPlacements(document, view, progress);
    if (!top) return top.error();
    for (const Occurrence& o : document.topLevel()) {
        Transform& t = top.value()[o.id];
        t = t * o.placement.inverse();
    }
    return top;
}

double boxExtremum(const Bnd_Box& box, const Vec3& d, bool maximum) {
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    double out = 0.0;
    const double lo[3] = {x0, y0, z0};
    const double hi[3] = {x1, y1, z1};
    for (int k = 0; k < 3; ++k) out += d[k] * ((d[k] >= 0.0) == maximum ? hi[k] : lo[k]);
    return out;
}

// Increases the distances of `view` until the exploded state is free of intersections, then looks for
// intersections on the way.
Status avoidExplodeCollisions(const AssemblyDocument& document, ExplodedView& view, double gap,
                              std::vector<ExplodePathCollision>* report) {
    auto clashes = ExplodeClashes::build(document);
    if (!clashes) return Status::failure(clashes.error().code, clashes.error().message);
    ExplodeClashes& test = clashes.value();
    const auto fail = [](const Error& e) { return Status::failure(e.code, e.message); };
    const auto left = [&](std::size_t i, std::size_t j) {
        if (report) report->push_back({test.path(i), test.path(j), view.fullProgress(), true});
        test.ignore(i, j);
    };
    constexpr int kIterations = 200;
    for (int iteration = 0;; ++iteration) {
        auto motion = topMotions(document, view, view.fullProgress());
        if (!motion) return fail(motion.error());
        auto hits = test.at(motion.value());
        if (!hits) return fail(hits.error());
        if (hits.value().empty()) break;
        const auto [i, j] = hits.value().front();
        if (iteration >= kIterations) {
            for (const auto& [a, b] : hits.value()) left(a, b);
            break;
        }
        const OccurrenceId a = test.topOf(i);
        const OccurrenceId b = test.topOf(j);
        const auto moves = [](const ExplodeStep& st, OccurrenceId id) {
            return std::find(st.occurrences.begin(), st.occurrences.end(), id) != st.occurrences.end();
        };
        if (view.steps.front().kind == ExplodeKind::Radial) {
            // One distance for all: growing it spreads the occurrences apart around the axis.
            ExplodeStep& st = view.steps.front();
            if ((!moves(st, a) && !moves(st, b)) || iteration >= kIterations / 4) {
                left(i, j);
                continue;
            }
            st.distance += std::max(gap, 1.0) * (1.0 + iteration / 8);
            continue;
        }
        // The last step (the deepest child) that moves exactly one of the two.
        bool separated = false;
        for (std::size_t s = view.steps.size(); s-- > 0 && !separated;) {
            ExplodeStep& st = view.steps[s];
            if (moves(st, a) == moves(st, b)) continue;
            const std::size_t mover = moves(st, a) ? i : j;
            const std::size_t other = mover == i ? j : i;
            const Vec3 d = st.direction.normalized();
            const double push = boxExtremum(test.movedBox(motion.value(), other), d, true) -
                                boxExtremum(test.movedBox(motion.value(), mover), d, false) + gap;
            st.distance += std::max(push, std::max(gap, 1.0));
            separated = true;
        }
        if (!separated) left(i, j);
    }
    if (!report) return ok();
    const std::size_t stages = view.sequential ? view.steps.size() : 1;
    const int samples = view.sequential ? 10 : 20;
    std::set<std::pair<OccurrencePath, OccurrencePath>> seen;
    for (const ExplodePathCollision& c : *report) seen.insert({c.a, c.b});
    for (std::size_t stage = 0; stage < stages; ++stage)
        for (int k = 1; k <= samples; ++k) {
            const double progress = static_cast<double>(stage) + static_cast<double>(k) / samples;
            if (stage + 1 == stages && k == samples) break;  // the exploded state is done above
            auto motion = topMotions(document, view, progress);
            if (!motion) return fail(motion.error());
            auto hits = test.at(motion.value());
            if (!hits) return fail(hits.error());
            for (const auto& [i, j] : hits.value())
                if (seen.insert({test.path(i), test.path(j)}).second)
                    report->push_back({test.path(i), test.path(j), progress, false});
        }
    return ok();
}

}  // namespace

Result<ExplodedView> autoExplodedView(const AssemblyDocument& document, const AutoExplodeOptions& options,
                                      std::vector<ExplodePathCollision>* collisions) {
    if (collisions) collisions->clear();
    const auto finish = [&](ExplodedView out) -> Result<ExplodedView> {
        if (options.avoidCollisions)
            if (auto s = avoidExplodeCollisions(document, out, options.gap, collisions); !s) return s.error();
        return out;
    };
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
        step.reference = ExplodeReference::MassCenter;
        for (OccurrenceId id : nodes) {
            auto mass = refs.massCenter({id});
            if (!mass) return mass.error();
            Vec3 v = mass.value() - options.pivot;
            v -= a * a.dot(v);
            if (v.norm() > 1e-9) step.occurrences.push_back(id);
        }
        if (step.occurrences.empty()) return Error{ErrorCode::InvalidInput, "every occurrence lies on the radial axis"};
        view.steps.push_back(std::move(step));
        return finish(std::move(view));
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
    return finish(std::move(view));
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
