// Surface nodes of the part document (B4a, docs/modeling/SURFACES.md): PlanarSurface, FillSurface,
// OffsetSurface, ExtendSurface, KnitSurface, ThickenSurface, and (B4b) TrimSurface, CutWithSurface, ReplaceFace,
// RuledSurface, DeleteFace, MidSurface, and the shared part of the "result: surface"
// option of Extrude, Revolve, Sweep and Loft.

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"
#include "../features/surface_common.hpp"

#include <bendcore/modeling/surfaces.hpp>

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <gp_Trsf.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::modeling {

namespace features {

namespace {

using detail::fail;
namespace fc = ::bendcore::modeling::detail;

FeatureMode modeOf(const FeatureContext& ctx) {
    return featureModeFromString(ctx.option("mode")).value_or(FeatureMode::Boss);
}

// Wire of an open sketch with the names of its edges.
Result<std::pair<TopoDS_Wire, std::shared_ptr<const NamedShape>>> openPathOf(const LinkedFeature& link) {
    using R = Result<std::pair<TopoDS_Wire, std::shared_ptr<const NamedShape>>>;
    const SketchResult& sk = *link.sketch;
    double scale = 1.0;
    for (const auto& p : sk.points) scale = std::max({scale, std::abs(p.x), std::abs(p.y)});
    auto path = buildSketchPath(sk.placement, sk.curves, ProfileOptions{1e-6 * scale});
    if (!path) return R::failure(path.error().code, "sketch '" + link.id + "': " + path.error().message);
    NamingRequest req;
    req.featureId = link.id;
    req.result = path.value().wire;
    for (std::size_t k = 0; k < path.value().edges.size(); ++k)
        req.roles.push_back({path.value().edges[k], "E" + std::to_string(path.value().entities[k])});
    auto named = buildNamedShape(req);
    if (!named) return R::failure(named.error().code, named.error().message);
    return std::make_pair(path.value().wire, std::make_shared<const NamedShape>(std::move(named).value()));
}

// Elements of the part chosen by a reference slot of the given kind (empty slot: an error).
Result<std::vector<TopoDS_Face>> facesOf(const FeatureContext& ctx, const char* slot, const char*) {
    using R = Result<std::vector<TopoDS_Face>>;
    const auto& refs = ctx.references(slot);
    if (refs.empty()) return R::failure(ErrorCode::InvalidInput, std::string("no faces chosen: choose them in '") + slot + "'");
    std::vector<TopoDS_Face> faces;
    for (const auto& r : refs) faces.push_back(TopoDS::Face(r));
    return faces;
}

Result<std::vector<TopoDS_Edge>> edgesOf(const FeatureContext& ctx, const char* slot, const char*) {
    using R = Result<std::vector<TopoDS_Edge>>;
    const auto& refs = ctx.references(slot);
    if (refs.empty()) return R::failure(ErrorCode::InvalidInput, std::string("no edges chosen: choose them in '") + slot + "'");
    std::vector<TopoDS_Edge> edges;
    for (const auto& r : refs) edges.push_back(TopoDS::Edge(r));
    return edges;
}

Result<FeatureOutput> checkedDistance(const FeatureContext& ctx, const char* name, double& v) {
    v = ctx.parameter(name);
    if (!std::isfinite(v) || v == 0.0) return fail(ErrorCode::InvalidInput, "the offset distance must be a non-zero number");
    return FeatureOutput{};
}

// ---------------------------------------------------------------- planar surface

class PlanarSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "PlanarSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, true}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"source", {"sketch", "edges"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, true}}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        std::vector<std::vector<TopoDS_Wire>> contours;
        std::optional<gp_Pln> plane;
        FeatureOutput out;
        if (ctx.option("source") == "edges") {
            const auto& refs = ctx.references("edges");
            if (refs.empty()) return fail(ErrorCode::InvalidInput, "planar surface needs edges: choose a closed chain in 'edges'");
            auto w = chainEdges(refs);
            if (!w) return fail(w.error().code, "planar surface: " + w.error().message);
            contours.push_back({w.value()});
        } else {
            const LinkedFeature* sk = ctx.link("sketch");
            if (!sk || !sk->sketch) return fail(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
            if (!sk->sketch->faces) return fail(ErrorCode::InvalidInput, "sketch '" + sk->id + "' has no closed contour for a planar surface");
            for (std::size_t i = 0; i < sk->sketch->faces->count(ElementKind::Face); ++i) {
                Profile pr{TopoDS::Face(sk->sketch->faces->element(ElementKind::Face, i)), sk->sketch->placement.frame()};
                contours.push_back(contourOfProfile(pr).wires);
            }
            plane = gp_Pln(sk->sketch->placement.frame());
            out.namingInputs.push_back(sk->sketch->faces);
        }
        auto res = planarSurface(ctx.input().shape(), contours, plane);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput r = surfaceOutput(std::move(res).value());
        r.namingInputs = std::move(out.namingInputs);
        return r;
    }
};

// ---------------------------------------------------------------- fill

class FillSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "FillSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"edges", ElementKind::Edge, true, false}, {"supports", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"continuity", {"G0", "G1", "G2"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"constraint", {"Sketch"}, true}}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto edges = edgesOf(ctx, "edges", "fill");
        if (!edges) return edges.error();
        const std::string& c = ctx.option("continuity");
        const BoundaryContinuity cont = c == "G1" ? BoundaryContinuity::G1 : c == "G2" ? BoundaryContinuity::G2 : BoundaryContinuity::G0;
        // The face of an edge: the listed supports first, then the faces of the part.
        std::vector<TopoDS_Face> supports;
        for (const auto& s : ctx.references("supports")) supports.push_back(TopoDS::Face(s));
        TopTools_IndexedDataMapOfShapeListOfShape ancestors;
        TopExp::MapShapesAndAncestors(ctx.input().shape(), TopAbs_EDGE, TopAbs_FACE, ancestors);
        std::vector<FillEdge> fill;
        for (const auto& e : edges.value()) {
            FillEdge fe;
            fe.edge = e;
            fe.continuity = cont;
            if (cont != BoundaryContinuity::G0) {
                for (const auto& f : supports) {
                    if (fc::containsSubShape(f, e)) {
                        fe.support = f;
                        break;
                    }
                }
                if (fe.support.IsNull() && ancestors.Contains(e)) {
                    const auto& list = ancestors.FindFromKey(e);
                    if (list.Extent() == 1) fe.support = TopoDS::Face(list.First());
                }
                if (fe.support.IsNull())
                    return fail(ErrorCode::InvalidInput, "fill with the condition " + c + ": an edge has no unique face to follow, choose it in 'supports'");
            }
            fill.push_back(std::move(fe));
        }
        std::vector<TopoDS_Shape> constraints;
        FeatureOutput names;
        if (const LinkedFeature* sk = ctx.link("constraint")) {
            if (!sk->sketch) return fail(ErrorCode::InvalidInput, "link 'constraint' must name a sketch");
            auto path = openPathOf(*sk);
            if (!path) return fail(path.error().code, "fill constraint: " + path.error().message);
            constraints.push_back(path.value().first);
            names.namingInputs.push_back(path.value().second);
        }
        auto res = fillSurface(ctx.input().shape(), fill, constraints);
        if (!res) return fail(res.error().code, "fill: " + res.error().message);
        FeatureOutput out = surfaceOutput(std::move(res).value());
        out.namingInputs = std::move(names.namingInputs);
        return out;
    }
};

