// Bodies of level 2 in the part document (docs/modeling/BODIES_LEVEL2.md): SplitBody, MoveBody,
// ScaleBody, MirrorPart and DerivedPart. The operations are src/modeling/features/body_ops.cpp;
// here are the parameters, references and options, the choice of tools and the carrying of the
// cosmetic thread and gear attributes to moved, mirrored and inserted elements.

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/gear.hpp>

#include <BRepBndLib.hxx>
#include <gp.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling::features {

namespace {

using detail::fail;
namespace fc = ::bendcore::modeling::detail;

constexpr double kDeg = M_PI / 180.0;

FeatureOutput toOutput(FeatureResult r) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    for (auto& [element, role] : r.roles) out.roles.push_back({element, role, {}});
    return out;
}

bool inBody(const TopoDS_Shape& body, const TopoDS_Shape& element) { return fc::containsSubShape(body, element); }

std::optional<TopoDS_Shape> imageOf(const std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>>& images, const TopoDS_Shape& orig) {
    for (const auto& [o, img] : images)
        if (o.IsSame(orig)) return img;
    return std::nullopt;
}

// The cosmetic threads and the gear rim of `source` that lie on faces with an image, as attributes of
// the images after the transform `trsf` (a reflection turns the hand of a thread). A gear rim cannot
// be reflected: `gearsAreError` makes it an error, otherwise its faces stay plain with a warning.
Result<std::vector<std::pair<TopoDS_Shape, ElementAttributes>>> transformedAttributes(
    const NamedShape& source, const std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>>& images, const gp_Trsf& trsf,
    bool gearsAreError, std::vector<std::string>& warnings) {
    using R = Result<std::vector<std::pair<TopoDS_Shape, ElementAttributes>>>;
    std::vector<std::pair<TopoDS_Shape, ElementAttributes>> out;
    for (const ThreadInfo& t : threadsOf(source)) {
        auto img = imageOf(images, source.element(ElementKind::Face, t.face));
        if (!img) continue;
        ThreadSpec spec = t.thread;
        spec.entry = spec.entry.Transformed(trsf);
        spec.direction = spec.direction.Transformed(trsf);
        if (trsf.IsNegative()) spec.hand = spec.hand == ThreadHand::Right ? ThreadHand::Left : ThreadHand::Right;
        out.emplace_back(*img, threadAttributes(spec));
    }
    for (const GearInfo& g : gearsOf(source)) {
        bool any = false;
        for (std::size_t f : g.faces) any = any || imageOf(images, source.element(ElementKind::Face, f)).has_value();
        if (!any) continue;
        if (trsf.IsNegative()) {
            if (gearsAreError)
                return R::failure(ErrorCode::Unsupported,
                                  "a gear rim cannot be mirrored: its axis system is right-handed; remove the rim or mirror it "
                                  "by a mirror of bodies and cut the teeth again");
            warnings.push_back("the gear rim is not carried over a mirror: its faces are plain faces in the result");
            continue;
        }
        GearSpec spec = g.gear;
        spec.axis = spec.axis.Transformed(trsf);
        const auto attrs = gearAttributes(spec);
        for (std::size_t f : g.faces)
            if (auto img = imageOf(images, source.element(ElementKind::Face, f))) out.emplace_back(*img, attrs);
    }
    return out;
}

bool hasThreadOrGear(const NamedShape& shape, const std::vector<TopoDS_Shape>& bodies) {
    auto onBodies = [&](const TopoDS_Shape& face) {
        return std::any_of(bodies.begin(), bodies.end(), [&](const TopoDS_Shape& b) { return inBody(b, face); });
    };
    for (const ThreadInfo& t : threadsOf(shape))
        if (onBodies(shape.element(ElementKind::Face, t.face))) return true;
    for (const GearInfo& g : gearsOf(shape))
        for (std::size_t f : g.faces)
            if (onBodies(shape.element(ElementKind::Face, f))) return true;
    return false;
}

