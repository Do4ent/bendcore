// Листовой металл в документе детали (docs/modeling/SHEET_METAL.md): настройки документа,
// операции SheetBaseFlange … SheetFold, плоский шаблон итогового тела.

#include "part_document_internal.hpp"
#include "part_features_internal.hpp"

#include "sheet_feature_common.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/modeling/sheet_document.hpp>
#include <bendcore/modeling/sketch_profile.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::modeling {

namespace fc = ::bendcore::modeling::detail;

// ---------------------------------------------------------------- параметры листа

Result<SheetParams> sheetParamsOf(const NamedShape& shape) {
    for (std::size_t i = 0; i < shape.count(ElementKind::Face); ++i) {
        const ElementRecord& r = shape.record(ElementKind::Face, i);
        for (const auto& kv : r.attributes)
            if (kv.first == "sheet.thickness") return sheetFromAttributes(r.attributes);
    }
    return Error{ErrorCode::InvalidInput,
                 "the part is not a sheet metal body: start with a sheet base flange or convert a body to sheet metal"};
}

std::vector<TopoDS_Shape> sheetFormFaces(const NamedShape& shape) {
    std::vector<TopoDS_Shape> out;
    for (std::size_t i = 0; i < shape.count(ElementKind::Face); ++i)
        for (const auto& kv : shape.record(ElementKind::Face, i).attributes)
            if (kv.first == "sheet.form" && !kv.second.empty()) out.push_back(shape.element(ElementKind::Face, i));
    return out;
}

namespace {

bool oneOf(const std::string& v, std::initializer_list<const char*> list) {
    return std::any_of(list.begin(), list.end(), [&](const char* s) { return v == s; });
}

}  // namespace

Status PartDocument::validateSheetMetal(const SheetMetalSettings& m) const {
    using S = Status;
    for (const auto& [what, expr] : {std::pair<const char*, const std::string*>{"thickness", &m.thickness},
                                     {"radius", &m.radius},
                                     {"kFactor", &m.kFactor},
                                     {"reliefWidth", &m.reliefWidth},
                                     {"reliefDepth", &m.reliefDepth}}) {
        auto st = checkExpression(*expr);
        if (!st) return S::failure(ErrorCode::InvalidInput, std::string(what) + ": " + st.error().message);
    }
    if (!oneOf(m.kSource, {"value", "din6935"})) return S::failure(ErrorCode::InvalidInput, "kSource must be value or din6935");
    if (!oneOf(m.relief, {"rectangular", "obround", "tear"}))
        return S::failure(ErrorCode::InvalidInput, "relief must be rectangular, obround or tear");
    if (!oneOf(m.material, {"none", "steel", "stainless", "aluminium", "copper", "brass"}))
        return S::failure(ErrorCode::InvalidInput, "material must be none, steel, stainless, aluminium, copper or brass");
    if (m.flatFixedFace && m.flatFixedFace->kind != ElementKind::Face)
        return S::failure(ErrorCode::InvalidInput, "the fixed face of the flat pattern must be a face reference");
    return std::monostate{};
}

Status PartDocument::setSheetMetal(std::optional<SheetMetalSettings> settings) {
    if (settings) {
        auto st = validateSheetMetal(*settings);
        if (!st) return st;
    }
    if (settings == sheetMetal_ && settings.has_value() == sheetMetal_.has_value()) return std::monostate{};
    State before = captureState();
    if (settings) {
        const std::pair<const char*, const std::string*> vars[] = {{"SheetThickness", &settings->thickness},
                                                                   {"BendRadius", &settings->radius},
                                                                   {"KFactor", &settings->kFactor},
                                                                   {"ReliefWidth", &settings->reliefWidth},
                                                                   {"ReliefDepth", &settings->reliefDepth}};
        for (const auto& [name, expr] : vars) {
            if (writeDrivenCell(ConfigurationColumnKind::Variable, name, *expr)) continue;
            bool found = false;
            for (auto& [n, e] : variables_)
                if (n == name) {
                    e = *expr;
                    found = true;
                }
            if (!found) variables_.emplace_back(name, *expr);
        }
    }
    sheetMetal_ = std::move(settings);
    recordEdit("sheet metal settings", std::move(before));
    return std::monostate{};
}