// ---------------------------------------------------------------- offset

class OffsetSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "OffsetSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"distance", "5"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"flip", {"false", "true"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "offset surface");
        if (!faces) return faces.error();
        double d = 0.0;
        if (auto st = checkedDistance(ctx, "distance", d); !st) return st;
        if (ctx.option("flip") == "true") d = -d;
        auto res = offsetSurface(ctx.input().shape(), faces.value(), d);
        if (!res) return fail(res.error().code, res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};

// ---------------------------------------------------------------- extend

class ExtendSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "ExtendSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"distance", "5"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"type", {"sameSurface", "linear"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto edges = edgesOf(ctx, "edges", "extend surface");
        if (!edges) return edges.error();
        const double d = ctx.parameter("distance");
        if (!(std::isfinite(d) && d > 0.0)) return fail(ErrorCode::InvalidInput, "the extension distance must be positive");
        auto res = extendSurface(ctx.input().shape(), edges.value(), d,
                                 ctx.option("type") == "linear" ? ExtendMode::Linear : ExtendMode::SameSurface);
        if (!res) return fail(res.error().code, res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};

// ---------------------------------------------------------------- knit

class KnitSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "KnitSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"tolerance", "0.001"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"solid", {"false", "true"}}, {"mode", {"newBody", "boss", "cut"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "knit");
        if (!faces) return faces.error();
        const bool solid = ctx.option("solid") == "true";
        KnitReport report;
        auto res = knitSurface(ctx.input().shape(), faces.value(), ctx.parameter("tolerance"), solid, modeOf(ctx), &report);
        if (!res) {
            // The names of the free edges: the interface highlights them.
            std::string names;
            for (const auto& e : report.freeEdges) {
                const auto idx = ctx.input().indexOf(ElementKind::Edge, e);
                if (!idx) continue;
                if (!names.empty()) names += ", ";
                names += ctx.input().record(ElementKind::Edge, *idx).name;
            }
            return fail(res.error().code, names.empty() ? res.error().message : res.error().message + "; free edges: " + names);
        }
        return surfaceOutput(std::move(res).value());
    }
};

