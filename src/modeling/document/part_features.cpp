// Body features of the part document on top of src/modeling/features/
// (docs/modeling/PART_DOCUMENT.md, section "Операции").

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/modeling/dress_up.hpp>
#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/reference_geometry.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Circ.hxx>

#include <cmath>
#include <stdexcept>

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

FeatureMode modeOf(const FeatureContext& ctx) {
    return featureModeFromString(ctx.option("mode")).value_or(FeatureMode::Boss);
}

TopoDS_Shape compound(const std::vector<TopoDS_Shape>& shapes) {
    if (shapes.size() == 1) return shapes.front();
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const auto& s : shapes) b.Add(c, s);
    return c;
}

// Faces of the sketch regions in the order of the named face shape.
Result<std::vector<TopoDS_Face>> profileFaces(const LinkedFeature* sketch) {
    using R = Result<std::vector<TopoDS_Face>>;
    if (!sketch || !sketch->sketch) return R::failure(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
    if (!sketch->sketch->faces) {
        return R::failure(ErrorCode::InvalidInput, "sketch '" + sketch->id + "' has no closed profile");
    }
    std::vector<TopoDS_Face> out;
    for (std::size_t i = 0; i < sketch->sketch->faces->count(ElementKind::Face); ++i) {
        out.push_back(TopoDS::Face(sketch->sketch->faces->element(ElementKind::Face, i)));
    }
    return out;
}

// Applies an operation to every profile face in turn, composing the histories.
template <class Op>
Result<FeatureOutput> sweepRegions(const FeatureContext& ctx, const char* what, FeatureMode mode, Op op) {
    const LinkedFeature* sk = ctx.link("sketch");
    auto faces = profileFaces(sk);
    if (!faces) return faces.error();
    TopoDS_Shape body = ctx.input().shape();
    fc::History history = fc::newHistory();
    std::vector<TopoDS_Shape> tools;
    FeatureOutput out;
    for (std::size_t i = 0; i < faces.value().size(); ++i) {
        Profile profile{faces.value()[i], sk->sketch->placement.frame()};
        Result<FeatureResult> step = op(profile, body);
        if (!step) {
            std::string where = faces.value().size() > 1 ? " (region " + std::to_string(i + 1) + ")" : "";
            return fail(step.error().code, std::string(what) + where + ": " + step.error().message);
        }
        fc::mergeInto(history, step.value().history);
        body = step.value().shape;
        tools.push_back(step.value().tool);
        out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
    }
    out.shape = body;
    out.history = history;
    out.tool = compound(tools);
    out.toolMode = mode;
    out.namingInputs.push_back(sk->sketch->faces);
    return out;
}

// ---------------------------------------------------------------- extrude

class ExtrudeFeature final : public Feature {
public:
    std::string type() const override { return "Extrude"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"distance", "10"}, {"distance2", "0"}, {"draftAngle", "0"}, {"thickness", "1"},
                {"draftAngle2", "0"}, {"startOffset", "0"}, {"endOffset", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"limit", ElementKind::Face, false, true},
                {"startFace", ElementKind::Face, false, true},
                {"startVertex", ElementKind::Vertex, false, true},
                {"endVertex", ElementKind::Vertex, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return withMode({{"extent", {"blind", "symmetric", "twoSided", "throughAll", "throughAllBoth", "upToFace", "upToSurface",
                                     "upToVertex", "upToBody", "offsetFromFace"}},
                         {"reversed", {"false", "true"}},
                         {"draftDirection", {"inward", "outward"}},
                         {"thin", {"none", "inside", "outside"}},
                         {"start", {"sketchPlane", "offset", "vertex", "surface"}},
                         {"draftDirection2", {"inward", "outward"}},
                         {"result", {"solid", "surface"}},
                         {"caps", {"false", "true"}},
                         // Id of an external reference (a face of another component): the limit of the up-to extents.
                         {"limitExternal", {""}, true}});
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, false}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        ExtrudeParams p;
        p.mode = modeOf(ctx);
        const std::string& e = ctx.option("extent");
        p.extent = e == "symmetric"        ? ExtentType::Symmetric
                   : e == "twoSided"       ? ExtentType::TwoSided
                   : e == "throughAll"     ? ExtentType::ThroughAll
                   : e == "throughAllBoth" ? ExtentType::ThroughAllBoth
                   : e == "upToFace"       ? ExtentType::UpToFace
                   : e == "upToSurface"    ? ExtentType::UpToSurface
                   : e == "upToVertex"     ? ExtentType::UpToVertex
                   : e == "upToBody"       ? ExtentType::UpToBody
                   : e == "offsetFromFace" ? ExtentType::OffsetFromFace
                                           : ExtentType::Blind;
        p.distance = ctx.parameter("distance");
        p.distance2 = ctx.parameter("distance2");
        p.reversed = ctx.option("reversed") == "true";
        p.draftAngle = ctx.parameter("draftAngle") * kDeg;
        p.draftDirection = ctx.option("draftDirection") == "outward" ? DraftDirection::Outward : DraftDirection::Inward;
        if (ctx.option("thin") != "none") {
            p.thin = ThinWall{ctx.parameter("thickness"), ctx.option("thin") == "outside" ? ThinSide::Outside : ThinSide::Inside};
        }
        p.draftAngle2 = ctx.parameter("draftAngle2") * kDeg;
        p.draftDirection2 = ctx.option("draftDirection2") == "outward" ? DraftDirection::Outward : DraftDirection::Inward;
        p.endOffset = ctx.parameter("endOffset");
        p.startOffset = ctx.parameter("startOffset");
        if (ctx.option("result") == "surface") {
            // A surface by extrusion of an open or a closed contour (docs/modeling/SURFACES.md).
            if (p.extent != ExtentType::Blind && p.extent != ExtentType::Symmetric && p.extent != ExtentType::TwoSided)
                return fail(ErrorCode::Unsupported, "a surface is extruded by a distance: the extents blind, symmetric and twoSided");
            if (ctx.option("thin") != "none" || p.draftAngle != 0.0 || p.draftAngle2 != 0.0)
                return fail(ErrorCode::Unsupported, "a surface extrusion has no thin wall and no draft");
            if (ctx.option("start") != "sketchPlane" && ctx.option("start") != "offset")
                return fail(ErrorCode::Unsupported, "a surface extrusion starts at the sketch plane or at an offset from it");
            SurfaceExtrudeParams sp;
            sp.extent = p.extent;
            sp.distance = p.distance;
            sp.distance2 = p.distance2;
            sp.reversed = p.reversed;
            sp.startOffset = ctx.option("start") == "offset" ? p.startOffset : 0.0;
            sp.caps = ctx.option("caps") == "true";
            return surfaceThroughContours(ctx, "sketch", "extrude surface",
                                          [&](const SurfaceContour& c, const TopoDS_Shape& body) { return extrudeSurface(c, body, sp); });
        }
        const std::string& st = ctx.option("start");
        p.start = st == "offset"    ? StartType::Offset
                  : st == "vertex"  ? StartType::Vertex
                  : st == "surface" ? StartType::Surface
                                    : StartType::SketchPlane;
        if (p.start == StartType::Vertex) {
            const auto& v = ctx.references("startVertex");
            if (v.size() != 1) return fail(ErrorCode::InvalidInput, "start from a vertex needs one 'startVertex' reference");
            p.startVertex = BRep_Tool::Pnt(TopoDS::Vertex(v.front()));
        }
        if (p.start == StartType::Surface) {
            const auto& f = ctx.references("startFace");
            if (f.size() != 1) return fail(ErrorCode::InvalidInput, "start from a surface needs one 'startFace' reference");
            p.startFace = TopoDS::Face(f.front());
        }
        if (p.extent == ExtentType::UpToVertex) {
            const auto& v = ctx.references("endVertex");
            if (v.size() != 1) return fail(ErrorCode::InvalidInput, "up-to-vertex extent needs one 'endVertex' reference");
            p.endVertex = BRep_Tool::Pnt(TopoDS::Vertex(v.front()));
        }
        if (p.extent == ExtentType::UpToFace || p.extent == ExtentType::UpToSurface || p.extent == ExtentType::OffsetFromFace) {
            if (!ctx.option("limitExternal").empty()) {
                const auto& ext = ctx.externalShapes();
                if (ext.size() != 1) return fail(ErrorCode::InvalidInput, "up-to extent needs one external face reference");
                TopoDS_Shape face;
                int count = 0;
                for (TopExp_Explorer ex(ext.front(), TopAbs_FACE); ex.More(); ex.Next(), ++count) face = ex.Current();
                if (count != 1) return fail(ErrorCode::InvalidInput, "the external limit must be one face");
                p.limit = TopoDS::Face(face);
            } else {
                const auto& limit = ctx.references("limit");
                if (limit.size() != 1) return fail(ErrorCode::InvalidInput, "up-to extent needs one 'limit' face reference");
                p.limit = TopoDS::Face(limit.front());
            }
        }
        if (p.extent == ExtentType::UpToBody) {
            // The limit body is the body of the part that owns the referenced face.
            const auto& limit = ctx.references("limit");
            if (limit.size() != 1) return fail(ErrorCode::InvalidInput, "up-to-body extent needs a 'limit' reference to a face of the body");
            for (TopExp_Explorer ex(ctx.input().shape(), TopAbs_SOLID); ex.More() && p.limitBody.IsNull(); ex.Next())
                if (fc::containsSubShape(ex.Current(), limit.front())) p.limitBody = ex.Current();
            if (p.limitBody.IsNull()) return fail(ErrorCode::InvalidInput, "the 'limit' face does not belong to a body of the part");
        }
        return sweepRegions(ctx, "extrude", p.mode,
                            [&](const Profile& profile, const TopoDS_Shape& body) { return extrude(profile, body, p); });
    }
};

