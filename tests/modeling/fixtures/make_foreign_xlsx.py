"""Writes foreign_table.xlsx with XlsxWriter, which stores a workbook like Excel does: shared
strings, deflated parts, numeric cells, trailing empty cells omitted, a second sheet.
Not run by the tests; the result is committed."""
import sys
import xlsxwriter

wb = xlsxwriter.Workbook(sys.argv[1] if len(sys.argv) > 1 else "foreign_table.xlsx")
ws = wb.add_worksheet("Исполнения")
rows = [
    ["designation", "name", "L", "W", "suppress:Hole", "material"],
    ["АБВГ.715311.001", "Брусок <базовый> & «короткий»", 40, 30, 0, "steel_s235"],
    ["-01", "Брусок длинный", 85.5, "W * 2 + 1", 1],
    ["-02", None, "if(L > 50, 10, 20)"],
    ["-03", "Второй лист не читается", 7, 0.001, "да", "aluminium_6061"],
]
for r, row in enumerate(rows):
    for c, v in enumerate(row):
        if v is not None:
            ws.write(r, c, v)
wb.add_worksheet("Прочее").write_row(0, 0, ["не", "таблица"])
wb.close()
