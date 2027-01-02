// Curve nodes of the part document and the operations over them (docs/modeling/CURVES_LEVEL2.md,
// stage B2a): Helix, CurveThroughPoints, ProjectedCurve, IntersectionCurve, CompositeCurve,
// EquationCurve (nodes that add a curve and leave the body alone), SplitLine, Spring and
// ModeledThread (operations on the body).

#include "part_document_internal.hpp"
#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/formula.hpp>
#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/modeled_thread.hpp>
#include <bendcore/modeling/thread_standards.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::modeling {

// ---------------------------------------------------------------- result of a curve node

Result<CurveResult> makeCurveResult(const std::string& featureId, const std::string& kind, const TopoDS_Shape& shape,
                                    double connectTolerance) {
    using R = Result<CurveResult>;
    if (shape.IsNull()) return R::failure(ErrorCode::InvalidInput, "the curve is empty");
    std::vector<TopoDS_Edge> edges;
    for (TopExp_Explorer ex(shape, TopAbs_EDGE); ex.More(); ex.Next()) edges.push_back(TopoDS::Edge(ex.Current()));
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, "the curve has no edges");
    auto joined = connectEdges(edges, connectTolerance);
    if (!joined) return R::failure(joined.error().code, joined.error().message);
    CurveResult out;
    out.shape = joined.value();
    out.kind = kind;
    out.length = curveLength(out.shape);
    out.components = static_cast<int>(curveWires(out.shape).size());
    out.closed = curveClosed(out.shape);
    NamingRequest req;
    req.featureId = featureId;
    req.result = out.shape;
    std::size_t k = 0;
    for (const TopoDS_Edge& e : curveEdges(out.shape)) req.roles.push_back({e, "E" + std::to_string(++k), {}});
    auto named = buildNamedShape(req);
    if (named) out.named = std::make_shared<const NamedShape>(std::move(named).value());
    return out;
}

