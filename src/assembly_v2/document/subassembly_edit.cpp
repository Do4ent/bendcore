// Subassembly editing in place, external subassembly sources and executions of embedded
// subassemblies (docs/assembly/ASSEMBLY_DOCUMENT.md, section 17).
//
// A subassembly is edited as a stand-alone assembly document (subassemblyDocument) and written back
// (commitSubassembly): the same code that edits any assembly edits the subassembly, so an edit in
// place and the same edit of the subassembly opened on its own give the same document.

#include "external_sources.hpp"

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status ok() { return std::monostate{}; }
Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

constexpr MateId kExternalMateBase = 0x80000000u;

void remapMateDefinitions(DocumentMate& m, const std::map<DefinitionId, DefinitionId>& map) {
    for (BoundElement& b : m.bound)
        if (auto it = map.find(b.definition); it != map.end()) b.definition = it->second;
    for (BoundElement& b : m.extraBound)
        if (auto it = map.find(b.definition); it != map.end()) b.definition = it->second;
}

void remapPatternDefinitions(ComponentPattern& p, const std::map<DefinitionId, DefinitionId>& map) {
    if (p.holeBound)
        if (auto it = map.find(p.holeBound->definition); it != map.end()) p.holeBound->definition = it->second;
}

// Definition of an embedded subassembly that is edited through its own document.
bool isEmbeddedEditable(const Definition& d) {
    return d.kind == DefinitionKind::Assembly && d.source.empty() && !d.external && !d.variant;
}

}  // namespace

// ---------------------------------------------------------------- sources

LoadOptions AssemblyDocument::effectiveOptions(const LoadOptions& options) const {
    if (pendingSources_.empty()) return options;
    LoadOptions o = options;
    o.assemblies = [pending = pendingSources_, inner = options.assemblies](const std::string& source) -> Result<std::string> {
        if (auto it = pending.find(source); it != pending.end()) return *it->second;
        if (!inner) return Error{ErrorCode::IoError, "no reader for subassembly documents"};
        return inner(source);
    };
    return o;
}

bool AssemblyDocument::canEditSubassembly(DefinitionId id) const {
    if (!hasDefinition(id) || id == root()) return false;
    const Definition& d = definitions_[id];
    if (d.kind != DefinitionKind::Assembly || d.variant || d.external) return false;
    if (d.source.empty()) return true;
    return splitConfigurationSource(d.source).second.empty();
}

Status AssemblyDocument::savePendingSources(const std::string& baseDirectory) {
    const auto pending = pendingSources_;
    for (const auto& [source, text] : pending) {
        std::filesystem::path p(source);
        if (p.is_relative() && !baseDirectory.empty()) p = std::filesystem::path(baseDirectory) / p;
        std::error_code ec;
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        if (!out) return fail(ErrorCode::IoError, "cannot open '" + p.string() + "' for writing");
        out << *text;
        out.close();
        if (!out) return fail(ErrorCode::IoError, "cannot write '" + p.string() + "'");
        sourceSaved(source, *text);
    }
    return ok();
}

void AssemblyDocument::sourceSaved(const std::string& source, std::string_view text) {
    pendingSources_.erase(source);
    const std::uint64_t hash = sourceTextHash(text);
    for (Definition& d : definitions_)
        if (!d.removed && !d.external && !d.source.empty() && splitConfigurationSource(d.source).first == source)
            d.sourceHash = hash;  // an external subassembly or a part with the same file
}

std::vector<ExternalSourceChange> AssemblyDocument::externalSourceChanges(const LoadOptions& options,
                                                                          bool includeUnchanged) const {
    std::vector<ExternalSourceChange> out;
    for (const Definition& d : definitions_) {
        if (d.removed || d.external || d.source.empty()) continue;
        const bool part = d.kind == DefinitionKind::Part;
        // Parts: the file is read as text only (never parsed); without a reader, or when the saved file has no
        // hash (format before v36), there is nothing to compare with: the part is not reported.
        if (part && (!options.partText || d.sourceHash == 0)) continue;
        ExternalSourceChange c;
        c.definition = d.id;
        c.name = d.name;
        c.kind = d.kind;
        c.source = splitConfigurationSource(d.source).first;
        const bool local = pendingSources_.count(c.source) > 0;
        bool changed = false;
        const AssemblySourceReader& reader = part ? options.partText : options.assemblies;
        if (!reader) {
            c.state = ExternalSourceState::Missing;
            c.message = "no reader for subassembly documents";
        } else if (auto text = reader(c.source); !text) {
            c.state = ExternalSourceState::Missing;
            c.message = "cannot read '" + c.source + "': " + text.error().message;
        } else {
            changed = sourceTextHash(text.value()) != d.sourceHash;
            if (changed && local) {
                c.state = ExternalSourceState::Conflict;
                c.message = "'" + c.source + "' was changed outside and has unsaved edits made in place";
            } else if (changed) {
                c.state = ExternalSourceState::Changed;
                c.message = "'" + c.source + "' was changed outside";
            } else if (local) {
                c.state = ExternalSourceState::LocalEdits;
                c.message = "'" + c.source + "' has edits made in place that are not saved to its file";
            } else {
                c.state = ExternalSourceState::Unchanged;
            }
        }
        if (c.state != ExternalSourceState::Unchanged || includeUnchanged) out.push_back(std::move(c));
    }
    return out;
}