// ---------------------------------------------------------------- revolve

class RevolveFeature final : public Feature {
public:
    std::string type() const override { return "Revolve"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"angle", "360"}, {"angle2", "0"}, {"axisEntity", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"axisEdge", ElementKind::Edge, false, true},
                {"limit", ElementKind::Face, false, true},
                {"vertex", ElementKind::Vertex, false, true},
                {"limit2", ElementKind::Face, false, true},
                {"vertex2", ElementKind::Vertex, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return withMode({{"extent", {"full", "angle", "symmetric", "twoSided", "upToVertex", "upToSurface"}},
                         {"axis", {"entity", "X", "Y", "Z", "edge", "datum"}},
                         {"reversed", {"false", "true"}},
                         {"extent2", {"none", "angle", "upToVertex", "upToSurface"}},
                         {"result", {"solid", "surface"}},
                         {"caps", {"false", "true"}}});
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"sketch", {"Sketch"}, false}, {"axis", {"DatumAxis"}, true}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        RevolveParams p;
        p.mode = modeOf(ctx);
        const std::string& e = ctx.option("extent");
        p.extent = e == "angle"       ? RevolveExtent::Angle
                   : e == "symmetric" ? RevolveExtent::Symmetric
                   : e == "twoSided"  ? RevolveExtent::TwoSided
                                      : RevolveExtent::Full;
        p.angle = ctx.parameter("angle") * kDeg;
        p.angle2 = ctx.parameter("angle2") * kDeg;
        p.reversed = ctx.option("reversed") == "true";
        // Ends to a vertex or a surface, or a second direction with its own end condition (A3).
        const std::string& e2 = ctx.option("extent2");
        const bool endCondition = e == "upToVertex" || e == "upToSurface";
        if (e2 != "none" && !(endCondition || e == "angle"))
            return fail(ErrorCode::InvalidInput, "the second direction is available with the angle, upToVertex or upToSurface extents");
        if (endCondition || e2 != "none") {
            auto end = [&](const std::string& kind, double angle, const char* faceSlot, const char* vertexSlot,
                           RevolveEnd& out) -> Status {
                if (kind == "angle") {
                    out.type = RevolveEndType::Angle;
                    out.angle = angle;
                } else if (kind == "upToVertex") {
                    const auto& v = ctx.references(vertexSlot);
                    if (v.size() != 1) return Error{ErrorCode::InvalidInput, std::string("up-to-vertex needs one '") + vertexSlot + "' reference"};
                    out.type = RevolveEndType::ToVertex;
                    out.vertex = BRep_Tool::Pnt(TopoDS::Vertex(v.front()));
                } else if (kind == "upToSurface") {
                    const auto& f = ctx.references(faceSlot);
                    if (f.size() != 1) return Error{ErrorCode::InvalidInput, std::string("up-to-surface needs one '") + faceSlot + "' reference"};
                    out.type = RevolveEndType::ToSurface;
                    out.face = TopoDS::Face(f.front());
                }
                return std::monostate{};
            };
            if (auto st = end(e, p.angle, "limit", "vertex", p.toward1); !st) return st.error();
            if (e2 != "none")
                if (auto st = end(e2, p.angle2, "limit2", "vertex2", p.toward2); !st) return st.error();
        }
        const std::string& axisChoice = ctx.option("axis");
        if (axisChoice == "entity") {
            const LinkedFeature* sk = ctx.link("sketch");
            if (!sk || !sk->sketch) return fail(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
            const double idv = ctx.parameter("axisEntity");
            const auto id = static_cast<SketchEntityId>(std::llround(idv));
            const SketchCurve* axisCurve = nullptr;
            for (const auto& c : sk->sketch->curves) {
                if (c.id == id) axisCurve = &c;
            }
            if (!axisCurve || !std::holds_alternative<LineSegment2d>(axisCurve->geometry)) {
                return fail(ErrorCode::InvalidInput, "axisEntity " + num(idv) + " is not a line of sketch '" + sk->id + "'");
            }
            const auto& l = std::get<LineSegment2d>(axisCurve->geometry);
            auto ax = axisThroughPoints(sk->sketch->placement.toWorld(l.start), sk->sketch->placement.toWorld(l.end));
            if (!ax) return ax.error();
            p.axis = ax.value();
        } else {
            auto ax = axisFromOption(ctx, axisChoice, "", "axisEdge", "axis");
            if (!ax) return ax.error();
            p.axis = ax.value();
        }
        if (ctx.option("result") == "surface") {
            if (e != "full" && e != "angle" && e != "symmetric" && e != "twoSided")
                return fail(ErrorCode::Unsupported, "a surface is revolved by an angle: the extents full, angle, symmetric and twoSided");
            if (e2 != "none") return fail(ErrorCode::Unsupported, "a surface revolution has no second end condition");
            SurfaceRevolveParams sp;
            sp.axis = p.axis;
            sp.extent = p.extent;
            sp.angle = p.angle;
            sp.angle2 = p.angle2;
            sp.reversed = p.reversed;
            sp.caps = ctx.option("caps") == "true";
            return surfaceThroughContours(ctx, "sketch", "revolve surface",
                                          [&](const SurfaceContour& c, const TopoDS_Shape& body) { return revolveSurface(c, body, sp); });
        }
        return sweepRegions(ctx, "revolve", p.mode,
                            [&](const Profile& profile, const TopoDS_Shape& body) { return revolve(profile, body, p); });
    }
};

