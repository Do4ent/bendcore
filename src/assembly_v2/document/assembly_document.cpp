// Документ сборки: структура, сопряжения по геометрии OCCT, решение, замена компонента,
// развёртка. Алгоритмы — docs/assembly/ASSEMBLY_DOCUMENT.md.

#include "external_sources.hpp"
#include <bendcore/assembly_v2/assembly_document.hpp>

#include <bendcore/assembly_v2/guides.hpp>
#include <bendcore/kernel/shape.hpp>

#include <Standard_Failure.hxx>
#include <TopLoc_Location.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <sstream>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status ok() { return std::monostate{}; }

Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

std::string occName(OccurrenceId id) { return "occurrence " + std::to_string(id); }

Result<std::shared_ptr<const kernel::TopologyIndex>> buildTopology(const TopoDS_Shape& shape) {
    auto index = kernel::TopologyIndex::build(kernel::Shape(shape));
    if (!index) return index.error();
    return std::make_shared<const kernel::TopologyIndex>(std::move(index).value());
}

Status checkPartData(const PartData& data) {
    if (data.shape.IsNull()) return fail(ErrorCode::InvalidInput, "part shape is null");
    if (data.elementMap && !data.elementMap->shape().IsSame(data.shape))
        return fail(ErrorCode::InvalidInput, "element map belongs to a different shape than the part");
    return ok();
}

bool pathContains(const OccurrencePath& path, OccurrenceId id) {
    return std::find(path.begin(), path.end(), id) != path.end();
}

double shapeScale(const TopoDS_Shape& shape) {
    auto box = kernel::Shape(shape).boundingBox();
    if (!box) return 1.0;
    const auto& b = box.value();
    const double d = std::sqrt((b.max[0] - b.min[0]) * (b.max[0] - b.min[0]) +
                               (b.max[1] - b.min[1]) * (b.max[1] - b.min[1]) +
                               (b.max[2] - b.min[2]) * (b.max[2] - b.min[2]));
    return d > 0.0 ? d : 1.0;
}

}  // namespace

// ---------------------------------------------------------------- MateSpec

MateSpec MateSpec::coincident(GeometryRef a, GeometryRef b, Alignment al) {
    MateSpec m;
    m.type = MateType::Coincident;
    m.a = std::move(a);
    m.b = std::move(b);
    m.alignment = al;
    return m;
}
MateSpec MateSpec::concentric(GeometryRef a, GeometryRef b, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::Concentric;
    return m;
}
MateSpec MateSpec::distance(GeometryRef a, GeometryRef b, double value, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::Distance;
    m.value = value;
    return m;
}
MateSpec MateSpec::angle(GeometryRef a, GeometryRef b, double radians) {
    MateSpec m = coincident(std::move(a), std::move(b));
    m.type = MateType::Angle;
    m.value = radians;
    return m;
}
MateSpec MateSpec::parallel(GeometryRef a, GeometryRef b, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::Parallel;
    return m;
}
MateSpec MateSpec::perpendicular(GeometryRef a, GeometryRef b) {
    MateSpec m = coincident(std::move(a), std::move(b));
    m.type = MateType::Perpendicular;
    return m;
}
MateSpec MateSpec::tangent(GeometryRef a, GeometryRef b, Alignment side, bool internal) {
    MateSpec m = coincident(std::move(a), std::move(b), side);
    m.type = MateType::Tangent;
    m.internalTangency = internal;
    return m;
}
MateSpec MateSpec::gear(GeometryRef a, GeometryRef b, double ratio, bool internal) {
    MateSpec m = coincident(std::move(a), std::move(b));
    m.type = MateType::Gear;
    m.value = ratio;
    m.internalTangency = internal;
    return m;
}
MateSpec MateSpec::limitDistance(GeometryRef a, GeometryRef b, double min, double max, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::LimitDistance;
    m.value = min;
    m.valueMax = max;
    return m;
}
MateSpec MateSpec::limitAngle(GeometryRef a, GeometryRef b, double minRadians, double maxRadians) {
    MateSpec m = coincident(std::move(a), std::move(b));
    m.type = MateType::LimitAngle;
    m.value = minRadians;
    m.valueMax = maxRadians;
    return m;
}
MateSpec MateSpec::symmetric(GeometryRef a, GeometryRef b, GeometryRef plane, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::Symmetric;
    m.extra.push_back(std::move(plane));
    return m;
}
MateSpec MateSpec::width(GeometryRef a, GeometryRef a2, GeometryRef b, GeometryRef b2, double fraction, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::Width;
    m.value = fraction;
    m.extra.push_back(std::move(a2));
    m.extra.push_back(std::move(b2));
    return m;
}
MateSpec MateSpec::orientedAngle(GeometryRef a, GeometryRef b, GeometryRef reference, double radians, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::Angle;
    m.value = radians;
    m.extra.push_back(std::move(reference));
    return m;
}
MateSpec MateSpec::lockedConcentric(GeometryRef a, GeometryRef b, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::Concentric;
    m.lockRotation = true;
    return m;
}
MateSpec MateSpec::cam(GeometryRef follower, std::vector<GeometryRef> camFaces, double followerRadius, Alignment side) {
    MateSpec m;
    m.type = MateType::Cam;
    m.a = std::move(follower);
    if (!camFaces.empty()) {
        m.b = std::move(camFaces.front());
        m.extra.assign(std::make_move_iterator(camFaces.begin() + 1), std::make_move_iterator(camFaces.end()));
    }
    m.value = followerRadius;
    m.alignment = side;
    return m;
}
MateSpec MateSpec::slot(GeometryRef follower, std::vector<GeometryRef> centerEdges) {
    MateSpec m = cam(std::move(follower), std::move(centerEdges));
    m.type = MateType::Slot;
    m.alignment = Alignment::Aligned;
    return m;
}
MateSpec MateSpec::path(GeometryRef follower, std::vector<GeometryRef> curveEdges, bool followTangent, double yaw,
                        double pitch, Alignment al) {
    MateSpec m = cam(std::move(follower), std::move(curveEdges));
    m.type = MateType::Path;
    m.followTangent = followTangent;
    m.value = yaw;
    m.valueMax = pitch;
    m.alignment = al;
    return m;
}
MateSpec MateSpec::screw(GeometryRef a, GeometryRef b, double pitch, bool leftHanded, Alignment al) {
    MateSpec m = coincident(std::move(a), std::move(b), al);
    m.type = MateType::Screw;
    m.value = pitch;
    m.leftHanded = leftHanded;
    return m;
}
MateSpec MateSpec::rackPinion(GeometryRef pinion, GeometryRef rack, double pitchRadius, Alignment al) {
    MateSpec m = coincident(std::move(pinion), std::move(rack), al);
    m.type = MateType::RackPinion;
    m.value = pitchRadius;
    return m;
}
MateSpec MateSpec::hinge(GeometryRef axisA, GeometryRef planeA, GeometryRef axisB, GeometryRef planeB, Alignment al) {
    MateSpec m = coincident(std::move(axisA), std::move(axisB), al);
    m.type = MateType::Hinge;
    m.extra.push_back(std::move(planeA));
    m.extra.push_back(std::move(planeB));
    return m;
}
MateSpec MateSpec::hingeLimited(GeometryRef axisA, GeometryRef planeA, GeometryRef axisB, GeometryRef planeB,
                                double minRadians, double maxRadians, Alignment al) {
    MateSpec m = hinge(std::move(axisA), std::move(planeA), std::move(axisB), std::move(planeB), al);
    m.value = minRadians;
    m.valueMax = maxRadians;
    return m;
}
MateSpec MateSpec::universal(GeometryRef shaftA, GeometryRef shaftB, double inputAngle, Alignment al) {
    MateSpec m = coincident(std::move(shaftA), std::move(shaftB), al);
    m.type = MateType::Universal;
    m.value = inputAngle;
    return m;
}
MateSpec MateSpec::linearCoupling(GeometryRef a, GeometryRef b, double ratio) {
    MateSpec m = coincident(std::move(a), std::move(b), Alignment::Aligned);
    m.type = MateType::LinearCoupling;
    m.value = ratio;
    return m;
}
MateSpec MateSpec::rigid(OccurrenceId a, OccurrenceId b) {
    MateSpec m;
    m.type = MateType::Rigid;
    m.a.path = {a};
    m.b.path = {b};
    return m;
}

const char* toString(PatternKind kind) noexcept {
    switch (kind) {
        case PatternKind::Linear: return "Linear";
        case PatternKind::Circular: return "Circular";
        case PatternKind::Feature: return "Feature";
        case PatternKind::Curve: return "Curve";
        case PatternKind::Chain: return "Chain";
        case PatternKind::Points: return "Points";
        case PatternKind::Table: return "Table";
    }
    return "Unknown";
}

// ---------------------------------------------------------------- структура

AssemblyDocument::AssemblyDocument(std::string name) {
    Definition root;
    root.id = 0;
    root.kind = DefinitionKind::Assembly;
    root.name = name.empty() ? std::string("Assembly") : std::move(name);
    definitions_.push_back(std::move(root));
}

Result<DefinitionId> AssemblyDocument::addPart(std::string name, PartData data, PartProperties properties) {
    if (auto c = checkPartData(data); !c) return c.error();
    // Свойства источника (документа детали) дополняют пустые поля заданных свойств.
    if (const auto& from = data.properties) {
        if (properties.designation.empty()) properties.designation = from->designation;
        if (properties.name.empty()) properties.name = from->name;
        if (properties.material.empty()) properties.material = from->material;
        if (!properties.density) properties.density = from->density;
        if (properties.note.empty()) properties.note = from->note;
    }
    if (properties.density && !(*properties.density >= 0.0))
        return Error{ErrorCode::InvalidInput, "density must be >= 0"};
    auto topo = buildTopology(data.shape);
    if (!topo) return topo.error();
    Definition d;
    d.id = static_cast<DefinitionId>(definitions_.size());
    d.kind = DefinitionKind::Part;
    // Без имени — наименование, затем обозначение детали (имена вхождений «<имя>:<n>»).
    if (name.empty()) name = !properties.name.empty() ? properties.name : properties.designation;
    d.name = name.empty() ? "Part" + std::to_string(d.id) : std::move(name);
    d.properties = std::move(properties);
    d.shape = data.shape;
    d.elementMap = std::move(data.elementMap);
    d.partPatterns = std::move(data.patterns);
    d.mateReferences = std::move(data.mateReferences);
    d.stock = std::move(data.stock);
    d.standard = std::move(data.standard);
    d.partDocument = std::move(data.document);
    d.skeleton = data.skeleton;
    d.sourceHash = data.sourceHash;
    updateLinkSummary(d);
    d.topology = topo.value();
    definitions_.push_back(std::move(d));
    return definitions_.back().id;
}

