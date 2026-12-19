// Weldment nodes (docs/modeling/FRAMES.md, stage C2b): EndCap, Gusset, Plate and Weld work on the members of a
// Frame (through the link `frame`) and add bodies to the part: caps, gussets, plates and volume weld seams.
// The members, parts and seams are in the FrameResult of the node, so that the cut list and the weld list follow
// every node of the chain.

#include "part_document_internal.hpp"
#include "part_features_internal.hpp"

#include <bendcore/modeling/weldments.hpp>

#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {
namespace features {

namespace {

using detail::fail;

const std::vector<std::string>& frameLinkTypes() {
    static const std::vector<std::string> t{"Frame", "TrimExtendMember", "EndCap", "Gusset", "Plate", "Weld"};
    return t;
}

TopoDS_Shape compoundOf(const std::vector<TopoDS_Shape>& parts) {
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const auto& p : parts) b.Add(c, p);
    return c;
}

std::vector<TopoDS_Shape> bodiesOfInput(const NamedShape& in) {
    std::vector<TopoDS_Shape> out;
    for (std::size_t b = 0; b < in.bodyCount(); ++b) out.push_back(in.body(b));
    return out;
}

const LinkedFeature* frameLink(const FeatureContext& ctx) {
    const LinkedFeature* l = ctx.link("frame");
    return l && l->frame ? l : nullptr;
}

Result<std::size_t> memberByName(const FrameResult& f, const std::string& name, const char* what) {
    using R = Result<std::size_t>;
    for (std::size_t i = 0; i < f.members.size(); ++i)
        if (f.members[i].bodyName == name) return i;
    std::string list;
    for (const auto& m : f.members) list += (list.empty() ? "" : ", ") + m.bodyName;
    return R::failure(ErrorCode::InvalidInput, std::string("option '") + what + "': no member '" + name + "' in the frame; members: " + list);
}

std::string prefixOf(const std::string& kind) { return kind == "EndCap" ? "Cap" : kind == "Gusset" ? "Gus" : "Plt"; }

// Adds the new parts to the part: names them, appends their rows and bodies.
Result<FeatureOutput> finishParts(const FeatureContext& ctx, FrameResult next, std::vector<WeldPart> fresh) {
    FeatureOutput out;
    std::vector<TopoDS_Shape> shapes = bodiesOfInput(ctx.input());
    for (auto& p : fresh) {
        int count = 0;
        for (const auto& q : next.parts) count += q.kind == p.kind ? 1 : 0;
        p.bodyName = prefixOf(p.kind) + std::to_string(count + 1);
        shapes.push_back(p.solid);
        out.bodyNames.emplace_back(p.solid, p.bodyName);
        next.parts.push_back(p);
    }
    appendPartRows(next);
    out.shape = compoundOf(shapes);
    out.frame = std::make_shared<const FrameResult>(std::move(next));
    return out;
}

Result<TopoDS_Shape> bodyOf(const FeatureContext& ctx, const std::string& name, const char* what) {
    using R = Result<TopoDS_Shape>;
    const NamedShape& in = ctx.input();
    auto idx = in.findBody(name);
    if (!idx) {
        std::string list;
        for (const auto& n : in.bodyNames()) list += (list.empty() ? "" : ", ") + n;
        return R::failure(ErrorCode::InvalidInput, std::string("option '") + what + "': no body '" + name + "' in the part; bodies: " + list);
    }
    return in.body(*idx);
}

class EndCapFeature final : public Feature {
public:
    std::string type() const override { return "EndCap"; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"thickness", "5"}, {"inset", "0"}, {"chamfer", "0"}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"members", {""}, true}, {"end", {"end", "start", "both"}}, {"contour", {"outer", "inner"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"frame", frameLinkTypes(), false}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const LinkedFeature* l = frameLink(ctx);
        if (!l) return fail(ErrorCode::InvalidInput, "link 'frame' must name a Frame node");
        auto chosen = selectMembers(*l->frame, ctx.option("members"));
        if (!chosen) return fail(chosen.error().code, chosen.error().message);
        EndCapSpec spec;
        spec.thickness = ctx.parameter("thickness");
        spec.inset = ctx.parameter("inset");
        spec.chamfer = ctx.parameter("chamfer");
        spec.contour = ctx.option("contour");
        std::vector<std::string> ends;
        if (ctx.option("end") == "both") ends = {"start", "end"};
        else ends = {ctx.option("end")};
        FrameResult next = *l->frame;
        std::vector<WeldPart> fresh;
        for (std::size_t i : chosen.value()) {
            const FrameMember& m = next.members[i];
            auto body = bodyOf(ctx, m.bodyName, "members");
            if (!body) return fail(body.error().code, body.error().message);
            for (const auto& e : ends) {
                spec.end = e;
                auto cap = makeEndCap(m, body.value(), spec);
                if (!cap) return fail(cap.error().code, cap.error().message);
                fresh.push_back(std::move(cap).value());
            }
        }
        return finishParts(ctx, std::move(next), std::move(fresh));
    }
};

