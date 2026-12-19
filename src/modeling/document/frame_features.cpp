// Frame nodes (docs/modeling/FRAMES.md, stage C2a): Frame puts profiles along the straight segments of a
// curve (3D sketch or a curve node) or of model edges, TrimExtendMember cuts members back or extends them to a
// plane or a body. PartDocument::cutList gives the list of cuts.

#include "part_document_internal.hpp"
#include "part_features_internal.hpp"

#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/frame.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Builder.hxx>
#include <GeomAbs_CurveType.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Vertex.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>
#include <sstream>

namespace bendcore::modeling {

using nlohmann::json;

namespace features {

namespace {

using detail::fail;

constexpr double kDeg = std::numbers::pi / 180.0;

// Segments of a curve in the order of the 3D sketch (the number in the element name "E<k>"), otherwise in the
// order of the shape.
Result<std::vector<TopoDS_Edge>> orderedEdges(const CurveResult& curve) {
    std::vector<TopoDS_Edge> edges = curveEdges(curve.shape);
    if (curve.named) {
        std::vector<std::pair<long, TopoDS_Edge>> keyed;
        for (const auto& e : edges) {
            auto idx = curve.named->indexOf(ElementKind::Edge, e);
            long key = -1;
            if (idx) {
                const std::string& name = curve.named->record(ElementKind::Edge, *idx).name;
                const auto at = name.rfind('E');
                if (at != std::string::npos && at + 1 < name.size() &&
                    std::all_of(name.begin() + static_cast<std::ptrdiff_t>(at) + 1, name.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
                    key = std::stol(name.substr(at + 1));
            }
            keyed.emplace_back(key, e);
        }
        if (std::all_of(keyed.begin(), keyed.end(), [](const auto& k) { return k.first >= 0; })) {
            std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            edges.clear();
            for (const auto& k : keyed) edges.push_back(k.second);
        }
    }
    return edges;
}

Result<std::vector<FrameSegment>> segmentsOf(const std::vector<TopoDS_Edge>& edges) {
    using R = Result<std::vector<FrameSegment>>;
    std::vector<FrameSegment> out;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        BRepAdaptor_Curve c(edges[i]);
        if (c.GetType() != GeomAbs_Line)
            return R::failure(ErrorCode::InvalidInput, "segment " + std::to_string(i + 1) + " is not a straight line: members follow lines only");
        TopoDS_Vertex a, b;
        TopExp::Vertices(edges[i], a, b, true);
        out.push_back({BRep_Tool::Pnt(a), BRep_Tool::Pnt(b)});
    }
    if (out.empty()) return R::failure(ErrorCode::InvalidInput, "the frame has no segments");
    return out;
}

Result<std::vector<TopoDS_Edge>> edgesFromReferences(const FeatureContext& ctx) {
    using R = Result<std::vector<TopoDS_Edge>>;
    std::vector<TopoDS_Edge> out;
    for (const auto& s : ctx.references("edges")) {
        if (s.ShapeType() != TopAbs_EDGE) return R::failure(ErrorCode::InvalidInput, "slot 'edges' holds a shape that is not an edge");
        out.push_back(TopoDS::Edge(s));
    }
    if (out.empty()) return R::failure(ErrorCode::InvalidInput, "reference slot 'edges' is empty");
    return out;
}

Result<FrameProfileChoice> choiceFrom(const json& j, const FrameProfileChoice& base, const std::string& where) {
    using R = Result<FrameProfileChoice>;
    FrameProfileChoice c = base;
    if (!j.is_object()) return R::failure(ErrorCode::InvalidInput, where + " must be an object");
    try {
        if (j.contains("standard")) c.standard = j.at("standard").get<std::string>();
        if (j.contains("designation")) c.designation = j.at("designation").get<std::string>();
        if (j.contains("anchor")) c.anchor = j.at("anchor").get<std::string>();
        if (j.contains("rotation")) c.rotation = j.at("rotation").get<double>() * kDeg;
        if (j.contains("mirror")) c.mirror = j.at("mirror").get<bool>();
    } catch (const json::exception& e) {
        return R::failure(ErrorCode::InvalidInput, where + ": " + e.what());
    }
    return c;
}

Result<FrameSettings> settingsOf(const FeatureContext& ctx) {
    using R = Result<FrameSettings>;
    FrameSettings s;
    s.profile.standard = ctx.option("standard");
    s.profile.designation = ctx.option("designation");
    s.profile.anchor = ctx.option("anchor");
    s.profile.mirror = ctx.option("mirror") == "true";
    s.profile.rotation = ctx.parameter("rotation") * kDeg;
    s.joint = ctx.option("joint");
    s.gap = ctx.parameter("gap");
    if (!(s.gap >= 0.0) || !std::isfinite(s.gap)) return R::failure(ErrorCode::InvalidInput, "the gap must be a number >= 0");
    const std::string& groups = ctx.option("groups");
    if (!groups.empty()) {
        json arr = json::parse(groups, nullptr, false);
        if (!arr.is_array()) return R::failure(ErrorCode::InvalidInput, "option 'groups' must be a JSON array of groups");
        for (std::size_t k = 0; k < arr.size(); ++k) {
            const json& g = arr[k];
            const std::string where = "frame group " + std::to_string(k + 1);
            FrameGroup fg;
            auto c = choiceFrom(g, s.profile, where);
            if (!c) return R::failure(c.error().code, c.error().message);
            fg.profile = c.value();
            try {
                fg.name = g.value("name", where);
                if (!g.contains("segments") || !g.at("segments").is_array()) return R::failure(ErrorCode::InvalidInput, where + " needs a list of segments");
                for (const auto& v : g.at("segments")) fg.segments.push_back(v.get<int>());
            } catch (const json::exception& e) {
                return R::failure(ErrorCode::InvalidInput, where + ": " + e.what());
            }
            s.groups.push_back(std::move(fg));
        }
    }
    const std::string& joints = ctx.option("joints");
    if (!joints.empty()) {
        json arr = json::parse(joints, nullptr, false);
        if (!arr.is_array()) return R::failure(ErrorCode::InvalidInput, "option 'joints' must be a JSON array of joints");
        for (std::size_t k = 0; k < arr.size(); ++k) {
            FrameJoint j;
            try {
                j.a = arr[k].at("a").get<int>();
                j.b = arr[k].at("b").get<int>();
                j.type = arr[k].value("type", s.joint);
                j.continues = arr[k].value("continues", 0);
            } catch (const json::exception& e) {
                return R::failure(ErrorCode::InvalidInput, "frame joint " + std::to_string(k + 1) + ": " + e.what());
            }
            s.joints.push_back(j);
        }
    }
    return s;
}

std::vector<TopoDS_Shape> solidsIn(const TopoDS_Shape& s) {
    std::vector<TopoDS_Shape> out;
    if (s.IsNull()) return out;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) out.push_back(ex.Current());
    return out;
}

TopoDS_Shape compoundOf(const std::vector<TopoDS_Shape>& parts) {
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const auto& p : parts) b.Add(c, p);
    return c;
}

std::vector<std::string> anchorOptions() {
    std::vector<std::string> a = profileAnchorNames();
    return a;
}

class FrameFeature final : public Feature {
public:
    std::string type() const override { return "Frame"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"gap", "0"}, {"rotation", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"edges", ElementKind::Edge, true, true}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"source", {"curve", "edges"}},
                {"standard", {"GOST 30245"}, true},
                {"designation", {"40x40x3"}, true},
                {"anchor", anchorOptions()},
                {"mirror", {"false", "true"}},
                {"joint", {"miter", "butt", "overlap"}},
                {"groups", {""}, true},
                {"joints", {""}, true}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"path", curveLinkTypes(), true}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        std::vector<TopoDS_Edge> edges;
        if (ctx.option("source") == "edges") {
            auto e = edgesFromReferences(ctx);
            if (!e) return fail(e.error().code, e.error().message);
            edges = std::move(e).value();
        } else {
            const LinkedFeature* l = ctx.link("path");
            if (!l) return fail(ErrorCode::InvalidInput, "link 'path' is not set: choose a 3D sketch or a curve");
            if (!l->curve) return fail(ErrorCode::InvalidInput, "link 'path' must name a 3D sketch or a curve node");
            auto e = orderedEdges(*l->curve);
            if (!e) return fail(e.error().code, e.error().message);
            edges = std::move(e).value();
        }
        auto segs = segmentsOf(edges);
        if (!segs) return fail(segs.error().code, segs.error().message);
        auto settings = settingsOf(ctx);
        if (!settings) return fail(settings.error().code, settings.error().message);
        auto built = buildFrame(segs.value(), settings.value());
        if (!built) return fail(built.error().code, built.error().message);

