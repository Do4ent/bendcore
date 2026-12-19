"""Reads an xlsx file with the standard library only (zipfile + ElementTree) and prints
{"sheet": name, "cells": {ref: [type, value]}, "parts": [names]} as JSON. Used by the tests as an
independent reader of the files this program writes."""
import json
import sys
import zipfile
import xml.etree.ElementTree as ET

NS = {"m": "http://schemas.openxmlformats.org/spreadsheetml/2006/main",
      "r": "http://schemas.openxmlformats.org/officeDocument/2006/relationships"}

z = zipfile.ZipFile(sys.argv[1])
assert z.testzip() is None, "corrupt zip"
for name in z.namelist():
    if name.endswith(".xml") or name.endswith(".rels"):
        ET.fromstring(z.read(name))  # well-formed
wb = ET.fromstring(z.read("xl/workbook.xml"))
sheet = wb.find("m:sheets/m:sheet", NS)
rels = ET.fromstring(z.read("xl/_rels/workbook.xml.rels"))
target = None
for rel in rels:
    if rel.get("Id") == sheet.get("{%s}id" % NS["r"]):
        target = "xl/" + rel.get("Target")
shared = []
if "xl/sharedStrings.xml" in z.namelist():
    for si in ET.fromstring(z.read("xl/sharedStrings.xml")).findall("m:si", NS):
        shared.append("".join(t.text or "" for t in si.iter("{%s}t" % NS["m"])))
cells = {}
for c in ET.fromstring(z.read(target)).iter("{%s}c" % NS["m"]):
    t = c.get("t", "n")
    if t == "inlineStr":
        cells[c.get("r")] = ["s", "".join(x.text or "" for x in c.iter("{%s}t" % NS["m"]))]
    elif t == "s":
        cells[c.get("r")] = ["s", shared[int(c.find("m:v", NS).text)]]
    else:
        cells[c.get("r")] = ["n", c.find("m:v", NS).text]
json.dump({"sheet": sheet.get("name"), "cells": cells, "parts": z.namelist()}, sys.stdout, ensure_ascii=False)
