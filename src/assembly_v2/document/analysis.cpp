// Level-2 assembly analysis: mass, clearances, hole coaxiality (docs/assembly/ANALYSIS.md).

#include <bendcore/assembly_v2/analysis.hpp>

#include "cylinders.hpp"
#include "pair_runner.hpp"

#include <BRepBndLib.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string joinNames(const AssemblyDocument& doc, const OccurrencePath& path, std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < count; ++i) {
        const Occurrence* o = doc.findOccurrence(path[i]);
        if (!out.empty()) out += '/';
        out += o ? o->name : std::to_string(path[i]);
    }
    return out;
}

bool hasPrefix(const OccurrencePath& path, const OccurrencePath& prefix) {
    return prefix.size() <= path.size() && std::equal(prefix.begin(), prefix.end(), path.begin());
}

}  // namespace

// ----- mass

namespace {

struct LocalMass {
    kernel::MassProperties props;  // part frame; mass = 0 when the mass is unknown
    bool known = false;
    bool overridden = false;
    double volume = 0.0;
    double area = 0.0;
};

// `machined`: the shape after the assembly features (with the volume before them), else null.
Result<LocalMass> localMass(const Definition& d, const MachinedPart* machined = nullptr) {
    LocalMass out;
    const PartProperties& pr = d.properties;
    const std::string label = "part '" + d.name + "': ";
    if (pr.density && !(*pr.density >= 0.0)) return Error{ErrorCode::InvalidInput, label + "negative density"};
    // Geometry at a density of 1000 kg/m^3 (the scale does not matter: mass and tensor are rescaled).
    const bool useDensity = !pr.massOverride && pr.density && *pr.density > 0.0;
    auto base = kernel::computeMassProperties(kernel::Shape(machined ? machined->shape : d.shape), useDensity ? *pr.density : 1000.0);
    if (!base) return Error{base.error().code, label + base.error().message};
    out.props = base.value();
    out.volume = out.props.volume;
    out.area = out.props.area;
    if (pr.massOverride) {
        // A machined purchased part loses the same share of its mass as of its volume.
        const double mass = machined && machined->originalVolume > 0.0
                                ? *pr.massOverride * machined->volume / machined->originalVolume
                                : *pr.massOverride;
        const double k = mass / out.props.mass;
        out.props.mass = mass;
        for (auto& row : out.props.inertiaAtCenter)
            for (double& v : row) v *= k;
        if (pr.centerOfMassOverride && !machined) out.props.centerOfMass = *pr.centerOfMassOverride;
        auto axes = kernel::principalAxes(out.props.inertiaAtCenter);
        if (!axes) return Error{axes.error().code, label + axes.error().message};
        out.props.principal = axes.value();
        out.known = true;
        out.overridden = true;
    } else if (useDensity) {
        out.known = true;
    }
    return out;
}

}  // namespace