// ---------------------------------------------------------------- hole

class HoleFeature final : public Feature {
public:
    std::string type() const override { return "Hole"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"diameter", "5"},  {"depth", "10"},     {"cbDiameter", "10"}, {"cbDepth", "3"}, {"csDiameter", "10"},
                {"csAngle", "90"}, {"drillAngle", "118"}, {"x", "0"},         {"y", "0"},       {"z", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"type", {"simple", "counterbore", "countersink"}},
                {"end", {"blind", "through"}},
                {"drillPoint", {"true", "false"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, true}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "hole needs an existing body");
        HoleParams p;
        const std::string& t = ctx.option("type");
        p.type = t == "counterbore" ? HoleType::Counterbore : t == "countersink" ? HoleType::Countersink : HoleType::Simple;
        p.end = ctx.option("end") == "through" ? HoleEnd::Through : HoleEnd::Blind;
        p.diameter = ctx.parameter("diameter");
        p.depth = ctx.parameter("depth");
        p.drillPoint = ctx.option("drillPoint") == "true";
        p.drillPointAngle = ctx.parameter("drillAngle") * kDeg;
        p.counterboreDiameter = ctx.parameter("cbDiameter");
        p.counterboreDepth = ctx.parameter("cbDepth");
        p.countersinkDiameter = ctx.parameter("csDiameter");
        p.countersinkAngle = ctx.parameter("csAngle") * kDeg;

