// Mould nodes of the part document (D1, docs/modeling/MOLDS.md): MoldScale (shrinkage), PartingLine (the silhouette
// of the part for the pull direction), PartingSurface (rings and shut-off patches), MoldSplit (matrix, punch, signs).

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"
#include "../features/surface_common.hpp"

#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/mold.hpp>
#include <bendcore/modeling/surfaces.hpp>

#include <BRep_Tool.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax1.hxx>

#include <cmath>

namespace bendcore::modeling::features {

namespace {

using detail::fail;
namespace fc = ::bendcore::modeling::detail;

const std::vector<std::string> kPullValues = {"+Z", "-Z", "+X", "-X", "+Y", "-Y", "vector"};

// The pull direction of the options "pull" and the parameters vx, vy, vz.
Result<gp_Dir> pullOf(const FeatureContext& ctx) {
    using R = Result<gp_Dir>;
    const std::string& v = ctx.option("pull");
    if (v == "vector") {
        const double x = ctx.parameter("vx"), y = ctx.parameter("vy"), z = ctx.parameter("vz");
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || std::sqrt(x * x + y * y + z * z) < 1e-9)
            return R::failure(ErrorCode::InvalidInput, "the pull direction vector must be a non-zero finite vector");
        return gp_Dir(x, y, z);
    }
    const double sign = v[0] == '-' ? -1.0 : 1.0;
    switch (v[1]) {
        case 'X': return gp_Dir(sign, 0, 0);
        case 'Y': return gp_Dir(0, sign, 0);
        default: return gp_Dir(0, 0, sign);
    }
}

FeatureOutput outputOf(FeatureResult r) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    out.tool = std::move(r.tool);
    for (auto& [element, role] : r.roles) out.roles.push_back({element, role, {}});
    return out;
}

// The pull direction a PartingLine node carries (axis of its curve).
Result<gp_Dir> pullOfLine(const FeatureContext& ctx, std::vector<TopoDS_Edge>* edges) {
    using R = Result<gp_Dir>;
    const LinkedFeature* line = ctx.link("line");
    if (!line || !line->curve || line->type != "PartingLine") return R::failure(ErrorCode::InvalidInput, "link 'line' must name a parting line node");
    if (!line->curve->axis) return R::failure(ErrorCode::InvalidInput, "the parting line node carries no pull direction");
    if (edges) *edges = curveEdges(line->curve->shape);
    return line->curve->axis->Direction();
}

// ---------------------------------------------------------------- MoldScale

class MoldScaleFeature final : public Feature {
public:
    std::string type() const override { return "MoldScale"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"shrink", "0.5"}, {"shrinkX", "0.5"}, {"shrinkY", "0.5"}, {"shrinkZ", "0.5"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"point", ElementKind::Vertex, false, true}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"mode", {"uniform", "axes"}}, {"center", {"origin", "bodyCentre", "point"}}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "the shrinkage needs an existing body");
        MoldShrink s;
        s.perAxis = ctx.option("mode") == "axes";
        s.all = ctx.parameter("shrink");
        s.x = ctx.parameter("shrinkX");
        s.y = ctx.parameter("shrinkY");
        s.z = ctx.parameter("shrinkZ");
        gp_Pnt centre(0, 0, 0);
        const std::string& c = ctx.option("center");
        if (c == "bodyCentre") {
            centre = volumeCentre(ctx.input().shape());
        } else if (c == "point") {
            const auto& p = ctx.references("point");
            if (p.size() != 1) return fail(ErrorCode::InvalidInput, "the centre 'point' needs one vertex in 'point'");
            centre = BRep_Tool::Pnt(TopoDS::Vertex(p.front()));
        }
        auto res = moldScale(ctx.input().shape(), s, centre);
        if (!res) return fail(res.error().code, res.error().message);
        return outputOf(std::move(res).value());
    }
};

// ---------------------------------------------------------------- PartingLine

