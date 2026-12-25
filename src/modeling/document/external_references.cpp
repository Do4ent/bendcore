// External references of the part document (B1a, docs/modeling/PART_DOCUMENT.md, "Внешние ссылки"): geometry of
// another component of an assembly that the part uses while it is edited in the context of the assembly. Like
// mate references they live outside the feature tree and are recorded for undo; the assembly supplies the
// geometry (AssemblyDocument::refreshExternalReferences), the nodes that name a reference hash its geometry, so a
// new geometry rebuilds exactly the nodes that depend on it.

#include "part_document_internal.hpp"

#include <bendcore/modeling/saved_views.hpp>
#include <bendcore/modeling/sketch_profile.hpp>

#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace bendcore::modeling {

const char* toString(ExternalGeometryKind kind) noexcept { return kind == ExternalGeometryKind::Edges ? "edges" : "face"; }

std::optional<ExternalGeometryKind> externalGeometryKindFromString(std::string_view text) noexcept {
    if (text == "edges") return ExternalGeometryKind::Edges;
    if (text == "face") return ExternalGeometryKind::Face;
    return std::nullopt;
}

const char* toString(ExternalLinkState state) noexcept {
    switch (state) {
        case ExternalLinkState::Current: return "current";
        case ExternalLinkState::Stale: return "stale";
        case ExternalLinkState::Frozen: return "frozen";
        case ExternalLinkState::Broken: return "broken";
        case ExternalLinkState::Lost: return "lost";
    }
    return "current";
}

std::vector<std::string> externalIdsOf(const std::map<std::string, std::string>& options) {
    std::vector<std::string> out;
    auto one = [&](const char* name) {
        const auto it = options.find(name);
        if (it == options.end() || it->second.empty()) return;
        std::string cur;
        for (char c : it->second + ",") {
            if (c == ',') {
                std::size_t b = 0, e = cur.size();
                while (b < e && std::isspace(static_cast<unsigned char>(cur[b]))) ++b;
                while (e > b && std::isspace(static_cast<unsigned char>(cur[e - 1]))) --e;
                if (e > b) out.push_back(cur.substr(b, e - b));
                cur.clear();
            } else {
                cur += c;
            }
        }
    };
    one("limitExternal");
    one("external");
    one("externalRefs");
    return out;
}

std::string externalBrepText(const TopoDS_Shape& shape) {
    if (shape.IsNull()) return {};
    std::ostringstream os;
    BRepTools::Write(shape, os);
    return os.str();
}

TopoDS_Shape externalBrepShape(const std::string& text) {
    if (text.empty()) return {};
    std::istringstream is(text);
    BRep_Builder builder;
    TopoDS_Shape shape;
    BRepTools::Read(shape, is, builder);
    return shape;
}

namespace {

std::vector<std::string> referenceIds(const std::vector<SavedExternalReference>& v) {
    std::vector<std::string> out;
    for (const auto& r : v) out.push_back(r.id);
    return out;
}

std::size_t countOf(const TopoDS_Shape& shape, TopAbs_ShapeEnum type) {
    std::size_t n = 0;
    for (TopExp_Explorer ex(shape, type); ex.More(); ex.Next()) ++n;
    return n;
}

// Empty string: the geometry fits the kind; otherwise the reason.
std::string checkGeometry(ExternalGeometryKind kind, const TopoDS_Shape& shape) {
    if (shape.IsNull()) return "the external reference has no geometry";
    if (kind == ExternalGeometryKind::Face) {
        if (countOf(shape, TopAbs_FACE) != 1) return "a face reference needs exactly one face";
    } else if (countOf(shape, TopAbs_EDGE) == 0 || countOf(shape, TopAbs_FACE) != 0) {
        return "an edge reference needs edges and no faces";
    }
    return {};
}

ExternalLinkState stateOf(const SavedExternalReference& r) {
    if (r.broken) return ExternalLinkState::Broken;
    if (r.frozen || r.locked) return ExternalLinkState::Frozen;  // a locked link holds its geometry like a frozen one
    if (r.lost) return ExternalLinkState::Lost;
    if (!r.liveStamp.empty() && r.liveStamp != r.stamp) return ExternalLinkState::Stale;
    return ExternalLinkState::Current;
}

std::vector<std::string> usersOf(const std::vector<std::unique_ptr<PartDocument::Node>>& nodes, const std::string& id) {
    std::vector<std::string> out;
    for (const auto& n : nodes) {
        const auto ids = externalIdsOf(n->options);
        if (std::find(ids.begin(), ids.end(), id) != ids.end()) out.push_back(n->id);
    }
    return out;
}

// The number of the reference in "ExtRef007": the stable part of the projection number of its edges.
std::optional<int> idNumber(const std::string& id) {
    const std::string prefix = "ExtRef";
    if (id.size() <= prefix.size() || id.compare(0, prefix.size(), prefix) != 0) return std::nullopt;
    int n = 0;
    for (std::size_t i = prefix.size(); i < id.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(id[i])) || n > 200) return std::nullopt;
        n = n * 10 + (id[i] - '0');
    }
    return n;
}

}  // namespace

