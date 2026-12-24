#!/usr/bin/env python3
"""Export the standard dimension tables and built-in materials from the C++ sources to JSON.

The C++ arrays stay the source of truth until stage F5a part 2 (docs/assembly/STANDARD_DATA.md).
Values are taken from the source literals without rounding. Human-entered fields (verification,
massKg, tableVersion, material version and designation status) of an existing JSON file are kept
as long as the data of the row did not change. Standard library only.
"""
import json
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FAST = "src/assembly_v2/fasteners/"
NOT_CHECKED = {"verified": False, "verifiedBy": None, "verifiedAt": None, "clause": None}


class ExtractError(Exception):
    pass


# --------------------------------------------------------------------------- C++ reading

def source(path):
    """File text without // comments (string literals are preserved)."""
    text = (ROOT / path).read_text(encoding="utf-8")
    return re.sub(r'("(?:\\.|[^"\\\n])*")|//[^\n]*', lambda m: m.group(1) or "", text)


def block(text, marker, opener="{"):
    """Balanced block that starts at the first `opener` after the regex `marker`."""
    m = re.search(marker, text)
    if not m:
        raise ExtractError("marker not found: " + marker)
    start = text.index(opener, m.end() - 1 if text[m.end() - 1] == opener else m.end())
    closer = {"{": "}", "(": ")"}[opener]
    depth, i, quoted = 0, start, False
    while i < len(text):
        c = text[i]
        if quoted:
            if c == "\\":
                i += 1
            elif c == '"':
                quoted = False
        elif c == '"':
            quoted = True
        elif c == opener:
            depth += 1
        elif c == closer:
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
        i += 1
    raise ExtractError("unbalanced block after " + marker)


TOKEN = re.compile(r'\s*("(?:\\.|[^"\\])*"|[{}(),]|[^\s{}(),"]+)')


def parse(text):
    """Brace initializer -> nested lists. Type names before a brace are dropped."""
    tokens = TOKEN.findall(text)

    def value(i):
        t = tokens[i]
        if t == "{":
            out, i = [], i + 1
            while tokens[i] != "}":
                if tokens[i] == ",":
                    i += 1
                    continue
                v, i = value(i)
                out.append(v)
            return out, i + 1
        if i + 1 < len(tokens) and tokens[i + 1] == "{":  # std::pair{...}
            return value(i + 1)
        if t.startswith('"'):
            return t[1:-1], i + 1
        if t in ("std::nullopt", "none"):
            return None, i + 1
        if re.fullmatch(r"-?\d+", t):
            return int(t), i + 1
        if re.fullmatch(r"-?\d*\.\d+|-?\d+\.\d*", t):
            return float(t), i + 1
        return t, i + 1

    return value(0)[0]


def table(path, marker):
    return parse(block(source(path), marker))


def key_number(v):
    return "%.6g" % v


def series_within(series, lo, hi):
    return [v for v in series if lo - 1e-9 <= v <= hi + 1e-9]


# --------------------------------------------------------------------------- JSON documents

def standards_of(text):
    """'ГОСТ 8338-75 / ISO 15' -> designations with the edition year where the code states it."""
    out = []
    for part in text.split(" / "):
        designation = part.split(" (")[0].strip()
        year = re.search(r"-(\d{4}|\d{2})$", designation)
        edition = None
        if year:
            edition = year.group(1) if len(year.group(1)) == 4 else "19" + year.group(1)
        out.append({"designation": designation, "edition": edition})
    return out


def row(designation, values, **extra):
    r = {"designation": designation}
    r.update(extra)
    r["values"] = values
    r["verification"] = dict(NOT_CHECKED)
    return r


def document(table_id, family, kind, standards, src, rows, **extra):
    d = {
        "$schema": "schema/standard_table.schema.json",
        "format": "bendcore-standard-table",
        "formatVersion": 1,
        "tableId": table_id,
        "family": family,
        "kind": kind,
        "standards": standards_of(standards),
        "units": {"length": "mm"},
        "tableVersion": 1,
        "source": src,
        "verification": dict(NOT_CHECKED),
    }
    d.update(extra)
    d["rows"] = rows
    return d


# --------------------------------------------------------------------------- 31 families

