// Surface nodes of the part document (B4a, docs/modeling/SURFACES.md): PlanarSurface, FillSurface,
// OffsetSurface, ExtendSurface, KnitSurface, ThickenSurface, and the shared part of the "result: surface"
// option of Extrude, Revolve, Sweep and Loft.

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/modeling/surfaces.hpp>

#include <BRep_Tool.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::modeling {

namespace features {

namespace {

using detail::fail;
namespace fc = ::bendcore::modeling::detail;

FeatureMode modeOf(const FeatureContext& ctx) {
    return featureModeFromString(ctx.option("mode")).value_or(FeatureMode::Boss);
}

// Wire of an open sketch with the names of its edges.
Result<std::pair<TopoDS_Wire, std::shared_ptr<const NamedShape>>> openPathOf(const LinkedFeature& link) {
    using R = Result<std::pair<TopoDS_Wire, std::shared_ptr<const NamedShape>>>;
    const SketchResult& sk = *link.sketch;
    double scale = 1.0;
    for (const auto& p : sk.points) scale = std::max({scale, std::abs(p.x), std::abs(p.y)});
    auto path = buildSketchPath(sk.placement, sk.curves, ProfileOptions{1e-6 * scale});
    if (!path) return R::failure(path.error().code, "sketch '" + link.id + "': " + path.error().message);
    NamingRequest req;
    req.featureId = link.id;
    req.result = path.value().wire;
    for (std::size_t k = 0; k < path.value().edges.size(); ++k)
        req.roles.push_back({path.value().edges[k], "E" + std::to_string(path.value().entities[k])});
    auto named = buildNamedShape(req);
    if (!named) return R::failure(named.error().code, named.error().message);
    return std::make_pair(path.value().wire, std::make_shared<const NamedShape>(std::move(named).value()));
}

// Elements of the part chosen by a reference slot of the given kind (empty slot: an error).
Result<std::vector<TopoDS_Face>> facesOf(const FeatureContext& ctx, const char* slot, const char* what) {
    using R = Result<std::vector<TopoDS_Face>>;
    const auto& refs = ctx.references(slot);
    if (refs.empty()) return R::failure(ErrorCode::InvalidInput, std::string(what) + " needs faces: choose them in '" + slot + "'");
    std::vector<TopoDS_Face> faces;
    for (const auto& r : refs) faces.push_back(TopoDS::Face(r));
    return faces;
}

Result<std::vector<TopoDS_Edge>> edgesOf(const FeatureContext& ctx, const char* slot, const char* what) {
    using R = Result<std::vector<TopoDS_Edge>>;
    const auto& refs = ctx.references(slot);
    if (refs.empty()) return R::failure(ErrorCode::InvalidInput, std::string(what) + " needs edges: choose them in '" + slot + "'");
    std::vector<TopoDS_Edge> edges;
    for (const auto& r : refs) edges.push_back(TopoDS::Edge(r));
    return edges;
}

Result<FeatureOutput> checkedDistance(const FeatureContext& ctx, const char* name, double& v) {
    v = ctx.parameter(name);
    if (!std::isfinite(v) || v == 0.0) return fail(ErrorCode::InvalidInput, std::string("'") + name + "' must be a non-zero number");
    return FeatureOutput{};
}

// ---------------------------------------------------------------- planar surface

class PlanarSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "PlanarSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, true}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"source", {"sketch", "edges"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, true}}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        std::vector<std::vector<TopoDS_Wire>> contours;
        std::optional<gp_Pln> plane;
        FeatureOutput out;
        if (ctx.option("source") == "edges") {
            const auto& refs = ctx.references("edges");
            if (refs.empty()) return fail(ErrorCode::InvalidInput, "planar surface needs edges: choose a closed chain in 'edges'");
            auto w = chainEdges(refs);
            if (!w) return fail(w.error().code, "planar surface: " + w.error().message);
            contours.push_back({w.value()});
        } else {
            const LinkedFeature* sk = ctx.link("sketch");
            if (!sk || !sk->sketch) return fail(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
            if (!sk->sketch->faces) return fail(ErrorCode::InvalidInput, "sketch '" + sk->id + "' has no closed contour for a planar surface");
            for (std::size_t i = 0; i < sk->sketch->faces->count(ElementKind::Face); ++i) {
                Profile pr{TopoDS::Face(sk->sketch->faces->element(ElementKind::Face, i)), sk->sketch->placement.frame()};
                contours.push_back(contourOfProfile(pr).wires);
            }
            plane = gp_Pln(sk->sketch->placement.frame());
            out.namingInputs.push_back(sk->sketch->faces);
        }
        auto res = planarSurface(ctx.input().shape(), contours, plane);
        if (!res) return fail(res.error().code, "planar surface: " + res.error().message);
        FeatureOutput r = surfaceOutput(std::move(res).value());
        r.namingInputs = std::move(out.namingInputs);
        return r;
    }
};

// ---------------------------------------------------------------- fill

class FillSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "FillSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"edges", ElementKind::Edge, true, false}, {"supports", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"continuity", {"G0", "G1", "G2"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"constraint", {"Sketch"}, true}}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto edges = edgesOf(ctx, "edges", "fill");
        if (!edges) return edges.error();
        const std::string& c = ctx.option("continuity");
        const BoundaryContinuity cont = c == "G1" ? BoundaryContinuity::G1 : c == "G2" ? BoundaryContinuity::G2 : BoundaryContinuity::G0;
        // The face of an edge: the listed supports first, then the faces of the part.
        std::vector<TopoDS_Face> supports;
        for (const auto& s : ctx.references("supports")) supports.push_back(TopoDS::Face(s));
        TopTools_IndexedDataMapOfShapeListOfShape ancestors;
        TopExp::MapShapesAndAncestors(ctx.input().shape(), TopAbs_EDGE, TopAbs_FACE, ancestors);
        std::vector<FillEdge> fill;
        for (const auto& e : edges.value()) {
            FillEdge fe;
            fe.edge = e;
            fe.continuity = cont;
            if (cont != BoundaryContinuity::G0) {
                for (const auto& f : supports) {
                    if (fc::containsSubShape(f, e)) {
                        fe.support = f;
                        break;
                    }
                }
                if (fe.support.IsNull() && ancestors.Contains(e)) {
                    const auto& list = ancestors.FindFromKey(e);
                    if (list.Extent() == 1) fe.support = TopoDS::Face(list.First());
                }
                if (fe.support.IsNull())
                    return fail(ErrorCode::InvalidInput, "fill with the condition " + c + ": an edge has no unique face to follow, choose it in 'supports'");
            }
            fill.push_back(std::move(fe));
        }
        std::vector<TopoDS_Shape> constraints;
        FeatureOutput names;
        if (const LinkedFeature* sk = ctx.link("constraint")) {
            if (!sk->sketch) return fail(ErrorCode::InvalidInput, "link 'constraint' must name a sketch");
            auto path = openPathOf(*sk);
            if (!path) return fail(path.error().code, "fill constraint: " + path.error().message);
            constraints.push_back(path.value().first);
            names.namingInputs.push_back(path.value().second);
        }
        auto res = fillSurface(ctx.input().shape(), fill, constraints);
        if (!res) return fail(res.error().code, "fill: " + res.error().message);
        FeatureOutput out = surfaceOutput(std::move(res).value());
        out.namingInputs = std::move(names.namingInputs);
        return out;
    }
};

