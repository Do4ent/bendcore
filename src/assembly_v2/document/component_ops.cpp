// Component operations: restructuring (form / dissolve a subassembly, move a component between
// levels of the tree), copy with mates and free movement
// (docs/assembly/ASSEMBLY_DOCUMENT.md, section 19).
//
// Every operation is a transaction: on an error the document returns to the state before the call.
// The world position of every moved component is preserved and checked at the end of the move.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status ok() { return std::monostate{}; }
Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }
std::string occName(OccurrenceId id) { return "occurrence " + std::to_string(id); }

bool startsWith(const OccurrencePath& path, const OccurrencePath& prefix) {
    return path.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), path.begin());
}

bool pathHas(const OccurrencePath& path, OccurrenceId id) { return std::find(path.begin(), path.end(), id) != path.end(); }

OccurrencePath concat(const OccurrencePath& a, const OccurrencePath& b) {
    OccurrencePath out = a;
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

OccurrencePath tail(const OccurrencePath& p, std::size_t from) {
    return from >= p.size() ? OccurrencePath{} : OccurrencePath(p.begin() + static_cast<std::ptrdiff_t>(from), p.end());
}

// Deviation of two poses: position distance (mm) and rotation angle (rad) summed.
double poseDeviation(const Transform& a, const Transform& b) {
    return (a.position - b.position).norm() + a.rotation.angularDistance(b.rotation);
}

constexpr double kKeepTolerance = 1e-7;  // mm + rad: a move that shifts a component further is refused

}  // namespace

// ---------------------------------------------------------------- free functions

Result<WorldAxis> axisFromPointTriple(const Vec3& p1, const Vec3& p2, const Vec3& p3) {
    if (!p1.allFinite() || !p2.allFinite() || !p3.allFinite())
        return Error{ErrorCode::InvalidInput, "the points of an axis must be finite"};
    const Vec3 a = p1 - p2;
    const Vec3 b = p3 - p2;
    const Vec3 n = a.cross(b);
    if (!(n.norm() > 1e-9 * std::max(a.norm() * b.norm(), 1e-12)) || a.norm() == 0.0 || b.norm() == 0.0)
        return Error{ErrorCode::InvalidInput, "the three points lie on one line: they define no plane and no axis"};
    return WorldAxis{p2, n.normalized()};
}

Transform rotationAboutAxis(const WorldAxis& axis, double radians) {
    const Vec3 d = axis.direction.normalized();
    const Quat q(Eigen::AngleAxisd(radians, d));
    return Transform{axis.point - q * axis.point, q};
}

Transform translationAlongAxis(const Vec3& direction, double distance) {
    return Transform::fromTranslation(direction.normalized() * distance);
}

namespace {

// Frame of a point triple: origin p1, X toward p2, plane XY through p3.
Result<Transform> tripleFrame(const std::array<Vec3, 3>& p) {
    const Vec3 u = p[1] - p[0];
    const Vec3 v = p[2] - p[0];
    const Vec3 w = u.cross(v);
    if (!(u.norm() > 0.0) || !(w.norm() > 1e-9 * u.norm() * std::max(v.norm(), 1e-12)))
        return Error{ErrorCode::InvalidInput, "the three points are degenerate: they lie on one line or coincide"};
    const Vec3 ex = u.normalized();
    const Vec3 ez = w.normalized();
    const Vec3 ey = ez.cross(ex);
    Mat3 r;
    r.col(0) = ex;
    r.col(1) = ey;
    r.col(2) = ez;
    return Transform{p[0], Quat(r)};
}

}  // namespace

Result<Transform> tripleAlignment(const std::array<Vec3, 3>& from, const std::array<Vec3, 3>& to, double tolerance) {
    for (const auto& t : {from, to})
        for (const Vec3& p : t)
            if (!p.allFinite()) return Error{ErrorCode::InvalidInput, "the points must be finite"};
    auto ff = tripleFrame(from);
    if (!ff) return ff.error();
    auto ft = tripleFrame(to);
    if (!ft) return ft.error();
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3;
        if (std::abs((from[i] - from[j]).norm() - (to[i] - to[j]).norm()) > tolerance)
            return Error{ErrorCode::InvalidInput, "the point triples are not congruent: distances between points differ"};
    }
    return ft.value() * ff.value().inverse();
}

double snapToStep(double value, double step) {
    if (!(step > 0.0) || !std::isfinite(step)) return value;
    return std::round(value / step) * step;
}

std::optional<Vec3> snapToCoordinateAxis(const Vec3& v, double toleranceRadians) {
    const double n = v.norm();
    if (!(n > 0.0) || !v.allFinite()) return std::nullopt;
    int best = 0;
    for (int i = 1; i < 3; ++i)
        if (std::abs(v[i]) > std::abs(v[best])) best = i;
    const double angle = std::acos(std::min(1.0, std::abs(v[best]) / n));
    if (angle > toleranceRadians) return std::nullopt;
    Vec3 out = Vec3::Zero();
    out[best] = v[best];
    return out;
}

// ---------------------------------------------------------------- component operations

struct ComponentOps {
    using Doc = AssemblyDocument;
    using MateList = std::vector<DocumentMate>;

    // ---- lookups

    static std::vector<std::pair<DefinitionId, MateList*>> lists(Doc& d) {
        std::vector<std::pair<DefinitionId, MateList*>> out{{d.root(), &d.mates_}};
        for (Definition& def : d.definitions_)
            if (def.id != d.root() && !def.external && !def.mates.empty()) out.emplace_back(def.id, &def.mates);
        return out;
    }

    // The path of `abs` as seen from the assembly `container`: its suffix from the first occurrence
    // that belongs to the container.
    static std::optional<OccurrencePath> relTo(const Doc& d, DefinitionId container, const OccurrencePath& abs) {
        for (std::size_t i = 0; i < abs.size(); ++i)
            if (d.parentOf(abs[i]) == std::optional<DefinitionId>(container)) return tail(abs, i);
        return std::nullopt;
    }

    // Terminal definition of an absolute path (from the top level), checking that it starts there.
    static Result<DefinitionId> validate(const Doc& d, const OccurrencePath& path) {
        if (path.empty()) return Error{ErrorCode::InvalidInput, "occurrence path is empty"};
        if (d.parentOf(path[0]) != std::optional<DefinitionId>(d.root()))
            return Error{ErrorCode::InvalidInput, occName(path[0]) + " is not a top-level occurrence: paths start at the top level"};
        return d.terminalDefinition(path);
    }

    static Result<DefinitionId> parentDefinition(const Doc& d, const OccurrencePath& prefix) {
        if (prefix.empty()) return d.root();
        auto t = validate(d, prefix);
        if (!t) return t.error();
        if (d.definitions_[t.value()].kind != DefinitionKind::Assembly)
            return Error{ErrorCode::InvalidInput, "the parent '" + d.definitions_[t.value()].name + "' is not an assembly"};
        return t.value();
    }

    static Status checkParentEditable(const Doc& d, DefinitionId parent) {
        if (d.isReadOnlyAssembly(parent))
            return fail(ErrorCode::InvalidInput, "subassembly '" + d.definitions_[parent].name +
                                                     "' comes from an external document and is read-only");
        return ok();
    }

