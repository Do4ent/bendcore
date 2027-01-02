// Деталь в контексте сборки (B1a, docs/assembly/IN_CONTEXT.md): создание детали на грани компонента, внешние
// ссылки документа детали на геометрию других компонентов, их состояние (устаревшие, замороженные, разорванные),
// перестроение по требованию.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <nlohmann/json.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Pln.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using nlohmann::json;

namespace {

gp_Trsf toTrsf(const Transform& t) {
    gp_Trsf trsf;
    const Quat q = t.rotation.normalized();
    trsf.SetTransformation(gp_Quaternion(q.x(), q.y(), q.z(), q.w()), gp_Vec(t.position.x(), t.position.y(), t.position.z()));
    return trsf;
}

std::string hex64(std::uint64_t v) {
    char buf[20];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

struct Fnv {
    std::uint64_t h = 1469598103934665603ULL;
    void bytes(const void* data, std::size_t n) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < n; ++i) {
            h ^= p[i];
            h *= 1099511628211ULL;
        }
    }
    void add(std::int64_t v) { bytes(&v, sizeof v); }
    // Numbers are quantised to 1e-7, so that rounding noise of a solved position does not make a link stale.
    void addReal(double v) { add(static_cast<std::int64_t>(std::llround(v * 1.0e7))); }
};

const char* kindText(modeling::ExternalGeometryKind kind) { return modeling::toString(kind); }

std::vector<std::uint32_t> pathOf(const json& j, const char* key) {
    std::vector<std::uint32_t> out;
    if (j.contains(key) && j.at(key).is_array())
        for (const json& v : j.at(key))
            if (v.is_number_unsigned()) out.push_back(v.get<std::uint32_t>());
    return out;
}

}  // namespace

