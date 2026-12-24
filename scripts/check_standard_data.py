#!/usr/bin/env python3
"""Check data/standards and data/materials (docs/assembly/STANDARD_DATA.md). Standard library only.

1. Every JSON file against its schema (the subset of draft 2020-12 the schemas use) and the
   uniqueness of designations and material ids.
2. Row counts and values against a fresh parse of the C++ sources (human-entered fields ignored).
3. Every value against docs/qa/STANDARD_TABLES_CHECKLIST.md, which the compiled C++ library
   prints: an oracle that does not depend on this parser. Derived values (springs, involute
   splines, screws) are recomputed from the JSON by the formulas of the code.
Exit code 0 - all checks pass, 1 - otherwise.
"""
import collections
import json
import math
import re
import sys

sys.dont_write_bytecode = True
import export_standard_tables as export  # noqa: E402

ROOT = export.ROOT
errors = []


# --------------------------------------------------------------------------- schema

KNOWN = {"$schema", "$id", "$defs", "$ref", "title", "description", "x-uniqueKeys", "type", "properties", "required",
         "additionalProperties", "items", "enum", "const", "minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum",
         "minLength", "minItems", "minProperties", "uniqueItems", "pattern", "if", "then"}
TYPES = {"object": lambda v: isinstance(v, dict), "array": lambda v: isinstance(v, list),
         "string": lambda v: isinstance(v, str), "boolean": lambda v: isinstance(v, bool), "null": lambda v: v is None,
         "integer": lambda v: isinstance(v, int) and not isinstance(v, bool),
         "number": lambda v: isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v)}


def validate(value, schema, root, path):
    """List of violations. A keyword outside KNOWN is an error, never silently skipped."""
    unknown = set(schema) - KNOWN
    if unknown:
        return ["%s: schema keyword not supported: %s" % (path, ", ".join(sorted(unknown)))]
    out = []
    if "$ref" in schema:
        node = root
        for part in schema["$ref"].lstrip("#/").split("/"):
            node = node[part]
        out += validate(value, node, root, path)
    if "type" in schema:
        kinds = schema["type"] if isinstance(schema["type"], list) else [schema["type"]]
        if not any(TYPES[k](value) for k in kinds):
            return out + ["%s: expected %s" % (path, "/".join(kinds))]
    if "const" in schema and (value != schema["const"] or type(value) is not type(schema["const"])):
        out.append("%s: must be %r" % (path, schema["const"]))
    if "enum" in schema and value not in schema["enum"]:
        out.append("%s: %r is not one of %r" % (path, value, schema["enum"]))
    if TYPES["number"](value):
        for key, bad in (("minimum", lambda b: value < b), ("maximum", lambda b: value > b),
                         ("exclusiveMinimum", lambda b: value <= b), ("exclusiveMaximum", lambda b: value >= b)):
            if key in schema and bad(schema[key]):
                out.append("%s: %r violates %s %r" % (path, value, key, schema[key]))
    if isinstance(value, str):
        if len(value) < schema.get("minLength", 0):
            out.append("%s: string too short" % path)
        if "pattern" in schema and not re.search(schema["pattern"], value):
            out.append("%s: %r does not match %s" % (path, value, schema["pattern"]))
    if isinstance(value, list):
        if len(value) < schema.get("minItems", 0):
            out.append("%s: too few items" % path)
        if schema.get("uniqueItems") and len({json.dumps(v, sort_keys=True) for v in value}) != len(value):
            out.append("%s: items are not unique" % path)
        for i, item in enumerate(value):
            if "items" in schema:
                out += validate(item, schema["items"], root, "%s[%d]" % (path, i))
        if "x-uniqueKeys" in schema:
            seen = collections.Counter()
            for item in value:
                if isinstance(item, dict):
                    for key in schema["x-uniqueKeys"]:
                        v = item.get(key, [])
                        seen.update(v if isinstance(v, list) else [v])
            out += ["%s: duplicate %s" % (path, k) for k, n in seen.items() if n > 1]
    if isinstance(value, dict):
        if len(value) < schema.get("minProperties", 0):
            out.append("%s: too few properties" % path)
        out += ["%s: missing '%s'" % (path, k) for k in schema.get("required", []) if k not in value]
        properties = schema.get("properties", {})
        for key, item in value.items():
            if key in properties:
                out += validate(item, properties[key], root, path + "." + key)
            elif schema.get("additionalProperties") is False:
                out.append("%s: unknown property '%s'" % (path, key))
            elif isinstance(schema.get("additionalProperties"), dict):
                out += validate(item, schema["additionalProperties"], root, path + "." + key)
    if "if" in schema and not validate(value, schema["if"], root, path):
        out += validate(value, schema.get("then", {}), root, path)
    return out


def load(folder, schema_name):
    schema = json.loads((ROOT / folder / "schema" / schema_name).read_text(encoding="utf-8"))
    documents = {}
    for f in sorted((ROOT / folder).glob("*.json")):
        name = "%s/%s" % (folder, f.name)
        try:
            documents[name] = json.loads(f.read_text(encoding="utf-8"))
        except ValueError as e:
            errors.append("%s: %s" % (name, e))
            continue
        errors.extend(validate(documents[name], schema, schema, name))
    return documents