namespace features {

namespace {

using detail::fail;
using detail::num;
namespace fc = ::bendcore::modeling::detail;

constexpr double kDeg = M_PI / 180.0;

const std::vector<std::string>& curveNodeTypes() {
    static const std::vector<std::string> types = {"Helix",           "CurveThroughPoints", "ProjectedCurve",
                                                   "IntersectionCurve", "CompositeCurve",     "EquationCurve",  "Sketch3D"};
    return types;
}

std::vector<std::string> curveOrSketch() {
    std::vector<std::string> t = curveNodeTypes();
    t.push_back("Sketch");
    return t;
}

FeatureOutput curveOutput(const CurveResult& r) {
    FeatureOutput out;
    out.curve = std::make_shared<const CurveResult>(r);
    return out;
}

Result<FeatureOutput> finishCurve(const std::string& id, const std::string& kind, const TopoDS_Shape& shape, double tol,
                                  std::optional<gp_Ax1> axis = std::nullopt, double deviation = 0.0) {
    auto r = makeCurveResult(id, kind, shape, tol);
    if (!r) return fail(r.error().code, r.error().message);
    CurveResult c = std::move(r).value();
    c.axis = axis;
    c.deviation = deviation;
    return curveOutput(c);
}

FeatureOutput bodyOutput(FeatureResult r, std::optional<FeatureMode> mode) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    out.tool = std::move(r.tool);
    out.toolMode = mode;
    for (auto& [element, role] : r.roles) out.roles.push_back({element, role, {}});
    return out;
}

// Wire of a sketch (a chain of its profile curves) in the part coordinates.
Result<TopoDS_Shape> sketchWire(const LinkedFeature& link) {
    if (!link.sketch) return Error{ErrorCode::InvalidInput, "'" + link.id + "' is not a sketch"};
    const SketchResult& sk = *link.sketch;
    double scale = 1.0;
    for (const auto& p : sk.points) scale = std::max({scale, std::abs(p.x), std::abs(p.y)});
    auto path = buildSketchPath(sk.placement, sk.curves, ProfileOptions{1e-6 * scale});
    if (!path) return Error{path.error().code, "sketch '" + link.id + "': " + path.error().message};
    return TopoDS_Shape(path.value().wire);
}

gp_Pnt vertexPoint(const TopoDS_Shape& v) { return BRep_Tool::Pnt(TopoDS::Vertex(v)); }

std::string lowerNum(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return buf;
}

// ---------------------------------------------------------------- helix frame

struct HelixFrame {
    gp_Ax3 frame;
    std::optional<double> radius;  // start at a vertex: the radius follows from it
};

// Axis of the helix by the option "axis": base axes, a cylindrical face, a straight edge, a datum
// axis or the first line of a sketch. The frame's X is the start direction.
Result<HelixFrame> helixFrameOf(const FeatureContext& ctx, bool allowVertex) {
    using R = Result<HelixFrame>;
    const std::string& choice = ctx.option("axis");
    gp_Ax1 axis;
    if (choice == "sketch") {
        const LinkedFeature* l = ctx.link("axisSketch");
        if (!l || !l->sketch) return R::failure(ErrorCode::InvalidInput, "link 'axisSketch' must name a sketch with a line");
        const auto& pl = l->sketch->placement;
        bool found = false;
        for (const SketchCurve& c : l->sketch->curves) {
            const auto* line = std::get_if<LineSegment2d>(&c.geometry);
            if (!line) continue;
            auto at = [&](const Point2& p) {
                return gp_Pnt(pl.origin().XYZ() + pl.xDirection().XYZ() * p.x + pl.yDirection().XYZ() * p.y);
            };
            const gp_Pnt a = at(line->start), b = at(line->end);
            if (a.Distance(b) < 1e-9) continue;
            axis = gp_Ax1(a, gp_Dir(gp_Vec(a, b)));
            found = true;
            break;
        }
        if (!found) return R::failure(ErrorCode::InvalidInput, "sketch '" + l->id + "' has no line for the axis");
    } else {
        auto a = axisFromOption(ctx, choice, "axisFace", "axisEdge", "axisDatum");
        if (!a) return R::failure(a.error().code, "helix axis: " + a.error().message);
        axis = a.value();
    }
    const gp_Dir z = axis.Direction();
    gp_Dir x;
    if (choice == "Z") x = gp::DX();
    else if (choice == "X") x = gp::DY();
    else if (choice == "Y") x = gp::DZ();
    else x = gp_Ax3(axis.Location(), z).XDirection();
    HelixFrame out;
    out.frame = gp_Ax3(axis.Location(), z, x);
    if (allowVertex && ctx.option("start") == "vertex") {
        const auto& v = ctx.references("startVertex");
        if (v.size() != 1) return R::failure(ErrorCode::InvalidInput, "start at a vertex needs one reference in slot 'startVertex'");
        const gp_Vec rel(axis.Location(), vertexPoint(v.front()));
        const double along = rel.Dot(gp_Vec(z));
        const gp_Vec radial = rel - gp_Vec(z) * along;
        if (radial.Magnitude() < 1e-9) return R::failure(ErrorCode::InvalidInput, "the start vertex lies on the helix axis");
        out.frame = gp_Ax3(axis.Location().Translated(gp_Vec(z) * along), z, gp_Dir(radial));
        out.radius = radial.Magnitude();
    }
    return out;
}

std::vector<ReferenceSlot> axisReferenceSlots() {
    return {{"axisFace", ElementKind::Face, false, true}, {"axisEdge", ElementKind::Edge, false, true}};
}

std::vector<LinkSlot> axisLinkSlots() { return {{"axisDatum", {"DatumAxis"}, true}, {"axisSketch", {"Sketch"}, true}}; }

HelixDefinition definitionOf(const std::string& s) {
    return s == "heightPitch"  ? HelixDefinition::HeightPitch
           : s == "heightTurns" ? HelixDefinition::HeightTurns
           : s == "spiral"      ? HelixDefinition::Spiral
                                : HelixDefinition::PitchTurns;
}

// ---------------------------------------------------------------- Helix

class HelixFeature final : public Feature {
public:
    std::string type() const override { return "Helix"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"radius", "10"}, {"pitch", "5"}, {"turns", "5"}, {"height", "25"}, {"taperAngle", "0"}, {"startAngle", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        auto s = axisReferenceSlots();
        s.push_back({"startVertex", ElementKind::Vertex, false, true});
        return s;
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"definition", {"pitchTurns", "heightPitch", "heightTurns", "spiral"}},
                {"hand", {"right", "left"}},
                {"axis", {"Z", "X", "Y", "face", "edge", "datum", "sketch"}},
                {"start", {"angle", "vertex"}},
                {"reversed", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return axisLinkSlots(); }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto frame = helixFrameOf(ctx, true);
        if (!frame) return fail(frame.error().code, frame.error().message);
        HelixParams p;
        p.definition = definitionOf(ctx.option("definition"));
        p.radius = frame.value().radius.value_or(ctx.parameter("radius"));
        p.pitch = ctx.parameter("pitch");
        p.turns = ctx.parameter("turns");
        p.height = ctx.parameter("height");
        p.taperAngle = ctx.parameter("taperAngle") * kDeg;
        p.leftHand = ctx.option("hand") == "left";
        p.startAngle = ctx.parameter("startAngle") * kDeg;
        p.frame = frame.value().frame;
        p.reversed = ctx.option("reversed") == "true";
        auto edge = helixEdge(p);
        if (!edge) return fail(edge.error().code, "helix: " + edge.error().message);
        const bool spiral = p.definition == HelixDefinition::Spiral;
        return finishCurve(ctx.featureId(), spiral ? "spiral" : "helix", edge.value(), 1e-6,
                           gp_Ax1(p.frame.Location(), p.frame.Direction()));
    }
};