        FeatureOutput out;
        std::vector<TopoDS_Shape> parts = solidsIn(ctx.input().isNull() ? TopoDS_Shape() : ctx.input().shape());
        for (const auto& m : built.value().members) {
            parts.push_back(m.solid);
            out.bodyNames.emplace_back(m.solid, m.bodyName);
        }
        out.shape = compoundOf(parts);
        out.warnings = built.value().warnings;
        out.frame = std::make_shared<const FrameResult>(std::move(built).value());
        return out;
    }
};

class TrimExtendMemberFeature final : public Feature {
public:
    std::string type() const override { return "TrimExtendMember"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"offset", "0"}, {"gap", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"face", ElementKind::Face, false, true}, {"toolBody", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"tool", {"XY", "XZ", "YZ", "face", "datum", "body"}},
                {"end", {"nearest", "start", "end"}},
                {"members", {""}, true}};
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"frame", {"Frame", "TrimExtendMember", "EndCap", "Gusset", "Plate", "Weld"}, false}, {"plane", {"DatumPlane", "DatumCsys"}, true}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const LinkedFeature* link = ctx.link("frame");
        if (!link || !link->frame) return fail(ErrorCode::InvalidInput, "link 'frame' must name a Frame node");
        auto chosen = selectMembers(*link->frame, ctx.option("members"));
        if (!chosen) return fail(chosen.error().code, chosen.error().message);
        const double gap = ctx.parameter("gap");
        if (!(gap >= 0.0) || !std::isfinite(gap)) return fail(ErrorCode::InvalidInput, "the gap must be a number >= 0");

        TrimExtendSpec spec;
        spec.end = ctx.option("end");
        spec.gap = gap;
        const std::string& tool = ctx.option("tool");
        if (tool == "body") {
            auto bodies = bodiesOf(ctx, "toolBody");
            if (!bodies) return fail(bodies.error().code, bodies.error().message);
            if (bodies.value().empty()) return fail(ErrorCode::InvalidInput, "reference slot 'toolBody' is empty");
            spec.usePlane = false;
            spec.tool = bodies.value().front();
        } else {
            auto pl = planeFromOption(ctx, tool, "face", "plane");
            if (!pl) return fail(pl.error().code, pl.error().message);
            gp_Pln plane = pl.value();
            const double offset = ctx.parameter("offset");
            plane.Translate(gp_Vec(plane.Axis().Direction()) * offset);
            spec.plane = plane;
        }

        FrameResult next = *link->frame;
        std::vector<std::string> names;
        for (const auto& m : next.members) names.push_back(m.bodyName);
        const NamedShape& input = ctx.input();
        std::vector<TopoDS_Shape> parts;
        std::vector<std::pair<TopoDS_Shape, std::string>> hints;
        std::vector<TopoDS_Shape> replaced(next.members.size());
        std::vector<bool> touched(next.members.size(), false);
        for (std::size_t i : chosen.value()) {
            FrameMember& m = next.members[i];
            auto body = input.findBody(m.bodyName);
            if (!body) return fail(ErrorCode::InvalidInput, "the body '" + m.bodyName + "' is no longer in the part");
            auto r = trimExtendMember(m, input.body(*body), spec);
            if (!r) return fail(r.error().code, m.bodyName + ": " + r.error().message);
            replaced[i] = r.value().solid;
            touched[i] = true;
            m.solid = r.value().solid;
            measureMember(m);
            m.angle[r.value().end] = r.value().angle;
            m.endKind[r.value().end] = "trim";
        }
        // The bodies of the part: the members in place, everything else unchanged.
        for (std::size_t b = 0; b < input.bodyCount(); ++b) {
            const auto it = std::find(names.begin(), names.end(), input.bodyName(b));
            if (it != names.end() && touched[static_cast<std::size_t>(it - names.begin())]) {
                const auto& s = replaced[static_cast<std::size_t>(it - names.begin())];
                parts.push_back(s);
                hints.emplace_back(s, input.bodyName(b));
            } else {
                parts.push_back(input.body(b));
            }
        }
        // Rows are regrouped after the change; the bodies keep their names, so that references to them stay valid.
        groupCutList(next.members, next.rows);
        for (auto& row : next.rows) row.bodies.clear();
        for (std::size_t i = 0; i < next.members.size(); ++i) {
            next.members[i].bodyName = names[i];
            next.rows[static_cast<std::size_t>(next.members[i].position - 1)].bodies.push_back(names[i]);
        }
        FeatureOutput out;
        appendPartRows(next);
        out.shape = compoundOf(parts);
        out.bodyNames = hints;
        out.frame = std::make_shared<const FrameResult>(std::move(next));
        return out;
    }
};

}  // namespace