// ---------------------------------------------------------------- offset

class OffsetSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "OffsetSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"distance", "5"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"flip", {"false", "true"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "offset surface");
        if (!faces) return faces.error();
        double d = 0.0;
        if (auto st = checkedDistance(ctx, "distance", d); !st) return st;
        if (ctx.option("flip") == "true") d = -d;
        auto res = offsetSurface(ctx.input().shape(), faces.value(), d);
        if (!res) return fail(res.error().code, "offset surface: " + res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};

// ---------------------------------------------------------------- extend

class ExtendSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "ExtendSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"distance", "5"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"type", {"same", "linear"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto edges = edgesOf(ctx, "edges", "extend surface");
        if (!edges) return edges.error();
        const double d = ctx.parameter("distance");
        if (!(std::isfinite(d) && d > 0.0)) return fail(ErrorCode::InvalidInput, "the extension distance must be positive");
        auto res = extendSurface(ctx.input().shape(), edges.value(), d,
                                 ctx.option("type") == "linear" ? ExtendMode::Linear : ExtendMode::SameSurface);
        if (!res) return fail(res.error().code, "extend surface: " + res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};

// ---------------------------------------------------------------- knit

class KnitSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "KnitSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"tolerance", "0.001"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"solid", {"false", "true"}}, {"mode", {"newBody", "boss", "cut"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "knit");
        if (!faces) return faces.error();
        const bool solid = ctx.option("solid") == "true";
        KnitReport report;
        auto res = knitSurface(ctx.input().shape(), faces.value(), ctx.parameter("tolerance"), solid, modeOf(ctx), &report);
        if (!res) {
            std::string message = "knit: " + res.error().message;
            if (!report.freeEdges.empty()) {
                // The names of the free edges: the interface highlights them.
                std::string names;
                for (const auto& e : report.freeEdges) {
                    const auto idx = ctx.input().indexOf(ElementKind::Edge, e);
                    if (!idx) continue;
                    if (!names.empty()) names += ", ";
                    names += ctx.input().record(ElementKind::Edge, *idx).name;
                }
                if (!names.empty()) message += "; free edges: " + names;
            }
            return fail(res.error().code, message);
        }
        return surfaceOutput(std::move(res).value());
    }
};