// Reads the definition's document again (pending text first) and replaces its content; the
// occurrences that stay in the file keep their IDs.
Status AssemblyDocument::refillExternal(DefinitionId id, const LoadOptions& options, SubassemblyCommitReport& report) {
    const std::string path = splitConfigurationSource(definitions_[id].source).first;
    const LoadOptions eff = effectiveOptions(options);
    auto loaded = detail::loadExternal(definitions_[id].source, eff);
    if (!loaded) return loaded.error();
    std::set<OccurrenceId> before;
    for (const Occurrence& o : definitions_[id].occurrences) before.insert(o.id);
    if (auto m = mergeExternalImpl(id, loaded.value().document, definitions_[id].source, true, nullptr); !m) return m;
    for (const Occurrence& o : definitions_[id].occurrences) before.erase(o.id);
    report.removed.insert(report.removed.end(), before.begin(), before.end());
    if (!pendingSources_.count(path)) definitions_[id].sourceHash = loaded.value().sourceHash;
    return ok();
}

Result<SubassemblyCommitReport> AssemblyDocument::reloadSubassembly(DefinitionId id, const LoadOptions& options) {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Assembly || definitions_[id].external ||
        definitions_[id].source.empty())
        return Error{ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not an external subassembly"};
    const std::string path = splitConfigurationSource(definitions_[id].source).first;
    AssemblyDocument backup = *this;
    SubassemblyCommitReport report;
    pendingSources_.erase(path);
    for (const Definition& d : backup.definitions_) {
        if (d.kind != DefinitionKind::Assembly || d.external || d.source.empty() ||
            splitConfigurationSource(d.source).first != path)
            continue;
        if (auto s = refillExternal(d.id, options, report); !s) {
            *this = std::move(backup);
            return s.error();
        }
    }
    for (Occurrence& o : definitions_[0].occurrences) syncFlexible(o);
    revalidateMates(report.replace);
    pruneConfigurationColumns();
    return report;
}

// ---------------------------------------------------------------- configuration state

ConfigurationState AssemblyDocument::configurationState() const {
    ConfigurationState st;
    st.table = configurationTable();
    st.base = configurationBase();
    st.placements = configurationPlacements_;
    st.flexPlacements = configurationFlexPlacements_;
    return st;
}

Status AssemblyDocument::setConfigurationState(ConfigurationState state) {
    if (auto c = checkConfigurationTable(state.table); !c) return c;
    state.base.resize(state.table.columns.size());
    configurations_ = std::move(state.table);
    configurationBase_ = std::move(state.base);
    configurationPlacements_ = std::move(state.placements);
    configurationFlexPlacements_ = std::move(state.flexPlacements);
    return ok();
}

// ---------------------------------------------------------------- the document of a subassembly