Result<std::string> PartDocument::addExternalReference(ExternalReferenceSpec spec) {
    using R = Result<std::string>;
    if (const std::string why = checkGeometry(spec.kind, spec.shape); !why.empty()) return R::failure(ErrorCode::InvalidInput, why);
    if (spec.name.size() > 128) return R::failure(ErrorCode::InvalidInput, "the external reference name is longer than 128 characters");
    SavedExternalReference ref;
    ref.id = nextSavedId("ExtRef", referenceIds(externalReferences_));
    if (!idNumber(ref.id)) return R::failure(ErrorCode::InvalidInput, "too many external references");
    ref.name = std::move(spec.name);
    ref.kind = spec.kind;
    ref.sourcePath = std::move(spec.sourcePath);
    ref.hostPath = std::move(spec.hostPath);
    ref.sourceName = std::move(spec.sourceName);
    ref.elements = std::move(spec.elements);
    ref.publication = std::move(spec.publication);
    ref.shape = spec.shape;
    ref.brep = externalBrepText(spec.shape);
    ref.stamp = std::move(spec.stamp);
    ref.liveStamp = ref.stamp;
    State before = captureState();
    const std::string id = ref.id;
    externalReferences_.push_back(std::move(ref));
    recordEdit("add external reference " + id, std::move(before));
    return id;
}

Result<bool> PartDocument::updateExternalReference(const std::string& id, TopoDS_Shape shape, std::string stamp,
                                                   std::vector<TopoReference> elements) {
    using R = Result<bool>;
    auto it = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (it == externalReferences_.end()) return R::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    if (const std::string why = checkGeometry(it->kind, shape); !why.empty()) return R::failure(ErrorCode::InvalidInput, why);
    if (it->frozen || it->locked || it->broken) return false;
    std::string text = externalBrepText(shape);
    const bool same = text == it->brep && stamp == it->stamp && !it->lost && (elements.empty() || elements.size() == it->elements.size());
    it->liveStamp = stamp;
    if (same) return true;
    State before = captureState();
    it->brep = std::move(text);
    it->shape = std::move(shape);
    it->stamp = std::move(stamp);
    it->liveStamp = it->stamp;
    it->lost = false;
    it->lostReason.clear();
    if (!elements.empty()) it->elements = std::move(elements);
    recordEdit("update external reference " + id, std::move(before));
    return true;
}

