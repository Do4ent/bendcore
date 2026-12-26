// Comparison of two assembly documents (docs/assembly/ANALYSIS.md, section 8).

#include <bendcore/assembly_v2/compare.hpp>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>

#include <algorithm>
#include <cmath>
#include <map>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string baseSource(const Definition& d) { return splitConfigurationSource(d.source).first; }
std::string configurationOf(const Definition& d) { return splitConfigurationSource(d.source).second; }

std::size_t partCount(const AssemblyDocument& doc, DefinitionId def) {
    const Definition& d = doc.definition(def);
    if (d.kind == DefinitionKind::Part) return 1;
    std::size_t n = 0;
    for (const Occurrence& o : d.occurrences) n += partCount(doc, o.definition);
    return n;
}

Result<double> volumeOf(const Definition& d) {
    if (d.shape.IsNull()) return 0.0;
    try {
        GProp_GProps props;
        BRepGProp::VolumeProperties(d.shape, props);
        return props.Mass();
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("volume of '") + d.name + "': " + e.what()};
    }
}

class Comparer {
public:
    Comparer(const AssemblyDocument& a, const AssemblyDocument& b, const CompareOptions& o) : a_(a), b_(b), o_(o) {}

    Status run(AssemblyComparison& out) {
        out_ = &out;
        out.configurationA = a_.configurationProperties().designation;
        out.configurationB = b_.configurationProperties().designation;
        return compareLevel(a_.root(), b_.root(), {}, {}, "");
    }

private:
    using Keyed = std::map<std::string, std::vector<const Occurrence*>>;

    Keyed byName(const AssemblyDocument& doc, DefinitionId def) const {
        Keyed k;
        for (const Occurrence& o : doc.definition(def).occurrences) k[o.name].push_back(&o);
        return k;
    }

    Status compareLevel(DefinitionId defA, DefinitionId defB, const OccurrencePath& pathA, const OccurrencePath& pathB,
                        const std::string& prefix) {
        const Keyed ka = byName(a_, defA);
        const Keyed kb = byName(b_, defB);
        std::map<const Occurrence*, bool> matchedA;
        // Occurrences of B in the order of the document: matched, changed or added.
        for (const Occurrence& ob : b_.definition(defB).occurrences) {
            const std::string name = prefix.empty() ? ob.name : prefix + "/" + ob.name;
            OccurrencePath pb = pathB;
            pb.push_back(ob.id);
            const auto& list = kb.at(ob.name);
            const std::size_t nth = static_cast<std::size_t>(
                std::find_if(list.begin(), list.end(), [&](const Occurrence* x) { return x == &ob; }) - list.begin());
            const Occurrence* oa = nullptr;
            if (auto it = ka.find(ob.name); it != ka.end() && nth < it->second.size()) oa = it->second[nth];
            if (!oa) {
                ComponentChange c;
                c.kind = ChangeKind::Added;
                c.pathName = name;
                c.pathB = pb;
                fillSide(c, nullptr, &ob);
                c.parts = partCount(b_, ob.definition);
                push(std::move(c));
                continue;
            }
            matchedA[oa] = true;
            OccurrencePath pa = pathA;
            pa.push_back(oa->id);
            if (auto st = compareMatched(*oa, ob, pa, pb, name); !st) return st;
        }
        for (const Occurrence& oa : a_.definition(defA).occurrences) {
            if (matchedA.count(&oa)) continue;
            OccurrencePath pa = pathA;
            pa.push_back(oa.id);
            ComponentChange c;
            c.kind = ChangeKind::Removed;
            c.pathName = prefix.empty() ? oa.name : prefix + "/" + oa.name;
            c.pathA = pa;
            fillSide(c, &oa, nullptr);
            c.parts = partCount(a_, oa.definition);
            push(std::move(c));
        }
        return std::monostate{};
    }