// ---------------------------------------------------------------- curve through points

class CurveThroughPointsFeature final : public Feature {
public:
    std::string type() const override { return "CurveThroughPoints"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"vertices", ElementKind::Vertex, true, true}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"source", {"table", "vertices", "both"}}, {"closed", {"false", "true"}}};
    }
    std::vector<TableSpec> tableSpecs() const override { return {{"curvePoints", {"x", "y", "z"}, false, 2000}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const std::string& source = ctx.option("source");
        std::vector<gp_Pnt> points;
        if (source == "vertices" || source == "both")
            for (const TopoDS_Shape& v : ctx.references("vertices")) points.push_back(vertexPoint(v));
        if (source == "table" || source == "both") {
            const EvaluatedTable& t = ctx.table("curvePoints");
            const auto cx = t.column("x"), cy = t.column("y"), cz = t.column("z");
            if (!cx || !cy || !cz) return fail(ErrorCode::InvalidInput, "the table of points needs the columns x, y, z");
            std::size_t row = 0;
            for (const auto& r : t.rows) {
                ++row;
                auto cell = [&](std::size_t c) { return c < r.size() ? r[c] : std::nullopt; };
                const auto x = cell(*cx), y = cell(*cy), z = cell(*cz);
                if (!x || !y || !z) return fail(ErrorCode::InvalidInput, "table of points, row " + std::to_string(row) + ": x, y and z must be set");
                points.emplace_back(*x, *y, *z);
            }
        }
        auto edge = curveThroughPoints(points, ctx.option("closed") == "true");
        if (!edge) return fail(edge.error().code, "curve through points: " + edge.error().message);
        return finishCurve(ctx.featureId(), "points", edge.value(), 1e-6);
    }
};

// ---------------------------------------------------------------- projection