        TopoDS_Face face = TopoDS::Face(ctx.references("face").front());
        auto pln = planeOfFace(face);
        if (!pln) return pln.error();
        std::vector<gp_Pnt> centers;
        if (const LinkedFeature* sk = ctx.link("sketch")) {
            if (!sk->sketch) return fail(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
            for (std::size_t k : sk->sketch->standalonePoints) {
                centers.push_back(sk->sketch->placement.toWorld(sk->sketch->points[k]));
            }
            if (centers.empty()) {
                return fail(ErrorCode::InvalidInput, "sketch '" + sk->id + "' has no standalone points for hole centres");
            }
        } else {
            centers.push_back(pointProjectedOnPlane(gp_Pnt(ctx.parameter("x"), ctx.parameter("y"), ctx.parameter("z")),
                                                    pln.value()));
        }

        TopoDS_Shape body = ctx.input().shape();
        fc::History history = fc::newHistory();
        std::vector<TopoDS_Shape> tools;
        FeatureOutput out;
        for (std::size_t k = 0; k < centers.size(); ++k) {
            auto step = hole(body, face, centers[k], p);
            if (!step) {
                std::string where = centers.size() > 1 ? " #" + std::to_string(k + 1) : "";
                return fail(step.error().code, "hole" + where + ": " + step.error().message);
            }
            addRoles(step.value().tool, centers[k], p, static_cast<int>(k + 1), centers.size() > 1, out.roles);
            // The placement face of the next hole: the image of this face in the result.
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
        out.tool = compound(tools);
        out.toolMode = FeatureMode::Cut;
        return out;
    }

private:
    // Roles of the tool faces: Wall, CounterboreWall, CounterboreFloor, Countersink, Tip,
    // Bottom, Top (prefixed with H<k>. when there are several holes).
    static void addRoles(const TopoDS_Shape& tool, const gp_Pnt& center, const HoleParams& p, int index, bool many,
                         std::vector<ElementRole>& roles) {
        const std::string prefix = many ? "H" + std::to_string(index) + "." : "";
        // The tool axis: the drilling direction is the axis of its cylindrical wall.
        gp_Dir axis;
        bool haveAxis = false;
        for (TopExp_Explorer ex(tool, TopAbs_FACE); ex.More() && !haveAxis; ex.Next()) {
            BRepAdaptor_Surface s(TopoDS::Face(ex.Current()), false);
            if (s.GetType() == GeomAbs_Cylinder) {
                axis = s.Cylinder().Axis().Direction();
                haveAxis = true;
            }
        }
        for (TopExp_Explorer ex(tool, TopAbs_FACE); ex.More(); ex.Next()) {
            const TopoDS_Face& f = TopoDS::Face(ex.Current());
            BRepAdaptor_Surface s(f, false);
            GProp_GProps g;
            BRepGProp::SurfaceProperties(f, g);
            const double along = haveAxis ? std::abs(gp_Vec(center, g.CentreOfMass()).Dot(gp_Vec(axis))) : 0.0;
            std::string role;
            switch (s.GetType()) {
                case GeomAbs_Cylinder:
                    role = std::abs(s.Cylinder().Radius() - p.diameter / 2) < 1e-7 ? "Wall" : "CounterboreWall";
                    break;
                case GeomAbs_Cone: role = along < 1e-7 + 0.5 * p.countersinkDiameter && p.type == HoleType::Countersink &&
                                                  along < p.depth / 2
                                              ? "Countersink"
                                              : "Tip";
                    break;
                case GeomAbs_Plane:
                    role = along < 1e-7 ? "Top" : (p.type == HoleType::Counterbore && std::abs(along - p.counterboreDepth) < 1e-7)
                                                      ? "CounterboreFloor"
                                                      : "Bottom";
                    break;
                default: role = "Face"; break;
            }
            roles.push_back({f, prefix + role});
        }
    }
};

// ---------------------------------------------------------------- fillet / chamfer

// Edges of a feature: the edges of the input body whose name was first given by feature `id`
// (ElementRecord::feature) — "рёбра операции" (docs/modeling/FEATURES.md, «Выбор рёбер»).
std::vector<TopoDS_Shape> featureEdges(const NamedShape& input, const std::string& id) {
    std::vector<TopoDS_Shape> out;
    for (std::size_t i = 0; i < input.count(ElementKind::Edge); ++i)
        if (input.record(ElementKind::Edge, i).feature == id) out.push_back(input.element(ElementKind::Edge, i));
    return out;
}

void appendUnique(std::vector<TopoDS_Shape>& to, const std::vector<TopoDS_Shape>& from) {
    for (const auto& s : from) {
        bool dup = false;
        for (const auto& t : to) dup = dup || t.IsSame(s);
        if (!dup) to.push_back(s);
    }
}

// Edges picked by the extended selection: slot "edges", every edge of the faces of slot "faces",
// the edges made by the feature of link "feature".
Result<std::vector<TopoDS_Shape>> selectedEdges(const FeatureContext& ctx, const char* what) {
    std::vector<TopoDS_Shape> edges = ctx.references("edges");
    if (!ctx.references("faces").empty()) {
        auto fe = edgesOfFaces(ctx.input().shape(), ctx.references("faces"));
        if (!fe) return fe.error();
        appendUnique(edges, fe.value());
    }
    if (const LinkedFeature* src = ctx.link("feature")) {
        const auto fe = featureEdges(ctx.input(), src->id);
        if (fe.empty())
            return Error{ErrorCode::InvalidInput, std::string(what) + ": feature '" + src->id + "' made no edges of the body"};
        appendUnique(edges, fe);
    }
    if (edges.empty())
        return Error{ErrorCode::InvalidInput, std::string(what) + " needs edges: pick edges, faces or a feature"};
    return edges;
}

FeatureOutput outputOf(FeatureResult r) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    return out;
}