def family_registry():
    text = source(FAST + "standard_parts.cpp")
    body = block(text, r"std::vector<StandardFamilyInfo> standardFamilies\(\) \{")
    memory = re.search(r'const std::string memory = "([^"]*)"', body).group(1)
    entries = re.findall(r'\{F::(\w+), "([\w-]+)", "([^"]+)",\s*memory(?:\s*\+\s*"([^"]*)")?, check\}', body)
    header = (ROOT / "include/bendcore/assembly_v2/standard_parts.hpp").read_text(encoding="utf-8")
    enum = block(header, r"enum class StandardFamily \{")
    names = re.findall(r"^\s*(\w+),", re.sub(r"//[^\n]*", "", enum), re.M)
    if [e[0] for e in entries] != names:
        raise ExtractError("family registry does not match the StandardFamily enum")
    return [(name, fid, std, memory + extra) for name, fid, std, extra in entries]


def coarse_pitches():
    return dict((d, p) for d, p in table(FAST + "tables.cpp", r"kCoarsePitch\{")[0])


def ball_catalogue():
    body = block(source(FAST + "bearings.cpp"), r"std::vector<CatalogueRow>> t\{")
    series = {"ExtraLight": (1, "60"), "Light": (2, "62"), "Medium": (3, "63")}
    out = {}
    for name, rows in parse(body):
        number, iso = series[name.split("::")[1]]
        for code, D, B, r in rows:
            d = {0: 10, 1: 12, 2: 15, 3: 17}.get(code, 5 * code)
            out[number * 100 + code] = ({"d": d, "D": D, "B": B, "r": r}, "%s%02d" % (iso, code))
    return out


def rows_balls():
    return [row(str(n), v, aliases=[iso]) for n, (v, iso) in ball_catalogue().items()]


def rows_cylindrical():
    text = source(FAST + "roller_bearings.cpp")
    codes = dict((name, (gost, iso)) for name, gost, iso in
                 re.findall(r'\b(\w+)\{"(\d+)", "([A-Z]+)"\}', block(text, r"const CylCodes& cylindricalCodes\(.*?\) \{")))
    balls = ball_catalogue()
    first, last = map(int, re.search(r"kFirstCode = (\d+), kLastCode = (\d+)", text).groups())
    out = []
    for name in ("n", "nu", "nf", "nj", "nup"):
        gost, iso = codes[name]
        for series in (2, 3):
            for code in range(first, last + 1):
                if series * 100 + code not in balls:
                    continue
                tail = "%d%02d" % (series, code)
                out.append(row(gost + tail, dict(balls[series * 100 + code][0]), aliases=[iso + tail]))
    return out


def rows_tapered():
    body = block(source(FAST + "roller_bearings.cpp"), r"std::vector<std::pair<int, std::vector<TaperedRow>>> t\{")
    out = []
    for series, rows in parse(body):
        gost = {302: 72, 303: 73, 322: 75}[series]
        for code, D, T, B, C, r in rows:
            out.append(row("%d%02d\u0410" % (gost, code), {"d": 5 * code, "D": D, "T": T, "B": B, "C": C, "r": r},
                           aliases=["%d%02d" % (series, code)]))
    return out


def rows_self_aligning():
    balls = ball_catalogue()
    return [row("%d%02d" % (s, c), dict(balls[(200 if s == 12 else 300) + c][0])) for s in (12, 13) for c in range(4, 13)]


def rows_bearing3(function):
    return [row(k, {"d": d, "D": D, "B": B, "r": r})
            for k, d, D, B, r in table(FAST + "standard_parts.cpp", function + r"\(\) \{\s*static const [^{]*t\{")]


def rows_thrust():
    return [row(g, {"d": d, "D": D, "T": T, "r": r}, aliases=[iso])
            for g, iso, d, D, T, r in table(FAST + "standard_parts.cpp", r"thrustRows\(\) \{\s*static const [^{]*t\{")]


def rows_circlip(function):
    fields = ("d1", "s", "d3", "a", "b", "d5", "d2")
    return [row(key_number(v[0]), dict(zip(fields, v)))
            for v in table(FAST + "standard_parts.cpp", function + r"\(\) \{\s*static const [^{]*t\{")]