Status PartDocument::setExternalReferenceLive(const std::string& id, const std::string& liveStamp, const std::string& lostReason) {
    auto it = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (it == externalReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    it->liveStamp = liveStamp;
    it->lost = !lostReason.empty();
    it->lostReason = lostReason;
    return std::monostate{};
}

Status PartDocument::freezeExternalReference(const std::string& id, bool frozen) {
    auto it = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (it == externalReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    if (it->locked) return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is locked");
    if (it->broken) return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is broken");
    if (it->frozen == frozen) return std::monostate{};
    State before = captureState();
    it->frozen = frozen;
    recordEdit(std::string(frozen ? "freeze" : "unfreeze") + " external reference " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::lockExternalReference(const std::string& id, bool locked) {
    auto it = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (it == externalReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    if (it->locked == locked) return std::monostate{};
    State before = captureState();
    it->locked = locked;
    recordEdit(std::string(locked ? "lock" : "unlock") + " external reference " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::breakExternalReference(const std::string& id) {
    auto it = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (it == externalReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    if (it->locked) return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is locked");
    if (it->broken) return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is already broken");
    State before = captureState();
    it->broken = true;
    it->frozen = false;
    it->lost = false;
    it->lostReason.clear();
    it->liveStamp.clear();
    it->sourcePath.clear();
    it->hostPath.clear();
    it->elements.clear();
    it->publication.clear();
    recordEdit("break external reference " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::rebindToPublication(const std::string& id, const std::string& publication) {
    auto it = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (it == externalReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    if (it->locked) return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is locked");
    if (it->broken) return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is broken");
    if (publication.empty()) return Status::failure(ErrorCode::InvalidInput, "the publication to rebind '" + id + "' to is empty");
    if (it->publication == publication) return std::monostate{};
    State before = captureState();
    it->publication = publication;
    recordEdit("rebind external reference " + id + " to a publication", std::move(before));
    return std::monostate{};
}

Status PartDocument::removeExternalReference(const std::string& id) {
    auto it = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (it == externalReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    if (it->locked) return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is locked");
    if (const auto users = usersOf(nodes_, id); !users.empty())
        return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is used by '" + users.front() + "'");
    State before = captureState();
    externalReferences_.erase(it);
    recordEdit("remove external reference " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::renameExternalReference(const std::string& id, std::string name) {
    auto it = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (it == externalReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    if (it->locked) return Status::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is locked");
    if (name.size() > 128) return Status::failure(ErrorCode::InvalidInput, "the external reference name is longer than 128 characters");
    if (it->name == name) return std::monostate{};
    State before = captureState();
    it->name = std::move(name);
    recordEdit("rename external reference " + id, std::move(before));
    return std::monostate{};
}

std::vector<ExternalReferenceInfo> PartDocument::externalReferences() const {
    std::vector<ExternalReferenceInfo> out;
    for (const SavedExternalReference& r : externalReferences_) {
        ExternalReferenceInfo info;
        info.saved = r;
        info.state = stateOf(r);
        info.usedBy = usersOf(nodes_, r.id);
        info.edgeCount = countOf(r.shape, TopAbs_EDGE);
        out.push_back(std::move(info));
    }
    return out;
}

bool PartDocument::usesExternalReferences() const {
    if (!externalReferences_.empty()) return true;
    for (const auto& n : nodes_)
        if (!externalIdsOf(n->options).empty()) return true;
    return false;
}

Result<std::vector<std::size_t>> PartDocument::projectExternalEdges(const std::string& sketchId, const std::string& id, bool construction) {
    using R = Result<std::vector<std::size_t>>;
    auto info = feature(sketchId);
    if (!info) return R::failure(ErrorCode::InvalidInput, "no feature '" + sketchId + "'");
    if (info.value().type != "Sketch" || !info.value().sketch) return R::failure(ErrorCode::InvalidInput, "'" + sketchId + "' is not a sketch");
    const auto ref = std::find_if(externalReferences_.begin(), externalReferences_.end(), [&](const SavedExternalReference& r) { return r.id == id; });
    if (ref == externalReferences_.end()) return R::failure(ErrorCode::InvalidInput, "no external reference '" + id + "'");
    if (ref->kind != ExternalGeometryKind::Edges) return R::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' is not of edges");
    const auto number = idNumber(id);
    if (!number) return R::failure(ErrorCode::InvalidInput, "the external reference '" + id + "' has no number");
    if (!info.value().sketchResult) return R::failure(ErrorCode::InvalidInput, "the sketch '" + sketchId + "' is not built: rebuild first");
    const SketchPlacement placement = info.value().sketchResult->placement;

    SketchData data = *info.value().sketch;
    std::vector<std::size_t> created;
    std::size_t k = 0;
    for (TopExp_Explorer ex(ref->shape, TopAbs_EDGE); ex.More(); ex.Next(), ++k) {
        if (k >= 4096) return R::failure(ErrorCode::InvalidInput, "more than 4096 edges in one external reference");
        auto pe = projectEdge(placement, TopoDS::Edge(ex.Current()));
        if (!pe) return R::failure(pe.error().code, pe.error().message);
        if (!pe.value().curve) continue;
        const int projection = kExternalProjectionBase + *number * 4096 + static_cast<int>(k);
        data.geometry.push_back(projectedDefinition(data, *pe.value().curve, projection, construction));
        created.push_back(data.geometry.size());
    }
    if (created.empty()) return R::failure(ErrorCode::InvalidInput, "every edge of the external reference projects to a point");

    const bool own = !inTransaction();
    if (own) {
        if (auto st = beginTransaction("project external edges " + id); !st) return R::failure(st.error().code, st.error().message);
    }
    auto fail = [&](const Error& e) {
        if (own) abortTransaction();
        return R::failure(e.code, e.message);
    };
    const auto& options = info.value().options;
    const auto current = options.find("externalRefs");
    std::string list = current == options.end() ? std::string() : current->second;
    const auto have = externalIdsOf({{"externalRefs", list}});
    if (std::find(have.begin(), have.end(), id) == have.end()) {
        list += list.empty() ? id : "," + id;
        if (auto st = setOption(sketchId, "externalRefs", list); !st) return fail(st.error());
    }
    if (auto st = setSketch(sketchId, std::move(data)); !st) return fail(st.error());
    if (own) {
        if (auto st = commitTransaction(); !st) return R::failure(st.error().code, st.error().message);
    }
    return created;
}

}  // namespace bendcore::modeling

namespace bendcore::modeling {

Status PartDocument::setAdaptiveParameter(const std::string& variable, bool adaptive, std::optional<double> min, std::optional<double> max) {
    auto at = std::find_if(adaptive_.begin(), adaptive_.end(), [&](const AdaptiveParameter& a) { return a.variable == variable; });
    if (!adaptive) {
        if (at == adaptive_.end()) return std::monostate{};
        State before = captureState();
        adaptive_.erase(at);
        recordEdit("clear adaptive parameter " + variable, std::move(before));
        return std::monostate{};
    }
    const bool local = std::any_of(variables_.begin(), variables_.end(), [&](const auto& v) { return v.first == variable; });
    if (!local) return Status::failure(ErrorCode::InvalidInput, "no variable '" + variable + "' to make adaptive");
    if ((min && !std::isfinite(*min)) || (max && !std::isfinite(*max)))
        return Status::failure(ErrorCode::InvalidInput, "the bounds of the adaptive parameter '" + variable + "' must be finite");
    if (min && max && *min > *max)
        return Status::failure(ErrorCode::InvalidInput, "the lower bound of the adaptive parameter '" + variable + "' exceeds the upper one");
    AdaptiveParameter next{variable, min, max};
    if (at != adaptive_.end() && *at == next) return std::monostate{};
    State before = captureState();
    if (at != adaptive_.end()) *at = std::move(next);
    else adaptive_.push_back(std::move(next));
    recordEdit("set adaptive parameter " + variable, std::move(before));
    return std::monostate{};
}

std::vector<AdaptiveParameter> PartDocument::adaptiveParameters() const {
    std::vector<AdaptiveParameter> out;
    for (const AdaptiveParameter& a : adaptive_)
        if (std::any_of(variables_.begin(), variables_.end(), [&](const auto& v) { return v.first == a.variable; })) out.push_back(a);
    return out;
}

bool PartDocument::usesAdaptiveParameters() const { return !adaptiveParameters().empty(); }

}  // namespace bendcore::modeling