    static bool inPattern(const Doc& d, OccurrenceId id) {
        const auto uses = [&](const ComponentPattern& p) {
            return p.seed == id || p.reference == std::optional<OccurrenceId>(id) ||
                   std::find(p.instances.begin(), p.instances.end(), id) != p.instances.end();
        };
        if (std::any_of(d.patterns_.begin(), d.patterns_.end(), uses)) return true;
        for (const Definition& def : d.definitions_)
            if (std::any_of(def.patterns.begin(), def.patterns.end(), uses)) return true;
        return false;
    }

    static void leavesOf(const Doc& d, DefinitionId def, OccurrencePath& rel, std::vector<OccurrencePath>& out) {
        for (const Occurrence& o : d.definitions_[def].occurrences) {
            rel.push_back(o.id);
            if (d.definitions_[o.definition].kind == DefinitionKind::Part) out.push_back(rel);
            else leavesOf(d, o.definition, rel, out);
            rel.pop_back();
        }
    }

    static Transform chain(const Doc& d, const OccurrencePath& rel) {
        Transform acc = Transform::identity();
        for (OccurrenceId id : rel) acc = acc * d.findOccurrence(id)->placement;
        return acc;
    }

    // ---- captured state of a component

    struct Leaf {
        OccurrencePath rel;  // relative to the component (empty for a part)
        Transform world;
        bool fixed = false;
    };
    struct Captured {
        Transform world;  // the component in the world (rigid chain of placements)
        bool isPart = true;
        bool flexibleSource = false;  // the component is a flexible subassembly or sits in one
        std::vector<Leaf> leaves;
        bool anyFixed() const {
            return std::any_of(leaves.begin(), leaves.end(), [](const Leaf& l) { return l.fixed; });
        }
    };

    static Captured capture(const Doc& d, const OccurrencePath& abs) {
        Captured c;
        const Occurrence* x = d.findOccurrence(abs.back());
        const Definition& xd = d.definitions_[x->definition];
        const Occurrence* top = d.findOccurrence(abs[0]);
        const bool inFlexible = abs.size() > 1 && top->flexible;
        c.world = abs.size() == 1 ? x->placement : d.worldPlacement(abs).value();
        c.isPart = xd.kind == DefinitionKind::Part;
        const auto flag = [&](const OccurrencePath& key) {
            auto it = top->flexComponents.find(key);
            return it != top->flexComponents.end() && it->second.fixed;
        };
        if (c.isPart) {
            Leaf l;
            if (abs.size() == 1) {
                l.world = x->placement;
                l.fixed = x->fixed;
            } else if (inFlexible) {
                const OccurrencePath key = tail(abs, 1);
                l.world = top->placement * d.flexiblePlacementOf(*top, key);
                l.fixed = flag(key);
                c.world = l.world;
                c.flexibleSource = true;
            } else {
                l.world = c.world;
            }
            c.leaves.push_back(l);
            return c;
        }
        std::vector<OccurrencePath> rels;
        OccurrencePath scratch;
        leavesOf(d, x->definition, scratch, rels);
        const bool ownFlexible = abs.size() == 1 && x->flexible;
        c.flexibleSource = ownFlexible || inFlexible;
        for (const OccurrencePath& rel : rels) {
            Leaf l;
            l.rel = rel;
            if (ownFlexible) {
                l.world = x->placement * d.flexiblePlacementOf(*x, rel);
                auto it = x->flexComponents.find(rel);
                l.fixed = it != x->flexComponents.end() && it->second.fixed;
            } else if (inFlexible) {
                const OccurrencePath key = concat(tail(abs, 1), rel);
                l.world = top->placement * d.flexiblePlacementOf(*top, key);
                l.fixed = flag(key);
            } else {
                l.world = c.world * chain(d, rel);
                l.fixed = abs.size() == 1 && x->fixed;
            }
            c.leaves.push_back(std::move(l));
        }
        return c;
    }

    // ---- path rewriting

    struct Rewrite {
        OccurrencePath oldPath;  // absolute
        OccurrencePath newPath;  // absolute
        // The moved occurrence is still in its old parent while the references are rewritten.
        OccurrenceId moved = 0;
        DefinitionId newParentDefinition = 0;
        // World poses of the old and the new parent (identity for the top level).
        Transform oldParentWorld = Transform::identity();
        Transform newParentWorld = Transform::identity();
    };

    // relTo for the new path of a move (the moved occurrence already belongs to its new parent).
    static std::optional<OccurrencePath> relToAfter(const Doc& d, DefinitionId container, const Rewrite& r) {
        for (std::size_t i = 0; i < r.newPath.size(); ++i) {
            const OccurrenceId id = r.newPath[i];
            const std::optional<DefinitionId> parent =
                id == r.moved ? std::optional<DefinitionId>(r.newParentDefinition) : d.parentOf(id);
            if (parent == std::optional<DefinitionId>(container)) return tail(r.newPath, i);
        }
        return std::nullopt;
    }

    static void rewriteAbsolute(OccurrencePath& p, const Rewrite& r) {
        if (startsWith(p, r.oldPath)) p = concat(r.newPath, tail(p, r.oldPath.size()));
    }

    // The component paths inside the parameters of a pipeline route or a harness (keys "component" with an
    // array of ids: ports, the 3D sketch, the points of branches and junctions).
    template <class Fn>
    static bool forEachJsonPath(nlohmann::json& j, const Fn& fn) {
        bool changed = false;
        if (j.is_object() || j.is_array())
            for (auto& item : j.items()) {
                nlohmann::json& v = item.value();
                if (j.is_object() && item.key() == "component" && v.is_array() &&
                    std::all_of(v.begin(), v.end(), [](const nlohmann::json& id) { return id.is_number_unsigned(); })) {
                    OccurrencePath p = v.get<OccurrencePath>();
                    const OccurrencePath before = p;
                    fn(p);
                    if (p != before) {
                        v = p;
                        changed = true;
                    }
                } else {
                    changed = forEachJsonPath(v, fn) || changed;
                }
            }
        return changed;
    }