    void fillSide(ComponentChange& c, const Occurrence* oa, const Occurrence* ob) const {
        if (oa) {
            const Definition& d = a_.definition(oa->definition);
            c.definitionKind = d.kind;
            c.definitionA = d.name;
            c.configurationA = configurationOf(d);
            c.suppressedA = oa->suppressed;
        }
        if (ob) {
            const Definition& d = b_.definition(ob->definition);
            c.definitionKind = d.kind;
            c.definitionB = d.name;
            c.configurationB = configurationOf(d);
            c.suppressedB = ob->suppressed;
        }
    }

    Status compareMatched(const Occurrence& oa, const Occurrence& ob, const OccurrencePath& pa, const OccurrencePath& pb,
                          const std::string& name) {
        const Definition& da = a_.definition(oa.definition);
        const Definition& db = b_.definition(ob.definition);
        ComponentChange c;
        c.kind = ChangeKind::Changed;
        c.pathName = name;
        c.pathA = pa;
        c.pathB = pb;
        fillSide(c, &oa, &ob);
        c.definitionKind = db.kind;
        const bool sameDefinition = da.kind == db.kind && da.name == db.name && baseSource(da) == baseSource(db);
        c.replaced = !sameDefinition;
        if (sameDefinition) {
            c.configurationChanged = configurationOf(da) != configurationOf(db);
            if (da.kind == DefinitionKind::Part) {
                auto va = volumeOf(da);
                if (!va) return va.error();
                auto vb = volumeOf(db);
                if (!vb) return vb.error();
                const double scale = std::max({std::abs(va.value()), std::abs(vb.value()), 1e-300});
                c.geometryChanged = std::abs(va.value() - vb.value()) > o_.geometryTolerance * scale;
            }
        }
        c.suppressionChanged = oa.suppressed != ob.suppressed;
        c.shift = ob.placement.position - oa.placement.position;
        c.shiftDistance = c.shift.norm();
        const Quat dq = ob.placement.rotation * oa.placement.rotation.conjugate();
        Vec3 v = dq.vec();
        double w = dq.w();
        if (w < 0.0) {
            v = -v;
            w = -w;
        }
        const double s = v.norm();
        c.angle = 2.0 * std::atan2(s, w) * 180.0 / kPi;
        if (s > 1e-300) c.axis = v / s;
        c.moved = c.shiftDistance > o_.positionTolerance || c.angle > o_.angleTolerance;
        if (!c.moved) {
            c.shift = Vec3::Zero();
            c.shiftDistance = 0.0;
            c.angle = 0.0;
        }
        const bool different = c.replaced || c.configurationChanged || c.suppressionChanged || c.geometryChanged || c.moved;
        if (different) push(std::move(c));
        else ++out_->unchanged;
        // Children are comparable only inside the same subassembly definition.
        if (sameDefinition && da.kind == DefinitionKind::Assembly) return compareLevel(oa.definition, ob.definition, pa, pb, name);
        return std::monostate{};
    }

    void push(ComponentChange c) {
        if (c.kind == ChangeKind::Added) ++out_->added;
        else if (c.kind == ChangeKind::Removed) ++out_->removed;
        else ++out_->changed;
        out_->changes.push_back(std::move(c));
    }

    const AssemblyDocument& a_;
    const AssemblyDocument& b_;
    const CompareOptions& o_;
    AssemblyComparison* out_ = nullptr;
};

}  // namespace

const char* toString(ChangeKind kind) noexcept {
    switch (kind) {
        case ChangeKind::Added: return "added";
        case ChangeKind::Removed: return "removed";
        case ChangeKind::Changed: return "changed";
    }
    return "changed";
}

Result<AssemblyComparison> compareAssemblies(const AssemblyDocument& base, const AssemblyDocument& current,
                                             const CompareOptions& options) {
    if (!(options.positionTolerance >= 0.0) || !(options.angleTolerance >= 0.0) || !(options.geometryTolerance >= 0.0))
        return Error{ErrorCode::InvalidInput, "comparison tolerances must be >= 0"};
    AssemblyComparison out;
    Comparer comparer(base, current, options);
    if (auto st = comparer.run(out); !st) return st.error();
    return out;
}

}  // namespace bendcore::assembly_v2
