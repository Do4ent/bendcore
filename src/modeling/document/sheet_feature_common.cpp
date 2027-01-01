// Shared helpers of the sheet metal document features (sheet_feature_common.hpp).

#include "sheet_feature_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>

#include <algorithm>

namespace bendcore::modeling::features::sheet {

using detail::fail;
namespace fc = ::bendcore::modeling::detail;


FeatureOutput outputOf(FeatureResult r) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    out.tool = std::move(r.tool);
    for (auto& [element, role] : r.roles) out.roles.push_back({element, role, {}});
    return out;
}

// Параметры листа входного тела; ошибка — тело не листовое.
Result<SheetParams> inputSheet(const FeatureContext& ctx) {
    if (ctx.input().isNull()) return Error{ErrorCode::InvalidInput, "sheet metal feature needs a sheet metal body before it"};
    return sheetParamsOf(ctx.input());
}

// Атрибуты листа на все грани результата (первое значение ключа в запросе побеждает унаследованное).
void tagSheet(FeatureOutput& out, const SheetParams& params, const std::vector<std::pair<std::string, std::string>>& extra) {
    auto attrs = sheetAttributes(params);
    attrs.insert(attrs.end(), extra.begin(), extra.end());
    for (TopExp_Explorer ex(out.shape, TopAbs_FACE); ex.More(); ex.Next()) out.attributes.push_back({ex.Current(), attrs});
}

void checkGauge(FeatureOutput& out, const SheetParams& p) {
    const GaugeMatch g = nearestSheetGauge(p.thickness);
    if (!g.standard)
        out.warnings.push_back("sheet thickness " + detail::num(p.thickness) + " mm is not a standard gauge of GOST 19903/19904 (nearest " +
                               detail::num(g.nearest) + " mm)");
    if (auto rmin = minimumBendRadius(p.material, p.thickness); rmin && p.radius + 1e-9 < *rmin)
        out.warnings.push_back("bend radius " + detail::num(p.radius) + " mm is below the minimum " + detail::num(*rmin) + " mm for " + p.material);
}

SheetParams paramsFromContext(const FeatureContext& ctx) {
    SheetParams p;
    p.thickness = ctx.parameter("thickness");
    p.radius = ctx.parameter("radius");
    p.kFactor = ctx.parameter("kFactor");
    p.kSource = ctx.option("kSource") == "din6935" ? KFactorSource::Din6935 : KFactorSource::Value;
    const std::string& r = ctx.option("relief");
    p.relief = r == "obround" ? BendReliefType::Obround : r == "tear" ? BendReliefType::Tear : BendReliefType::Rectangular;
    p.reliefWidth = ctx.parameter("reliefWidth");
    p.reliefDepth = ctx.parameter("reliefDepth");
    p.material = ctx.option("material") == "none" ? std::string() : ctx.option("material");
    return p;
}

std::vector<ParameterSpec> sheetParameterSpecs() {
    return {{"thickness", "SheetThickness"}, {"radius", "BendRadius"}, {"kFactor", "KFactor"},
            {"reliefWidth", "ReliefWidth"}, {"reliefDepth", "ReliefDepth"}};
}

std::vector<OptionSpec> sheetOptionSpecs() {
    return {{"kSource", {"value", "din6935"}},
            {"relief", {"rectangular", "obround", "tear"}},
            {"material", {"none", "steel", "stainless", "aluminium", "copper", "brass"}}};
}

const SketchResult* sketchResultOf(const FeatureContext& ctx, const char* slot, std::string& error) {
    const LinkedFeature* sk = ctx.link(slot);
    if (!sk || !sk->sketch) {
        error = std::string("link '") + slot + "' must name a sketch";
        return nullptr;
    }
    return sk->sketch.get();
}

