// Массивы уровня 2 в документе детали (docs/modeling/PATTERNS_LEVEL2.md, этап A5): по кривой, по
// точкам эскиза, по таблице, заполнение области, вариационный массив; пропуск и зеркальные
// экземпляры (таблицы "skip" и "mirrorList", опции "mirror" и "mirrorAxis") у всех массивов.

#include "part_features_internal.hpp"

#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/pattern_level2.hpp>

#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

namespace features {

namespace {

using detail::fail;
using detail::num;

constexpr double kDeg = M_PI / 180.0;

// ---------------------------------------------------------------- common

// What a pattern repeats: the tool of a feature (link "feature") or whole bodies (slot "bodies").
struct PatternTarget {
    bool body = false;
    const LinkedFeature* source = nullptr;
    TopoDS_Shape tool;  // feature: its tool; body: compound of the bodies
    FeatureMode mode = FeatureMode::Boss;
};

Result<PatternTarget> patternTargetOf(const FeatureContext& ctx) {
    using R = Result<PatternTarget>;
    PatternTarget t;
    if (ctx.option("what") == "body") {
        auto bodies = selectedBodies(ctx, "bodies");
        if (!bodies) return R::failure(bodies.error().code, bodies.error().message);
        if (bodies.value().empty()) return R::failure(ErrorCode::InvalidInput, "reference slot 'bodies' is empty");
        BRep_Builder bb;
        TopoDS_Compound whole;
        bb.MakeCompound(whole);
        for (const auto& b : bodies.value()) bb.Add(whole, b);
        t.body = true;
        t.tool = whole;
        return t;
    }
    auto src = patternSource(ctx);
    if (!src) return R::failure(src.error().code, src.error().message);
    t.source = src.value();
    t.tool = t.source->tool;
    t.mode = *t.source->toolMode;
    return t;
}

// Index of a table of whole numbers (instance numbers).
Result<std::vector<int>> indexColumn(const FeatureContext& ctx, const char* table) {
    using R = Result<std::vector<int>>;
    const EvaluatedTable& t = ctx.table(table);
    std::vector<int> out;
    for (std::size_t r = 0; r < t.rows.size(); ++r) {
        if (t.rows[r].empty() || !t.rows[r][0]) continue;
        const double v = *t.rows[r][0];
        if (!std::isfinite(v) || std::abs(v - std::round(v)) > 1e-9 || v < 0)
            return R::failure(ErrorCode::InvalidInput, std::string("table '") + table + "', row " + std::to_string(r + 1) +
                                                           ": the instance number must be a whole number >= 0, got " + num(v));
        out.push_back(static_cast<int>(std::llround(v)));
    }
    return out;
}

// Anchor of the seed: "first" (a point the pattern gives), "centroid" (centre of mass of the seed),
// "vertex" (vertex of slot anchorVertex).
Result<gp_Pnt> anchorOf(const FeatureContext& ctx, const PatternTarget& target, const std::optional<gp_Pnt>& first) {
    using R = Result<gp_Pnt>;
    const std::string& choice = ctx.option("anchor");
    if (choice == "first") {
        if (!first) return R::failure(ErrorCode::InvalidInput, "anchor 'first' is not defined for this pattern");
        return *first;
    }
    if (choice == "vertex") {
        const auto& refs = ctx.references("anchorVertex");
        if (refs.empty()) return R::failure(ErrorCode::InvalidInput, "reference slot 'anchorVertex' is empty");
        return BRep_Tool::Pnt(TopoDS::Vertex(refs.front()));
    }
    return centerOfMass(target.tool);
}

std::vector<OptionSpec> targetOptions() { return {{"what", {"feature", "body"}}, {"merge", {"false", "true"}}}; }

// Instances all[k] -> result of the pattern (feature: one boolean operation; bodies: copies).
Result<FeatureOutput> finish(const FeatureContext& ctx, const PatternTarget& target, const std::vector<gp_Trsf>& all,
                             InstanceSelection selection, const gp_Pnt& anchor) {
    if (all.size() > kMaxPatternInstances)
        return fail(ErrorCode::InvalidInput, "pattern has " + std::to_string(all.size()) + " instances, the limit is " +
                                                 std::to_string(kMaxPatternInstances));
    selection.anchor = anchor;
    if (!target.body) {
        auto res = placeInstances(ctx.input().shape(), target.tool, target.mode, all, selection);
        if (!res) return res.error();
        return patternOutput(std::move(res).value(), target.source, target.mode, ctx.input());
    }
    std::vector<gp_Trsf> transforms;
    if (selection.empty()) {
        for (const gp_Trsf& t : all)
            if (!isIdentityTrsf(t)) transforms.push_back(t);
    } else {
        auto chosen = selectInstances(all, selection, anchor);
        if (!chosen) return chosen.error();
        transforms = std::move(chosen).value();
    }
    if (transforms.empty()) return fail(ErrorCode::InvalidInput, "pattern has no instances besides the original");
    return copySelectedBodies(ctx, transforms);
}

std::vector<LinkSlot> sourceLink() { return {{"feature", {}, false}}; }

std::vector<ReferenceSlot> targetSlots() {
    return {{"bodies", ElementKind::Face, true, true}, {"anchorVertex", ElementKind::Vertex, false, true}};
}

template <class T>
std::vector<T> join(std::vector<T> a, const std::vector<T>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// ---------------------------------------------------------------- by curve

class CurvePatternFeature final : public Feature {
public:
    std::string type() const override { return "CurvePattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"count", "5"}, {"distance", "10"}, {"offset", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return join(targetSlots(), {{"pathEdges", ElementKind::Edge, true, true}, {"normalFace", ElementKind::Face, false, true}});
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return join(join<OptionSpec>(targetOptions(),
                                     {{"path", {"sketch", "edges", "curve"}},
                                      {"spacing", {"count", "distance"}},
                                      {"orientation", {"translate", "tangent", "faceNormal"}},
                                      {"reversed", {"false", "true"}},
                                      {"anchor", {"first", "centroid", "vertex"}}}),
                    instanceOptionSpecs());
    }
    std::vector<LinkSlot> linkSlots() const override { return join(sourceLink(), {{"pathSketch", {"Sketch"}, true}, {"pathCurve", curveLinkTypes(), true}}); }
    std::vector<TableSpec> tableSpecs() const override { return instanceTableSpecs(); }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "pattern needs an existing body");
        auto target = patternTargetOf(ctx);
        if (!target) return fail(target.error().code, target.error().message);
        auto path = pathEdgesOf(ctx, ctx.option("path"), "pathSketch", "pathEdges");
        if (!path) return fail(path.error().code, "pattern path: " + path.error().message);
        std::vector<TopoDS_Edge> edges = path.value();
        if (ctx.option("reversed") == "true") {
            std::reverse(edges.begin(), edges.end());
            for (auto& e : edges) e.Reverse();
        }
        CurvePatternParams p;
        p.spacing = ctx.option("spacing") == "distance" ? CurveSpacing::Distance : CurveSpacing::Count;
        const double count = ctx.parameter("count");
        if (!std::isfinite(count) || std::abs(count - std::round(count)) > 1e-9)
            return fail(ErrorCode::InvalidInput, "path pattern count must be a whole number, got " + num(count));
        p.count = static_cast<int>(std::llround(count));
        p.distance = ctx.parameter("distance");
        p.offset = ctx.parameter("offset");
        const std::string& o = ctx.option("orientation");
        p.orientation = o == "tangent" ? CurveOrientation::Tangent : o == "faceNormal" ? CurveOrientation::FaceNormal : CurveOrientation::Translate;
        if (p.orientation == CurveOrientation::FaceNormal) {
            if (ctx.references("normalFace").empty()) return fail(ErrorCode::InvalidInput, "reference slot 'normalFace' is empty");
            p.normalFace = TopoDS::Face(ctx.references("normalFace").front());
        }
        auto points = curvePlacements(edges, p);
        if (!points) return fail(points.error().code, points.error().message);
        auto anchor = anchorOf(ctx, target.value(), points.value().front().point);
        if (!anchor) return fail(anchor.error().code, anchor.error().message);
        auto selection = instanceSelectionOf(ctx);
        if (!selection) return selection.error();
        return finish(ctx, target.value(), placementsAt(points.value(), anchor.value()), selection.value(), anchor.value());
    }
};

// ---------------------------------------------------------------- by sketch points

class SketchPointPatternFeature final : public Feature {
public:
    std::string type() const override { return "SketchPointPattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return targetSlots(); }
    std::vector<OptionSpec> optionSpecs() const override {
        return join(join<OptionSpec>(targetOptions(), {{"anchor", {"centroid", "first", "vertex"}}}), instanceOptionSpecs());
    }
    std::vector<LinkSlot> linkSlots() const override { return join(sourceLink(), {{"sketch", {"Sketch"}, false}}); }
    std::vector<TableSpec> tableSpecs() const override { return instanceTableSpecs(); }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "pattern needs an existing body");
        auto target = patternTargetOf(ctx);
        if (!target) return fail(target.error().code, target.error().message);
        const LinkedFeature* sk = ctx.link("sketch");
        if (!sk || !sk->sketch) return fail(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
        std::vector<PointPlacement> points;
        for (std::size_t k : sk->sketch->standalonePoints) {
            PointPlacement pp;
            pp.point = sk->sketch->placement.toWorld(sk->sketch->points[k]);
            points.push_back(pp);
        }
        if (points.empty()) return fail(ErrorCode::InvalidInput, "sketch '" + sk->id + "' has no standalone points for the pattern");
        auto anchor = anchorOf(ctx, target.value(), points.front().point);
        if (!anchor) return fail(anchor.error().code, anchor.error().message);
        auto selection = instanceSelectionOf(ctx);
        if (!selection) return selection.error();
        return finish(ctx, target.value(), placementsAt(points, anchor.value()), selection.value(), anchor.value());
    }
};

// ---------------------------------------------------------------- by table

constexpr const char* kPointColumns[6] = {"x", "y", "z", "rx", "ry", "rz"};

class TablePatternFeature final : public Feature {
public:
    std::string type() const override { return "TablePattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return targetSlots(); }
    std::vector<OptionSpec> optionSpecs() const override {
        return join(join<OptionSpec>(targetOptions(), {{"coordinates", {"absolute", "relative"}}, {"anchor", {"centroid", "first", "vertex"}}}),
                    instanceOptionSpecs());
    }
    std::vector<LinkSlot> linkSlots() const override { return sourceLink(); }
    std::vector<TableSpec> tableSpecs() const override {
        std::vector<TableSpec> specs = {{"points", {std::begin(kPointColumns), std::end(kPointColumns)}, false, kMaxPatternInstances}};
        return join(specs, instanceTableSpecs());
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "pattern needs an existing body");
        auto target = patternTargetOf(ctx);
        if (!target) return fail(target.error().code, target.error().message);
        const EvaluatedTable& t = ctx.table("points");
        std::vector<std::array<double, 6>> rows;
        std::array<std::optional<std::size_t>, 6> col;
        for (std::size_t c = 0; c < 6; ++c) col[c] = t.column(kPointColumns[c]);
        for (const auto& r : t.rows) {
            std::array<double, 6> v{};
            for (std::size_t c = 0; c < 6; ++c) v[c] = col[c] && *col[c] < r.size() && r[*col[c]] ? *r[*col[c]] : 0.0;
            rows.push_back(v);
        }
        if (rows.empty()) return fail(ErrorCode::InvalidInput, "point table has no rows");
        const bool relative = ctx.option("coordinates") == "relative";
        auto anchor = anchorOf(ctx, target.value(), relative ? std::nullopt : std::optional<gp_Pnt>(gp_Pnt(rows[0][0], rows[0][1], rows[0][2])));
        if (!anchor) return fail(anchor.error().code, anchor.error().message);
        auto points = tablePlacements(rows, relative, anchor.value());
        if (!points) return fail(points.error().code, points.error().message);
        auto selection = instanceSelectionOf(ctx);
        if (!selection) return selection.error();
        return finish(ctx, target.value(), placementsAt(points.value(), anchor.value()), selection.value(), anchor.value());
    }
};

// ---------------------------------------------------------------- fill a region

class FillPatternFeature final : public Feature {
public:
    std::string type() const override { return "FillPattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"pitch", "10"}, {"pitch2", "0"}, {"margin", "0"}, {"angle", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return join(targetSlots(), {{"face", ElementKind::Face, false, false}});
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return join(join<OptionSpec>(targetOptions(),
                                     {{"layout", {"square", "diamond", "concentric"}},
                                      {"origin", {"anchor", "faceCenter"}},
                                      {"orientation", {"translate", "radial"}},
                                      {"anchor", {"centroid", "vertex"}}}),
                    instanceOptionSpecs());
    }
    std::vector<LinkSlot> linkSlots() const override { return sourceLink(); }
    std::vector<TableSpec> tableSpecs() const override { return instanceTableSpecs(); }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "pattern needs an existing body");
        auto target = patternTargetOf(ctx);
        if (!target) return fail(target.error().code, target.error().message);
        FillPatternParams p;
        const std::string& l = ctx.option("layout");
        p.layout = l == "diamond" ? FillLayout::Diamond : l == "concentric" ? FillLayout::Concentric : FillLayout::Square;
        p.pitch1 = ctx.parameter("pitch");
        p.pitch2 = ctx.parameter("pitch2");
        p.margin = ctx.parameter("margin");
        p.angle = ctx.parameter("angle") * kDeg;
        p.originAtFaceCenter = ctx.option("origin") == "faceCenter";
        p.radial = ctx.option("orientation") == "radial";
        if (p.radial && p.layout != FillLayout::Concentric)
            return fail(ErrorCode::InvalidInput, "orientation 'radial' belongs to the concentric layout");
        auto anchor = anchorOf(ctx, target.value(), std::nullopt);
        if (!anchor) return fail(anchor.error().code, anchor.error().message);
        auto fill = fillPlacements(TopoDS::Face(ctx.references("face").front()), anchor.value(), p);
        if (!fill) return fail(fill.error().code, fill.error().message);
        // The seed stands at the anchor; the nodes lie in the plane of the face: the reference point of
        // the transforms is the anchor projected to that plane.
        const gp_Vec n(fill.value().normal);
        gp_Pnt reference = anchor.value();
        reference.Translate(n * gp_Vec(anchor.value(), fill.value().origin).Dot(n));
        auto selection = instanceSelectionOf(ctx);
        if (!selection) return selection.error();
        return finish(ctx, target.value(), placementsAt(fill.value().points, reference), selection.value(), anchor.value());
    }
};