class FilletFeature final : public Feature {
public:
    std::string type() const override { return "Fillet"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"radius", "1"}, {"endRadius", "2"}, {"t1", "0.5"}, {"r1", "1.5"}, {"t2", "0.75"},
                {"r2", "1.5"},   {"rho", "0.5"},     {"setback", "3"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"edges", ElementKind::Edge, true, true},     {"faces", ElementKind::Face, true, true},
                {"vertices", ElementKind::Vertex, true, true}, {"facesA", ElementKind::Face, true, true},
                {"facesB", ElementKind::Face, true, true},     {"side1", ElementKind::Face, false, true},
                {"middle", ElementKind::Face, false, true},    {"side2", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"type", {"edges", "faceFace", "fullRound"}},
                {"radiusType", {"constant", "variable"}},
                {"law", {"linear", "smooth"}},
                {"interior", {"0", "1", "2"}},
                {"reverseLaw", {"false", "true"}},
                {"profile", {"circular", "conic", "curvatureContinuous"}},
                {"ballSide", {"inside", "outside"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"feature", {}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "fillet needs an existing body");
        const double r = ctx.parameter("radius");
        const std::string& type = ctx.option("type");
        if (type == "fullRound") {
            const auto &s1 = ctx.references("side1"), &m = ctx.references("middle"), &s2 = ctx.references("side2");
            if (s1.empty() || m.empty() || s2.empty())
                return fail(ErrorCode::InvalidInput, "full round fillet needs side face 1, the middle face and side face 2");
            auto res = fullRoundFillet(ctx.input().shape(), s1.front(), m.front(), s2.front());
            if (!res) return res.error();
            return outputOf(std::move(res).value());
        }
        if (!(r > 0)) return fail(ErrorCode::InvalidInput, "fillet radius must be positive: " + num(r));
        if (type == "faceFace") {
            auto res = faceFillet(ctx.input().shape(), ctx.references("facesA"), ctx.references("facesB"), r,
                                  ctx.option("ballSide") == "outside" ? BallSide::Outside : BallSide::Inside);
            if (!res) return res.error();
            return outputOf(std::move(res).value());
        }
        auto edges = selectedEdges(ctx, "fillet");
        if (!edges) return edges.error();
        FilletParams p;
        p.radius = r;
        if (ctx.option("radiusType") == "variable") {
            p.variable.push_back({0.0, r});
            const int interior = std::stoi(ctx.option("interior"));
            for (int k = 1; k <= interior; ++k) {
                const std::string ks = std::to_string(k);
                p.variable.push_back({ctx.parameter("t" + ks), ctx.parameter("r" + ks)});
            }
            p.variable.push_back({1.0, ctx.parameter("endRadius")});
            p.law = ctx.option("law") == "smooth" ? RadiusLaw::Smooth : RadiusLaw::Linear;
            p.reverseLaw = ctx.option("reverseLaw") == "true";
        }
        const std::string& profile = ctx.option("profile");
        p.profile = profile == "conic"                 ? FilletProfile::Conic
                    : profile == "curvatureContinuous" ? FilletProfile::CurvatureContinuous
                                                       : FilletProfile::Circular;
        p.rho = ctx.parameter("rho");
        p.setbackVertices = ctx.references("vertices");
        if (!p.setbackVertices.empty()) p.setback = ctx.parameter("setback");
        auto res = filletEdges(ctx.input().shape(), edges.value(), p);
        if (!res) return res.error();
        return outputOf(std::move(res).value());
    }
};

class ChamferFeature final : public Feature {
public:
    std::string type() const override { return "Chamfer"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"distance", "1"}, {"distance2", "1"}, {"angle", "45"}, {"distance3", "1"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"edges", ElementKind::Edge, true, true},
                {"face", ElementKind::Face, false, true},
                {"faces", ElementKind::Face, true, true},
                {"vertices", ElementKind::Vertex, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"type", {"equal", "twoDistances", "distanceAngle"}},
                {"target", {"edges", "vertices"}},
                {"flip", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"feature", {}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "chamfer needs an existing body");
        ChamferParams p;
        const std::string& t = ctx.option("type");
        p.type = t == "twoDistances" ? ChamferType::TwoDistances
                 : t == "distanceAngle" ? ChamferType::DistanceAngle
                                        : ChamferType::EqualDistance;
        p.distance = ctx.parameter("distance");
        p.distance2 = ctx.parameter("distance2");
        p.angle = ctx.parameter("angle") * kDeg;
        p.flip = ctx.option("flip") == "true";
        if (!(p.distance > 0)) return fail(ErrorCode::InvalidInput, "chamfer distance must be positive: " + num(p.distance));
        if (ctx.option("target") == "vertices") {
            if (ctx.references("vertices").empty()) return fail(ErrorCode::InvalidInput, "vertex chamfer needs vertices");
            std::vector<double> d{p.distance};
            if (p.type != ChamferType::EqualDistance) d = {p.distance, p.distance2, ctx.parameter("distance3")};
            auto res = vertexChamfer(ctx.input().shape(), ctx.references("vertices"), d);
            if (!res) return res.error();
            return outputOf(std::move(res).value());
        }
        if (!ctx.references("face").empty()) p.referenceFace = ctx.references("face").front();
        auto edges = selectedEdges(ctx, "chamfer");
        if (!edges) return edges.error();
        auto res = chamfer(ctx.input().shape(), edges.value(), p);
        if (!res) return res.error();
        return outputOf(std::move(res).value());
    }
};

