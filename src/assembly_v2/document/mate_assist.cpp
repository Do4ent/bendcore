// Automatic mates, mate references and mate folders (A1b, docs/assembly/ASSEMBLY_DOCUMENT.md,
// section 17). The recognition looks at the geometry class of the two picked elements; the trial
// solution runs on a copy of the document with every other top-level component fixed, so the
// moved component alone travels to the position that satisfies the suggested mates.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/modeling/part_document.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <tuple>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status ok() { return std::monostate{}; }
Status fail(std::string message) { return Status::failure(ErrorCode::InvalidInput, std::move(message)); }

bool sameName(const std::string& a, const std::string& b) {
    return modeling::mateReferenceKey(a) == modeling::mateReferenceKey(b);
}

bool pathHas(const OccurrencePath& path, OccurrenceId id) { return std::find(path.begin(), path.end(), id) != path.end(); }

bool isRound(ElementClass c) { return c == ElementClass::Cylinder || c == ElementClass::Cone || c == ElementClass::CircleEdge; }

GeometryRef withUse(GeometryRef ref, EntityUse use) {
    ref.use = use;
    return ref;
}

std::string pairName(ElementClass a, ElementClass b) {
    return std::string(toString(a)) + " / " + toString(b);
}

}  // namespace

const char* toString(ElementClass c) noexcept {
    switch (c) {
        case ElementClass::Plane: return "plane";
        case ElementClass::Cylinder: return "cylinder";
        case ElementClass::Cone: return "cone";
        case ElementClass::Sphere: return "sphere";
        case ElementClass::CircleEdge: return "circle-edge";
        case ElementClass::LineEdge: return "line-edge";
        case ElementClass::Vertex: return "vertex";
        case ElementClass::Other: return "other";
    }
    return "other";
}

// ------------------------------------------------------------------ recognition

Result<ElementClass> AssemblyDocument::classifyElement(const GeometryRef& ref) const {
    auto idx = resolveIndex(ref);
    if (!idx) return idx.error();
    auto def = terminalDefinition(ref.path);
    if (!def) return def.error();
    const TopoDS_Shape element = elementAt(*definitions_[def.value()].topology, ref.element.kind, idx.value());
    if (element.IsNull()) return Error{ErrorCode::InvalidInput, "the element does not exist"};
    try {
        switch (element.ShapeType()) {
            case TopAbs_FACE:
                switch (BRepAdaptor_Surface(TopoDS::Face(element)).GetType()) {
                    case GeomAbs_Plane: return ElementClass::Plane;
                    case GeomAbs_Cylinder: return ElementClass::Cylinder;
                    case GeomAbs_Cone: return ElementClass::Cone;
                    case GeomAbs_Sphere: return ElementClass::Sphere;
                    default: return ElementClass::Other;
                }
            case TopAbs_EDGE:
                switch (BRepAdaptor_Curve(TopoDS::Edge(element)).GetType()) {
                    case GeomAbs_Circle: return ElementClass::CircleEdge;
                    case GeomAbs_Line: return ElementClass::LineEdge;
                    default: return ElementClass::Other;
                }
            case TopAbs_VERTEX: return ElementClass::Vertex;
            default: return ElementClass::Other;
        }
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception while classifying an element: ") + e.what()};
    }
}

namespace {

// Radius of a cylinder, sphere or circular edge (0 otherwise), mm.
double elementRadius(const TopoDS_Shape& element, ElementClass cls) {
    try {
        if (cls == ElementClass::Cylinder) return BRepAdaptor_Surface(TopoDS::Face(element)).Cylinder().Radius();
        if (cls == ElementClass::Sphere) return BRepAdaptor_Surface(TopoDS::Face(element)).Sphere().Radius();
        if (cls == ElementClass::CircleEdge) return BRepAdaptor_Curve(TopoDS::Edge(element)).Circle().Radius();
    } catch (const Standard_Failure&) {
    }
    return 0.0;
}

}  // namespace