namespace features {

namespace {

using detail::fail;
using namespace sheet;

// ---------------------------------------------------------------- общее

// Общие утилиты — sheet_feature_common.hpp.

// ---------------------------------------------------------------- базовый фланец

class SheetBaseFlangeFeature final : public Feature {
public:
    std::string type() const override { return "SheetBaseFlange"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return concat(sheetParameterSpecs(), {{"depth", "20"}}); }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return concat(sheetOptionSpecs(), {{"side", {"left", "right"}}, {"reversed", {"false", "true"}}});
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (!ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "the base flange must be the first body of the part: use an edge flange to extend it");
        BaseFlangeParams p;
        p.sheet = paramsFromContext(ctx);
        p.reversed = ctx.option("reversed") == "true";
        p.thicknessLeft = ctx.option("side") == "left";
        p.depth = ctx.parameter("depth");
        std::string error;
        const SketchResult* sk = sketchResultOf(ctx, "sketch", error);
        if (!sk) return fail(ErrorCode::InvalidInput, error);
        Result<FeatureResult> res = Error{ErrorCode::InvalidInput, "no profile"};
        std::shared_ptr<const NamedShape> naming;
        if (sk->faces && sk->faces->count(ElementKind::Face) > 0) {
            if (sk->faces->count(ElementKind::Face) != 1)
                return fail(ErrorCode::InvalidInput, "a sheet base flange takes one closed region: select a single region of the sketch");
            res = baseFlange(Profile{TopoDS::Face(sk->faces->element(ElementKind::Face, 0)), sk->placement.frame()}, p);
            naming = sk->faces;
        } else {
            auto pts = sketchPolyline(ctx, "sketch");
            if (!pts) return pts.error();
            res = baseFlangeOpen(pts.value(), sk->placement.frame(), p);
        }
        if (!res) return fail(res.error().code, "sheet base flange: " + res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        if (naming) out.namingInputs.push_back(naming);
        tagSheet(out, p.sheet);
        checkGauge(out, p.sheet);
        return out;
    }
};

// ---------------------------------------------------------------- фланец по ребру

class SheetEdgeFlangeFeature final : public Feature {
public:
    std::string type() const override { return "SheetEdgeFlange"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"length", "20"}, {"angle", "90"}, {"radius", "0"}, {"offsetStart", "0"}, {"offsetEnd", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"position", {"materialInside", "materialOutside", "bendOutside"}},
                {"lengthType", {"outerSharp", "innerSharp", "tangent"}},
                {"flip", {"false", "true"}}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        EdgeFlangeParams p;
        p.sheet = sheet.value();
        p.length = ctx.parameter("length");
        p.angle = ctx.parameter("angle") * kDeg;
        p.radius = ctx.parameter("radius");
        p.offsetStart = ctx.parameter("offsetStart");
        p.offsetEnd = ctx.parameter("offsetEnd");
        const std::string& pos = ctx.option("position");
        p.position = pos == "materialOutside" ? FlangePosition::MaterialOutside : pos == "bendOutside" ? FlangePosition::BendOutside
                                                                                                      : FlangePosition::MaterialInside;
        const std::string& lt = ctx.option("lengthType");
        p.lengthType = lt == "innerSharp" ? FlangeLength::InnerVirtualSharp : lt == "tangent" ? FlangeLength::Tangent : FlangeLength::OuterVirtualSharp;
        p.flip = ctx.option("flip") == "true";
        auto out = applyToEdges(ctx, ctx.references("edges"), [&](const TopoDS_Shape& body, const TopoDS_Shape& edge) { return edgeFlange(body, edge, p); });
        if (!out) return out;
        tagSheet(out.value(), sheet.value());
        return out;
    }
};

// ---------------------------------------------------------------- контурный фланец

class SheetContourFlangeFeature final : public Feature {
public:
    std::string type() const override { return "SheetContourFlange"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"gap", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"flip", {"false", "true"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        SketchPlacement placement = SketchPlacement::fromPlane(gp_Pln());
        auto pts = sketchPolyline(ctx, "sketch", &placement);
        if (!pts) return pts.error();
        ContourFlangeParams p;
        p.sheet = sheet.value();
        p.gap = ctx.parameter("gap");
        p.flip = ctx.option("flip") == "true";
        // Профиль относительно первой точки: x — от торца наружу (ось X эскиза), y — от стороны ребра (ось Y).
        const Point2 first = placement.toLocal(pts.value().front());
        for (const gp_Pnt& q : pts.value()) {
            const Point2 l = placement.toLocal(q);
            p.profile.push_back({l.x - first.x, l.y - first.y});
        }
        auto res = contourFlange(ctx.input().shape(), ctx.references("edges"), p);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        tagSheet(out, sheet.value());
        return out;
    }
};

// ---------------------------------------------------------------- подгибка

class SheetHemFeature final : public Feature {
public:
    std::string type() const override { return "SheetHem"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"length", "10"}, {"gap", "0.5"}, {"radius", "2"}, {"angle", "220"}, {"offsetStart", "0"}, {"offsetEnd", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"type", {"closed", "open", "teardrop", "rolled"}}, {"bendOutside", {"false", "true"}}, {"flip", {"false", "true"}}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        HemParams p;
        p.sheet = sheet.value();
        const std::string& t = ctx.option("type");
        p.type = t == "open" ? HemType::Open : t == "teardrop" ? HemType::Teardrop : t == "rolled" ? HemType::Rolled : HemType::Closed;
        p.length = ctx.parameter("length");
        p.gap = ctx.parameter("gap");
        p.radius = ctx.parameter("radius");
        p.angle = ctx.parameter("angle") * kDeg;
        p.offsetStart = ctx.parameter("offsetStart");
        p.offsetEnd = ctx.parameter("offsetEnd");
        p.bendOutside = ctx.option("bendOutside") == "true";
        p.flip = ctx.option("flip") == "true";
        auto out = applyToEdges(ctx, ctx.references("edges"), [&](const TopoDS_Shape& body, const TopoDS_Shape& edge) { return hem(body, edge, p); });
        if (!out) return out;
        tagSheet(out.value(), sheet.value());
        return out;
    }
};

// ---------------------------------------------------------------- гиб по линии и ступенька

class SheetSketchedBendFeature final : public Feature {
public:
    std::string type() const override { return "SheetSketchedBend"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"angle", "90"}, {"radius", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"position", {"centerline", "materialInside", "materialOutside", "bendOutside"}},
                {"flipSide", {"false", "true"}},
                {"flipDirection", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        auto line = sketchLine(ctx, "sketch");
        if (!line) return line.error();
        SketchedBendParams p;
        p.sheet = sheet.value();
        p.angle = ctx.parameter("angle") * kDeg;
        p.radius = ctx.parameter("radius");
        const std::string& pos = ctx.option("position");
        p.position = pos == "materialInside"    ? BendLinePosition::MaterialInside
                     : pos == "materialOutside" ? BendLinePosition::MaterialOutside
                     : pos == "bendOutside"     ? BendLinePosition::BendOutside
                                                : BendLinePosition::Centerline;
        p.flipSide = ctx.option("flipSide") == "true";
        p.flipDirection = ctx.option("flipDirection") == "true";
        auto res = sketchedBend(ctx.input().shape(), TopoDS::Face(ctx.references("face").front()), line.value().first, line.value().second, p);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        tagSheet(out, sheet.value());
        return out;
    }
};

class SheetJogFeature final : public Feature {
public:
    std::string type() const override { return "SheetJog"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"offset", "5"}, {"angle", "90"}, {"radius", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"flipSide", {"false", "true"}}, {"flipDirection", {"false", "true"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        auto line = sketchLine(ctx, "sketch");
        if (!line) return line.error();
        JogParams p;
        p.sheet = sheet.value();
        p.offset = ctx.parameter("offset");
        p.angle = ctx.parameter("angle") * kDeg;
        p.radius = ctx.parameter("radius");
        p.flipSide = ctx.option("flipSide") == "true";
        p.flipDirection = ctx.option("flipDirection") == "true";
        auto res = jog(ctx.input().shape(), TopoDS::Face(ctx.references("face").front()), line.value().first, line.value().second, p);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        tagSheet(out, sheet.value());
        return out;
    }
};

// ---------------------------------------------------------------- вырезы, разгрузки, замыкание угла

class SheetNormalCutFeature final : public Feature {
public:
    std::string type() const override { return "SheetNormalCut"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"fixedFace", ElementKind::Face, false, true}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        std::string error;
        const SketchResult* sk = sketchResultOf(ctx, "sketch", error);
        if (!sk) return fail(ErrorCode::InvalidInput, error);
        if (!sk->faces || sk->faces->count(ElementKind::Face) == 0)
            return fail(ErrorCode::InvalidInput, "sketch '" + ctx.link("sketch")->id + "' has no closed profile");
        auto fixed = fixedFaceOf(ctx);
        if (!fixed) return fail(fixed.error().code, fixed.error().message);
        TopoDS_Shape body = ctx.input().shape();
        fc::History history = fc::newHistory();
        FeatureOutput out;
        for (std::size_t i = 0; i < sk->faces->count(ElementKind::Face); ++i) {
            auto r = normalCut(body, fixed.value(), Profile{TopoDS::Face(sk->faces->element(ElementKind::Face, i)), sk->placement.frame()},
                               sheet.value().thickness);
            if (!r) return fail(r.error().code, "normal cut: " + r.error().message);
            fc::mergeInto(history, r.value().history);
            body = r.value().shape;
            // Неподвижная грань переходит по истории шага для следующего профиля.
            if (!r.value().history.IsNull())
                for (const TopoDS_Shape& m : r.value().history->Modified(fixed.value()))
                    if (m.ShapeType() == TopAbs_FACE) {
                        fixed = TopoDS::Face(m);
                        break;
                    }
            out.warnings.insert(out.warnings.end(), r.value().warnings.begin(), r.value().warnings.end());
        }
        out.shape = body;
        out.history = history;
        out.namingInputs.push_back(sk->faces);
        tagSheet(out, sheet.value());
        return out;
    }
};

class SheetCornerReliefFeature final : public Feature {
public:
    std::string type() const override { return "SheetCornerRelief"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"size", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bendA", ElementKind::Face, false, false}, {"bendB", ElementKind::Face, false, false}, {"fixedFace", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"type", {"circular", "square"}}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        auto fixed = fixedFaceOf(ctx);
        if (!fixed) return fail(fixed.error().code, fixed.error().message);
        SheetAnalysisOptions opt;
        opt.kFactor = sheet.value().kFactor;
        auto res = cornerRelief(ctx.input().shape(), fixed.value(), ctx.references("bendA").front(), ctx.references("bendB").front(),
                                ctx.option("type") == "square" ? CornerReliefType::Square : CornerReliefType::Circular, ctx.parameter("size"), opt);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        tagSheet(out, sheet.value());
        return out;
    }
};

class SheetCloseCornerFeature final : public Feature {
public:
    std::string type() const override { return "SheetCloseCorner"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"gap", "0.5"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"endA", ElementKind::Face, false, false}, {"endB", ElementKind::Face, false, false}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"type", {"gap", "overlap", "butt"}}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        const std::string& t = ctx.option("type");
        auto res = closeCorner(ctx.input().shape(), ctx.references("endA").front(), ctx.references("endB").front(),
                               t == "overlap" ? CornerClosure::Overlap : t == "butt" ? CornerClosure::Butt : CornerClosure::Gap,
                               ctx.parameter("gap"), sheet.value().thickness);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        tagSheet(out, sheet.value());
        return out;
    }
};

