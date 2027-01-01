// Sheet metal tab (docs/modeling/SHEET_METAL.md, section "Tab"): the operation SheetTab adds
// material of the sheet thickness over the closed regions of a sketch, flush with a flat side of
// the sheet.

#include "sheet_feature_common.hpp"

#include <BRep_Builder.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

namespace bendcore::modeling::features {

namespace {

using detail::fail;
using namespace sheet;
namespace fc = ::bendcore::modeling::detail;

class SheetTabFeature final : public Feature {
public:
    std::string type() const override { return "SheetTab"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        std::string error;
        const SketchResult* sk = sketchResultOf(ctx, "sketch", error);
        if (!sk) return fail(ErrorCode::InvalidInput, error);
        if (!sk->faces || sk->faces->count(ElementKind::Face) == 0)
            return fail(ErrorCode::InvalidInput, "sheet tab: the sketch '" + ctx.link("sketch")->id + "' has no closed region: draw a closed contour");
        const TopoDS_Face face = TopoDS::Face(ctx.references("face").front());
        TopoDS_Shape body = ctx.input().shape();
        fc::History history = fc::newHistory();
        std::vector<TopoDS_Shape> tools;
        FeatureOutput out;
        const std::size_t regions = sk->faces->count(ElementKind::Face);
        for (std::size_t i = 0; i < regions; ++i) {
            const Profile profile{TopoDS::Face(sk->faces->element(ElementKind::Face, i)), sk->placement.frame()};
            auto step = sheetTab(body, face, profile, sheet.value().thickness);
            if (!step) {
                const std::string where = regions > 1 ? " (region " + std::to_string(i + 1) + ")" : "";
                return fail(step.error().code, step.error().message + where);
            }
            fc::mergeInto(history, step.value().history);
            body = step.value().shape;
            tools.push_back(step.value().tool);
            out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
        }
        out.shape = body;
        out.history = history;
        TopoDS_Compound tool;
        BRep_Builder builder;
        builder.MakeCompound(tool);
        for (const auto& t : tools) builder.Add(tool, t);
        out.tool = tool;
        out.toolMode = FeatureMode::Boss;
        out.namingInputs.push_back(sk->faces);
        tagSheet(out, sheet.value());
        return out;
    }
};

}  // namespace

void addSheetTabFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("SheetTab", [] { return std::make_unique<SheetTabFeature>(); });
}

}  // namespace bendcore::modeling::features
