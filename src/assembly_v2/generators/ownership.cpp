// Manual edits of generator parts survive a rebuild (docs/assembly/GENERATORS.md, "Manual edits").

#include "ownership.hpp"

#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace bendcore::assembly_v2::generators::detail {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using nlohmann::json;
namespace m = modeling;

namespace {

json propertiesJson(const PartProperties& p) {
    json j = {{"designation", p.designation}, {"name", p.name}, {"material", p.material}, {"note", p.note}};
    if (p.density) j["density"] = *p.density;
    if (p.sectionCut) j["sectionCut"] = *p.sectionCut;
    if (p.massOverride) j["massOverride"] = *p.massOverride;
    if (p.centerOfMassOverride) j["centerOfMass"] = *p.centerOfMassOverride;
    return j;
}

PartProperties propertiesFrom(const json& j) {
    PartProperties p;
    p.designation = j.value("designation", std::string());
    p.name = j.value("name", std::string());
    p.material = j.value("material", std::string());
    p.note = j.value("note", std::string());
    if (j.contains("density")) p.density = j.at("density").get<double>();
    if (j.contains("sectionCut")) p.sectionCut = j.at("sectionCut").get<bool>();
    if (j.contains("massOverride")) p.massOverride = j.at("massOverride").get<double>();
    if (j.contains("centerOfMass")) p.centerOfMassOverride = j.at("centerOfMass").get<std::array<double, 3>>();
    return p;
}

Result<std::unique_ptr<m::PartDocument>> load(const std::string& text) {
    auto document = m::PartDocument::fromJson(text, m::partRegistry());
    if (!document) return document.error();
    return std::make_unique<m::PartDocument>(std::move(document).value());
}

}  // namespace

std::string Owned::dump() const {
    json j = {{"parts", json::object()}, {"mates", json::object()}, {"patterns", json::object()}};
    for (const auto& [role, p] : parts)
        j["parts"][role] = {{"occurrence", p.occurrence}, {"features", p.features}, {"properties", propertiesJson(p.properties)}, {"fixed", p.fixed}};
    for (const auto& [key, id] : mates) j["mates"][key] = id;
    for (const auto& [role, id] : patterns) j["patterns"][role] = id;
    return j.dump();
}

Owned Owned::parse(const std::string& text) {
    Owned o;
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return o;
    try {
        // Named values: items() of a temporary would not outlive the loop header.
        const json parts = j.value("parts", json::object()), mates = j.value("mates", json::object()),
                   patterns = j.value("patterns", json::object());
        for (const auto& [role, p] : parts.items()) {
            OwnedPart part;
            part.occurrence = p.at("occurrence").get<OccurrenceId>();
            part.features = p.at("features").get<std::vector<std::string>>();
            part.properties = propertiesFrom(p.at("properties"));
            part.fixed = p.value("fixed", false);
            o.parts.emplace(role, std::move(part));
        }
        for (const auto& [key, id] : mates.items()) o.mates.emplace(key, id.get<MateId>());
        for (const auto& [role, id] : patterns.items()) o.patterns.emplace(role, id.get<PatternId>());
    } catch (const json::exception&) {
        return {};
    }
    return o;
}

PartProperties mergeProperties(const PartProperties& current, const PartProperties& written, const PartProperties& fresh) {
    PartProperties out = fresh;
    auto keep = [&](auto member) {
        if (!(current.*member == written.*member)) out.*member = current.*member;
    };
    keep(&PartProperties::designation);
    keep(&PartProperties::name);
    keep(&PartProperties::material);
    keep(&PartProperties::density);
    keep(&PartProperties::sectionCut);
    keep(&PartProperties::note);
    keep(&PartProperties::massOverride);
    keep(&PartProperties::centerOfMassOverride);
    return out;
}

Result<std::vector<std::string>> featureIdsOf(const std::string& document) {
    // Read from the text: loading the document would rebuild the part once more (seconds for a gear).
    const json j = json::parse(document, nullptr, false);
    const auto features = j.is_object() ? j.find("features") : j.end();
    if (j.is_discarded() || !j.is_object() || features == j.end() || !features->is_array())
        return Error{ErrorCode::ParseError, "a generator part document has no feature list"};
    std::vector<std::string> ids;
    for (const json& f : *features) {
        if (!f.is_object() || !f.contains("id") || !f.at("id").is_string())
            return Error{ErrorCode::ParseError, "a generator part document has no feature list"};
        ids.push_back(f.at("id").get<std::string>());
    }
    return ids;
}