// ---------------------------------------------------------------- формующие инструменты

class SheetFormFeature final : public Feature {
public:
    std::string type() const override { return "SheetForm"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"length", "20"}, {"width", "6"}, {"height", "3"}, {"diameter", "10"}, {"angle", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"type", {"dimple", "louver", "extrudedHole", "bead"}}, {"reversed", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        FormParams p;
        const std::string& t = ctx.option("type");
        p.type = t == "louver" ? FormType::Louver : t == "extrudedHole" ? FormType::ExtrudedHole : t == "bead" ? FormType::Bead : FormType::Dimple;
        p.thickness = sheet.value().thickness;
        p.length = ctx.parameter("length");
        p.width = ctx.parameter("width");
        p.height = ctx.parameter("height");
        p.diameter = ctx.parameter("diameter");
        p.angleDeg = ctx.parameter("angle");
        p.reversed = ctx.option("reversed") == "true";
        const TopoDS_Face face = TopoDS::Face(ctx.references("face").front());
        // Центр: первая точка эскиза (одиночная точка или начало первого отрезка), иначе центр грани.
        gp_Pnt center;
        bool haveCenter = false;
        if (const LinkedFeature* sk = ctx.link("sketch"); sk && sk->sketch) {
            const SketchResult& r = *sk->sketch;
            if (!r.standalonePoints.empty()) {
                center = r.placement.toWorld(r.points.at(r.standalonePoints.front()));
                haveCenter = true;
            } else if (!r.points.empty()) {
                center = r.placement.toWorld(r.points.front());
                haveCenter = true;
            }
        }
        if (!haveCenter) {
            GProp_GProps g;
            BRepGProp::SurfaceProperties(face, g);
            center = g.CentreOfMass();
        }
        // Точка эскиза лежит в плоскости эскиза, а не обязательно на грани: проекция на плоскость грани.
        {
            BRepAdaptor_Surface s(face, false);
            if (s.GetType() == GeomAbs_Plane) {
                const gp_Pln pl = s.Plane();
                const gp_Vec n(pl.Axis().Direction());
                center.Translate(n * -gp_Vec(pl.Location(), center).Dot(n));
                // Сторона элемента: плоскость грани стороны A или B; центр — на самой грани.
            }
        }
        auto res = formTool(ctx.input().shape(), face, center, p);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureResult r = std::move(res).value();
        auto roles = std::move(r.roles);
        r.roles.clear();
        FeatureOutput out = outputOf(std::move(r));
        for (auto& [f, role] : roles) out.roles.push_back({f, role, {{"sheet.form", t}}});
        tagSheet(out, sheet.value());
        return out;
    }
};

