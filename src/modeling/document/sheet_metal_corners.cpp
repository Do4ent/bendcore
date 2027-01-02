// Sheet metal corners (docs/modeling/SHEET_METAL_SM2.md): the operations SheetRip (a slit along
// corners of walls), SheetInsertBends (sharp corners become bends) and SheetWeldCorner (a fillet
// weld in a concave corner of two flanges).

#include "sheet_feature_common.hpp"

#include <TopoDS.hxx>

namespace bendcore::modeling::features {

namespace {

using detail::fail;
using namespace sheet;

class SheetRipFeature final : public Feature {
public:
    std::string type() const override { return "SheetRip"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"gap", "0.5"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "rip needs a body of constant thickness before it");
        auto res = ripCorners(ctx.input().shape(), ctx.references("edges"), ctx.parameter("gap"));
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        out.toolMode = FeatureMode::Cut;
        // A sheet stays a sheet: the slit does not change its parameters.
        if (auto p = sheetParamsOf(ctx.input())) tagSheet(out, p.value());
        return out;
    }
};

class SheetInsertBendsFeature final : public Feature {
public:
    std::string type() const override { return "SheetInsertBends"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"radius", "BendRadius"}, {"kFactor", "KFactor"}, {"reliefWidth", "ReliefWidth"}, {"reliefDepth", "ReliefDepth"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return sheetOptionSpecs(); }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "insert bends needs a body of constant thickness before it");
        auto res = insertBends(ctx.input().shape(), ctx.references("edges"), ctx.parameter("radius"));
        if (!res) return fail(res.error().code, res.error().message);
        InsertBendsResult b = std::move(res).value();
        SheetParams p;
        p.thickness = b.thickness;
        p.radius = ctx.parameter("radius");
        p.kFactor = ctx.parameter("kFactor");
        p.kSource = ctx.option("kSource") == "din6935" ? KFactorSource::Din6935 : KFactorSource::Value;
        const std::string& rel = ctx.option("relief");
        p.relief = rel == "obround" ? BendReliefType::Obround : rel == "tear" ? BendReliefType::Tear : BendReliefType::Rectangular;
        p.reliefWidth = ctx.parameter("reliefWidth");
        p.reliefDepth = ctx.parameter("reliefDepth");
        p.material = ctx.option("material") == "none" ? std::string() : ctx.option("material");
        FeatureOutput out = outputOf(std::move(b.result));
        tagSheet(out, p);
        checkGauge(out, p);
        return out;
    }
};

class SheetWeldCornerFeature final : public Feature {
public:
    std::string type() const override { return "SheetWeldCorner"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"leg", "2"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"faceA", ElementKind::Face, false, false}, {"faceB", ElementKind::Face, false, false}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        auto res = weldCorner(ctx.input().shape(), ctx.references("faceA").front(), ctx.references("faceB").front(), ctx.parameter("leg"));
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        out.toolMode = FeatureMode::Boss;
        tagSheet(out, sheet.value());
        return out;
    }
};

}  // namespace

void addSheetCornerFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("SheetRip", [] { return std::make_unique<SheetRipFeature>(); });
    all.emplace_back("SheetInsertBends", [] { return std::make_unique<SheetInsertBendsFeature>(); });
    all.emplace_back("SheetWeldCorner", [] { return std::make_unique<SheetWeldCornerFeature>(); });
}

}  // namespace bendcore::modeling::features
