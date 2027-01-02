// Derived parts of the part document (docs/modeling/BODIES_LEVEL2.md, "Производная деталь"): the
// source parts kept in the document, their evaluation, the link update, "save bodies as parts" and
// the orientation sign of a mirror part.

#include "part_document_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace bendcore::modeling {

namespace {

Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

bool isIdentifier(const std::string& s) {
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s.front()))) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}

// Builds the source part: fromJson, the configuration, the final shape. The result carries the
// error when the source does not load, has no body or has no such configuration.
std::shared_ptr<DerivedEval> buildDerived(const DerivedSource& source, const std::shared_ptr<const FeatureRegistry>& registry) {
    auto ev = std::make_shared<DerivedEval>();
    ev->key = derivedKey(source);
    RebuildReport report;
    auto doc = PartDocument::fromJson(source.json, registry, &report);
    if (!doc) {
        ev->error = doc.error().message;
        return ev;
    }
    PartDocument& part = doc.value();
    if (!source.configuration.empty()) {
        if (auto st = part.activateConfiguration(source.configuration); !st) {
            ev->error = st.error().message;
            return ev;
        }
        report = part.rebuild();
    }
    NamedShape shape = part.finalShape();
    if (shape.isNull() || shape.bodyCount() == 0) {
        ev->error = "the source part has no body";
        return ev;
    }
    for (const std::string& id : report.failed) {
        auto f = part.feature(id);
        ev->warnings.push_back("feature '" + id + "' of the source part failed" +
                               (f && !f.value().messages.empty() ? ": " + f.value().messages.back() : std::string()));
    }
    ev->bodies = part.bodies();
    ev->orientation = part.orientationSign();
    ev->shape = std::make_shared<const NamedShape>(std::move(shape));
    return ev;
}

}  // namespace

std::uint64_t derivedKey(const DerivedSource& source) {
    if (source.contentKey == 0) {
        Hasher h;
        h.add(source.json);
        h.add(source.configuration);
        source.contentKey = h.value() | 1;  // 0 means "not computed"
    }
    return source.contentKey;
}

DerivedSource* PartDocument::derivedEntry(const std::string& id) {
    for (auto& d : derived_)
        if (d.id == id) return &d;
    return nullptr;
}

std::shared_ptr<const DerivedEval> PartDocument::evaluateDerived(const std::string& id) {
    DerivedSource* d = derivedEntry(id);
    if (!d) return nullptr;
    auto it = derivedEval_.find(id);
    if (it != derivedEval_.end() && it->second->key == derivedKey(*d)) return it->second;
    auto ev = buildDerived(*d, registry_);
    derivedEval_[id] = ev;
    return ev;
}

Result<std::string> PartDocument::addDerivedSource(DerivedSource source) {
    using R = Result<std::string>;
    if (source.id.empty()) {
        for (int k = 1;; ++k) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%03d", k);
            const std::string candidate = std::string("Source") + buf;
            if (!derivedEntry(candidate)) {
                source.id = candidate;
                break;
            }
        }
    } else if (!isIdentifier(source.id)) {
        return R::failure(ErrorCode::InvalidInput, "invalid source id '" + source.id + "'");
    } else if (derivedEntry(source.id)) {
        return R::failure(ErrorCode::InvalidInput, "source '" + source.id + "' already exists");
    }
    if (source.name.find_first_of("\r\n") != std::string::npos)
        return R::failure(ErrorCode::InvalidInput, "the source name must be a single line");
    source.revision = 1;
    source.contentKey = 0;
    auto ev = buildDerived(source, registry_);
    if (!ev->error.empty()) return R::failure(ErrorCode::InvalidInput, "source part '" + source.id + "': " + ev->error);
    State before = captureState();
    std::string id = source.id;
    derivedEval_[id] = ev;
    derived_.push_back(std::move(source));
    recordEdit("add source " + id, std::move(before));
    return id;
}

Result<bool> PartDocument::updateDerivedSource(const std::string& id, std::string json) {
    using R = Result<bool>;
    DerivedSource* d = derivedEntry(id);
    if (!d) return R::failure(ErrorCode::InvalidInput, "no source part '" + id + "'");
    DerivedSource next = *d;
    next.json = std::move(json);
    next.contentKey = 0;
    if (derivedKey(next) == derivedKey(*d)) return false;
    auto ev = buildDerived(next, registry_);
    if (!ev->error.empty()) return R::failure(ErrorCode::InvalidInput, "source part '" + id + "': " + ev->error);
    State before = captureState();
    ++next.revision;
    derivedEval_[id] = ev;
    *d = std::move(next);
    recordEdit("update source " + id, std::move(before));
    return true;
}