Result<AssemblyDocument> AssemblyDocument::subassemblyDocument(DefinitionId id, const LoadOptions& options) const {
    if (!hasDefinition(id) || id == root() || definitions_[id].kind != DefinitionKind::Assembly)
        return Error{ErrorCode::InvalidInput, "definition " + std::to_string(id) + " is not a subassembly"};
    const Definition& def = definitions_[id];
    if (def.variant)
        return Error{ErrorCode::InvalidInput, "subassembly '" + def.name +
                                                  "' is a configuration of '" + definitions_[def.variant->base].name +
                                                  "'; edit the subassembly itself"};
    if (def.external)
        return Error{ErrorCode::InvalidInput, "subassembly '" + def.name + "' belongs to the document of another subassembly; edit it there"};
    if (!def.source.empty()) {
        if (!splitConfigurationSource(def.source).second.empty())
            return Error{ErrorCode::InvalidInput, "subassembly '" + def.name + "' is a configuration of '" +
                                                      splitConfigurationSource(def.source).first +
                                                      "'; edit the subassembly itself"};
        auto loaded = detail::loadExternal(def.source, effectiveOptions(options));
        if (!loaded) return loaded.error();
        AssemblyDocument doc = std::move(loaded.value().document);
        SubassemblyOrigin origin;
        origin.definition = id;
        origin.external = true;
        origin.source = def.source;
        doc.origin_ = std::move(origin);
        return doc;
    }

    AssemblyDocument sub(def.name);
    SubassemblyOrigin origin;
    origin.definition = id;
    origin.parentDefinition.push_back(id);
    std::map<DefinitionId, DefinitionId> toSub;
    toSub[id] = 0;
    std::function<DefinitionId(DefinitionId)> add = [&](DefinitionId p) -> DefinitionId {
        if (auto it = toSub.find(p); it != toSub.end()) return it->second;
        const auto n = static_cast<DefinitionId>(sub.definitions_.size());
        toSub[p] = n;
        origin.parentDefinition.push_back(p);
        sub.definitions_.push_back(definitions_[p]);
        sub.definitions_[n].id = n;
        for (std::size_t k = 0; k < sub.definitions_[n].occurrences.size(); ++k) {
            const DefinitionId c = add(sub.definitions_[n].occurrences[k].definition);
            sub.definitions_[n].occurrences[k].definition = c;
        }
        return n;
    };
    sub.definitions_[0].occurrences = def.occurrences;
    for (std::size_t k = 0; k < sub.definitions_[0].occurrences.size(); ++k) {
        const DefinitionId c = add(sub.definitions_[0].occurrences[k].definition);
        sub.definitions_[0].occurrences[k].definition = c;
    }
    sub.definitions_[0].properties = def.properties;
    sub.definitions_[0].color = def.color;
    sub.mates_ = def.mates;
    for (DocumentMate& m : sub.mates_) remapMateDefinitions(m, toSub);
    sub.patterns_ = def.patterns;
    for (ComponentPattern& p : sub.patterns_) remapPatternDefinitions(p, toSub);
    for (Definition& d : sub.definitions_) {
        for (DocumentMate& m : d.mates) remapMateDefinitions(m, toSub);
        for (ComponentPattern& p : d.patterns) remapPatternDefinitions(p, toSub);
        if (d.variant) {
            if (auto it = toSub.find(d.variant->base); it != toSub.end()) d.variant->base = it->second;
            else d.variant.reset();
        }
    }
    sub.nextOccurrence_ = nextOccurrence_;
    sub.nextMate_ = nextMate_;
    sub.nextExternalMate_ = nextExternalMate_;
    sub.nextPattern_ = nextPattern_;
    sub.pendingSources_ = pendingSources_;
    if (def.configurations)
        if (auto s = sub.setConfigurationState(*def.configurations); !s) return s.error();
    sub.origin_ = std::move(origin);
    if (auto u = sub.updatePatterns(); !u) return u.error();
    return sub;
}

// ---------------------------------------------------------------- writing back