Result<MateSuggestion> AssemblyDocument::suggestMates(const GeometryRef& moving, const GeometryRef& target) const {
    auto ca = classifyElement(moving);
    if (!ca) return ca.error();
    auto cb = classifyElement(target);
    if (!cb) return cb.error();
    MateSuggestion out;
    out.classA = ca.value();
    out.classB = cb.value();
    for (int side = 0; side < 2; ++side) {
        const GeometryRef& ref = side == 0 ? moving : target;
        auto idx = resolveIndex(ref);
        auto def = terminalDefinition(ref.path);
        if (idx && def) {
            const double r = elementRadius(elementAt(*definitions_[def.value()].topology, ref.element.kind, idx.value()),
                                           side == 0 ? out.classA : out.classB);
            (side == 0 ? out.radiusA : out.radiusB) = r;
        }
    }
    const ElementClass a = out.classA, b = out.classB;
    auto add = [&](MateSpec spec) { out.mates.push_back(std::move(spec)); };
    if (a == ElementClass::Other || b == ElementClass::Other)
        return Error{ErrorCode::Unsupported, "no automatic mate for " + pairName(a, b) + ": the geometry is not a plane, cylinder, cone, sphere, line, circle or vertex"};
    if (a == ElementClass::CircleEdge && b == ElementClass::CircleEdge) {
        out.kind = "concentric+coincident";
        add(MateSpec::concentric(moving, target));
        add(MateSpec::coincident(withUse(moving, EntityUse::Point), withUse(target, EntityUse::Point)));
    } else if ((isRound(a) || a == ElementClass::LineEdge) && (isRound(b) || b == ElementClass::LineEdge) &&
               !(a == ElementClass::LineEdge && b == ElementClass::LineEdge)) {
        out.kind = "concentric";
        add(MateSpec::concentric(moving, target));
    } else if (a == ElementClass::LineEdge && b == ElementClass::LineEdge) {
        out.kind = "coincident";
        add(MateSpec::coincident(moving, target));
    } else if (a == ElementClass::Plane && b == ElementClass::Plane) {
        out.kind = "coincident";
        add(MateSpec::coincident(moving, target));
    } else if ((a == ElementClass::Plane && (b == ElementClass::Cylinder || b == ElementClass::Sphere)) ||
               (b == ElementClass::Plane && (a == ElementClass::Cylinder || a == ElementClass::Sphere))) {
        out.kind = "tangent";
        add(MateSpec::tangent(moving, target));
    } else if ((a == ElementClass::Plane && b == ElementClass::CircleEdge) || (b == ElementClass::Plane && a == ElementClass::CircleEdge)) {
        out.kind = "coincident";
        add(MateSpec::coincident(a == ElementClass::CircleEdge ? withUse(moving, EntityUse::Point) : moving,
                                 b == ElementClass::CircleEdge ? withUse(target, EntityUse::Point) : target));
    } else if (a == ElementClass::Sphere && b == ElementClass::Sphere) {
        out.kind = "coincident";
        add(MateSpec::coincident(withUse(moving, EntityUse::Point), withUse(target, EntityUse::Point)));
    } else if (a == ElementClass::Vertex || b == ElementClass::Vertex) {
        // A vertex with a plane, a vertex, a line or a round element's axis.
        const ElementClass other = a == ElementClass::Vertex ? b : a;
        if (other == ElementClass::Sphere || other == ElementClass::Cone)
            return Error{ErrorCode::Unsupported, "no automatic mate for " + pairName(a, b)};
        out.kind = "coincident";
        add(MateSpec::coincident(moving, target));
    } else {
        return Error{ErrorCode::Unsupported, "no automatic mate for " + pairName(a, b)};
    }
    return out;
}

// ------------------------------------------------------------------ trial solution and application