// ---------------------------------------------------------------- преобразование в листовое

class SheetConvertFeature final : public Feature {
public:
    std::string type() const override { return "SheetConvert"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"kFactor", "KFactor"}, {"reliefWidth", "ReliefWidth"}, {"reliefDepth", "ReliefDepth"}, {"ripGap", "0.5"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"fixedFace", ElementKind::Face, false, true}, {"ripEdges", ElementKind::Edge, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return sheetOptionSpecs(); }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "converting to sheet metal needs a solid body before it");
        auto fixed = fixedFaceOf(ctx);
        if (!fixed) return fail(fixed.error().code, fixed.error().message);
        auto res = convertToSheet(ctx.input().shape(), fixed.value(), ctx.references("ripEdges"), ctx.parameter("ripGap"));
        if (!res) return fail(res.error().code, res.error().message);
        ConvertResult c = std::move(res).value();
        SheetParams p;
        p.thickness = c.thickness;
        p.radius = c.radii.empty() ? 0.0 : *std::min_element(c.radii.begin(), c.radii.end());
        p.kFactor = ctx.parameter("kFactor");
        p.kSource = ctx.option("kSource") == "din6935" ? KFactorSource::Din6935 : KFactorSource::Value;
        const std::string& r = ctx.option("relief");
        p.relief = r == "obround" ? BendReliefType::Obround : r == "tear" ? BendReliefType::Tear : BendReliefType::Rectangular;
        p.reliefWidth = ctx.parameter("reliefWidth");
        p.reliefDepth = ctx.parameter("reliefDepth");
        p.material = ctx.option("material") == "none" ? std::string() : ctx.option("material");
        FeatureOutput out = outputOf(std::move(c.result));
        // Радиус гиба листа берётся из тела; нулевой радиус (острые углы) — по параметру документа.
        if (!(p.radius > 0.0)) p.radius = 1e-3;
        tagSheet(out, p);
        checkGauge(out, p);
        return out;
    }
};