class ProjectedCurveFeature final : public Feature {
public:
    std::string type() const override { return "ProjectedCurve"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"offset", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"sourceEdges", ElementKind::Edge, true, true},
                {"targetFaces", ElementKind::Face, true, true},
                {"planeFace", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"source", {"sketch", "curve", "edges"}},
                {"target", {"faces", "sketch", "plane"}},
                {"plane", {"XY", "XZ", "YZ", "face", "datum"}},
                {"direction", {"auto", "normal", "X", "Y", "Z", "datum"}}};
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"sourceSketch", {"Sketch"}, true},
                {"sourceCurve", curveNodeTypes(), true},
                {"targetSketch", {"Sketch"}, true},
                {"planeDatum", {"DatumPlane", "DatumCsys"}, true},
                {"directionAxis", {"DatumAxis"}, true}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const std::string& src = ctx.option("source");
        TopoDS_Shape source;
        std::optional<gp_Dir> sketchNormal;
        if (src == "sketch") {
            const LinkedFeature* l = ctx.link("sourceSketch");
            if (!l) return fail(ErrorCode::InvalidInput, "link 'sourceSketch' must name a sketch");
            auto w = sketchWire(*l);
            if (!w) return fail(w.error().code, "projection source: " + w.error().message);
            source = w.value();
            sketchNormal = l->sketch->placement.normal();
        } else if (src == "curve") {
            const LinkedFeature* l = ctx.link("sourceCurve");
            if (!l || !l->curve) return fail(ErrorCode::InvalidInput, "link 'sourceCurve' must name a curve");
            source = l->curve->shape;
        } else {
            const auto& edges = ctx.references("sourceEdges");
            if (edges.empty()) return fail(ErrorCode::InvalidInput, "reference slot 'sourceEdges' is empty");
            std::vector<TopoDS_Edge> list;
            for (const auto& e : edges) list.push_back(TopoDS::Edge(e));
            auto joined = connectEdges(list, 1e-6);
            if (!joined) return fail(joined.error().code, joined.error().message);
            source = joined.value();
        }
        const double extent = std::max(100.0, fc::boundingDiagonal({source}));
        TopoDS_Shape target;
        std::optional<gp_Dir> planeNormal;
        const std::string& tgt = ctx.option("target");
        if (tgt == "faces") {
            const auto& faces = ctx.references("targetFaces");
            if (faces.empty()) return fail(ErrorCode::InvalidInput, "reference slot 'targetFaces' is empty");
            target = makeCompound(faces);
        } else {
            gp_Pln plane;
            if (tgt == "sketch") {
                const LinkedFeature* l = ctx.link("targetSketch");
                if (!l || !l->sketch) return fail(ErrorCode::InvalidInput, "link 'targetSketch' must name a sketch");
                plane = l->sketch->placement.plane();
            } else {
                auto pl = planeFromOption(ctx, ctx.option("plane"), "planeFace", "planeDatum");
                if (!pl) return fail(pl.error().code, "projection plane: " + pl.error().message);
                plane = pl.value();
            }
            const double offset = ctx.parameter("offset");
            if (offset != 0.0) plane.Translate(gp_Vec(plane.Axis().Direction()) * offset);
            planeNormal = plane.Axis().Direction();
            // The plane face is centred under the source so that it covers the projection.
            Bnd_Box box;
            BRepBndLib::Add(source, box);
            const gp_Pnt middle((box.CornerMin().X() + box.CornerMax().X()) / 2, (box.CornerMin().Y() + box.CornerMax().Y()) / 2,
                                (box.CornerMin().Z() + box.CornerMax().Z()) / 2);
            const gp_Vec n(plane.Axis().Direction());
            const gp_Pnt centre = middle.Translated(n * -(gp_Vec(plane.Location(), middle).Dot(n)));
            target = planeFace(plane, centre, 20.0 * extent);
        }
        ProjectionDirection dir;
        const std::string& d = ctx.option("direction");
        if (d == "X") dir.along = gp::DX();
        else if (d == "Y") dir.along = gp::DY();
        else if (d == "Z") dir.along = gp::DZ();
        else if (d == "datum") {
            const LinkedFeature* l = ctx.link("directionAxis");
            if (!l || !l->datum || !l->datum->axis) return fail(ErrorCode::InvalidInput, "link 'directionAxis' must name a datum axis");
            dir.along = l->datum->axis->Direction();
        } else if (d == "auto") {
            if (sketchNormal && tgt == "faces") dir.along = *sketchNormal;
            else if (planeNormal) dir.along = *planeNormal;
        }
        auto r = projectCurve(source, target, dir);
        if (!r) return fail(r.error().code, "projected curve: " + r.error().message);
        return finishCurve(ctx.featureId(), "projection", r.value(), 1e-5);
    }
};

// ---------------------------------------------------------------- intersection

class IntersectionCurveFeature final : public Feature {
public:
    std::string type() const override { return "IntersectionCurve"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"offset", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"faces1", ElementKind::Face, true, true},
                {"faces2", ElementKind::Face, true, true},
                {"planeFace", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"mode", {"faces", "bodyPlane"}}, {"plane", {"XY", "XZ", "YZ", "face", "datum"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"planeDatum", {"DatumPlane", "DatumCsys"}, true}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.option("mode") == "faces") {
            const auto& a = ctx.references("faces1");
            const auto& b = ctx.references("faces2");
            if (a.empty() || b.empty()) return fail(ErrorCode::InvalidInput, "intersection of faces needs references in 'faces1' and 'faces2'");
            auto r = intersectFaces(makeCompound(a), makeCompound(b));
            if (!r) return fail(r.error().code, "intersection curve: " + r.error().message);
            return finishCurve(ctx.featureId(), "intersection", r.value(), 1e-6);
        }
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "intersection with a plane needs a body");
        auto pl = planeFromOption(ctx, ctx.option("plane"), "planeFace", "planeDatum");
        if (!pl) return fail(pl.error().code, "intersection plane: " + pl.error().message);
        gp_Pln plane = pl.value();
        const double offset = ctx.parameter("offset");
        if (offset != 0.0) plane.Translate(gp_Vec(plane.Axis().Direction()) * offset);
        auto r = intersectBodyPlane(ctx.input().shape(), plane);
        if (!r) return fail(r.error().code, "intersection curve: " + r.error().message);
        return finishCurve(ctx.featureId(), "intersection", r.value(), 1e-6);
    }
};

