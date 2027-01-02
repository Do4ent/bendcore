#pragma once

// База стандартов мастера отверстий (docs/modeling/HOLES.md, PART_LEVEL2_PLAN.md, этап A4):
// сквозные отверстия под крепёж (ГОСТ 11284 ряды 1-3, ISO 273), опорные поверхности под
// головки (ГОСТ 12876: цековка, зенковка), отверстия под цилиндрические штифты (ГОСТ 3128,
// ISO 2338). Все таблицы набраны вручную и помечены verified = false: построчная сверка с
// текстом стандарта - задача человека (docs/STANDARDS_VERIFICATION.md). Размер вне таблицы -
// ошибка Unsupported со списком размеров таблицы.

#include <bendcore/kernel/result.hpp>

#include <string>
#include <vector>

namespace bendcore::modeling {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

// Описание таблицы: идентификатор (его принимают функции ниже), стандарт, источник значений и
// статус сверки. verified == false у всех таблиц этой версии.
struct StandardTableInfo {
    std::string id;        // "GOST 11284"
    std::string title;     // что содержит таблица
    std::string source;    // откуда взяты значения
    bool verified = false;
};

// Все таблицы базы: отверстий (этот файл) и резьб (thread_standards.hpp).
std::vector<StandardTableInfo> holeStandardTables();

// ---------------------------------------------------------------- сквозные отверстия под крепёж

// Диаметры сквозных отверстий под крепёж: standard = "GOST 11284" (ряды 1, 2, 3) или
// "ISO 273" (fine, medium, coarse = ряды 1, 2, 3). thread - номинальный диаметр резьбы
// крепежа, мм (6 - M6); row - 1, 2 или 3.
Result<double> clearanceDiameter(const std::string& standard, double thread, int row);
// Номиналы резьбы, для которых таблица standard содержит диаметры, по возрастанию.
Result<std::vector<double>> clearanceThreadSizes(const std::string& standard);

// ---------------------------------------------------------------- опорные поверхности (ГОСТ 12876)

// Цековка под цилиндрическую головку винта с шестигранным углублением (ГОСТ 11738, ISO 4762):
// диаметр и глубина от опорной грани.
struct CounterboreSize {
    double thread = 0.0;    // номинал резьбы крепежа, мм
    double diameter = 0.0;  // диаметр цековки, мм
    double depth = 0.0;     // глубина цековки, мм
};
Result<CounterboreSize> counterboreSize(double thread);
std::vector<double> counterboreThreadSizes();

// Зенковка под головку винта с потайной головкой 90° (ГОСТ 17475, ISO 7046): диаметр на опорной
// грани и угол при вершине конуса.
struct CountersinkSize {
    double thread = 0.0;
    double diameter = 0.0;       // мм
    double angle = 1.5707963267948966;  // рад, 90 градусов
};
Result<CountersinkSize> countersinkSize(double thread);
std::vector<double> countersinkThreadSizes();

// ---------------------------------------------------------------- отверстия под штифт

// Номинальные диаметры цилиндрических штифтов стандарта ("GOST 3128" или "ISO 2338"), мм.
Result<std::vector<double>> pinNominalDiameters(const std::string& standard);
// Диаметр отверстия под штифт: равен номинальному диаметру штифта (посадка H7 ISO 2338; поле
// допуска отверстия по ГОСТ 3128 - в pinHoleFit). nominal вне ряда - Unsupported со списком.
Result<double> pinHoleDiameter(const std::string& standard, double nominal);
// Поле допуска отверстия под штифт для обозначения ("H7").
Result<std::string> pinHoleFit(const std::string& standard);

// Конусность конических штифтов ГОСТ 3129 / ISO 2339: 1:50 (изменение диаметра на длину).
constexpr double kTaperPinRatio = 1.0 / 50.0;

}  // namespace bendcore::modeling