Result<MatePreview> AssemblyDocument::previewMates(OccurrenceId moving, const std::vector<MateSpec>& specs) const {
    const Occurrence* mo = findOccurrence(moving);
    if (!mo) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(moving)};
    if (parentOf(moving) != std::optional<DefinitionId>(root()))
        return Error{ErrorCode::InvalidInput, "occurrence " + std::to_string(moving) + " is not a top-level occurrence"};
    if (mo->fixed) return Error{ErrorCode::InvalidInput, "occurrence " + std::to_string(moving) + " is fixed"};
    if (mo->pattern) return Error{ErrorCode::InvalidInput, "occurrence " + std::to_string(moving) + " is a pattern instance"};
    if (specs.empty()) return Error{ErrorCode::InvalidInput, "no mates to preview"};
    AssemblyDocument work = *this;
    for (const Occurrence& o : topLevel())
        if (o.id != moving && !o.fixed && !o.pattern) (void)work.setFixed(o.id, true);
    for (const MateSpec& spec : specs) {
        auto id = work.addMate(spec);
        if (!id) return id.error();
    }
    auto report = work.solve();
    if (!report) return report.error();
    MatePreview out;
    out.placement = work.findOccurrence(moving)->placement;
    out.success = report.value().success;
    out.residualNorm = report.value().residualNorm;
    out.totalDof = report.value().totalDof;
    return out;
}

Result<std::vector<MateId>> AssemblyDocument::applyMates(OccurrenceId moving, std::vector<MateSpec> specs) {
    auto preview = previewMates(moving, specs);
    if (!preview) return preview.error();
    if (!preview.value().success)
        return Error{ErrorCode::OperationFailed, "the mates cannot be satisfied together (residual " +
                                                     std::to_string(preview.value().residualNorm) + ")"};
    AssemblyDocument backup = *this;
    std::vector<MateId> ids;
    auto undo = [&](const Error& e) -> Result<std::vector<MateId>> {
        *this = std::move(backup);
        return e;
    };
    if (auto s = setPlacement(moving, preview.value().placement); !s) return undo(s.error());
    for (MateSpec& spec : specs) {
        auto id = addMate(std::move(spec));
        if (!id) return undo(id.error());
        ids.push_back(id.value());
    }
    auto report = solve();
    if (!report) return undo(report.error());
    if (!report.value().success) return undo(Error{ErrorCode::OperationFailed, "the solver did not converge"});
    return ids;
}

// ------------------------------------------------------------------ mate references

Result<GeometryRef> AssemblyDocument::referenceGeometry(const OccurrencePath& path, const std::string& name) const {
    auto def = terminalDefinition(path);
    if (!def) return def.error();
    const Definition& d = definitions_[def.value()];
    if (d.kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "'" + d.name + "' is not a part: it has no mate references"};
    for (const PartMateReference& r : d.mateReferences) {
        if (!sameName(r.name, name)) continue;
        GeometryRef ref;
        ref.path = path;
        ref.element = {r.kind, r.index, {}};
        ref.use = r.use;
        return ref;
    }
    return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no mate reference '" + name + "'"};
}