// ---------------------------------------------------------------- composite curve

constexpr int kMaxCompositeLinks = 8;

class CompositeCurveFeature final : public Feature {
public:
    std::string type() const override { return "CompositeCurve"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"tolerance", "0.001"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, true}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    std::vector<LinkSlot> linkSlots() const override {
        std::vector<LinkSlot> slots;
        for (int i = 1; i <= kMaxCompositeLinks; ++i) slots.push_back({"curve" + std::to_string(i), curveOrSketch(), true});
        return slots;
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        std::vector<TopoDS_Edge> edges;
        for (int i = 1; i <= kMaxCompositeLinks; ++i) {
            const std::string slot = "curve" + std::to_string(i);
            if (!ctx.link(slot)) continue;
            auto shape = linkedCurveShape(ctx, slot.c_str());
            if (!shape) return fail(shape.error().code, shape.error().message);
            for (const auto& e : curveEdges(shape.value())) edges.push_back(e);
        }
        for (const auto& e : ctx.references("edges")) edges.push_back(TopoDS::Edge(e));
        if (edges.empty()) return fail(ErrorCode::InvalidInput, "a composite curve needs curves (links curve1...) or edges");
        const double tol = ctx.parameter("tolerance");
        if (!(tol > 0.0)) return fail(ErrorCode::InvalidInput, "the connection tolerance must be greater than 0");
        auto r = compositeCurve(edges, tol);
        if (!r) return fail(r.error().code, "composite curve: " + r.error().message);
        return finishCurve(ctx.featureId(), "composite", r.value(), tol);
    }
};

// ---------------------------------------------------------------- equation curve

class EquationCurveFeature final : public Feature {
public:
    std::string type() const override { return "EquationCurve"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"tMin", "0"}, {"tMax", "360"}, {"samples", "100"}, {"tolerance", "0.01"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"x", {"10*cos(t)"}, true},
                {"y", {"10*sin(t)"}, true},
                {"z", {"t/36"}, true},
                {"closed", {"false", "true"}}};
    }
    std::vector<std::string> expressionOptions() const override { return {"x", "y", "z"}; }
    std::vector<std::string> expressionFreeVariables() const override { return {"t"}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        formula::ASTNodePtr ast[3];
        const char* names[3] = {"x", "y", "z"};
        for (int i = 0; i < 3; ++i) {
            auto a = expr::parse(ctx.option(names[i]));
            if (!a) return fail(a.error().code, std::string("equation ") + names[i] + "(t): " + a.error().message);
            ast[i] = a.value();
            for (const auto& used : expr::usedVariables(ast[i]))
                if (used != "t" && used != "pi" && !ctx.variables().count(used))
                    return fail(ErrorCode::InvalidInput, std::string("equation ") + names[i] + "(t): unknown variable '" + used + "'");
        }
        formula::EvaluationContext ec;
        for (const auto& [name, v] : ctx.variables()) {
            ec.variables[name] = v;
            ec.variables["$" + name] = v;
        }
        if (!ctx.variables().count("pi")) {
            ec.variables["pi"] = M_PI;
            ec.variables["$pi"] = M_PI;
        }
        CurveFunction fn = [&](double t) -> Result<gp_Pnt> {
            ec.variables["t"] = t;
            ec.variables["$t"] = t;
            double v[3];
            for (int i = 0; i < 3; ++i) {
                try {
                    v[i] = formula::FormulaEvaluator::evaluate(ast[i], ec);
                } catch (const std::exception& e) {
                    return Result<gp_Pnt>::failure(ErrorCode::InvalidInput, std::string(names[i]) + "(t): " + e.what());
                }
                if (!std::isfinite(v[i])) return Result<gp_Pnt>::failure(ErrorCode::InvalidInput, std::string(names[i]) + "(t) is not finite");
            }
            return gp_Pnt(v[0], v[1], v[2]);
        };
        EquationCurveParams p;
        p.tMin = ctx.parameter("tMin");
        p.tMax = ctx.parameter("tMax");
        const double samples = ctx.parameter("samples");
        if (!std::isfinite(samples) || std::abs(samples - std::round(samples)) > 1e-9)
            return fail(ErrorCode::InvalidInput, "the number of segments must be a whole number, got " + num(samples));
        p.samples = static_cast<int>(std::llround(samples));
        p.tolerance = ctx.parameter("tolerance");
        p.closed = ctx.option("closed") == "true";
        auto r = equationCurve(fn, p);
        if (!r) return fail(r.error().code, "equation curve: " + r.error().message);
        auto res = finishCurve(ctx.featureId(), "equation", r.value().edge, 1e-6, std::nullopt, r.value().deviation);
        if (!res) return res;
        if (p.samples < r.value().samples)
            res.value().warnings.push_back("the equation curve needed " + std::to_string(r.value().samples) + " segments to stay within the tolerance");
        return res;
    }
};