Result<SubassemblyCommitReport> AssemblyDocument::commitSubassembly(DefinitionId id, const AssemblyDocument& edited,
                                                                    const LoadOptions& options,
                                                                    const SaveOptions& saveOptions) {
    if (!canEditSubassembly(id))
        return Error{ErrorCode::InvalidInput, "definition " + std::to_string(id) + " cannot be edited in place"};
    if (!edited.origin_ || edited.origin_->definition != id)
        return Error{ErrorCode::InvalidInput, "the document was not opened from definition " + std::to_string(id)};
    const SubassemblyOrigin& origin = *edited.origin_;
    AssemblyDocument backup = *this;
    SubassemblyCommitReport report;
    auto fail2 = [&](Error e) -> Result<SubassemblyCommitReport> {
        *this = std::move(backup);
        return e;
    };

    std::set<OccurrenceId> before;
    if (origin.external) {
        const std::string path = splitConfigurationSource(definitions_[id].source).first;
        auto text = edited.toJson(saveOptions);
        if (!text) return text.error();
        pendingSources_[path] = std::make_shared<const std::string>(std::move(text).value());
        const std::string dir = detail::directoryOf(definitions_[id].source);
        for (const auto& [k, v] : edited.pendingSources_) pendingSources_[detail::joinSource(dir, k)] = v;
        for (const Definition& d : backup.definitions_) {
            if (d.kind != DefinitionKind::Assembly || d.external || d.source.empty() ||
                splitConfigurationSource(d.source).first != path)
                continue;
            if (auto s = refillExternal(d.id, options, report); !s) return fail2(s.error());
        }
    } else {
        if (edited.nextOccurrence_ < nextOccurrence_ || edited.nextMate_ < nextMate_ || edited.nextPattern_ < nextPattern_)
            return Error{ErrorCode::InvalidInput, "the document changed while the subassembly was being edited"};
        for (const Occurrence& o : definitions_[id].occurrences) before.insert(o.id);
        // Definitions of the edited document -> definitions of this document (new ones are added).
        std::vector<DefinitionId> toParent(edited.definitions_.size(), 0);
        std::map<DefinitionId, DefinitionId> fromEdited;
        toParent[0] = id;
        fromEdited[0] = id;
        std::vector<std::size_t> created;
        for (std::size_t i = 1; i < edited.definitions_.size(); ++i) {
            if (i < origin.parentDefinition.size() && origin.parentDefinition[i]) {
                toParent[i] = *origin.parentDefinition[i];
            } else {
                const Definition& sd = edited.definitions_[i];
                if (sd.removed) continue;
                std::optional<DefinitionId> same;
                if (sd.kind == DefinitionKind::Part && !sd.source.empty())
                    for (const Definition& d : definitions_)
                        if (d.kind == DefinitionKind::Part && d.source == sd.source) same = d.id;
                if (same) {
                    toParent[i] = *same;
                } else {
                    Definition nd = sd;
                    nd.id = static_cast<DefinitionId>(definitions_.size());
                    toParent[i] = nd.id;
                    created.push_back(i);
                    definitions_.push_back(std::move(nd));
                }
            }
            fromEdited[static_cast<DefinitionId>(i)] = toParent[i];
        }
        const std::set<std::size_t> createdSet(created.begin(), created.end());
        auto remapOccurrences = [&](std::vector<Occurrence> occs) {
            for (Occurrence& o : occs) {
                o.definition = toParent.at(o.definition);
                // A flexible occurrence of the edited composition keeps its flag and the poses of its parts: they
                // are stored in the definition (and in its configurations) and shown wherever it is inserted.
                // The IDs of the occurrences are the same in the edit document and here.
                if (o.flexible && definitions_[o.definition].kind != DefinitionKind::Assembly) {
                    o.flexible = false;
                    o.flexComponents.clear();
                }
            }
            return occs;
        };
        for (std::size_t i = 0; i < edited.definitions_.size(); ++i) {
            const Definition& sd = edited.definitions_[i];
            if (sd.kind != DefinitionKind::Assembly) continue;
            Definition& pd = definitions_[toParent[i]];
            const bool isNew = createdSet.count(i) > 0;
            if (i != 0 && !isNew && !isEmbeddedEditable(sd)) continue;  // external / variant content is unchanged
            if (i != 0 && !isNew && !isEmbeddedEditable(pd)) continue;
            pd.occurrences = remapOccurrences(sd.occurrences);
            pd.mates = i == 0 ? edited.mates_ : sd.mates;
            pd.patterns = i == 0 ? edited.patterns_ : sd.patterns;
            for (DocumentMate& m : pd.mates) {
                remapMateDefinitions(m, fromEdited);
                if (isNew && m.id >= kExternalMateBase) m.id = nextExternalMate_++;
            }
            for (ComponentPattern& p : pd.patterns) remapPatternDefinitions(p, fromEdited);
            if (i == 0) {
                pd.properties = sd.properties;
                pd.color = sd.color;
                ConfigurationState st = edited.configurationState();
                if (st.table.empty()) pd.configurations.reset();
                else pd.configurations = std::move(st);
            }
        }
        nextOccurrence_ = std::max(nextOccurrence_, edited.nextOccurrence_);
        nextMate_ = std::max(nextMate_, edited.nextMate_);
        nextPattern_ = std::max(nextPattern_, edited.nextPattern_);
        for (const auto& [k, v] : edited.pendingSources_) pendingSources_[k] = v;
        for (const Occurrence& o : definitions_[id].occurrences) before.erase(o.id);
        report.removed.assign(before.begin(), before.end());

        // Executions of the subassembly: rebuild; one that no longer exists returns its users to the base.
        std::vector<DefinitionId> variants;
        for (const Definition& d : definitions_)
            if (d.variant && d.variant->base == id) variants.push_back(d.id);
        const ConfigurationState* cs = definitions_[id].configurations ? &*definitions_[id].configurations : nullptr;
        for (DefinitionId v : variants) {
            const std::string designation = definitions_[v].variant->designation;
            if (cs && cs->table.rowOf(designation)) continue;
            std::vector<OccurrenceId> users;
            for (const Definition& d : definitions_)
                for (const Occurrence& o : d.occurrences)
                    if (o.definition == v) users.push_back(o.id);
            for (OccurrenceId u : users) {
                auto r = setEmbeddedConfiguration(u, std::string(), options);
                if (!r) return fail2(r.error());
            }
        }
        for (DefinitionId v : variants) {
            const std::string designation = definitions_[v].variant->designation;
            if (!(cs && cs->table.rowOf(designation))) continue;
            if (auto s = refillVariant(v, options); !s) return fail2(s.error());
        }
    }
    for (Occurrence& o : definitions_[0].occurrences) syncFlexible(o);
    revalidateMates(report.replace);
    pruneConfigurationColumns();
    return report;
}