Result<DefinitionId> AssemblyDocument::addPartFromSource(std::string name, std::string source,
                                                         const PartResolver& resolver, PartProperties properties) {
    if (!resolver) return Error{ErrorCode::InvalidInput, "part resolver is empty"};
    auto data = resolver(source);
    if (!data) return Error{data.error().code, "cannot load part '" + source + "': " + data.error().message};
    auto id = addPart(std::move(name), std::move(data).value(), std::move(properties));
    if (!id) return id;
    definitions_[id.value()].source = std::move(source);
    return id;
}

std::size_t AssemblyDocument::liveDefinitionCount() const {
    return static_cast<std::size_t>(
        std::count_if(definitions_.begin(), definitions_.end(), [](const Definition& d) { return !d.removed; }));
}

std::size_t AssemblyDocument::removeUnusedDefinitions(std::vector<DefinitionId> candidates) {
    std::size_t dropped = 0;
    for (std::size_t k = 0; k < candidates.size(); ++k) {
        const DefinitionId id = candidates[k];
        if (id == root() || !hasDefinition(id)) continue;
        const bool used = std::any_of(definitions_.begin(), definitions_.end(), [&](const Definition& d) {
            if (d.removed) return false;
            if (d.mirror && d.mirror->source == id) return true;
            if (d.variant && d.variant->base == id) return true;
            return std::any_of(d.occurrences.begin(), d.occurrences.end(),
                               [&](const Occurrence& o) { return o.definition == id; });
        });
        if (used) continue;
        for (const Occurrence& o : definitions_[id].occurrences) candidates.push_back(o.definition);
        // An empty read-only subassembly: every pass over parts or editable subassemblies skips it.
        Definition tombstone;
        tombstone.id = id;
        tombstone.kind = DefinitionKind::Assembly;
        tombstone.external = true;
        tombstone.removed = true;
        definitions_[id] = std::move(tombstone);
        std::erase_if(dimensionTolerances_, [&](const DimensionTolerance& t) { return t.definition == id; });
        ++dropped;
    }
    return dropped;
}

Status AssemblyDocument::setStock(DefinitionId id, std::vector<StockPiece> stock) {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Part)
        return Status::failure(ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not a part");
    for (const StockPiece& p : stock)
        if (p.profile.empty() || !(p.length > 0.0) || p.quantity < 1 || !(p.linearMass >= 0.0))
            return Status::failure(ErrorCode::InvalidInput, "invalid stock piece of '" + definitions_[id].name + "'");
    definitions_[id].stock = std::move(stock);
    return std::monostate{};
}

Status AssemblyDocument::setFrameOrigin(DefinitionId id, Definition::FrameOrigin origin) {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Assembly)
        return Status::failure(ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not a subassembly");
    definitions_[id].frame = std::move(origin);
    return std::monostate{};
}

Result<DefinitionId> AssemblyDocument::addSubassembly(std::string name, PartProperties properties) {
    Definition d;
    d.id = static_cast<DefinitionId>(definitions_.size());
    d.kind = DefinitionKind::Assembly;
    d.name = name.empty() ? "Subassembly" + std::to_string(d.id) : std::move(name);
    d.properties = std::move(properties);
    definitions_.push_back(std::move(d));
    return definitions_.back().id;
}

Status AssemblyDocument::setProperties(DefinitionId id, PartProperties properties) {
    if (!hasDefinition(id)) return fail(ErrorCode::InvalidInput, "unknown definition " + std::to_string(id));
    if (properties.density && !(*properties.density >= 0.0)) return fail(ErrorCode::InvalidInput, "density must be >= 0");
    if (properties.massOverride && !(*properties.massOverride > 0.0 && std::isfinite(*properties.massOverride)))
        return fail(ErrorCode::InvalidInput, "mass must be > 0");
    if (properties.centerOfMassOverride) {
        if (!properties.massOverride)
            return fail(ErrorCode::InvalidInput, "centre of mass can be set only together with the mass");
        for (double c : *properties.centerOfMassOverride)
            if (!std::isfinite(c)) return fail(ErrorCode::InvalidInput, "centre of mass must be finite");
    }
    if (properties.massOverride && definitions_[id].kind == DefinitionKind::Assembly)
        return fail(ErrorCode::InvalidInput, "the mass of a subassembly is the sum over its components and cannot be overridden");
    definitions_[id].properties = std::move(properties);
    return ok();
}

Status AssemblyDocument::setAnalysisSettings(const AnalysisSettings& s) {
    for (double v : {s.clearanceThreshold, s.coaxialityTolerance, s.coaxialityAngle, s.diameterTolerance,
                     s.interferenceVolumeTolerance})
        if (!(v >= 0.0) || !std::isfinite(v)) return fail(ErrorCode::InvalidInput, "analysis thresholds must be finite and >= 0");
    analysis_ = s;
    return ok();
}

Status AssemblyDocument::setDefinitionColor(DefinitionId id, std::optional<kernel::AssemblyColor> color) {
    if (!hasDefinition(id)) return fail(ErrorCode::InvalidInput, "unknown definition " + std::to_string(id));
    definitions_[id].color = color;
    return ok();
}

bool AssemblyDocument::containsDefinition(DefinitionId container, DefinitionId target) const {
    if (container == target) return true;
    for (const Occurrence& o : definitions_[container].occurrences)
        if (definitions_[o.definition].kind == DefinitionKind::Assembly && containsDefinition(o.definition, target))
            return true;
    return false;
}

Result<OccurrenceId> AssemblyDocument::addOccurrence(DefinitionId definition, const Transform& placement,
                                                     std::string name, std::optional<DefinitionId> parent) {
    const DefinitionId p = parent.value_or(root());
    if (!hasDefinition(definition)) return Error{ErrorCode::InvalidInput, "unknown definition " + std::to_string(definition)};
    if (!hasDefinition(p)) return Error{ErrorCode::InvalidInput, "unknown parent definition " + std::to_string(p)};
    if (definitions_[p].kind != DefinitionKind::Assembly)
        return Error{ErrorCode::InvalidInput, "parent '" + definitions_[p].name + "' is not an assembly"};
    if (isReadOnlyAssembly(p))
        return Error{ErrorCode::InvalidInput, "subassembly '" + definitions_[p].name +
                                                  "' comes from an external document and is read-only"};
    if (definition == root()) return Error{ErrorCode::InvalidInput, "the root assembly cannot be inserted"};
    if (definitions_[definition].kind == DefinitionKind::Assembly && containsDefinition(definition, p))
        return Error{ErrorCode::InvalidInput, "inserting '" + definitions_[definition].name + "' into '" +
                                                  definitions_[p].name + "' creates a cycle"};
    Occurrence o;
    o.id = nextOccurrence_++;
    o.definition = definition;
    o.placement = placement;
    o.placement.rotation.normalize();
    if (name.empty()) {
        int n = 1;
        for (const Occurrence& x : definitions_[p].occurrences)
            if (x.definition == definition) ++n;
        name = definitions_[definition].name + ":" + std::to_string(n);
    }
    o.name = std::move(name);
    definitions_[p].occurrences.push_back(std::move(o));
    return definitions_[p].occurrences.back().id;
}

Occurrence* AssemblyDocument::findOccurrenceMutable(OccurrenceId id) {
    for (Definition& d : definitions_)
        for (Occurrence& o : d.occurrences)
            if (o.id == id) return &o;
    return nullptr;
}

const Occurrence* AssemblyDocument::findOccurrence(OccurrenceId id) const {
    for (const Definition& d : definitions_)
        for (const Occurrence& o : d.occurrences)
            if (o.id == id) return &o;
    return nullptr;
}

std::optional<DefinitionId> AssemblyDocument::parentOf(OccurrenceId id) const {
    for (const Definition& d : definitions_)
        for (const Occurrence& o : d.occurrences)
            if (o.id == id) return d.id;
    return std::nullopt;
}

bool AssemblyDocument::isReadOnlyAssembly(DefinitionId id) const {
    if (!hasDefinition(id)) return false;
    const Definition& d = definitions_[id];
    return d.kind == DefinitionKind::Assembly && (d.external || !d.source.empty());
}

Status AssemblyDocument::checkEditable(OccurrenceId id) const {
    const auto parent = parentOf(id);
    if (!parent) return fail(ErrorCode::InvalidInput, "unknown " + occName(id));
    if (isReadOnlyAssembly(*parent))
        return fail(ErrorCode::InvalidInput, occName(id) + " belongs to external subassembly '" +
                                                 definitions_[*parent].name + "' and is read-only");
    return ok();
}

Status AssemblyDocument::removeOccurrence(OccurrenceId id) {
    if (auto e = checkEditable(id); !e) return e;
    const auto parent = parentOf(id);
    const Occurrence* o = findOccurrence(id);
    if (o->pattern) return fail(ErrorCode::InvalidInput, occName(id) + " is a pattern instance; remove the pattern");
    std::vector<PatternId> dropPatterns;
    for (const ComponentPattern& p : patterns_)
        if (p.seed == id || p.reference == std::optional<OccurrenceId>(id)) dropPatterns.push_back(p.id);
    for (PatternId p : dropPatterns) removePattern(p);
    // Patterns of embedded subassemblies (format v12) that use the occurrence as seed or reference
    // go with their instances.
    std::set<OccurrenceId> droppedInstances;
    for (Definition& d : definitions_)
        for (auto it = d.patterns.begin(); it != d.patterns.end();) {
            if (it->seed == id || it->reference == std::optional<OccurrenceId>(id)) {
                droppedInstances.insert(it->instances.begin(), it->instances.end());
                it = d.patterns.erase(it);
            } else {
                ++it;
            }
        }
    for (Definition& d : definitions_)
        d.occurrences.erase(std::remove_if(d.occurrences.begin(), d.occurrences.end(),
                                           [&](const Occurrence& x) { return droppedInstances.count(x.id) > 0; }),
                            d.occurrences.end());
    eraseMatesIf([&](const DocumentMate& m) {
        for (std::size_t k = 0; k < m.spec.sideCount(); ++k)
            if (pathContains(m.spec.side(k).path, id)) return true;
        return false;
    });
    auto& occs = definitions_[*parent].occurrences;
    occs.erase(std::remove_if(occs.begin(), occs.end(), [&](const Occurrence& x) { return x.id == id; }), occs.end());
    // Положения компонентов гибких подсборок, которых больше нет.
    for (Definition& d : definitions_)
        for (Occurrence& top : d.occurrences)
            for (auto it = top.flexComponents.begin(); it != top.flexComponents.end();)
                it = pathContains(it->first, id) ? top.flexComponents.erase(it) : std::next(it);
    pruneConfigurationColumns();
    return ok();
}

Status AssemblyDocument::setPlacement(OccurrenceId id, const Transform& placement) {
    if (auto e = checkEditable(id); !e) return e;
    Occurrence* o = findOccurrenceMutable(id);
    if (o->pattern) return fail(ErrorCode::InvalidInput, occName(id) + " is placed by its pattern");
    o->placement = placement;
    o->placement.rotation.normalize();
    return ok();
}