Result<ReferenceMateReport> AssemblyDocument::mateByReferences(OccurrenceId occurrence) {
    const Occurrence* occ = findOccurrence(occurrence);
    if (!occ) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(occurrence)};
    if (parentOf(occurrence) != std::optional<DefinitionId>(root()))
        return Error{ErrorCode::InvalidInput, "occurrence " + std::to_string(occurrence) + " is not a top-level occurrence"};
    const Definition& def = definitions_[occ->definition];
    ReferenceMateReport report;
    if (def.kind != DefinitionKind::Part || def.mateReferences.empty()) return report;
    if (occ->fixed || occ->pattern) {
        for (const PartMateReference& r : def.mateReferences)
            report.skipped.emplace_back(r.name, occ->fixed ? "the component is fixed" : "the component is a pattern instance");
        return report;
    }
    // Elements that already take part in a top-level mate.
    std::set<std::tuple<OccurrenceId, int, std::uint32_t>> used;
    for (const DocumentMate& m : mates_) {
        for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
            const GeometryRef& s = m.spec.side(k);
            if (s.path.size() == 1) used.insert({s.path[0], static_cast<int>(s.element.kind), m.boundAt(k).index});
        }
    }
    std::vector<MateSpec> specs;
    for (const PartMateReference& r : def.mateReferences) {
        GeometryRef mine;
        mine.path = {occurrence};
        mine.element = {r.kind, r.index, {}};
        mine.use = r.use;
        auto me = resolveEntity(mine);
        if (!me) {
            report.skipped.emplace_back(r.name, me.error().message);
            continue;
        }
        const Entity mine3 = transformEntity(me.value(), occ->placement);
        struct Candidate {
            GeometryRef ref;
            Entity world;
            double distance = 0.0;
        };
        std::optional<Candidate> best;
        std::string why = "no other component has a mate reference with this name";
        for (const Occurrence& other : topLevel()) {
            if (other.id == occurrence || other.suppressed) continue;
            const Definition& od = definitions_[other.definition];
            if (od.kind != DefinitionKind::Part) continue;
            for (const PartMateReference& q : od.mateReferences) {
                if (!sameName(q.name, r.name)) continue;
                if (used.count({other.id, static_cast<int>(q.kind), q.index})) {
                    why = "the references with this name on other components are already mated";
                    continue;
                }
                GeometryRef theirs;
                theirs.path = {other.id};
                theirs.element = {q.kind, q.index, {}};
                theirs.use = q.use;
                auto te = resolveEntity(theirs);
                if (!te) continue;
                const Entity world = transformEntity(te.value(), other.placement);
                const double d = (world.point - mine3.point).norm();
                if (!best || d < best->distance) best = Candidate{std::move(theirs), world, d};
            }
        }
        if (!best) {
            report.skipped.emplace_back(r.name, why);
            continue;
        }
        const EntityType ta = mine3.type, tb = best->world.type;
        const bool lineA = mine3.isLineLike(), lineB = best->world.isLineLike();
        std::optional<MateSpec> spec;
        if (lineA && lineB) spec = MateSpec::concentric(mine, best->ref);
        else if (ta == EntityType::Plane && tb == EntityType::Plane) spec = MateSpec::coincident(mine, best->ref);
        else if ((ta == EntityType::Plane && (tb == EntityType::Cylinder || tb == EntityType::Sphere)) ||
                 (tb == EntityType::Plane && (ta == EntityType::Cylinder || ta == EntityType::Sphere)))
            spec = MateSpec::tangent(mine, best->ref);
        else if (ta == EntityType::Point || tb == EntityType::Point) spec = MateSpec::coincident(mine, best->ref);
        if (!spec) {
            report.skipped.emplace_back(r.name, std::string("the references are incompatible: ") + toString(ta) + " and " + toString(tb));
            continue;
        }
        spec->name = r.name;
        used.insert({best->ref.path[0], static_cast<int>(best->ref.element.kind),
                     best->ref.element.index.value_or(0)});
        specs.push_back(std::move(*spec));
    }
    if (!specs.empty()) {
        auto ids = applyMates(occurrence, std::move(specs));
        if (!ids) return ids.error();
        report.mates = std::move(ids.value());
    }
    auto solved = solve();
    if (solved) report.totalDof = solved.value().totalDof;
    return report;
}

Status AssemblyDocument::retargetMate(MateId id, std::size_t side, GeometryRef ref) {
    const DocumentMate* m = findMate(id);
    if (!m) return fail("unknown mate " + std::to_string(id));
    MateSpec spec = m->spec;
    if (side >= spec.sideCount())
        return fail("mate " + std::to_string(id) + " has " + std::to_string(spec.sideCount()) + " sides, no side " + std::to_string(side));
    spec.side(side) = std::move(ref);
    return editMate(id, std::move(spec));
}

std::vector<MateId> AssemblyDocument::matesOfOccurrence(OccurrenceId occurrence) const {
    std::vector<MateId> out;
    for (const auto* list : mateLists()) {
        for (const DocumentMate& m : *list) {
            for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
                if (pathHas(m.spec.side(k).path, occurrence)) {
                    out.push_back(m.id);
                    break;
                }
            }
        }
    }
    return out;
}