Result<AssemblyMassReport> computeAssemblyMass(const AssemblyDocument& document) {
    auto placed = document.placedParts();
    if (!placed) return placed.error();
    AssemblyMassReport rep;
    std::map<DefinitionId, LocalMass> cache;
    auto machined = document.machinedParts();
    if (!machined) return machined.error();
    std::map<OccurrencePath, const MachinedPart*> machinedByPath;
    for (const MachinedPart& m : machined.value()) machinedByPath[m.path] = &m;
    struct Accum {
        std::vector<kernel::MassProperties> known;
        double volume = 0.0;
        std::size_t parts = 0;
        std::vector<std::string> missing;
    };
    std::vector<Accum> accum;
    std::map<OccurrencePath, std::size_t> nodeOf;
    std::vector<kernel::MassProperties> all;
    try {
        for (const PlacedOccurrence& p : placed.value()) {
            auto it = cache.find(p.definition);
            if (it == cache.end()) {
                auto lm = localMass(document.definition(p.definition));
                if (!lm) return lm.error();
                it = cache.emplace(p.definition, std::move(lm).value()).first;
            }
            std::optional<LocalMass> own;
            if (const auto m = machinedByPath.find(p.path); m != machinedByPath.end()) {
                auto value = localMass(document.definition(p.definition), m->second);
                if (!value) return value.error();
                own = std::move(value).value();
            }
            const LocalMass& lm = own ? *own : it->second;
            std::optional<kernel::MassProperties> world;
            if (lm.known) {
                auto w = kernel::transformed(lm.props, toLocation(p.world).Transformation());
                if (!w) return Error{w.error().code, "part '" + p.pathName + "': " + w.error().message};
                world = std::move(w).value();
                all.push_back(*world);
            } else {
                rep.complete = false;
                rep.missing.push_back(p.pathName);
            }
            ++rep.parts;
            rep.volume += lm.volume;
            rep.area += lm.area;

            // The subassemblies of the path, then the part itself.
            for (std::size_t len = 1; len <= p.path.size(); ++len) {
                const OccurrencePath prefix(p.path.begin(), p.path.begin() + static_cast<std::ptrdiff_t>(len));
                auto n = nodeOf.find(prefix);
                if (n == nodeOf.end()) {
                    MassNode node;
                    node.path = prefix;
                    node.pathName = joinNames(document, p.path, len);
                    node.level = static_cast<int>(len) - 1;
                    const Occurrence* o = document.findOccurrence(prefix.back());
                    node.definition = o ? o->definition : p.definition;
                    node.kind = len == p.path.size() ? DefinitionKind::Part : DefinitionKind::Assembly;
                    node.overridden = len == p.path.size() && lm.overridden;
                    rep.nodes.push_back(std::move(node));
                    accum.emplace_back();
                    n = nodeOf.emplace(prefix, rep.nodes.size() - 1).first;
                }
                Accum& a = accum[n->second];
                ++a.parts;
                a.volume += lm.volume;
                if (world) a.known.push_back(*world);
                else a.missing.push_back(p.pathName);
            }
        }
        for (std::size_t i = 0; i < rep.nodes.size(); ++i) {
            MassNode& node = rep.nodes[i];
            node.parts = accum[i].parts;
            node.volume = accum[i].volume;
            node.missing = std::move(accum[i].missing);
            if (node.missing.empty() && !accum[i].known.empty()) {
                auto c = kernel::combine(accum[i].known);
                if (!c) return Error{c.error().code, "'" + node.pathName + "': " + c.error().message};
                node.mass = std::move(c).value();
            }
        }
        if (!all.empty()) {
            auto c = kernel::combine(all);
            if (!c) return c.error();
            rep.total = std::move(c).value();
        }
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception in mass analysis: ") + e.what()};
    }
    return rep;
}

// ----- clearances

const char* toString(ClearanceKind kind) noexcept {
    switch (kind) {
        case ClearanceKind::Violation: return "Violation";
        case ClearanceKind::Contact: return "Contact";
    }
    return "Unknown";
}

namespace {

struct Body {
    ClearanceBody info;
    TopoDS_Shape shape;
    Bnd_Box box;
    std::size_t topLevel = 0;  // path[0] of the part when it is alone (no groups)
};

// Bodies: parts or groups (docs/assembly/ANALYSIS.md, section 2).
Result<std::vector<Body>> buildBodies(const std::vector<PlacedOccurrence>& placed,
                                      const std::vector<ClearanceGroup>& groups) {
    std::vector<Body> bodies;
    if (groups.empty()) {
        for (const PlacedOccurrence& p : placed) {
            Body b;
            b.info.name = p.pathName;
            b.info.paths.push_back(p.path);
            b.shape = p.shape;
            b.topLevel = p.path.empty() ? 0 : p.path[0];
            bodies.push_back(std::move(b));
        }
        return bodies;
    }
    std::vector<int> owner(placed.size(), -1);
    for (std::size_t g = 0; g < groups.size(); ++g) {
        const ClearanceGroup& grp = groups[g];
        if (grp.members.empty()) return Error{ErrorCode::InvalidInput, "group '" + grp.name + "' has no members"};
        Body b;
        b.info.name = grp.name;
        BRep_Builder builder;
        TopoDS_Compound compound;
        builder.MakeCompound(compound);
        for (const OccurrencePath& m : grp.members) {
            bool found = false;
            for (std::size_t i = 0; i < placed.size(); ++i) {
                if (!hasPrefix(placed[i].path, m)) continue;
                found = true;
                if (owner[i] == static_cast<int>(g)) continue;
                if (owner[i] >= 0)
                    return Error{ErrorCode::InvalidInput, "part '" + placed[i].pathName + "' is in groups '" +
                                                              groups[static_cast<std::size_t>(owner[i])].name + "' and '" + grp.name + "'"};
                owner[i] = static_cast<int>(g);
                builder.Add(compound, placed[i].shape);
                b.info.paths.push_back(placed[i].path);
            }
            if (!found)
                return Error{ErrorCode::InvalidInput, "group '" + grp.name + "': no part under the occurrence path of a member"};
        }
        b.shape = compound;
        bodies.push_back(std::move(b));
    }
    return bodies;
}

struct DistanceOutcome {
    double distance = 0.0;
    Vec3 a = Vec3::Zero(), b = Vec3::Zero();
    std::optional<Error> error;
};

DistanceOutcome distanceBetween(const TopoDS_Shape& s1, const TopoDS_Shape& s2, const std::string& n1, const std::string& n2) {
    DistanceOutcome out;
    try {
        BRepExtrema_DistShapeShape dist;
        dist.SetMultiThread(true);
        dist.LoadS1(s1);
        dist.LoadS2(s2);
        dist.Perform();
        if (!dist.IsDone() || dist.NbSolution() < 1) {
            out.error = Error{ErrorCode::OperationFailed, "distance between '" + n1 + "' and '" + n2 + "' failed"};
            return out;
        }
        out.distance = dist.Value();
        const gp_Pnt p1 = dist.PointOnShape1(1), p2 = dist.PointOnShape2(1);
        out.a = Vec3(p1.X(), p1.Y(), p1.Z());
        out.b = Vec3(p2.X(), p2.Y(), p2.Z());
    } catch (const Standard_Failure& e) {
        out.error = Error{ErrorCode::OperationFailed, std::string("OCCT exception in clearance check: ") + e.what()};
    }
    return out;
}

}  // namespace

