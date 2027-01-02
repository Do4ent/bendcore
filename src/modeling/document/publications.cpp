// Published geometry and skeleton reference geometry of a part document (B2, docs/assembly/SKELETON.md).
// A publication is a stable handle of an element (face or edge, resolved through the topological names) or of
// a datum plane, datum axis or sketch node; consumers of an assembly refer to the handle, not to the element.

#include <bendcore/modeling/part_document.hpp>

#include "../sketch/sketch_internal.hpp"
#include "part_document_internal.hpp"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRep_Builder.hxx>
#include <GeomAPI.hxx>
#include <Geom_Curve.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::modeling {

namespace {

bool builtState(FeatureState s) { return s == FeatureState::Ok || s == FeatureState::Warning; }

TopoDS_Shape planeFace(const gp_Pln& plane, double halfSize) {
    // A direct frame, so that the face normal is the plane axis for left-handed planes as well.
    const gp_Ax3 frame(plane.Location(), plane.Axis().Direction(), plane.XAxis().Direction());
    return BRepBuilderAPI_MakeFace(gp_Pln(frame), -halfSize, halfSize, -halfSize, halfSize).Face();
}

TopoDS_Shape axisEdge(const gp_Ax1& axis, double halfSize) {
    return BRepBuilderAPI_MakeEdge(gp_Lin(axis), -halfSize, halfSize).Edge();
}

// The curves of a solved sketch in space: the profile curves, or all curves when the sketch holds construction
// geometry only (a skeleton layout is often drawn with construction lines).
Result<std::vector<std::pair<SketchEntityId, TopoDS_Edge>>> sketchEdges(const SketchResult& sketch) {
    std::vector<std::pair<SketchEntityId, TopoDS_Edge>> out;
    const bool anyProfile = std::any_of(sketch.curves.begin(), sketch.curves.end(), [](const SketchCurve& c) { return !c.construction; });
    const gp_Pln plane = sketch.placement.plane();
    for (const SketchCurve& c : sketch.curves) {
        if (anyProfile && c.construction) continue;
        auto segment = detail::toGeom2d(c.geometry, 1e-7);
        if (!segment) return Error{segment.error().code, "sketch curve " + std::to_string(c.id) + ": " + segment.error().message};
        const occ::handle<Geom_Curve> curve = GeomAPI::To3d(segment.value().basis, plane);
        BRepBuilderAPI_MakeEdge make(curve, segment.value().first, segment.value().last);
        if (!make.IsDone()) return Error{ErrorCode::OperationFailed, "sketch curve " + std::to_string(c.id) + " cannot be built"};
        out.emplace_back(c.id, make.Edge());
    }
    return out;
}

TopoDS_Shape compoundOf(const std::vector<TopoDS_Shape>& shapes) {
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    for (const TopoDS_Shape& s : shapes) builder.Add(compound, s);
    return compound;
}

std::optional<int> publicationNumber(const std::string& id) {
    if (id.size() <= 3 || id.compare(0, 3, "Pub") != 0) return std::nullopt;
    int n = 0;
    for (std::size_t i = 3; i < id.size(); ++i) {
        if (id[i] < '0' || id[i] > '9' || n > 100000) return std::nullopt;
        n = n * 10 + (id[i] - '0');
    }
    return n;
}

Status checkName(const std::vector<SavedPublication>& all, const std::string& name, const std::string& ownId) {
    if (name.empty() || name.size() > 128)
        return Status::failure(ErrorCode::InvalidInput, "the publication name must have 1 to 128 characters");
    for (const SavedPublication& p : all)
        if (p.id != ownId && p.name == name)
            return Status::failure(ErrorCode::InvalidInput, "there is already a publication named '" + name + "'");
    return std::monostate{};
}

Result<SavedPublication> fromElement(const NamedShape& shape, ElementKind kind, std::size_t index) {
    if (kind == ElementKind::Vertex) return Error{ErrorCode::InvalidInput, "a publication takes a face or an edge, not a vertex"};
    if (shape.isNull() || index >= shape.count(kind))
        return Error{ErrorCode::InvalidInput, std::string("there is no ") + toString(kind) + " " + std::to_string(index) + " to publish"};
    auto ref = makeReference(shape, shape.element(kind, index));
    if (!ref) return ref.error();
    SavedPublication p;
    p.kind = kind == ElementKind::Face ? PublicationKind::Face : PublicationKind::Edge;
    p.element = ref.value();
    return p;
}

Result<SavedPublication> fromFeature(const Result<FeatureInfo>& info, const std::string& featureId) {
    if (!info) return Error{ErrorCode::InvalidInput, "no feature '" + featureId + "'"};
    const FeatureInfo& f = info.value();
    if (!builtState(f.state)) return Error{ErrorCode::InvalidInput, "the feature '" + featureId + "' is not built: rebuild first"};
    SavedPublication p;
    p.feature = featureId;
    if (f.type == "DatumPlane" && f.datum && f.datum->plane) p.kind = PublicationKind::Plane;
    else if (f.type == "DatumAxis" && f.datum && f.datum->axis) p.kind = PublicationKind::Axis;
    else if (f.type == "Sketch" && f.sketchResult) p.kind = PublicationKind::Sketch;
    else return Error{ErrorCode::InvalidInput, "'" + featureId + "' is not a datum plane, datum axis or sketch"};
    return p;
}

}  // namespace