def rows_oring():
    body = block(source(FAST + "standard_parts.cpp"), r"const std::vector<ORingRow>& oRings\(\) \{")
    out = []
    for values, d2 in re.findall(r"for \(double d1 : \{([^}]*)\}\) out\.push_back\(\{d1, ([\d.]+)\}\);", body):
        for d1 in values.split(","):
            a, b = float(d1), float(d2)
            out.append(row(key_number(a) + "x" + key_number(b), {"d1": a, "d2": b}))
    return out


def rows_lip():
    return [row("x".join(key_number(x) for x in v), dict(zip(("d", "D", "h"), v)))
            for v in table(FAST + "standard_parts.cpp", r"lipSeals\(\) \{\s*static const [^{]*t\{")]


def hardware(function):
    return table(FAST + "hardware.cpp", function + r"\(\) \{\s*static const [^{]*t\{")


def preferred_series():
    return table(FAST + "hardware.cpp", r"static const double series\[\] = \{")


def rows_gost_ring():
    return [row("%03d-%03d-%02d" % (d, D, s), {"d": d, "D": D, "d1": d1, "d2": s / 10.0}) for d, D, s, d1 in hardware("gostRings")]


def rows_split_pin():
    series = preferred_series()
    return [row(key_number(d), {"d": d, "d1": d1, "c": c, "a": a}, lengths=series_within(series, d * 5, d * 20 + 20))
            for d, d1, c, a in hardware("splitPins")]


def rows_rivet(function):
    series = preferred_series()
    return [row(key_number(d), {"d": d, "D": D, "H": H}, lengths=series_within(series, max(4.0, 1.5 * d), 12 * d))
            for d, D, H in hardware(function)]


def rows_lock_washer():
    return [row(str(size), {"d1": d1, "D": D, "B": B, "L": L, "s": s}) for size, d1, D, B, L, s in hardware("lockWashers")]


def rows_set_screw(point):
    series, pitch, out = preferred_series(), coarse_pitches(), []
    for d, n, t, dp, dc, z in hardware("setScrews"):
        values = {"d": d, "P": pitch[d], "n": n, "t": t}
        if point in ("flat", "dog"):
            values["dp"] = dp
        if point == "dog":
            values["z"] = z
        if point == "cup":
            values["dz"] = dc
        out.append(row(str(d), values, lengths=series_within(series, t + z + 0.5 * d, 8.0 * d)))
    return out


def rows_castle_nut():
    pitch, out = coarse_pitches(), []
    for d, s, m, h, n, d1 in hardware("castleNuts"):
        values = {"d": d, "P": pitch[d], "s": s, "m": m, "m1": h, "n": n}
        if d1 > 0:
            values["d1"] = d1
        out.append(row(str(d), values))
    return out


def rows_woodruff():
    return [row("x".join(key_number(x) for x in v), dict(zip(("b", "h", "D"), v))) for v in hardware("segmentKeys")]


def rows_spring():
    body = block(source(FAST + "springs.cpp"), r"for \(auto \[d, D1\] : ", "{")
    coils = parse(block(source(FAST + "springs.cpp"), r"for \(int n : "))
    return [row("%sx%sx%d" % (key_number(d), key_number(D1), n), {"d": d, "D1": D1, "n": n})
            for d, D1 in parse(body) for n in coils]


def spline_lengths(D):
    series = table(FAST + "shaft_connections.cpp", r"static const double series\[\] = \{")
    return [v for v in series if 0.4 * D <= v <= 5 * D]


def rows_spline_straight():
    rows = table(FAST + "shaft_connections.cpp", r"straightRows\(\) \{\s*static const [^{]*t\{")
    return [row("%dx%sx%sx%s" % (z, key_number(d), key_number(D), key_number(b)), {"z": z, "d": d, "D": D, "b": b},
                series=s, lengths=spline_lengths(D)) for s, z, d, D, b in rows]


def rows_spline_involute():
    rows = table(FAST + "shaft_connections.cpp", r"involuteRows\(\) \{\s*static const [^{]*t\{")
    return [row(key_number(D) + "x" + key_number(m), {"D": D, "m": m, "z": z}, lengths=spline_lengths(D)) for D, m, z in rows]


