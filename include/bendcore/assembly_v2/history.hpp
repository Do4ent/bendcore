#pragma once

// Отмена и повтор изменений документа сборки (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 11).
//
// Каждое изменение — транзакция над AssemblyDocument: до неё запоминается снимок документа
// (определения, вхождения с положениями, сопряжения, массивы, виды; формы OCCT и карты
// имён — общие дескрипторы, не копируются). Ошибка внутри транзакции возвращает документ к
// снимку. undo() восстанавливает состояние до транзакции целиком, включая положения,
// которые записало решение сопряжений; redo() — состояние после неё.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::assembly_v2 {

struct HistoryOptions {
    std::size_t maxDepth = 200;  // старейшие шаги отбрасываются
    // Решать сопряжения в конце каждой транзакции, меняющей состав или сопряжения
    // (вставка, удаление, замена, сопряжения, подавление, массивы).
    bool solveAfterEdit = true;
    SolverOptions solver;
    // Called after every successful transaction (after its solve), inside the same undo step: derived
    // data that follows positions, e.g. fasteners::refreshStaleSeries (later: pipe routes). The hook
    // handles its own failures and leaves the document consistent; true — the composition or mates
    // changed, and the mates are solved again (solveAfterEdit). Not called by undo and redo.
    std::function<bool(AssemblyDocument&)> afterEdit;
};

class AssemblyHistory {
public:
    explicit AssemblyHistory(AssemblyDocument document, HistoryOptions options = {});

    const AssemblyDocument& document() const noexcept { return doc_; }

    // Произвольное изменение одной транзакцией. Ошибка edit — документ не меняется, шаг не
    // записывается. solve — решать ли сопряжения после edit.
    Status apply(std::string label, const std::function<Status(AssemblyDocument&)>& edit, bool solve = false);

    kernel::Result<OccurrenceId> insertComponent(DefinitionId definition, const Transform& placement,
                                                 std::string name = {}, std::optional<DefinitionId> parent = {});
    Status removeComponent(OccurrenceId id);
    kernel::Result<ReplaceReport> replaceComponent(OccurrenceId id, DefinitionId definition);
    Status moveComponent(OccurrenceId id, const Transform& placement);
    Status setFixed(OccurrenceId id, bool fixed);
    Status setComponentSuppressed(OccurrenceId id, bool suppressed);

    // Гибкая подсборка (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 16): режим вхождения, положение и
    // фиксация детали по пути — шаги отмены; режим решается в той же транзакции.
    Status setFlexible(OccurrenceId id, bool flexible);
    Status moveFlexibleComponent(const OccurrencePath& path, const Transform& placement);
    Status setFlexibleComponentFixed(const OccurrencePath& path, bool fixed);

    kernel::Result<MateId> addMate(MateSpec spec, std::optional<DefinitionId> container = {});
    Status editMate(MateId id, MateSpec spec);
    Status removeMate(MateId id);
    Status setMateSuppressed(MateId id, bool suppressed);

    kernel::Result<PatternId> addLinearPattern(const LinearPatternSpec& spec);
    kernel::Result<PatternId> addCircularPattern(const CircularPatternSpec& spec);
    kernel::Result<PatternId> addFeaturePattern(const FeaturePatternSpec& spec);
    kernel::Result<PatternId> addCurvePattern(const CurvePatternSpec& spec);
    kernel::Result<PatternId> addChainPattern(const ChainPatternSpec& spec);
    kernel::Result<PatternId> addPointsPattern(const PointsPatternSpec& spec);
    kernel::Result<PatternId> addTablePattern(const TablePatternSpec& spec);
    Status editPattern(PatternId id, PatternSpec spec);
    Status setPatternSkip(PatternId id, const std::vector<std::string>& skipKeys);
    kernel::Result<std::vector<OccurrenceId>> explodePattern(PatternId id);
    kernel::Result<MirrorReport> mirrorComponent(const MirrorComponentSpec& spec);
    Status removePattern(PatternId id);