std::vector<ExternalLinkSummary> externalLinkSummaries(std::string_view text) {
    std::vector<ExternalLinkSummary> out;
    if (text.find("externalReferences") == std::string_view::npos) return out;
    json doc = json::parse(text, nullptr, false);
    if (!doc.is_object() || !doc.contains("externalReferences") || !doc.at("externalReferences").is_array()) return out;
    for (const json& j : doc.at("externalReferences")) {
        if (!j.is_object() || !j.contains("id")) continue;
        ExternalLinkSummary s;
        s.reference = j.at("id").get<std::string>();
        s.name = j.value("name", std::string());
        s.kind = j.value("kind", std::string("face"));
        s.sourcePath = pathOf(j, "sourcePath");
        s.hostPath = pathOf(j, "hostPath");
        s.sourceName = j.value("sourceName", std::string());
        if (j.contains("elements") && j.at("elements").is_array())
            for (const json& e : j.at("elements"))
                if (e.is_object() && e.contains("name") && e.at("name").is_string()) s.elementNames.push_back(e.at("name").get<std::string>());
        s.stamp = j.value("stamp", std::string());
        s.frozen = j.value("frozen", false);
        s.locked = j.value("locked", false);
        s.broken = j.value("broken", false);
        s.lost = j.value("lost", false);
        s.lostReason = j.value("lostReason", std::string());
        s.publication = j.value("publication", std::string());
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<PublicationSummary> publicationSummaries(std::string_view text) {
    std::vector<PublicationSummary> out;
    if (text.find("publications") == std::string_view::npos) return out;
    const json doc = json::parse(text, nullptr, false);
    if (!doc.is_object() || !doc.contains("publications") || !doc.at("publications").is_array()) return out;
    for (const json& j : doc.at("publications")) {
        if (!j.is_object() || !j.contains("id") || !j.contains("name")) continue;
        out.push_back({j.at("id").get<std::string>(), j.at("name").get<std::string>(), j.value("kind", std::string("face"))});
    }
    return out;
}

void AssemblyDocument::updateLinkSummary(Definition& d) {
    d.publications = d.partDocument ? publicationSummaries(*d.partDocument) : std::vector<PublicationSummary>{};
    d.externalLinks = d.partDocument ? externalLinkSummaries(*d.partDocument) : std::vector<ExternalLinkSummary>{};
    d.adaptive = d.partDocument ? adaptiveSummaries(*d.partDocument) : std::vector<AdaptiveSummary>{};
}

// ---------------------------------------------------------------- stamps and geometry

Result<std::string> AssemblyDocument::contextStamp(const Transform& hostWorld, const OccurrencePath& source) const {
    auto def = terminalDefinition(source);
    if (!def) return def.error();
    const Definition& d = geom(def.value());
    if (d.kind != DefinitionKind::Part) return Error{ErrorCode::InvalidInput, "the source '" + d.name + "' is not a part"};
    auto world = worldPlacement(source);
    if (!world) return world.error();
    const Transform rel = hostWorld.inverse() * world.value();
    Fnv f;
    f.add(def.value());
    f.add(d.revision);
    for (double v : {rel.position.x(), rel.position.y(), rel.position.z(), rel.rotation.w(), rel.rotation.x(), rel.rotation.y(),
                     rel.rotation.z()})
        f.addReal(v);
    return hex64(f.h);
}

Result<AssemblyDocument::ContextGeometry> AssemblyDocument::contextGeometry(
    const Transform& hostWorld, const OccurrencePath& source, modeling::ExternalGeometryKind kind,
    const std::vector<modeling::TopoReference>& stored, const std::vector<ElementRef>& fresh) const {
    auto def = terminalDefinition(source);
    if (!def) return def.error();
    const Definition& d = geom(def.value());
    if (d.kind != DefinitionKind::Part) return Error{ErrorCode::InvalidInput, "the source '" + d.name + "' is not a part"};
    if (!d.topology) return Error{ErrorCode::InvalidInput, "the source '" + d.name + "' has no geometry: " + d.loadError};
    if (!d.elementMap)
        return Error{ErrorCode::InvalidInput, "the source '" + d.name + "' has no element names: an external reference needs a part document"};
    const modeling::ElementKind ek = kind == modeling::ExternalGeometryKind::Face ? modeling::ElementKind::Face : modeling::ElementKind::Edge;

    std::vector<std::uint32_t> indices;
    if (!fresh.empty()) {
        for (const ElementRef& e : fresh) {
            if (e.kind != ek)
                return Error{ErrorCode::InvalidInput, std::string("a ") + kindText(kind) + " reference takes " +
                                                          (ek == modeling::ElementKind::Face ? "a face" : "edges")};
            GeometryRef ref;
            ref.path = source;
            ref.element = e;
            auto idx = resolveIndex(ref);
            if (!idx) return idx.error();
            indices.push_back(idx.value());
        }
    } else {
        for (const modeling::TopoReference& tr : stored) {
            modeling::Resolution r = modeling::resolveReference(tr, *d.elementMap);
            if (r.method == modeling::ResolveMethod::Broken || r.indices.empty())
                return Error{ErrorCode::InvalidInput, "the element '" + tr.name + "' of '" + d.name + "' is gone: " + r.detail};
            if (r.indices.size() != 1)
                return Error{ErrorCode::InvalidInput, "the element '" + tr.name + "' of '" + d.name + "' now matches " +
                                                          std::to_string(r.indices.size()) + " elements"};
            indices.push_back(static_cast<std::uint32_t>(r.indices[0]));
        }
    }
    if (indices.empty()) return Error{ErrorCode::InvalidInput, "the external reference names no element"};
    if (kind == modeling::ExternalGeometryKind::Face && indices.size() != 1)
        return Error{ErrorCode::InvalidInput, "a face reference takes exactly one face"};

    auto world = worldPlacement(source);
    if (!world) return world.error();
    const gp_Trsf trsf = toTrsf(hostWorld.inverse() * world.value());

    ContextGeometry out;
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    for (std::uint32_t idx : indices) {
        const TopoDS_Shape element = elementAt(*d.topology, ek, idx);
        if (element.IsNull()) return Error{ErrorCode::InvalidInput, "the element index is out of range in '" + d.name + "'"};
        BRepBuilderAPI_Transform moved(element, trsf, true);
        if (!moved.IsDone()) return Error{ErrorCode::OperationFailed, "the element of '" + d.name + "' cannot be moved to the part"};
        builder.Add(compound, moved.Shape());
        const modeling::ElementRecord& rec = d.elementMap->record(ek, idx);
        out.elements.push_back({rec.name, ek, rec.signature});
    }
    out.shape = compound;
    auto stamp = contextStamp(hostWorld, source);
    if (!stamp) return stamp.error();
    out.stamp = stamp.value();
    return out;
}

Status AssemblyDocument::checkReferenceCycle(const OccurrencePath& host, const OccurrencePath& source) const {
    auto hostDef = terminalDefinition(host);
    auto sourceDef = terminalDefinition(source);
    if (!hostDef) return hostDef.error();
    if (!sourceDef) return sourceDef.error();
    std::vector<DependencyEdge> edges = dependencyEdges();
    DependencyEdge added;
    added.provider = sourceDef.value();
    added.dependent = hostDef.value();
    added.reference = "(new reference)";
    auto nameOf = [&](const OccurrencePath& path) {
        const Occurrence* o = path.empty() ? nullptr : findOccurrence(path.back());
        return o ? o->name : std::string("?");
    };
    added.description = "component '" + nameOf(host) + "' (part '" + definitions_[hostDef.value()].name +
                        "') would take a new external reference from component '" + nameOf(source) + "' (part '" +
                        definitions_[sourceDef.value()].name + "')";
    edges.push_back(std::move(added));
    addJointAdaptiveEdges(edges);  // the new link may lead from one jointly solved adaptive part to another
    if (const std::string cycle = cycleMessageThrough(hostDef.value(), edges); !cycle.empty())
        return Status::failure(ErrorCode::InvalidInput, "dependency cycle: " + cycle);
    return std::monostate{};
}

Result<modeling::ExternalReferenceSpec> AssemblyDocument::externalReferenceSpec(const OccurrencePath& host, const OccurrencePath& source,
                                                                                modeling::ExternalGeometryKind kind,
                                                                                const std::vector<ElementRef>& elements) const {
    auto hostWorld = worldPlacement(host);
    if (!hostWorld) return hostWorld.error();
    if (auto st = checkReferenceCycle(host, source); !st) return st.error();
    // A part that publishes geometry takes references to its publications only (docs/assembly/SKELETON.md).
    std::string publication;
    {
        auto allowed = publicationOfElements(source, elements);
        if (!allowed) return allowed.error();
        publication = allowed.value();
        if (strictPublications_ && publication.empty()) return strictRefusal(source);
    }
    auto g = publication.empty() ? contextGeometry(hostWorld.value(), source, kind, {}, elements)
                                 : publicationGeometry(hostWorld.value(), source, publication, kind);
    if (!g) return g.error();
    modeling::ExternalReferenceSpec spec;
    spec.kind = kind;
    spec.publication = publication;
    spec.sourcePath = source;
    spec.hostPath = host;
    const Occurrence* occ = findOccurrence(source.back());
    spec.sourceName = occ ? occ->name : std::string();
    spec.elements = std::move(g.value().elements);
    spec.shape = std::move(g.value().shape);
    spec.stamp = std::move(g.value().stamp);
    std::string what = kind == modeling::ExternalGeometryKind::Face ? "Face" : "Edge";
    for (const ElementRef& e : elements) what += e.index ? " " + std::to_string(*e.index) : " " + e.name;
    spec.name = spec.sourceName + ":" + what;
    return spec;
}

// ---------------------------------------------------------------- links of a part document

Result<modeling::PartDocument> AssemblyDocument::partDocumentOf(DefinitionId id) const {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not a part"};
    const Definition& d = definitions_[id];
    if (!d.partDocument)
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no part document: it cannot be edited in context"};
    auto part = modeling::PartDocument::fromJson(*d.partDocument, modeling::partRegistry());
    if (part && d.skeleton && d.skeletonSize) part.value().setReferenceHalfSize(*d.skeletonSize / 2.0);
    return part;
}

Result<ExternalRefreshReport> AssemblyDocument::refreshExternalReferences(modeling::PartDocument& part, bool apply) const {
    ExternalRefreshReport report;
    for (const modeling::ExternalReferenceInfo& info : part.externalReferences()) {
        const modeling::SavedExternalReference& r = info.saved;
        ExternalRefreshEntry entry;
        entry.reference = r.id;
        entry.before = info.state;
        entry.after = info.state;
        if (r.broken || r.sourcePath.empty()) {
            entry.message = "the link is broken";
            report.entries.push_back(std::move(entry));
            continue;
        }
        auto hostWorld = worldPlacement(r.hostPath);
        std::string why;
        std::optional<ContextGeometry> geometry;
        std::string stamp;
        if (!hostWorld) {
            why = "the host component is gone: " + hostWorld.error().message;
        } else if (auto s = contextStamp(hostWorld.value(), r.sourcePath); !s) {
            why = "the source component is gone: " + s.error().message;
        } else {
            stamp = s.value();
            if (apply && !r.frozen && !r.locked) {
                auto g = r.publication.empty() ? contextGeometry(hostWorld.value(), r.sourcePath, r.kind, r.elements, {})
                                               : publicationGeometry(hostWorld.value(), r.sourcePath, r.publication, r.kind);
                if (!g) why = g.error().message;
                else geometry = std::move(g).value();
            }
        }
        if (r.frozen || r.locked) entry.message = r.locked ? "the link is locked" : "the link is frozen";
        if (!why.empty()) {
            if (auto st = part.setExternalReferenceLive(r.id, r.stamp, why); !st) return st.error();
            entry.message = why;
        } else {
            if (auto st = part.setExternalReferenceLive(r.id, stamp); !st) return st.error();
            if (geometry) {
                auto applied = part.updateExternalReference(r.id, geometry->shape, geometry->stamp, geometry->elements);
                if (!applied) return applied.error();
                if (!applied.value()) entry.message = "the link is frozen";
            }
        }
        for (const modeling::ExternalReferenceInfo& now : part.externalReferences()) {
            if (now.saved.id != r.id) continue;
            entry.after = now.state;
            entry.applied = now.saved.brep != r.brep || now.saved.stamp != r.stamp;
            if (now.saved.brep != r.brep) report.changed = true;
        }
        report.entries.push_back(std::move(entry));
    }
    return report;
}

ExternalLinkStatus AssemblyDocument::externalLinkStatus(DefinitionId definition, const ExternalLinkSummary& link) const {
    ExternalLinkStatus s;
    s.definition = definition;
    s.definitionName = definitions_[definition].name;
    s.link = link;
    if (link.broken) {
        s.state = modeling::ExternalLinkState::Broken;
        s.message = "the link is broken: the last geometry is kept";
        return s;
    }
    if (link.frozen || link.locked) {
        s.state = modeling::ExternalLinkState::Frozen;
        if (link.locked) s.message = "the link is locked: the last geometry is kept until it is unlocked";
        return s;
    }
    if (link.lost) {
        s.state = modeling::ExternalLinkState::Lost;
        s.message = link.lostReason;
        return s;
    }
    auto hostWorld = worldPlacement(link.hostPath);
    if (!hostWorld) {
        s.state = modeling::ExternalLinkState::Lost;
        s.message = "the host component is gone: " + hostWorld.error().message;
        return s;
    }
    auto stamp = contextStamp(hostWorld.value(), link.sourcePath);
    if (!stamp) {
        s.state = modeling::ExternalLinkState::Lost;
        s.message = "the source component is gone: " + stamp.error().message;
        return s;
    }
    s.state = stamp.value() != link.stamp ? modeling::ExternalLinkState::Stale : modeling::ExternalLinkState::Current;
    if (s.state == modeling::ExternalLinkState::Stale) s.message = "the source changed: rebuild the part";
    return s;
}

std::vector<ExternalLinkStatus> AssemblyDocument::externalLinks() const {
    std::vector<ExternalLinkStatus> out;
    for (const Definition& d : definitions_)
        for (const ExternalLinkSummary& link : d.externalLinks) out.push_back(externalLinkStatus(d.id, link));
    return out;
}

// ---------------------------------------------------------------- commit and rebuild

Result<ReplaceReport> AssemblyDocument::commitPartInContext(DefinitionId id, modeling::PartDocument& part) {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Part)
        return Error{ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not a part"};
    const Definition& d = definitions_[id];
    if (!d.source.empty() && !splitConfigurationSource(d.source).second.empty())
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' is a configuration of a part document: edit the part itself"};
    // The links of the new document must not close a dependency cycle (docs/assembly/IN_CONTEXT.md, section 10).
    {
        auto text = part.toJson();
        if (!text) return text.error();
        const std::vector<ExternalLinkSummary> links = externalLinkSummaries(text.value());
        if (const std::string cycle = cycleMessageThrough(id, dependencyEdges(id, &links)); !cycle.empty())
            return Error{ErrorCode::InvalidInput, "dependency cycle: " + cycle};
    }
    const modeling::RebuildReport rebuilt = part.rebuild();
    if (!rebuilt.failed.empty()) {
        std::string why;
        for (const std::string& f : rebuilt.failed) {
            auto info = part.feature(f);
            why += (why.empty() ? "" : "; ") + std::string("feature '") + f + "'";
            if (info && !info.value().messages.empty()) why += ": " + info.value().messages.front();
        }
        return Error{ErrorCode::InvalidInput, "part '" + d.name + "' does not build: " + why};
    }
    auto data = partDataFromDocument(static_cast<const modeling::PartDocument&>(part));
    if (!data) return data.error();
    auto text = part.toJson();
    if (!text) return text.error();
    data.value().document = std::make_shared<const std::string>(text.value());
    const std::string source = d.source;
    auto report = replacePartGeometry(id, std::move(data).value());
    if (!report) return report;
    if (!source.empty()) pendingSources_[splitConfigurationSource(source).first] = definitions_[id].partDocument;
    return report;
}

Result<ContextRebuildReport> AssemblyDocument::rebuildInContext(const std::vector<DefinitionId>& only) {
    ContextRebuildReport out;
    // The dependency graph orders the work (providers first) and refuses a cycle with its chain. The limit of passes
    // stays as insurance against a dependency that the graph does not see.
    const DependencyGraph graph = dependencyGraph();
    if (!graph.acyclic()) return Error{ErrorCode::OperationFailed, "dependency cycle: " + graph.cycleDetail};
    const std::size_t limit = definitions_.size() + 2;
    for (std::size_t pass = 1; pass <= limit; ++pass) {
        out.passes = pass;
        bool any = false;
        for (DefinitionId id : graph.order) {
            if (!hasDefinition(id)) continue;
            const Definition& d = definitions_[id];
            if (d.kind != DefinitionKind::Part || d.externalLinks.empty()) continue;
            if (!only.empty() && std::find(only.begin(), only.end(), d.id) == only.end()) continue;
            bool stale = false;
            for (const ExternalLinkSummary& link : d.externalLinks) {
                if (link.broken || link.frozen || link.locked) continue;
                const ExternalLinkStatus st = externalLinkStatus(d.id, link);
                stale = stale || st.state == modeling::ExternalLinkState::Stale;
            }
            if (!stale) continue;
            auto part = partDocumentOf(d.id);
            if (!part) return part.error();
            auto refreshed = refreshExternalReferences(part.value(), true);
            if (!refreshed) return refreshed.error();
            for (ExternalRefreshEntry& e : refreshed.value().entries) {
                e.definition = d.id;
                out.entries.push_back(std::move(e));
            }
            auto committed = commitPartInContext(d.id, part.value());
            if (!committed) return committed.error();
            out.rebuilt.push_back(d.id);
            any = true;
        }
        // Adaptive parts: the values follow the mates; a part whose value changed is a new source for the links to it.
        const bool hasAdaptive = std::any_of(definitions_.begin(), definitions_.end(), [&](const Definition& d) {
            return !d.adaptive.empty() && (only.empty() || std::find(only.begin(), only.end(), d.id) != only.end());
        });
        if (hasAdaptive) {
            auto adaptive = solveAdaptive();
            if (!adaptive) return adaptive.error();
            for (const AdaptiveParameterResult& r : adaptive.value().parameters) {
                if (!r.changed) continue;
                auto known = std::find_if(out.adaptive.begin(), out.adaptive.end(), [&](const AdaptiveParameterResult& k) {
                    return k.definition == r.definition && k.variable == r.variable;
                });
                if (known == out.adaptive.end()) out.adaptive.push_back(r);
                else {
                    known->value = r.value;
                    known->changed = true;
                }
                if (std::find(out.rebuilt.begin(), out.rebuilt.end(), r.definition) == out.rebuilt.end()) out.rebuilt.push_back(r.definition);
                any = true;
            }
        }
        if (!any) return out;
    }
    return Error{ErrorCode::OperationFailed, "the external references and adaptive parameters do not settle after " + std::to_string(limit) +
                                                 " passes: the parts depend on each other in a cycle"};
}

// ---------------------------------------------------------------- a new part on a face

Result<NewPartInContextResult> AssemblyDocument::createPartInContext(const NewPartInContext& spec) {
    if (!(spec.width > 0.0) || !(spec.height > 0.0 || spec.profile == NewPartInContext::Profile::Circle) || !(spec.distance > 0.0 || spec.upTo))
        return Error{ErrorCode::InvalidInput, "the sizes of a new part must be > 0"};
    if (!std::isfinite(spec.width) || !std::isfinite(spec.height) || !std::isfinite(spec.distance))
        return Error{ErrorCode::InvalidInput, "the sizes of a new part must be finite"};
    auto def = terminalDefinition(spec.face.path);
    if (!def) return def.error();
    const Definition& src = geom(def.value());
    if (src.kind != DefinitionKind::Part || !src.topology)
        return Error{ErrorCode::InvalidInput, "the face is not on a part with geometry"};
    if (spec.face.element.kind != modeling::ElementKind::Face)
        return Error{ErrorCode::InvalidInput, "a new part is drawn on a face"};
    auto idx = resolveIndex(spec.face);
    if (!idx) return idx.error();
    const TopoDS_Shape faceShape = elementAt(*src.topology, modeling::ElementKind::Face, idx.value());
    const TopoDS_Face face = TopoDS::Face(faceShape);
    BRepAdaptor_Surface surface(face, false);
    if (surface.GetType() != GeomAbs_Plane)
        return Error{ErrorCode::InvalidInput, "a new part is drawn on a flat face: this face is not planar"};
    gp_Pln pln = surface.Plane();
    gp_Dir normal = pln.Axis().Direction();
    if (face.Orientation() == TopAbs_REVERSED) normal.Reverse();
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    const gp_Pnt centre = props.CentreOfMass();
    gp_Dir xdir = pln.XAxis().Direction();
    {
        // Make the X direction exactly perpendicular to the normal (a reversed face keeps its plane X axis).
        const gp_Vec n(normal);
        gp_Vec x(xdir);
        x -= n * x.Dot(n);
        xdir = gp_Dir(x);
    }
    auto faceWorld = worldPlacement(spec.face.path);
    if (!faceWorld) return faceWorld.error();
    const Transform& tw = faceWorld.value();
    const Vec3 origin = tw.applyToPoint(Vec3(centre.X(), centre.Y(), centre.Z()));
    const Vec3 zAxis = tw.applyToDirection(Vec3(normal.X(), normal.Y(), normal.Z())).normalized();
    const Vec3 xAxis = tw.applyToDirection(Vec3(xdir.X(), xdir.Y(), xdir.Z())).normalized();
    const Vec3 yAxis = zAxis.cross(xAxis).normalized();
    Mat3 rot;
    rot.col(0) = xAxis;
    rot.col(1) = yAxis;
    rot.col(2) = zAxis;
    Transform placement;
    placement.position = origin;
    placement.rotation = Quat(rot).normalized();

    AssemblyDocument backup = *this;
    auto undo = [&](Error e) -> Result<NewPartInContextResult> {
        *this = std::move(backup);
        return e;
    };

    const OccurrenceId occId = nextOccurrence_;
    const OccurrencePath host{occId};
    modeling::PartDocument doc(modeling::partRegistry());
    NewPartInContextResult result;
    result.occurrence = occId;

    auto addLink = [&](const GeometryRef& to, std::string& idOut) -> Status {
        auto publication = publicationOfElements(to.path, {to.element});
        if (!publication) return publication.error();
        if (strictPublications_ && publication.value().empty()) return strictRefusal(to.path);
        auto g = publication.value().empty()
                     ? contextGeometry(placement, to.path, modeling::ExternalGeometryKind::Face, {}, {to.element})
                     : publicationGeometry(placement, to.path, publication.value(), modeling::ExternalGeometryKind::Face);
        if (!g) return g.error();
        modeling::ExternalReferenceSpec rs;
        rs.publication = publication.value();
        rs.kind = modeling::ExternalGeometryKind::Face;
        rs.sourcePath = to.path;
        rs.hostPath = host;
        const Occurrence* occ = findOccurrence(to.path.back());
        rs.sourceName = occ ? occ->name : std::string();
        rs.elements = std::move(g.value().elements);
        rs.shape = std::move(g.value().shape);
        rs.stamp = std::move(g.value().stamp);
        rs.name = rs.sourceName + ":Face " + (to.element.index ? std::to_string(*to.element.index) : to.element.name);
        auto id = doc.addExternalReference(std::move(rs));
        if (!id) return id.error();
        idOut = id.value();
        return std::monostate{};
    };
    if (auto st = addLink(spec.face, result.reference); !st) return undo(st.error());
    if (spec.upTo)
        if (auto st = addLink(*spec.upTo, result.upToReference); !st) return undo(st.error());

    auto addFeature = [&](modeling::FeatureSpec fs) -> Status {
        auto r = doc.addFeature(std::move(fs));
        if (!r) return r.error();
        return std::monostate{};
    };
    {
        modeling::FeatureSpec plane;
        plane.type = "DatumPlane";
        plane.id = "FacePlane";
        plane.label = "Face of " + src.name;
        plane.options = {{"method", "external"}, {"external", result.reference}};
        if (auto st = addFeature(std::move(plane)); !st) return undo(st.error());
    }
    {
        auto num = [](double v) {
            char buf[40];
            std::snprintf(buf, sizeof buf, "%.17g", v);
            return std::string(buf);
        };
        modeling::SketchBuilder sb;
        if (spec.profile == NewPartInContext::Profile::Circle) {
            sb.fixedCircle("0", "0", num(spec.width / 2.0));
        } else {
            const std::string u = num(spec.width / 2.0), v = num(spec.height / 2.0);
            sb.fixedPolygon({{"-" + u, "-" + v}, {u, "-" + v}, {u, v}, {"-" + u, v}});
        }
        modeling::FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Sketch1";
        sk.options = {{"plane", "datum"}};
        sk.links = {{"plane", "FacePlane"}};
        sk.sketch = sb.build();
        if (auto st = addFeature(std::move(sk)); !st) return undo(st.error());
        result.sketch = "Sketch1";
        modeling::FeatureSpec ex;
        ex.type = "Extrude";
        ex.id = "Extrude1";
        ex.links = {{"sketch", "Sketch1"}};
        ex.options = {{"reversed", spec.outward ? "false" : "true"}};
        if (spec.upTo) {
            ex.options["extent"] = "upToFace";
            ex.options["limitExternal"] = result.upToReference;
        } else {
            ex.parameters = {{"distance", num(spec.distance)}};
        }
        if (auto st = addFeature(std::move(ex)); !st) return undo(st.error());
        result.extrude = "Extrude1";
    }
    const modeling::RebuildReport rebuilt = doc.rebuild();
    if (!rebuilt.failed.empty()) {
        std::string why;
        for (const std::string& f : rebuilt.failed) {
            auto info = doc.feature(f);
            why += (why.empty() ? "" : "; ") + std::string("feature '") + f + "'";
            if (info && !info.value().messages.empty()) why += ": " + info.value().messages.front();
        }
        return undo(Error{ErrorCode::InvalidInput, "the new part does not build: " + why});
    }
    auto data = partDataFromDocument(static_cast<const modeling::PartDocument&>(doc));
    if (!data) return undo(data.error());
    auto text = doc.toJson();
    if (!text) return undo(text.error());
    data.value().document = std::make_shared<const std::string>(text.value());
    PartProperties properties;
    auto added = addPart(spec.name, std::move(data).value(), std::move(properties));
    if (!added) return undo(added.error());
    result.definition = added.value();
    updateLinkSummary(definitions_[result.definition]);
    auto occ = addOccurrence(result.definition, placement, spec.name);
    if (!occ) return undo(occ.error());
    if (occ.value() != occId) return undo(Error{ErrorCode::OperationFailed, "unexpected occurrence id"});
    if (spec.fixed)
        if (auto st = setFixed(occId, true); !st) return undo(st.error());
    return result;
}

}  // namespace bendcore::assembly_v2