// ---------------------------------------------------------------- patterns and mirror

// Source feature of a pattern or a feature mirror.
Result<const LinkedFeature*> sourceTool(const FeatureContext& ctx) {
    using R = Result<const LinkedFeature*>;
    const LinkedFeature* src = ctx.link("feature");
    if (!src) return R::failure(ErrorCode::InvalidInput, "link 'feature' is not set");
    if (src->tool.IsNull() || !src->toolMode) {
        return R::failure(ErrorCode::InvalidInput, "feature '" + src->id + "' (" + src->type + ") has no tool body to repeat");
    }
    return src;
}

// Threads of the copies (threadCopies): the threaded walls named by the source feature (src)
// or, without a source (mirror of the body), every threaded wall of the input body.
std::vector<std::pair<TopoDS_Shape, ElementAttributes>> copiedThreads(const FeatureResult& r, const LinkedFeature* src,
                                                                      const NamedShape& input) {
    if (r.copies.empty()) return {};
    const NamedShape* named = src ? src->output.get() : &input;
    if (!named) return {};
    std::vector<ThreadSpec> seeds;
    for (const ThreadInfo& t : threadsOf(*named)) {
        if (src && named->record(ElementKind::Face, t.face).feature != src->id) continue;
        seeds.push_back(t.thread);
    }
    return threadCopies(seeds, r.copies, r.shape);
}

FeatureOutput fromResult(FeatureResult r, const LinkedFeature* src, std::optional<FeatureMode> mode,
                         const NamedShape& input) {
    FeatureOutput out;
    out.attributes = copiedThreads(r, src, input);
    // Component patterns of an assembly follow the copies (docs/assembly/ASSEMBLY_DOCUMENT.md,
    // section 5); a mirror copy is a reflection, not a placement.
    for (const gp_Trsf& t : r.copies)
        if (!t.IsNegative()) out.copies.push_back(t);
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    out.tool = std::move(r.tool);
    out.toolMode = mode;
    if (src && src->toolNamed) out.namingInputs.push_back(src->toolNamed);
    return out;
}

Result<gp_Dir> patternDirection(const FeatureContext& ctx, const std::string& choice, const char* edgeSlot,
                                const char* axisLink, bool reversed) {
    auto ax = axisFromOption(ctx, choice, "", edgeSlot, axisLink);
    if (!ax) return ax.error();
    gp_Dir d = ax.value().Direction();
    if (reversed) d.Reverse();
    return d;
}

int countOf(const FeatureContext& ctx, const char* name) { return static_cast<int>(std::llround(ctx.parameter(name))); }

template <class T>
std::vector<T> concat(std::vector<T> a, const std::vector<T>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

class LinearPatternFeature final : public Feature {
public:
    std::string type() const override { return "LinearPattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"count1", "2"}, {"spacing1", "10"}, {"count2", "1"}, {"spacing2", "10"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"edge1", ElementKind::Edge, false, true}, {"edge2", ElementKind::Edge, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return concat<OptionSpec>({{"direction1", {"X", "Y", "Z", "edge", "datum"}},
                                   {"reversed1", {"false", "true"}},
                                   {"direction2", {"Y", "X", "Z", "edge", "datum"}},
                                   {"reversed2", {"false", "true"}}},
                                  instanceOptionSpecs());
    }
    std::vector<TableSpec> tableSpecs() const override { return instanceTableSpecs(); }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"feature", {}, false}, {"axis1", {"DatumAxis"}, true}, {"axis2", {"DatumAxis"}, true}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "pattern needs an existing body");
        auto src = sourceTool(ctx);
        if (!src) return src.error();
        LinearPatternParams p;
        auto d1 = patternDirection(ctx, ctx.option("direction1"), "edge1", "axis1", ctx.option("reversed1") == "true");
        if (!d1) return d1.error();
        p.direction1 = d1.value();
        p.spacing1 = ctx.parameter("spacing1");
        p.count1 = countOf(ctx, "count1");
        p.count2 = countOf(ctx, "count2");
        p.spacing2 = ctx.parameter("spacing2");
        auto selection = instanceSelectionOf(ctx);
        if (!selection) return selection.error();
        p.instances = selection.value();
        if (p.count2 > 1) {
            auto d2 = patternDirection(ctx, ctx.option("direction2"), "edge2", "axis2", ctx.option("reversed2") == "true");
            if (!d2) return d2.error();
            p.direction2 = d2.value();
        }
        auto res = linearPattern(ctx.input().shape(), src.value()->tool, *src.value()->toolMode, p);
        if (!res) return res.error();
        return fromResult(std::move(res).value(), src.value(), src.value()->toolMode, ctx.input());
    }
};

