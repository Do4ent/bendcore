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

}  // namespace

void addSheetCornerFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("SheetRip", [] { return std::make_unique<SheetRipFeature>(); });
}

}  // namespace bendcore::modeling::features