// ---------------------------------------------------------------- split line

class SplitLineFeature final : public Feature {
public:
    std::string type() const override { return "SplitLine"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"tolerance", "0.0001"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"curve", curveOrSketch(), false}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "split line needs an existing body");
        auto curve = linkedCurveShape(ctx, "curve");
        if (!curve) return fail(curve.error().code, curve.error().message);
        std::vector<TopoDS_Face> faces;
        for (const auto& f : ctx.references("faces")) faces.push_back(TopoDS::Face(f));
        auto r = splitFacesByCurve(ctx.input().shape(), faces, curve.value(), ctx.parameter("tolerance"));
        if (!r) return fail(r.error().code, "split line: " + r.error().message);
        return bodyOutput(std::move(r).value(), std::nullopt);
    }
};

// ---------------------------------------------------------------- spring

class SpringFeature final : public Feature {
public:
    std::string type() const override { return "Spring"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"wireDiameter", "2"}, {"meanDiameter", "12"}, {"pitch", "4"},      {"turns", "6"},
                {"height", "24"},      {"taperAngle", "0"},    {"startAngle", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return axisReferenceSlots(); }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"mode", {"newBody", "boss", "cut"}},
                {"definition", {"pitchTurns", "heightPitch", "heightTurns"}},
                {"hand", {"right", "left"}},
                {"axis", {"Z", "X", "Y", "face", "edge", "datum", "sketch"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return axisLinkSlots(); }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto frame = helixFrameOf(ctx, false);
        if (!frame) return fail(frame.error().code, frame.error().message);
        SpringParams sp;
        sp.helix.definition = definitionOf(ctx.option("definition"));
        sp.helix.radius = 0.5 * ctx.parameter("meanDiameter");
        sp.helix.pitch = ctx.parameter("pitch");
        sp.helix.turns = ctx.parameter("turns");
        sp.helix.height = ctx.parameter("height");
        sp.helix.taperAngle = ctx.parameter("taperAngle") * kDeg;
        sp.helix.leftHand = ctx.option("hand") == "left";
        sp.helix.startAngle = ctx.parameter("startAngle") * kDeg;
        sp.helix.frame = frame.value().frame;
        sp.wireDiameter = ctx.parameter("wireDiameter");
        sp.mode = featureModeFromString(ctx.option("mode")).value_or(FeatureMode::NewBody);
        TopoDS_Shape target = ctx.input().isNull() ? TopoDS_Shape() : ctx.input().shape();
        auto r = spring(target, sp);
        if (!r) return fail(r.error().code, "spring: " + r.error().message);
        return bodyOutput(std::move(r).value(), sp.mode);
    }
};

// ---------------------------------------------------------------- modeled thread