FAMILY_ROWS = {
    "BallRadial": rows_balls,
    "RollerCylindrical": rows_cylindrical,
    "RollerTapered": rows_tapered,
    "BallSelfAligning": rows_self_aligning,
    "RollerDoubleRow": lambda: rows_bearing3("doubleRowRows"),
    "NeedleRoller": lambda: rows_bearing3("needleRows"),
    "ThrustBall": rows_thrust,
    "CirclipShaftDin": lambda: rows_circlip("shaftCirclips"),
    "CirclipShaftGost": lambda: rows_circlip("shaftCirclips"),
    "CirclipBoreDin": lambda: rows_circlip("boreCirclips"),
    "CirclipBoreGost": lambda: rows_circlip("boreCirclips"),
    "ORing": rows_oring,
    "LipSeal": rows_lip,
    "ORingGost": rows_gost_ring,
    "SplitPinGost": rows_split_pin,
    "SplitPinIso": rows_split_pin,
    "RivetRoundHead": lambda: rows_rivet("roundRivets"),
    "RivetCountersunk": lambda: rows_rivet("countersunkRivets"),
    "LockWasherTab": rows_lock_washer,
    "SetScrewCone": lambda: rows_set_screw("cone"),
    "SetScrewFlat": lambda: rows_set_screw("flat"),
    "SetScrewDog": lambda: rows_set_screw("dog"),
    "SetScrewCup": lambda: rows_set_screw("cup"),
    "CastleNut": rows_castle_nut,
    "CompressionSpring": rows_spring,
    "ExtensionSpring": rows_spring,
    "SplineShaftStraight": rows_spline_straight,
    "SplineHubStraight": rows_spline_straight,
    "SplineShaftInvolute": rows_spline_involute,
    "SplineHubInvolute": rows_spline_involute,
    "WoodruffKey": rows_woodruff,
}


# --------------------------------------------------------------------------- fasteners and keys

FASTENERS = [  # enum value, table id, family, row array, row fields
    ("Gost7798", "hex-bolt-gost7798", "hex-bolt", "kGost7798", ("d", "P", "s", "k", "eMin")),
    ("Iso4014", "hex-bolt-iso4014", "hex-bolt", "kIso4014", ("d", "P", "s", "k", "eMin")),
    ("Iso4017", "hex-bolt-iso4017", "hex-bolt", "kIso4014", ("d", "P", "s", "k", "eMin")),
    ("Gost11738", "socket-screw-gost11738", "socket-head-screw", "kIso4762", ("d", "P", "dk", "k", "s", "t")),
    ("Iso4762", "socket-screw-iso4762", "socket-head-screw", "kIso4762", ("d", "P", "dk", "k", "s", "t")),
    ("Gost5915", "hex-nut-gost5915", "hex-nut", "kGost5915", ("d", "P", "s", "m", "eMin")),
    ("Iso4032", "hex-nut-iso4032", "hex-nut", "kIso4032", ("d", "P", "s", "m", "eMin")),
    ("Gost11371", "plain-washer-gost11371", "plain-washer", "kGost11371", ("d", "d1", "d2", "h")),
    ("Iso7089", "plain-washer-iso7089", "plain-washer", "kIso7089", ("d", "d1", "d2", "h")),
    ("Gost6402", "spring-washer-gost6402", "spring-washer", "kGost6402", ("d", "d1", "s", "b")),
    ("Gost3128", "parallel-pin-gost3128", "parallel-pin", "kIso2338", ("d", "c")),
    ("Iso2338", "parallel-pin-iso2338", "parallel-pin", "kIso2338", ("d", "c")),
]


def cases(body):
    """switch body -> {enum name: statements}; consecutive case labels share the statements."""
    out, pending = {}, []
    parts = re.split(r"(?:case FastenerStandard::(\w+)|(default)):", body)
    for name, default, text in zip(parts[1::3], parts[2::3], parts[3::3]):
        pending.append(name or default)
        if text.strip().strip("{}").strip():
            for p in pending:
                out[p] = text
            pending = []
    return out