Result<std::optional<MergedDocument>> mergeDocument(const std::string& oldDocument, const std::string& freshDocument,
                                                    const std::vector<std::string>& owned) {
    auto loadedOld = load(oldDocument);
    if (!loadedOld) return loadedOld.error();
    m::PartDocument& old = *loadedOld.value();
    const std::set<std::string> ownedSet(owned.begin(), owned.end());
    const std::vector<std::string> ids = old.featureIds();
    bool userEdits = !old.configurationTable().columns.empty();
    std::vector<std::string> previous;
    for (const std::string& id : ids) {
        const auto info = old.feature(id);
        if (!ownedSet.count(id)) {
            userEdits = true;
            continue;
        }
        previous.push_back(id);
        if (info && info.value().suppressed) userEdits = true;
    }
    if (!userEdits) return std::optional<MergedDocument>{};

    auto loadedFresh = load(freshDocument);
    if (!loadedFresh) return loadedFresh.error();
    m::PartDocument& fresh = *loadedFresh.value();
    fresh.rebuild();
    const m::RebuildReport before = old.rebuild();
    const std::vector<std::string> next = fresh.featureIds();

    // Longest common subsequence of the feature types: which old feature each new one updates.
    auto typeOf = [](const m::PartDocument& d, const std::string& id) { return d.feature(id).value().type; };
    const std::size_t n = previous.size(), k = next.size();
    std::vector<std::vector<int>> lcs(n + 1, std::vector<int>(k + 1, 0));
    for (std::size_t i = n; i-- > 0;)
        for (std::size_t j = k; j-- > 0;)
            lcs[i][j] = typeOf(old, previous[i]) == typeOf(fresh, next[j]) ? lcs[i + 1][j + 1] + 1 : std::max(lcs[i + 1][j], lcs[i][j + 1]);
    std::map<std::string, std::string> matched;  // fresh id -> old id
    std::vector<std::string> removed;
    for (std::size_t i = 0, j = 0; i < n || j < k;) {
        if (i < n && j < k && typeOf(old, previous[i]) == typeOf(fresh, next[j])) {
            matched[next[j++]] = previous[i++];
        } else if (j >= k || (i < n && lcs[i + 1][j] >= lcs[i][j + 1])) {
            removed.push_back(previous[i++]);
        } else {
            ++j;
        }
    }
    for (const std::string& id : removed)
        if (auto s = old.removeFeature(id); !s) return s.error();

    std::map<std::string, std::string> finalId;  // fresh id -> id in the merged document
    std::vector<std::string> generated;
    std::string last;
    for (const std::string& id : next) {
        const m::FeatureInfo info = fresh.feature(id).value();
        std::map<std::string, std::string> links;
        for (const auto& [slot, target] : info.links) links[slot] = finalId.count(target) ? finalId.at(target) : target;
        if (const auto it = matched.find(id); it != matched.end()) {
            const std::string& at = it->second;
            const m::FeatureInfo was = old.feature(at).value();
            for (const auto& [name, value] : info.parameters)
                if (!was.parameters.count(name) || was.parameters.at(name) != value)
                    if (auto s = old.setParameter(at, name, value); !s) return s.error();
            for (const auto& [name, value] : info.options)
                if (!was.options.count(name) || was.options.at(name) != value)
                    if (auto s = old.setOption(at, name, value); !s) return s.error();
            for (const auto& [slot, target] : links)
                if (!was.links.count(slot) || was.links.at(slot) != target)
                    if (auto s = old.setLink(at, slot, target); !s) return s.error();
            if (info.sketch && was.sketch)
                if (auto s = old.setSketch(at, *info.sketch); !s) return s.error();
            finalId[id] = at;
        } else {
            m::FeatureSpec spec;
            spec.type = info.type;
            spec.parameters = info.parameters;
            spec.options = info.options;
            spec.references = info.references;
            spec.links = links;
            spec.sketch = info.sketch;
            spec.sketch3d = info.sketch3d;
            spec.tables = info.tables;
            std::size_t position = 0;
            if (!last.empty()) {
                const std::vector<std::string> now = old.featureIds();
                position = static_cast<std::size_t>(std::find(now.begin(), now.end(), last) - now.begin()) + 1;
            }
            auto added = old.addFeature(std::move(spec), position);
            if (!added) return added.error();
            finalId[id] = added.value();
        }
        last = finalId.at(id);
        generated.push_back(last);
    }
    const m::RebuildReport report = old.rebuild();
    for (const std::string& id : report.failed) {
        if (std::find(generated.begin(), generated.end(), id) == generated.end()) continue;
        std::string why;
        if (const auto info = old.feature(id))
            for (const std::string& s : info.value().messages) why += why.empty() ? s : "; " + s;
        return Error{ErrorCode::OperationFailed, "the generator part does not build with the features of the user: " + why};
    }
    auto data = partDataFromDocument(static_cast<const m::PartDocument&>(old));
    if (!data) return data.error();
    auto text = old.toJson();
    if (!text) return text.error();
    MergedDocument out{std::move(data).value(), std::move(generated), {}};
    for (const std::string& id : report.failed) {
        if (std::find(out.features.begin(), out.features.end(), id) != out.features.end() ||
            std::find(before.failed.begin(), before.failed.end(), id) != before.failed.end())
            continue;
        std::string why;
        if (const auto info = old.feature(id))
            for (const std::string& s : info.value().messages) why += why.empty() ? s : "; " + s;
        out.broken.emplace_back(id, why);
    }
    out.data.document = std::make_shared<const std::string>(std::move(text).value());
    return std::optional<MergedDocument>{std::move(out)};
}

}  // namespace bendcore::assembly_v2::generators::detail