Status PartDocument::setDerivedSourceConfiguration(const std::string& id, const std::string& configuration) {
    DerivedSource* d = derivedEntry(id);
    if (!d) return fail(ErrorCode::InvalidInput, "no source part '" + id + "'");
    if (d->configuration == configuration) return std::monostate{};
    DerivedSource next = *d;
    next.configuration = configuration;
    next.contentKey = 0;
    auto ev = buildDerived(next, registry_);
    if (!ev->error.empty()) return fail(ErrorCode::InvalidInput, "source part '" + id + "': " + ev->error);
    State before = captureState();
    derivedEval_[id] = ev;
    *d = std::move(next);
    recordEdit("set configuration of source " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::removeDerivedSource(const std::string& id) {
    auto it = std::find_if(derived_.begin(), derived_.end(), [&](const DerivedSource& d) { return d.id == id; });
    if (it == derived_.end()) return fail(ErrorCode::InvalidInput, "no source part '" + id + "'");
    for (const auto& n : nodes_) {
        const auto so = n->options.find("sourcePart");
        if (so != n->options.end() && so->second == id)
            return fail(ErrorCode::InvalidInput, "source part '" + id + "' is used by feature '" + n->id + "'");
    }
    State before = captureState();
    derived_.erase(it);
    derivedEval_.erase(id);
    recordEdit("remove source " + id, std::move(before));
    return std::monostate{};
}

std::vector<DerivedSourceInfo> PartDocument::derivedSources() const {
    std::vector<DerivedSourceInfo> out;
    for (const DerivedSource& d : derived_) {
        DerivedSourceInfo info;
        info.source = d;
        std::shared_ptr<const DerivedEval> ev;
        if (auto it = derivedEval_.find(d.id); it != derivedEval_.end() && it->second->key == derivedKey(d)) ev = it->second;
        else ev = buildDerived(d, registry_);
        info.error = ev->error;
        info.warnings = ev->warnings;
        info.bodies = ev->bodies;
        info.mirrored = ev->orientation < 0;
        for (const auto& n : nodes_) {
            const auto so = n->options.find("sourcePart");
            if (so != n->options.end() && so->second == d.id) info.usedBy.push_back(n->id);
        }
        out.push_back(std::move(info));
    }
    return out;
}

Result<PartDocument> PartDocument::saveBodiesAsPart(const std::vector<std::string>& bodyNames, const std::string& name) const {
    using R = Result<PartDocument>;
    const NamedShape shape = finalShape();
    if (shape.isNull() || shape.bodyCount() == 0) return R::failure(ErrorCode::InvalidInput, "the part has no body to save");
    for (const std::string& b : bodyNames) {
        if (!shape.findBody(b)) {
            std::string have;
            for (const auto& n : shape.bodyNames()) have += (have.empty() ? "" : ", ") + n;
            return R::failure(ErrorCode::InvalidInput, "the part has no body '" + b + "' (bodies: " + have + ")");
        }
        if (b.find_first_of(",\r\n") != std::string::npos)
            return R::failure(ErrorCode::InvalidInput, "invalid body name '" + b + "'");
    }
    if (name.find_first_of("\r\n") != std::string::npos)
        return R::failure(ErrorCode::InvalidInput, "the part name must be a single line");
    auto json = toJson();
    if (!json) return R::failure(json.error().code, json.error().message);
    PartDocument out(registry_);
    DerivedSource src;
    src.id = "Source001";
    src.name = !properties_.name.empty() ? properties_.name : !properties_.designation.empty() ? properties_.designation : "part";
    src.json = std::move(json).value();
    src.configuration = table_.active;
    out.derived_.push_back(std::move(src));
    FeatureSpec spec;
    spec.type = "DerivedPart";
    spec.id = "DerivedPart001";
    spec.options["sourcePart"] = "Source001";
    std::string joined;
    for (const std::string& b : bodyNames) joined += (joined.empty() ? "" : ",") + b;
    spec.options["bodies"] = joined;
    if (auto id = out.addFeature(std::move(spec)); !id) return R::failure(id.error().code, id.error().message);
    DocumentProperties props;
    props.name = name;
    props.material = properties_.material;
    props.density = properties_.density;
    props.developer = properties_.developer;
    props.organization = properties_.organization;
    if (auto st = out.setProperties(std::move(props)); !st) return R::failure(st.error().code, st.error().message);
    out.clearHistory();
    out.rebuild();
    auto f = out.feature("DerivedPart001");
    if (!f || (f.value().state != FeatureState::Ok && f.value().state != FeatureState::Warning)) {
        return R::failure(ErrorCode::OperationFailed,
                          "the derived part did not build: " + (f && !f.value().messages.empty() ? f.value().messages.back() : "unknown"));
    }
    return R(std::move(out));
}

int PartDocument::orientationSign() const {
    int sign = 1;
    const std::size_t end = rollback_ ? std::min(*rollback_, nodes_.size()) : nodes_.size();
    for (std::size_t i = 0; i < end; ++i) {
        const Node& n = *nodes_[i];
        if ((n.state == FeatureState::Ok || n.state == FeatureState::Warning) && n.output) sign *= n.orientation;
    }
    return sign;
}

}  // namespace bendcore::modeling