// Ломаная открытого профиля эскиза (мировые координаты) в порядке обхода.
Result<std::vector<gp_Pnt>> sketchPolyline(const FeatureContext& ctx, const char* slot, SketchPlacement* placement) {
    using R = Result<std::vector<gp_Pnt>>;
    std::string error;
    const SketchResult* sk = sketchResultOf(ctx, slot, error);
    if (!sk) return R::failure(ErrorCode::InvalidInput, error);
    double scale = 1.0;
    for (const auto& p : sk->points) scale = std::max({scale, std::abs(p.x), std::abs(p.y)});
    auto path = buildSketchPath(sk->placement, sk->curves, ProfileOptions{1e-6 * scale});
    if (!path) return R::failure(path.error().code, "sketch '" + ctx.link(slot)->id + "': " + path.error().message);
    std::vector<gp_Pnt> pts;
    for (const TopoDS_Edge& e : path.value().edges) {
        BRepAdaptor_Curve c(e);
        if (c.GetType() != GeomAbs_Line)
            return R::failure(ErrorCode::Unsupported,
                              "sheet metal profile: only straight segments are supported (draw a sharp corner, the bend radius comes from the sheet parameters)");
        gp_Pnt a = BRep_Tool::Pnt(TopExp::FirstVertex(e, true)), b = BRep_Tool::Pnt(TopExp::LastVertex(e, true));
        if (pts.empty()) pts.push_back(a);
        pts.push_back(b);
    }
    if (pts.size() < 2) return R::failure(ErrorCode::InvalidInput, "the sketch profile has no segments");
    if (placement) *placement = sk->placement;
    return pts;
}

// Первый отрезок эскиза (не вспомогательный?): линия гиба.
Result<std::pair<gp_Pnt, gp_Pnt>> sketchLine(const FeatureContext& ctx, const char* slot) {
    using R = Result<std::pair<gp_Pnt, gp_Pnt>>;
    std::string error;
    const SketchResult* sk = sketchResultOf(ctx, slot, error);
    if (!sk) return R::failure(ErrorCode::InvalidInput, error);
    for (const SketchCurve& c : sk->curves) {
        if (const auto* l = std::get_if<LineSegment2d>(&c.geometry)) return std::make_pair(sk->placement.toWorld(l->start), sk->placement.toWorld(l->end));
    }
    return R::failure(ErrorCode::InvalidInput, "sketch '" + ctx.link(slot)->id + "' has no line: draw the bend line");
}

// Образ ребра после шага (Modified; несколько образов — самый длинный).
Result<TopoDS_Shape> trackEdge(const TopoDS_Shape& edge, const opencascade::handle<BRepTools_History>& h) {
    using R = Result<TopoDS_Shape>;
    if (h.IsNull()) return edge;
    if (h->IsRemoved(edge)) return R::failure(ErrorCode::InvalidInput, "an edge of the selection disappeared after the previous flange");
    const auto& mods = h->Modified(edge);
    if (mods.IsEmpty()) return edge;
    TopoDS_Shape best;
    double bestLen = -1;
    for (const TopoDS_Shape& m : mods) {
        if (m.ShapeType() != TopAbs_EDGE) continue;
        GProp_GProps p;
        BRepGProp::LinearProperties(m, p);
        if (p.Mass() > bestLen) {
            bestLen = p.Mass();
            best = m;
        }
    }
    if (best.IsNull()) return R::failure(ErrorCode::InvalidInput, "an edge of the selection disappeared after the previous flange");
    return best;
}

std::optional<TopoDS_Face> optionalFace(const FeatureContext& ctx, const char* slot) {
    const auto& v = ctx.references(slot);
    if (v.empty()) return std::nullopt;
    return TopoDS::Face(v.front());
}

Result<TopoDS_Face> fixedFaceOf(const FeatureContext& ctx, const char* slot) {
    if (auto f = optionalFace(ctx, slot)) return *f;
    auto d = defaultFixedFace(ctx.input().shape());
    if (!d) return d.error();
    return d.value();
}

}  // namespace bendcore::modeling::features::sheet
