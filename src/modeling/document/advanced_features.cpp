// Operations of the part document, phase 2 (docs/modeling/PART_DOCUMENT.md, section "Операции"):
// Sweep, Loft, Rib, ThreadedHole and the multibody nodes BodyBoolean, DeleteBody,
// BodyLinearPattern, BodyCircularPattern, BodyMirror.

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/modeling/boundary.hpp>
#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/gear.hpp>
#include <bendcore/modeling/pattern_level2.hpp>
#include <bendcore/modeling/reference_geometry.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::modeling {

namespace features {

namespace {

using detail::fail;
using detail::num;
namespace fc = ::bendcore::modeling::detail;

constexpr double kDeg = M_PI / 180.0;

std::vector<OptionSpec> withMode(std::vector<OptionSpec> specs) {
    specs.insert(specs.begin(), OptionSpec{"mode", {"boss", "cut", "newBody"}});
    return specs;
}

FeatureMode modeOf(const FeatureContext& ctx) { return featureModeFromString(ctx.option("mode")).value_or(FeatureMode::Boss); }

const SketchResult* sketchOf(const FeatureContext& ctx, const char* slot, std::string& error) {
    const LinkedFeature* sk = ctx.link(slot);
    if (!sk || !sk->sketch) {
        error = std::string("link '") + slot + "' must name a sketch";
        return nullptr;
    }
    return sk->sketch.get();
}

// Faces of the selected regions of a closed-contour sketch.
Result<std::vector<TopoDS_Face>> regionFaces(const FeatureContext& ctx, const char* slot) {
    using R = Result<std::vector<TopoDS_Face>>;
    std::string error;
    const SketchResult* sk = sketchOf(ctx, slot, error);
    if (!sk) return R::failure(ErrorCode::InvalidInput, error);
    if (!sk->faces) return R::failure(ErrorCode::InvalidInput, "sketch '" + ctx.link(slot)->id + "' has no closed profile");
    std::vector<TopoDS_Face> out;
    for (std::size_t i = 0; i < sk->faces->count(ElementKind::Face); ++i)
        out.push_back(TopoDS::Face(sk->faces->element(ElementKind::Face, i)));
    return out;
}

// Path of an open- or closed-contour sketch, with the element names of its edges
// ("<sketch>:E<id>") for the naming of the elements generated from them.
struct NamedPath {
    SketchPath path;
    std::shared_ptr<const NamedShape> named;
};

Result<NamedPath> pathOf(const FeatureContext& ctx, const char* slot) {
    using R = Result<NamedPath>;
    std::string error;
    const SketchResult* sk = sketchOf(ctx, slot, error);
    if (!sk) return R::failure(ErrorCode::InvalidInput, error);
    double scale = 1.0;
    for (const auto& p : sk->points) scale = std::max({scale, std::abs(p.x), std::abs(p.y)});
    auto path = buildSketchPath(sk->placement, sk->curves, ProfileOptions{1e-6 * scale});
    if (!path) return R::failure(path.error().code, "sketch '" + ctx.link(slot)->id + "': " + path.error().message);
    NamingRequest req;
    req.featureId = ctx.link(slot)->id;
    req.result = path.value().wire;
    for (std::size_t k = 0; k < path.value().edges.size(); ++k)
        req.roles.push_back({path.value().edges[k], "E" + std::to_string(path.value().entities[k])});
    auto named = buildNamedShape(req);
    if (!named) return named.error();
    return NamedPath{std::move(path).value(), std::make_shared<const NamedShape>(std::move(named).value())};
}

// Path: a sketch (link) or a chain of model edges (references).
Result<TopoDS_Wire> pathFromChoice(const FeatureContext& ctx, const std::string& choice, const char* link,
                                   const char* edgesSlot, std::vector<std::shared_ptr<const NamedShape>>& names) {
    if (choice == "edges") {
        const auto& edges = ctx.references(edgesSlot);
        if (edges.empty()) return Error{ErrorCode::InvalidInput, std::string("reference slot '") + edgesSlot + "' is empty"};
        return chainEdges(edges);
    }
    if (choice == "curve") {
        // The curve link has the name of the sketch link with "Curve" instead of "Sketch".
        std::string curveLink = link;
        const auto at = curveLink.rfind("Sketch");
        if (at != std::string::npos) curveLink.replace(at, 6, "Curve");
        auto shape = linkedCurveShape(ctx, curveLink.c_str());
        if (!shape) return shape.error();
        return singleWire(shape.value());
    }
    auto p = pathOf(ctx, link);
    if (!p) return p.error();
    names.push_back(p.value().named);
    return p.value().path.wire;
}

FeatureOutput outputOf(FeatureResult r, std::optional<FeatureMode> mode) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    out.tool = std::move(r.tool);
    out.toolMode = mode;
    for (auto& [element, role] : r.roles) out.roles.push_back({element, role, {}});
    return out;
}

// ---------------------------------------------------------------- sweep

class SweepFeature final : public Feature {
public:
    std::string type() const override { return "Sweep"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"thickness", "1"}, {"twistAngle", "0"}, {"twistLength", "100"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"pathEdges", ElementKind::Edge, true, true},
                {"guideEdges", ElementKind::Edge, true, true},
                {"supportFace", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return withMode({{"path", {"sketch", "edges", "curve"}},
                         {"orientation", {"correctedFrenet", "frenet", "fixed", "binormal", "guide", "support"}},
                         {"binormal", {"Z", "X", "Y", "axis"}},
                         {"guide", {"sketch", "edges", "curve"}},
                         {"thin", {"none", "inside", "outside"}},
                         {"twist", {"none", "perLength", "total"}},
                         {"result", {"solid", "surface"}},
                         {"caps", {"false", "true"}}});
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"sketch", {"Sketch"}, false},
                {"pathSketch", {"Sketch"}, true},
                {"guideSketch", {"Sketch"}, true},
                {"pathCurve", curveLinkTypes(), true},
                {"guideCurve", curveLinkTypes(), true}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        SweepParams p;
        p.mode = modeOf(ctx);
        const std::string& o = ctx.option("orientation");
        p.orientation = o == "frenet"     ? SweepOrientation::Frenet
                        : o == "fixed"    ? SweepOrientation::Fixed
                        : o == "binormal" ? SweepOrientation::Binormal
                        : o == "guide"    ? SweepOrientation::Guide
                        : o == "support"  ? SweepOrientation::Support
                                          : SweepOrientation::CorrectedFrenet;
        const std::string& b = ctx.option("binormal");
        p.binormal = b == "X" ? gp::DX() : b == "Y" ? gp::DY() : gp::DZ();
        if (b == "axis" && p.orientation == SweepOrientation::Binormal) {
            // The axis of a helix or a spring path: the section does not turn about the tangent.
            const LinkedFeature* pc = ctx.link("pathCurve");
            if (ctx.option("path") != "curve" || !pc || !pc->curve || !pc->curve->axis)
                return fail(ErrorCode::InvalidInput, "binormal 'axis' needs the path 'curve' with a helix (link 'pathCurve')");
            p.binormal = pc->curve->axis->Direction();
        }
        if (ctx.option("thin") != "none")
            p.thin = ThinWall{ctx.parameter("thickness"), ctx.option("thin") == "outside" ? ThinSide::Outside : ThinSide::Inside};
        std::vector<std::shared_ptr<const NamedShape>> extraNames;
        auto path = pathFromChoice(ctx, ctx.option("path"), "pathSketch", "pathEdges", extraNames);
        if (!path) return fail(path.error().code, "sweep path: " + path.error().message);
        if (p.orientation == SweepOrientation::Support) {
            const auto& f = ctx.references("supportFace");
            if (f.size() != 1) return fail(ErrorCode::InvalidInput, "support orientation needs one 'supportFace' reference");
            p.support = TopoDS::Face(f.front());
        }
        if (ctx.option("twist") != "none") {
            const double angle = ctx.parameter("twistAngle") * M_PI / 180.0;
            double length = ctx.parameter("twistLength");
            if (ctx.option("twist") == "total") {
                // The angle is given for the whole path: the length of the path wire.
                GProp_GProps props;
                BRepGProp::LinearProperties(path.value(), props);
                length = props.Mass();
            }
            p.twist = SweepTwist{angle, length};
        }
        if (p.orientation == SweepOrientation::Guide) {
            std::vector<std::shared_ptr<const NamedShape>> unused;
            auto guide = pathFromChoice(ctx, ctx.option("guide"), "guideSketch", "guideEdges", unused);
            if (!guide) return fail(guide.error().code, "sweep guide: " + guide.error().message);
            p.guide = guide.value();
        }
        if (ctx.option("result") == "surface") {
            const TopoDS_Wire pathWire = path.value();
            const bool caps = ctx.option("caps") == "true";
            auto out = surfaceThroughContours(ctx, "sketch", "sweep surface", [&](const SurfaceContour& c, const TopoDS_Shape& body) {
                return sweepSurface(c, pathWire, body, p, caps);
            });
            if (out) for (auto& n : extraNames) out.value().namingInputs.push_back(std::move(n));
            return out;
        }
        auto faces = regionFaces(ctx, "sketch");
        if (!faces) return faces.error();
        const LinkedFeature* sk = ctx.link("sketch");
        TopoDS_Shape body = ctx.input().shape();
        fc::History history = fc::newHistory();
        std::vector<TopoDS_Shape> tools;
        FeatureOutput out;
        for (std::size_t i = 0; i < faces.value().size(); ++i) {
            auto step = sweep(Profile{faces.value()[i], sk->sketch->placement.frame()}, path.value(), body, p);
            if (!step) {
                std::string where = faces.value().size() > 1 ? " (region " + std::to_string(i + 1) + ")" : "";
                return fail(step.error().code, "sweep" + where + ": " + step.error().message);
            }
            fc::mergeInto(history, step.value().history);
            body = step.value().shape;
            tools.push_back(step.value().tool);
            out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
        }
        out.shape = body;
        out.history = history;
        out.tool = makeCompound(tools);
        out.toolMode = p.mode;
        out.namingInputs.push_back(sk->sketch->faces);
        return out;
    }
};