// ---------------------------------------------------------------- развернуть / согнуть

class SheetUnfoldFeature final : public Feature {
public:
    std::string type() const override { return "SheetUnfold"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"fixedFace", ElementKind::Face, false, true}, {"bends", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        auto fixed = fixedFaceOf(ctx);
        if (!fixed) return fail(fixed.error().code, fixed.error().message);
        SheetAnalysisOptions opt;
        opt.bendsToUnfold = ctx.references("bends");
        opt.formFaces = sheetFormFaces(ctx.input());
        opt.dropForms = !opt.formFaces.empty();
        auto flat = unfoldSheetByParams(ctx.input().shape(), fixed.value(), sheet.value(), opt);
        if (!flat) return fail(flat.error().code, flat.error().message);
        FeatureOutput out;
        out.shape = flat.value().shape;
        out.history = flat.value().history;
        out.warnings = flat.value().warnings;
        tagSheet(out, sheet.value(), {{"sheet.unfolded", "1"}});
        // Данные обратного сгибания хранит первая грань.
        for (TopExp_Explorer ex(out.shape, TopAbs_FACE); ex.More(); ex.Next()) {
            auto it = std::find_if(out.attributes.begin(), out.attributes.end(), [&](const auto& a) { return a.first.IsSame(ex.Current()); });
            if (it != out.attributes.end()) it->second.push_back({"sheet.fold", flat.value().foldData});
            break;
        }
        return out;
    }
};