Status AssemblyDocument::setFixed(OccurrenceId id, bool fixed) {
    const auto parent = parentOf(id);
    if (!parent) return fail(ErrorCode::InvalidInput, "unknown " + occName(id));
    if (*parent != root()) return fail(ErrorCode::InvalidInput, "only top-level occurrences can be fixed");
    findOccurrenceMutable(id)->fixed = fixed;
    return ok();
}

Status AssemblyDocument::setOccurrenceColor(OccurrenceId id, std::optional<kernel::AssemblyColor> color) {
    if (auto e = checkEditable(id); !e) return e;
    findOccurrenceMutable(id)->color = color;
    return ok();
}

Status AssemblyDocument::setOccurrenceSuppressed(OccurrenceId id, bool suppressed) {
    if (auto e = checkEditable(id); !e) return e;
    findOccurrenceMutable(id)->suppressed = suppressed;
    return ok();
}

Status AssemblyDocument::setOccurrenceName(OccurrenceId id, std::string name) {
    if (auto e = checkEditable(id); !e) return e;
    if (name.empty()) return fail(ErrorCode::InvalidInput, "occurrence name must not be empty");
    findOccurrenceMutable(id)->name = std::move(name);
    return ok();
}

Status AssemblyDocument::setOccurrenceDesignation(OccurrenceId id, std::string designation) {
    if (auto e = checkEditable(id); !e) return e;
    findOccurrenceMutable(id)->designation = std::move(designation);
    return ok();
}

Result<DefinitionId> AssemblyDocument::terminalDefinition(const OccurrencePath& path) const {
    if (path.empty()) return Error{ErrorCode::InvalidInput, "occurrence path is empty"};
    // path[0] — вхождение верхнего уровня или (у сопряжения определения) вхождение в нём.
    const auto first = parentOf(path[0]);
    if (!first) return Error{ErrorCode::InvalidInput, "unknown " + occName(path[0])};
    DefinitionId current = *first;
    for (OccurrenceId id : path) {
        const auto& occs = definitions_[current].occurrences;
        auto it = std::find_if(occs.begin(), occs.end(), [&](const Occurrence& o) { return o.id == id; });
        if (it == occs.end())
            return Error{ErrorCode::InvalidInput,
                         occName(id) + " is not part of '" + definitions_[current].name + "'"};
        current = it->definition;
    }
    return current;
}

const Occurrence* AssemblyDocument::flexibleTop(const OccurrencePath& path) const {
    if (path.empty()) return nullptr;
    const Occurrence* top = findOccurrence(path[0]);
    if (!top || !top->flexible || parentOf(path[0]) != std::optional<DefinitionId>(root())) return nullptr;
    return top;
}

Transform AssemblyDocument::flexiblePlacementOf(const Occurrence& top, const OccurrencePath& relative) const {
    auto it = top.flexComponents.find(relative);
    if (it != top.flexComponents.end()) return it->second.placement;
    Transform acc = Transform::identity();
    for (OccurrenceId id : relative) {
        const Occurrence* o = findOccurrence(id);
        if (o) acc = acc * o->placement;
    }
    return acc;
}

Result<Transform> AssemblyDocument::componentPose(const OccurrencePath& path) const {
    if (path.empty()) return Error{ErrorCode::InvalidInput, "occurrence path is empty"};
    const Occurrence* o = findOccurrence(path[0]);
    if (!o) return Error{ErrorCode::InvalidInput, "unknown " + occName(path[0])};
    if (const Occurrence* top = flexibleTop(path); top && path.size() > 1)
        return top->placement * flexiblePlacementOf(*top, OccurrencePath(path.begin() + 1, path.end()));
    return o->placement;
}

bool AssemblyDocument::sameComponent(const GeometryRef& a, const GeometryRef& b) const {
    if (a.path.empty() || b.path.empty()) return false;
    if (a.path[0] != b.path[0]) return false;
    if (flexibleTop(a.path) && (a.path.size() > 1 || b.path.size() > 1)) return a.path == b.path;
    return true;
}

Result<Transform> AssemblyDocument::placementInTopLevel(const OccurrencePath& path) const {
    auto terminal = terminalDefinition(path);
    if (!terminal) return terminal.error();
    if (const Occurrence* top = flexibleTop(path);
        top && path.size() > 1 && definitions_[terminal.value()].kind == DefinitionKind::Part)
        return flexiblePlacementOf(*top, OccurrencePath(path.begin() + 1, path.end()));
    Transform acc = Transform::identity();
    for (std::size_t k = 1; k < path.size(); ++k) acc = acc * findOccurrence(path[k])->placement;
    return acc;
}

Result<Transform> AssemblyDocument::worldPlacement(const OccurrencePath& path) const {
    auto local = placementInTopLevel(path);
    if (!local) return local;
    return findOccurrence(path[0])->placement * local.value();
}

// ---------------------------------------------------------------- сопряжения

Result<std::uint32_t> AssemblyDocument::resolveIndex(const GeometryRef& ref) const {
    auto def = terminalDefinition(ref.path);
    if (!def) return def.error();
    const Definition& d = geom(def.value());
    if (d.kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "path ends at assembly '" + d.name + "', not at a part"};
    if (!d.topology)
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no geometry: " + d.loadError};
    const std::size_t n = elementCount(*d.topology, ref.element.kind);
    if (ref.element.index) {
        if (*ref.element.index >= n)
            return Error{ErrorCode::InvalidInput, std::string(modeling::toString(ref.element.kind)) + " index " +
                                                      std::to_string(*ref.element.index) + " is out of range in '" +
                                                      d.name + "' (" + std::to_string(n) + ")"};
        return *ref.element.index;
    }
    if (ref.element.name.empty()) return Error{ErrorCode::InvalidInput, "element reference has neither index nor name"};
    if (!d.elementMap)
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no element map; cannot resolve name '" +
                                                  ref.element.name + "'"};
    if (auto i = d.elementMap->find(ref.element.kind, ref.element.name)) return static_cast<std::uint32_t>(*i);
    modeling::TopoReference tr{ref.element.name, ref.element.kind, {}};
    modeling::Resolution r = modeling::resolveReference(tr, *d.elementMap);
    if (r.method != modeling::ResolveMethod::Broken && r.indices.size() == 1)
        return static_cast<std::uint32_t>(r.indices[0]);
    if (r.indices.size() > 1)
        return Error{ErrorCode::InvalidInput, "name '" + ref.element.name + "' resolves to " +
                                                  std::to_string(r.indices.size()) + " elements in '" + d.name + "'"};
    return Error{ErrorCode::InvalidInput, "name '" + ref.element.name + "' not found in '" + d.name + "': " + r.detail};
}

Result<Entity> AssemblyDocument::entityForBound(const GeometryRef& ref, const BoundElement& bound) const {
    auto def = terminalDefinition(ref.path);
    if (!def) return def.error();
    const Definition& d = geom(def.value());
    if (d.kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "path ends at assembly '" + d.name + "', not at a part"};
    if (!d.topology)
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no geometry: " + d.loadError};
    auto e = entityFromIndex(*d.topology, ref.element.kind, bound.index, ref.use);
    if (!e) return e;
    auto t = placementInTopLevel(ref.path);
    if (!t) return t.error();
    return transformEntity(e.value(), t.value());
}

Result<Entity> AssemblyDocument::localEntityForBound(const GeometryRef& ref, const BoundElement& bound) const {
    auto def = terminalDefinition(ref.path);
    if (!def) return def.error();
    const Definition& d = geom(def.value());
    if (d.kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "path ends at assembly '" + d.name + "', not at a part"};
    if (!d.topology)
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no geometry: " + d.loadError};
    return entityFromIndex(*d.topology, ref.element.kind, bound.index, ref.use);
}

Result<TopoDS_Shape> AssemblyDocument::guideShape(const GeometryRef& ref, const BoundElement& bound) const {
    auto def = terminalDefinition(ref.path);
    if (!def) return def.error();
    const Definition& d = geom(def.value());
    if (d.kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "path ends at assembly '" + d.name + "', not at a part"};
    if (!d.topology)
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no geometry: " + d.loadError};
    TopoDS_Shape shape = elementAt(*d.topology, ref.element.kind, bound.index);
    if (shape.IsNull()) return Error{ErrorCode::InvalidInput, "guide element index is out of range in '" + d.name + "'"};
    if (flexibleTop(ref.path) && ref.path.size() > 1) return shape;
    auto t = placementInTopLevel(ref.path);
    if (!t) return t.error();
    gp_Trsf trsf;
    const Quat q = t.value().rotation.normalized();
    trsf.SetTransformation(gp_Quaternion(q.x(), q.y(), q.z(), q.w()),
                           gp_Vec(t.value().position.x(), t.value().position.y(), t.value().position.z()));
    return shape.Moved(TopLoc_Location(trsf));
}

Result<Entity> AssemblyDocument::resolveEntity(const GeometryRef& ref) const {
    auto idx = resolveIndex(ref);
    if (!idx) return idx.error();
    BoundElement b;
    b.index = idx.value();
    return entityForBound(ref, b);
}

Result<Entity> AssemblyDocument::worldEntity(const GeometryRef& ref) const {
    auto e = resolveEntity(ref);
    if (!e) return e;
    return transformEntity(e.value(), findOccurrence(ref.path[0])->placement);
}

Status AssemblyDocument::bindSide(const GeometryRef& ref, BoundElement& bound, bool requireElement) const {
    auto def = terminalDefinition(ref.path);
    if (!def) return def.error();
    if (!requireElement) {
        bound.definition = def.value();
        bound.revision = definitions_[def.value()].revision;
        return ok();
    }
    auto idx = resolveIndex(ref);
    if (!idx) return idx.error();
    const Definition& d = geom(def.value());
    bound.index = idx.value();
    bound.definition = d.id;
    bound.revision = d.revision;
    auto sig = modeling::computeSignature(elementAt(*d.topology, ref.element.kind, bound.index));
    bound.signature = sig ? sig.value() : modeling::GeometricSignature{};
    if (auto e = entityForBound(ref, bound); !e) return e.error();
    return ok();
}

std::vector<std::vector<DocumentMate>*> AssemblyDocument::mateLists() {
    std::vector<std::vector<DocumentMate>*> out{&mates_};
    for (Definition& d : definitions_)
        if (!d.mates.empty()) out.push_back(&d.mates);
    return out;
}

std::vector<const std::vector<DocumentMate>*> AssemblyDocument::mateLists() const {
    std::vector<const std::vector<DocumentMate>*> out{&mates_};
    for (const Definition& d : definitions_)
        if (!d.mates.empty()) out.push_back(&d.mates);
    return out;
}