    // Every stored component path that starts at the root: sensors, measurements, display states,
    // assembly features, hole series, dimension chains, pipeline routes and harnesses (mates and exploded views apart).
    template <class Fn>
    static void forEachStoredPath(Doc& d, const Fn& fn) {
        for (AssemblySensor& s : d.sensors_) {
            for (OccurrencePath& p : s.a) fn(p);
            for (OccurrencePath& p : s.b) fn(p);
        }
        for (SavedAssemblyMeasurement& m : d.measurements_) {
            fn(m.a.path);
            if (m.b) fn(m.b->path);
        }
        for (DisplayState& st : d.displayStates_)
            for (DisplayEntry& e : st.entries) fn(e.path);
        for (AssemblyFeature& f : d.features_) {
            for (OccurrencePath& p : f.targets) fn(p);
            for (GeometryRef& g : f.edges) fn(g.path);
            if (f.placement.face) fn(f.placement.face->path);
        }
        for (HoleSeries& h : d.series_) {
            for (OccurrencePath& p : h.spec.parts) fn(p);
            if (h.spec.start.face) fn(h.spec.start.face->path);
            for (HoleSeriesMember& m : h.members) fn(m.path);
        }
        // Dimension chains (F10): the closing elements and the elements of every link; a reference by an array
        // instance has no path of its own.
        for (ToleranceChain& c : d.toleranceChains_) {
            const auto ref = [&](GeometryRef& g) {
                if (!g.path.empty()) fn(g.path);
            };
            ref(c.a);
            ref(c.b);
            for (ChainLink& l : c.links) {
                ref(l.from);
                ref(l.to);
            }
        }
        // Shells of the shrinkwrap command: the wrapped occurrence and the paths of its rules.
        for (Definition& def : d.definitions_)
            if (def.shrinkwrap) {
                fn(def.shrinkwrap->source);
                for (OccurrencePath& p : def.shrinkwrap->rules.exclude) fn(p);
                for (OccurrencePath& p : def.shrinkwrap->rules.keep) fn(p);
            }
        // Representations of the large-assembly view (rules that exclude components by hand).
        for (SimplifiedRepresentation& r : d.representations_) {
            for (OccurrencePath& p : r.rules.exclude) fn(p);
            for (OccurrencePath& p : r.rules.keep) fn(p);
        }
        // Components bound to the layout sketch: a binding holds the id of a top-level component; a component moved into
        // a subassembly leaves the binding with its path (it is not driven any more), one moved back is driven again.
        if (d.layout_)
            for (LayoutBinding& b : d.layout_->bindings) {
                OccurrencePath p = b.path.empty() ? OccurrencePath{b.occurrence} : b.path;
                fn(p);
                if (p.size() == 1) {
                    b.occurrence = p[0];
                    b.path.clear();
                } else if (!p.empty()) {
                    b.path = p;
                    b.occurrence = p.back();
                }
            }
        const auto params = [&](std::string& text) {
            nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
            if (!j.is_discarded() && forEachJsonPath(j, fn)) text = j.dump();
        };
        for (PipeRouteRecord& r : d.pipeRoutes_) params(r.params);
        for (HarnessRecord& r : d.harnesses_) params(r.params);
    }

    // The components of a dissolved shared subassembly are copies with new ids: the references of the
    // parents to the components of this occurrence follow the copies.
    static void remapCopies(Doc& d, const OccurrencePath& path, const std::map<OccurrenceId, OccurrenceId>& ids) {
        const auto remapFrom = [&](OccurrencePath& p, const OccurrencePath& sub) {
            if (p.size() > sub.size() && startsWith(p, sub))
                if (auto it = ids.find(p[sub.size()]); it != ids.end()) p[sub.size()] = it->second;
        };
        // Mate lists of the root and of every definition above the subassembly, relative to each.
        for (std::size_t level = 0; level < path.size(); ++level) {
            const DefinitionId container = level == 0 ? d.root() : d.findOccurrence(path[level - 1])->definition;
            const OccurrencePath rel = tail(path, level);
            for (auto& [c, list] : lists(d))
                if (c == container)
                    for (DocumentMate& m : *list)
                        for (std::size_t k = 0; k < m.spec.sideCount(); ++k) remapFrom(m.spec.side(k).path, rel);
        }
        forEachStoredPath(d, [&](OccurrencePath& p) { remapFrom(p, path); });
        for (ExplodedView& v : d.views_)
            for (ExplodeStep& s : v.steps)
                for (OccurrencePath& p : s.nested) remapFrom(p, path);
    }

