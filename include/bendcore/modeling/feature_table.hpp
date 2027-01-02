#pragma once

// Таблица операции детали (docs/modeling/PATTERNS_LEVEL2.md): строки значений-выражений с
// заголовком. Таблицы хранят точки массива, списки пропускаемых и зеркальных экземпляров и
// значения параметров вариационного массива; ячейка — выражение (переменные документа), пустая
// ячейка означает «не задано». Импорт из CSV — parseCsvTable / tableFromCsv.

#include <bendcore/kernel/result.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace bendcore::modeling {

struct FeatureTable {
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;  // каждая строка — столько же ячеек, сколько столбцов
    bool operator==(const FeatureTable&) const = default;
    bool empty() const noexcept { return rows.empty(); }
};

// Описание таблицы типа операции. columns — фиксированный заголовок; freeColumns — заголовок
// задаёт пользователь (имена параметров исходной операции у вариационного массива), тогда
// columns перечисляет зарезервированные имена столбцов (размещение экземпляров).
struct TableSpec {
    std::string name;
    std::vector<std::string> columns;
    bool freeColumns = false;
    std::size_t maxRows = 5000;
};

// Разбор CSV: разделитель определяется по первой непустой строке (';', табуляция, иначе ','); при
// разделителе, отличном от ',', десятичная запятая допускается («1,5»). Кавычки, BOM и CRLF
// поддерживаются. Первая строка — заголовок, если хоть одна её ячейка не число. Числа проверяются
// и записываются в нормальной форме. Ошибки (ParseError): пустой файл, число с ошибкой (с номером
// строки и столбца), строки разной длины, превышение maxRows.
struct CsvTable {
    std::vector<std::string> header;  // пусто — заголовка в файле нет
    std::vector<std::vector<std::string>> rows;
};
kernel::Result<CsvTable> parseCsvTable(std::string_view text, std::size_t maxRows = 5000);

// CSV в таблицу с заданными столбцами. fixedColumns не пусто: заголовок файла (если есть) должен
// состоять из этих имён (без учёта регистра, порядок любой, лишние столбцы файла — ошибка), без
// заголовка столбцы идут в порядке fixedColumns, недостающие справа остаются пустыми. fixedColumns
// пусто: заголовок файла обязателен (имена свободны).
kernel::Result<FeatureTable> tableFromCsv(std::string_view text, const std::vector<std::string>& fixedColumns,
                                          std::size_t maxRows = 5000);

}  // namespace bendcore::modeling