void AssemblyDocument::eraseMatesIf(const std::function<bool(const DocumentMate&)>& pred) {
    for (auto* list : mateLists()) list->erase(std::remove_if(list->begin(), list->end(), pred), list->end());
    // Folders hold only the mates that still exist.
    for (MateFolder& f : mateFolders_)
        f.mates.erase(std::remove_if(f.mates.begin(), f.mates.end(), [&](MateId id) { return !findMate(id); }), f.mates.end());
}

Status AssemblyDocument::checkMateContainer(DefinitionId container) const {
    if (!hasDefinition(container)) return fail(ErrorCode::InvalidInput, "unknown definition " + std::to_string(container));
    const Definition& d = definitions_[container];
    if (d.kind != DefinitionKind::Assembly)
        return fail(ErrorCode::InvalidInput, "'" + d.name + "' is a part: mates are written into assemblies");
    if (isReadOnlyAssembly(container))
        return fail(ErrorCode::InvalidInput, "subassembly '" + d.name + "' comes from an external document and is read-only");
    return ok();
}

std::optional<DefinitionId> AssemblyDocument::mateContainer(MateId id) const {
    if (std::any_of(mates_.begin(), mates_.end(), [&](const DocumentMate& m) { return m.id == id; })) return root();
    for (const Definition& d : definitions_)
        for (const DocumentMate& m : d.mates)
            if (m.id == id) return d.id;
    return std::nullopt;
}

Status AssemblyDocument::editMate(MateId id, MateSpec spec) {
    const auto container = mateContainer(id);
    if (!container) return fail(ErrorCode::InvalidInput, "unknown mate " + std::to_string(id));
    if (auto c = checkMateContainer(*container); !c) return c;
    std::vector<DocumentMate>& list = *container == root() ? mates_ : definitions_[*container].mates;
    auto it = std::find_if(list.begin(), list.end(), [&](const DocumentMate& m) { return m.id == id; });
    // Проверка и привязка — как при добавлении, на копии без изменения документа.
    const std::size_t pos = static_cast<std::size_t>(it - list.begin());
    DocumentMate old = *it;
    const MateId savedNext = nextMate_;
    list.erase(list.begin() + static_cast<std::ptrdiff_t>(pos));
    auto added = addMate(std::move(spec), *container);
    nextMate_ = savedNext;
    if (!added) {
        list.insert(list.begin() + static_cast<std::ptrdiff_t>(pos), std::move(old));
        return added.error();
    }
    DocumentMate fresh = std::move(list.back());
    list.pop_back();
    fresh.id = id;
    fresh.suppressed = old.suppressed;
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(pos), std::move(fresh));
    return ok();
}

Status AssemblyDocument::setMateSuppressed(MateId id, bool suppressed) {
    const auto container = mateContainer(id);
    if (!container) return fail(ErrorCode::InvalidInput, "unknown mate " + std::to_string(id));
    if (auto c = checkMateContainer(*container); !c) return c;
    for (auto* list : mateLists())
        for (DocumentMate& m : *list)
            if (m.id == id) {
                m.suppressed = suppressed;
                return ok();
            }
    return fail(ErrorCode::InvalidInput, "unknown mate " + std::to_string(id));
}

Result<Mate> AssemblyDocument::solverMate(const DocumentMate& mate, ComponentId a, ComponentId b,
                                          ComponentId c) const {
    const MateSpec& s = mate.spec;
    if (s.type == MateType::Rigid) return Mate::rigid(a, b, mate.rigidRelative);
    // Сторона — деталь гибкой подсборки: сущность в СК самой детали (она — тело решателя).
    const bool localA = flexibleTop(s.a.path) && s.a.path.size() > 1;
    const bool localB = flexibleTop(s.b.path) && s.b.path.size() > 1;
    const bool guideType = s.type == MateType::Cam || s.type == MateType::Slot || s.type == MateType::Path;
    auto ea = localA ? localEntityForBound(s.a, mate.bound[0]) : entityForBound(s.a, mate.bound[0]);
    if (!ea) return ea.error();
    // Кулачок, паз и путь: сторона b — цепочка граней/рёбер, сущности у неё нет (метка в начале координат).
    Result<Entity> eb = guideType ? Result<Entity>(Entity::makePoint(Vec3::Zero()))
                                  : (localB ? localEntityForBound(s.b, mate.bound[1]) : entityForBound(s.b, mate.bound[1]));
    if (!eb) return eb.error();
    Mate m;
    m.type = s.type;
    m.a = Feature{a, ea.value()};
    m.b = Feature{b, eb.value()};
    m.value = s.value;
    m.valueMax = s.valueMax;
    m.alignment = s.alignment;
    m.internalTangency = s.internalTangency;
    m.lockRotation = s.lockRotation;
    m.lockPhase = mate.lockPhase;
    if (s.type == MateType::Gear) m.gearPhase = mate.gearPhase;
    m.leftHanded = s.leftHanded;
    m.followTangent = s.followTangent;
    m.phase = mate.mechPhase;
    if (s.extra.size() != mate.extraBound.size()) return Error{ErrorCode::InvalidInput, "mate extra references are not bound"};
    if (guideType) {
        std::vector<TopoDS_Shape> shapes;
        for (std::size_t k = 1; k < s.sideCount(); ++k) {
            auto shape = guideShape(s.side(k), mate.boundAt(k));
            if (!shape) return shape.error();
            shapes.push_back(shape.value());
        }
        if (s.type == MateType::Cam) {
            auto guide = makeSurfaceGuide(shapes);
            if (!guide) return guide.error();
            m.surfaceGuide = guide.value();
        } else {
            auto guide = makeCurveGuide(shapes);
            if (!guide) return guide.error();
            m.curveGuide = guide.value();
        }
        return m;
    }
    std::vector<Entity> extra;
    for (std::size_t k = 0; k < s.extra.size(); ++k) {
        const bool localE = flexibleTop(s.extra[k].path) && s.extra[k].path.size() > 1;
        auto e = localE ? localEntityForBound(s.extra[k], mate.extraBound[k]) : entityForBound(s.extra[k], mate.extraBound[k]);
        if (!e) return e.error();
        extra.push_back(e.value());
    }
    if (s.type == MateType::Width || s.type == MateType::Hinge) {
        if (extra.size() != 2) {
            if (s.type == MateType::Width) return Error{ErrorCode::InvalidInput, "width mate needs two more faces"};
            return Error{ErrorCode::InvalidInput, "hinge mate needs a plane on each component"};
        }
        m.a2 = Feature{a, extra[0]};
        m.b2 = Feature{b, extra[1]};
    } else if (!extra.empty()) {
        m.c = Feature{c, extra[0]};
    }
    return m;
}

namespace {

// Число дополнительных ссылок, допустимое для типа сопряжения: {наименьшее, наибольшее}.
std::pair<std::size_t, std::size_t> extraSideRange(MateType type) {
    switch (type) {
        case MateType::Symmetric: return {1, 1};
        case MateType::Width: return {2, 2};
        case MateType::Hinge: return {2, 2};
        case MateType::Cam:
        case MateType::Slot:
        case MateType::Path: return {0, 255};
        case MateType::Angle: return {0, 1};
        default: return {0, 0};
    }
}

}  // namespace

Result<MateId> AssemblyDocument::addMate(MateSpec spec, std::optional<DefinitionId> container) {
    const DefinitionId where = container.value_or(root());
    if (auto c = checkMateContainer(where); !c) return c.error();
    const bool rigid = spec.type == MateType::Rigid;
    const auto [minExtra, maxExtra] = extraSideRange(spec.type);
    if (spec.extra.size() < minExtra || spec.extra.size() > maxExtra)
        return Error{ErrorCode::InvalidInput, std::string(toString(spec.type)) + " mate takes " +
                                                  (minExtra == maxExtra ? std::to_string(minExtra)
                                                                        : std::to_string(minExtra) + " to " + std::to_string(maxExtra)) +
                                                  " additional references, got " + std::to_string(spec.extra.size())};
    if (spec.lockRotation && spec.type != MateType::Concentric)
        return Error{ErrorCode::InvalidInput, "rotation lock applies to concentric mates only"};
    for (std::size_t k = 0; k < spec.sideCount(); ++k) {
        GeometryRef* r = &spec.side(k);
        // Ссылка через экземпляр массива — по устойчивому ключу (раздел 5); массивы — верхнего уровня.
        if (r->instance) {
            if (where != root())
                return Error{ErrorCode::InvalidInput, "pattern instances can be mated only at the top level"};
            if (auto s = resolveInstanceRef(*r); !s) return s.error();
        }
        if (r->path.empty()) return Error{ErrorCode::InvalidInput, "mate reference has an empty occurrence path"};
        const auto parent = parentOf(r->path[0]);
        if (!parent || *parent != where)
            return Error{ErrorCode::InvalidInput, occName(r->path[0]) + (where == root()
                                                                             ? std::string(" is not a top-level occurrence")
                                                                             : " is not an occurrence of '" +
                                                                                   definitions_[where].name + "'")};
        if (where == root() && findOccurrence(r->path[0])->pattern) {
            auto key = instanceRefOf(r->path[0]);
            if (!key) return Error{ErrorCode::InvalidInput, occName(r->path[0]) + " is an instance of an unknown pattern"};
            r->instance = *key;
        } else {
            r->instance.reset();
        }
        if (rigid && where == root() && findOccurrence(r->path[0])->flexible)
            return Error{ErrorCode::InvalidInput, "a rigid mate cannot reference flexible " + occName(r->path[0]) +
                                                      ": it has no single body"};
    }
    if ((spec.type == MateType::Width || spec.type == MateType::Hinge) &&
        (spec.extra[0].path[0] != spec.a.path[0] || spec.extra[1].path[0] != spec.b.path[0]))
        return Error{ErrorCode::InvalidInput, std::string("the faces of a ") + (spec.type == MateType::Width ? "width" : "hinge") +
                                                  " pair must belong to one occurrence"};
    if (spec.type == MateType::Cam || spec.type == MateType::Slot || spec.type == MateType::Path) {
        // Цепочка граней (кулачок) или рёбер (паз, путь) лежит на одном вхождении.
        const ElementKind kind = spec.type == MateType::Cam ? ElementKind::Face : ElementKind::Edge;
        for (std::size_t k = 1; k < spec.sideCount(); ++k) {
            if (spec.side(k).element.kind != kind)
                return Error{ErrorCode::InvalidInput, kind == ElementKind::Face
                                                          ? "the guide chain of a cam must consist of faces"
                                                          : "the guide chain of a slot or path must consist of edges"};
            if (spec.side(k).path[0] != spec.b.path[0])
                return Error{ErrorCode::InvalidInput, "the guide chain must belong to one occurrence"};
        }
    }
    if (rigid && spec.a.instance && spec.b.instance && spec.a.path[0] == spec.b.path[0])
        return Error{ErrorCode::InvalidInput, "a rigid mate needs two different occurrences"};
    if (rigid) {
        spec.a.path.resize(1);
        spec.b.path.resize(1);
    }
    DocumentMate m;
    m.spec = std::move(spec);
    if (auto s = bindSide(m.spec.a, m.bound[0], !rigid); !s) return s.error();
    if (auto s = bindSide(m.spec.b, m.bound[1], !rigid); !s) return s.error();
    m.extraBound.resize(m.spec.extra.size());
    for (std::size_t k = 0; k < m.spec.extra.size(); ++k)
        if (auto s = bindSide(m.spec.extra[k], m.extraBound[k], true); !s) return s.error();
    if (rigid) {
        const Transform pa = findOccurrence(m.spec.a.path[0])->placement;
        const Transform pb = findOccurrence(m.spec.b.path[0])->placement;
        m.rigidRelative = pa.inverse() * pb;
    }
    // Компоненты решателя для проверки: a, b и опорная сущность c получают номера в порядке появления.
    const bool same = sameComponent(m.spec.a, m.spec.b);
    const ComponentId ta = 0, tb = same ? 0 : 1;
    ComponentId tc = 2;
    if (!m.spec.extra.empty()) tc = sameComponent(m.spec.extra[0], m.spec.a) ? ta : sameComponent(m.spec.extra[0], m.spec.b) ? tb : 2;
    auto sm = solverMate(m, ta, tb, tc);
    if (!sm) return sm.error();
    auto prepared = prepareMate(sm.value());
    if (!prepared) return prepared.error();
    if (const MateType t = m.spec.type; t == MateType::Screw || t == MateType::RackPinion || t == MateType::Hinge ||
                                        t == MateType::Universal || t == MateType::LinearCoupling) {
        // Состояние отсчёта механического сопряжения — по положениям при добавлении.
        auto pa = componentPose(m.spec.a.path);
        if (!pa) return pa.error();
        auto pb = componentPose(m.spec.b.path);
        if (!pb) return pb.error();
        auto phase = initialMechPhase(prepared.value(), pa.value(), pb.value());
        if (!phase) return phase.error();
        m.mechPhase = std::move(phase).value();
    }
    if (m.spec.type == MateType::Gear) {
        // Фаза передачи — углы осей при добавлении (положения тел: вхождение или деталь гибкой подсборки).
        auto pa = componentPose(m.spec.a.path);
        if (!pa) return pa.error();
        auto pb = componentPose(m.spec.b.path);
        if (!pb) return pb.error();
        auto phase = gearAngles(prepared.value(), pa.value(), pb.value());
        if (!phase) return phase.error();
        m.gearPhase = phase.value();
    }
    if (m.spec.lockRotation) {
        // Блокировка поворота запоминает относительный угол осей при добавлении.
        auto phase = lockAngle(prepared.value(), findOccurrence(m.spec.a.path[0])->placement,
                               findOccurrence(m.spec.b.path[0])->placement);
        if (!phase) return phase.error();
        m.lockPhase = phase.value();
    }
    m.id = nextMate_++;
    std::vector<DocumentMate>& list = where == root() ? mates_ : definitions_[where].mates;
    list.push_back(std::move(m));
    return list.back().id;
}

