// Отмена и повтор изменений документа сборки снимками состояния
// (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 11).

#include <bendcore/assembly_v2/history.hpp>

#include <utility>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

AssemblyHistory::AssemblyHistory(AssemblyDocument document, HistoryOptions options)
    : doc_(std::move(document)), options_(options) {}

void AssemblyHistory::record(std::string label, AssemblyDocument before) {
    undo_.push_back({std::move(label), std::move(before)});
    if (undo_.size() > options_.maxDepth) undo_.erase(undo_.begin());
    redo_.clear();
}

Status AssemblyHistory::solveNow() {
    auto r = doc_.solve(options_.solver);
    if (!r) return r.error();
    return std::monostate{};
}

Status AssemblyHistory::apply(std::string label, const std::function<Status(AssemblyDocument&)>& edit, bool solve) {
    if (!edit) return Status::failure(ErrorCode::InvalidInput, "edit function is empty");
    AssemblyDocument before = doc_;
    Status s = edit(doc_);
    if (s && solve) s = solveNow();
    if (!s) {
        doc_ = std::move(before);
        return s;
    }
    if (options_.afterEdit) {
        AssemblyDocument edited = doc_;
        // A failed solve of the derived changes keeps the user's edit without them.
        if (options_.afterEdit(doc_) && options_.solveAfterEdit && !solveNow()) doc_ = std::move(edited);
    }
    record(std::move(label), std::move(before));
    return s;
}