class SheetFoldFeature final : public Feature {
public:
    std::string type() const override { return "SheetFold"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    // Bends to fold: ids of the bend table of the linked unfold ("B1, B3"); empty - all unfolded bends.
    std::vector<OptionSpec> optionSpecs() const override { return {{"bends", {""}, true}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"unfold", {"SheetUnfold"}, false}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        const LinkedFeature* u = ctx.link("unfold");
        if (!u || !u->output) return fail(ErrorCode::InvalidInput, "the linked unfold has no result: it is suppressed, rolled back or failed");
        std::string data;
        for (std::size_t i = 0; i < u->output->count(ElementKind::Face) && data.empty(); ++i)
            for (const auto& kv : u->output->record(ElementKind::Face, i).attributes)
                if (kv.first == "sheet.fold" && !kv.second.empty()) {
                    data = kv.second;
                    break;
                }
        if (data.empty()) return fail(ErrorCode::InvalidInput, "the linked unfold carries no fold data");
        std::vector<std::string> ids;
        {
            std::string token;
            for (char c : ctx.option("bends") + ",") {
                if (c == ',' || c == ';' || c == ' ') {
                    if (!token.empty()) ids.push_back(token);
                    token.clear();
                } else {
                    token += c;
                }
            }
        }
        auto res = foldFlat(ctx.input().shape(), data, ids);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = outputOf(std::move(res).value());
        // sheet.unfolded и sheet.fold унаследованы от развёртки: перекрываются пустыми значениями.
        tagSheet(out, sheet.value(), {{"sheet.unfolded", "0"}, {"sheet.fold", ""}});
        return out;
    }
};

// ---------------------------------------------------------------- без гибов

// Permanently replaces the selected bends by flat material of the developed length (no fold data,
// the body stays an ordinary sheet): the same kernel unfolding of a part of the bends as SheetUnfold,
// but without the unfolded state and without the data for folding back.
class SheetNoBendsFeature final : public Feature {
public:
    std::string type() const override { return "SheetNoBends"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"fixedFace", ElementKind::Face, false, true}, {"bends", ElementKind::Face, true, false}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto sheet = inputSheet(ctx);
        if (!sheet) return sheet.error();
        auto fixed = fixedFaceOf(ctx);
        if (!fixed) return fail(fixed.error().code, fixed.error().message);
        SheetAnalysisOptions opt;
        opt.bendsToUnfold = ctx.references("bends");
        opt.formFaces = sheetFormFaces(ctx.input());
        auto flat = unfoldSheetByParams(ctx.input().shape(), fixed.value(), sheet.value(), opt);
        if (!flat) return fail(flat.error().code, flat.error().message);
        FeatureOutput out;
        out.shape = flat.value().shape;
        out.history = flat.value().history;
        out.warnings = flat.value().warnings;
        tagSheet(out, sheet.value());
        return out;
    }
};

}  // namespace

void addSheetMetalFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("SheetBaseFlange", [] { return std::make_unique<SheetBaseFlangeFeature>(); });
    all.emplace_back("SheetEdgeFlange", [] { return std::make_unique<SheetEdgeFlangeFeature>(); });
    all.emplace_back("SheetContourFlange", [] { return std::make_unique<SheetContourFlangeFeature>(); });
    all.emplace_back("SheetHem", [] { return std::make_unique<SheetHemFeature>(); });
    all.emplace_back("SheetSketchedBend", [] { return std::make_unique<SheetSketchedBendFeature>(); });
    all.emplace_back("SheetJog", [] { return std::make_unique<SheetJogFeature>(); });
    all.emplace_back("SheetNormalCut", [] { return std::make_unique<SheetNormalCutFeature>(); });
    all.emplace_back("SheetCornerRelief", [] { return std::make_unique<SheetCornerReliefFeature>(); });
    all.emplace_back("SheetCloseCorner", [] { return std::make_unique<SheetCloseCornerFeature>(); });
    all.emplace_back("SheetForm", [] { return std::make_unique<SheetFormFeature>(); });
    all.emplace_back("SheetConvert", [] { return std::make_unique<SheetConvertFeature>(); });
    all.emplace_back("SheetUnfold", [] { return std::make_unique<SheetUnfoldFeature>(); });
    all.emplace_back("SheetFold", [] { return std::make_unique<SheetFoldFeature>(); });
    all.emplace_back("SheetNoBends", [] { return std::make_unique<SheetNoBendsFeature>(); });
    addSheetTabFeatures(all);
    addSheetCornerFeatures(all);
}

}  // namespace features

// ---------------------------------------------------------------- плоский шаблон документа

Result<DocumentFlatPattern> documentFlatPattern(const PartDocument& document, const std::optional<TopoReference>& fixedFace) {
    using R = Result<DocumentFlatPattern>;
    const NamedShape shape = document.finalShape();
    if (shape.isNull()) return R::failure(ErrorCode::InvalidInput, "the part has no body");
    auto params = sheetParamsOf(shape);
    if (!params) return params.error();
    std::optional<TopoReference> ref = fixedFace;
    if (!ref && document.sheetMetal() && document.sheetMetal()->flatFixedFace) ref = document.sheetMetal()->flatFixedFace;
    TopoDS_Face fixed;
    DocumentFlatPattern out;
    if (ref) {
        Resolution res = resolveReference(*ref, shape);
        if (res.method == ResolveMethod::Broken || res.indices.empty())
            return R::failure(ErrorCode::InvalidInput, "the fixed face of the flat pattern is lost: " + res.detail);
        fixed = TopoDS::Face(shape.element(ElementKind::Face, res.indices.front()));
        out.fixedFace = res.names.empty() ? ref->name : res.names.front();
    } else {
        auto d = defaultFixedFace(shape.shape());
        if (!d) return d.error();
        fixed = d.value();
        if (auto idx = shape.indexOf(ElementKind::Face, fixed)) out.fixedFace = shape.record(ElementKind::Face, *idx).name;
    }
    SheetAnalysisOptions opt;
    opt.formFaces = sheetFormFaces(shape);
    opt.dropForms = !opt.formFaces.empty();
    auto flat = unfoldSheetByParams(shape.shape(), fixed, params.value(), opt);
    if (!flat) return flat.error();
    out.pattern = std::move(flat).value();
    out.params = params.value();
    return out;
}

}  // namespace bendcore::modeling