// The phase of every gear mate is taken again at the current poses: the angles of a gear mate are wrapped to
// (-pi, pi] about the phase, so a train turned through more than half a turn needs the reference moved along
// (a solved mate holds the relation of the increments, so the new reference is the same relation).
Status AssemblyDocument::rebaseGearPhases() {
    for (auto* list : mateLists())
        for (DocumentMate& m : *list) {
            if (m.spec.type != MateType::Gear || m.suppressed || m.broken()) continue;
            const bool same = sameComponent(m.spec.a, m.spec.b);
            const ComponentId ta = 0, tb = same ? 0 : 1;
            auto sm = solverMate(m, ta, tb, 2);
            if (!sm) return sm.error();
            auto prepared = prepareMate(sm.value());
            if (!prepared) return prepared.error();
            auto pa = componentPose(m.spec.a.path);
            if (!pa) return pa.error();
            auto pb = componentPose(m.spec.b.path);
            if (!pb) return pb.error();
            auto phase = gearAngles(prepared.value(), pa.value(), pb.value());
            if (!phase) return phase.error();
            m.gearPhase = phase.value();
        }
    return ok();
}

Status AssemblyDocument::removeMate(MateId id) {
    const auto container = mateContainer(id);
    if (!container) return fail(ErrorCode::InvalidInput, "unknown mate " + std::to_string(id));
    if (auto c = checkMateContainer(*container); !c) return c;
    eraseMatesIf([&](const DocumentMate& m) { return m.id == id; });
    motors_.erase(std::remove_if(motors_.begin(), motors_.end(), [&](const AssemblyMotor& e) { return e.mate == id; }), motors_.end());
    pruneConfigurationColumns();
    return ok();
}

const DocumentMate* AssemblyDocument::findMate(MateId id) const {
    for (const auto* list : mateLists())
        for (const DocumentMate& m : *list)
            if (m.id == id) return &m;
    return nullptr;
}

// ---------------------------------------------------------------- решение

namespace {

// Детали-листья определения сборки (пути относительно определения) в порядке обхода в глубину.
void collectLeaves(const std::vector<Definition>& defs, DefinitionId def, bool skipSuppressed, OccurrencePath& rel,
                   std::vector<OccurrencePath>& out) {
    for (const Occurrence& o : defs[def].occurrences) {
        if (skipSuppressed && o.suppressed) continue;
        rel.push_back(o.id);
        if (defs[o.definition].kind == DefinitionKind::Part) out.push_back(rel);
        else collectLeaves(defs, o.definition, skipSuppressed, rel, out);
        rel.pop_back();
    }
}

}  // namespace

void AssemblyDocument::syncFlexible(Occurrence& top) {
    if (!top.flexible) return;
    std::vector<OccurrencePath> leaves;
    OccurrencePath rel;
    collectLeaves(definitions_, top.definition, false, rel, leaves);
    std::map<OccurrencePath, FlexiblePose> next;
    for (const OccurrencePath& leaf : leaves) {
        auto it = top.flexComponents.find(leaf);
        if (it != top.flexComponents.end()) {
            next[leaf] = it->second;
        } else {
            FlexiblePose pose;
            pose.placement = flexiblePlacementOf(top, leaf);
            next[leaf] = pose;
        }
    }
    top.flexComponents = std::move(next);
}

Status AssemblyDocument::setOccurrenceFlexible(OccurrenceId id, bool flexible) {
    Occurrence* o = findOccurrenceMutable(id);
    if (!o) return fail(ErrorCode::InvalidInput, "unknown " + occName(id));
    if (parentOf(id) != std::optional<DefinitionId>(root()))
        return fail(ErrorCode::InvalidInput, "only top-level subassemblies can be flexible");
    if (definitions_[o->definition].kind != DefinitionKind::Assembly)
        return fail(ErrorCode::InvalidInput, occName(id) + " is a part: only subassemblies can be flexible");
    if (o->flexible == flexible) return ok();
    if (flexible) {
        if (o->pattern)
            return fail(ErrorCode::InvalidInput, occName(id) + " is a pattern instance: a flexible subassembly cannot be patterned");
        for (const ComponentPattern& p : patterns_)
            if (p.seed == id || p.reference == std::optional<OccurrenceId>(id))
                return fail(ErrorCode::InvalidInput, occName(id) + " is the seed or reference of pattern " +
                                                         std::to_string(p.id) + ": a flexible subassembly cannot be patterned");
        for (const DocumentMate& m : mates_)
            if (m.spec.type == MateType::Rigid && (m.spec.a.path[0] == id || m.spec.b.path[0] == id))
                return fail(ErrorCode::InvalidInput, occName(id) + " is referenced by rigid mate " + std::to_string(m.id) +
                                                         ": a flexible subassembly has no single body");
        o->flexible = true;
        o->flexComponents.clear();
        syncFlexible(*o);
    } else {
        o->flexible = false;
        o->flexComponents.clear();
    }
    return ok();
}

Status AssemblyDocument::setComponentPlacement(const OccurrencePath& path, const Transform& placement) {
    if (path.empty()) return fail(ErrorCode::InvalidInput, "occurrence path is empty");
    if (path.size() == 1) return setPlacement(path[0], placement);
    Occurrence* top = findOccurrenceMutable(path[0]);
    if (!flexibleTop(path))
        return fail(ErrorCode::InvalidInput, occName(path[0]) + " is a rigid subassembly: move it as a whole or make it flexible");
    auto terminal = terminalDefinition(path);
    if (!terminal) return terminal.error();
    if (definitions_[terminal.value()].kind != DefinitionKind::Part)
        return fail(ErrorCode::InvalidInput, "the path does not end at a part");
    syncFlexible(*top);
    auto it = top->flexComponents.find(OccurrencePath(path.begin() + 1, path.end()));
    if (it == top->flexComponents.end()) return fail(ErrorCode::InvalidInput, "the path is not a component of the subassembly");
    it->second.placement = placement;
    it->second.placement.rotation.normalize();
    return ok();
}

Status AssemblyDocument::setComponentFixed(const OccurrencePath& path, bool fixed) {
    if (path.empty()) return fail(ErrorCode::InvalidInput, "occurrence path is empty");
    if (path.size() == 1) return setFixed(path[0], fixed);
    Occurrence* top = findOccurrenceMutable(path[0]);
    if (!flexibleTop(path))
        return fail(ErrorCode::InvalidInput, occName(path[0]) + " is a rigid subassembly: fix it as a whole or make it flexible");
    auto terminal = terminalDefinition(path);
    if (!terminal) return terminal.error();
    if (definitions_[terminal.value()].kind != DefinitionKind::Part)
        return fail(ErrorCode::InvalidInput, "the path does not end at a part");
    syncFlexible(*top);
    auto it = top->flexComponents.find(OccurrencePath(path.begin() + 1, path.end()));
    if (it == top->flexComponents.end()) return fail(ErrorCode::InvalidInput, "the path is not a component of the subassembly");
    it->second.fixed = fixed;
    return ok();
}

std::vector<std::pair<OccurrencePath, FlexiblePose>> AssemblyDocument::flexiblePoseList(const Occurrence& top,
                                                                                         bool skipSuppressed) const {
    std::vector<OccurrencePath> leaves;
    OccurrencePath rel;
    collectLeaves(definitions_, top.definition, skipSuppressed, rel, leaves);
    std::vector<std::pair<OccurrencePath, FlexiblePose>> out;
    for (const OccurrencePath& leaf : leaves) {
        FlexiblePose pose;
        pose.placement = flexiblePlacementOf(top, leaf);
        if (auto it = top.flexComponents.find(leaf); it != top.flexComponents.end()) pose.fixed = it->second.fixed;
        OccurrencePath full{top.id};
        full.insert(full.end(), leaf.begin(), leaf.end());
        out.emplace_back(std::move(full), pose);
    }
    return out;
}