Result<OccurrenceId> AssemblyHistory::insertComponent(DefinitionId definition, const Transform& placement,
                                                      std::string name, std::optional<DefinitionId> parent) {
    OccurrenceId id = 0;
    auto s = apply(
        "Insert component",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.addOccurrence(definition, placement, std::move(name), parent);
            if (!r) return r.error();
            id = r.value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return id;
}

Result<NewPartInContextResult> AssemblyHistory::createPartInContext(const NewPartInContext& spec) {
    NewPartInContextResult out;
    auto s = apply(
        "New part in context",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.createPartInContext(spec);
            if (!r) return r.error();
            out = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return out;
}

Result<ReplaceReport> AssemblyHistory::commitPartInContext(DefinitionId id, modeling::PartDocument& part) {
    ReplaceReport report;
    auto s = apply(
        "Edit part in context",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.commitPartInContext(id, part);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Result<ContextRebuildReport> AssemblyHistory::rebuildInContext(const std::vector<DefinitionId>& only) {
    ContextRebuildReport report;
    auto s = apply(
        "Rebuild in context",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.rebuildInContext(only);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Status AssemblyHistory::removeComponent(OccurrenceId id) {
    return apply("Remove component", [&](AssemblyDocument& d) { return d.removeOccurrence(id); }, options_.solveAfterEdit);
}

Result<ReplaceReport> AssemblyHistory::replaceComponent(OccurrenceId id, DefinitionId definition) {
    ReplaceReport report;
    auto s = apply(
        "Replace component",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.replaceOccurrenceDefinition(id, definition);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Status AssemblyHistory::setConfigurationTable(AssemblyConfigurationTable table, const LoadOptions& options) {
    ActivationOptions a;
    a.solve = options_.solveAfterEdit;
    a.solver = options_.solver;
    return apply("Configuration table",
                 [&](AssemblyDocument& d) { return d.setConfigurationTable(std::move(table), options, a); });
}

Result<ConfigurationActivation> AssemblyHistory::activateConfiguration(const std::string& designation,
                                                                       const LoadOptions& options) {
    ConfigurationActivation report;
    ActivationOptions a;
    a.solve = options_.solveAfterEdit;
    a.solver = options_.solver;
    auto s = apply("Activate configuration", [&](AssemblyDocument& d) -> Status {
        auto r = d.activateConfiguration(designation, options, a);
        if (!r) return r.error();
        report = std::move(r).value();
        return std::monostate{};
    });
    if (!s) return s.error();
    return report;
}

Result<ReplaceReport> AssemblyHistory::setComponentConfiguration(OccurrenceId id, const std::string& configuration,
                                                                 const LoadOptions& options) {
    ReplaceReport report;
    auto s = apply(
        "Component configuration",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.setOccurrenceConfiguration(id, configuration, options);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Result<SubassemblyCommitReport> AssemblyHistory::commitSubassembly(DefinitionId id, const AssemblyDocument& edited,
                                                                   const LoadOptions& options,
                                                                   const SaveOptions& saveOptions) {
    SubassemblyCommitReport report;
    auto s = apply(
        "Edit subassembly",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.commitSubassembly(id, edited, options, saveOptions);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Result<SubassemblyCommitReport> AssemblyHistory::reloadSubassembly(DefinitionId id, const LoadOptions& options) {
    SubassemblyCommitReport report;
    auto s = apply(
        "Reload subassembly",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.reloadSubassembly(id, options);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Result<ReplaceReport> AssemblyHistory::reloadPart(DefinitionId id, const LoadOptions& options) {
    ReplaceReport report;
    auto s = apply(
        "Reload part",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.reloadPart(id, options.parts);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

void AssemblyHistory::sourceSaved(const std::string& source, std::string_view text) {
    auto mark = [&](AssemblyDocument& d) {
        const auto it = d.pendingSources().find(source);
        if (it != d.pendingSources().end() && *it->second != text) {
            // A later edit of the file stays pending; only the file text known to be on disk changes.
            const auto keep = it->second;
            d.sourceSaved(source, text);
            d.setPendingSource(source, keep);
        } else {
            d.sourceSaved(source, text);
        }
    };
    mark(doc_);
    for (Step& s : undo_) mark(s.state);
    for (Step& s : redo_) mark(s.state);
}

Status AssemblyHistory::moveComponent(OccurrenceId id, const Transform& placement) {
    return apply("Move component", [&](AssemblyDocument& d) { return d.setPlacement(id, placement); });
}

Status AssemblyHistory::setFixed(OccurrenceId id, bool fixed) {
    return apply(fixed ? "Fix component" : "Float component", [&](AssemblyDocument& d) { return d.setFixed(id, fixed); },
                 options_.solveAfterEdit);
}

Status AssemblyHistory::setComponentSuppressed(OccurrenceId id, bool suppressed) {
    return apply(suppressed ? "Suppress component" : "Unsuppress component",
                 [&](AssemblyDocument& d) { return d.setOccurrenceSuppressed(id, suppressed); }, options_.solveAfterEdit);
}

Status AssemblyHistory::setFlexible(OccurrenceId id, bool flexible) {
    return apply(flexible ? "Flexible subassembly" : "Rigid subassembly",
                 [&](AssemblyDocument& d) { return d.setOccurrenceFlexible(id, flexible); }, options_.solveAfterEdit);
}

Status AssemblyHistory::moveFlexibleComponent(const OccurrencePath& path, const Transform& placement) {
    return apply("Move component", [&](AssemblyDocument& d) { return d.setComponentPlacement(path, placement); });
}

Status AssemblyHistory::setFlexibleComponentFixed(const OccurrencePath& path, bool fixed) {
    return apply(fixed ? "Fix component" : "Float component",
                 [&](AssemblyDocument& d) { return d.setComponentFixed(path, fixed); }, options_.solveAfterEdit);
}

Result<MateId> AssemblyHistory::addMate(MateSpec spec, std::optional<DefinitionId> container) {
    MateId id = 0;
    auto s = apply(
        "Add mate",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.addMate(std::move(spec), container);
            if (!r) return r.error();
            id = r.value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return id;
}

Status AssemblyHistory::editMate(MateId id, MateSpec spec) {
    return apply("Edit mate", [&](AssemblyDocument& d) { return d.editMate(id, std::move(spec)); }, options_.solveAfterEdit);
}

Status AssemblyHistory::removeMate(MateId id) {
    return apply("Remove mate", [&](AssemblyDocument& d) { return d.removeMate(id); }, options_.solveAfterEdit);
}

Status AssemblyHistory::setMateSuppressed(MateId id, bool suppressed) {
    return apply(suppressed ? "Suppress mate" : "Unsuppress mate",
                 [&](AssemblyDocument& d) { return d.setMateSuppressed(id, suppressed); }, options_.solveAfterEdit);
}

namespace {

template <typename Spec, typename Add>
Result<PatternId> addPatternStep(AssemblyHistory& h, const char* label, const Spec& spec, Add add, bool solve) {
    PatternId id = 0;
    auto s = h.apply(
        label,
        [&](AssemblyDocument& d) -> Status {
            auto r = add(d, spec);
            if (!r) return r.error();
            id = r.value();
            return std::monostate{};
        },
        solve);
    if (!s) return s.error();
    return id;
}

}  // namespace

Result<PatternId> AssemblyHistory::addLinearPattern(const LinearPatternSpec& spec) {
    return addPatternStep(*this, "Linear pattern", spec,
                          [](AssemblyDocument& d, const LinearPatternSpec& s) { return d.addLinearPattern(s); },
                          options_.solveAfterEdit);
}

Result<PatternId> AssemblyHistory::addCircularPattern(const CircularPatternSpec& spec) {
    return addPatternStep(*this, "Circular pattern", spec,
                          [](AssemblyDocument& d, const CircularPatternSpec& s) { return d.addCircularPattern(s); },
                          options_.solveAfterEdit);
}

Result<PatternId> AssemblyHistory::addFeaturePattern(const FeaturePatternSpec& spec) {
    return addPatternStep(*this, "Feature pattern", spec,
                          [](AssemblyDocument& d, const FeaturePatternSpec& s) { return d.addFeaturePattern(s); },
                          options_.solveAfterEdit);
}

Result<PatternId> AssemblyHistory::addCurvePattern(const CurvePatternSpec& spec) {
    return addPatternStep(*this, "Curve pattern", spec,
                          [](AssemblyDocument& d, const CurvePatternSpec& s) { return d.addCurvePattern(s); },
                          options_.solveAfterEdit);
}

Result<PatternId> AssemblyHistory::addChainPattern(const ChainPatternSpec& spec) {
    return addPatternStep(*this, "Chain pattern", spec,
                          [](AssemblyDocument& d, const ChainPatternSpec& s) { return d.addChainPattern(s); },
                          options_.solveAfterEdit);
}

Result<PatternId> AssemblyHistory::addPointsPattern(const PointsPatternSpec& spec) {
    return addPatternStep(*this, "Sketch points pattern", spec,
                          [](AssemblyDocument& d, const PointsPatternSpec& s) { return d.addPointsPattern(s); },
                          options_.solveAfterEdit);
}

Result<PatternId> AssemblyHistory::addTablePattern(const TablePatternSpec& spec) {
    return addPatternStep(*this, "Table pattern", spec,
                          [](AssemblyDocument& d, const TablePatternSpec& s) { return d.addTablePattern(s); },
                          options_.solveAfterEdit);
}

Status AssemblyHistory::editPattern(PatternId id, PatternSpec spec) {
    return apply("Edit pattern", [&](AssemblyDocument& d) { return d.editPattern(id, std::move(spec)); },
                 options_.solveAfterEdit);
}

Status AssemblyHistory::setPatternSkip(PatternId id, const std::vector<std::string>& skipKeys) {
    return apply("Skip pattern instances", [&](AssemblyDocument& d) { return d.setPatternSkip(id, skipKeys); },
                 options_.solveAfterEdit);
}

Result<std::vector<OccurrenceId>> AssemblyHistory::explodePattern(PatternId id) {
    std::vector<OccurrenceId> out;
    auto s = apply(
        "Split pattern",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.explodePattern(id);
            if (!r) return r.error();
            out = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return out;
}

Result<MirrorReport> AssemblyHistory::mirrorComponent(const MirrorComponentSpec& spec) {
    MirrorReport report;
    auto s = apply(
        "Mirror component",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.mirrorComponent(spec);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Status AssemblyHistory::removePattern(PatternId id) {
    return apply("Remove pattern", [&](AssemblyDocument& d) { return d.removePattern(id); }, options_.solveAfterEdit);
}

Result<FormSubassemblyReport> AssemblyHistory::formSubassembly(const FormSubassemblySpec& spec) {
    FormSubassemblyReport report;
    auto s = apply(
        "Form subassembly",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.formSubassembly(spec);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Result<DissolveReport> AssemblyHistory::dissolveSubassembly(const OccurrencePath& path) {
    DissolveReport report;
    auto s = apply(
        "Dissolve subassembly",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.dissolveSubassembly(path);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Result<MoveToParentReport> AssemblyHistory::moveOccurrenceTo(const OccurrencePath& source, const OccurrencePath& newParent) {
    MoveToParentReport report;
    auto s = apply(
        "Move component to level",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.moveOccurrenceTo(source, newParent);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Result<CopyComponentsReport> AssemblyHistory::copyComponents(const CopyComponentsSpec& spec) {
    CopyComponentsReport report;
    auto s = apply(
        "Copy components",
        [&](AssemblyDocument& d) -> Status {
            auto r = d.copyComponents(spec);
            if (!r) return r.error();
            report = std::move(r).value();
            return std::monostate{};
        },
        options_.solveAfterEdit);
    if (!s) return s.error();
    return report;
}

Status AssemblyHistory::transformComponents(const std::vector<OccurrencePath>& components, const Transform& worldDelta,
                                            bool solve) {
    return apply("Move components", [&](AssemblyDocument& d) { return d.transformComponents(components, worldDelta); }, solve);
}

Result<Transform> AssemblyHistory::alignComponent(OccurrenceId moving, const std::vector<MateSpec>& specs) {
    Transform placement;
    auto s = apply("Align component", [&](AssemblyDocument& d) -> Status {
        auto r = d.alignComponent(moving, specs);
        if (!r) return r.error();
        placement = r.value();
        return std::monostate{};
    });
    if (!s) return s.error();
    return placement;
}

Result<DocumentSolveReport> AssemblyHistory::solve() {
    DocumentSolveReport report;
    auto s = apply("Solve", [&](AssemblyDocument& d) -> Status {
        auto r = d.solve(options_.solver);
        if (!r) return r.error();
        report = std::move(r).value();
        return std::monostate{};
    });
    if (!s) return s.error();
    return report;
}

Status AssemblyHistory::undo() {
    if (undo_.empty()) return Status::failure(ErrorCode::InvalidInput, "nothing to undo");
    Step step = std::move(undo_.back());
    undo_.pop_back();
    redo_.push_back({step.label, std::move(doc_)});
    doc_ = std::move(step.state);
    return std::monostate{};
}

Status AssemblyHistory::redo() {
    if (redo_.empty()) return Status::failure(ErrorCode::InvalidInput, "nothing to redo");
    Step step = std::move(redo_.back());
    redo_.pop_back();
    undo_.push_back({step.label, std::move(doc_)});
    doc_ = std::move(step.state);
    return std::monostate{};
}

void AssemblyHistory::clear() {
    undo_.clear();
    redo_.clear();
}

}  // namespace bendcore::assembly_v2