// ---------------------------------------------------------------- thicken

class ThickenSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "ThickenSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"thickness", "2"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"side", {"outside", "inside", "bothSides"}}, {"mode", {"newBody", "boss", "cut"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "thicken");
        if (!faces) return faces.error();
        const double t = ctx.parameter("thickness");
        if (!(std::isfinite(t) && t > 0.0)) return fail(ErrorCode::InvalidInput, "the thickness must be positive");
        const std::string& s = ctx.option("side");
        auto res = thickenSurface(ctx.input().shape(), faces.value(), t,
                                  s == "inside" ? ThickenSide::Inside : s == "bothSides" ? ThickenSide::Both : ThickenSide::Outside,
                                  modeOf(ctx));
        if (!res) return fail(res.error().code, res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};


// ---------------------------------------------------------------- B4b: the surface operations on bodies

constexpr double kDeg = M_PI / 180.0;

// Faces of a reference slot that may stay empty.
std::vector<TopoDS_Face> optionalFacesOf(const FeatureContext& ctx, const char* slot) {
    std::vector<TopoDS_Face> faces;
    for (const auto& r : ctx.references(slot)) faces.push_back(TopoDS::Face(r));
    return faces;
}

// Names of the faces in the input of the node: "F3, F5" (the interface highlights them).
std::string faceNames(const FeatureContext& ctx, const std::vector<TopoDS_Face>& faces) {
    std::string names;
    for (const auto& f : faces) {
        const auto idx = ctx.input().indexOf(ElementKind::Face, f);
        if (!idx) continue;
        if (!names.empty()) names += ", ";
        names += ctx.input().record(ElementKind::Face, *idx).name;
    }
    return names;
}

Result<FeatureOutput> failWithFaces(const FeatureContext& ctx, const Result<FeatureResult>& res, const std::vector<TopoDS_Face>& faces) {
    const std::string names = faceNames(ctx, faces);
    return fail(res.error().code, names.empty() ? res.error().message : res.error().message + "; faces: " + names);
}

SurfaceSide sideOf(const std::string& v) {
    return v == "negative" ? SurfaceSide::Negative : v == "all" ? SurfaceSide::All : SurfaceSide::Positive;
}