Result<std::vector<std::pair<OccurrencePath, FlexiblePose>>> AssemblyDocument::flexibleComponents(OccurrenceId id) const {
    const Occurrence* top = findOccurrence(id);
    if (!top || !top->flexible) return Error{ErrorCode::InvalidInput, occName(id) + " is not a flexible subassembly"};
    return flexiblePoseList(*top, true);
}

Result<AssemblyDocument::SolverModel> AssemblyDocument::buildSolverModel() const { return buildSolverModelWith({}); }

Result<AssemblyDocument::SolverModel> AssemblyDocument::buildSolverModelWith(
    const std::set<OccurrenceId>& extraInstances) const {
    SolverModel model;
    std::map<OccurrencePath, ComponentId> comp;
    // Экземпляры массивов, на которые ссылаются действующие сопряжения (или которые нужны
    // вызывающему): зависимые переменные решателя с явной связью с исходным и опорным
    // вхождениями (link.hpp), без повторных проходов решения.
    std::set<OccurrenceId> needed = extraInstances;
    for (const DocumentMate& m : mates_)
        if (!m.suppressed && !m.broken())
            for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
                const GeometryRef& r = m.spec.side(k);
                if (r.instance && !r.path.empty()) needed.insert(r.path[0]);
            }
    // Опорное вхождение, само являющееся экземпляром другого массива, — тоже зависимая переменная.
    for (bool grew = true; grew;) {
        grew = false;
        for (OccurrenceId id : std::vector<OccurrenceId>(needed.begin(), needed.end())) {
            const Occurrence* o = findOccurrence(id);
            if (!o || !o->pattern) continue;
            for (const ComponentPattern& p : patterns_) {
                if (p.id != *o->pattern || !p.reference) continue;
                const Occurrence* ref = findOccurrence(*p.reference);
                if (ref && ref->pattern && needed.insert(*p.reference).second) grew = true;
            }
        }
    }
    struct InstanceInfo {
        const ComponentPattern* pattern = nullptr;
        std::size_t index = 0;
    };
    const auto instanceInfo = [&](OccurrenceId id) {
        InstanceInfo info;
        for (const ComponentPattern& p : patterns_)
            for (std::size_t i = 0; i < p.instances.size(); ++i)
                if (p.instances[i] == id) {
                    info.pattern = &p;
                    info.index = i;
                    return info;
                }
        return info;
    };
    const auto live = [&](OccurrenceId id) {
        const Occurrence* o = findOccurrence(id);
        return o && !o->suppressed;
    };
    // Связь возможна, если исходное и опорное вхождения участвуют в решении; иначе экземпляр —
    // неподвижный компонент на позе массива.
    const auto linkable = [&](const InstanceInfo& info) {
        return info.pattern && info.index < info.pattern->transforms.size() && live(info.pattern->seed) &&
               (!info.pattern->reference || live(*info.pattern->reference));
    };
    std::vector<std::pair<OccurrenceId, InstanceInfo>> links;
    for (const Occurrence& o : topLevel()) {
        if (o.suppressed) continue;
        if (o.flexible && definitions_[o.definition].kind == DefinitionKind::Assembly) {
            // Гибкая подсборка: каждая деталь — тело решателя (мировое положение = СК вхождения · положение детали).
            std::vector<OccurrencePath> leaves;
            OccurrencePath rel;
            collectLeaves(definitions_, o.definition, true, rel, leaves);
            for (const OccurrencePath& leaf : leaves) {
                OccurrencePath full{o.id};
                full.insert(full.end(), leaf.begin(), leaf.end());
                bool fixed = o.fixed;
                if (auto it = o.flexComponents.find(leaf); it != o.flexComponents.end()) fixed = fixed || it->second.fixed;
                const Transform world = o.placement * flexiblePlacementOf(o, leaf);
                comp[full] = model.assembly.addComponent(o.name + "/" + findOccurrence(leaf.back())->name, world, fixed);
                model.occurrenceOf.push_back(o.id);
                model.componentPath.push_back(full);
            }
            continue;
        }
        bool dependent = false;
        if (o.pattern) {
            if (!needed.count(o.id)) continue;
            const InstanceInfo info = instanceInfo(o.id);
            dependent = linkable(info);
            if (dependent) links.emplace_back(o.id, info);
        }
        comp[{o.id}] = model.assembly.addComponent(o.name, o.placement, o.pattern && !dependent ? true : o.fixed);
        model.occurrenceOf.push_back(o.id);
        model.componentPath.push_back({o.id});
    }
    for (const auto& [id, info] : links) {
        Link l;
        l.dependent = comp.at(OccurrencePath{id});
        l.seed = comp.at(OccurrencePath{info.pattern->seed});
        if (info.pattern->reference) l.reference = comp.at(OccurrencePath{*info.pattern->reference});
        l.relative = info.pattern->transforms[info.index];
        if (auto added = model.assembly.addLink(l); !added) return added.error();
    }
    // Тело решателя ссылки: деталь гибкой подсборки — по полному пути, остальное — вхождение верхнего уровня.
    auto keyOf = [&](const OccurrencePath& path) {
        if (flexibleTop(path) && path.size() > 1) return path;
        return OccurrencePath{path[0]};
    };
    auto through = [&](const OccurrencePath& path) {
        return std::any_of(path.begin(), path.end(), [&](OccurrenceId id) {
            const Occurrence* o = findOccurrence(id);
            return o && o->suppressed;
        });
    };
    // Сопряжение (верхнего уровня или определения, тогда с путями от вхождения гибкой подсборки).
    auto place = [&](const DocumentMate& stored, const OccurrencePath& prefix) {
        DocumentMate m = stored;
        for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
            GeometryRef& r = m.spec.side(k);
            r.path.insert(r.path.begin(), prefix.begin(), prefix.end());
        }
        // Сопряжение со ссылкой через подавленное (исключённое) вхождение на любом уровне пути
        // отключается без ошибки.
        bool suppressedThrough = false;
        for (std::size_t k = 0; k < m.spec.sideCount(); ++k) suppressedThrough = suppressedThrough || through(m.spec.side(k).path);
        if (m.suppressed || suppressedThrough) {
            model.suppressedMates.push_back(m.id);
            return;
        }
        if (m.broken()) {
            model.brokenMates.push_back(m.id);
            return;
        }
        auto ia = comp.find(keyOf(m.spec.a.path));
        auto ib = comp.find(keyOf(m.spec.b.path));
        auto ic = m.spec.extra.empty() ? ia : comp.find(keyOf(m.spec.extra[0].path));
        if (ia == comp.end() || ib == comp.end() || ic == comp.end()) {
            model.rejected.emplace_back(m.id, "mate references an occurrence that is not a solver component");
            return;
        }
        auto sm = solverMate(m, ia->second, ib->second, ic->second);
        if (!sm) {
            model.rejected.emplace_back(m.id, sm.error().message);
            return;
        }
        auto id = model.assembly.addMate(sm.value());
        if (!id) {
            model.rejected.emplace_back(m.id, id.error().message);
            return;
        }
        model.documentMateOf[id.value()] = m.id;
    };
    for (const DocumentMate& m : mates_) place(m, {});
    // Сопряжения определений гибких подсборок: по одному набору на каждое вхождение узла.
    std::function<void(DefinitionId, OccurrencePath&)> visit = [&](DefinitionId def, OccurrencePath& prefix) {
        for (const DocumentMate& m : definitions_[def].mates) place(m, prefix);
        for (const Occurrence& o : definitions_[def].occurrences) {
            if (o.suppressed || definitions_[o.definition].kind != DefinitionKind::Assembly) continue;
            prefix.push_back(o.id);
            visit(o.definition, prefix);
            prefix.pop_back();
        }
    };
    for (const Occurrence& o : topLevel()) {
        if (o.suppressed || !o.flexible || definitions_[o.definition].kind != DefinitionKind::Assembly) continue;
        OccurrencePath prefix{o.id};
        visit(o.definition, prefix);
    }
    return model;
}

namespace {

DocumentSolveReport translate(const AssemblyDocument::SolverModel& model, SolveResult result) {
    DocumentSolveReport rep;
    auto mapMates = [&](const std::vector<MateId>& ids) {
        std::vector<MateId> out;
        for (MateId id : ids) out.push_back(model.documentMateOf.at(id));
        return out;
    };
    for (const SubsystemReport& s : result.subsystems) {
        DocumentSubsystem d;
        for (ComponentId c : s.components) {
            const OccurrenceId top = model.occurrenceOf[c];
            if (std::find(d.occurrences.begin(), d.occurrences.end(), top) == d.occurrences.end()) d.occurrences.push_back(top);
            d.components.push_back(model.componentPath[c]);
        }
        d.mates = mapMates(s.mates);
        for (const LimitStatus& l : s.limits) d.limits.push_back({model.documentMateOf.at(l.id), l.state, l.measure});
        d.status = s.status;
        d.dof = s.dof;
        d.rank = s.rank;
        d.redundantMates = mapMates(s.redundantMates);
        d.conflictingMates = mapMates(s.conflictingMates);
        rep.subsystems.push_back(std::move(d));
    }
    rep.brokenMates = model.brokenMates;
    rep.suppressedMates = model.suppressedMates;
    for (const auto& r : model.rejected) rep.brokenMates.push_back(r.first);
    rep.totalDof = result.totalDof;
    rep.residualNorm = result.residualNorm;
    rep.success = result.success();
    rep.solver = std::move(result);
    return rep;
}

}  // namespace

// Записывает положения тел решателя: вхождения верхнего уровня и детали гибких подсборок.
void AssemblyDocument::applyPoses(const SolverModel& model, const std::vector<Transform>& poses) {
    for (std::size_t i = 0; i < model.componentPath.size(); ++i) {
        const OccurrencePath& path = model.componentPath[i];
        Occurrence* o = findOccurrenceMutable(path[0]);
        if (path.size() == 1) {
            o->placement = poses[i];
            continue;
        }
        FlexiblePose& fp = o->flexComponents[OccurrencePath(path.begin() + 1, path.end())];
        fp.placement = o->placement.inverse() * poses[i];
        fp.placement.rotation.normalize();
    }
}

Result<DocumentSolveReport> AssemblyDocument::solvePass(const SolverOptions& options) {
    for (Occurrence& o : definitions_[0].occurrences) syncFlexible(o);
    auto model = buildSolverModel();
    if (!model) return model.error();
    for (const auto& [id, reason] : model.value().rejected)
        for (auto* list : mateLists())
            for (DocumentMate& m : *list)
                if (m.id == id && !isReadOnlyAssembly(*mateContainer(id))) m.brokenReason = reason;
    SolveResult r = assembly_v2::solve(model.value().assembly, options);
    applyPoses(model.value(), r.poses);
    if (auto u = updatePatterns(); !u) return u.error();
    return translate(model.value(), std::move(r));
}