// ---------------------------------------------------------------- variational

class VariationalPatternFeature final : public Feature {
public:
    std::string type() const override { return "VariationalPattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override { return instanceOptionSpecs(); }
    std::vector<LinkSlot> linkSlots() const override { return {{"feature", {}, false}}; }
    std::vector<TableSpec> tableSpecs() const override {
        std::vector<TableSpec> specs = {{"instances", {"dx", "dy", "dz", "rx", "ry", "rz"}, true, kMaxPatternInstances}};
        return join(specs, instanceTableSpecs());
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "pattern needs an existing body");
        auto src = patternSource(ctx);
        if (!src) return fail(src.error().code, src.error().message);
        const LinkedFeature* source = src.value();
        if (!source->reexecute) return fail(ErrorCode::InvalidInput, "feature '" + source->id + "' cannot be rebuilt for the instances");
        const EvaluatedTable& t = ctx.table("instances");
        if (t.rows.empty()) return fail(ErrorCode::InvalidInput, "the variation table has no rows");
        constexpr const char* reserved[6] = {"dx", "dy", "dz", "rx", "ry", "rz"};
        std::vector<std::optional<std::size_t>> place(6);
        for (int k = 0; k < 6; ++k) place[static_cast<std::size_t>(k)] = t.column(reserved[k]);
        const gp_Pnt anchor = centerOfMass(source->tool);
        std::vector<VariedInstance> instances;
        for (std::size_t r = 0; r < t.rows.size(); ++r) {
            std::map<std::string, double> overrides;
            for (std::size_t c = 0; c < t.columns.size(); ++c) {
                if (std::find(std::begin(reserved), std::end(reserved), t.columns[c]) != std::end(reserved)) continue;
                if (t.rows[r][c]) overrides[t.columns[c]] = *t.rows[r][c];
            }
            auto rebuilt = source->reexecute(overrides);
            if (!rebuilt) return fail(rebuilt.error().code, "instance " + std::to_string(r) + ": " + rebuilt.error().message);
            const FeatureOutput& o = rebuilt.value();
            if (o.tool.IsNull() || o.toolMode != source->toolMode)
                return fail(ErrorCode::InvalidInput, "instance " + std::to_string(r) + ": the source feature produced no tool");
            double v[6] = {0, 0, 0, 0, 0, 0};
            for (int k = 0; k < 6; ++k) {
                const auto col = place[static_cast<std::size_t>(k)];
                if (col && t.rows[r][*col]) v[k] = *t.rows[r][*col];
            }
            PointPlacement pp;
            pp.point = gp_Pnt(anchor.X() + v[0], anchor.Y() + v[1], anchor.Z() + v[2]);
            gp_Quaternion q;
            q.SetEulerAngles(gp_Extrinsic_XYZ, v[3] * kDeg, v[4] * kDeg, v[5] * kDeg);
            pp.rotation = q;
            instances.push_back({o.tool, placementsAt({pp}, anchor).front()});
        }
        auto selection = instanceSelectionOf(ctx);
        if (!selection) return selection.error();
        auto res = placeVariedInstances(ctx.input().shape(), *source->toolMode, instances, selection.value(), anchor);
        if (!res) return res.error();
        return patternOutput(std::move(res).value(), source, source->toolMode, ctx.input());
    }
};

}  // namespace