    // Реструктуризация, копирование и перемещение компонентов (раздел 19): каждая операция — один
    // шаг отмены; решение сопряжений входит в шаг (кроме свободного перемещения и выравнивания).
    kernel::Result<FormSubassemblyReport> formSubassembly(const FormSubassemblySpec& spec);
    kernel::Result<DissolveReport> dissolveSubassembly(const OccurrencePath& path);
    kernel::Result<MoveToParentReport> moveOccurrenceTo(const OccurrencePath& source, const OccurrencePath& newParent);
    kernel::Result<CopyComponentsReport> copyComponents(const CopyComponentsSpec& spec);
    // solve = true: после движения решаются сопряжения (компоненты с сопряжениями возвращаются в решение).
    Status transformComponents(const std::vector<OccurrencePath>& components, const Transform& worldDelta, bool solve = false);
    kernel::Result<Transform> alignComponent(OccurrenceId moving, const std::vector<MateSpec>& specs);

    kernel::Result<DocumentSolveReport> solve();

    // Исполнения сборки (раздел 8.2): таблица и активное исполнение — шаги отмены; положения
    // после решения входят в шаг, поэтому undo() возвращает и состав, и положения.
    Status setConfigurationTable(AssemblyConfigurationTable table, const LoadOptions& options = {});
    kernel::Result<ConfigurationActivation> activateConfiguration(const std::string& designation,
                                                                  const LoadOptions& options = {});
    kernel::Result<ReplaceReport> setComponentConfiguration(OccurrenceId id, const std::string& configuration,
                                                            const LoadOptions& options);

    // Правка подсборки на месте (раздел 17): запись документа правки в определение — один шаг
    // («Edit subassembly»); перечитывание внешней подсборки — шаг «Reload subassembly». Решение
    // после правки входит в шаг.
    kernel::Result<SubassemblyCommitReport> commitSubassembly(DefinitionId id, const AssemblyDocument& edited,
                                                              const LoadOptions& options = {},
                                                              const SaveOptions& saveOptions = {});
    kernel::Result<SubassemblyCommitReport> reloadSubassembly(DefinitionId id, const LoadOptions& options);
    // Перечитывание файла детали (шаг «Reload part», AssemblyDocument::reloadPart): геометрия, сопряжения и
    // хэш файла; отпечаток не изменился — обновляется только хэш.
    kernel::Result<ReplaceReport> reloadPart(DefinitionId id, const LoadOptions& options);

    // Деталь в контексте сборки (docs/assembly/IN_CONTEXT.md): новая деталь на грани, запись правленной детали и
    // перестроение по требованию — шаги отмены («New part in context», «Edit part in context», «Rebuild in context»);
    // решение после шага входит в него.
    kernel::Result<NewPartInContextResult> createPartInContext(const NewPartInContext& spec);
    kernel::Result<ReplaceReport> commitPartInContext(DefinitionId id, modeling::PartDocument& part);
    kernel::Result<ContextRebuildReport> rebuildInContext(const std::vector<DefinitionId>& only = {});

    // Файл внешней подсборки записан снаружи (не шаг истории): несохранённая правка с тем же
    // текстом снимается и в состояниях отмены и повтора, прежний текст файла обновляется.
    void sourceSaved(const std::string& source, std::string_view text);

    bool canUndo() const noexcept { return !undo_.empty(); }
    bool canRedo() const noexcept { return !redo_.empty(); }
    // Название шага, который отменит undo() / повторит redo(); пусто, если шага нет.
    std::string undoLabel() const { return undo_.empty() ? std::string() : undo_.back().label; }
    std::string redoLabel() const { return redo_.empty() ? std::string() : redo_.back().label; }
    std::size_t undoDepth() const noexcept { return undo_.size(); }
    // Ошибка InvalidInput — нечего отменять / повторять.
    Status undo();
    Status redo();
    void clear();

private:
    struct Step {
        std::string label;
        AssemblyDocument state;
    };
    void record(std::string label, AssemblyDocument before);
    Status solveNow();

    AssemblyDocument doc_;
    HistoryOptions options_;
    std::vector<Step> undo_;
    std::vector<Step> redo_;
};

}  // namespace bendcore::assembly_v2
