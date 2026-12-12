#pragma once

// Таблицы чертежа с графами по содержимому: таблица гибов развёртки (ГОСТ 2.109, ГОСТ 2.105,
// п. 4.4 — таблицы в графической части) и таблица отверстий. Таблица ставится у правого края
// рамки, графы подгоняются по ширине надписей. Документация — docs/drawing/SHEET_METAL_VIEWS.md.

#include <bendcore/drawing_v2/model.hpp>
#include <bendcore/drawing_v2/text_font.hpp>
#include <bendcore/drawing_v2/title_block.hpp>

#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations {

struct TableSpec {
    std::string caption;                      // надпись над таблицей («Таблица гибов»); пусто — без неё
    std::vector<std::string> header;          // заголовки граф
    std::vector<std::vector<std::string>> rows;  // строки; ячеек столько же, сколько граф
    std::vector<HAlign> align;                // выравнивание граф; пусто — по центру
    double rowHeight = 7.0;                   // мм листа
    double textHeight = 3.5;                  // высота надписей, ГОСТ 2.304
    // Строки, перед которыми проводится основная линия (разделитель групп); индекс строки данных.
    std::vector<std::size_t> groupStarts;
};

// Высота таблицы с надписью, мм листа.
double tableHeight(const TableSpec& spec);

// Ширина граф по надписям (с полями по 2 мм); font — метрики текста (nullptr — шрифт ГОСТ 2.304).
std::vector<double> tableColumnWidths(const TableSpec& spec, const TextMetrics* font = nullptr);

struct TableLayout {
    Rect box;                        // габарит таблицы без надписи
    double captionY = 0.0;           // основание надписи над таблицей (0 — нет)
    std::vector<double> columnEdges;  // x границ граф (графы + 1)
    std::vector<double> rowEdges;     // y границ строк сверху вниз (строки + шапка + 1)
};

// Рисует таблицу правым верхним углом в точке (frame.x1, top): внешний контур и линия под шапкой —
// сплошная основная, прочие — сплошная тонкая (ГОСТ 2.303, табл. 1, пп. 1, 2). Надпись — слой
// SYMBOLS. Ошибки: InvalidInput — нет граф, строки с другим числом ячеек, знак вне шрифта
// (hasGlyph), таблица не помещается в рамку.
Result<TableLayout> addTable(Drawing& drawing, const Rect& frame, double top, const TableSpec& spec,
                             const TextMetrics* font = nullptr);

}  // namespace bendcore::drawing_v2::annotations