Result<ClearanceReport> checkClearance(const AssemblyDocument& document, const ClearanceOptions& options) {
    if (!(options.threshold >= 0.0) || !(options.contactTolerance >= 0.0) || !std::isfinite(options.threshold))
        return Error{ErrorCode::InvalidInput, "threshold and tolerance must be finite and >= 0"};
    auto placed = document.placedParts();
    if (!placed) return placed.error();
    auto built = buildBodies(placed.value(), options.groups);
    if (!built) return built.error();
    std::vector<Body> bodies = std::move(built).value();
    const std::size_t n = bodies.size();
    const bool grouped = !options.groups.empty();
    ClearanceReport rep;
    auto skip = [&](std::size_t i, std::size_t j) {
        return !grouped && !options.includeSameTopLevel && bodies[i].topLevel == bodies[j].topLevel;
    };
    detail::PairRunner runner(options.parallelPairs);
    try {
        // Boxes enlarged by half the threshold: they overlap when the gap along every axis is at most the threshold.
        const double half = 0.5 * options.threshold + std::max(options.contactTolerance, 1e-9);
        runner.forEach(n, [&](int, std::size_t i) {
            BRepBndLib::AddOptimal(bodies[i].shape, bodies[i].box, false, false);
            bodies[i].box.Enlarge(half);
        });
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = i + 1; j < n; ++j)
                if (!skip(i, j)) ++rep.totalPairs;

        std::vector<std::size_t> order(n);
        std::iota(order.begin(), order.end(), 0);
        std::vector<double> xmin(n, 1.0), xmax(n, 0.0);
        for (std::size_t i = 0; i < n; ++i) {
            if (bodies[i].box.IsVoid()) continue;
            double y0, z0, y1, z1;
            bodies[i].box.Get(xmin[i], y0, z0, xmax[i], y1, z1);
        }
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return xmin[a] < xmin[b]; });
        std::vector<std::pair<std::size_t, std::size_t>> candidates;
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t i = order[k];
            if (bodies[i].box.IsVoid()) continue;
            for (std::size_t m = k + 1; m < n; ++m) {
                const std::size_t j = order[m];
                if (xmin[j] > xmax[i]) break;
                if (bodies[j].box.IsVoid() || bodies[i].box.IsOut(bodies[j].box) || skip(i, j)) continue;
                candidates.emplace_back(std::min(i, j), std::max(i, j));
            }
        }
        std::sort(candidates.begin(), candidates.end());
        rep.candidatePairs = candidates.size();

        std::vector<DistanceOutcome> outcomes(candidates.size());
        runner.forEach(candidates.size(), [&](int thread, std::size_t k) {
            const auto [i, j] = candidates[k];
            outcomes[k] = distanceBetween(runner.privateShape(thread, bodies[i].shape),
                                          runner.privateShape(thread, bodies[j].shape), bodies[i].info.name,
                                          bodies[j].info.name);
        });
        for (std::size_t k = 0; k < outcomes.size(); ++k) {
            const DistanceOutcome& o = outcomes[k];
            if (o.error) return *o.error;
            if (!rep.minimum || o.distance < *rep.minimum) rep.minimum = o.distance;
            const bool contact = o.distance <= options.contactTolerance;
            if (!contact && !(o.distance < options.threshold)) continue;
            if (contact) ++rep.contacts;
            else ++rep.violations;
            if (contact && !options.includeContacts) continue;
            ClearancePair p;
            p.a = candidates[k].first;
            p.b = candidates[k].second;
            p.kind = contact ? ClearanceKind::Contact : ClearanceKind::Violation;
            p.distance = o.distance;
            p.pointA = o.a;
            p.pointB = o.b;
            rep.pairs.push_back(p);
        }
        std::stable_sort(rep.pairs.begin(), rep.pairs.end(),
                         [](const ClearancePair& x, const ClearancePair& y) { return x.distance < y.distance; });
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception in clearance check: ") + e.what()};
    }
    for (Body& b : bodies) rep.bodies.push_back(std::move(b.info));
    return rep;
}