// ---------------------------------------------------------------- executions of embedded subassemblies

Status AssemblyDocument::refillVariant(DefinitionId variantId, const LoadOptions& options) {
    if (!definitions_[variantId].variant) return fail(ErrorCode::InvalidInput, "not a configuration of a subassembly");
    const VariantLink link = *definitions_[variantId].variant;
    auto sub = subassemblyDocument(link.base, options);
    if (!sub) return sub.error();
    AssemblyDocument doc = std::move(sub).value();
    if (!link.designation.empty()) {
        if (!doc.configurations_.rowOf(link.designation))
            return fail(ErrorCode::InvalidInput, "subassembly '" + definitions_[link.base].name + "': no configuration '" +
                                                     link.designation + "'");
        auto a = doc.activateConfiguration(link.designation, options);
        if (!a)
            return fail(a.error().code, "subassembly '" + definitions_[link.base].name + "', configuration '" +
                                            link.designation + "': " + a.error().message);
    }
    const SubassemblyOrigin origin = *doc.origin_;
    Definition& v = definitions_[variantId];
    v.properties = doc.configurationProperties();
    v.color = definitions_[link.base].color;
    return mergeExternalImpl(variantId, doc, std::string(), true, &origin);
}

Result<DefinitionId> AssemblyDocument::buildVariant(DefinitionId base, const std::string& designation,
                                                    const LoadOptions& options) {
    Definition v;
    v.id = static_cast<DefinitionId>(definitions_.size());
    v.kind = DefinitionKind::Assembly;
    v.name = definitions_[base].name + "#" + designation;
    v.properties = definitions_[base].properties;
    v.color = definitions_[base].color;
    v.external = true;
    v.variant = VariantLink{base, designation};
    definitions_.push_back(std::move(v));
    const DefinitionId id = definitions_.back().id;
    if (auto s = refillVariant(id, options); !s) {
        definitions_.pop_back();
        return s.error();
    }
    return id;
}

Result<ReplaceReport> AssemblyDocument::setEmbeddedConfiguration(OccurrenceId id, const std::string& configuration,
                                                               const LoadOptions& options) {
    const Occurrence* o = findOccurrence(id);
    const Definition& cur = definitions_[o->definition];
    const DefinitionId base = cur.variant ? cur.variant->base : cur.id;
    const Definition& b = definitions_[base];
    if (!configuration.empty() && !(b.configurations && b.configurations->table.rowOf(configuration)))
        return Error{ErrorCode::InvalidInput, "subassembly '" + b.name + "': no configuration '" + configuration + "'"};
    if (!configuration.empty() && !splitConfigurationSource(configuration).second.empty())
        return Error{ErrorCode::InvalidInput, "invalid configuration '" + configuration + "'"};
    AssemblyDocument backup = *this;
    std::optional<DefinitionId> target;
    if (configuration.empty()) {
        target = base;
    } else {
        for (const Definition& d : definitions_)
            if (d.variant && d.variant->base == base && d.variant->designation == configuration) target = d.id;
        if (!target) {
            auto built = buildVariant(base, configuration, options);
            if (!built) {
                *this = std::move(backup);
                return built.error();
            }
            target = built.value();
        }
    }
    if (*target == definitions_[findOccurrence(id)->definition].id) return ReplaceReport{};
    for (DocumentMate& m : mates_)
        for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
            GeometryRef* r = &m.spec.side(k);
            if (r->path.size() > 1 && r->path[0] == id)
                if (auto p = remapPathInto(r->path, *target)) r->path = std::move(*p);
        }
    for (ComponentPattern& p : patterns_)
        if (auto* f = std::get_if<FeaturePatternSpec>(&p.spec))
            if (f->seedHole.path.size() > 1 && f->seedHole.path[0] == id)
                if (auto np = remapPathInto(f->seedHole.path, *target)) f->seedHole.path = std::move(*np);
    auto r = replaceOccurrenceDefinition(id, *target);
    if (!r) *this = std::move(backup);
    return r;
}

}  // namespace bendcore::assembly_v2