// ---------------------------------------------------------------- thicken

class ThickenSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "ThickenSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"thickness", "2"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"side", {"outside", "inside", "both"}}, {"mode", {"newBody", "boss", "cut"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "thicken");
        if (!faces) return faces.error();
        const double t = ctx.parameter("thickness");
        if (!(std::isfinite(t) && t > 0.0)) return fail(ErrorCode::InvalidInput, "the thickness must be positive");
        const std::string& s = ctx.option("side");
        auto res = thickenSurface(ctx.input().shape(), faces.value(), t,
                                  s == "inside" ? ThickenSide::Inside : s == "both" ? ThickenSide::Both : ThickenSide::Outside,
                                  modeOf(ctx));
        if (!res) return fail(res.error().code, "thicken: " + res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};

}  // namespace

FeatureOutput surfaceOutput(FeatureResult r) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    for (auto& [element, role] : r.roles) out.roles.push_back({element, role, {}});
    out.surface = true;
    return out;
}

Result<std::vector<SurfaceContour>> surfaceContoursOf(const FeatureContext& ctx, const char* slot,
                                                      std::vector<std::shared_ptr<const NamedShape>>& names) {
    using R = Result<std::vector<SurfaceContour>>;
    const LinkedFeature* sk = ctx.link(slot);
    if (!sk || !sk->sketch) return R::failure(ErrorCode::InvalidInput, std::string("link '") + slot + "' must name a sketch");
    std::vector<SurfaceContour> out;
    if (sk->sketch->faces) {
        for (std::size_t i = 0; i < sk->sketch->faces->count(ElementKind::Face); ++i)
            out.push_back(contourOfProfile(Profile{TopoDS::Face(sk->sketch->faces->element(ElementKind::Face, i)),
                                                   sk->sketch->placement.frame()}));
        names.push_back(sk->sketch->faces);
        return out;
    }
    auto path = openPathOf(*sk);
    if (!path) return R::failure(path.error().code, path.error().message);
    SurfaceContour c;
    c.wires = {path.value().first};
    c.placement = sk->sketch->placement.frame();
    out.push_back(std::move(c));
    names.push_back(path.value().second);
    return out;
}

Result<FeatureOutput> surfaceThroughContours(
    const FeatureContext& ctx, const char* slot, const char* what,
    const std::function<Result<FeatureResult>(const SurfaceContour&, const TopoDS_Shape&)>& op) {
    std::vector<std::shared_ptr<const NamedShape>> names;
    auto contours = surfaceContoursOf(ctx, slot, names);
    if (!contours) return fail(contours.error().code, std::string(what) + ": " + contours.error().message);
    TopoDS_Shape body = ctx.input().shape();
    fc::History history = fc::newHistory();
    FeatureOutput out;
    const bool several = contours.value().size() > 1;
    for (std::size_t i = 0; i < contours.value().size(); ++i) {
        Result<FeatureResult> step = op(contours.value()[i], body);
        if (!step) {
            const std::string where = several ? " (region " + std::to_string(i + 1) + ")" : "";
            return fail(step.error().code, std::string(what) + where + ": " + step.error().message);
        }
        fc::mergeInto(history, step.value().history);
        body = step.value().shape;
        out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
        for (auto& [element, role] : step.value().roles)
            out.roles.push_back({element, several ? role + ";R" + std::to_string(i + 1) : role, {}});
    }
    out.shape = body;
    out.history = history;
    out.surface = true;
    out.namingInputs = std::move(names);
    return out;
}

void addSurfaceFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("PlanarSurface", [] { return std::make_unique<PlanarSurfaceFeature>(); });
    all.emplace_back("FillSurface", [] { return std::make_unique<FillSurfaceFeature>(); });
    all.emplace_back("OffsetSurface", [] { return std::make_unique<OffsetSurfaceFeature>(); });
    all.emplace_back("ExtendSurface", [] { return std::make_unique<ExtendSurfaceFeature>(); });
    all.emplace_back("KnitSurface", [] { return std::make_unique<KnitSurfaceFeature>(); });
    all.emplace_back("ThickenSurface", [] { return std::make_unique<ThickenSurfaceFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
