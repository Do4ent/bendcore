"""Opens an xlsx written by the program with openpyxl and checks the cells of sampleTable()
(tests/modeling/test_modeling_document_xlsx.cpp). Exit code 0 also when openpyxl is missing."""
import sys

try:
    import openpyxl
except ImportError:
    sys.exit(0)

ws = openpyxl.load_workbook(sys.argv[1]).active
assert ws.title == "Configurations", ws.title
assert ws["A1"].value == "designation"
assert ws["A2"].value == "АБВГ.715311.001", ws["A2"].value
assert ws["B2"].value == "Брусок <базовый> & «короткий»", ws["B2"].value
assert ws["C2"].value == 40 and isinstance(ws["C2"].value, int), ws["C2"].value
assert ws["C3"].value == 85.5
assert ws["D3"].value == "W * 2 + 1"
assert ws["D4"].value == -7.25
assert ws["B3"].value == 'Брусок "длинный"', ws["B3"].value
assert ws["B5"].value == "Строка\nс переводом", repr(ws["B5"].value)
assert ws["B4"].value is None
assert ws.freeze_panes == "A2"