// ------------------------------------------------------------------ folders

namespace {

std::string trimmedName(const std::string& text) {
    std::size_t b = 0, e = text.size();
    while (b < e && std::isspace(static_cast<unsigned char>(text[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(text[e - 1]))) --e;
    return text.substr(b, e - b);
}

}  // namespace

Result<MateFolderId> AssemblyDocument::addMateFolder(std::string name, std::vector<MateId> mates) {
    name = trimmedName(name);
    if (name.empty()) return Error{ErrorCode::InvalidInput, "the folder name is empty"};
    for (std::size_t i = 0; i < mates.size(); ++i) {
        const DocumentMate* m = findMate(mates[i]);
        if (!m) return Error{ErrorCode::InvalidInput, "unknown mate " + std::to_string(mates[i])};
        if (mateContainer(mates[i]) != std::optional<DefinitionId>(root()))
            return Error{ErrorCode::InvalidInput, "mate " + std::to_string(mates[i]) + " belongs to a subassembly: folders hold top-level mates only"};
        if (std::count(mates.begin(), mates.end(), mates[i]) > 1) return Error{ErrorCode::InvalidInput, "mate listed twice"};
    }
    for (MateId id : mates)
        for (MateFolder& f : mateFolders_) f.mates.erase(std::remove(f.mates.begin(), f.mates.end(), id), f.mates.end());
    MateFolder folder;
    folder.id = nextMateFolder_++;
    folder.name = std::move(name);
    folder.mates = std::move(mates);
    mateFolders_.push_back(std::move(folder));
    return mateFolders_.back().id;
}

Status AssemblyDocument::renameMateFolder(MateFolderId id, std::string name) {
    name = trimmedName(name);
    if (name.empty()) return fail("the folder name is empty");
    for (MateFolder& f : mateFolders_)
        if (f.id == id) {
            f.name = std::move(name);
            return ok();
        }
    return fail("unknown mate folder " + std::to_string(id));
}

Status AssemblyDocument::removeMateFolder(MateFolderId id) {
    auto it = std::find_if(mateFolders_.begin(), mateFolders_.end(), [&](const MateFolder& f) { return f.id == id; });
    if (it == mateFolders_.end()) return fail("unknown mate folder " + std::to_string(id));
    mateFolders_.erase(it);
    return ok();
}

Status AssemblyDocument::moveMateToFolder(MateId mate, std::optional<MateFolderId> folder) {
    if (!findMate(mate)) return fail("unknown mate " + std::to_string(mate));
    if (mateContainer(mate) != std::optional<DefinitionId>(root()))
        return fail("mate " + std::to_string(mate) + " belongs to a subassembly: folders hold top-level mates only");
    if (folder && std::none_of(mateFolders_.begin(), mateFolders_.end(), [&](const MateFolder& f) { return f.id == *folder; }))
        return fail("unknown mate folder " + std::to_string(*folder));
    for (MateFolder& f : mateFolders_) f.mates.erase(std::remove(f.mates.begin(), f.mates.end(), mate), f.mates.end());
    if (folder)
        for (MateFolder& f : mateFolders_)
            if (f.id == *folder) f.mates.push_back(mate);
    return ok();
}

Status AssemblyDocument::setMateFolderSuppressed(MateFolderId id, bool suppressed) {
    auto it = std::find_if(mateFolders_.begin(), mateFolders_.end(), [&](const MateFolder& f) { return f.id == id; });
    if (it == mateFolders_.end()) return fail("unknown mate folder " + std::to_string(id));
    for (MateId m : it->mates)
        if (auto s = setMateSuppressed(m, suppressed); !s) return s;
    return ok();
}

std::optional<MateFolderId> AssemblyDocument::folderOfMate(MateId mate) const {
    for (const MateFolder& f : mateFolders_)
        if (std::find(f.mates.begin(), f.mates.end(), mate) != f.mates.end()) return f.id;
    return std::nullopt;
}

}  // namespace bendcore::assembly_v2
