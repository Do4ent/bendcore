// Wrap and Emboss nodes of the part document (C1, docs/modeling/TEXT_WRAP.md).
//
// Wrap: the regions of a sketch (text, contours) are developed onto a face; it is a curve node (the boundary
// edges lie on the surface) that also carries the wrapped faces. Emboss: raised or recessed relief of the
// regions of a sketch (flat) or of a Wrap node (wrapped).

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/text_wrap.hpp>

#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <cmath>
#include <numbers>

namespace bendcore::modeling::features {

namespace {

using detail::fail;
namespace fc = ::bendcore::modeling::detail;

constexpr double kDeg = std::numbers::pi / 180.0;

// Faces of the selected regions of a sketch, in the plane of the sketch.
Result<std::vector<TopoDS_Face>> sketchRegionFaces(const LinkedFeature& link) {
    using R = Result<std::vector<TopoDS_Face>>;
    if (!link.sketch) return R::failure(ErrorCode::InvalidInput, "link '" + link.id + "' must name a sketch");
    if (!link.sketch->faces || link.sketch->faces->count(ElementKind::Face) == 0)
        return R::failure(ErrorCode::InvalidInput, "sketch '" + link.id + "' has no closed region (draw closed contours or text)");
    std::vector<TopoDS_Face> faces;
    for (std::size_t i = 0; i < link.sketch->faces->count(ElementKind::Face); ++i)
        faces.push_back(TopoDS::Face(link.sketch->faces->element(ElementKind::Face, i)));
    return faces;
}

class WrapFeature final : public Feature {
public:
    std::string type() const override { return "Wrap"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"shiftX", "0"}, {"shiftY", "0"}, {"rotation", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"method", {"auto", "project"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const LinkedFeature* sk = ctx.link("sketch");
        if (!sk || !sk->sketch) return fail(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
        const auto& refs = ctx.references("face");
        if (refs.size() != 1) return fail(ErrorCode::InvalidInput, "wrap needs one face to wrap onto: choose it in 'face'");
        const TopoDS_Face target = TopoDS::Face(refs.front());
        auto flat = sketchRegionFaces(*sk);
        if (!flat) return fail(flat.error().code, "wrap: " + flat.error().message);
        WrapParams params;
        params.shiftX = ctx.parameter("shiftX");
        params.shiftY = ctx.parameter("shiftY");
        params.rotation = ctx.parameter("rotation") * kDeg;
        if (!std::isfinite(params.shiftX) || !std::isfinite(params.shiftY) || !std::isfinite(params.rotation))
            return fail(ErrorCode::InvalidInput, "wrap: the shift and the rotation must be finite numbers");
        params.forceProjection = ctx.option("method") == "project";
        params.frame = sk->sketch->placement.frame();
        auto wrapper = SurfaceWrapper::create(target, params);
        if (!wrapper) return fail(wrapper.error().code, wrapper.error().message);
        CurveResult result;
        std::vector<TopoDS_Shape> edges;
        double faceArea = 0.0;
        for (std::size_t i = 0; i < flat.value().size(); ++i) {
            auto face = wrapper.value().wrapFace(flat.value()[i]);
            if (!face) return fail(face.error().code, face.error().message + (flat.value().size() > 1 ? " (region " + std::to_string(i + 1) + ")" : ""));
            GProp_GProps props;
            BRepGProp::SurfaceProperties(face.value(), props, 1e-7);
            faceArea += props.Mass();
            result.faces.push_back(face.value());
            for (TopExp_Explorer ex(face.value(), TopAbs_EDGE); ex.More(); ex.Next()) edges.push_back(ex.Current());
        }
        auto made = makeCurveResult(ctx.featureId(), "wrap", fc::compoundOf(edges), 1e-5);
        if (!made) return fail(made.error().code, "wrap: " + made.error().message);
        result.shape = made.value().shape;
        result.named = made.value().named;
        result.kind = "wrap";
        result.length = made.value().length;
        result.closed = made.value().closed;
        result.components = made.value().components;
        result.support = target;
        result.surface = toString(wrapper.value().kind());
        result.faceArea = faceArea;
        FeatureOutput out;
        out.curve = std::make_shared<const CurveResult>(std::move(result));
        out.warnings = wrapper.value().warnings();
        out.namingInputs.push_back(sk->sketch->faces);
        return out;
    }
};

class EmbossFeature final : public Feature {
public:
    std::string type() const override { return "Emboss"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"depth", "1"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, true}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"kind", {"emboss", "engrave"}}, {"reversed", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"source", {"Sketch", "Wrap"}, false}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const LinkedFeature* src = ctx.link("source");
        if (!src) return fail(ErrorCode::InvalidInput, "link 'source' must name a sketch or a wrap");
        std::vector<TopoDS_Face> faces;
        TopoDS_Face support;
        FeatureOutput out;
        if (src->curve) {
            if (src->curve->faces.empty()) return fail(ErrorCode::InvalidInput, "emboss: link 'source' must name a sketch or a wrap node");
            faces = src->curve->faces;
            support = src->curve->support;
        } else {
            auto flat = sketchRegionFaces(*src);
            if (!flat) return fail(flat.error().code, "emboss: " + flat.error().message);
            faces = flat.value();
            out.namingInputs.push_back(src->sketch->faces);
        }
        const auto& refs = ctx.references("face");
        if (!refs.empty()) support = TopoDS::Face(refs.front());
        if (support.IsNull()) return fail(ErrorCode::InvalidInput, "emboss: choose the face of the part in 'face'");
        EmbossParams params;
        params.depth = ctx.parameter("depth");
        params.engrave = ctx.option("kind") == "engrave";
        params.reversed = ctx.option("reversed") == "true";
        auto r = emboss(ctx.input().shape(), faces, support, params);
        if (!r) return fail(r.error().code, r.error().message);
        FeatureResult res = std::move(r).value();
        out.shape = std::move(res.shape);
        out.history = std::move(res.history);
        out.warnings = std::move(res.warnings);
        out.tool = std::move(res.tool);
        out.toolMode = params.engrave ? FeatureMode::Cut : FeatureMode::Boss;
        if (params.reversed) out.toolMode = params.engrave ? FeatureMode::Boss : FeatureMode::Cut;
        for (auto& [element, role] : res.roles) out.roles.push_back({element, role, {}});
        return out;
    }
};

}  // namespace

void addWrapFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("Wrap", [] { return std::make_unique<WrapFeature>(); });
    all.emplace_back("Emboss", [] { return std::make_unique<EmbossFeature>(); });
}

}  // namespace bendcore::modeling::features
