// Skeleton, published geometry and copy of geometry (B2, docs/assembly/SKELETON.md).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <BRepBuilderAPI_Transform.hxx>
#include <BRep_Builder.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

gp_Trsf trsfOf(const Transform& t) {
    gp_Trsf trsf;
    const Quat q = t.rotation.normalized();
    trsf.SetTransformation(gp_Quaternion(q.x(), q.y(), q.z(), q.w()), gp_Vec(t.position.x(), t.position.y(), t.position.z()));
    return trsf;
}

bool publishes(const Definition& d, const std::string& publication) {
    return std::any_of(d.publications.begin(), d.publications.end(),
                       [&](const PublicationSummary& p) { return p.id == publication; });
}

// Plain decimal notation: the formula parser does not read exponents.
std::string numberText(double v) {
    char buf[400];
    std::snprintf(buf, sizeof buf, "%.13f", std::abs(v) < 5e-14 ? 0.0 : v);
    std::string out = buf;
    out.erase(out.find_last_not_of('0') + 1);
    if (!out.empty() && out.back() == '.') out.pop_back();
    return out;
}

std::string rebuildFailures(const modeling::PartDocument& part, const modeling::RebuildReport& report) {
    std::string why;
    for (const std::string& f : report.failed) {
        auto info = part.feature(f);
        why += (why.empty() ? "" : "; ") + std::string("feature '") + f + "'";
        if (info && !info.value().messages.empty()) why += ": " + info.value().messages.front();
    }
    return why;
}

}  // namespace

// ---------------------------------------------------------------- skeleton

Result<SkeletonResult> AssemblyDocument::addSkeleton(const std::string& name, const modeling::PartDocument& document) {
    if (auto reference = document.referenceGeometry(); !reference)
        return Error{ErrorCode::InvalidInput, "a skeleton is made of sketches and datum planes, axes and points only"};
    auto data = partDataFromDocument(document);
    if (!data) return data.error();
    AssemblyDocument backup = *this;
    auto undo = [&](Error e) -> Result<SkeletonResult> {
        *this = std::move(backup);
        return e;
    };
    auto added = addPart(name, std::move(data).value());
    if (!added) return undo(added.error());
    auto occurrence = addOccurrence(added.value(), Transform::identity(), name);
    if (!occurrence) return undo(occurrence.error());
    if (auto st = setFixed(occurrence.value(), true); !st) return undo(st.error());
    return SkeletonResult{added.value(), occurrence.value()};
}

// ---------------------------------------------------------------- publications

Result<std::vector<SourcePublication>> AssemblyDocument::publicationsOf(const OccurrencePath& path) const {
    auto def = terminalDefinition(path);
    if (!def) return def.error();
    const Definition& d = definitions_[def.value()];
    std::vector<SourcePublication> out;
    if (d.publications.empty()) return out;
    auto part = partDocumentOf(d.id);
    if (!part) return part.error();
    for (const modeling::PublicationInfo& p : part.value().publications())
        out.push_back({p.saved.id, p.saved.name, modeling::toString(p.saved.kind), p.dangling, p.reason});
    return out;
}

Status AssemblyDocument::storePartDocument(DefinitionId id, const modeling::PartDocument& part) {
    auto text = part.toJson();
    if (!text) return text.error();
    Definition& d = definitions_[id];
    d.partDocument = std::make_shared<const std::string>(std::move(text).value());
    updateLinkSummary(d);
    if (!d.source.empty()) pendingSources_[splitConfigurationSource(d.source).first] = d.partDocument;
    return std::monostate{};
}

Result<std::string> AssemblyDocument::publishElement(DefinitionId id, const std::string& name, const ElementRef& element) {
    auto part = partDocumentOf(id);
    if (!part) return part.error();
    const Definition& d = definitions_[id];
    if (d.skeleton) return Error{ErrorCode::InvalidInput, "a skeleton publishes its planes, axes and sketches"};
    std::size_t index = 0;
    if (element.index) {
        index = *element.index;
    } else {
        const auto found = d.elementMap ? d.elementMap->find(element.kind, element.name) : std::nullopt;
        if (!found) return Error{ErrorCode::InvalidInput, "name '" + element.name + "' not found in '" + d.name + "'"};
        index = *found;
    }
    auto publication = part.value().publishElement(name, element.kind, index);
    if (!publication) return publication;
    if (auto st = storePartDocument(id, part.value()); !st) return st.error();
    return publication;
}