class GussetFeature final : public Feature {
public:
    std::string type() const override { return "Gusset"; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"legA", "50"}, {"legB", "50"}, {"thickness", "6"}, {"chamfer", "0"}, {"offset", "0"}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"memberA", {""}, true}, {"memberB", {""}, true}, {"position", {"center", "edge", "edge-back"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"frame", frameLinkTypes(), false}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const LinkedFeature* l = frameLink(ctx);
        if (!l) return fail(ErrorCode::InvalidInput, "link 'frame' must name a Frame node");
        auto a = memberByName(*l->frame, ctx.option("memberA"), "memberA");
        if (!a) return fail(a.error().code, a.error().message);
        auto b = memberByName(*l->frame, ctx.option("memberB"), "memberB");
        if (!b) return fail(b.error().code, b.error().message);
        if (a.value() == b.value()) return fail(ErrorCode::InvalidInput, "a gusset joins two different members");
        GussetSpec spec;
        spec.legA = ctx.parameter("legA");
        spec.legB = ctx.parameter("legB");
        spec.thickness = ctx.parameter("thickness");
        spec.chamfer = ctx.parameter("chamfer");
        spec.offset = ctx.parameter("offset");
        spec.position = ctx.option("position");
        FrameResult next = *l->frame;
        auto g = makeGusset(next.members[a.value()], next.members[b.value()], spec);
        if (!g) return fail(g.error().code, g.error().message);
        std::vector<WeldPart> fresh;
        fresh.push_back(std::move(g).value());
        return finishParts(ctx, std::move(next), std::move(fresh));
    }
};

class PlateFeature final : public Feature {
public:
    std::string type() const override { return "Plate"; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"length", "100"}, {"width", "50"}, {"thickness", "5"}, {"offsetStart", "0"}, {"offsetSide", "0"}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {{"member", {""}, true}, {"face", {"+y", "-y", "+x", "-x"}}}; }
    std::vector<LinkSlot> linkSlots() const override { return {{"frame", frameLinkTypes(), false}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const LinkedFeature* l = frameLink(ctx);
        if (!l) return fail(ErrorCode::InvalidInput, "link 'frame' must name a Frame node");
        auto mi = memberByName(*l->frame, ctx.option("member"), "member");
        if (!mi) return fail(mi.error().code, mi.error().message);
        auto body = bodyOf(ctx, ctx.option("member"), "member");
        if (!body) return fail(body.error().code, body.error().message);
        PlateSpec spec;
        spec.face = ctx.option("face");
        spec.length = ctx.parameter("length");
        spec.width = ctx.parameter("width");
        spec.thickness = ctx.parameter("thickness");
        spec.offsetStart = ctx.parameter("offsetStart");
        spec.offsetSide = ctx.parameter("offsetSide");
        FrameResult next = *l->frame;
        auto p = makePlate(next.members[mi.value()], body.value(), spec);
        if (!p) return fail(p.error().code, p.error().message);
        std::vector<WeldPart> fresh;
        fresh.push_back(std::move(p).value());
        return finishParts(ctx, std::move(next), std::move(fresh));
    }
};