// ---------------------------------------------------------------- loft

constexpr int kMaxSections = 8;

constexpr int kMaxGuides = 6;

// One curve of level 2 (guide, centre line): a sketch (link) or a chain of model edges (references);
// nullopt in the result: the slot is empty. namingInputs receives the named path of a sketch.
Result<std::optional<TopoDS_Wire>> optionalCurve(const FeatureContext& ctx, const std::string& source, const std::string& link,
                                                 const std::string& edges, std::vector<std::shared_ptr<const NamedShape>>& names) {
    using R = Result<std::optional<TopoDS_Wire>>;
    if (source == "curve") {
        // The curve link: "guide<i>" -> "guideCurve<i>", "centerSketch" -> "centerCurve".
        std::string curveLink = link;
        const auto at = curveLink.rfind("Sketch");
        if (at != std::string::npos) curveLink.replace(at, 6, "Curve");
        else if (curveLink.rfind("guide", 0) == 0) curveLink = "guideCurve" + curveLink.substr(5);
        if (!ctx.link(curveLink)) return std::optional<TopoDS_Wire>();
        auto shape = linkedCurveShape(ctx, curveLink.c_str());
        if (!shape) return R::failure(shape.error().code, shape.error().message);
        auto w = singleWire(shape.value());
        if (!w) return R::failure(w.error().code, w.error().message);
        return std::optional<TopoDS_Wire>(w.value());
    }
    if (source == "edges") {
        const auto& refs = ctx.references(edges);
        if (refs.empty()) return std::optional<TopoDS_Wire>();
        auto w = chainEdges(refs);
        if (!w) return R::failure(w.error().code, w.error().message);
        return std::optional<TopoDS_Wire>(w.value());
    }
    if (!ctx.link(link)) return std::optional<TopoDS_Wire>();
    auto p = pathOf(ctx, link.c_str());
    if (!p) return R::failure(p.error().code, p.error().message);
    names.push_back(p.value().named);
    return std::optional<TopoDS_Wire>(p.value().path.wire);
}