std::vector<TableSpec> instanceTableSpecs() {
    return {{"skip", {"index"}, false, kMaxPatternInstances}, {"mirrorList", {"index"}, false, kMaxPatternInstances}};
}

std::vector<OptionSpec> instanceOptionSpecs() { return {{"mirror", {"none", "listed", "all"}}, {"mirrorAxis", {"X", "Y", "Z"}}}; }

Result<InstanceSelection> instanceSelectionOf(const FeatureContext& ctx) {
    using R = Result<InstanceSelection>;
    InstanceSelection sel;
    auto skip = indexColumn(ctx, "skip");
    if (!skip) return R::failure(skip.error().code, skip.error().message);
    sel.skip = std::move(skip).value();
    const std::string& mirror = ctx.option("mirror");
    if (mirror == "listed") {
        auto list = indexColumn(ctx, "mirrorList");
        if (!list) return R::failure(list.error().code, list.error().message);
        sel.mirror = std::move(list).value();
    } else if (mirror == "all") {
        sel.mirrorAll = true;
    }
    const std::string& axis = ctx.option("mirrorAxis");
    sel.mirrorNormal = axis == "Y" ? gp_Dir(0, 1, 0) : axis == "Z" ? gp_Dir(0, 0, 1) : gp_Dir(1, 0, 0);
    return sel;
}

void addPatternFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("CurvePattern", [] { return std::make_unique<CurvePatternFeature>(); });
    all.emplace_back("SketchPointPattern", [] { return std::make_unique<SketchPointPatternFeature>(); });
    all.emplace_back("TablePattern", [] { return std::make_unique<TablePatternFeature>(); });
    all.emplace_back("FillPattern", [] { return std::make_unique<FillPatternFeature>(); });
    all.emplace_back("VariationalPattern", [] { return std::make_unique<VariationalPatternFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
