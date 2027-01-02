// Mesh nodes of the part document (D2, docs/modeling/MESH_TO_BREP.md): MeshToBody sews the facets of a reference
// mesh into a body, MeshFitSurfaces gives the regions of planes, cylinders, spheres and cones analytic faces, MeshBoolean
// combines the body of the part with a closed mesh. PartDocument also cuts reference meshes by a plane and measures them.

#include "part_document_internal.hpp"
#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/kernel/reference_mesh.hpp>
#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/mesh_body.hpp>

#include <BRep_Builder.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <cmath>

namespace bendcore::modeling {

namespace features {

namespace {

using detail::fail;

constexpr double kDeg = M_PI / 180.0;

const std::vector<std::string> kYesNo = {"true", "false"};

// Faces of the new body, named M<k> in the order of the mesh body.
void nameFaces(const TopoDS_Shape& body, FeatureOutput& out) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(body, TopAbs_FACE, faces);
    for (int i = 1; i <= faces.Extent(); ++i) out.roles.push_back({faces(i), "M" + std::to_string(i), {}});
}

// The part with the new body: the input bodies and surfaces stay, the mesh body joins them.
FeatureOutput addBodyToPart(const FeatureContext& ctx, const MeshBody& body, std::shared_ptr<MeshNodeResult> result) {
    FeatureOutput out;
    TopoDS_Compound all;
    BRep_Builder b;
    b.MakeCompound(all);
    if (!ctx.input().isNull()) b.Add(all, ctx.input().shape());
    b.Add(all, body.shape);
    out.shape = ctx.input().isNull() ? body.shape : TopoDS_Shape(all);
    nameFaces(body.shape, out);
    out.surface = !body.info.closed;
    for (const auto& w : result->warnings) out.warnings.push_back(w);
    if (!body.info.closed) {
        out.warnings.push_back("the mesh is not closed: the result is a shell with " + std::to_string(body.info.freeEdges.size()) + " free edges");
    }
    out.meshResult = std::move(result);
    return out;
}

Result<const kernel::TriangleMesh*> meshOf(const FeatureContext& ctx) {
    using R = Result<const kernel::TriangleMesh*>;
    if (!ctx.mesh()) return R::failure(ErrorCode::InvalidInput, "choose a reference mesh");
    return ctx.mesh();
}

Result<MeshToBodyParams> bodyParamsOf(const FeatureContext& ctx) {
    using R = Result<MeshToBodyParams>;
    MeshToBodyParams p;
    p.sewTolerance = ctx.parameter("tolerance");
    p.unify = ctx.option("unify") == "true";
    if (!std::isfinite(p.sewTolerance) || p.sewTolerance < 0.0) return R::failure(ErrorCode::InvalidInput, "the sewing tolerance must not be negative");
    return p;
}

// ---------------------------------------------------------------- MeshToBody

class MeshToBodyFeature final : public Feature {
public:
    std::string type() const override { return "MeshToBody"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"tolerance", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"mesh", {""}, true}, {"unify", kYesNo}}; }
    bool usesSurfaceBodies() const override { return true; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto mesh = meshOf(ctx);
        if (!mesh) return fail(mesh.error().code, mesh.error().message);
        auto params = bodyParamsOf(ctx);
        if (!params) return fail(params.error().code, params.error().message);
        auto body = meshToBody(*mesh.value(), params.value());
        if (!body) return fail(body.error().code, body.error().message);
        auto result = std::make_shared<MeshNodeResult>();
        result->mesh = ctx.option("mesh");
        result->info = body.value().info;
        return addBodyToPart(ctx, body.value(), std::move(result));
    }
};

// ---------------------------------------------------------------- MeshFitSurfaces