LoftEndType endTypeOf(const std::string& v) {
    return v == "normal" ? LoftEndType::NormalToProfile
           : v == "tangentFace" ? LoftEndType::TangentToFace
           : v == "curvatureFace" ? LoftEndType::CurvatureToFace
                              : LoftEndType::None;
}

class LoftFeature final : public Feature {
public:
    std::string type() const override { return "Loft"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"startWeight", "1"}, {"endWeight", "1"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        std::vector<ReferenceSlot> slots;
        for (int i = 1; i <= kMaxGuides; ++i) slots.push_back({"guideEdges" + std::to_string(i), ElementKind::Edge, true, true});
        slots.push_back({"centerEdges", ElementKind::Edge, true, true});
        slots.push_back({"startSupport", ElementKind::Face, false, true});
        slots.push_back({"endSupport", ElementKind::Face, false, true});
        return slots;
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return withMode({{"surface", {"smooth", "ruled"}},
                         {"closed", {"false", "true"}},
                         {"guides", {"sketch", "edges", "curve"}},
                         {"centerline", {"none", "sketch", "edges", "curve"}},
                         {"startCondition", {"none", "normal", "tangentFace", "curvatureFace"}},
                         {"endCondition", {"none", "normal", "tangentFace", "curvatureFace"}},
                         {"result", {"solid", "surface"}},
                         {"caps", {"false", "true"}}});
    }
    std::vector<LinkSlot> linkSlots() const override {
        std::vector<LinkSlot> slots;
        for (int i = 1; i <= kMaxSections; ++i) slots.push_back({"section" + std::to_string(i), {"Sketch"}, i > 2});
        for (int i = 1; i <= kMaxGuides; ++i) slots.push_back({"guide" + std::to_string(i), {"Sketch"}, true});
        slots.push_back({"centerSketch", {"Sketch"}, true});
        for (int i = 1; i <= kMaxGuides; ++i) slots.push_back({"guideCurve" + std::to_string(i), curveLinkTypes(), true});
        slots.push_back({"centerCurve", curveLinkTypes(), true});
        return slots;
    }
    // Pairs "section, vertex" (both from 1): the vertices of the contours matched in the order of the rows.
    std::vector<TableSpec> tableSpecs() const override { return {{"sync", {"section", "vertex"}, false, 256}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        LoftParams p;
        p.mode = modeOf(ctx);
        p.ruled = ctx.option("surface") == "ruled";
        p.closed = ctx.option("closed") == "true";
        if (ctx.option("result") == "surface") {
            // A surface through open or closed contours: the sections, ruled or smooth, closed or open.
            bool level2 = ctx.option("centerline") != "none" || ctx.option("startCondition") != "none" ||
                          ctx.option("endCondition") != "none" || !ctx.table("sync").rows.empty();
            for (int i = 1; i <= kMaxGuides; ++i)
                level2 = level2 || ctx.link("guide" + std::to_string(i)) || !ctx.references("guideEdges" + std::to_string(i)).empty();
            if (level2)
                return fail(ErrorCode::Unsupported, "a loft surface has no guides, centre line, end conditions or synchronisation: use the boundary surface");
            std::vector<SurfaceContour> contours;
            std::vector<std::shared_ptr<const NamedShape>> names;
            bool gap2 = false;
            for (int i = 1; i <= kMaxSections; ++i) {
                const std::string slot = "section" + std::to_string(i);
                if (!ctx.link(slot)) {
                    gap2 = true;
                    continue;
                }
                if (gap2) return fail(ErrorCode::InvalidInput, "loft sections must be consecutive: '" + slot + "' follows an empty slot");
                auto c = surfaceContoursOf(ctx, slot.c_str(), names);
                if (!c) return fail(c.error().code, "loft surface: " + c.error().message);
                if (c.value().size() != 1)
                    return fail(ErrorCode::InvalidInput, "loft section '" + ctx.link(slot)->id + "' must have exactly one region, has " +
                                                             std::to_string(c.value().size()));
                contours.push_back(std::move(c.value().front()));
            }
            auto res = loftSurface(contours, ctx.input().shape(), p, ctx.option("caps") == "true");
            if (!res) return fail(res.error().code, "loft surface: " + res.error().message);
            FeatureOutput r = surfaceOutput(std::move(res).value());
            r.namingInputs = std::move(names);
            return r;
        }
        std::vector<Profile> sections;
        FeatureOutput out;
        bool gap = false;
        for (int i = 1; i <= kMaxSections; ++i) {
            const std::string slot = "section" + std::to_string(i);
            const LinkedFeature* sk = ctx.link(slot);
            if (!sk) {
                gap = true;
                continue;
            }
            if (gap) return fail(ErrorCode::InvalidInput, "loft sections must be consecutive: '" + slot + "' follows an empty slot");
            auto faces = regionFaces(ctx, slot.c_str());
            if (!faces) return faces.error();
            if (faces.value().size() != 1)
                return fail(ErrorCode::InvalidInput, "loft section '" + sk->id + "' must have exactly one region, has " +
                                                         std::to_string(faces.value().size()));
            sections.push_back(Profile{faces.value().front(), sk->sketch->placement.frame()});
            out.namingInputs.push_back(sk->sketch->faces);
        }
        std::vector<std::shared_ptr<const NamedShape>> curveNames;
        for (int i = 1; i <= kMaxGuides; ++i) {
            auto g = optionalCurve(ctx, ctx.option("guides"), "guide" + std::to_string(i), "guideEdges" + std::to_string(i), curveNames);
            if (!g) return fail(g.error().code, "loft guide " + std::to_string(i) + ": " + g.error().message);
            if (g.value()) p.guides.push_back(*g.value());
        }
        if (ctx.option("centerline") != "none") {
            auto c = optionalCurve(ctx, ctx.option("centerline"), "centerSketch", "centerEdges", curveNames);
            if (!c) return fail(c.error().code, "loft centre line: " + c.error().message);
            if (!c.value()) return fail(ErrorCode::InvalidInput, "loft centre line is chosen but its sketch or edges are not given");
            p.centerline = *c.value();
        }
        for (const char* which : {"start", "end"}) {
            LoftEnd& e = std::string(which) == "start" ? p.start : p.end;
            e.type = endTypeOf(ctx.option(std::string(which) + "Condition"));
            if (e.type == LoftEndType::None) continue;
            e.weight = ctx.parameter(std::string(which) + "Weight");
            if (e.type != LoftEndType::NormalToProfile) {
                const auto& f = ctx.references(std::string(which) + "Support");
                if (f.size() != 1)
                    return fail(ErrorCode::InvalidInput, std::string("loft ") + which + " condition needs one face in reference slot '" + which + "Support'");
                e.face = TopoDS::Face(f.front());
            }
        }
        const EvaluatedTable& sync = ctx.table("sync");
        if (!sync.rows.empty()) {
            std::vector<std::vector<int>> perSection(sections.size());
            for (std::size_t r = 0; r < sync.rows.size(); ++r) {
                const auto& row = sync.rows[r];
                if (row.size() < 2 || !row[0] || !row[1]) continue;
                const double sec = *row[0], vx = *row[1];
                if (std::abs(sec - std::round(sec)) > 1e-9 || std::abs(vx - std::round(vx)) > 1e-9 || sec < 1 || vx < 1 ||
                    sec > static_cast<double>(sections.size()))
                    return fail(ErrorCode::InvalidInput, "loft sync table, row " + std::to_string(r + 1) +
                                                             ": section and vertex are whole numbers from 1, the section is at most " +
                                                             std::to_string(sections.size()));
                perSection[static_cast<std::size_t>(std::llround(sec)) - 1].push_back(static_cast<int>(std::llround(vx)) - 1);
            }
            bool any = false;
            for (const auto& v : perSection) any = any || !v.empty();
            if (any) {
                for (std::size_t i = 0; i < perSection.size(); ++i)
                    if (perSection[i].empty())
                        return fail(ErrorCode::InvalidInput, "loft sync table has no rows for section " + std::to_string(i + 1));
                p.syncPoints = std::move(perSection);
            }
        }
        auto res = loft(sections, ctx.input().shape(), p);
        if (!res) return fail(res.error().code, "loft: " + res.error().message);
        FeatureOutput r = outputOf(std::move(res).value(), p.mode);
        r.namingInputs = std::move(out.namingInputs);
        for (auto& n : curveNames) r.namingInputs.push_back(std::move(n));
        return r;
    }
};

// ---------------------------------------------------------------- boundary

constexpr int kMaxBoundaryCurves = 8;

// Boundary surface or solid: curves in two directions (a network) or a closed loop of curves with
// conditions to the adjacent faces (docs/modeling/LOFT_BOUNDARY.md).
class BoundaryFeature final : public Feature {
public:
    std::string type() const override { return "Boundary"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        std::vector<ReferenceSlot> slots;
        for (int i = 1; i <= kMaxBoundaryCurves; ++i) {
            slots.push_back({"curve" + std::to_string(i) + "Edges", ElementKind::Edge, true, true});
            slots.push_back({"curve" + std::to_string(i) + "Face", ElementKind::Face, false, true});
        }
        return slots;
    }
    std::vector<OptionSpec> optionSpecs() const override {
        std::vector<OptionSpec> specs = {{"boundaryLayout", {"network", "loop"}}, {"result", {"surface", "solid"}}};
        for (int i = 1; i <= kMaxBoundaryCurves; ++i) {
            const std::string c = "curve" + std::to_string(i);
            specs.push_back({c + "Source", {"sketch", "edges"}});
            specs.push_back({c + "Direction", {"1", "2"}});
            specs.push_back({c + "Continuity", {"G0", "G1", "G2"}});
        }
        return withMode(std::move(specs));
    }
    std::vector<LinkSlot> linkSlots() const override {
        std::vector<LinkSlot> slots;
        for (int i = 1; i <= kMaxBoundaryCurves; ++i) slots.push_back({"curve" + std::to_string(i), {"Sketch"}, true});
        return slots;
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        BoundaryParams p;
        p.layout = ctx.option("boundaryLayout") == "loop" ? BoundaryLayout::Loop : BoundaryLayout::Network;
        const bool solid = ctx.option("result") == "solid";
        p.result = solid ? BoundaryResult::Solid : BoundaryResult::Surface;
        p.mode = modeOf(ctx);
        std::vector<std::shared_ptr<const NamedShape>> names;
        for (int i = 1; i <= kMaxBoundaryCurves; ++i) {
            const std::string c = "curve" + std::to_string(i);
            auto w = optionalCurve(ctx, ctx.option(c + "Source"), c, c + "Edges", names);
            if (!w) return fail(w.error().code, "boundary curve " + std::to_string(i) + ": " + w.error().message);
            if (!w.value()) continue;
            BoundaryCurve bc;
            bc.curve = *w.value();
            const std::string& cont = ctx.option(c + "Continuity");
            bc.continuity = cont == "G1" ? BoundaryContinuity::G1 : cont == "G2" ? BoundaryContinuity::G2 : BoundaryContinuity::G0;
            if (bc.continuity != BoundaryContinuity::G0) {
                const auto& f = ctx.references(c + "Face");
                if (f.size() != 1)
                    return fail(ErrorCode::InvalidInput, "boundary curve " + std::to_string(i) + " has a " + cont + " condition: choose one face in '" + c + "Face'");
                bc.support = TopoDS::Face(f.front());
            }
            (ctx.option(c + "Direction") == "2" ? p.dir2 : p.dir1).push_back(std::move(bc));
        }
        if (p.dir1.empty()) return fail(ErrorCode::InvalidInput, "boundary has no curves: give sketches or edges");
        auto res = boundary(ctx.input().shape(), p);
        if (!res) return fail(res.error().code, "boundary: " + res.error().message);
        FeatureOutput out = outputOf(std::move(res).value(), solid ? std::optional<FeatureMode>(p.mode) : std::nullopt);
        if (!solid) {
            out.tool = TopoDS_Shape();
            out.surface = true;
        }
        for (auto& n : names) out.namingInputs.push_back(std::move(n));
        return out;
    }
};

// ---------------------------------------------------------------- rib

class RibFeature final : public Feature {
public:
    std::string type() const override { return "Rib"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"thickness", "2"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"direction", {"parallel", "perpendicular"}},
                {"side", {"symmetric", "first", "second"}},
                {"flip", {"auto", "false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "rib needs an existing body");
        auto path = pathOf(ctx, "sketch");
        if (!path) return path.error();
        if (path.value().path.closed) return fail(ErrorCode::InvalidInput, "rib contour must be open");
        RibParams p;
        p.thickness = ctx.parameter("thickness");
        p.direction = ctx.option("direction") == "perpendicular" ? RibDirection::PerpendicularToSketch
                                                                 : RibDirection::ParallelToSketch;
        const std::string& side = ctx.option("side");
        p.side = side == "first" ? RibThickness::FirstSide : side == "second" ? RibThickness::SecondSide : RibThickness::Symmetric;
        if (ctx.option("flip") != "auto") p.flip = ctx.option("flip") == "true";
        const SketchResult* sk = ctx.link("sketch")->sketch.get();
        auto res = rib(path.value().path.wire, sk->placement.frame(), ctx.input().shape(), p);
        if (!res) return fail(res.error().code, "rib: " + res.error().message);
        // Wall.E<k> (k — edge of the contour in traversal order) -> Wall.E<entity id>.
        for (auto& [element, role] : res.value().roles) {
            if (role.rfind("Wall.E", 0) != 0) continue;
            const std::size_t dot = role.find('.', 6);
            const std::size_t k = static_cast<std::size_t>(std::stoul(role.substr(6, dot - 6)));
            if (k >= 1 && k <= path.value().path.entities.size())
                role = "Wall.E" + std::to_string(path.value().path.entities[k - 1]) + role.substr(dot);
        }
        FeatureOutput out = outputOf(std::move(res).value(), FeatureMode::Boss);
        out.namingInputs.push_back(path.value().named);
        return out;
    }
};

// ---------------------------------------------------------------- threaded hole

class ThreadedHoleFeature final : public Feature {
public:
    std::string type() const override { return "ThreadedHole"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"nominal", "10"},   {"pitch", "0"}, {"threadLength", "10"}, {"drillDepth", "0"},
                {"drillDiameter", "0"}, {"x", "0"},  {"y", "0"},             {"z", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"end", {"blind", "through"}}, {"hand", {"right", "left"}}, {"drillPoint", {"true", "false"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "threaded hole needs an existing body");
        ThreadedHoleParams p;
        const double pitch = ctx.parameter("pitch");
        auto thread = pitch == 0.0 ? metricCoarse(ctx.parameter("nominal")) : metricThread(ctx.parameter("nominal"), pitch);
        if (!thread) return thread.error();
        p.thread = thread.value();
        p.hand = ctx.option("hand") == "left" ? ThreadHand::Left : ThreadHand::Right;
        p.end = ctx.option("end") == "through" ? ThreadEnd::Through : ThreadEnd::Blind;
        p.threadLength = ctx.parameter("threadLength");
        p.drillDepth = ctx.parameter("drillDepth");
        if (ctx.parameter("drillDiameter") != 0.0) p.drillDiameter = ctx.parameter("drillDiameter");
        p.drillPoint = ctx.option("drillPoint") == "true";

        TopoDS_Face face = TopoDS::Face(ctx.references("face").front());
        auto pln = planeOfFace(face);
        if (!pln) return pln.error();
        std::vector<gp_Pnt> centers;
        if (const LinkedFeature* sk = ctx.link("sketch")) {
            if (!sk->sketch) return fail(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
            for (std::size_t k : sk->sketch->standalonePoints) centers.push_back(sk->sketch->placement.toWorld(sk->sketch->points[k]));
            if (centers.empty())
                return fail(ErrorCode::InvalidInput, "sketch '" + sk->id + "' has no standalone points for hole centres");
        } else {
            centers.push_back(pointProjectedOnPlane(gp_Pnt(ctx.parameter("x"), ctx.parameter("y"), ctx.parameter("z")), pln.value()));
        }
        TopoDS_Shape body = ctx.input().shape();
        fc::History history = fc::newHistory();
        std::vector<TopoDS_Shape> tools;
        FeatureOutput out;
        for (std::size_t k = 0; k < centers.size(); ++k) {
            auto step = threadedHole(body, face, centers[k], p);
            if (!step) {
                std::string where = centers.size() > 1 ? " #" + std::to_string(k + 1) : "";
                return fail(step.error().code, "threaded hole" + where + ": " + step.error().message);
            }
            const std::string prefix = centers.size() > 1 ? "H" + std::to_string(k + 1) + "." : "";
            const ThreadSpec& spec = step.value().threads.front().thread;
            // Roles on the drill tool faces; the history carries them to the result.
            for (TopExp_Explorer ex(step.value().tool, TopAbs_FACE); ex.More(); ex.Next()) {
                BRepAdaptor_Surface s(TopoDS::Face(ex.Current()), false);
                GProp_GProps g;
                BRepGProp::SurfaceProperties(ex.Current(), g);
                const double along = gp_Vec(centers[k], g.CentreOfMass()).Dot(gp_Vec(spec.direction));
                if (s.GetType() == GeomAbs_Cylinder) {
                    out.roles.push_back({ex.Current(), prefix + "Wall", threadAttributes(spec)});
                } else if (s.GetType() == GeomAbs_Cone) {
                    out.roles.push_back({ex.Current(), prefix + "Tip", {}});
                } else {
                    out.roles.push_back({ex.Current(), prefix + (std::abs(along) < 1e-7 ? "Top" : "Bottom"), {}});
                }
            }
            const auto& mods = step.value().history->Modified(face);
            if (!mods.IsEmpty()) {
                if (mods.Extent() != 1) return fail(ErrorCode::OperationFailed, "hole face was split by hole #" + std::to_string(k + 1));
                face = TopoDS::Face(mods.First());
            }
            fc::mergeInto(history, step.value().history);
            body = step.value().shape;
            tools.push_back(step.value().tool);
            out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
        }
        out.shape = body;
        out.history = history;
        out.tool = makeCompound(tools);
        out.toolMode = FeatureMode::Cut;
        return out;
    }
};

// ---------------------------------------------------------------- gear teeth

class GearTeethFeature final : public Feature {
public:
    std::string type() const override { return "GearTeeth"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"module", "2"}, {"teeth", "20"}, {"shift", "0"}, {"width", "0"},
                {"helix", "0"},  {"offset", "0"}, {"angle", "0"}, {"chamfer", "0.5"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"face", ElementKind::Face, false, true}, {"axisEdge", ElementKind::Edge, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"mode", {"cut", "boss", "newBody"}},
                {"axis", {"face", "X", "Y", "Z", "edge", "datum"}},
                {"hand", {"right", "left"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"axis", {"DatumAxis"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        GearParams p;
        p.mode = modeOf(ctx);
        GearSpec& s = p.spec;
        s.module = ctx.parameter("module");
        const double teeth = ctx.parameter("teeth");
        if (!(std::isfinite(teeth) && teeth == std::floor(teeth) && teeth >= 3 && teeth <= 1000))
            return fail(ErrorCode::InvalidInput, "number of teeth must be an integer in [3, 1000]");
        s.teeth = static_cast<int>(teeth);
        s.shift = ctx.parameter("shift");
        s.helix = ctx.parameter("helix") * kDeg;
        p.chamfer = ctx.parameter("chamfer");  // фаска зубьев на торцах, в долях модуля
        s.hand = ctx.option("hand") == "left" ? GearHand::Left : GearHand::Right;
        const std::string& axisChoice = ctx.option("axis");
        auto ax = axisFromOption(ctx, axisChoice, "face", "axisEdge", "axis");
        if (!ax) return ax.error();
        const gp_Dir dir = ax.value().Direction();
        const double offset = ctx.parameter("offset");
        double width = ctx.parameter("width");
        gp_Pnt origin = ax.value().Location().Translated(gp_Vec(dir) * offset);
        if (axisChoice == "face") {
            // Венец на цилиндрической грани заготовки: начало — торец грани с меньшей координатой
            // вдоль оси, ширина по умолчанию — длина грани.
            double lo = 1e300, hi = -1e300;
            for (TopExp_Explorer vx(ctx.references("face").front(), TopAbs_VERTEX); vx.More(); vx.Next()) {
                const double a = gp_Vec(ax.value().Location(), BRep_Tool::Pnt(TopoDS::Vertex(vx.Current()))).Dot(gp_Vec(dir));
                lo = std::min(lo, a);
                hi = std::max(hi, a);
            }
            if (hi <= lo) return fail(ErrorCode::InvalidInput, "gear: the face has no extent along its axis");
            origin = ax.value().Location().Translated(gp_Vec(dir) * (lo + offset));
            if (width == 0.0) width = hi - lo - offset;
        }
        if (!(width > 0.0)) return fail(ErrorCode::InvalidInput, "gear face width must be > 0");
        s.width = width;
        const gp_Ax2 base(origin, dir);
        gp_Dir xdir = base.XDirection();
        xdir.Rotate(gp_Ax1(origin, dir), ctx.parameter("angle") * kDeg);
        s.axis = gp_Ax3(origin, dir, xdir);
        if (p.mode == FeatureMode::Cut && ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "gear cut needs a blank body");
        auto res = gearTeeth(ctx.input().isNull() ? TopoDS_Shape() : ctx.input().shape(), p);
        if (!res) return res.error();
        const auto attrs = gearAttributes(s);
        FeatureResult r = std::move(res).value();
        auto roles = std::move(r.roles);
        r.roles.clear();
        FeatureOutput out = outputOf(std::move(r), p.mode);
        for (auto& [face, role] : roles) out.roles.push_back({face, role, attrs});
        return out;
    }
};

// ---------------------------------------------------------------- bodies

class BodyBooleanFeature final : public Feature {
public:
    std::string type() const override { return "BodyBoolean"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"target", ElementKind::Face, false, false}, {"tools", ElementKind::Face, true, false}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"operation", {"union", "subtract", "intersect"}}, {"keepTools", {"false", "true"}}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().bodyCount() < 2) return fail(ErrorCode::InvalidInput, "body boolean needs a part with at least two bodies");
        auto target = bodiesOf(ctx, "target");
        if (!target) return target.error();
        auto tools = bodiesOf(ctx, "tools");
        if (!tools) return tools.error();
        const std::string& op = ctx.option("operation");
        const BodyBooleanType type = op == "subtract" ? BodyBooleanType::Subtract
                                     : op == "intersect" ? BodyBooleanType::Intersect
                                                         : BodyBooleanType::Union;
        auto res = bodyBoolean(ctx.input().shape(), target.value().front(), tools.value(), type, ctx.option("keepTools") == "true");
        if (!res) return res.error();
        return outputOf(std::move(res).value(), std::nullopt);
    }
};

class DeleteBodyFeature final : public Feature {
public:
    std::string type() const override { return "DeleteBody"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"bodies", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto bodies = bodiesOf(ctx, "bodies");
        if (!bodies) return bodies.error();
        auto res = deleteBodies(ctx.input().shape(), bodies.value());
        if (!res) return res.error();
        return outputOf(std::move(res).value(), std::nullopt);
    }
};

int countOf(const FeatureContext& ctx, const char* name) { return static_cast<int>(std::llround(ctx.parameter(name))); }

Result<FeatureOutput> copies(const FeatureContext& ctx, const std::vector<gp_Trsf>& transforms) {
    auto bodies = bodiesOf(ctx, "bodies");
    if (!bodies) return bodies.error();
    auto res = copyBodies(ctx.input().shape(), bodies.value(), transforms, ctx.option("merge") == "true");
    if (!res) return res.error();
    // Copies of the threaded walls of the selected bodies get the thread attributes.
    std::vector<ThreadSpec> seeds;
    for (const ThreadInfo& t : threadsOf(ctx.input())) {
        const TopoDS_Shape& face = ctx.input().element(ElementKind::Face, t.face);
        const bool selected = std::any_of(bodies.value().begin(), bodies.value().end(), [&](const TopoDS_Shape& b) {
            for (TopExp_Explorer ex(b, TopAbs_FACE); ex.More(); ex.Next()) {
                if (ex.Current().IsSame(face)) return true;
            }
            return false;
        });
        if (selected) seeds.push_back(t.thread);
    }
    auto threads = threadCopies(seeds, transforms, res.value().shape);
    FeatureOutput out = outputOf(std::move(res).value(), std::nullopt);
    out.attributes = std::move(threads);
    for (const gp_Trsf& t : transforms)
        if (!t.IsNegative()) out.copies.push_back(t);
    return out;
}

// Instances of a body pattern: all[k] is the transform of instance k (the original is the identity),
// minus the skipped ones, mirrored ones reflected in the plane through the centre of mass of the bodies.
Result<FeatureOutput> selectedCopies(const FeatureContext& ctx, const std::vector<gp_Trsf>& all) {
    auto selection = instanceSelectionOf(ctx);
    if (!selection) return selection.error();
    std::vector<gp_Trsf> transforms;
    if (selection.value().empty()) {
        for (const gp_Trsf& t : all)
            if (!isIdentityTrsf(t)) transforms.push_back(t);
    } else {
        auto bodies = bodiesOf(ctx, "bodies");
        if (!bodies) return bodies.error();
        BRep_Builder bb;
        TopoDS_Compound whole;
        bb.MakeCompound(whole);
        for (const auto& b : bodies.value()) bb.Add(whole, b);
        const gp_Pnt anchor = selection.value().anchor ? *selection.value().anchor : centerOfMass(whole);
        auto chosen = selectInstances(all, selection.value(), anchor);
        if (!chosen) return chosen.error();
        transforms = std::move(chosen).value();
    }
    if (transforms.empty()) return fail(ErrorCode::InvalidInput, "pattern has no instances besides the original");
    return copies(ctx, transforms);
}

class BodyLinearPatternFeature final : public Feature {
public:
    std::string type() const override { return "BodyLinearPattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"count1", "2"}, {"spacing1", "10"}, {"count2", "1"}, {"spacing2", "10"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bodies", ElementKind::Face, true, false},
                {"edge1", ElementKind::Edge, false, true},
                {"edge2", ElementKind::Edge, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        std::vector<OptionSpec> specs = {{"direction1", {"X", "Y", "Z", "edge", "datum"}}, {"reversed1", {"false", "true"}},
                                         {"direction2", {"Y", "X", "Z", "edge", "datum"}}, {"reversed2", {"false", "true"}},
                                         {"merge", {"false", "true"}}};
        for (auto& o : instanceOptionSpecs()) specs.push_back(std::move(o));
        return specs;
    }
    std::vector<TableSpec> tableSpecs() const override { return instanceTableSpecs(); }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"axis1", {"DatumAxis"}, true}, {"axis2", {"DatumAxis"}, true}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const int n1 = countOf(ctx, "count1"), n2 = countOf(ctx, "count2");
        if (n1 < 1 || n2 < 1) return fail(ErrorCode::InvalidInput, "pattern counts must be >= 1");
        auto a1 = axisFromOption(ctx, ctx.option("direction1"), "", "edge1", "axis1");
        if (!a1) return a1.error();
        gp_Dir d1 = a1.value().Direction();
        if (ctx.option("reversed1") == "true") d1.Reverse();
        gp_Dir d2 = d1;
        if (n2 > 1) {
            auto a2 = axisFromOption(ctx, ctx.option("direction2"), "", "edge2", "axis2");
            if (!a2) return a2.error();
            d2 = a2.value().Direction();
            if (ctx.option("reversed2") == "true") d2.Reverse();
            if (d1.IsParallel(d2, 1e-9)) return fail(ErrorCode::InvalidInput, "pattern directions must not be parallel");
        }
        std::vector<gp_Trsf> all;
        for (int j = 0; j < n2; ++j)
            for (int i = 0; i < n1; ++i) {
                gp_Trsf t;
                if (i != 0 || j != 0)
                    t.SetTranslation(gp_Vec(d1) * (ctx.parameter("spacing1") * i) + gp_Vec(d2) * (ctx.parameter("spacing2") * j));
                all.push_back(t);
            }
        return selectedCopies(ctx, all);
    }
};