    // Rewrites the references to a moved component in mate lists, sensors, measurements and exploded views.
    static void rewriteReferences(Doc& d, const Rewrite& r, MoveToParentReport& report) {
        std::set<MateId> dropped;
        for (auto& [container, list] : lists(d)) {
            const auto oldRel = relTo(d, container, r.oldPath);
            if (!oldRel) continue;
            const auto newRel = relToAfter(d, container, r);
            for (DocumentMate& m : *list) {
                bool touched = false;
                bool lost = false;
                for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
                    GeometryRef& side = m.spec.side(k);
                    if (!startsWith(side.path, *oldRel)) continue;
                    if (!newRel) {
                        lost = true;
                    } else {
                        side.path = concat(*newRel, tail(side.path, oldRel->size()));
                        touched = true;
                    }
                }
                if (lost) dropped.insert(m.id);
                else if (touched) report.rewritten.push_back(m.id);
            }
        }
        report.dropped.assign(dropped.begin(), dropped.end());
        if (!dropped.empty()) d.eraseMatesIf([&](const DocumentMate& m) { return dropped.count(m.id) > 0; });
        forEachStoredPath(d, [&](OccurrencePath& p) { rewriteAbsolute(p, r); });
        for (ExplodedView& v : d.views_) rewriteSteps(v, r);
    }

    // The parameters of a step as they act in the world on an occurrence whose parent stands at `parent`.
    static ExplodeStep inWorld(ExplodeStep s, const Transform& parent) {
        s.direction = parent.rotation * s.direction;
        s.axis = parent.rotation * s.axis;
        s.pivot = parent.applyToPoint(s.pivot);
        return s;
    }

    static bool sameMotion(const ExplodeStep& a, const ExplodeStep& b) {
        constexpr double tol = 1e-9;
        if (a.kind == ExplodeKind::Linear) return (a.direction - b.direction).norm() < tol;
        return (a.axis - b.axis).norm() < tol && (a.pivot - b.pivot).norm() < tol;
    }

    // Exploded-view steps of the moved component: it keeps its motion in the world. When the frame of
    // its step would now turn the motion (a turned new or old parent), the component gets a step of
    // its own with the world parameters.
    static void rewriteSteps(ExplodedView& v, const Rewrite& r) {
        for (std::size_t i = 0; i < v.steps.size(); ++i) {
            ExplodeStep& s = v.steps[i];
            const bool wasTop = r.oldPath.size() == 1 &&
                                std::find(s.occurrences.begin(), s.occurrences.end(), r.oldPath[0]) != s.occurrences.end();
            const bool wasNested =
                r.oldPath.size() > 1 && std::find(s.nested.begin(), s.nested.end(), r.oldPath) != s.nested.end();
            // Entries below the moved component keep their parents' world poses: only the path changes.
            for (OccurrencePath& p : s.nested)
                if (p != r.oldPath) rewriteAbsolute(p, r);
            if (!wasTop && !wasNested) continue;

            const bool local = s.frame == ExplodeFrame::Parent;
            const ExplodeStep world = wasNested && local ? inWorld(s, r.oldParentWorld) : s;
            const bool nowNested = r.newPath.size() > 1;
            const ExplodeStep now = nowNested && local ? inWorld(s, r.newParentWorld) : s;
            const bool keeps = sameMotion(world, now);

            if (wasTop) s.occurrences.erase(std::find(s.occurrences.begin(), s.occurrences.end(), r.oldPath[0]));
            else s.nested.erase(std::find(s.nested.begin(), s.nested.end(), r.oldPath));
            ExplodeStep* target = &s;
            if (!keeps) {
                const bool alone = s.occurrences.empty() && s.nested.empty();
                ExplodeStep own = world;
                own.frame = ExplodeFrame::World;
                own.occurrences.clear();
                own.nested.clear();
                if (alone) {
                    s = std::move(own);
                } else {
                    v.steps.insert(v.steps.begin() + static_cast<std::ptrdiff_t>(i) + 1, std::move(own));
                    target = &v.steps[++i];
                }
            }
            if (nowNested) target->nested.push_back(r.newPath);
            else target->occurrences.push_back(r.newPath[0]);
        }
    }

    // ---- stored positions of the inactive configurations

    // The column value a configuration gives to a Fixed or Placement column of `id`, applied to a
    // probe copy of the document (the cell of the row, else the base value).
    static std::optional<Occurrence> columnState(const Doc& d, Doc& probe, const std::string& key, OccurrenceId id) {
        std::optional<Occurrence> out;
        const auto row = d.configurations_.rowOf(key);
        for (std::size_t k = 0; k < d.configurations_.columns.size(); ++k) {
            const AssemblyConfigurationColumn& c = d.configurations_.columns[k];
            if (c.target != id || (c.kind != AssemblyColumnKind::Fixed && c.kind != AssemblyColumnKind::Placement)) continue;
            std::string value = row ? d.configurations_.rows[*row].cells[k] : std::string();
            if (value.empty() && k < d.configurationBase_.size()) value = d.configurationBase_[k];
            if (value.empty()) continue;
            if (!out) *probe.findOccurrenceMutable(id) = *d.findOccurrence(id);
            ConfigurationActivation report;
            if (auto w = probe.writeColumnValue(c, value, {}, report); !w) continue;  // validated on setting the table
            out = *probe.findOccurrence(id);
        }
        return out;
    }

    static bool hasPositionColumn(const Doc& d, OccurrenceId id) {
        return std::any_of(d.configurations_.columns.begin(), d.configurations_.columns.end(), [&](const AssemblyConfigurationColumn& c) {
            return c.target == id && (c.kind == AssemblyColumnKind::Fixed || c.kind == AssemblyColumnKind::Placement);
        });
    }

    // The top-level occurrence `id` as configuration `key` places it: stored position, then columns.
    static Occurrence topIn(const Doc& d, Doc& probe, const std::string& key, OccurrenceId id) {
        Occurrence o = *d.findOccurrence(id);
        if (auto it = d.configurationPlacements_.find(key); it != d.configurationPlacements_.end())
            if (auto p = it->second.find(id); p != it->second.end()) o.placement = p->second;
        if (auto it = d.configurationFlexPlacements_.find(key); it != d.configurationFlexPlacements_.end())
            if (auto f = it->second.find(id); f != it->second.end())
                for (const auto& [path, pose] : f->second) o.flexComponents[path] = pose;
        if (auto c = columnState(d, probe, key, id)) {
            for (std::size_t k = 0; k < d.configurations_.columns.size(); ++k) {
                const AssemblyConfigurationColumn& col = d.configurations_.columns[k];
                if (col.target != id) continue;
                if (col.kind == AssemblyColumnKind::Placement) o.placement = c->placement;
                if (col.kind == AssemblyColumnKind::Fixed) o.fixed = c->fixed;
            }
        }
        return o;
    }

    // Position of the moved component and of its parts in an inactive configuration.
    struct KeptState {
        std::string key;  // designation, "" - the base values
        Transform world;  // the component
        std::vector<Leaf> leaves;
    };

    static std::vector<KeptState> keptStates(const Doc& d, const OccurrencePath& source, const Captured& cap) {
        const OccurrenceId topId = source[0];
        std::set<std::string> keys;
        for (const auto& [key, placements] : d.configurationPlacements_)
            if (placements.count(topId)) keys.insert(key);
        for (const auto& [key, flex] : d.configurationFlexPlacements_)
            if (flex.count(topId)) keys.insert(key);
        if (hasPositionColumn(d, topId)) {
            keys.insert(std::string());
            for (const AssemblyConfiguration& row : d.configurations_.rows) keys.insert(row.designation);
        }
        keys.erase(d.configurations_.active);
        std::vector<KeptState> out;
        if (keys.empty()) return out;
        Doc probe = d;
        const Occurrence* current = d.findOccurrence(topId);
        for (const std::string& key : keys) {
            const Occurrence top = topIn(d, probe, key, topId);
            KeptState k;
            k.key = key;
            const OccurrencePath below = tail(source, 1);
            const auto poseOf = [&](const OccurrencePath& rel) {
                auto it = top.flexComponents.find(rel);
                if (it != top.flexComponents.end()) return it->second;
                FlexiblePose pose;
                pose.placement = d.flexiblePlacementOf(*current, rel);
                return pose;
            };
            k.world = top.placement * chain(d, below);
            for (const Leaf& l : cap.leaves) {
                Leaf state = l;
                if (top.flexible && !(source.size() == 1 && cap.isPart)) {
                    const FlexiblePose pose = poseOf(concat(below, l.rel));
                    state.world = top.placement * pose.placement;
                    state.fixed = pose.fixed;
                } else {
                    state.world = k.world * chain(d, l.rel);
                    if (source.size() == 1 && cap.isPart) state.fixed = top.fixed;
                }
                k.leaves.push_back(std::move(state));
            }
            if (cap.isPart && !k.leaves.empty()) k.world = k.leaves[0].world;
            out.push_back(std::move(k));
        }
        return out;
    }

    // Writes the kept positions under the new path; returns what the new parent cannot express.
    static std::vector<std::string> restoreStates(Doc& d, const std::vector<KeptState>& states, const OccurrencePath& newAbs) {
        std::vector<std::string> lost;
        if (states.empty()) return lost;
        const OccurrenceId x = newAbs.back();
        const bool destRoot = newAbs.size() == 1;
        const Occurrence destTop = *d.findOccurrence(newAbs[0]);
        Doc probe = d;
        for (const KeptState& k : states) {
            if (destRoot) {
                const Occurrence* o = d.findOccurrence(x);
                d.configurationPlacements_[k.key][x] = k.world;
                if (o->flexible) {
                    auto& poses = d.configurationFlexPlacements_[k.key][x];
                    for (const Leaf& l : k.leaves) {
                        FlexiblePose pose;
                        pose.placement = k.world.inverse() * l.world;
                        pose.placement.rotation.normalize();
                        pose.fixed = l.fixed;
                        poses[l.rel] = pose;
                    }
                } else if (!k.leaves.empty() && d.definitions_[o->definition].kind == DefinitionKind::Part &&
                           k.leaves[0].fixed != o->fixed) {
                    lost.push_back(k.key);
                }
                continue;
            }
            const Occurrence top = topIn(d, probe, k.key, newAbs[0]);
            if (destTop.flexible) {
                d.configurationPlacements_[k.key].emplace(newAbs[0], top.placement);
                auto& poses = d.configurationFlexPlacements_[k.key][newAbs[0]];
                for (const Leaf& l : k.leaves) {
                    FlexiblePose pose;
                    pose.placement = top.placement.inverse() * l.world;
                    pose.placement.rotation.normalize();
                    pose.fixed = l.fixed;
                    poses[concat(tail(newAbs, 1), l.rel)] = pose;
                }
                continue;
            }
            const Transform component = top.placement * chain(d, tail(newAbs, 1));
            const bool differs = std::any_of(k.leaves.begin(), k.leaves.end(), [&](const Leaf& l) {
                return l.fixed || poseDeviation(component * chain(d, l.rel), l.world) > kKeepTolerance;
            });
            if (differs) lost.push_back(k.key);
        }
        return lost;
    }

    static void dropConfigurationPositions(Doc& d, OccurrenceId id) {
        for (auto& [key, placements] : d.configurationPlacements_) placements.erase(id);
        for (auto& [key, flex] : d.configurationFlexPlacements_) {
            flex.erase(id);
            for (auto& [top, poses] : flex)
                for (auto it = poses.begin(); it != poses.end();) it = pathHas(it->first, id) ? poses.erase(it) : std::next(it);
        }
    }

    static void syncAllFlexible(Doc& d) {
        for (Occurrence& o : d.definitions_[d.root()].occurrences)
            if (o.flexible) d.syncFlexible(o);
    }

    // ---- move between levels of the tree

    static Result<MoveToParentReport> move(Doc& d, const OccurrencePath& source, const OccurrencePath& newParent) {
        auto srcDef = validate(d, source);
        if (!srcDef) return srcDef.error();
        const OccurrenceId x = source.back();
        const OccurrencePath oldParent(source.begin(), source.end() - 1);
        const DefinitionId pold = d.parentOf(x).value();
        auto pnewR = parentDefinition(d, newParent);
        if (!pnewR) return pnewR.error();
        const DefinitionId pnew = pnewR.value();
        if (newParent == oldParent || pnew == pold)
            return Error{ErrorCode::InvalidInput, occName(x) + " is already a child of that assembly"};
        if (auto s = checkParentEditable(d, pold); !s) return s.error();
        if (auto s = checkParentEditable(d, pnew); !s) return s.error();
        if (pathHas(newParent, x))
            return Error{ErrorCode::InvalidInput, occName(x) + " cannot be moved into itself"};
        const Occurrence* xo = d.findOccurrence(x);
        const Definition& xd = d.definitions_[xo->definition];
        if (xd.kind == DefinitionKind::Assembly && d.containsDefinition(xo->definition, pnew))
            return Error{ErrorCode::InvalidInput,
                         "moving '" + xo->name + "' into '" + d.definitions_[pnew].name + "' creates a cycle"};
        if (inPattern(d, x))
            return Error{ErrorCode::InvalidInput, "'" + xo->name + "' belongs to a pattern: split the pattern first"};
        for (auto& [container, list] : lists(d))
            for (const DocumentMate& m : *list)
                if (m.spec.type == MateType::Rigid && (pathHas(m.spec.a.path, x) || pathHas(m.spec.b.path, x)))
                    return Error{ErrorCode::InvalidInput, "'" + xo->name + "' is referenced by rigid mate " +
                                                              std::to_string(m.id) + ": a rigid mate needs top-level components"};

        const OccurrencePath newAbs = concat(newParent, {x});
        const bool destRoot = newParent.empty();
        const Occurrence* destTop = destRoot ? nullptr : d.findOccurrence(newParent[0]);
        const bool destFlexible = destTop && destTop->flexible;
        const Captured cap = capture(d, source);
        if (!destRoot && !destFlexible && cap.anyFixed())
            return Error{ErrorCode::InvalidInput, "'" + xo->name + "' is fixed: the fixed state is kept only inside a flexible subassembly"};
        if (!destRoot && !destFlexible && cap.flexibleSource && !cap.isPart)
            return Error{ErrorCode::InvalidInput, "'" + xo->name + "' is a flexible subassembly: it can move only into a flexible subassembly or the top level"};

        if (!destRoot && std::any_of(d.connectors_.begin(), d.connectors_.end(),
                                     [&](const ConnectorRecord& r) { return r.occurrence == x; }))
            return Error{ErrorCode::InvalidInput, "'" + xo->name + "' is a connector of the harness wiring: connectors stay at the top level"};

        const Transform parentWorld = destRoot ? Transform::identity() : d.worldPlacement(newParent).value();
        const Transform newLocal = parentWorld.inverse() * cap.world;

        // The stored positions of the inactive configurations are read before the structure changes.
        d.captureConfiguration();
        const std::vector<KeptState> states = keptStates(d, source, cap);
        const Transform oldParentWorld = oldParent.empty() ? Transform::identity() : d.worldPlacement(oldParent).value();

        MoveToParentReport report;
        rewriteReferences(d, {source, newAbs, x, pnew, oldParentWorld, parentWorld}, report);

        // Structure.
        Occurrence moved = *xo;
        auto& oldOccs = d.definitions_[pold].occurrences;
        oldOccs.erase(std::remove_if(oldOccs.begin(), oldOccs.end(), [&](const Occurrence& o) { return o.id == x; }), oldOccs.end());
        for (Definition& def : d.definitions_)
            for (Occurrence& top : def.occurrences)
                for (auto it = top.flexComponents.begin(); it != top.flexComponents.end();)
                    it = pathHas(it->first, x) ? top.flexComponents.erase(it) : std::next(it);
        moved.placement = newLocal;
        moved.placement.rotation.normalize();
        moved.flexible = false;
        moved.flexComponents.clear();
        moved.fixed = destRoot && cap.isPart && !cap.leaves.empty() && cap.leaves[0].fixed;
        d.definitions_[pnew].occurrences.push_back(moved);
        syncAllFlexible(d);

        if (destRoot && !cap.isPart && cap.flexibleSource) {
            Occurrence* o = d.findOccurrenceMutable(x);
            o->flexible = true;
            d.syncFlexible(*o);
            for (const Leaf& l : cap.leaves) {
                FlexiblePose& pose = o->flexComponents[l.rel];
                pose.placement = o->placement.inverse() * l.world;
                pose.placement.rotation.normalize();
                pose.fixed = l.fixed;
            }
        } else if (destFlexible) {
            Occurrence* top = d.findOccurrenceMutable(newParent[0]);
            for (const Leaf& l : cap.leaves) {
                FlexiblePose& pose = top->flexComponents[concat(tail(newAbs, 1), l.rel)];
                pose.placement = top->placement.inverse() * l.world;
                pose.placement.rotation.normalize();
                pose.fixed = l.fixed;
            }
        }

        // The world positions of the component and of everything below it are kept.
        const Captured after = capture(d, newAbs);
        for (std::size_t i = 0; i < cap.leaves.size(); ++i)
            if (poseDeviation(after.leaves[i].world, cap.leaves[i].world) > kKeepTolerance ||
                after.leaves[i].fixed != cap.leaves[i].fixed)
                return Error{ErrorCode::InvalidInput,
                             "moving '" + xo->name + "' would change the position of a component inside it: make the target subassembly flexible"};

        dropConfigurationPositions(d, x);
        report.lostConfigurations = restoreStates(d, states, newAbs);
        if (!destRoot) {
            // Fixed and Placement columns exist for top-level occurrences only: their values are
            // now kept as stored positions.
            for (std::size_t k = d.configurations_.columns.size(); k-- > 0;) {
                const AssemblyConfigurationColumn& c = d.configurations_.columns[k];
                if (c.target != x || (c.kind != AssemblyColumnKind::Fixed && c.kind != AssemblyColumnKind::Placement)) continue;
                d.configurations_.columns.erase(d.configurations_.columns.begin() + static_cast<std::ptrdiff_t>(k));
                for (AssemblyConfiguration& row : d.configurations_.rows)
                    if (k < row.cells.size()) row.cells.erase(row.cells.begin() + static_cast<std::ptrdiff_t>(k));
                if (k < d.configurationBase_.size())
                    d.configurationBase_.erase(d.configurationBase_.begin() + static_cast<std::ptrdiff_t>(k));
            }
        }
        d.pruneConfigurationColumns();
        report.path = newAbs;
        report.placement = moved.placement;
        return report;
    }

    // ---- forming a subassembly

    static Result<FormSubassemblyReport> form(Doc& d, const FormSubassemblySpec& spec) {
        if (spec.components.empty()) return Error{ErrorCode::InvalidInput, "select at least one component"};
        const OccurrencePath prefix(spec.components[0].begin(), spec.components[0].end() - (spec.components[0].empty() ? 0 : 1));
        std::set<OccurrenceId> selected;
        for (const OccurrencePath& p : spec.components) {
            auto t = validate(d, p);
            if (!t) return t.error();
            if (OccurrencePath(p.begin(), p.end() - 1) != prefix)
                return Error{ErrorCode::InvalidInput, "the selected components must have one parent"};
            if (!selected.insert(p.back()).second)
                return Error{ErrorCode::InvalidInput, "the selection lists " + occName(p.back()) + " twice"};
        }
        auto pd = parentDefinition(d, prefix);
        if (!pd) return pd.error();
        if (auto s = checkParentEditable(d, pd.value()); !s) return s.error();

        // Rigid mates need top-level components: those inside the selection travel into the
        // subassembly, those crossing its border cannot be kept.
        std::vector<DocumentMate> rigid;
        for (auto& [container, list] : lists(d))
            for (auto it = list->begin(); it != list->end();) {
                const bool refA = it->spec.type == MateType::Rigid && selected.count(it->spec.a.path[0]) > 0;
                const bool refB = it->spec.type == MateType::Rigid && selected.count(it->spec.b.path[0]) > 0;
                if (refA && refB && container == pd.value()) {
                    rigid.push_back(std::move(*it));
                    it = list->erase(it);
                } else if (refA || refB) {
                    return Error{ErrorCode::InvalidInput, "rigid mate " + std::to_string(it->id) +
                                                              " crosses the border of the selection: a rigid mate needs top-level components"};
                } else {
                    ++it;
                }
            }

        const bool flexible = spec.flexible && prefix.empty();
        auto def = d.addSubassembly(spec.name);
        if (!def) return def.error();
        const std::string name = spec.name.empty() ? d.definitions_[def.value()].name : spec.name;
        auto occ = d.addOccurrence(def.value(), Transform::identity(), name,
                                   prefix.empty() ? std::optional<DefinitionId>{} : std::optional<DefinitionId>(pd.value()));
        if (!occ) return occ.error();
        if (flexible)
            if (auto s = d.setOccurrenceFlexible(occ.value(), true); !s) return s.error();
        const OccurrencePath target = concat(prefix, {occ.value()});
        std::set<std::string> lost;
        for (const OccurrencePath& p : spec.components) {
            auto r = move(d, p, target);
            if (!r) return r.error();
            lost.insert(r.value().lostConfigurations.begin(), r.value().lostConfigurations.end());
        }

        FormSubassemblyReport report;
        report.lostConfigurations.assign(lost.begin(), lost.end());
        report.occurrence = occ.value();
        report.definition = def.value();
        report.flexible = flexible;
        std::set<MateId> internal;
        for (auto& [container, list] : lists(d)) {
            if (container == def.value()) continue;
            const auto rel = relTo(d, container, target);
            if (!rel) continue;
            for (auto it = list->begin(); it != list->end();) {
                bool all = true;
                bool any = false;
                for (std::size_t k = 0; k < it->spec.sideCount(); ++k) {
                    const OccurrencePath& p = it->spec.side(k).path;
                    const bool inside = startsWith(p, *rel) && p.size() > rel->size();
                    all = all && inside;
                    any = any || startsWith(p, *rel);
                }
                if (all && it->spec.type != MateType::Rigid) {
                    for (std::size_t k = 0; k < it->spec.sideCount(); ++k)
                        it->spec.side(k).path = tail(it->spec.side(k).path, rel->size());
                    internal.insert(it->id);
                    d.definitions_[def.value()].mates.push_back(std::move(*it));
                    it = list->erase(it);
                } else {
                    if (any) report.externalMates.push_back(it->id);
                    ++it;
                }
            }
        }
        for (DocumentMate& m : rigid) {
            internal.insert(m.id);
            d.definitions_[def.value()].mates.push_back(std::move(m));
        }
        for (MateFolder& f : d.mateFolders_)
            f.mates.erase(std::remove_if(f.mates.begin(), f.mates.end(), [&](MateId id) { return internal.count(id) > 0; }),
                          f.mates.end());
        report.internalMates.assign(internal.begin(), internal.end());
        d.pruneConfigurationColumns();
        return report;
    }

    // ---- dissolving a subassembly

    // Embedded copy of a definition with fresh occurrence and mate IDs (the source is left as it is).
    static DefinitionId cloneEmbedded(Doc& d, DefinitionId source, std::map<OccurrenceId, OccurrenceId>& ids) {
        Definition c = d.definitions_[source];
        c.id = static_cast<DefinitionId>(d.definitions_.size());
        c.name = c.name + " (copy)";
        c.source.clear();
        c.external = false;
        c.sourceHash = 0;
        c.variant.reset();
        c.configurations.reset();
        c.patterns.clear();
        for (Occurrence& o : c.occurrences) {
            const OccurrenceId fresh = d.nextOccurrence_++;
            ids[o.id] = fresh;
            o.id = fresh;
            o.sourceId.reset();
            o.pattern.reset();
        }
        for (DocumentMate& m : c.mates) {
            m.id = d.nextMate_++;
            for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
                GeometryRef& side = m.spec.side(k);
                if (!side.path.empty())
                    if (auto it = ids.find(side.path[0]); it != ids.end()) side.path[0] = it->second;
            }
        }
        d.definitions_.push_back(std::move(c));
        return d.definitions_.back().id;
    }

    static Result<DissolveReport> dissolve(Doc& d, const OccurrencePath& path) {
        auto terminal = validate(d, path);
        if (!terminal) return terminal.error();
        const OccurrenceId n = path.back();
        const Occurrence* no = d.findOccurrence(n);
        if (d.definitions_[no->definition].kind != DefinitionKind::Assembly)
            return Error{ErrorCode::InvalidInput, "'" + no->name + "' is a part: only a subassembly can be dissolved"};
        const OccurrencePath prefix(path.begin(), path.end() - 1);
        const DefinitionId pd = d.parentOf(n).value();
        if (auto s = checkParentEditable(d, pd); !s) return s.error();
        if (inPattern(d, n))
            return Error{ErrorCode::InvalidInput, "'" + no->name + "' belongs to a pattern: split the pattern first"};
        for (auto& [container, list] : lists(d))
            for (const DocumentMate& m : *list)
                if (m.spec.type == MateType::Rigid && (pathHas(m.spec.a.path, n) || pathHas(m.spec.b.path, n)))
                    return Error{ErrorCode::InvalidInput, "'" + no->name + "' is referenced by rigid mate " + std::to_string(m.id)};

        DissolveReport report;
        const DefinitionId original = no->definition;
        DefinitionId sub = no->definition;
        std::size_t uses = 0;
        for (const Definition& def : d.definitions_)
            for (const Occurrence& o : def.occurrences) uses += o.definition == sub ? 1 : 0;
        const Definition& sd = d.definitions_[sub];
        const bool derived = std::any_of(d.definitions_.begin(), d.definitions_.end(),
                                         [&](const Definition& x) { return x.variant && x.variant->base == sub; });
        if (!sd.patterns.empty())
            return Error{ErrorCode::InvalidInput, "subassembly '" + sd.name + "' contains patterns: split them before dissolving"};
        const bool single = uses == 1 && !sd.external && sd.source.empty() && !sd.variant && !derived;
        if (!single) {
            // Several occurrences share the definition (or it comes from a file): the components of
            // this occurrence become copies, the definition stays for the others.
            std::map<OccurrenceId, OccurrenceId> ids;
            sub = cloneEmbedded(d, sub, ids);
            Occurrence* o = d.findOccurrenceMutable(n);
            o->definition = sub;
            std::map<OccurrencePath, FlexiblePose> keys;
            for (auto& [key, pose] : o->flexComponents) {
                OccurrencePath k = key;
                if (!k.empty())
                    if (auto it = ids.find(k[0]); it != ids.end()) k[0] = it->second;
                keys[k] = pose;
            }
            o->flexComponents = std::move(keys);
            remapCopies(d, path, ids);
            const auto remap = [&](OccurrencePath k) {
                if (!k.empty())
                    if (auto it = ids.find(k[0]); it != ids.end()) k[0] = it->second;
                return k;
            };
            for (auto& [key, flex] : d.configurationFlexPlacements_) {
                auto it = flex.find(n);
                if (it == flex.end()) continue;
                std::map<OccurrencePath, FlexiblePose> remapped;
                for (const auto& [path, pose] : it->second) remapped[remap(path)] = pose;
                it->second = std::move(remapped);
            }
            // Without other users the source definition goes away: its table columns follow the copies.
            if (uses == 1 && !derived)
                for (AssemblyConfigurationColumn& c : d.configurations_.columns)
                    if (c.kind == AssemblyColumnKind::Suppression || c.kind == AssemblyColumnKind::Configuration ||
                        c.kind == AssemblyColumnKind::Color)
                        if (auto it = ids.find(c.target); it != ids.end()) c.target = it->second;
            report.copied = true;
        }

        // Rigid mates stay with their components; the others become mates of the parent through
        // the occurrence and are rewritten when the components move.
        std::vector<DocumentMate> inner = std::move(d.definitions_[sub].mates);
        d.definitions_[sub].mates.clear();
        std::vector<DocumentMate> rigid;
        MateList& target = pd == d.root() ? d.mates_ : d.definitions_[pd].mates;
        for (DocumentMate& m : inner) {
            if (m.spec.type == MateType::Rigid) {
                rigid.push_back(std::move(m));
                continue;
            }
            for (std::size_t k = 0; k < m.spec.sideCount(); ++k) m.spec.side(k).path = concat({n}, m.spec.side(k).path);
            report.mates.push_back(m.id);
            target.push_back(std::move(m));
        }
        std::vector<OccurrenceId> members;
        for (const Occurrence& o : d.definitions_[sub].occurrences) members.push_back(o.id);
        for (OccurrenceId y : members) {
            auto r = move(d, concat(path, {y}), prefix);
            if (!r) return r.error();
            report.occurrences.push_back(y);
            for (const std::string& key : r.value().lostConfigurations)
                if (std::find(report.lostConfigurations.begin(), report.lostConfigurations.end(), key) ==
                    report.lostConfigurations.end())
                    report.lostConfigurations.push_back(key);
        }
        // Assembly features that machined the whole subassembly machine its components now.
        for (AssemblyFeature& f : d.features_) {
            auto it = std::find(f.targets.begin(), f.targets.end(), path);
            if (it == f.targets.end()) continue;
            it = f.targets.erase(it);
            for (OccurrenceId y : members) it = f.targets.insert(it, concat(prefix, {y})) + 1;
        }
        MateList& after = pd == d.root() ? d.mates_ : d.definitions_[pd].mates;
        for (DocumentMate& m : rigid) {
            report.mates.push_back(m.id);
            after.push_back(std::move(m));
        }
        // Exploded-view steps that moved the subassembly move its components now.
        for (ExplodedView& v : d.views_)
            for (ExplodeStep& s : v.steps) {
                if (path.size() == 1) {
                    auto it = std::find(s.occurrences.begin(), s.occurrences.end(), n);
                    if (it != s.occurrences.end()) {
                        s.occurrences.erase(it);
                        s.occurrences.insert(s.occurrences.end(), members.begin(), members.end());
                    }
                }
                for (auto it = s.nested.begin(); it != s.nested.end();) {
                    if (*it == path) {
                        it = s.nested.erase(it);
                        for (OccurrenceId y : members) it = s.nested.insert(it, concat(prefix, {y})) + 1;
                    } else {
                        ++it;
                    }
                }
            }
        for (ExplodedView& v : d.views_)
            for (ExplodeStep& s : v.steps) s.nested.erase(std::remove_if(s.nested.begin(), s.nested.end(), [&](const OccurrencePath& p) { return startsWith(p, path); }), s.nested.end());
        auto& occs = d.definitions_[pd].occurrences;
        occs.erase(std::remove_if(occs.begin(), occs.end(), [&](const Occurrence& o) { return o.id == n; }), occs.end());
        for (Definition& def : d.definitions_)
            for (Occurrence& top : def.occurrences)
                for (auto it = top.flexComponents.begin(); it != top.flexComponents.end();)
                    it = pathHas(it->first, n) ? top.flexComponents.erase(it) : std::next(it);
        dropConfigurationPositions(d, n);
        d.removeUnusedDefinitions({original, sub});
        syncAllFlexible(d);
        d.pruneConfigurationColumns();
        return report;
    }

    // ---- copy with mates

    static Result<CopyComponentsReport> copy(Doc& d, const CopyComponentsSpec& spec) {
        if (spec.components.empty()) return Error{ErrorCode::InvalidInput, "select at least one component"};
        if (spec.count < 1 || spec.count > 1000) return Error{ErrorCode::InvalidInput, "the number of copies must be from 1 to 1000"};
        if (!spec.step.position.allFinite() || !spec.step.rotation.coeffs().allFinite())
            return Error{ErrorCode::InvalidInput, "the copy step must be finite"};
        const OccurrencePath prefix(spec.components[0].begin(), spec.components[0].end() - (spec.components[0].empty() ? 0 : 1));
        std::vector<OccurrenceId> sources;
        for (const OccurrencePath& p : spec.components) {
            auto t = validate(d, p);
            if (!t) return t.error();
            if (OccurrencePath(p.begin(), p.end() - 1) != prefix)
                return Error{ErrorCode::InvalidInput, "the selected components must have one parent"};
            if (std::find(sources.begin(), sources.end(), p.back()) != sources.end())
                return Error{ErrorCode::InvalidInput, "the selection lists " + occName(p.back()) + " twice"};
            if (d.findOccurrence(p.back())->pattern)
                return Error{ErrorCode::InvalidInput, "'" + d.findOccurrence(p.back())->name + "' is a pattern instance: copy the seed or split the pattern"};
            sources.push_back(p.back());
        }
        auto pd = parentDefinition(d, prefix);
        if (!pd) return pd.error();
        if (auto s = checkParentEditable(d, pd.value()); !s) return s.error();
        const Transform parentWorld = prefix.empty() ? Transform::identity() : d.worldPlacement(prefix).value();
        const std::optional<DefinitionId> parentArg = prefix.empty() ? std::optional<DefinitionId>{} : std::optional<DefinitionId>(pd.value());

        CopyComponentsReport report;
        std::vector<std::map<OccurrenceId, OccurrenceId>> maps;
        Transform cumulative = Transform::identity();
        for (int c = 1; c <= spec.count; ++c) {
            cumulative = spec.step * cumulative;
            std::map<OccurrenceId, OccurrenceId> idMap;
            std::vector<OccurrenceId> made;
            for (OccurrenceId x : sources) {
                const Occurrence src = *d.findOccurrence(x);
                const Transform placement = parentWorld.inverse() * cumulative * parentWorld * src.placement;
                auto id = d.addOccurrence(src.definition, placement, {}, parentArg);
                if (!id) return id.error();
                Occurrence* o = d.findOccurrenceMutable(id.value());
                o->color = src.color;
                o->suppressed = src.suppressed;
                o->designation = src.designation;
                if (src.flexible && prefix.empty()) {
                    o->flexible = true;
                    o->flexComponents = src.flexComponents;
                }
                idMap[x] = id.value();
                made.push_back(id.value());
            }
            maps.push_back(std::move(idMap));
            report.copies.push_back(std::move(made));
        }
        if (!spec.withMates) return report;

        // Mates of the selection: the snapshot is taken before the copies add their own.
        struct Item {
            DefinitionId container;
            DocumentMate mate;
            std::map<OccurrenceId, OccurrencePath> rel;  // selected component -> its path in the container
        };
        std::vector<Item> items;
        for (auto& [container, list] : lists(d)) {
            std::map<OccurrenceId, OccurrencePath> rel;
            for (OccurrenceId x : sources)
                if (auto r = relTo(d, container, concat(prefix, {x}))) rel[x] = *r;
            if (rel.empty()) continue;
            for (const DocumentMate& m : *list) {
                if (m.broken()) continue;
                items.push_back({container, m, rel});
            }
        }
        for (int c = 1; c <= spec.count; ++c) {
            const auto& idMap = maps[static_cast<std::size_t>(c - 1)];
            for (const Item& it : items) {
                MateSpec ms = it.mate.spec;
                std::vector<std::size_t> freeSides;
                std::size_t inside = 0;
                for (std::size_t k = 0; k < ms.sideCount(); ++k) {
                    GeometryRef& side = ms.side(k);
                    bool in = false;
                    for (const auto& [x, rel] : it.rel)
                        if (startsWith(side.path, rel)) {
                            side.path[rel.size() - 1] = idMap.at(x);
                            in = true;
                            break;
                        }
                    if (in) ++inside;
                    else freeSides.push_back(k);
                }
                if (inside == 0) continue;
                const std::optional<DefinitionId> where = it.container == d.root() ? std::optional<DefinitionId>{} : std::optional<DefinitionId>(it.container);
                if (!freeSides.empty() && !spec.keepExternalReferences) {
                    report.pending.push_back({it.mate.id, c, std::move(ms), std::move(freeSides), where});
                    continue;
                }
                auto id = d.addMate(std::move(ms), where);
                if (!id) return id.error();
                if (it.mate.suppressed)
                    if (auto s = d.setMateSuppressed(id.value(), true); !s) return s.error();
                report.mates.push_back(id.value());
            }
        }
        return report;
    }

    // ---- free movement

    static Status transform(Doc& d, const std::vector<OccurrencePath>& components, const Transform& delta) {
        if (components.empty()) return fail(ErrorCode::InvalidInput, "select at least one component");
        if (!delta.position.allFinite() || !delta.rotation.coeffs().allFinite())
            return fail(ErrorCode::InvalidInput, "the movement must be finite");
        std::set<OccurrenceId> tops;
        for (const OccurrencePath& p : components) {
            auto t = validate(d, p);
            if (!t) return t.error();
            if (p.size() == 1) tops.insert(p[0]);
        }
        std::set<OccurrencePath> done;
        for (const OccurrencePath& p : components) {
            if (!done.insert(p).second) continue;
            if (p.size() == 1) {
                const Occurrence* o = d.findOccurrence(p[0]);
                Transform next = delta * o->placement;
                if (auto s = d.setPlacement(p[0], next); !s) return s;
                continue;
            }
            if (tops.count(p[0])) continue;  // moves with its subassembly
            const Occurrence* top = d.findOccurrence(p[0]);
            if (!top->flexible)
                return fail(ErrorCode::InvalidInput, "'" + top->name + "' is a rigid subassembly: move it as a whole or make it flexible");
            const Transform world = top->placement * d.flexiblePlacementOf(*top, tail(p, 1));
            const Transform next = top->placement.inverse() * delta * world;
            if (auto s = d.setComponentPlacement(p, next); !s) return s;
        }
        return ok();
    }
};