class CircularPatternFeature final : public Feature {
public:
    std::string type() const override { return "CircularPattern"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"count", "4"}, {"angle", "360"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"axisFace", ElementKind::Face, false, true}, {"axisEdge", ElementKind::Edge, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return concat<OptionSpec>({{"axis", {"Z", "X", "Y", "face", "edge", "datum"}}, {"spacing", {"equal", "step"}}},
                                  instanceOptionSpecs());
    }
    std::vector<TableSpec> tableSpecs() const override { return instanceTableSpecs(); }
    std::vector<LinkSlot> linkSlots() const override { return {{"feature", {}, false}, {"axis", {"DatumAxis"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "pattern needs an existing body");
        auto src = sourceTool(ctx);
        if (!src) return src.error();
        auto ax = axisFromOption(ctx, ctx.option("axis"), "axisFace", "axisEdge", "axis");
        if (!ax) return ax.error();
        CircularPatternParams p;
        p.axis = ax.value();
        p.count = countOf(ctx, "count");
        p.angle = ctx.parameter("angle") * kDeg;
        p.equalSpacing = ctx.option("spacing") == "equal";
        auto selection = instanceSelectionOf(ctx);
        if (!selection) return selection.error();
        p.instances = selection.value();
        auto res = circularPattern(ctx.input().shape(), src.value()->tool, *src.value()->toolMode, p);
        if (!res) return res.error();
        return fromResult(std::move(res).value(), src.value(), src.value()->toolMode, ctx.input());
    }
};

class MirrorFeature final : public Feature {
public:
    std::string type() const override { return "Mirror"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, true}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"what", {"feature", "body"}}, {"plane", {"YZ", "XZ", "XY", "face", "datum"}}, {"merge", {"true", "false"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"feature", {}, true}, {"plane", {"DatumPlane", "DatumCsys"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "mirror needs an existing body");
        auto pln = planeFromOption(ctx, ctx.option("plane"), "face", "plane");
        if (!pln) return pln.error();
        const gp_Ax2 plane(pln.value().Location(), pln.value().Axis().Direction());
        if (ctx.option("what") == "body") {
            auto res = mirrorBody(ctx.input().shape(), plane, ctx.option("merge") == "true");
            if (!res) return res.error();
            return fromResult(std::move(res).value(), nullptr, std::nullopt, ctx.input());
        }
        auto src = sourceTool(ctx);
        if (!src) return src.error();
        auto res = mirrorFeature(ctx.input().shape(), src.value()->tool, *src.value()->toolMode, plane);
        if (!res) return res.error();
        return fromResult(std::move(res).value(), src.value(), src.value()->toolMode, ctx.input());
    }
};

// ---------------------------------------------------------------- shell / draft

class ShellFeature final : public Feature {
public:
    std::string type() const override { return "Shell"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"thickness", "1"}, {"faceThickness", "2"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"faces", ElementKind::Face, true, true}, {"thickFaces", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"direction", {"inward", "outward"}}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "shell needs an existing body");
        // Faces of slot "thickFaces" get their own thickness (docs/modeling/FEATURES.md, «Оболочка уровня 2»).
        std::vector<FaceThickness> own;
        for (const auto& f : ctx.references("thickFaces")) own.push_back({f, ctx.parameter("faceThickness")});
        auto res = shellFaces(ctx.input().shape(), ctx.references("faces"), ctx.parameter("thickness"),
                              ctx.option("direction") == "outward" ? ShellDirection::Outward : ShellDirection::Inward,
                              own);
        if (!res) return res.error();
        return fromResult(std::move(res).value(), nullptr, std::nullopt, ctx.input());
    }
};

class DraftFeature final : public Feature {
public:
    std::string type() const override { return "Draft"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"angle", "3"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"faces", ElementKind::Face, true}, {"neutralFace", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"neutral", {"face", "datum", "XY", "XZ", "YZ"}}, {"reversed", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"plane", {"DatumPlane", "DatumCsys"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "draft needs an existing body");
        auto pln = planeFromOption(ctx, ctx.option("neutral"), "neutralFace", "plane");
        if (!pln) return pln.error();
        // Pull direction: the normal of the neutral plane (outward normal for a face): faces
        // are drafted so that the body narrows away from the neutral plane.
        gp_Dir pull = pln.value().Axis().Direction();
        if (ctx.option("neutral") == "face") pull.Reverse();
        if (ctx.option("reversed") == "true") pull.Reverse();
        auto res = draftFaces(ctx.input().shape(), ctx.references("faces"), pull, ctx.parameter("angle") * kDeg,
                              pln.value().Position());
        if (!res) return res.error();
        return fromResult(std::move(res).value(), nullptr, std::nullopt, ctx.input());
    }
};

// ---------------------------------------------------------------- primitives

// Extrudes a planar face with features::extrude (no target), names the tool faces with
// `roleOf`, then fuses with the input body through the common tool application.
template <class RoleOf>
Result<FeatureOutput> primitive(const FeatureContext& ctx, const TopoDS_Face& face, const gp_Ax3& frame, double height,
                                RoleOf roleOf) {
    ExtrudeParams p;
    p.distance = height;
    auto tool = extrude(Profile{face, frame}, TopoDS_Shape(), p);
    if (!tool) return tool.error();
    FeatureOutput out;
    for (TopExp_Explorer ex(tool.value().shape, TopAbs_FACE); ex.More(); ex.Next()) {
        out.roles.push_back({ex.Current(), roleOf(TopoDS::Face(ex.Current()))});
    }
    auto applied = fc::applyTool(FeatureMode::Boss, ctx.input().shape(), tool.value().shape, fc::History(), {});
    if (!applied) return applied.error();
    out.shape = applied.value().shape;
    out.history = applied.value().history;
    out.warnings = applied.value().warnings;
    out.tool = tool.value().shape;
    out.toolMode = FeatureMode::Boss;
    return out;
}

gp_Dir outwardNormal(const TopoDS_Face& f) {
    BRepAdaptor_Surface s(f, false);
    gp_Dir n = s.Plane().Axis().Direction();
    if (!s.Plane().Position().Direct()) n.Reverse();  // left-handed plane: Du x Dv = -axis
    if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
    return n;
}