// A square face of the plane that covers the part with a margin.
TopoDS_Face planeCovering(const gp_Pln& pln, const TopoDS_Shape& part, double size) {
    Bnd_Box box;
    BRepBndLib::Add(part, box);
    gp_Pnt c = pln.Location();
    if (!box.IsVoid()) {
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        c = gp_Pnt((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
    }
    const gp_Vec d(pln.Location(), c);
    const double u = d.Dot(gp_Vec(pln.XAxis().Direction())), v = d.Dot(gp_Vec(pln.YAxis().Direction()));
    return TopoDS::Face(BRepBuilderAPI_MakeFace(pln, u - size, u + size, v - size, v + size).Face());
}

// The tool of a trim: faces of surface bodies, a plane as large as the part, or the curves of a sketch swept
// through the part along the normal of the sketch.
Result<std::vector<TopoDS_Face>> trimToolFaces(const FeatureContext& ctx, std::vector<std::shared_ptr<const NamedShape>>& names) {
    using R = Result<std::vector<TopoDS_Face>>;
    const std::string& tool = ctx.option("tool");
    const TopoDS_Shape& part = ctx.input().shape();
    const double size = 2.0 * std::max(1.0, fc::boundingDiagonal({part})) + std::abs(ctx.parameter("offset"));
    if (tool == "surface") {
        auto faces = facesOf(ctx, "tools", "trim");
        if (!faces) return R::failure(faces.error().code, "trim: " + faces.error().message);
        return faces.value();
    }
    if (tool == "sketch") {
        const LinkedFeature* sk = ctx.link("sketch");
        if (!sk || !sk->sketch) return R::failure(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
        auto path = openPathOf(*sk);
        if (!path) return R::failure(path.error().code, "trim sketch: " + path.error().message);
        names.push_back(path.value().second);
        const gp_Dir n = sk->sketch->placement.frame().Direction();
        const double offset = ctx.parameter("offset");
        gp_Trsf back;
        back.SetTranslation(gp_Vec(n) * (offset - size));
        const TopoDS_Shape start = BRepBuilderAPI_Transform(path.value().first, back, true).Shape();
        const TopoDS_Shape swept = BRepPrimAPI_MakePrism(start, gp_Vec(n) * (2.0 * size)).Shape();
        std::vector<TopoDS_Face> faces = uniqueFacesOf(swept);
        if (faces.empty()) return R::failure(ErrorCode::OperationFailed, "trim: the sketch gives no surface");
        return faces;
    }
    auto pln = planeFromOption(ctx, tool == "planeFace" ? "face" : tool, "tools", "plane");
    if (!pln) return R::failure(pln.error().code, pln.error().message);
    gp_Pln moved = pln.value();
    const double offset = ctx.parameter("offset");
    if (offset != 0.0) moved.Translate(gp_Vec(moved.Axis().Direction()) * offset);
    return std::vector<TopoDS_Face>{planeCovering(moved, part, size)};
}

class TrimSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "TrimSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"offset", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"faces", ElementKind::Face, true, false}, {"tools", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"trim", {"byTool", "mutual"}},
                {"tool", {"surface", "XY", "XZ", "YZ", "planeFace", "datum", "sketch"}},
                {"keep", {"positive", "negative", "all"}},
                {"keepTool", {"positive", "negative", "all"}},
                {"extend", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"sketch", {"Sketch"}, true}, {"plane", {"DatumPlane", "DatumCsys"}, true}};
    }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "trim");
        if (!faces) return faces.error();
        TrimParams p;
        p.faces = faces.value();
        p.mutual = ctx.option("trim") == "mutual";
        p.keep = sideOf(ctx.option("keep"));
        p.keepTool = sideOf(ctx.option("keepTool"));
        p.extend = ctx.option("extend") == "true";
        FeatureOutput names;
        if (p.mutual) {
            auto tools = facesOf(ctx, "tools", "mutual trim");
            if (!tools) return tools.error();
            p.tools = tools.value();
        } else {
            auto tools = trimToolFaces(ctx, names.namingInputs);
            if (!tools) return fail(tools.error().code, tools.error().message);
            p.tools = tools.value();
        }
        auto res = trimSurface(ctx.input().shape(), p);
        if (!res) return fail(res.error().code, res.error().message);
        FeatureOutput out = surfaceOutput(std::move(res).value());
        out.namingInputs = std::move(names.namingInputs);
        return out;
    }
};

class CutWithSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "CutWithSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bodies", ElementKind::Face, true, true}, {"tools", ElementKind::Face, true, false}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"flip", {"false", "true"}}, {"extend", {"false", "true"}}, {"keepSurface", {"true", "false"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto tools = facesOf(ctx, "tools", "cut with a surface");
        if (!tools) return tools.error();
        CutParams p;
        p.tools = tools.value();
        p.flip = ctx.option("flip") == "true";
        p.extend = ctx.option("extend") == "true";
        p.keepSurface = ctx.option("keepSurface") != "false";
        const PartBodies pb = partBodiesOf(ctx.input().shape());
        for (const auto& f : ctx.references("bodies")) {
            bool found = false;
            for (const auto& s : pb.solids)
                if (fc::containsSubShape(s, f)) {
                    p.bodies.push_back(s);
                    found = true;
                    break;
                }
            if (!found) return fail(ErrorCode::InvalidInput, "a chosen face belongs to no solid body");
        }
        auto res = cutWithSurface(ctx.input().shape(), p);
        if (!res) return fail(res.error().code, res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};

class ReplaceFaceFeature final : public Feature {
public:
    std::string type() const override { return "ReplaceFace"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"faces", ElementKind::Face, true, false}, {"tools", ElementKind::Face, true, false}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"keepSurface", {"false", "true"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "replace face");
        if (!faces) return faces.error();
        auto tools = facesOf(ctx, "tools", "replace face");
        if (!tools) return tools.error();
        FaceReport report;
        auto res = replaceFace(ctx.input().shape(), faces.value(), tools.value(), ctx.option("keepSurface") == "true", &report);
        if (!res) return failWithFaces(ctx, res, report.faces);
        return surfaceOutput(std::move(res).value());
    }
};

class RuledSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "RuledSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"length", "10"}, {"angle", "45"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"edges", ElementKind::Edge, true, false}, {"supports", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"ruling", {"normal", "tangent", "angle"}}, {"flip", {"false", "true"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto edges = edgesOf(ctx, "edges", "ruled surface");
        if (!edges) return edges.error();
        RuledParams p;
        const std::string& t = ctx.option("ruling");
        p.type = t == "tangent" ? RuledType::Tangent : t == "angle" ? RuledType::Angle : RuledType::Normal;
        p.length = ctx.parameter("length");
        p.angle = ctx.parameter("angle") * kDeg;
        p.flip = ctx.option("flip") == "true";
        p.supports = optionalFacesOf(ctx, "supports");
        if (!(std::isfinite(p.length) && p.length > 0.0)) return fail(ErrorCode::InvalidInput, "the length of the ruled surface must be positive");
        auto res = ruledSurface(ctx.input().shape(), edges.value(), p);
        if (!res) return fail(res.error().code, res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};

class DeleteFaceFeature final : public Feature {
public:
    std::string type() const override { return "DeleteFace"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"hole", {"patch", "open"}}, {"continuity", {"G0", "G1", "G2"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = facesOf(ctx, "faces", "delete face");
        if (!faces) return faces.error();
        const std::string& c = ctx.option("continuity");
        auto res = deleteFace(ctx.input().shape(), faces.value(), ctx.option("hole") == "open" ? PatchMode::Open : PatchMode::Patch,
                              c == "G1" ? BoundaryContinuity::G1 : c == "G2" ? BoundaryContinuity::G2 : BoundaryContinuity::G0);
        if (!res) return fail(res.error().code, res.error().message);
        return surfaceOutput(std::move(res).value());
    }
};

class MidSurfaceFeature final : public Feature {
public:
    std::string type() const override { return "MidSurface"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"threshold", "10"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bodies", ElementKind::Face, true, true}, {"faces", ElementKind::Face, true, true}, {"faces2", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"pairs", {"auto", "manual"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {}; }
    bool usesSurfaceBodies() const override { return true; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        std::vector<std::pair<TopoDS_Face, TopoDS_Face>> pairs;
        if (ctx.option("pairs") == "manual") {
            const auto first = optionalFacesOf(ctx, "faces"), second = optionalFacesOf(ctx, "faces2");
            if (first.empty() || first.size() != second.size())
                return fail(ErrorCode::InvalidInput, "mid surface: choose the same number of faces in 'faces' and 'faces2', one pair after another");
            for (std::size_t i = 0; i < first.size(); ++i) pairs.emplace_back(first[i], second[i]);
        } else {
            const PartBodies pb = partBodiesOf(ctx.input().shape());
            std::vector<TopoDS_Shape> bodies;
            for (const auto& f : ctx.references("bodies")) {
                bool found = false;
                for (const auto& s : pb.solids)
                    if (fc::containsSubShape(s, f)) {
                        bodies.push_back(s);
                        found = true;
                        break;
                    }
                if (!found) return fail(ErrorCode::InvalidInput, "a chosen face belongs to no solid body");
            }
            const double threshold = ctx.parameter("threshold");
            auto found = findMidSurfacePairs(ctx.input().shape(), bodies, threshold);
            if (!found) return fail(found.error().code, found.error().message);
            if (found.value().empty())
                return fail(ErrorCode::OperationFailed, "mid surface: no pair of parallel faces within the thickness threshold " + detail::num(threshold) + " mm");
            for (const auto& m : found.value()) pairs.emplace_back(m.first, m.second);
        }
        FaceReport report;
        auto res = midSurface(ctx.input().shape(), pairs, &report);
        if (!res) return failWithFaces(ctx, res, report.faces);
        return surfaceOutput(std::move(res).value());
    }
};

}  // namespace

FeatureOutput surfaceOutput(FeatureResult r) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    for (auto& [element, role] : r.roles) out.roles.push_back({element, role, {}});
    out.surface = true;
    return out;
}

Result<std::vector<SurfaceContour>> surfaceContoursOf(const FeatureContext& ctx, const char* slot,
                                                      std::vector<std::shared_ptr<const NamedShape>>& names) {
    using R = Result<std::vector<SurfaceContour>>;
    const LinkedFeature* sk = ctx.link(slot);
    if (!sk || !sk->sketch) return R::failure(ErrorCode::InvalidInput, std::string("link '") + slot + "' must name a sketch");
    std::vector<SurfaceContour> out;
    if (sk->sketch->faces) {
        for (std::size_t i = 0; i < sk->sketch->faces->count(ElementKind::Face); ++i)
            out.push_back(contourOfProfile(Profile{TopoDS::Face(sk->sketch->faces->element(ElementKind::Face, i)),
                                                   sk->sketch->placement.frame()}));
        names.push_back(sk->sketch->faces);
        return out;
    }
    auto path = openPathOf(*sk);
    if (!path) return R::failure(path.error().code, path.error().message);
    SurfaceContour c;
    c.wires = {path.value().first};
    c.placement = sk->sketch->placement.frame();
    out.push_back(std::move(c));
    names.push_back(path.value().second);
    return out;
}

Result<FeatureOutput> surfaceThroughContours(
    const FeatureContext& ctx, const char* slot, const char* what,
    const std::function<Result<FeatureResult>(const SurfaceContour&, const TopoDS_Shape&)>& op) {
    std::vector<std::shared_ptr<const NamedShape>> names;
    auto contours = surfaceContoursOf(ctx, slot, names);
    if (!contours) return fail(contours.error().code, std::string(what) + ": " + contours.error().message);
    TopoDS_Shape body = ctx.input().shape();
    fc::History history = fc::newHistory();
    FeatureOutput out;
    const bool several = contours.value().size() > 1;
    for (std::size_t i = 0; i < contours.value().size(); ++i) {
        Result<FeatureResult> step = op(contours.value()[i], body);
        if (!step) {
            const std::string where = several ? " (region " + std::to_string(i + 1) + ")" : "";
            return fail(step.error().code, std::string(what) + where + ": " + step.error().message);
        }
        fc::mergeInto(history, step.value().history);
        body = step.value().shape;
        out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
        for (auto& [element, role] : step.value().roles)
            out.roles.push_back({element, several ? role + ";R" + std::to_string(i + 1) : role, {}});
    }
    out.shape = body;
    out.history = history;
    out.surface = true;
    out.namingInputs = std::move(names);
    return out;
}

void addSurfaceFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("PlanarSurface", [] { return std::make_unique<PlanarSurfaceFeature>(); });
    all.emplace_back("FillSurface", [] { return std::make_unique<FillSurfaceFeature>(); });
    all.emplace_back("OffsetSurface", [] { return std::make_unique<OffsetSurfaceFeature>(); });
    all.emplace_back("ExtendSurface", [] { return std::make_unique<ExtendSurfaceFeature>(); });
    all.emplace_back("KnitSurface", [] { return std::make_unique<KnitSurfaceFeature>(); });
    all.emplace_back("ThickenSurface", [] { return std::make_unique<ThickenSurfaceFeature>(); });
    all.emplace_back("TrimSurface", [] { return std::make_unique<TrimSurfaceFeature>(); });
    all.emplace_back("CutWithSurface", [] { return std::make_unique<CutWithSurfaceFeature>(); });
    all.emplace_back("ReplaceFace", [] { return std::make_unique<ReplaceFaceFeature>(); });
    all.emplace_back("RuledSurface", [] { return std::make_unique<RuledSurfaceFeature>(); });
    all.emplace_back("DeleteFace", [] { return std::make_unique<DeleteFaceFeature>(); });
    all.emplace_back("MidSurface", [] { return std::make_unique<MidSurfaceFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
