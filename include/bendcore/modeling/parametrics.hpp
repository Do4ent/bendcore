#pragma once

// Параметризация уровня 2 (docs/modeling/EXPRESSIONS.md, docs/modeling/PART_DOCUMENT.md):
//  - переменные-измерения: масса, объём, площадь поверхности детали и расстояние между двумя
//    именованными элементами как переменные выражений (защита от циклов с цепочкой в сообщении);
//  - глобальные переменные проекта: файл переменных, общий для нескольких деталей;
//  - правила проверки (assert): нарушенное правило не даёт принять перестроение.
// Типы документа; операции над ним — в PartDocument (part_document.hpp).

#include <bendcore/kernel/result.hpp>
#include <bendcore/modeling/naming.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace bendcore::modeling {

class PartDocument;

// ---------------------------------------------------------------- переменные-измерения

enum class MeasureQuantity {
    Mass,      // кг: плотность документа (материал или заданная) × объём
    Volume,    // мм³
    Area,      // мм²: площадь поверхности (сумма площадей границ тел)
    Distance,  // мм: наименьшее расстояние между двумя элементами (грани, рёбра, вершины)
};

const char* toString(MeasureQuantity quantity) noexcept;
std::optional<MeasureQuantity> measureQuantityFromString(std::string_view text) noexcept;
const char* measureQuantityUnit(MeasureQuantity quantity) noexcept;

// Переменная `name`, значение которой измеряется на результате операции `after` (пусто — на
// итоговой форме после последней операции). Выражения операций, стоящих не после `after`, не
// могут её использовать: такая зависимость — цикл (диагностируется при перестроении).
struct MeasureVariable {
    std::string name;
    MeasureQuantity quantity = MeasureQuantity::Volume;
    std::string after;
    std::optional<TopoReference> a;  // Distance
    std::optional<TopoReference> b;  // Distance
};

struct MeasureVariableInfo {
    MeasureVariable def;
    std::optional<double> value;  // значение при последнем перестроении
    std::string error;            // причина, если значения нет
    std::string unit;
    std::string measuredAfter;    // операция, на результате которой измерено (после отката — предыдущая)
};

// ---------------------------------------------------------------- правила проверки

enum class RuleSeverity {
    Error,    // перестроение не принимается: RebuildReport::rulesOk() == false
    Warning,  // сообщение в отчёте, перестроение принято
};

const char* toString(RuleSeverity severity) noexcept;
std::optional<RuleSeverity> ruleSeverityFromString(std::string_view text) noexcept;

// Условие — выражение: ненулевое значение — правило выполнено (сравнения и and/or/not дают 1/0).
// Сообщение на русском и английском показывается при нарушении; пустое `messageEn` — берётся
// `message`, и наоборот.
struct ParameterRule {
    std::string id;         // «R1», «MinWall»: уникален в документе
    std::string condition;  // «wall >= 2 and mass < 5»
    std::string message;    // русский текст
    std::string messageEn;  // английский текст
    RuleSeverity severity = RuleSeverity::Error;
    bool operator==(const ParameterRule&) const = default;
};

struct RuleViolation {
    std::string id;
    RuleSeverity severity = RuleSeverity::Error;
    std::string message;    // русский текст правила (или английский, если русского нет)
    std::string messageEn;  // английский текст правила (или русский)
    std::string condition;
    std::string detail;     // значения переменных условия или причина, по которой оно не вычислено
    // Английский текст для журнала: «rule 'R1' violated: <message> (<condition>; <detail>)».
    std::string text;
};

struct RuleResult {
    ParameterRule rule;
    bool satisfied = false;
    std::optional<double> value;  // значение условия; нет — условие не вычислено (см. error)
    std::string error;
};

// ---------------------------------------------------------------- переменные проекта

struct ProjectVariable {
    std::string name;
    std::string expression;
    std::string comment;
    bool operator==(const ProjectVariable&) const = default;
};

struct ProjectVariableValue {
    ProjectVariable variable;
    std::optional<double> value;
    std::string error;
};

// Файл переменных проекта (формат "bendcore-variables", версия 1): общий для нескольких деталей
// набор переменных. Выражения ссылаются на другие переменные того же файла и не на переменные
// детали. Деталь подключает файл (PartDocument::attachProjectVariables): копия набора хранится в
// документе детали, поэтому деталь открывается и без файла; при изменении файла
// (ProjectVariablesRegistry::publish / syncProjectVariables) копия обновляется и деталь
// перестраивается.
struct ProjectVariablesFile {
    std::string name;            // идентификатор набора, по нему детали находят файл
    std::uint64_t revision = 1;  // растёт при каждом изменении набора
    std::vector<ProjectVariable> variables;

    static constexpr int kFormatVersion = 1;

    // Добавляет или заменяет переменную. InvalidInput: имя не идентификатор или служебное слово,
    // выражение не разбирается.
    kernel::Result<std::monostate> set(const std::string& variableName, const std::string& expression,
                                       const std::string& comment = {});
    kernel::Result<std::monostate> remove(const std::string& variableName);
    const ProjectVariable* find(std::string_view variableName) const;
    // Значения переменных в порядке файла; ошибки (неизвестное имя, цикл, синтаксис) у конкретных
    // переменных.
    std::vector<ProjectVariableValue> evaluate() const;
    // InvalidInput с цепочкой причин, если какая-то переменная не вычисляется.
    kernel::Result<std::monostate> validate() const;
    // Совпадает ли набор переменных (имя, выражение, комментарий, порядок); revision не сравнивается.
    bool sameContent(const ProjectVariablesFile& other) const;

    std::string toJson() const;
    // ParseError: не JSON, нет полей, неверный тип; Unsupported: версия новее; InvalidInput:
    // повтор имени, неверное имя, выражение не разбирается.
    static kernel::Result<ProjectVariablesFile> fromJson(std::string_view json);
};

// Чтение и запись файла переменных проекта на диске (путь — как есть). IoError, ParseError.
kernel::Result<ProjectVariablesFile> readProjectVariablesFile(const std::string& path);
kernel::Result<std::monostate> writeProjectVariablesFile(const std::string& path, const ProjectVariablesFile& file);

// Подключённый к документу набор: источник (идентификатор набора в реестре или путь файла) и
// копия содержимого на момент подключения / последней синхронизации.
struct ProjectVariablesLink {
    std::string source;
    ProjectVariablesFile file;
};

// Реестр наборов в памяти процесса (приложение, модуль WebAssembly): детали подключаются по
// имени набора, изменение набора доходит до всех подключённых деталей через sync.
class ProjectVariablesRegistry {
public:
    // Проверяет набор (validate) и сохраняет под file.name. Если содержимое отличается от
    // зарегистрированного — revision = предыдущая + 1, иначе набор не меняется. Возвращает
    // действующую версию.
    kernel::Result<std::uint64_t> publish(ProjectVariablesFile file);
    const ProjectVariablesFile* find(const std::string& name) const;
    std::vector<std::string> names() const;
    // Убирает набор; подключённые детали сохраняют свою копию.
    kernel::Result<std::monostate> remove(const std::string& name);
    // Обновляет подключённую к `doc` копию из набора с именем источника. true — копия изменилась
    // (деталь нужно перестроить). Набора нет в реестре — false без ошибки: деталь остаётся с копией.
    kernel::Result<bool> sync(PartDocument& doc) const;

private:
    std::map<std::string, ProjectVariablesFile> sets_;
};

}  // namespace bendcore::modeling