const char* toString(PublicationKind kind) noexcept {
    switch (kind) {
        case PublicationKind::Face: return "face";
        case PublicationKind::Edge: return "edge";
        case PublicationKind::Plane: return "plane";
        case PublicationKind::Axis: return "axis";
        case PublicationKind::Sketch: return "sketch";
    }
    return "face";
}

std::optional<PublicationKind> publicationKindFromString(std::string_view text) noexcept {
    for (PublicationKind k : {PublicationKind::Face, PublicationKind::Edge, PublicationKind::Plane, PublicationKind::Axis,
                              PublicationKind::Sketch})
        if (text == toString(k)) return k;
    return std::nullopt;
}

Result<std::string> PartDocument::publishElement(std::string name, ElementKind kind, std::size_t index) {
    if (auto st = checkName(publications_, name, {}); !st) return st.error();
    auto p = fromElement(finalShape(), kind, index);
    if (!p) return p.error();
    std::vector<std::string> ids;
    for (const SavedPublication& e : publications_) ids.push_back(e.id);
    p.value().id = nextSavedId("Pub", ids);
    if (!publicationNumber(p.value().id)) return Error{ErrorCode::InvalidInput, "too many publications"};
    p.value().name = std::move(name);
    State before = captureState();
    publications_.push_back(p.value());
    recordEdit("publish " + publications_.back().id, std::move(before));
    return publications_.back().id;
}

Result<std::string> PartDocument::publishFeature(std::string name, const std::string& featureId) {
    if (auto st = checkName(publications_, name, {}); !st) return st.error();
    auto p = fromFeature(feature(featureId), featureId);
    if (!p) return p.error();
    std::vector<std::string> ids;
    for (const SavedPublication& e : publications_) ids.push_back(e.id);
    p.value().id = nextSavedId("Pub", ids);
    if (!publicationNumber(p.value().id)) return Error{ErrorCode::InvalidInput, "too many publications"};
    p.value().name = std::move(name);
    State before = captureState();
    publications_.push_back(p.value());
    recordEdit("publish " + publications_.back().id, std::move(before));
    return publications_.back().id;
}