# --------------------------------------------------------------------------- re-parse

def stripped(item, human):
    return {k: v for k, v in item.items() if k not in human}


def compare_sources(standards, materials):
    for label, actual, expected, list_name, ident, human, header_human in (
            ("standards", standards, export.standard_documents(), "rows", "designation", export.HUMAN_ROW,
             ("rows", "verification", "tableVersion")),
            ("materials", materials, export.material_documents(), "materials", "id", export.HUMAN_MATERIAL, ("materials",))):
        for name in sorted(set(actual) ^ set(expected)):
            errors.append("%s: %s" % (name, "file is missing" if name in expected else "no such table in the C++ sources"))
        for name in sorted(set(actual) & set(expected)):
            a, e = actual[name], expected[name]
            if stripped(a, header_human) != stripped(e, header_human):
                errors.append("%s: table header differs from the C++ sources" % name)
            have, want = a.get(list_name, []), e[list_name]
            if [r.get(ident) for r in have] != [r[ident] for r in want]:
                errors.append("%s: %d entries, C++ has %d, or the order differs" % (name, len(have), len(want)))
                continue
            for x, y in zip(have, want):
                # Designation fields of a material may be completed by a person; the exported ones must stay.
                extra = [k for k in ("designation", "standard") if list_name == "materials" and k in y and x.get(k) != y[k]]
                if stripped(x, human) != stripped(y, human) or extra:
                    errors.append("%s: %s differs from the C++ sources" % (name, y[ident]))


# --------------------------------------------------------------------------- checklist oracle

def number(v):
    return ("%.10g" % v).replace(".", ",")


def joined(values):
    return "; ".join(values)


def derived(table_id, v):
    """Dimensions that standardDimensions() returns, rebuilt from the stored table values."""
    if table_id.startswith("spring-") and not table_id.startswith("spring-washer"):
        d, D1, n = v["d"], v["D1"], v["n"]
        D = D1 - d
        C = D / d
        k = (4 * C - 1) / (4 * C - 4) + 0.615 / C
        c1 = 78500.0 * math.pow(d, 4) / (8 * D * D * D)
        F3 = math.pi * d * d * d * 560.0 / (8 * D * k)
        out = [("d", d), ("D1", D1), ("D", D), ("n", n), ("c1", c1), ("F3", F3), ("s31", F3 / c1)]
        if table_id == "spring-compression":
            t = d + F3 / c1
            return out + [("n1", n + 2), ("t", t), ("l0", n * t + 1.5 * d), ("l3", (n + 1.5) * d)]
        R = (D1 - d) / 2
        return out + [("n1", n), ("t", d * 1.002), ("l0", n * d * 1.002 + 2 * d + 4 * R - d)]
    if table_id.startswith("spline-involute"):
        D, m, z = v["D"], v["m"], v["z"]
        s = math.pi * m / 2 + 2 * ((D - m * z - 1.1 * m) / 2) * math.tan(math.pi / 6)
        return [("D", D), ("m", m), ("z", z), ("dp", m * z), ("db", m * z * math.cos(math.pi / 6)), ("s", s),
                ("da", D - 0.2 * m), ("df", D - 2.2 * m), ("Da", D - 2 * m)]
    out = list(v.items())
    if table_id == "set-screw-cone":
        out.append(("dt", 0.1 * v["d"]))
    if table_id == "castle-nut":
        out.insert(2, ("D1", v["d"] - 1.082532 * v["P"]))
    if table_id == "woodruff-key":
        out.append(("l", 2 * math.sqrt(v["h"] * (v["D"] - v["h"]))))
    return out