Result<std::string> AssemblyDocument::publishFeature(DefinitionId id, const std::string& name, const std::string& featureId) {
    auto part = partDocumentOf(id);
    if (!part) return part.error();
    auto publication = part.value().publishFeature(name, featureId);
    if (!publication) return publication;
    if (auto st = storePartDocument(id, part.value()); !st) return st.error();
    return publication;
}

Status AssemblyDocument::renamePublication(DefinitionId id, const std::string& publication, const std::string& name) {
    auto part = partDocumentOf(id);
    if (!part) return part.error();
    if (auto st = part.value().renamePublication(publication, name); !st) return st;
    return storePartDocument(id, part.value());
}

Status AssemblyDocument::removePublication(DefinitionId id, const std::string& publication) {
    auto part = partDocumentOf(id);
    if (!part) return part.error();
    if (auto st = part.value().removePublication(publication); !st) return st;
    return storePartDocument(id, part.value());
}

Result<AssemblyDocument::ContextGeometry> AssemblyDocument::publicationGeometry(const Transform& hostWorld, const OccurrencePath& source,
                                                                                const std::string& publication,
                                                                                modeling::ExternalGeometryKind kind) const {
    auto def = terminalDefinition(source);
    if (!def) return def.error();
    const Definition& d = definitions_[def.value()];
    if (!publishes(d, publication))
        return Error{ErrorCode::InvalidInput, "the part '" + d.name + "' has no publication '" + publication + "'"};
    auto part = partDocumentOf(d.id);
    if (!part) return part.error();
    const auto info = part.value().publication(publication);
    if (!info) return Error{ErrorCode::InvalidInput, "the part '" + d.name + "' has no publication '" + publication + "'"};
    if (info->dangling)
        return Error{ErrorCode::InvalidInput, "the publication '" + info->saved.name + "' of '" + d.name + "' is broken: " + info->reason};
    using modeling::PublicationKind;
    const PublicationKind k = info->saved.kind;
    TopoDS_Shape shape;
    if (kind == modeling::ExternalGeometryKind::Face) {
        if (k == PublicationKind::Face || k == PublicationKind::Plane) shape = info->shape;
        else if (k == PublicationKind::Sketch) shape = info->plane;
    } else if (k == PublicationKind::Edge || k == PublicationKind::Axis || k == PublicationKind::Sketch) {
        shape = info->shape;
    }
    if (shape.IsNull())
        return Error{ErrorCode::InvalidInput, "the publication '" + info->saved.name + "' is a " + modeling::toString(k) +
                                                  ": it cannot be used as " + modeling::toString(kind)};
    auto world = worldPlacement(source);
    if (!world) return world.error();
    const gp_Trsf trsf = trsfOf(hostWorld.inverse() * world.value());
    ContextGeometry out;
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    auto add = [&](const TopoDS_Shape& s) -> Status {
        BRepBuilderAPI_Transform moved(s, trsf, true);
        if (!moved.IsDone()) return Status::failure(ErrorCode::OperationFailed, "the publication cannot be moved to the part");
        builder.Add(compound, moved.Shape());
        return std::monostate{};
    };
    if (shape.ShapeType() == TopAbs_COMPOUND) {
        for (TopoDS_Iterator it(shape); it.More(); it.Next())
            if (auto st = add(it.Value()); !st) return st.error();
    } else if (auto st = add(shape); !st) {
        return st.error();
    }
    out.shape = compound;
    if (k == PublicationKind::Face || k == PublicationKind::Edge) out.elements.push_back(info->element);
    auto stamp = contextStamp(hostWorld, source);
    if (!stamp) return stamp.error();
    out.stamp = stamp.value();
    return out;
}