class PartingLineFeature final : public Feature {
public:
    std::string type() const override { return "PartingLine"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"vx", "0"}, {"vy", "0"}, {"vz", "1"}, {"verticalTolerance", "0.01"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"include", ElementKind::Edge, true, true}, {"exclude", ElementKind::Edge, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"pull", kPullValues}, {"vertical", {"both", "lower", "upper", "none"}}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "the parting line needs an existing body");
        auto pull = pullOf(ctx);
        if (!pull) return fail(pull.error().code, pull.error().message);
        PartingLineParams p;
        p.pull = pull.value();
        p.verticalToleranceDeg = ctx.parameter("verticalTolerance");
        const std::string& v = ctx.option("vertical");
        p.vertical = v == "lower" ? PartingVertical::Lower : v == "upper" ? PartingVertical::Upper : v == "none" ? PartingVertical::None : PartingVertical::Both;
        for (const auto& e : ctx.references("include")) p.include.push_back(TopoDS::Edge(e));
        for (const auto& e : ctx.references("exclude")) p.exclude.push_back(TopoDS::Edge(e));
        auto line = findPartingLine(ctx.input().shape(), p);
        if (!line) return fail(line.error().code, line.error().message);
        const TopoDS_Shape edges = fc::compoundOf(std::vector<TopoDS_Shape>(line.value().edges.begin(), line.value().edges.end()));
        auto made = makeCurveResult(ctx.featureId(), "parting", edges, 1e-6);
        if (!made) return fail(made.error().code, "parting line: " + made.error().message);
        CurveResult result = std::move(made).value();
        result.axis = gp_Ax1(volumeCentre(ctx.input().shape()), p.pull);
        FeatureOutput out;
        out.curve = std::make_shared<const CurveResult>(std::move(result));
        if (!line.value().straddling.empty())
            out.warnings.push_back(std::to_string(line.value().straddling.size()) +
                                   " faces change the sign of the normal inside: the silhouette crosses them, split them by a curve and add its edges");
        return out;
    }
};

// ---------------------------------------------------------------- PartingSurface

class PartingSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "PartingSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"width", "10"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"shutoff", ElementKind::Edge, true, true}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"holes", {"patch", "off"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"line", {"PartingLine"}, false}}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        std::vector<TopoDS_Edge> edges;
        auto pull = pullOfLine(ctx, &edges);
        if (!pull) return fail(pull.error().code, pull.error().message);
        PartingSurfaceParams p;
        p.pull = pull.value();
        p.width = ctx.parameter("width");
        p.shutoff = ctx.option("holes") == "patch";
        for (const auto& e : ctx.references("shutoff")) p.shutoffEdges.push_back(TopoDS::Edge(e));
        auto res = partingSurface(ctx.input().shape(), edges, p);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        out.surface = true;
        return out;
    }
};

// ---------------------------------------------------------------- MoldSplit

class MoldSplitFeature final : public Feature {
public:
    std::string type() const override { return "MoldSplit"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"marginX", "5"}, {"marginY", "5"}, {"marginZ", "5"}, {"draftThreshold", "1"}, {"sideX", "1"}, {"sideY", "0"}, {"sideZ", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"signs", ElementKind::Face, true, true}, {"sideSigns", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"extend", {"true", "false"}}, {"signDirection", {"pull", "antiPull"}}, {"detail", {"remove", "keep"}},
                {"surface", {"remove", "keep"}},  {"check", {"true", "false"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"line", {"PartingLine"}, false}, {"parting", {"PartingSurface"}, true}}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto pull = pullOfLine(ctx, nullptr);
        if (!pull) return fail(pull.error().code, pull.error().message);
        MoldSplitParams p;
        p.pull = pull.value();
        p.marginX = ctx.parameter("marginX");
        p.marginY = ctx.parameter("marginY");
        p.marginZ = ctx.parameter("marginZ");
        p.draftThresholdDeg = ctx.parameter("draftThreshold");
        p.extend = ctx.option("extend") == "true";
        p.keepDetail = ctx.option("detail") == "keep";
        p.keepSurface = ctx.option("surface") == "keep";
        p.checkUndercuts = ctx.option("check") == "true";
        if (const LinkedFeature* parting = ctx.link("parting")) {
            if (parting->tool.IsNull()) return fail(ErrorCode::InvalidInput, "link 'parting' must name a parting surface node");
            p.parting = uniqueFacesOf(parting->tool);
        }
        MoldSign core;
        core.direction = ctx.option("signDirection") == "pull" ? p.pull : p.pull.Reversed();
        for (const auto& f : ctx.references("signs")) core.faces.push_back(TopoDS::Face(f));
        if (!core.faces.empty()) p.signs.push_back(core);
        const double sx = ctx.parameter("sideX"), sy = ctx.parameter("sideY"), sz = ctx.parameter("sideZ");
        MoldSign side;
        for (const auto& f : ctx.references("sideSigns")) side.faces.push_back(TopoDS::Face(f));
        if (!side.faces.empty()) {
            if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz) || std::sqrt(sx * sx + sy * sy + sz * sz) < 1e-9)
                return fail(ErrorCode::InvalidInput, "the direction of the side signs must be a non-zero finite vector");
            side.direction = gp_Dir(sx, sy, sz);
            p.signs.push_back(side);
        }
        auto res = moldSplit(ctx.input().shape(), p);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        out.surface = true;
        return out;
    }
};

}  // namespace

void addMoldFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("MoldScale", [] { return std::make_unique<MoldScaleFeature>(); });
    all.emplace_back("PartingLine", [] { return std::make_unique<PartingLineFeature>(); });
    all.emplace_back("PartingSurface", [] { return std::make_unique<PartingSurfaceFeature>(); });
    all.emplace_back("MoldSplit", [] { return std::make_unique<MoldSplitFeature>(); });
}

}  // namespace bendcore::modeling::features