Result<MinimumDistance> minimumDistance(const AssemblyDocument& document, const ClearanceGroup& a,
                                        const ClearanceGroup& b) {
    auto placed = document.placedParts();
    if (!placed) return placed.error();
    auto built = buildBodies(placed.value(), {a, b});
    if (!built) return built.error();
    const std::vector<Body>& bodies = built.value();
    const DistanceOutcome d = distanceBetween(bodies[0].shape, bodies[1].shape, a.name, b.name);
    if (d.error) return *d.error;
    return MinimumDistance{d.distance, d.a, d.b};
}

// ----- hole coaxiality

Result<CoaxialityReport> checkCoaxiality(const AssemblyDocument& document, const CoaxialityOptions& options) {
    for (double v : {options.tolerance, options.angleTolerance, options.diameterTolerance, options.matchAngle,
                     options.searchDistance, options.minCoverage})
        if (!(v >= 0.0) || !std::isfinite(v)) return Error{ErrorCode::InvalidInput, "tolerances must be finite and >= 0"};
    auto placed = document.placedParts();
    if (!placed) return placed.error();
    CoaxialityReport rep;
    try {
        for (const PlacedOccurrence& p : placed.value()) {
            for (const detail::CylinderGroup& g : detail::findCylinderGroups(p.shape, true, options.minCoverage)) {
                Hole h;
                h.path = p.path;
                h.pathName = p.pathName;
                h.faces = g.faces;
                h.direction = g.direction;
                h.point = g.point + g.direction * (0.5 * (g.tMin + g.tMax));
                h.radius = g.radius;
                h.length = g.tMax - g.tMin;
                rep.holes.push_back(std::move(h));
            }
        }
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception in coaxiality check: ") + e.what()};
    }
    const double rad2deg = 180.0 / kPi;
    for (std::size_t i = 0; i < rep.holes.size(); ++i) {
        for (std::size_t j = i + 1; j < rep.holes.size(); ++j) {
            const Hole& a = rep.holes[i];
            const Hole& b = rep.holes[j];
            if (a.path == b.path) continue;
            if (!options.includeSameTopLevel && a.path[0] == b.path[0]) continue;
            const double c = std::min(1.0, std::abs(a.direction.dot(b.direction)));
            const double angle = std::acos(c) * rad2deg;
            if (angle > options.matchAngle) continue;
            const double offset = std::max(detail::distanceToLine(b.point, a.point, a.direction),
                                           detail::distanceToLine(a.point, b.point, b.direction));
            const double reach = options.searchDistance > 0.0 ? options.searchDistance : std::max(a.radius, b.radius);
            if (offset > reach) continue;
            CoaxialPair p;
            p.a = i;
            p.b = j;
            p.offset = offset;
            p.angle = angle;
            p.diameterA = 2.0 * a.radius;
            p.diameterB = 2.0 * b.radius;
            p.offsetExceeded = offset > options.tolerance;
            p.angleExceeded = angle > options.angleTolerance;
            p.diameterDiffers = std::abs(p.diameterA - p.diameterB) > options.diameterTolerance;
            if (!p.ok()) ++rep.deviations;
            else if (!options.reportAligned) continue;
            rep.pairs.push_back(p);
        }
    }
    std::stable_sort(rep.pairs.begin(), rep.pairs.end(), [](const CoaxialPair& x, const CoaxialPair& y) {
        if (x.ok() != y.ok()) return !x.ok();
        return x.offset > y.offset;
    });
    return rep;
}

}  // namespace bendcore::assembly_v2