// Members chosen by a list of body names ("Pos2.1"), position prefixes ("Pos2") or "all".
Result<std::vector<std::size_t>> selectMembers(const FrameResult& frame, const std::string& text) {
    using R = Result<std::vector<std::size_t>>;
    std::vector<std::size_t> out;
    std::string token;
    std::vector<std::string> tokens;
    for (char c : text + ",") {
        if (c == ',' || c == ';' || std::isspace(static_cast<unsigned char>(c))) {
            if (!token.empty()) tokens.push_back(token);
            token.clear();
        } else {
            token += c;
        }
    }
    if (tokens.empty()) tokens.push_back("all");
    for (const auto& t : tokens) {
        bool any = false;
        for (std::size_t i = 0; i < frame.members.size(); ++i) {
            const std::string& n = frame.members[i].bodyName;
            if (t == "all" || n == t || n.rfind(t + ".", 0) == 0) {
                if (std::find(out.begin(), out.end(), i) == out.end()) out.push_back(i);
                any = true;
            }
        }
        if (!any) {
            std::string list;
            for (const auto& m : frame.members) list += (list.empty() ? "" : ", ") + m.bodyName;
            return R::failure(ErrorCode::InvalidInput, "no member '" + t + "' in the frame; members: " + list);
        }
    }
    return out;
}

void addFrameFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("Frame", [] { return std::make_unique<FrameFeature>(); });
    all.emplace_back("TrimExtendMember", [] { return std::make_unique<TrimExtendMemberFeature>(); });
}

}  // namespace features

Result<std::vector<CutListRow>> PartDocument::cutList(const std::string& id) const {
    using R = Result<std::vector<CutListRow>>;
    if (id.empty()) {
        for (auto it = nodes_.rbegin(); it != nodes_.rend(); ++it)
            if ((*it)->frame) return (*it)->frame->rows;
        return R::failure(ErrorCode::InvalidInput, "the part has no built frame node");
    }
    for (const auto& n : nodes_)
        if (n->id == id) {
            if (!n->frame) return R::failure(ErrorCode::InvalidInput, "feature '" + id + "' is not a built Frame or TrimExtendMember node");
            return n->frame->rows;
        }
    return R::failure(ErrorCode::InvalidInput, "no feature '" + id + "'");
}

Result<std::string> PartDocument::exportCutListCsv(const std::string& id) const {
    auto rows = cutList(id);
    if (!rows) return Result<std::string>::failure(rows.error().code, rows.error().message);
    return cutListCsv(rows.value());
}

}  // namespace bendcore::modeling