def fastener_documents():
    text = source(FAST + "tables.cpp")
    names = dict(re.findall(r'case FastenerStandard::(\w+): return "([^"]+)";',
                            block(text, r"const char\* toString\(FastenerStandard standard\) noexcept \{")))
    infos = cases(block(text, r"TableInfo tableInfo\(FastenerStandard standard\) \{[\s\S]*?switch \(standard\) \{"))
    lengths = cases(block(source(FAST + "smart.cpp"), r"standardLengths\(FastenerStandard standard\) \{"))
    classes = cases(block(text, r"strengthClasses\(FastenerStandard standard, int nominalDiameter\) \{[\s\S]*?switch \(standard\) \{"))
    docs = []
    for enum, table_id, family, array, fields in FASTENERS:
        expression = re.search(r"info\.source = ([\s\S]*?);\s*info\.sizes", infos[enum]).group(1)
        expression = expression.replace("std::string(toString(standard))", '"%s"' % names[enum])
        src = "".join(re.findall(r'"((?:\\.|[^"\\])*)"', expression))
        found = re.search(r"return (withNine\()?\{([^}]*)\}", classes.get(enum, ""))
        rows = []
        initializer = table(FAST + "tables.cpp", r"\b" + array + r"\{")
        if len(initializer) == 1:  # std::array{{...}}
            initializer = initializer[0]
        for v in initializer:
            item = {k: x for k, x in zip(fields, v) if x is not None}
            extra = {}
            if found:
                wanted = re.findall(r'"([^"]+)"', found.group(2))
                extra["strengthClasses"] = [c for c in wanted if not (found.group(1) and item["d"] > 16 and c == "9.8")]
            rows.append(row(str(item["d"]), item, **extra))
        extra = {}
        series = re.search(r"return \{([^}]*)\};", lengths.get(enum, ""))
        if series and series.group(1).strip():
            extra["lengths"] = [int(x) for x in series.group(1).split(",")]
        docs.append(document(table_id, family, "fastener", names[enum], src, rows, **extra))
    return docs


def pitch_document():
    text = source(FAST + "tables.cpp")
    body = block(text, r"std::vector<double> finePitches\(int nominalDiameter\) \{")
    fine = {int(d): [float(x) for x in v.split(",")] for d, v in re.findall(r"case (\d+): return \{([^}]*)\};", body)}
    rows = [row(str(d), {"d": d, "P": p}, **({"finePitches": fine[d]} if d in fine else {})) for d, p in coarse_pitches().items()]
    return document("thread-pitch-metric", "thread-pitch", "threadPitch", "ISO 261 / ГОСТ 8724-2002",
                    "по памяти, без доступа к тексту стандарта (src/assembly_v2/fasteners/tables.cpp)", rows)


def key_document():
    fields = ("dOver", "dUpTo", "b", "h", "t1", "t2", "sMin", "sMax", "lMin", "lMax")
    rows = []
    for v in table(FAST + "keys.cpp", r"keyTable\(\) \{\s*static const [^{]*t\{"):
        item = dict(zip(fields, v))
        rows.append(row(key_number(item["b"]) + "x" + key_number(item["h"]), item))
    src = re.search(r'return \{"ГОСТ 23360-78", "([^"]+)"', source(FAST + "keys.cpp")).group(1)
    lengths = table(FAST + "keys.cpp", r"keyLengthSeries\(\) \{\s*static const [^{]*l\{")
    return document("key-parallel-gost23360", "parallel-key", "key", "ГОСТ 23360-78", src, rows, lengths=lengths)


# --------------------------------------------------------------------------- pipelines

PIPE_SOURCE = "по памяти, без доступа к тексту стандарта (src/assembly_v2/piping/tables.cpp)"