Result<DocumentSolveReport> AssemblyDocument::solve(const SolverOptions& options) {
    // Экземпляры массивов в сопряжениях — зависимые переменные одной системы (buildSolverModel):
    // решение одно, повторных проходов нет (docs/assembly/SOLVER.md, раздел 2.10).
    return solvePass(options);
}

Result<DocumentSolveReport> AssemblyDocument::drag(OccurrenceId occurrence, const Vec3& localPoint,
                                                   const Vec3& target, const SolverOptions& options) {
    return dragComponent({occurrence}, localPoint, target, options);
}

Result<DocumentSolveReport> AssemblyDocument::dragComponent(const OccurrencePath& component, const Vec3& localPoint,
                                                            const Vec3& target, const SolverOptions& options) {
    if (component.empty()) return Error{ErrorCode::InvalidInput, "occurrence path is empty"};
    const Occurrence* dragged = findOccurrence(component[0]);
    if (!dragged) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(component[0])};
    for (Occurrence& o : definitions_[0].occurrences) syncFlexible(o);
    // Экземпляр массива — зависимая переменная: перетаскивание сдвигает исходное вхождение.
    auto model = buildSolverModelWith(dragged->pattern ? std::set<OccurrenceId>{component[0]} : std::set<OccurrenceId>{});
    if (!model) return model.error();
    const auto& paths = model.value().componentPath;
    auto it = std::find(paths.begin(), paths.end(), component);
    if (it == paths.end())
        return Error{ErrorCode::InvalidInput,
                     occName(component[0]) + " is not a component that can be dragged (a flexible subassembly is dragged by its parts)"};
    DragGoal goal;
    goal.component = static_cast<ComponentId>(it - paths.begin());
    goal.localPoint = localPoint;
    goal.target = target;
    auto r = assembly_v2::drag(model.value().assembly, goal, options);
    if (!r) return r.error();
    applyPoses(model.value(), r.value().poses);
    if (auto u = updatePatterns(); !u) return u.error();
    return translate(model.value(), std::move(r).value());
}

// ---------------------------------------------------------------- замена

Result<BoundElement> AssemblyDocument::remapSide(const GeometryRef& ref, const BoundElement& old,
                                                 DefinitionId newDefinition) const {
    const Definition& d = geom(newDefinition);
    if (d.kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "path ends at assembly '" + d.name + "', not at a part"};
    if (!d.topology)
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no geometry: " + d.loadError};
    const ElementKind kind = ref.element.kind;
    const std::size_t n = elementCount(*d.topology, kind);
    std::optional<std::uint32_t> found;
    std::string why;
    if (!ref.element.name.empty() && d.elementMap) {
        modeling::TopoReference tr{ref.element.name, kind, old.signature};
        modeling::Resolution r = modeling::resolveReference(tr, *d.elementMap);
        if (r.method != modeling::ResolveMethod::Broken && r.indices.size() == 1)
            found = static_cast<std::uint32_t>(r.indices[0]);
        else if (r.indices.size() > 1)
            why = "name '" + ref.element.name + "' resolves to " + std::to_string(r.indices.size()) + " elements";
        else
            why = "name '" + ref.element.name + "': " + r.detail;
    } else {
        const double scale = shapeScale(d.shape);
        if (old.index < n) {
            auto sig = modeling::computeSignature(elementAt(*d.topology, kind, old.index));
            if (!old.signature.valid ||
                (sig && std::isfinite(modeling::signatureDistance(old.signature, sig.value(), scale))))
                found = old.index;
        }
        if (!found && old.signature.valid) {
            double best = std::numeric_limits<double>::infinity(), second = best;
            std::uint32_t bestIndex = 0;
            for (std::uint32_t i = 0; i < n; ++i) {
                auto sig = modeling::computeSignature(elementAt(*d.topology, kind, i));
                if (!sig) continue;
                const double dist = modeling::signatureDistance(old.signature, sig.value(), scale);
                if (dist < best) {
                    second = best;
                    best = dist;
                    bestIndex = i;
                } else if (dist < second) {
                    second = dist;
                }
            }
            const modeling::ResolveOptions ro;
            if (best <= ro.maxSignatureDistance && best < ro.ambiguityRatio * second) {
                found = bestIndex;
            } else {
                std::ostringstream s;
                s << "no " << modeling::toString(kind) << " of '" << d.name << "' matches the referenced "
                  << old.signature.geometry << " (closest signature distance " << best;
                if (std::isfinite(second)) s << ", next " << second;
                s << ")";
                why = s.str();
            }
        } else if (!found) {
            why = std::string(modeling::toString(kind)) + " index " + std::to_string(old.index) +
                  " does not exist in '" + d.name + "'";
        }
    }
    if (!found) return Error{ErrorCode::InvalidInput, why};
    BoundElement b;
    b.index = *found;
    b.definition = d.id;
    b.revision = d.revision;
    auto sig = modeling::computeSignature(elementAt(*d.topology, kind, b.index));
    b.signature = sig ? sig.value() : modeling::GeometricSignature{};
    if (auto e = entityForBound(ref, b); !e) return e.error();
    return b;
}

void AssemblyDocument::revalidateMates(ReplaceReport& report) {
    for (auto* list : mateLists()) revalidateList(*list, report);
}

void AssemblyDocument::revalidateList(std::vector<DocumentMate>& list, ReplaceReport& report) {
    for (DocumentMate& m : list) {
        const bool rigid = m.spec.type == MateType::Rigid;
        bool remapped = false;
        std::string reason;
        const std::size_t sides = m.spec.sideCount();
        std::vector<BoundElement> nb;
        for (std::size_t k = 0; k < sides; ++k) nb.push_back(m.boundAt(k));
        for (std::size_t k = 0; k < sides && reason.empty(); ++k) {
            const GeometryRef& side = m.spec.side(k);
            auto def = terminalDefinition(side.path);
            if (!def) {
                reason = def.error().message;
                break;
            }
            if (rigid) continue;
            const Definition& d = definitions_[def.value()];
            if (d.id == m.boundAt(k).definition && d.revision == m.boundAt(k).revision && !m.broken()) continue;
            auto b = remapSide(side, m.boundAt(k), d.id);
            if (!b) {
                reason = b.error().message;
                break;
            }
            nb[k] = b.value();
            remapped = true;
        }
        if (reason.empty() && remapped) {
            DocumentMate trial = m;
            for (std::size_t k = 0; k < sides; ++k) trial.boundAt(k) = nb[k];
            const bool same = sameComponent(m.spec.a, m.spec.b);
            const ComponentId ta = 0, tb = same ? 0 : 1;
            ComponentId tcc = 2;
            if (!m.spec.extra.empty())
                tcc = sameComponent(m.spec.extra[0], m.spec.a) ? ta : sameComponent(m.spec.extra[0], m.spec.b) ? tb : 2;
            auto sm = solverMate(trial, ta, tb, tcc);
            if (!sm) reason = sm.error().message;
            else if (auto p = prepareMate(sm.value()); !p) reason = p.error().message;
        }
        if (!reason.empty()) {
            m.brokenReason = reason;
            report.broken.emplace_back(m.id, reason);
        } else if (remapped) {
            for (std::size_t k = 0; k < sides; ++k) m.boundAt(k) = nb[k];
            m.brokenReason.clear();
            // Ссылка по имени следует за элементом (новое основное имя).
            for (std::size_t k = 0; k < sides; ++k) {
                GeometryRef& ref = m.spec.side(k);
                const Definition& d = definitions_[nb[k].definition];
                if (!ref.element.name.empty() && d.elementMap)
                    ref.element.name = d.elementMap->record(ref.element.kind, nb[k].index).name;
                else if (ref.element.index)
                    ref.element.index = nb[k].index;
            }
            report.remapped.push_back(m.id);
        } else if (m.broken()) {
            report.broken.emplace_back(m.id, m.brokenReason);
        } else {
            report.kept.push_back(m.id);
        }
    }
}

Result<ReplaceReport> AssemblyDocument::replaceOccurrenceDefinition(OccurrenceId id, DefinitionId definition) {
    if (auto e = checkEditable(id); !e) return e.error();
    Occurrence* o = findOccurrenceMutable(id);
    if (o->pattern) return Error{ErrorCode::InvalidInput, occName(id) + " is a pattern instance; replace the seed"};
    if (!hasDefinition(definition) || definition == root())
        return Error{ErrorCode::InvalidInput, "invalid replacement definition " + std::to_string(definition)};
    const Definition& nd = definitions_[definition];
    if (nd.kind != definitions_[o->definition].kind)
        return Error{ErrorCode::InvalidInput, "replacement must be of the same kind (part or assembly)"};
    const DefinitionId parent = *parentOf(id);
    if (nd.kind == DefinitionKind::Assembly && containsDefinition(definition, parent))
        return Error{ErrorCode::InvalidInput, "replacement creates a cycle of subassemblies"};
    o->definition = definition;
    ReplaceReport report;
    for (ComponentPattern& p : patterns_) {
        if (p.seed == id) {
            for (OccurrenceId inst : p.instances) findOccurrenceMutable(inst)->definition = definition;
            report.patternsUpdated.push_back(p.id);
        } else if (p.reference == std::optional<OccurrenceId>(id)) {
            report.patternsUpdated.push_back(p.id);
        }
    }
    revalidateMates(report);
    // Состав гибкой подсборки мог измениться вместе с определением.
    for (Occurrence& top : definitions_[0].occurrences) syncFlexible(top);
    if (auto u = updatePatterns(); !u) return u.error();
    return report;
}

Result<ReplaceReport> AssemblyDocument::setOccurrenceConfiguration(OccurrenceId id, const std::string& configuration,
                                                                 const PartResolver& resolver) {
    if (auto e = checkEditable(id); !e) return e.error();
    const Occurrence* o = findOccurrence(id);
    if (o->pattern) return Error{ErrorCode::InvalidInput, occName(id) + " is a pattern instance; set the configuration of the seed"};
    const Definition& old = definitions_[o->definition];
    if (old.kind != DefinitionKind::Part) return Error{ErrorCode::InvalidInput, occName(id) + " is not a part"};
    if (old.source.empty()) {
        return Error{ErrorCode::InvalidInput, occName(id) + " has no part document source: configurations need one"};
    }
    const std::string path = splitConfigurationSource(old.source).first;
    const std::string source = configurationSource(path, configuration);
    if (source == old.source) return ReplaceReport{};
    std::optional<DefinitionId> target;
    for (const Definition& d : definitions_) {
        if (d.kind == DefinitionKind::Part && d.source == source && !d.external) target = d.id;
    }
    if (!target) {
        if (!resolver) return Error{ErrorCode::InvalidInput, "part resolver is empty"};
        auto data = resolver(source);
        if (!data) return Error{data.error().code, "cannot load part '" + source + "': " + data.error().message};
        // Свойства детали как сохранена (определение с источником без исполнения), иначе прежние.
        PartProperties props = old.properties;
        for (const Definition& d : definitions_) {
            if (d.kind == DefinitionKind::Part && d.source == path && !d.external) props = d.properties;
        }
        if (const auto& from = data.value().properties) {
            if (!from->designation.empty()) props.designation = from->designation;
            if (!from->name.empty()) props.name = from->name;
            if (!from->material.empty()) props.material = from->material;
            if (from->density) props.density = from->density;
            if (!from->note.empty()) props.note = from->note;
        }
        std::string name = splitConfigurationSource(old.name).first;
        if (!configuration.empty()) name += "#" + configuration;
        const std::optional<kernel::AssemblyColor> color = old.color;
        auto added = addPart(std::move(name), std::move(data).value(), std::move(props));
        if (!added) return added.error();
        definitions_[added.value()].source = source;
        definitions_[added.value()].color = color;
        target = added.value();
    }
    return replaceOccurrenceDefinition(id, *target);
}