class WeldFeature final : public Feature {
public:
    std::string type() const override { return "Weld"; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"leg", "4"}, {"dash", "0"}, {"pitch", "0"}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"kind", {"fillet", "cosmetic"}},
                {"standard", {"GOST 5264", "GOST 14771"}},
                {"designation", {"T1"}, true},
                {"bodyA", {""}, true},
                {"bodyB", {""}, true},
                {"pattern", {"chain", "staggered"}},
                {"contour", {"false", "true"}},
                {"field", {"false", "true"}},
                {"visible", {"true", "false"}},
                {"inner", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"frame", frameLinkTypes(), false}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const LinkedFeature* l = frameLink(ctx);
        if (!l) return fail(ErrorCode::InvalidInput, "link 'frame' must name a Frame node");
        auto a = bodyOf(ctx, ctx.option("bodyA"), "bodyA");
        if (!a) return fail(a.error().code, a.error().message);
        auto b = bodyOf(ctx, ctx.option("bodyB"), "bodyB");
        if (!b) return fail(b.error().code, b.error().message);
        WeldSpec spec;
        spec.kind = ctx.option("kind");
        spec.standard = ctx.option("standard");
        spec.designation = ctx.option("designation");
        spec.leg = ctx.parameter("leg");
        spec.dash = ctx.parameter("dash");
        spec.pitch = ctx.parameter("pitch");
        spec.pattern = ctx.option("pattern");
        spec.contour = ctx.option("contour") == "true";
        spec.field = ctx.option("field") == "true";
        spec.visible = ctx.option("visible") == "true";
        spec.inner = ctx.option("inner") == "true";
        auto built = makeWeld(a.value(), b.value(), spec);
        if (!built) return fail(built.error().code, built.error().message);
        FrameResult next = *l->frame;
        WeldSeam seam = std::move(built.value().seam);
        seam.name = "W" + std::to_string(next.welds.size() + 1);
        seam.bodyA = ctx.option("bodyA");
        seam.bodyB = ctx.option("bodyB");
        FeatureOutput out;
        std::vector<TopoDS_Shape> shapes = bodiesOfInput(ctx.input());
        int k = 0;
        for (const auto& s : built.value().solids) {
            shapes.push_back(s);
            const std::string n = seam.name + "." + std::to_string(++k);
            out.bodyNames.emplace_back(s, n);
            seam.bodies.push_back(n);
        }
        next.welds.push_back(std::move(seam));
        out.shape = compoundOf(shapes);
        out.frame = std::make_shared<const FrameResult>(std::move(next));
        return out;
    }
};

}  // namespace

void addWeldmentFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("EndCap", [] { return std::make_unique<EndCapFeature>(); });
    all.emplace_back("Gusset", [] { return std::make_unique<GussetFeature>(); });
    all.emplace_back("Plate", [] { return std::make_unique<PlateFeature>(); });
    all.emplace_back("Weld", [] { return std::make_unique<WeldFeature>(); });
}

}  // namespace features

Result<std::vector<WeldSeam>> PartDocument::weldList(const std::string& id) const {
    using R = Result<std::vector<WeldSeam>>;
    if (id.empty()) {
        for (auto it = nodes_.rbegin(); it != nodes_.rend(); ++it)
            if ((*it)->frame) return (*it)->frame->welds;
        return R::failure(ErrorCode::InvalidInput, "the part has no built frame node");
    }
    for (const auto& n : nodes_)
        if (n->id == id) {
            if (!n->frame) return R::failure(ErrorCode::InvalidInput, "feature '" + id + "' is not a built frame node");
            return n->frame->welds;
        }
    return R::failure(ErrorCode::InvalidInput, "no feature '" + id + "'");
}

}  // namespace bendcore::modeling