def piping_documents():
    path = "src/assembly_v2/piping/tables.cpp"
    docs, rows = [], []
    for dn, D, *walls in table(path, r"kWater\[\] = \{"):
        for s in walls:
            key = "%gx%g" % (dn, s)
            if not rows or rows[-1]["designation"] != key:
                rows.append(row(key, {"D": D, "s": s, "dn": dn}))
    docs.append(document("pipe-gost3262", "pipe", "pipe", "ГОСТ 3262-75", PIPE_SOURCE, rows))
    for array, table_id, std in (("kSeamless", "pipe-gost8732", "ГОСТ 8732-78"), ("kWelded", "pipe-gost10704", "ГОСТ 10704-91")):
        rows = [row("%gx%g" % (D, s), {"D": D, "s": s, "dn": dn}) for dn, D, s in table(path, array + r"\[\] = \{")]
        docs.append(document(table_id, "pipe", "pipe", std, PIPE_SOURCE, rows))
    for function, table_id, family, std, fields in (
            ("elbowTable", "elbow-gost17375", "elbow", "ГОСТ 17375-2001", ("D", "R")),
            ("teeTable", "tee-gost17376", "tee", "ГОСТ 17376-2001", ("D", "C", "M")),
            ("reducerTable", "reducer-gost17378", "reducer", "ГОСТ 17378-2001", ("D", "H")),
            ("capTable", "cap-gost17379", "cap", "ГОСТ 17379-2001", ("D", "H"))):
        rows = [row("%g" % v[0], dict(zip(fields, v))) for v in table(path, function + r"\(\) \{\s*return ")]
        docs.append(document(table_id, family, "fitting", std, PIPE_SOURCE, rows))

    body = block(source(path), r"std::vector<FlangeRow> flangeTable\(\) \{")
    base = parse(block(body, r"out = \{"))
    replaced = {int(dn): [int(x) for x in v.split(",")] for dn, v in re.findall(r"if \(r\.dn == (\d+)\) r = \{([^}]*)\};", body)}
    pn10 = int(re.search(r"r\.pn = (\d+);", body).group(1))
    holes = {int(dn): int(n) for dn, n in re.findall(r"if \(r\.dn == (\d+)\) r\.n = (\d+);", body)}
    flanges = list(base)
    for v in base:
        r = [v[0], pn10] + v[2:]
        if r[0] in holes:
            r[6] = holes[r[0]]
        flanges.append(replaced.get(r[0], r))
    fields = ("dn", "pn", "D", "D1", "b", "d", "n")
    rows = [row("DN%d-PN%d" % (v[0], v[1]), dict(zip(fields, v))) for v in flanges]
    docs.append(document("flange-gost33259", "flange", "fitting", "ГОСТ 33259-2015", PIPE_SOURCE, rows,
                         note="Тип 01 (плоский приварной)"))
    return docs


def standard_documents():
    docs = []
    for name, fid, std, src in family_registry():
        docs.append(document(fid, fid, "standardPart", std, src, FAMILY_ROWS[name]()))
    docs += fastener_documents() + [pitch_document(), key_document()] + piping_documents()
    return {"data/standards/%s.json" % d["tableId"]: d for d in docs}


# --------------------------------------------------------------------------- materials

# Designation by standard, only where the display name states it completely. S235 / S355 lack the
# quality group (JR, J0, ...) and generic plastics have no grade, so they stay without one.
DESIGNATIONS = {
    "steel_s235": (None, "EN 10025-2"),
    "steel_s355": (None, "EN 10025-2"),
    "steel_c245": ("\u0421245", "ГОСТ 27772"),
    "steel_45": ("Сталь 45", "ГОСТ 1050"),
    "stainless_12x18n10t": ("12Х18Н10Т", "ГОСТ 5632"),
    "stainless_1_4301": ("1.4301", "EN 10088"),
    "stainless_1_4404": ("1.4404", "EN 10088"),
    "al_6082_t6": ("EN AW-6082 T6", None),
    "al_5083_o": ("EN AW-5083 O/H111", None),
    "al_6061_t6": ("6061-T6", None),
    "al_2024_t3": ("2024-T3", None),
    "al_7075_t6": ("7075-T6", None),
    "al_amg6": ("АМг6", "ГОСТ 4784"),
    "ti_6al4v": ("Ti-6Al-4V", None),
}


def split_arguments(text):
    """Top-level comma split of the text between the parentheses of a call."""
    out, depth, current = [], 0, ""
    for token in re.findall(r'"(?:\\.|[^"\\])*"|[{}(),]|[^{}(),"]+', text):
        if token in "{(":
            depth += 1
        elif token in "})":
            depth -= 1
        if token == "," and depth == 0:
            out.append(current.strip())
            current = ""
        else:
            current += token
    out.append(current.strip())
    return out