Result<std::string> AssemblyDocument::publicationOfElements(const OccurrencePath& source, const std::vector<ElementRef>& elements) const {
    auto def = terminalDefinition(source);
    if (!def) return def.error();
    const Definition& d = definitions_[def.value()];
    if (d.publications.empty()) return std::string();
    auto part = partDocumentOf(d.id);
    if (!part) return part.error();
    if (!d.elementMap) return Error{ErrorCode::InvalidInput, "the source '" + d.name + "' has no element names"};
    std::vector<std::pair<modeling::ElementKind, std::string>> picked;
    for (const ElementRef& e : elements) {
        GeometryRef ref;
        ref.path = source;
        ref.element = e;
        auto index = resolveIndex(ref);
        if (!index) return index.error();
        picked.emplace_back(e.kind, d.elementMap->record(e.kind, index.value()).name);
    }
    std::string names;
    for (const modeling::PublicationInfo& p : part.value().publications()) {
        if (p.dangling) continue;
        names += (names.empty() ? "" : ", ") + p.saved.name;
        const std::string& feature = p.saved.feature;
        const bool covers = !picked.empty() && std::all_of(picked.begin(), picked.end(), [&](const auto& element) {
            const auto& [kind, name] = element;
            switch (p.saved.kind) {
                case modeling::PublicationKind::Face:
                case modeling::PublicationKind::Edge: return picked.size() == 1 && kind == p.element.kind && name == p.element.name;
                case modeling::PublicationKind::Plane: return name == feature + ":plane";
                case modeling::PublicationKind::Axis: return name == feature + ":axis";
                case modeling::PublicationKind::Sketch: return name.rfind(feature + ":E", 0) == 0;
            }
            return false;
        });
        if (covers) return p.saved.id;
    }
    return Error{ErrorCode::InvalidInput, "the part '" + d.name + "' publishes its geometry: only published elements can be referenced (published: " +
                                              (names.empty() ? std::string("none") : names) + ")"};
}

Result<modeling::ExternalReferenceSpec> AssemblyDocument::publicationReferenceSpec(const OccurrencePath& host, const OccurrencePath& source,
                                                                                   const std::string& publication,
                                                                                   modeling::ExternalGeometryKind kind) const {
    auto hostWorld = worldPlacement(host);
    if (!hostWorld) return hostWorld.error();
    if (auto st = checkReferenceCycle(host, source); !st) return st.error();
    auto g = publicationGeometry(hostWorld.value(), source, publication, kind);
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
    spec.name = spec.sourceName + ":" + publication;
    return spec;
}

// ---------------------------------------------------------------- copy of geometry