Status PartDocument::redefinePublication(const std::string& id, ElementKind kind, std::size_t index) {
    auto it = std::find_if(publications_.begin(), publications_.end(), [&](const SavedPublication& p) { return p.id == id; });
    if (it == publications_.end()) return Status::failure(ErrorCode::InvalidInput, "no publication '" + id + "'");
    auto p = fromElement(finalShape(), kind, index);
    if (!p) return p.error();
    if (p.value().kind != it->kind)
        return Status::failure(ErrorCode::InvalidInput, std::string("the publication '") + id + "' is a " + toString(it->kind) +
                                                            ": it can only be moved to another " + toString(it->kind));
    State before = captureState();
    it->element = p.value().element;
    recordEdit("redefine publication " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::redefinePublication(const std::string& id, const std::string& featureId) {
    auto it = std::find_if(publications_.begin(), publications_.end(), [&](const SavedPublication& p) { return p.id == id; });
    if (it == publications_.end()) return Status::failure(ErrorCode::InvalidInput, "no publication '" + id + "'");
    auto p = fromFeature(feature(featureId), featureId);
    if (!p) return p.error();
    if (p.value().kind != it->kind)
        return Status::failure(ErrorCode::InvalidInput, std::string("the publication '") + id + "' is a " + toString(it->kind) +
                                                            ": it can only be moved to another " + toString(it->kind));
    State before = captureState();
    it->feature = featureId;
    recordEdit("redefine publication " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::renamePublication(const std::string& id, std::string name) {
    auto it = std::find_if(publications_.begin(), publications_.end(), [&](const SavedPublication& p) { return p.id == id; });
    if (it == publications_.end()) return Status::failure(ErrorCode::InvalidInput, "no publication '" + id + "'");
    if (auto st = checkName(publications_, name, id); !st) return st;
    if (it->name == name) return std::monostate{};
    State before = captureState();
    it->name = std::move(name);
    recordEdit("rename publication " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::removePublication(const std::string& id) {
    auto it = std::find_if(publications_.begin(), publications_.end(), [&](const SavedPublication& p) { return p.id == id; });
    if (it == publications_.end()) return Status::failure(ErrorCode::InvalidInput, "no publication '" + id + "'");
    State before = captureState();
    publications_.erase(it);
    recordEdit("remove publication " + id, std::move(before));
    return std::monostate{};
}

std::vector<PublicationInfo> PartDocument::publications() const {
    std::vector<PublicationInfo> out;
    const NamedShape final = finalShape();
    for (const SavedPublication& p : publications_) {
        PublicationInfo info;
        info.saved = p;
        if (p.kind == PublicationKind::Face || p.kind == PublicationKind::Edge) {
            if (final.isNull()) {
                info.reason = "the part has no body";
            } else {
                const Resolution r = resolveReference(p.element, final);
                const ElementKind ek = p.kind == PublicationKind::Face ? ElementKind::Face : ElementKind::Edge;
                if (r.method == ResolveMethod::Broken || r.indices.empty()) info.reason = "the element is gone: " + r.detail;
                else if (r.indices.size() != 1) info.reason = "the element now matches " + std::to_string(r.indices.size()) + " elements";
                else {
                    info.shape = final.element(ek, r.indices[0]);
                    const ElementRecord& rec = final.record(ek, r.indices[0]);
                    info.element = {rec.name, ek, rec.signature};
                }
            }
        } else {
            const auto f = feature(p.feature);
            if (!f || !builtState(f.value().state)) {
                info.reason = "the feature '" + p.feature + "' is gone or not built";
            } else if (p.kind == PublicationKind::Plane) {
                if (f.value().datum && f.value().datum->plane) info.shape = planeFace(*f.value().datum->plane, referenceHalfSize_);
                else info.reason = "'" + p.feature + "' is not a datum plane";
            } else if (p.kind == PublicationKind::Axis) {
                if (f.value().datum && f.value().datum->axis) info.shape = axisEdge(*f.value().datum->axis, referenceHalfSize_);
                else info.reason = "'" + p.feature + "' is not a datum axis";
            } else {
                if (!f.value().sketchResult) {
                    info.reason = "'" + p.feature + "' is not a sketch";
                } else if (auto edges = sketchEdges(*f.value().sketchResult); !edges) {
                    info.reason = edges.error().message;
                } else if (edges.value().empty()) {
                    info.reason = "the sketch has no curves";
                } else {
                    std::vector<TopoDS_Shape> shapes;
                    for (const auto& [id, e] : edges.value()) shapes.push_back(e);
                    info.shape = compoundOf(shapes);
                    info.plane = planeFace(f.value().sketchResult->placement.plane(), referenceHalfSize_);
                }
            }
        }
        info.dangling = info.shape.IsNull();
        out.push_back(std::move(info));
    }
    return out;
}

std::optional<PublicationInfo> PartDocument::publication(const std::string& id) const {
    for (PublicationInfo& p : publications())
        if (p.saved.id == id) return std::move(p);
    return std::nullopt;
}

bool PartDocument::usesPublishedGeometry() const {
    if (!publications_.empty()) return true;
    for (const SavedExternalReference& r : externalReferences_)
        if (!r.publication.empty()) return true;
    for (const auto& n : nodes_) {
        const auto method = n->options.find("method");
        if (n->type == "DatumAxis" && method != n->options.end() && method->second == "external") return true;
    }
    return false;
}

bool PartDocument::isSkeleton() const { return static_cast<bool>(referenceGeometry(referenceHalfSize_)); }

Result<NamedShape> PartDocument::referenceGeometry(double halfSize) const {
    if (!std::isfinite(halfSize) || halfSize <= 0.0)
        return Error{ErrorCode::InvalidInput, "the half size of a skeleton datum must be a finite positive number"};
    static const std::set<std::string> kReference{"Sketch", "DatumPlane", "DatumAxis", "DatumPoint", "DatumCsys"};
    const Error no{ErrorCode::InvalidInput, "the part is not a skeleton"};
    // (name, sub-shape) of every element, in the order of the tree.
    std::vector<TopoDS_Shape> shapes;
    std::vector<std::pair<std::string, TopoDS_Shape>> named;
    auto addVertices = [&](const std::string& owner, const TopoDS_Shape& s) {
        TopTools_IndexedMapOfShape map;
        TopExp::MapShapes(s, TopAbs_VERTEX, map);
        for (int i = 1; i <= map.Extent(); ++i) named.emplace_back(owner + ":V" + std::to_string(i), map(i));
    };
    for (const std::string& id : featureIds()) {
        const auto f = feature(id);
        if (!f) return no;
        const FeatureInfo& info = f.value();
        if (info.suppressed) continue;
        if (!kReference.count(info.type) || !builtState(info.state)) return no;
        if (info.type == "DatumPlane" && info.datum && info.datum->plane) {
            const TopoDS_Shape face = planeFace(*info.datum->plane, halfSize);
            shapes.push_back(face);
            named.emplace_back(id + ":plane", face);
            TopTools_IndexedMapOfShape edges;
            TopExp::MapShapes(face, TopAbs_EDGE, edges);
            for (int i = 1; i <= edges.Extent(); ++i) named.emplace_back(id + ":plane:E" + std::to_string(i), edges(i));
            addVertices(id + ":plane", face);
        } else if (info.type == "DatumAxis" && info.datum && info.datum->axis) {
            const TopoDS_Shape edge = axisEdge(*info.datum->axis, halfSize);
            shapes.push_back(edge);
            named.emplace_back(id + ":axis", edge);
            addVertices(id + ":axis", edge);
        } else if (info.type == "Sketch" && info.sketchResult) {
            auto edges = sketchEdges(*info.sketchResult);
            if (!edges) return edges.error();
            std::set<std::string> used;
            for (const auto& [entity, e] : edges.value()) {
                std::string name = id + ":E" + std::to_string(entity);
                for (int k = 2; !used.insert(name).second; ++k) name = id + ":E" + std::to_string(entity) + ":" + std::to_string(k);
                shapes.push_back(e);
                named.emplace_back(name, e);
                addVertices(name, e);
            }
        }
    }
    if (shapes.empty()) return no;
    const TopoDS_Shape compound = compoundOf(shapes);
    std::array<std::vector<ElementRecord>, 3> records;
    const std::array<TopAbs_ShapeEnum, 3> types{TopAbs_FACE, TopAbs_EDGE, TopAbs_VERTEX};
    for (std::size_t k = 0; k < 3; ++k) {
        TopTools_IndexedMapOfShape map;
        TopExp::MapShapes(compound, types[k], map);
        for (int i = 1; i <= map.Extent(); ++i) {
            ElementRecord record;
            for (const auto& [name, s] : named)
                if (s.IsSame(map(i))) {
                    record.name = name;
                    break;
                }
            if (record.name.empty()) return Error{ErrorCode::OperationFailed, "unnamed reference element"};
            record.origin = NameOrigin::Role;
            record.feature = record.name.substr(0, record.name.find(':'));
            auto signature = computeSignature(map(i));
            if (signature) record.signature = signature.value();
            records[k].push_back(std::move(record));
        }
    }
    return NamedShape::fromRecords(compound, std::move(records), {});
}

}  // namespace bendcore::modeling