class BodyCircularPatternFeature final : public Feature {
public:
    std::string type() const override { return "BodyCircularPattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"count", "4"}, {"angle", "360"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bodies", ElementKind::Face, true, false},
                {"axisFace", ElementKind::Face, false, true},
                {"axisEdge", ElementKind::Edge, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        std::vector<OptionSpec> specs = {{"axis", {"Z", "X", "Y", "face", "edge", "datum"}}, {"spacing", {"equal", "step"}},
                                         {"merge", {"false", "true"}}};
        for (auto& o : instanceOptionSpecs()) specs.push_back(std::move(o));
        return specs;
    }
    std::vector<TableSpec> tableSpecs() const override { return instanceTableSpecs(); }
    std::vector<LinkSlot> linkSlots() const override { return {{"axis", {"DatumAxis"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const int n = countOf(ctx, "count");
        if (n < 2) return fail(ErrorCode::InvalidInput, "circular pattern count must be >= 2");
        auto ax = axisFromOption(ctx, ctx.option("axis"), "axisFace", "axisEdge", "axis");
        if (!ax) return ax.error();
        const double angle = ctx.parameter("angle") * kDeg;
        if (!(std::abs(angle) > 0)) return fail(ErrorCode::InvalidInput, "circular pattern angle must be non-zero");
        double step = angle;
        if (ctx.option("spacing") == "equal") {
            if (std::abs(angle) > 2 * M_PI + 1e-12) return fail(ErrorCode::InvalidInput, "total pattern angle must not exceed 360");
            step = std::abs(std::abs(angle) - 2 * M_PI) < 1e-12 ? angle / n : angle / (n - 1);
        }
        std::vector<gp_Trsf> all;
        for (int i = 0; i < n; ++i) {
            gp_Trsf t;
            if (i != 0) t.SetRotation(ax.value(), step * i);
            all.push_back(t);
        }
        return selectedCopies(ctx, all);
    }
};

class BodyMirrorFeature final : public Feature {
public:
    std::string type() const override { return "BodyMirror"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bodies", ElementKind::Face, true, false}, {"face", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"plane", {"YZ", "XZ", "XY", "face", "datum"}}, {"merge", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"plane", {"DatumPlane", "DatumCsys"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto pln = planeFromOption(ctx, ctx.option("plane"), "face", "plane");
        if (!pln) return pln.error();
        gp_Trsf t;
        t.SetMirror(gp_Ax2(pln.value().Location(), pln.value().Axis().Direction()));
        return copies(ctx, {t});
    }
};

}  // namespace

// Bodies designated by face references (any face of the body).
Result<std::vector<TopoDS_Shape>> bodiesOf(const FeatureContext& ctx, const char* slot) {
    using R = Result<std::vector<TopoDS_Shape>>;
    std::vector<TopoDS_Shape> out;
    const NamedShape& in = ctx.input();
    for (const auto& f : ctx.references(slot)) {
        auto b = in.bodyOf(f);
        if (!b) return R::failure(ErrorCode::InvalidInput, std::string("a face of slot '") + slot + "' belongs to no body");
        const TopoDS_Shape& s = in.body(*b);
        if (std::none_of(out.begin(), out.end(), [&](const TopoDS_Shape& x) { return x.IsSame(s); })) out.push_back(s);
    }
    return out;
}

Result<std::vector<TopoDS_Shape>> selectedBodies(const FeatureContext& ctx, const char* slot) { return bodiesOf(ctx, slot); }

Result<FeatureOutput> copySelectedBodies(const FeatureContext& ctx, const std::vector<gp_Trsf>& transforms) {
    return copies(ctx, transforms);
}

Result<std::vector<TopoDS_Edge>> pathEdgesOf(const FeatureContext& ctx, const std::string& choice, const char* link,
                                             const char* edgesSlot) {
    using R = Result<std::vector<TopoDS_Edge>>;
    std::vector<std::shared_ptr<const NamedShape>> names;
    auto wire = pathFromChoice(ctx, choice, link, edgesSlot, names);
    if (!wire) return R::failure(wire.error().code, wire.error().message);
    std::vector<TopoDS_Edge> edges;
    for (BRepTools_WireExplorer ex(wire.value()); ex.More(); ex.Next()) edges.push_back(ex.Current());
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, "path has no edges");
    return edges;
}

void addAdvancedFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("Sweep", [] { return std::make_unique<SweepFeature>(); });
    all.emplace_back("Loft", [] { return std::make_unique<LoftFeature>(); });
    all.emplace_back("Boundary", [] { return std::make_unique<BoundaryFeature>(); });
    all.emplace_back("Rib", [] { return std::make_unique<RibFeature>(); });
    all.emplace_back("ThreadedHole", [] { return std::make_unique<ThreadedHoleFeature>(); });
    all.emplace_back("GearTeeth", [] { return std::make_unique<GearTeethFeature>(); });
    all.emplace_back("BodyBoolean", [] { return std::make_unique<BodyBooleanFeature>(); });
    all.emplace_back("DeleteBody", [] { return std::make_unique<DeleteBodyFeature>(); });
    all.emplace_back("BodyLinearPattern", [] { return std::make_unique<BodyLinearPatternFeature>(); });
    all.emplace_back("BodyCircularPattern", [] { return std::make_unique<BodyCircularPatternFeature>(); });
    all.emplace_back("BodyMirror", [] { return std::make_unique<BodyMirrorFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