Result<CopyGeometryResult> AssemblyDocument::copyInto(modeling::PartDocument& part, const Transform& hostWorld,
                                                      const OccurrencePath& hostPath, const OccurrencePath& source,
                                                      const std::vector<std::string>& publications, bool linked) const {
    auto def = terminalDefinition(source);
    if (!def) return def.error();
    const Definition& d = definitions_[def.value()];
    if (publications.empty()) return Error{ErrorCode::InvalidInput, "choose at least one publication to copy"};
    const Occurrence* occ = findOccurrence(source.back());
    const std::string sourceName = occ ? occ->name : std::string();
    if (auto st = part.beginTransaction("copy geometry"); !st) return st.error();
    auto fail = [&](Error e) -> Result<CopyGeometryResult> {
        part.abortTransaction();
        part.rebuild();
        return e;
    };
    CopyGeometryResult result;
    for (const std::string& publication : publications) {
        const auto summary = std::find_if(d.publications.begin(), d.publications.end(),
                                          [&](const PublicationSummary& p) { return p.id == publication; });
        if (summary == d.publications.end())
            return fail(Error{ErrorCode::InvalidInput, "the part '" + d.name + "' has no publication '" + publication + "'"});
        CopiedGeometry item;
        item.publication = publication;
        auto addReference = [&](modeling::ExternalGeometryKind kind) -> Result<std::string> {
            auto g = publicationGeometry(hostWorld, source, publication, kind);
            if (!g) return g.error();
            modeling::ExternalReferenceSpec spec;
            spec.kind = kind;
            spec.publication = publication;
            spec.sourcePath = source;
            spec.hostPath = hostPath;
            spec.sourceName = sourceName;
            spec.elements = std::move(g.value().elements);
            spec.shape = std::move(g.value().shape);
            spec.stamp = std::move(g.value().stamp);
            spec.name = sourceName + ":" + summary->name;
            auto id = part.addExternalReference(std::move(spec));
            if (id) item.references.push_back(id.value());
            return id;
        };
        auto addFeature = [&](modeling::FeatureSpec spec) -> Result<std::string> {
            auto id = part.addFeature(std::move(spec));
            if (id) item.features.push_back(id.value());
            return id;
        };
        auto addPlane = [&](const std::string& reference) {
            modeling::FeatureSpec plane;
            plane.type = "DatumPlane";
            plane.label = summary->name;
            plane.options = {{"method", "external"}, {"external", reference}};
            return addFeature(std::move(plane));
        };
        const bool face = summary->kind == "face" || summary->kind == "plane";
        if (face) {
            auto ref = addReference(modeling::ExternalGeometryKind::Face);
            if (!ref) return fail(ref.error());
            if (auto id = addPlane(ref.value()); !id) return fail(id.error());
        } else if (summary->kind == "axis" || summary->kind == "edge") {
            auto ref = addReference(modeling::ExternalGeometryKind::Edges);
            if (!ref) return fail(ref.error());
            modeling::FeatureSpec axis;
            axis.type = "DatumAxis";
            axis.label = summary->name;
            axis.options = {{"method", "external"}, {"external", ref.value()}};
            if (auto id = addFeature(std::move(axis)); !id) return fail(id.error());
        } else {
            auto planeRef = addReference(modeling::ExternalGeometryKind::Face);
            if (!planeRef) return fail(planeRef.error());
            auto edgeRef = addReference(modeling::ExternalGeometryKind::Edges);
            if (!edgeRef) return fail(edgeRef.error());
            auto plane = addPlane(planeRef.value());
            if (!plane) return fail(plane.error());
            modeling::FeatureSpec sketch;
            sketch.type = "Sketch";
            sketch.label = summary->name;
            sketch.options = {{"plane", "datum"}};
            sketch.links = {{"plane", plane.value()}};
            sketch.sketch = modeling::SketchData{};
            auto id = addFeature(std::move(sketch));
            if (!id) return fail(id.error());
            part.rebuild();
            if (auto projected = part.projectExternalEdges(id.value(), edgeRef.value(), false); !projected) return fail(projected.error());
        }
        result.items.push_back(std::move(item));
    }
    const modeling::RebuildReport rebuilt = part.rebuild();
    for (const CopiedGeometry& item : result.items)
        for (const std::string& f : item.features)
            if (std::find(rebuilt.failed.begin(), rebuilt.failed.end(), f) != rebuilt.failed.end())
                return fail(Error{ErrorCode::InvalidInput, "the copied geometry does not build: " + rebuildFailures(part, rebuilt)});
    if (!linked)
        for (const CopiedGeometry& item : result.items)
            for (const std::string& ref : item.references)
                if (auto st = part.breakExternalReference(ref); !st) return fail(st.error());
    if (auto st = part.commitTransaction(); !st) return fail(st.error());
    return result;
}

Result<CopyGeometryResult> AssemblyDocument::copyGeometry(modeling::PartDocument& part, const OccurrencePath& host,
                                                          const OccurrencePath& source, const std::vector<std::string>& publications,
                                                          bool linked) const {
    auto hostWorld = worldPlacement(host);
    if (!hostWorld) return hostWorld.error();
    if (linked)
        if (auto st = checkReferenceCycle(host, source); !st) return st.error();
    return copyInto(part, hostWorld.value(), host, source, publications, linked);
}