class ModeledThreadFeature final : public Feature {
public:
    std::string type() const override { return "ModeledThread"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"thread", "0"}, {"pitch", "0"}, {"length", "0"}, {"offset", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"hand", {"right", "left"}},
                {"type", {"auto", "external", "internal"}},
                {"ends", {"stop", "runOut"}},
                {"entry", {"min", "max"}}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "a modeled thread needs an existing body");
        const TopoDS_Face face = TopoDS::Face(ctx.references("face").front());
        auto info = threadFaceInfo(face);
        if (!info) return fail(info.error().code, info.error().message);
        ModeledThreadParams p;
        const std::string& type = ctx.option("type");
        if (type != "auto") p.internal = type == "internal";
        const bool internal = p.internal.value_or(info.value().internal);
        const double diameter = 2.0 * info.value().radius;
        const double wanted = ctx.parameter("thread");
        const double pitch = ctx.parameter("pitch");
        if (pitch < 0.0 || !std::isfinite(pitch)) return fail(ErrorCode::InvalidInput, "the thread pitch must be 0 (coarse) or greater, got " + num(pitch));
        // Size: the given diameter, otherwise the metric size that suits the face.
        std::optional<ThreadSize> size;
        if (wanted > 0.0) {
            auto s = threadSize(ThreadFamily::Metric, lowerNum(wanted), pitch);
            if (!s) return fail(s.error().code, "thread: " + s.error().message);
            size = s.value();
        } else {
            for (const std::string& label : threadSizeLabels(ThreadFamily::Metric)) {
                auto s = threadSize(ThreadFamily::Metric, label, pitch);
                if (!s) continue;
                const double P = s.value().pitch;
                bool fits;
                if (!internal) {
                    fits = std::abs(diameter - s.value().nominal) <= 0.04 * P;
                } else {
                    auto prof = metricProfile(s.value().nominal, P);
                    if (!prof) continue;
                    const double D1 = prof.value().minor;
                    fits = diameter >= D1 - 0.05 * P && diameter <= D1 + 0.5 * (s.value().nominal - D1);
                }
                if (fits) {
                    size = s.value();
                    break;
                }
            }
            if (!size)
                return fail(ErrorCode::InvalidInput, "no metric thread size suits the " + std::string(internal ? "hole" : "shaft") + " of diameter " +
                                                         num(diameter) + " mm: set the parameter 'thread'");
        }
        p.nominal = size->nominal;
        p.pitch = size->pitch;
        p.hand = ctx.option("hand") == "left" ? ThreadHand::Left : ThreadHand::Right;
        p.offset = ctx.parameter("offset");
        const double length = ctx.parameter("length");
        p.length = length > 0.0 ? length : info.value().length - p.offset;
        p.runOut = ctx.option("ends") == "runOut";
        p.fromMaxEnd = ctx.option("entry") == "max";
        auto r = modeledThread(ctx.input().shape(), face, p);
        if (!r) return fail(r.error().code, r.error().message);
        return bodyOutput(std::move(r).value(), FeatureMode::Cut);
    }
};

}  // namespace

Result<TopoDS_Shape> linkedCurveShape(const FeatureContext& ctx, const char* slot) {
    const LinkedFeature* l = ctx.link(slot);
    if (!l) return Error{ErrorCode::InvalidInput, std::string("link '") + slot + "' is not set"};
    if (l->curve) return l->curve->shape;
    if (l->sketch) return sketchWire(*l);
    return Error{ErrorCode::InvalidInput, std::string("link '") + slot + "' must name a curve or a sketch"};
}

std::vector<std::string> curveLinkTypes() { return curveNodeTypes(); }

void addCurveFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("Helix", [] { return std::make_unique<HelixFeature>(); });
    all.emplace_back("CurveThroughPoints", [] { return std::make_unique<CurveThroughPointsFeature>(); });
    all.emplace_back("ProjectedCurve", [] { return std::make_unique<ProjectedCurveFeature>(); });
    all.emplace_back("IntersectionCurve", [] { return std::make_unique<IntersectionCurveFeature>(); });
    all.emplace_back("CompositeCurve", [] { return std::make_unique<CompositeCurveFeature>(); });
    all.emplace_back("EquationCurve", [] { return std::make_unique<EquationCurveFeature>(); });
    all.emplace_back("SplitLine", [] { return std::make_unique<SplitLineFeature>(); });
    all.emplace_back("Spring", [] { return std::make_unique<SpringFeature>(); });
    all.emplace_back("ModeledThread", [] { return std::make_unique<ModeledThreadFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