def materials():
    text = source("src/kernel/analysis/material.cpp")
    sources = {}
    for name, value in re.findall(r"constexpr const char\* (kSrc\w+) =\s*([^;]*(?:;[^\n\"]*\"[^;]*)*?);\n", text):
        literals = re.findall(r'"((?:\\.|[^"\\])*)"', value)
        sources[name] = "".join(literals) if literals else sources[value.strip()]
    body = block(text, r"std::vector<Material> makeBuiltIns\(\) \{")
    categories = dict(re.findall(r"constexpr auto (\w+) = MaterialCategory::(\w+);", body))
    category_ids = dict(re.findall(r'case MaterialCategory::(\w+): return "(\w+)";', text))
    colors = {n: parse(v) for n, v in re.findall(r"const Rgb (\w+)(\{[^}]*\});", body)}
    out = []
    for m in re.finditer(r"\bmake\(", body):
        args = split_arguments(block(body[m.start():], r"make\(", "(")[1:-1])
        ident, name, category, density, e, nu, strength, conductivity, color, src = args
        color = parse(color) if color.startswith("{") else colors[color]
        item = {"id": ident[1:-1], "name": name[1:-1], "category": category_ids[categories[category]],
                "density_kg_m3": parse(density)}
        for key, value in (("young_modulus_mpa", e), ("poisson_ratio", nu), ("yield_strength_mpa", strength),
                           ("thermal_conductivity_w_mk", conductivity)):
            if value != "none":
                item[key] = parse(value)
        item["color"] = "#%02X%02X%02X" % tuple(color)
        designation, standard = DESIGNATIONS.get(item["id"], (None, None))
        if designation:
            item["designation"] = designation
        if standard:
            item["standard"] = standard
        item["source"] = sources[src]
        item["version"] = 1
        item.update(NOT_CHECKED)
        out.append(item)
    return out


def material_documents():
    groups = {}
    for m in materials():
        groups.setdefault(m["category"], []).append(m)
    return {"data/materials/%s.json" % c: {"$schema": "schema/material_set.schema.json", "format": "bendcore-material-set",
                                           "formatVersion": 1, "category": c, "materials": items}
            for c, items in groups.items()}


# --------------------------------------------------------------------------- writing

def dumps(doc):
    """Indented JSON with every table row and material on its own line(s)."""
    lines = []
    for key, value in doc.items():
        head = "  %s: " % json.dumps(key)
        if key == "rows":
            body = ",\n".join("    " + json.dumps(r, ensure_ascii=False) for r in value)
            lines.append(head + "[\n" + body + "\n  ]")
        elif key == "materials":
            body = ",\n".join("\n".join("    " + l for l in json.dumps(m, ensure_ascii=False, indent=2).split("\n")) for m in value)
            lines.append(head + "[\n" + body + "\n  ]")
        else:
            lines.append(head + json.dumps(value, ensure_ascii=False))
    return "{\n" + ",\n".join(lines) + "\n}\n"


HUMAN_ROW = ("verification", "massKg")
HUMAN_MATERIAL = ("verified", "verifiedBy", "verifiedAt", "clause", "version", "edition", "designation", "standard")


def keep_human(new, old):
    """Carries over human-entered fields where the exported data is unchanged."""
    def data(item, human):
        return {k: v for k, v in item.items() if k not in human}

    for list_name, ident, human in (("rows", "designation", HUMAN_ROW), ("materials", "id", HUMAN_MATERIAL)):
        if list_name not in new:
            continue
        previous = {r[ident]: r for r in old.get(list_name, [])}
        unchanged = len(previous) == len(new[list_name])
        for item in new[list_name]:
            before = previous.get(item[ident])
            if before and data(before, human) == data(item, human):
                item.update({k: before[k] for k in human if k in before})
            else:
                unchanged = False
        if list_name == "rows":
            new["tableVersion"] = old.get("tableVersion", 1) + (0 if unchanged else 1)
            if unchanged:
                new["verification"] = old.get("verification", new["verification"])


def main():
    documents = {}
    documents.update(standard_documents())
    documents.update(material_documents())
    for path, doc in documents.items():
        target = ROOT / path
        if target.exists():
            keep_human(doc, json.loads(target.read_text(encoding="utf-8")))
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(dumps(doc), encoding="utf-8")
    print("%d files, %d table rows, %d materials" % (
        len(documents), sum(len(d.get("rows", [])) for d in documents.values()),
        sum(len(d.get("materials", [])) for d in documents.values())))


if __name__ == "__main__":
    sys.exit(main())