Result<ReplaceReport> AssemblyDocument::replacePartGeometry(DefinitionId id, PartData data) {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not a part"};
    if (data.skeleton && definitions_[id].skeletonSize)
        if (auto st = applySkeletonSize(data, *definitions_[id].skeletonSize); !st) return st.error();
    if (auto c = checkPartData(data); !c) return c.error();
    auto topo = buildTopology(data.shape);
    if (!topo) return topo.error();
    Definition& d = definitions_[id];
    d.shape = data.shape;
    d.elementMap = std::move(data.elementMap);
    d.partPatterns = std::move(data.patterns);
    d.mateReferences = std::move(data.mateReferences);
    d.stock = std::move(data.stock);
    d.standard = std::move(data.standard);
    if (data.document) d.partDocument = std::move(data.document);
    d.skeleton = data.skeleton;
    if (!d.skeleton) d.skeletonSize.reset();
    if (data.sourceHash != 0) d.sourceHash = data.sourceHash;
    updateLinkSummary(d);
    d.topology = topo.value();
    d.faceColors.clear();
    // A lightweight part: the parsed B-rep and the cache describe the replaced geometry; hydrate() must not bring it back.
    d.deferred.reset();
    d.cache.reset();
    d.loadError.clear();
    ++d.revision;
    ReplaceReport report;
    for (const ComponentPattern& p : patterns_)
        if (p.holeBound && p.holeBound->definition == id) report.patternsUpdated.push_back(p.id);
    revalidateMates(report);
    if (auto u = updatePatterns(); !u) return u.error();
    return report;
}

Result<ReplaceReport> AssemblyDocument::reloadPart(DefinitionId id, const PartResolver& resolver) {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not a part"};
    if (definitions_[id].source.empty())
        return Error{ErrorCode::InvalidInput, "part '" + definitions_[id].name + "' has no source document"};
    if (!resolver) return Error{ErrorCode::InvalidInput, "part resolver is empty"};
    auto data = resolver(definitions_[id].source);
    if (!data) return data.error();
    if (auto c = checkPartData(data.value()); !c) return c.error();
    // The geometry of the file is the one the definition already has: only the hash of the text is renewed
    // (a changed history of the part document, a comment or the order of keys is not a change of the part).
    Definition& d = definitions_[id];
    std::string saved;
    if (d.deferred) saved = d.deferred->fingerprintJson();
    else if (d.topology && !d.shape.IsNull()) saved = detail::geometryFingerprint(d.shape, *d.topology);
    if (!saved.empty() && !d.skeleton && !data.value().skeleton) {
        auto topo = buildTopology(data.value().shape);
        if (!topo) return topo.error();
        const std::string now = detail::geometryFingerprint(data.value().shape, *topo.value());
        if (detail::geometryFingerprintDifference(saved, now).empty()) {
            if (data.value().sourceHash != 0) d.sourceHash = data.value().sourceHash;
            if (data.value().document) d.partDocument = data.value().document;
            return ReplaceReport{};
        }
    }
    return replacePartGeometry(id, std::move(data).value());
}

// ---------------------------------------------------------------- развёртка

void AssemblyDocument::collectPlaced(DefinitionId def, const Transform& world, OccurrencePath& path,
                                     const std::string& prefix, const std::map<OccurrenceId, Transform>* overrides,
                                     const std::map<OccurrencePath, Transform>* nested, const Transform& carry,
                                     const Occurrence* flexible, const Transform& flexibleWorld, std::size_t flexibleDepth,
                                     PlacedGeometry geometry, std::vector<PlacedOccurrence>& out,
                                     const OccurrencePath* under) const {
    for (const Occurrence& o : definitions_[def].occurrences) {
        // Only the branch to `under` and what is below it; `under` and its ancestors count when suppressed.
        bool reveal = false;
        if (under) {
            const std::size_t depth = path.size() + 1;
            const std::size_t n = std::min(depth, under->size());
            if (!std::equal(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(std::min(path.size(), n)), under->begin())) continue;
            if (depth <= under->size() && (*under)[depth - 1] != o.id) continue;
            reveal = depth <= under->size();
        }
        if (o.suppressed && !reveal) continue;
        Transform w = world * o.placement;
        if (path.empty() && overrides) {
            auto it = overrides->find(o.id);
            if (it != overrides->end()) w = it->second;
        }
        path.push_back(o.id);
        // Движение вложенного вхождения действует на весь его состав (разнесённый вид): внешнее
        // движение по префиксу пути выполняется раньше внутреннего.
        Transform c = carry;
        if (nested && path.size() > 1)
            if (auto it = nested->find(path); it != nested->end()) c = it->second * carry;
        const std::string name = prefix.empty() ? o.name : prefix + "/" + o.name;
        if (geometry == PlacedGeometry::Shapes && definitions_[o.definition].kind == DefinitionKind::Part)
            hydrate(o.definition);
        const Definition& d = definitions_[o.definition];
        const Occurrence* fl = flexible;
        Transform flw = flexibleWorld;
        std::size_t flDepth = flexibleDepth;
        // Гибкое вхождение верхнего уровня решается вместе с сопряжениями; гибкое вхождение внутри
        // встроенной подсборки (после правки подсборки на месте) только хранит положения своих
        // деталей, и они остаются в сборке-владельце и её исполнениях.
        if (o.flexible && d.kind == DefinitionKind::Assembly && (path.size() == 1 || !fl)) {
            fl = &o;
            flw = w;
            flDepth = path.size();
        }
        if (d.kind == DefinitionKind::Part) {
            if (d.shape.IsNull() && !d.deferred) {  // источник не загрузился (Definition::loadError)
                path.pop_back();
                continue;
            }
            // Деталь гибкой подсборки стоит в положении вхождения, а не определения.
            if (fl) w = flw * flexiblePlacementOf(*fl, OccurrencePath(path.begin() + static_cast<std::ptrdiff_t>(flDepth), path.end()));
            w = c * w;
            PlacedOccurrence p;
            p.path = path;
            p.definition = d.id;
            p.skeleton = d.skeleton;
            p.pathName = name;
            p.world = w;
            if (!d.shape.IsNull()) p.shape = d.shape.Moved(toLocation(w));
            if (!d.elementMap && d.cache) p.fastener = d.cache->properties.fastener;
            if (d.elementMap) {
                for (const modeling::ElementRecord& r : d.elementMap->records(ElementKind::Face))
                    if (r.name.rfind("Fastener:", 0) == 0) {
                        p.fastener = true;
                        break;
                    }
            }
            out.push_back(std::move(p));
        } else {
            collectPlaced(d.id, w, path, name, overrides, nested, c, fl, flw, flDepth, geometry, out, under);
        }
        path.pop_back();
    }
}

Result<std::vector<PlacedOccurrence>> AssemblyDocument::placedParts(
    const std::map<OccurrenceId, Transform>* overrides, const std::map<OccurrencePath, Transform>* nestedOffsets,
    bool includeSkeletons, PlacedGeometry geometry) const {
    std::vector<PlacedOccurrence> out;
    OccurrencePath path;
    try {
        collectPlaced(root(), Transform::identity(), path, {}, overrides, nestedOffsets, Transform::identity(), nullptr,
                      Transform::identity(), 0, geometry, out);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception while placing parts: ") + e.what()};
    }
    if (!includeSkeletons) std::erase_if(out, [](const PlacedOccurrence& p) { return p.skeleton; });
    if (geometry == PlacedGeometry::Shapes && !features_.empty())
        if (auto st = machine(out, nullptr, nullptr); !st) return st.error();
    return out;
}

Result<std::vector<PlacedOccurrence>> AssemblyDocument::placedPartsUnder(const OccurrencePath& under,
                                                                         PlacedGeometry geometry) const {
    if (!occurrenceWorld(under)) return Error{ErrorCode::InvalidInput, "no occurrence at the given path"};
    std::vector<PlacedOccurrence> out;
    OccurrencePath path;
    try {
        collectPlaced(root(), Transform::identity(), path, {}, nullptr, nullptr, Transform::identity(), nullptr,
                      Transform::identity(), 0, geometry, out, &under);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception while placing parts: ") + e.what()};
    }
    std::erase_if(out, [&](const PlacedOccurrence& p) {
        return p.skeleton || p.path.size() < under.size() || !std::equal(under.begin(), under.end(), p.path.begin());
    });
    if (geometry == PlacedGeometry::Shapes && !features_.empty())
        if (auto st = machine(out, nullptr, nullptr); !st) return st.error();
    return out;
}

std::optional<Transform> AssemblyDocument::occurrenceWorld(const OccurrencePath& path) const {
    if (path.empty()) return std::nullopt;
    Transform world = Transform::identity();
    DefinitionId container = root();
    const Occurrence* top = nullptr;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const Occurrence* o = nullptr;
        for (const Occurrence& x : definitions_[container].occurrences)
            if (x.id == path[i]) o = &x;
        if (!o) return std::nullopt;
        if (i == 0) top = o;
        world = world * o->placement;
        container = o->definition;
        if (i + 1 < path.size() && definitions_[container].kind != DefinitionKind::Assembly) return std::nullopt;
    }
    // A part of a flexible subassembly stands where the flexible occurrence puts it, not where its definition does.
    if (path.size() > 1 && top->flexible && definitions_[container].kind == DefinitionKind::Part)
        world = top->placement * flexiblePlacementOf(*top, OccurrencePath(path.begin() + 1, path.end()));
    return world;
}

Status AssemblyDocument::setShrinkwrap(DefinitionId id, std::optional<ShrinkwrapRecord> record) {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Part)
        return Status::failure(ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not a part");
    if (record) {
        if (record->source.empty()) return Status::failure(ErrorCode::InvalidInput, "the shrinkwrap source path is empty");
        if (!std::isfinite(record->minFeature) || record->minFeature < 0.0)
            return Status::failure(ErrorCode::InvalidInput, "the smallest feature size must be >= 0");
    }
    definitions_[id].shrinkwrap = std::move(record);
    return std::monostate{};
}

}  // namespace bendcore::assembly_v2