class MeshFitSurfacesFeature final : public Feature {
public:
    std::string type() const override { return "MeshFitSurfaces"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"tolerance", "0"}, {"sewTolerance", "0"}, {"angle", "15"}, {"minTriangles", "6"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"mesh", {""}, true}, {"unify", kYesNo}, {"planes", kYesNo}, {"cylinders", kYesNo}, {"spheres", kYesNo}, {"cones", kYesNo}};
    }
    bool usesSurfaceBodies() const override { return true; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto mesh = meshOf(ctx);
        if (!mesh) return fail(mesh.error().code, mesh.error().message);
        MeshSegmentParams seg;
        seg.tolerance = ctx.parameter("tolerance");
        seg.angleDegrees = ctx.parameter("angle");
        const double minTriangles = ctx.parameter("minTriangles");
        if (!std::isfinite(minTriangles) || minTriangles < 2.0 || minTriangles > 1.0e6)
            return fail(ErrorCode::InvalidInput, "the smallest region must have at least 2 triangles");
        seg.minCurvedTriangles = static_cast<std::size_t>(minTriangles);
        seg.minPlaneTriangles = 2;
        seg.planes = ctx.option("planes") == "true";
        seg.cylinders = ctx.option("cylinders") == "true";
        seg.spheres = ctx.option("spheres") == "true";
        seg.cones = ctx.option("cones") == "true";
        if (!seg.planes && !seg.cylinders && !seg.spheres && !seg.cones)
            return fail(ErrorCode::InvalidInput, "choose at least one kind of surface to recognise");
        MeshToBodyParams bp;
        bp.sewTolerance = ctx.parameter("sewTolerance");
        bp.unify = ctx.option("unify") == "true";
        if (!std::isfinite(bp.sewTolerance) || bp.sewTolerance < 0.0) return fail(ErrorCode::InvalidInput, "the sewing tolerance must not be negative");
        auto fit = fitMeshSurfaces(*mesh.value(), seg, bp);
        if (!fit) return fail(fit.error().code, fit.error().message);
        auto result = std::make_shared<MeshNodeResult>();
        result->mesh = ctx.option("mesh");
        result->fitted = true;
        result->info = fit.value().body.info;
        result->regions = fit.value().segmentation.regions;
        result->tolerance = fit.value().segmentation.tolerance;
        result->facets = fit.value().segmentation.facets;
        result->warnings = fit.value().warnings;
        return addBodyToPart(ctx, fit.value().body, std::move(result));
    }
};

// ---------------------------------------------------------------- MeshBoolean

class MeshBooleanFeature final : public Feature {
public:
    std::string type() const override { return "MeshBoolean"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"tolerance", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"target", ElementKind::Face, false, true}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"mesh", {""}, true}, {"operation", {"union", "subtract", "intersect"}}, {"unify", kYesNo}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto mesh = meshOf(ctx);
        if (!mesh) return fail(mesh.error().code, mesh.error().message);
        if (ctx.input().isNull() || solidsOf(ctx.input().shape()).empty())
            return fail(ErrorCode::InvalidInput, "mesh boolean needs a solid body in the part");
        auto params = bodyParamsOf(ctx);
        if (!params) return fail(params.error().code, params.error().message);
        if (!kernel::meshProperties(*mesh.value()).closed)
            return fail(ErrorCode::InvalidInput, "mesh boolean needs a closed mesh: it has " +
                                                     std::to_string(kernel::meshProperties(*mesh.value()).openEdges) + " open edges");
        auto body = meshToBody(*mesh.value(), params.value());
        if (!body) return fail(body.error().code, body.error().message);
        if (!body.value().info.closed || solidsOf(body.value().shape).empty())
            return fail(ErrorCode::OperationFailed, "the mesh does not make a solid body");
        // Target: the solid of the chosen face, else the first solid of the part.
        const auto solids = solidsOf(ctx.input().shape());
        TopoDS_Shape target = solids.front();
        const auto& refs = ctx.references("target");
        if (!refs.empty()) {
            auto chosen = bodiesOf(ctx, "target");
            if (!chosen) return chosen.error();
            target = chosen.value().front();
        }
        std::vector<TopoDS_Shape> tools = solidsOf(body.value().shape);
        TopoDS_Shape bodies = makeCompound({ctx.input().shape(), body.value().shape});
        const std::string& op = ctx.option("operation");
        const BodyBooleanType type = op == "subtract" ? BodyBooleanType::Subtract : op == "intersect" ? BodyBooleanType::Intersect : BodyBooleanType::Union;
        auto res = bodyBoolean(bodies, target, tools, type, false);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out;
        out.shape = std::move(res.value().shape);
        out.history = std::move(res.value().history);
        out.warnings = std::move(res.value().warnings);
        nameFaces(body.value().shape, out);
        auto result = std::make_shared<MeshNodeResult>();
        result->mesh = ctx.option("mesh");
        result->info = body.value().info;
        out.meshResult = std::move(result);
        return out;
    }
};

}  // namespace

void addMeshFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("MeshToBody", [] { return std::make_unique<MeshToBodyFeature>(); });
    all.emplace_back("MeshFitSurfaces", [] { return std::make_unique<MeshFitSurfacesFeature>(); });
    all.emplace_back("MeshBoolean", [] { return std::make_unique<MeshBooleanFeature>(); });
}

}  // namespace features

// ---------------------------------------------------------------- reference mesh operations

Result<std::string> PartDocument::clipReferenceMesh(const std::string& id, const kernel::SectionPlane& plane, bool cap, std::string newId) {
    using R = Result<std::string>;
    const MeshEntry* e = meshEntry(id);
    if (!e) return R::failure(ErrorCode::InvalidInput, "no reference mesh '" + id + "'");
    auto placed = placedReferenceMesh(id);
    if (!placed) return R::failure(placed.error().code, placed.error().message);
    auto clipped = clipMesh(*placed.value(), plane, cap);
    if (!clipped) return R::failure(clipped.error().code, clipped.error().message);
    auto stl = kernel::writeStlBinary(clipped.value(), "bendcore clipped mesh");
    if (!stl) return R::failure(stl.error().code, stl.error().message);
    ReferenceMeshSpec spec;
    spec.id = std::move(newId);
    spec.fileName = e->fileName.empty() ? id + "-clip.stl" : e->fileName + "-clip.stl";
    spec.label = e->label + " (clip)";
    spec.format = kernel::MeshFileFormat::Stl;
    spec.data = std::move(stl).value();
    spec.visible = e->visible;
    spec.opacity = e->opacity;
    return addReferenceMesh(std::move(spec));
}

Result<double> PartDocument::referenceMeshPointDistance(const std::string& id, const kernel::Point3& p) const {
    auto placed = placedReferenceMesh(id);
    if (!placed) return Result<double>::failure(placed.error().code, placed.error().message);
    return meshPointDistance(*placed.value(), p);
}

Result<double> PartDocument::referenceMeshDistance(const std::string& a, const std::string& b) const {
    auto pa = placedReferenceMesh(a);
    if (!pa) return Result<double>::failure(pa.error().code, pa.error().message);
    auto pb = placedReferenceMesh(b);
    if (!pb) return Result<double>::failure(pb.error().code, pb.error().message);
    return meshMeshDistance(*pa.value(), *pb.value());
}

Result<double> PartDocument::meshRegionArea(const std::string& nodeId, std::size_t region) const {
    using R = Result<double>;
    const Node* n = node(nodeId);
    if (!n) return R::failure(ErrorCode::InvalidInput, "no feature '" + nodeId + "'");
    if (!n->meshResult) return R::failure(ErrorCode::InvalidInput, "feature '" + nodeId + "' is not a built mesh node");
    if (region >= n->meshResult->regions.size())
        return R::failure(ErrorCode::InvalidInput, "feature '" + nodeId + "' has " + std::to_string(n->meshResult->regions.size()) + " regions");
    return n->meshResult->regions[region].area;
}

}  // namespace bendcore::modeling