class BoxFeature final : public Feature {
public:
    std::string type() const override { return "Box"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"length", "10"}, {"width", "10"}, {"height", "10"}, {"x", "0"}, {"y", "0"}, {"z", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const double l = ctx.parameter("length"), w = ctx.parameter("width"), h = ctx.parameter("height");
        if (!(l > 0) || !(w > 0) || !(h > 0)) {
            return fail(ErrorCode::InvalidInput, "box dimensions must be positive: " + num(l) + " x " + num(w) + " x " + num(h));
        }
        const gp_Pnt o(ctx.parameter("x"), ctx.parameter("y"), ctx.parameter("z"));
        BRepBuilderAPI_MakePolygon poly(o, o.Translated(gp_Vec(l, 0, 0)), o.Translated(gp_Vec(l, w, 0)),
                                        o.Translated(gp_Vec(0, w, 0)), true);
        BRepBuilderAPI_MakeFace mf(gp_Pln(gp_Ax3(o, gp::DZ(), gp::DX())), poly.Wire(), true);
        if (!mf.IsDone()) return fail(ErrorCode::OperationFailed, "box base face failed");
        // Roles follow the usual CAD views (the front view looks along +Y).
        return primitive(ctx, mf.Face(), gp_Ax3(o, gp::DZ(), gp::DX()), h, [](const TopoDS_Face& f) {
            const gp_Dir n = outwardNormal(f);
            if (n.Z() > 0.5) return "Top";
            if (n.Z() < -0.5) return "Bottom";
            if (n.Y() < -0.5) return "Front";
            if (n.Y() > 0.5) return "Back";
            return n.X() < 0 ? "Left" : "Right";
        });
    }
};

class CylinderFeature final : public Feature {
public:
    std::string type() const override { return "Cylinder"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"radius", "5"}, {"height", "10"}, {"x", "0"}, {"y", "0"}, {"z", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const double r = ctx.parameter("radius"), h = ctx.parameter("height");
        if (!(r > 0) || !(h > 0)) {
            return fail(ErrorCode::InvalidInput, "cylinder radius and height must be positive: r=" + num(r) + ", h=" + num(h));
        }
        const gp_Pnt o(ctx.parameter("x"), ctx.parameter("y"), ctx.parameter("z"));
        BRepBuilderAPI_MakeEdge edge(gp_Circ(gp_Ax2(o, gp::DZ(), gp::DX()), r));
        BRepBuilderAPI_MakeWire wire(edge.Edge());
        BRepBuilderAPI_MakeFace mf(gp_Pln(gp_Ax3(o, gp::DZ(), gp::DX())), wire.Wire(), true);
        if (!mf.IsDone()) return fail(ErrorCode::OperationFailed, "cylinder base face failed");
        return primitive(ctx, mf.Face(), gp_Ax3(o, gp::DZ(), gp::DX()), h, [](const TopoDS_Face& f) {
            BRepAdaptor_Surface s(f, false);
            if (s.GetType() != GeomAbs_Plane) return "Side";
            return outwardNormal(f).Z() > 0 ? "Top" : "Bottom";
        });
    }
};

}  // namespace

Result<const LinkedFeature*> patternSource(const FeatureContext& ctx) { return sourceTool(ctx); }

FeatureOutput patternOutput(FeatureResult result, const LinkedFeature* source, std::optional<FeatureMode> mode,
                            const NamedShape& input) {
    return fromResult(std::move(result), source, mode, input);
}

void addBodyFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("Extrude", [] { return std::make_unique<ExtrudeFeature>(); });
    all.emplace_back("Revolve", [] { return std::make_unique<RevolveFeature>(); });
    all.emplace_back("Hole", [] { return std::make_unique<HoleFeature>(); });
    all.emplace_back("Fillet", [] { return std::make_unique<FilletFeature>(); });
    all.emplace_back("Chamfer", [] { return std::make_unique<ChamferFeature>(); });
    all.emplace_back("LinearPattern", [] { return std::make_unique<LinearPatternFeature>(); });
    all.emplace_back("CircularPattern", [] { return std::make_unique<CircularPatternFeature>(); });
    all.emplace_back("Mirror", [] { return std::make_unique<MirrorFeature>(); });
    all.emplace_back("Shell", [] { return std::make_unique<ShellFeature>(); });
    all.emplace_back("Draft", [] { return std::make_unique<DraftFeature>(); });
    all.emplace_back("Box", [] { return std::make_unique<BoxFeature>(); });
    all.emplace_back("Cylinder", [] { return std::make_unique<CylinderFeature>(); });
}

}  // namespace features

Status registerPartFeatures(FeatureRegistry& registry) {
    std::vector<std::pair<std::string, FeatureRegistry::Factory>> all;
    features::addSketchFeatures(all);
    features::addBodyFeatures(all);
    features::addAdvancedFeatures(all);
    features::addPatternFeatures(all);
    features::addCurveFeatures(all);
    features::addSketch3DFeatures(all);
    features::addHoleFeatures(all);
    features::addBodyLevel2Features(all);
    features::addSheetMetalFeatures(all);
    features::addSurfaceFeatures(all);
    features::addDirectEditFeatures(all);
    features::addWrapFeatures(all);
    features::addFrameFeatures(all);
    features::addMoldFeatures(all);
    features::addMeshFeatures(all);
    features::addWeldmentFeatures(all);
    for (const auto& [type, factory] : all) {
        auto st = registry.add(type, factory);
        if (!st) return st;
    }
    return std::monostate{};
}

std::shared_ptr<const FeatureRegistry> partRegistry() {
    auto registry = std::make_shared<FeatureRegistry>();
    auto st = registerPartFeatures(*registry);
    if (!st) throw std::logic_error("part feature registration failed: " + st.error().message);
    return registry;
}

}  // namespace bendcore::modeling
