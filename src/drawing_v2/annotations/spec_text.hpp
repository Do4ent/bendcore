#pragma once

// Подгонка текста в графу таблицы (спецификация ГОСТ 2.106, групповая спецификация ГОСТ 2.113,
// перечень ISO 7573): общий код модуля аннотаций, не публичный интерфейс.

#include <bendcore/drawing_v2/annotation_style.hpp>
#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/drawing_v2/model.hpp>
#include <bendcore/drawing_v2/specification.hpp>

#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations::detail {

// Текст в ячейке: высота по ряду ГОСТ 2.304 от preferred вниз до 2,5 и сжатие до 0,6 (только
// TrueType). Ошибка InvalidInput с именем графы what — текст не помещается.
Result<Text> fitCellText(const Rect& cell, const std::string& value, double preferred, HAlign h, bool vertical,
                         const TextMetrics* font, const char* what);

// Stock consumption of one row of a structured BOM in the specification of its parent: parts and units without a
// designation (those have no specification of their own), times `multiplier`.
void collectMaterials(const assembly_v2::BomRow& row, int multiplier, std::vector<assembly_v2::StockTotal>& totals);
// Item of the "Materials" section: consumption in metres, unit in the note column.
SpecItem materialItem(const assembly_v2::StockTotal& total);
// Text of the quantity column: the count, or the consumption with a comma.
std::string quantityText(const SpecItem& item);

}  // namespace bendcore::drawing_v2::annotations::detail
