#!/usr/bin/env python3
"""Check data/standards and data/materials (docs/assembly/STANDARD_DATA.md). Standard library only.

Every JSON file against its schema (the subset of draft 2020-12 the schemas use; the same rules as
kernel::jsonSchemaViolations in C++), the uniqueness of designations and material ids, the names of
the files and the order of the verification fields. The values themselves are checked by a person
(docs/qa/STANDARD_TABLES_CHECKLIST.md, generated from these files by scripts/gen_standard_checklist.sh).
Exit code 0 - all checks pass, 1 - otherwise.
"""
import collections
import json
import math
import re
import sys

from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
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


def library_schema(name):
    return json.loads((ROOT / "data" / "library" / "schema" / name).read_text(encoding="utf-8"))


def spring_position_issues(row):
    """The same rules as data::springPositionIssues: D1 > d, c1 = G d^4 / (8 D^3), s3 = F3 / c1 (5 %)."""
    v = row.get("values", {})
    if not all(k in v for k in ("F3", "d", "D1", "c1", "s3")):
        return ["values: F3, d, D1, c1 and s3 are required"]
    if not v["D1"] > v["d"]:
        return ["values.D1 must be larger than values.d"]
    out = []
    c1 = 78500.0 * v["d"] ** 4 / (8 * (v["D1"] - v["d"]) ** 3)
    if abs(v["c1"] - c1) > 0.05 * c1:
        out.append("values.c1 = %g differs from G d^4 / (8 D^3) = %.4g by more than 5 %%" % (v["c1"], c1))
    if abs(v["s3"] - v["F3"] / v["c1"]) > 0.05 * (v["F3"] / v["c1"]):
        out.append("values.s3 = %g differs from F3 / c1 = %.4g by more than 5 %%" % (v["s3"], v["F3"] / v["c1"]))
    return out


def check_library_table(table, name, variables, source):
    """A library table against its schema, the part it belongs to and the variables of that part."""
    schema = library_schema("library_table.schema.json")
    errors.extend(validate(table, schema, schema, name))
    if source is not None and table.get("tableId") != source:
        errors.append("%s: tableId %r is not the source %r of the part" % (name, table.get("tableId"), source))
    if variables is not None:
        for row in table.get("rows", []):
            errors.extend("%s: row %s: %r is not a variable of the part" % (name, row.get("designation"), k)
                          for k in row.get("values", {}) if k not in variables)


def part_variables(text, name):
    try:
        part = json.loads(text)
    except ValueError as e:
        errors.append("%s: the part is not JSON: %s" % (name, e))
        return None
    if part.get("format") != "bendcore-part":
        errors.append("%s: the part has the format %r" % (name, part.get("format")))
        return None
    return {v.get("name") for v in part.get("variables", [])}


def check_library_files():
    """Library tables and library files: the fixtures of the tests and data/library (the schemas are
    format "bendcore-library-table" and "bendcore-library", not the standard tables)."""
    files = sorted((ROOT / "tests" / "assembly-fixtures").glob("library_*table.json"))
    files += sorted((ROOT / "data" / "library").glob("*.json"))
    libraries = sorted((ROOT / "tests" / "assembly-fixtures").glob("*.bclib.json"))
    checked = 0
    for f in files:
        name = str(f.relative_to(ROOT))
        doc = json.loads(f.read_text(encoding="utf-8"))
        if doc.get("format") == "bendcore-library-table":
            check_library_table(doc, name, None, None)
            checked += 1
    schema = library_schema("library_file.schema.json")
    for f in libraries:
        name = str(f.relative_to(ROOT))
        doc = json.loads(f.read_text(encoding="utf-8"))
        errors.extend(validate(doc, schema, schema, name))
        for i, item in enumerate(doc.get("items", [])):
            variables = part_variables(item.get("text", ""), "%s.items[%d]" % (name, i))
            if "table" in item:
                check_library_table(item["table"], "%s.items[%d].table" % (name, i), variables, item.get("source"))
        checked += 1
    return checked


def check():
    standards = load("data/standards", "standard_table.schema.json")
    materials = load("data/materials", "material_set.schema.json")
    for name, doc in standards.items():
        if Path(name).stem != doc.get("tableId"):
            errors.append("%s: the file name must be the tableId" % name)
        if doc.get("kind") == "springPosition":
            for row in doc.get("rows", []):
                errors.extend("%s: row %s: %s" % (name, row.get("designation"), m) for m in spring_position_issues(row))
                if not row.get("series"):
                    errors.append("%s: row %s: series (class and grade) is required" % (name, row.get("designation")))
    ids = collections.Counter(m.get("id") for doc in materials.values() for m in doc.get("materials", []))
    errors.extend("data/materials: duplicate id %s" % i for i, n in ids.items() if n > 1)
    for name, doc in materials.items():
        errors.extend("%s: %s is not of category %s" % (name, m.get("id"), doc.get("category"))
                      for m in doc.get("materials", []) if m.get("category") != doc.get("category"))
    rows = [r for d in standards.values() for r in d.get("rows", [])]
    grades = [m for d in materials.values() for m in d.get("materials", [])]
    print("standards: %d tables, %d rows, %d verified" % (
        len(standards), len(rows), sum(r.get("verification", {}).get("verified") is True for r in rows)))
    print("library: %d files checked" % check_library_files())
    print("materials: %d files, %d grades, %d verified, %d with designation" % (
        len(materials), len(grades), sum(m.get("verified") is True for m in grades), sum("designation" in m for m in grades)))


def main():
    check()
    for e in errors:
        print(e)
    print("OK" if not errors else "%d errors" % len(errors))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
