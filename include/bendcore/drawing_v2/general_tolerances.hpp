#pragma once

// Общие допуски в технических требованиях (ГОСТ 30893.1-2002 = ISO 2768-1:1989 — линейные размеры;
// ГОСТ 30893.2-2002 = ISO 2768-2:1989 — форма и расположение): класс точности, предельные отклонения
// линейных размеров по интервалам и строка пункта технических требований (SheetDef::generalTolerances).
// Допуски на фаски, радиусы и угловые размеры (ГОСТ 30893.1, табл. 2–3) не реализованы: таблица не
// заведена, ссылка на ГОСТ в строке охватывает их без численных значений в программе.
// Значения таблиц помечены в docs/STANDARDS_VERIFICATION.md как требующие сверки с изданием.
// Документация — docs/drawing/ANNOTATIONS.md, раздел «Общие допуски».

#include <bendcore/drawing_v2/common.hpp>

#include <string>

namespace bendcore::drawing_v2::annotations {

// Классы точности линейных размеров ГОСТ 30893.1: f — точный, m — средний, c — грубый, v — очень грубый.
enum class LinearToleranceClass { F, M, C, V };
// Классы допусков формы и расположения ГОСТ 30893.2: H, K, L.
enum class GeometricToleranceClass { H, K, L };

struct GeneralTolerances {
    LinearToleranceClass linear = LinearToleranceClass::M;
    // Пусто — только линейные и угловые размеры.
    bool withGeometric = false;
    GeometricToleranceClass geometric = GeometricToleranceClass::K;
    // Неуказанные предельные отклонения (ГОСТ 2.316): для отверстий H14, валов h14, прочих ±IT14/2 — отдельная
    // строка, если поле установлено.
    bool includeIt14Line = false;
};

// Буква класса: «f», «m», «c», «v» / «H», «K», «L».
char classLetter(LinearToleranceClass c) noexcept;
char classLetter(GeometricToleranceClass c) noexcept;

// Предельное отклонение ± по ГОСТ 30893.1, табл. 1, для номинального размера nominal (мм): интервалы
// 0,5…3, св. 3…6, 6…30, 30…120, 120…400, 400…1000, 1000…2000, 2000…4000. Ошибка InvalidInput — размер вне 0,5…4000
// или класс v для интервала до 3 мм (в таблице не задан).
Result<double> linearDeviation(LinearToleranceClass cls, double nominal);

// Строка технических требований: «Общие допуски по ГОСТ 30893.1-m», с геометрией —
// «Общие допуски по ГОСТ 30893.2-mK» (ГОСТ 30893.2 обозначается классом линейных размеров и классом
// формы и расположения).
std::string generalTolerancesLine(const GeneralTolerances& tolerances);

}  // namespace bendcore::drawing_v2::annotations