Result<NewPartFromSkeletonResult> AssemblyDocument::createPartFromSkeleton(const NewPartFromSkeleton& spec) {
    if (spec.upToPublication.empty() && !(spec.distance > 0.0 && std::isfinite(spec.distance)))
        return Error{ErrorCode::InvalidInput, "the extrusion distance must be > 0"};
    auto skeletonWorld = worldPlacement(spec.skeleton);
    if (!skeletonWorld) return skeletonWorld.error();
    auto def = terminalDefinition(spec.skeleton);
    if (!def) return def.error();
    const Definition& source = definitions_[def.value()];
    const auto sketch = std::find_if(source.publications.begin(), source.publications.end(),
                                     [&](const PublicationSummary& p) { return p.id == spec.sketchPublication; });
    if (sketch == source.publications.end() || sketch->kind != "sketch")
        return Error{ErrorCode::InvalidInput, "choose a published sketch of the source part"};

    AssemblyDocument backup = *this;
    auto undo = [&](Error e) -> Result<NewPartFromSkeletonResult> {
        *this = std::move(backup);
        return e;
    };
    const OccurrenceId occurrenceId = nextOccurrence_;
    const OccurrencePath host{occurrenceId};
    modeling::PartDocument part(modeling::partRegistry());
    auto copied = copyInto(part, skeletonWorld.value(), host, spec.skeleton, {spec.sketchPublication}, spec.linked);
    if (!copied) return undo(copied.error());
    NewPartFromSkeletonResult result;
    result.sketch = copied.value().items.front().features.back();

    modeling::FeatureSpec extrude;
    extrude.type = "Extrude";
    extrude.links = {{"sketch", result.sketch}};
    if (spec.upToPublication.empty()) {
        extrude.parameters = {{"distance", numberText(spec.distance)}};
    } else {
        auto g = publicationGeometry(skeletonWorld.value(), spec.skeleton, spec.upToPublication, modeling::ExternalGeometryKind::Face);
        if (!g) return undo(g.error());
        modeling::ExternalReferenceSpec rs;
        rs.kind = modeling::ExternalGeometryKind::Face;
        rs.publication = spec.upToPublication;
        rs.sourcePath = spec.skeleton;
        rs.hostPath = host;
        const Occurrence* occ = findOccurrence(spec.skeleton.back());
        rs.sourceName = occ ? occ->name : std::string();
        rs.elements = std::move(g.value().elements);
        rs.shape = std::move(g.value().shape);
        rs.stamp = std::move(g.value().stamp);
        rs.name = rs.sourceName + ":" + spec.upToPublication;
        auto ref = part.addExternalReference(std::move(rs));
        if (!ref) return undo(ref.error());
        extrude.options = {{"extent", "upToSurface"}, {"limitExternal", ref.value()}};
        if (!spec.linked)
            if (auto st = part.breakExternalReference(ref.value()); !st) return undo(st.error());
    }
    auto extrudeId = part.addFeature(std::move(extrude));
    if (!extrudeId) return undo(extrudeId.error());
    result.extrude = extrudeId.value();
    const modeling::RebuildReport rebuilt = part.rebuild();
    if (!rebuilt.failed.empty())
        return undo(Error{ErrorCode::InvalidInput, "the new part does not build: " + rebuildFailures(part, rebuilt)});
    auto data = partDataFromDocument(static_cast<const modeling::PartDocument&>(part));
    if (!data) return undo(data.error());
    auto text = part.toJson();
    if (!text) return undo(text.error());
    data.value().document = std::make_shared<const std::string>(text.value());
    auto added = addPart(spec.name, std::move(data).value());
    if (!added) return undo(added.error());
    result.definition = added.value();
    auto occurrence = addOccurrence(result.definition, skeletonWorld.value(), spec.name);
    if (!occurrence) return undo(occurrence.error());
    if (occurrence.value() != occurrenceId) return undo(Error{ErrorCode::OperationFailed, "unexpected occurrence id"});
    if (auto st = setFixed(occurrenceId, true); !st) return undo(st.error());
    result.occurrence = occurrenceId;
    return result;
}

}  // namespace bendcore::assembly_v2
