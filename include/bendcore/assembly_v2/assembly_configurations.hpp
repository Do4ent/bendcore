#pragma once

// Таблица исполнений сборки (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 8.2): аналог таблицы
// параметров детали (docs/modeling/PART_DOCUMENT.md, «Таблица параметров») для состава сборки.
//
// Строка — исполнение: обозначение (полное «РЦ.100.00.000» или суффикс «-01» к обозначению
// первой строки, ГОСТ 2.113) и наименование. Столбец — свойство вхождения или сопряжения:
//   Suppression   — вхождение исключено («1») или включено («0»); также true/false, да/нет;
//   Configuration — исполнение детали или внешней подсборки у вхождения: обозначение
//                   исполнения её документа («-01»); «#» — компонент как сохранён (без «#…»);
//   MateValue     — значение сопряжения Distance (мм), Angle (градусы) или Gear (отношение zb/za).
// Уровень 2 (формат v20):
//   Fixed         — вхождение верхнего уровня закреплено («1») или свободно («0»);
//   Placement     — положение вхождения верхнего уровня: «x y z rx ry rz» (мм и градусы, Эйлер XYZ:
//                   R = Rz·Ry·Rx), числа через пробел;
//   Color         — цвет вхождения: «#RRGGBB» (sRGB; «#» не даёт Excel счесть код числом) или «none» —
//                   цвет определения;
//   PatternCount  — число экземпляров массива (цель — PatternId): «n» у линейного (вместе с
//                   исходным), «n×m» («nxm») у двумерного линейного, «n» у круговых, по кривой, по цепочке.
// Пустая ячейка — базовое значение (состояние документа без активного исполнения).
// Переменных у документа сборки нет: параметры состава — значения сопряжений.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::assembly_v2 {

enum class AssemblyColumnKind {
    Suppression,
    Configuration,
    MateValue,
    Fixed,
    Placement,
    Color,
    PatternCount,
    FeatureSuppression,  // v32: assembly feature, «1» excluded
    FeatureParameter     // v32: a numeric parameter of an assembly feature (column.parameter)
};

const char* toString(AssemblyColumnKind kind) noexcept;
std::optional<AssemblyColumnKind> assemblyColumnKindFromString(std::string_view text) noexcept;

struct AssemblyConfigurationColumn {
    AssemblyColumnKind kind = AssemblyColumnKind::Suppression;
    // Suppression, Configuration, Fixed, Placement, Color — ID вхождения (OccurrenceId);
    // MateValue — ID сопряжения (MateId); PatternCount — ID массива (PatternId).
    // FeatureSuppression, FeatureParameter — номер операции «AsmFeatureNNN».
    std::uint32_t target = 0;
    std::string parameter{};  // FeatureParameter: depth, width, height, diameter, radius, distance, …
    bool operator==(const AssemblyConfigurationColumn&) const = default;
};

struct AssemblyConfiguration {
    std::string designation;
    std::string name;
    std::vector<std::string> cells;  // по одной на столбец
    bool operator==(const AssemblyConfiguration&) const = default;
};

struct AssemblyConfigurationTable {
    std::vector<AssemblyConfigurationColumn> columns;
    std::vector<AssemblyConfiguration> rows;
    std::string active;  // обозначение активного исполнения; пусто — базовые значения

    bool empty() const noexcept { return columns.empty() && rows.empty(); }
    std::optional<std::size_t> rowOf(std::string_view designation) const;
    std::optional<std::size_t> columnOf(const AssemblyConfigurationColumn& column) const;
    bool operator==(const AssemblyConfigurationTable&) const = default;
};

// Полное обозначение исполнения: суффикс «-01» дописывается к обозначению первой строки, а если
// и она суффикс — к rootDesignation (обозначению сборки); иначе — как записано.
std::string fullDesignation(const AssemblyConfigurationTable& table, std::size_t row,
                            const std::string& rootDesignation = {});

}  // namespace bendcore::assembly_v2