// ---------------------------------------------------------------- AssemblyDocument

namespace {

template <class T, class F>
Result<T> transactional(AssemblyDocument& doc, F&& f) {
    AssemblyDocument backup = doc;
    Result<T> r = f();
    if (!r) doc = std::move(backup);
    return r;
}

}  // namespace

Result<FormSubassemblyReport> AssemblyDocument::formSubassembly(const FormSubassemblySpec& spec) {
    return transactional<FormSubassemblyReport>(*this, [&] { return ComponentOps::form(*this, spec); });
}

Result<DissolveReport> AssemblyDocument::dissolveSubassembly(const OccurrencePath& path) {
    return transactional<DissolveReport>(*this, [&] { return ComponentOps::dissolve(*this, path); });
}

Result<MoveToParentReport> AssemblyDocument::moveOccurrenceTo(const OccurrencePath& source, const OccurrencePath& newParent) {
    return transactional<MoveToParentReport>(*this, [&] { return ComponentOps::move(*this, source, newParent); });
}

Result<CopyComponentsReport> AssemblyDocument::copyComponents(const CopyComponentsSpec& spec) {
    return transactional<CopyComponentsReport>(*this, [&] { return ComponentOps::copy(*this, spec); });
}

Status AssemblyDocument::transformComponents(const std::vector<OccurrencePath>& components, const Transform& worldDelta) {
    AssemblyDocument backup = *this;
    Status s = ComponentOps::transform(*this, components, worldDelta);
    if (!s) *this = std::move(backup);
    return s;
}

Result<Transform> AssemblyDocument::alignComponent(OccurrenceId moving, const std::vector<MateSpec>& specs) {
    auto preview = previewMates(moving, specs);
    if (!preview) return preview.error();
    if (!preview.value().success)
        return Error{ErrorCode::OperationFailed, "the alignment cannot be satisfied (residual " +
                                                     std::to_string(preview.value().residualNorm) + ")"};
    if (auto s = setPlacement(moving, preview.value().placement); !s) return s.error();
    return findOccurrence(moving)->placement;
}

}  // namespace bendcore::assembly_v2