def expected_items(standards):
    """Multiset of (section title, row, field, value) the checklist must contain."""
    tables = {d["tableId"]: d for d in standards.values()}
    items = collections.Counter()

    def add(section, row, field, value):
        items[(section, row, field, value if isinstance(value, str) else number(value))] += 1

    pitch = "Шаг резьбы и классы прочности"
    for r in tables["thread-pitch-metric"]["rows"]:
        label = "М" + r["designation"]
        add(pitch, label, "крупный шаг P", r["values"]["P"])
        if "finePitches" in r:
            add(pitch, label, "мелкие шаги", joined(number(x) for x in r["finePitches"]))
    for _, table_id, _, _, fields in export.FASTENERS:
        t = tables[table_id]
        section = t["standards"][0]["designation"]
        for r in t["rows"]:
            row = "d = " + r["designation"]
            for field in fields[1:]:
                if field in r["values"]:
                    add(section, row, "e min" if field == "eMin" else field, r["values"][field])
            if r.get("strengthClasses"):
                add(section, row, "классы прочности", joined(r["strengthClasses"]))
    keys = tables["key-parallel-gost23360"]
    names = (("dOver", "вал d свыше"), ("dUpTo", "вал d до"), ("t1", "t1"), ("t2", "t2"), ("sMin", "s min"),
             ("sMax", "s max"), ("lMin", "l min"), ("lMax", "l max"))
    for r in keys["rows"]:
        row = "b×h = %s×%s" % (number(r["values"]["b"]), number(r["values"]["h"]))
        for key, field in names:
            add("Шпонки призматические", row, field, r["values"][key])
    add("Шпонки призматические", "ряд длин", "l", joined(number(x) for x in keys["lengths"]))

    for name, fid, std, _ in export.family_registry():
        section = "Стандартные изделия: %s (%s)" % (fid, std)
        for r in tables[fid]["rows"]:
            key = r["designation"]
            add(section, key, "обозначение типоразмера", key)
            for field, value in derived(fid, r["values"]):
                add(section, key, field, value)
            if "lengths" in r:
                add(section, key, "ряд длин", joined(number(x) for x in r["lengths"]))

    for table_id, t in tables.items():
        std = t["standards"][0]["designation"]
        for r in t["rows"]:
            v = r["values"]
            if t["kind"] == "pipe":
                add("Трубы " + std, r["designation"], "D; s; Ду", "%s; %s; %d" % (number(v["D"]), number(v["s"]), v["dn"]))
    for table_id, section, fields in (("elbow-gost17375", "Отводы: радиус гиба по наружному диаметру", ("R",)),
                                      ("tee-gost17376", "Тройники: размеры C и M", ("C", "M")),
                                      ("reducer-gost17378", "Переходы: длина H по большему диаметру", ("H",)),
                                      ("cap-gost17379", "Заглушки: высота H", ("H",))):
        for r in tables[table_id]["rows"]:
            add(section, "D " + number(r["values"]["D"]), "; ".join(fields), joined(number(r["values"][f]) for f in fields))
    for r in tables["flange-gost33259"]["rows"]:
        v = r["values"]
        add("Фланцы приварные плоские, тип 01", "Ду%d PN%d" % (v["dn"], v["pn"]), "D; D1; b; d; n",
            joined(number(v[f]) for f in ("D", "D1", "b", "d", "n")))
    return items


def compare_checklist(standards):
    text = (ROOT / "docs/qa/STANDARD_TABLES_CHECKLIST.md").read_text(encoding="utf-8")
    actual, section = collections.Counter(), None
    masses = outside = total = 0
    for line in text.split("\n"):
        if line.startswith("## "):
            section = line[3:]
            continue
        cells = [c.strip() for c in line.split("|")]
        if len(cells) < 8 or not cells[1].isdigit():
            continue
        total += 1
        if section.startswith(("Провода жгута", "Жгут:")):
            outside += 1  # harness tables are not part of this export
        elif cells[3].startswith("масса 1 шт."):
            masses += 1  # computed from the OCCT model, not a table value
        else:
            actual[(section, cells[2], cells[3], cells[4])] += 1
    stated = int(re.search(r"Всего значений: (\d+)", text).group(1))
    if stated != total:
        errors.append("checklist: states %d values, %d rows read" % (stated, total))
    expected = expected_items(standards)
    for label, difference in (("in the C++ checklist, not in JSON", actual - expected),
                              ("in JSON, not in the C++ checklist", expected - actual)):
        for item, count in sorted(difference.items())[:20]:
            errors.append("checklist: %s: %s (x%d)" % (label, " | ".join(item), count))
        if len(difference) > 20:
            errors.append("checklist: %s: %d more" % (label, len(difference) - 20))
    matched = sum((actual & expected).values())
    return "checklist: %d of %d values match; skipped %d model masses, %d harness values" % (
        matched, sum(actual.values()), masses, outside)


def main():
    standards = load("data/standards", "standard_table.schema.json")
    materials = load("data/materials", "material_set.schema.json")
    ids = collections.Counter(m.get("id") for d in materials.values() for m in d.get("materials", []))
    errors.extend("data/materials: duplicate id %s" % i for i, n in ids.items() if n > 1)
    for name, doc in list(standards.items()) + list(materials.items()):
        stem = name.rsplit("/", 1)[1][:-5]
        if doc.get("tableId", doc.get("category")) != stem:
            errors.append("%s: file name does not match tableId/category" % name)
    oracle = "checklist: not compared (schema errors)"
    if not errors:
        compare_sources(standards, materials)
        oracle = compare_checklist(standards)
    families = sum(d.get("kind") == "standardPart" for d in standards.values())
    rows = sum(len(d.get("rows", [])) for d in standards.values())
    verified = sum(r.get("verification", {}).get("verified") is True for d in standards.values() for r in d.get("rows", []))
    count = sum(len(d.get("materials", [])) for d in materials.values())
    print("standards: %d tables (%d standard part families), %d rows, %d verified" % (len(standards), families, rows, verified))
    print("materials: %d files, %d grades, %d verified, %d with designation" % (
        len(materials), count, sum(m.get("verified") is True for d in materials.values() for m in d.get("materials", [])),
        sum("designation" in m for d in materials.values() for m in d.get("materials", []))))
    print(oracle)
    for e in errors:
        print("ERROR " + e)
    print("FAIL: %d problems" % len(errors) if errors else "OK")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