// Face of the plane `pln` that covers `box` with a margin.
TopoDS_Face bigPlaneFace(const gp_Pln& pln, const Bnd_Box& box, double size) {
    const gp_Pnt c = box.IsVoid() ? pln.Location()
                                  : [&] {
                                        double x0, y0, z0, x1, y1, z1;
                                        box.Get(x0, y0, z0, x1, y1, z1);
                                        return gp_Pnt((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
                                    }();
    const gp_Vec d(pln.Location(), c);
    const double u = d.Dot(gp_Vec(pln.XAxis().Direction())), v = d.Dot(gp_Vec(pln.YAxis().Direction()));
    return TopoDS::Face(BRepBuilderAPI_MakeFace(pln, u - size, u + size, v - size, v + size).Face());
}

// ---------------------------------------------------------------- SplitBody

class SplitBodyFeature final : public Feature {
public:
    std::string type() const override { return "SplitBody"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"offset", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bodies", ElementKind::Face, true, false},
                {"toolFaces", ElementKind::Face, true, true},
                {"keepFaces", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"tool", {"XY", "XZ", "YZ", "planeFace", "datum", "faces", "surface"}},
                {"keep", {"all", "positive", "negative", "faces"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"plane", {"DatumPlane", "DatumCsys"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "split needs an existing body");
        auto bodies = bodiesOf(ctx, "bodies");
        if (!bodies) return bodies.error();
        const std::string& choice = ctx.option("tool");
        const double offset = ctx.parameter("offset");
        if (!std::isfinite(offset)) return fail(ErrorCode::InvalidInput, "offset is not finite");
        Bnd_Box box;
        BRepBndLib::Add(ctx.input().shape(), box);
        const double size = 2.0 * std::max(1.0, fc::boundingDiagonal({ctx.input().shape()})) + std::abs(offset);
        SplitParams p;
        p.targets = bodies.value();
        if (choice == "XY" || choice == "XZ" || choice == "YZ" || choice == "planeFace" || choice == "datum") {
            auto pln = planeFromOption(ctx, choice == "planeFace" ? "face" : choice, "toolFaces", "plane");
            if (!pln) return pln.error();
            gp_Pln moved = pln.value();
            if (offset != 0.0) moved.Translate(gp_Vec(moved.Axis().Direction()) * offset);
            // The datum plane is as large as the body, not as large as the datum symbol.
            Bnd_Box probe = box;
            probe.Add(moved.Location());
            p.tools = {bigPlaneFace(moved, probe, size + std::sqrt(probe.SquareExtent()))};
        } else {
            const auto& faces = ctx.references("toolFaces");
            if (faces.empty()) return fail(ErrorCode::InvalidInput, "the tool 'faces' / 'surface' needs faces in 'toolFaces'");
            for (const TopoDS_Shape& f : faces) {
                if (choice == "faces") {
                    if (offset != 0.0) return fail(ErrorCode::InvalidInput, "an offset applies to a plane or a surface tool, not to faces as they are");
                    p.tools.push_back(TopoDS::Face(f));
                    continue;
                }
                const gp_Pnt centre = volumeCentre(ctx.input().shape());
                auto ext = fc::extendFace(TopoDS::Face(f), size, centre);
                if (!ext) return ext.error();
                if (offset != 0.0) {
                    auto moved = fc::offsetFace(TopoDS::Face(f), ext.value(), offset);
                    if (!moved) return moved.error();
                    ext = moved.value();
                }
                p.tools.push_back(ext.value());
            }
        }
        const std::string& keep = ctx.option("keep");
        p.keep = keep == "positive" ? SplitKeep::Positive : keep == "negative" ? SplitKeep::Negative : SplitKeep::All;
        if (keep == "faces") {
            p.keepElements = ctx.references("keepFaces");
            if (p.keepElements.empty()) return fail(ErrorCode::InvalidInput, "keeping parts by faces needs faces in 'keepFaces'");
        } else if (!ctx.references("keepFaces").empty()) {
            return fail(ErrorCode::InvalidInput, "'keepFaces' is used only with the choice 'faces' of the option keep");
        }
        auto res = splitBodies(ctx.input().shape(), p);
        if (!res) return res.error();
        return toOutput(std::move(res).value());
    }
};

// ---------------------------------------------------------------- MoveBody

class MoveBodyFeature final : public Feature {
public:
    std::string type() const override { return "MoveBody"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"dx", "0"}, {"dy", "0"}, {"dz", "0"}, {"angle", "0"}, {"distance", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bodies", ElementKind::Face, true, false}, {"from", ElementKind::Vertex, false, true},
                {"to", ElementKind::Vertex, false, true},   {"axisEdge", ElementKind::Edge, false, true},
                {"moveFace", ElementKind::Face, false, true}, {"targetFace", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"mode", {"translate", "rotate", "points", "mate"}},
                {"axis", {"Z", "X", "Y", "edge", "datum"}},
                {"mate", {"coincident", "aligned", "concentric"}},
                {"copy", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"axis", {"DatumAxis"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "move needs an existing body");
        auto bodies = bodiesOf(ctx, "bodies");
        if (!bodies) return bodies.error();
        const std::string& mode = ctx.option("mode");
        gp_Trsf t;
        if (mode == "translate") {
            const gp_Vec v(ctx.parameter("dx"), ctx.parameter("dy"), ctx.parameter("dz"));
            if (!std::isfinite(v.Magnitude())) return fail(ErrorCode::InvalidInput, "the translation is not finite");
            t.SetTranslation(v);
        } else if (mode == "rotate") {
            auto ax = axisFromOption(ctx, ctx.option("axis"), "", "axisEdge", "axis");
            if (!ax) return ax.error();
            const double angle = ctx.parameter("angle") * kDeg;
            if (!std::isfinite(angle)) return fail(ErrorCode::InvalidInput, "the angle is not finite");
            t.SetRotation(ax.value(), angle);
        } else if (mode == "points") {
            const auto& from = ctx.references("from");
            const auto& to = ctx.references("to");
            if (from.size() != 1 || to.size() != 1)
                return fail(ErrorCode::InvalidInput, "moving by a pair of points needs one vertex in 'from' and one in 'to'");
            t.SetTranslation(BRep_Tool::Pnt(TopoDS::Vertex(from.front())), BRep_Tool::Pnt(TopoDS::Vertex(to.front())));
        } else if (mode == "mate") {
            const auto& moving = ctx.references("moveFace");
            const auto& fixed = ctx.references("targetFace");
            if (moving.size() != 1 || fixed.size() != 1)
                return fail(ErrorCode::InvalidInput, "a mate needs one face in 'moveFace' and one in 'targetFace'");
            auto onMoved = [&](const TopoDS_Shape& f) {
                return std::any_of(bodies.value().begin(), bodies.value().end(), [&](const TopoDS_Shape& b) { return inBody(b, f); });
            };
            if (!onMoved(moving.front())) return fail(ErrorCode::InvalidInput, "'moveFace' must be a face of a moved body");
            if (onMoved(fixed.front())) return fail(ErrorCode::InvalidInput, "'targetFace' must belong to a body that stays");
            const std::string& m = ctx.option("mate");
            const MateType type = m == "aligned" ? MateType::Aligned : m == "concentric" ? MateType::Concentric : MateType::Coincident;
            auto mate = mateTransform(TopoDS::Face(moving.front()), TopoDS::Face(fixed.front()), type, ctx.parameter("distance"));
            if (!mate) return mate.error();
            t = mate.value();
        } else {
            return fail(ErrorCode::InvalidInput, "unknown move mode '" + mode + "'");
        }
        const bool copy = ctx.option("copy") == "true";
        auto res = moveBodies(ctx.input().shape(), bodies.value(), t, copy);
        if (!res) return res.error();
        FeatureResult r = std::move(res).value();
        auto images = std::move(r.images);
        r.images.clear();
        FeatureOutput out = toOutput(std::move(r));
        auto attrs = transformedAttributes(ctx.input(), images, t, true, out.warnings);
        if (!attrs) return attrs.error();
        out.attributes = std::move(attrs).value();
        return out;
    }
};

// ---------------------------------------------------------------- ScaleBody

class ScaleBodyFeature final : public Feature {
public:
    std::string type() const override { return "ScaleBody"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"factor", "2"}, {"kx", "1"}, {"ky", "1"}, {"kz", "1"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"bodies", ElementKind::Face, true, false}, {"point", ElementKind::Vertex, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"mode", {"uniform", "nonUniform"}}, {"center", {"origin", "bodyCentre", "point"}}, {"copy", {"false", "true"}}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "scale needs an existing body");
        auto bodies = bodiesOf(ctx, "bodies");
        if (!bodies) return bodies.error();
        double kx, ky, kz;
        if (ctx.option("mode") == "uniform") {
            kx = ky = kz = ctx.parameter("factor");
        } else {
            kx = ctx.parameter("kx");
            ky = ctx.parameter("ky");
            kz = ctx.parameter("kz");
        }
        gp_Pnt centre(0, 0, 0);
        const std::string& c = ctx.option("center");
        if (c == "bodyCentre") {
            centre = volumeCentre(makeCompound(bodies.value()));
        } else if (c == "point") {
            const auto& p = ctx.references("point");
            if (p.size() != 1) return fail(ErrorCode::InvalidInput, "the centre 'point' needs one vertex in 'point'");
            centre = BRep_Tool::Pnt(TopoDS::Vertex(p.front()));
        }
        const bool copy = ctx.option("copy") == "true";
        // Scaled threads and gear teeth would keep the old dimensions in their attributes.
        if (!copy && hasThreadOrGear(ctx.input(), bodies.value()))
            return fail(ErrorCode::Unsupported,
                        "a body with a cosmetic thread or a gear rim cannot be scaled in place (the standard sizes would not "
                        "match); scale a copy or remove the thread");
        auto res = scaleBodies(ctx.input().shape(), bodies.value(), kx, ky, kz, centre, copy);
        if (!res) return res.error();
        return toOutput(std::move(res).value());
    }
};

// ---------------------------------------------------------------- MirrorPart

class MirrorPartFeature final : public Feature {
public:
    std::string type() const override { return "MirrorPart"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, true}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"plane", {"YZ", "XZ", "XY", "face", "datum"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"plane", {"DatumPlane", "DatumCsys"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "a mirror part needs an existing body");
        auto pln = planeFromOption(ctx, ctx.option("plane"), "face", "plane");
        if (!pln) return pln.error();
        const gp_Ax2 plane(pln.value().Location(), pln.value().Axis().Direction());
        auto res = mirrorPart(ctx.input().shape(), plane);
        if (!res) return res.error();
        FeatureResult r = std::move(res).value();
        auto images = std::move(r.images);
        r.images.clear();
        FeatureOutput out = toOutput(std::move(r));
        gp_Trsf t;
        t.SetMirror(plane);
        auto attrs = transformedAttributes(ctx.input(), images, t, true, out.warnings);
        if (!attrs) return attrs.error();
        out.attributes = std::move(attrs).value();
        out.orientation = -1;
        return out;
    }
};

// ---------------------------------------------------------------- DerivedPart

std::vector<std::string> splitNames(const std::string& text) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at <= text.size()) {
        std::size_t comma = text.find(',', at);
        if (comma == std::string::npos) comma = text.size();
        std::string name = text.substr(at, comma - at);
        const auto b = name.find_first_not_of(" \t"), e = name.find_last_not_of(" \t");
        name = b == std::string::npos ? std::string() : name.substr(b, e - b + 1);
        if (!name.empty()) out.push_back(name);
        at = comma + 1;
    }
    return out;
}

class DerivedPartFeature final : public Feature {
public:
    std::string type() const override { return "DerivedPart"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"scale", "1"}, {"dx", "0"}, {"dy", "0"}, {"dz", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"sourcePart", {""}, true}, {"bodies", {""}, true}, {"mirror", {"none", "YZ", "XZ", "XY"}}, {"mode", {"newBody", "boss", "cut"}}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const NamedShape* src = ctx.external();
        if (!src) return fail(ErrorCode::InvalidInput, "choose the source part of the derived part (option 'sourcePart')");
        const double scale = ctx.parameter("scale");
        if (!std::isfinite(scale) || scale < 1e-6 || scale > 1e6)
            return fail(ErrorCode::InvalidInput, "the scale of a derived part must be in [1e-6, 1e6]");
        const gp_Vec shift(ctx.parameter("dx"), ctx.parameter("dy"), ctx.parameter("dz"));
        if (!std::isfinite(shift.Magnitude())) return fail(ErrorCode::InvalidInput, "the placement is not finite");
        std::vector<TopoDS_Shape> chosen;
        const std::vector<std::string> names = splitNames(ctx.option("bodies"));
        if (names.empty()) {
            for (std::size_t i = 0; i < src->bodyCount(); ++i) chosen.push_back(src->body(i));
        } else {
            for (const std::string& n : names) {
                auto b = src->findBody(n);
                if (!b) {
                    std::string have;
                    for (const auto& bn : src->bodyNames()) have += (have.empty() ? "" : ", ") + bn;
                    return fail(ErrorCode::InvalidInput, "the source part has no body '" + n + "' (bodies: " + have + ")");
                }
                chosen.push_back(src->body(*b));
            }
        }
        const std::string& mode = ctx.option("mode");
        FeatureMode fmode = mode == "boss" ? FeatureMode::Boss : mode == "cut" ? FeatureMode::Cut : FeatureMode::NewBody;
        if (fmode == FeatureMode::Cut && ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "a cut by a derived part needs an existing body");

        // mirror -> scale -> placement; the images of the elements of the chosen bodies.
        TopoDS_Shape shape = makeCompound(chosen);
        std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>> images;
        gp_Trsf rigid;  // the rigid part (mirror and placement) for the attributes
        const std::string& mirror = ctx.option("mirror");
        auto chain = [&](const gp_Trsf& t) -> Status {
            auto c = fc::transformCopy(shape, t);
            if (!c) return Status::failure(c.error().code, c.error().message);
            if (images.empty()) {
                images = c.value().pairs;
            } else {
                fc::ShapeMap mids;
                std::vector<TopoDS_Shape> finals;
                for (const auto& [mid, fin] : c.value().pairs) {
                    const int k = mids.Add(mid);
                    if (static_cast<std::size_t>(k) > finals.size()) finals.resize(static_cast<std::size_t>(k));
                    finals[static_cast<std::size_t>(k) - 1] = fin;
                }
                for (auto& [orig, mid] : images) {
                    const int k = mids.FindIndex(mid);
                    if (k > 0) mid = finals[static_cast<std::size_t>(k) - 1];
                }
            }
            shape = c.value().shape;
            return std::monostate{};
        };
        if (mirror != "none") {
            gp_Ax2 plane = mirror == "YZ" ? gp_Ax2(gp::Origin(), gp::DX()) : mirror == "XZ" ? gp_Ax2(gp::Origin(), gp::DY()) : gp_Ax2(gp::Origin(), gp::DZ());
            gp_Trsf m;
            m.SetMirror(plane);
            if (auto st = chain(m); !st) return fail(st.error().code, st.error().message);
            rigid = m;
        }
        if (scale != 1.0) {
            gp_Trsf s;
            s.SetScale(gp::Origin(), scale);
            if (auto st = chain(s); !st) return fail(st.error().code, st.error().message);
        }
        if (shift.Magnitude() > 0.0) {
            gp_Trsf t;
            t.SetTranslation(shift);
            if (auto st = chain(t); !st) return fail(st.error().code, st.error().message);
            gp_Trsf r2 = t;
            r2.Multiply(rigid);
            rigid = r2;
        }
        if (images.empty()) {
            // No transform at all: the chosen bodies as they are (a copy keeps the host and the source apart).
            auto c = fc::transformCopy(shape, gp_Trsf());
            if (!c) return c.error();
            shape = c.value().shape;
            images = c.value().pairs;
        }

        FeatureOutput out;
        // Roles: elements named after the elements of the source part, "S.<name>".
        for (const auto& [orig, img] : images) {
            const auto kind = elementKindOf(orig);
            if (!kind) continue;
            auto idx = src->indexOf(*kind, orig);
            if (!idx) continue;
            out.roles.push_back({img, "S." + src->record(*kind, *idx).name, {}});
        }
        auto res = fc::applyTool(fmode, ctx.input().isNull() ? TopoDS_Shape() : ctx.input().shape(), shape, fc::newHistory(), {});
        if (!res) return res.error();
        FeatureResult r = std::move(res).value();
        out.shape = std::move(r.shape);
        out.history = std::move(r.history);
        out.warnings = std::move(r.warnings);
        out.tool = std::move(r.tool);
        out.toolMode = fmode;
        // Threads and gear teeth of the source ride along when the placement is rigid.
        if (scale == 1.0) {
            auto attrs = transformedAttributes(*src, images, rigid, false, out.warnings);
            if (!attrs) return attrs.error();
            out.attributes = std::move(attrs).value();
        } else if (hasThreadOrGear(*src, chosen)) {
            out.warnings.push_back("cosmetic threads and gear rims of the source are not carried over a scale");
        }
        // The part is the mirror image of its source when nothing but the mirrored bodies is in it.
        if (mirror != "none" && ctx.input().isNull()) out.orientation = -1;
        return out;
    }
};

}  // namespace

void addBodyLevel2Features(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("SplitBody", [] { return std::make_unique<SplitBodyFeature>(); });
    all.emplace_back("MoveBody", [] { return std::make_unique<MoveBodyFeature>(); });
    all.emplace_back("ScaleBody", [] { return std::make_unique<ScaleBodyFeature>(); });
    all.emplace_back("MirrorPart", [] { return std::make_unique<MirrorPartFeature>(); });
    all.emplace_back("DerivedPart", [] { return std::make_unique<DerivedPartFeature>(); });
}

}  // namespace bendcore::modeling::features
