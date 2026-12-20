#!/usr/bin/env python3
"""Независимое извлечение эталонных данных из текста STEP (ISO 10303-21).

Модуль не использует OCCT и ничего из bendcore: он разбирает текст файла сам. Из файла берутся
данные, записанные исходной системой, и именно они служат эталоном для проверки читателя:

  * заголовок: FILE_NAME (preprocessor_version, originating_system), FILE_SCHEMA;
  * изделия PRODUCT и их определения PRODUCT_DEFINITION;
  * вхождения NEXT_ASSEMBLY_USAGE_OCCURRENCE (родитель, потомок, id, имя) и положение потомка
    в родителе из CONTEXT_DEPENDENT_SHAPE_REPRESENTATION + ITEM_DEFINED_TRANSFORMATION
    (матрица 3x4 в мм);
  * геометрические проверочные свойства (CAx-IF Recommended Practices for Geometric Validation
    Properties): объём, площадь поверхности, центр масс — по изделию, в мм, мм^2, мм^3;
  * число тел (MANIFOLD_SOLID_BREP, BREP_WITH_VOIDS) и оболочек.

Использование:
    step_extract.py FILE...           печатает JSON с данными каждого файла
    importlib: extract(path) -> dict  (используется fetch.py и тестами)

Положение потомка P в системе родителя определяется так, чтобы не зависеть от порядка
представлений в связи: P * A_потомка = A_родителя, где A — система координат
AXIS2_PLACEMENT_3D, лежащая в представлении потомка (родителя). Какое из двух представлений
принадлежит потомку, определяется по SHAPE_DEFINITION_REPRESENTATION и PRODUCT_DEFINITION
из NEXT_ASSEMBLY_USAGE_OCCURRENCE, а не по порядку аргументов.
"""
import json
import math
import re
import sys


class Ref:
    __slots__ = ("n",)

    def __init__(self, n):
        self.n = n

    def __repr__(self):
        return "#%d" % self.n


class Enum:
    __slots__ = ("v",)

    def __init__(self, v):
        self.v = v

    def __repr__(self):
        return "." + self.v + "."


class Typed:
    """Значение с типом: LENGTH_MEASURE(2.54E1)."""
    __slots__ = ("name", "args")

    def __init__(self, name, args):
        self.name = name
        self.args = args

    def __repr__(self):
        return "%s%r" % (self.name, self.args)


_NUM = re.compile(r"[+-]?(?:\d+\.?\d*|\.\d+)(?:[Ee][+-]?\d+)?")


def _strip_comments(text):
    out = []
    i, n = 0, len(text)
    in_str = False
    while i < n:
        c = text[i]
        if in_str:
            out.append(c)
            if c == "'":
                if i + 1 < n and text[i + 1] == "'":
                    out.append("'")
                    i += 1
                else:
                    in_str = False
        elif c == "'":
            in_str = True
            out.append(c)
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 1
            out.append(" ")
        else:
            out.append(c)
        i += 1
    return "".join(out)


def _split_statements(text):
    """Разбиение на операторы по ';' вне строк."""
    stmts = []
    start = 0
    i, n = 0, len(text)
    in_str = False
    while i < n:
        c = text[i]
        if in_str:
            if c == "'":
                if i + 1 < n and text[i + 1] == "'":
                    i += 1
                else:
                    in_str = False
        elif c == "'":
            in_str = True
        elif c == ";":
            stmts.append(text[start:i].strip())
            start = i + 1
        i += 1
    return stmts


class _Parser:
    def __init__(self, s):
        self.s = s
        self.i = 0
        self.n = len(s)

    def ws(self):
        while self.i < self.n and self.s[self.i] in " \t\r\n":
            self.i += 1

    def value(self):
        self.ws()
        s = self.s
        c = s[self.i]
        if c == "'":
            j = self.i + 1
            buf = []
            while True:
                k = s.index("'", j)
                if k + 1 < self.n and s[k + 1] == "'":
                    buf.append(s[j:k + 1])
                    j = k + 2
                else:
                    buf.append(s[j:k])
                    self.i = k + 1
                    return "".join(buf)
        if c == "#":
            m = re.compile(r"#(\d+)").match(s, self.i)
            self.i = m.end()
            return Ref(int(m.group(1)))
        if c == "(":
            self.i += 1
            items = []
            self.ws()
            if s[self.i] == ")":
                self.i += 1
                return items
            while True:
                items.append(self.value())
                self.ws()
                if s[self.i] == ",":
                    self.i += 1
                    continue
                if s[self.i] == ")":
                    self.i += 1
                    return items
                raise ValueError("ожидалась ',' или ')' в позиции %d" % self.i)
        if c == "$" or c == "*":
            self.i += 1
            return None
        if c == ".":
            m = re.compile(r"\.([A-Za-z_0-9]+)\.").match(s, self.i)
            if m:
                self.i = m.end()
                return Enum(m.group(1))
        m = _NUM.match(s, self.i)
        if m and (c.isdigit() or c in "+-."):
            self.i = m.end()
            t = m.group(0)
            return float(t) if re.search(r"[.eE]", t) else int(t)
        m = re.compile(r"[A-Za-z_][A-Za-z_0-9]*").match(s, self.i)
        if m:
            name = m.group(0)
            self.i = m.end()
            self.ws()
            if self.i < self.n and s[self.i] == "(":
                args = self.value()
                return Typed(name.upper(), args)
            return Typed(name.upper(), [])
        raise ValueError("не разобрано значение в позиции %d: %r" % (self.i, s[self.i:self.i + 30]))

    def entity_parts(self):
        """Тело оператора после '=': простая сущность TYPE(...) или составная (T1(...) T2(...))."""
        self.ws()
        parts = {}
        if self.s[self.i] == "(":
            self.i += 1
            while True:
                self.ws()
                if self.s[self.i] == ")":
                    self.i += 1
                    break
                v = self.value()
                parts[v.name] = v.args
        else:
            v = self.value()
            parts[v.name] = v.args
        return parts


class Model:
    def __init__(self, text):
        text = _strip_comments(text)
        up = text.upper()
        d0 = up.find("DATA;")
        self.header_text = text[:d0] if d0 >= 0 else ""
        body = text[d0 + 5:] if d0 >= 0 else text
        self.entities = {}
        self.by_type = {}
        for st in _split_statements(body):
            if not st.startswith("#"):
                continue
            eq = st.find("=")
            if eq < 0:
                continue
            n = int(st[1:eq])
            try:
                parts = _Parser(st[eq + 1:]).entity_parts()
            except (ValueError, IndexError):
                continue
            self.entities[n] = parts
            for t in parts:
                self.by_type.setdefault(t, []).append(n)

    def get(self, ref, *types):
        if not isinstance(ref, Ref):
            return None
        e = self.entities.get(ref.n)
        if e is None:
            return None
        for t in types:
            if t in e:
                return e[t]
        return None

    def of_type(self, t):
        return self.by_type.get(t, [])


def _header(model):
    h = {}
    m = re.search(r"FILE_NAME\s*\((.*?)\)\s*;\s*FILE_SCHEMA", model.header_text, re.S | re.I)
    schemas = []
    if m:
        try:
            args = _Parser("(" + m.group(1) + ")").value()
            keys = ["name", "time_stamp", "author", "organization", "preprocessor_version",
                    "originating_system", "authorization"]
            for k, v in zip(keys, args):
                if isinstance(v, list):
                    v = ", ".join(x for x in v if isinstance(x, str))
                h[k] = (v or "").strip() if isinstance(v, str) else ""
        except (ValueError, IndexError):
            pass
    m = re.search(r"FILE_SCHEMA\s*\(\s*\((.*?)\)\s*\)", model.header_text, re.S | re.I)
    if m:
        schemas = [s.strip() for s in re.findall(r"'([^']*)'", m.group(1))]
    h["schemas"] = schemas
    return h


# --- единицы --------------------------------------------------------------------------------

_SI_PREFIX = {"EXA": 1e18, "PETA": 1e15, "TERA": 1e12, "GIGA": 1e9, "MEGA": 1e6, "KILO": 1e3,
              "HECTO": 1e2, "DECA": 1e1, "DECI": 1e-1, "CENTI": 1e-2, "MILLI": 1e-3,
              "MICRO": 1e-6, "NANO": 1e-9, "PICO": 1e-12}


def _unit_to_mm(model, ref, dim_hint=None, _depth=0):
    """Множитель перехода от единицы ref к мм^dim; возвращает (множитель, dim) или None."""
    if _depth > 8 or not isinstance(ref, Ref):
        return None
    e = model.entities.get(ref.n)
    if e is None:
        return None
    if "SI_UNIT" in e:
        a = e["SI_UNIT"]
        prefix = a[0].v if isinstance(a[0], Enum) else None
        name = a[1].v if isinstance(a[1], Enum) else ""
        k = _SI_PREFIX.get(prefix, 1.0)
        if name == "METRE":
            return k * 1000.0, 1
        if name == "SQUARE_METRE":
            return k * k * 1e6, 2
        if name == "CUBIC_METRE":
            return k ** 3 * 1e9, 3
        return None
    if "CONVERSION_BASED_UNIT" in e:
        a = e["CONVERSION_BASED_UNIT"]
        mwu = model.get(a[1], "LENGTH_MEASURE_WITH_UNIT", "MEASURE_WITH_UNIT")
        if mwu is None:
            return None
        val = mwu[0].args[0] if isinstance(mwu[0], Typed) else mwu[0]
        base = _unit_to_mm(model, mwu[1], None, _depth + 1)
        if base is None or not isinstance(val, (int, float)):
            return None
        return float(val) * base[0], base[1]
    for tname, dim in (("AREA_UNIT", 2), ("VOLUME_UNIT", 3)):
        if tname in e:
            elems = e[tname][0] if e[tname] else []
            f = 1.0
            for el in elems:
                de = model.get(el, "DERIVED_UNIT_ELEMENT")
                if de is None:
                    return None
                u = _unit_to_mm(model, de[0], None, _depth + 1)
                if u is None:
                    return None
                f *= u[0] ** float(de[1])
            if not elems and "SI_UNIT" in e:
                return None
            return f, dim
    if "DERIVED_UNIT" in e:
        elems = e["DERIVED_UNIT"][0]
        f = 1.0
        for el in elems:
            de = model.get(el, "DERIVED_UNIT_ELEMENT")
            u = _unit_to_mm(model, de[0], None, _depth + 1) if de else None
            if u is None:
                return None
            f *= u[0] ** float(de[1])
        return f, dim_hint
    return None


def _context_length_mm(model, ctx_ref):
    """Единица длины контекста представления (GLOBAL_UNIT_ASSIGNED_CONTEXT), мм на единицу."""
    parts = model.entities.get(ctx_ref.n) if isinstance(ctx_ref, Ref) else None
    if not parts or "GLOBAL_UNIT_ASSIGNED_CONTEXT" not in parts:
        return None
    for u in parts["GLOBAL_UNIT_ASSIGNED_CONTEXT"][0]:
        e = model.entities.get(u.n, {})
        if "LENGTH_UNIT" in e:
            r = _unit_to_mm(model, u)
            if r and r[1] == 1:
                return r[0]
    return None


# --- геометрия ---------------------------------------------------------------------------------

def _vec(model, ref):
    d = model.get(ref, "DIRECTION")
    return [float(x) for x in d[1]] if d else None


def _point(model, ref):
    p = model.get(ref, "CARTESIAN_POINT")
    return [float(x) for x in p[1]] if p else None


def _norm(v):
    l = math.sqrt(sum(x * x for x in v))
    return [x / l for x in v]


def _cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def _dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def _frame(model, ref):
    """AXIS2_PLACEMENT_3D -> матрица 3x4 (столбцы x, y, z, o), как список строк."""
    a = model.get(ref, "AXIS2_PLACEMENT_3D")
    if a is None:
        return None
    o = _point(model, a[1])
    z = _vec(model, a[2]) if a[2] is not None else [0.0, 0.0, 1.0]
    z = _norm(z)
    if a[3] is not None:
        r = _vec(model, a[3])
    else:
        r = [1.0, 0.0, 0.0] if z == [0.0, 0.0, 1.0] else [0.0, 0.0, 1.0]
    d = _dot(r, z)
    x = _norm([r[i] - d * z[i] for i in range(3)])
    y = _cross(z, x)
    return [[x[0], y[0], z[0], o[0]], [x[1], y[1], z[1], o[1]], [x[2], y[2], z[2], o[2]]]


def _mul(a, b):
    r = [[0.0] * 4 for _ in range(3)]
    for i in range(3):
        for j in range(3):
            r[i][j] = sum(a[i][k] * b[k][j] for k in range(3))
        r[i][3] = sum(a[i][k] * b[k][3] for k in range(3)) + a[i][3]
    return r


def _inv(a):
    r = [[a[j][i] for j in range(3)] + [0.0] for i in range(3)]
    for i in range(3):
        r[i][3] = -sum(r[i][k] * a[k][3] for k in range(3))
    return r


# --- структура ---------------------------------------------------------------------------------

def _pd_product(model, pd_ref):
    pd = model.get(pd_ref, "PRODUCT_DEFINITION", "PRODUCT_DEFINITION_WITH_ASSOCIATED_DOCUMENTS")
    if pd is None:
        return None
    f = model.entities.get(pd[2].n) if isinstance(pd[2], Ref) else None
    if not f:
        return None
    for t, a in f.items():
        if t.startswith("PRODUCT_DEFINITION_FORMATION"):
            p = model.get(a[2], "PRODUCT")
            if p is not None:
                return a[2].n, p
    return None


def _rep_owner_map(model):
    """представление -> PRODUCT_DEFINITION (по SHAPE_DEFINITION_REPRESENTATION и связям)."""
    owner = {}
    for n in model.of_type("SHAPE_DEFINITION_REPRESENTATION"):
        a = model.entities[n]["SHAPE_DEFINITION_REPRESENTATION"]
        d, rep = a[0], a[1]
        if not isinstance(d, Ref) or not isinstance(rep, Ref):
            continue
        de = model.entities.get(d.n, {})
        pds = None
        if "PRODUCT_DEFINITION_SHAPE" in de:
            pds = de["PRODUCT_DEFINITION_SHAPE"]
        elif "PROPERTY_DEFINITION" in de:
            tgt = de["PROPERTY_DEFINITION"][2]
            te = model.entities.get(tgt.n, {}) if isinstance(tgt, Ref) else {}
            if "SHAPE_ASPECT" in te:
                pds = model.get(te["SHAPE_ASPECT"][2], "PRODUCT_DEFINITION_SHAPE")
            elif "PRODUCT_DEFINITION_SHAPE" in te:
                pds = te["PRODUCT_DEFINITION_SHAPE"]
        if pds is not None and isinstance(pds[2], Ref):
            if "PRODUCT_DEFINITION" in model.entities.get(pds[2].n, {}) or \
               "PRODUCT_DEFINITION_WITH_ASSOCIATED_DOCUMENTS" in model.entities.get(pds[2].n, {}):
                owner.setdefault(rep.n, pds[2].n)
    # распространение по связям без преобразования
    rels = []
    for n in model.of_type("SHAPE_REPRESENTATION_RELATIONSHIP"):
        e = model.entities[n]
        if any("TRANSFORMATION" in t for t in e):
            continue
        a = e["SHAPE_REPRESENTATION_RELATIONSHIP"]
        if isinstance(a[2], Ref) and isinstance(a[3], Ref):
            rels.append((a[2].n, a[3].n))
    changed = True
    while changed:
        changed = False
        for a, b in rels:
            if a in owner and b not in owner:
                owner[b] = owner[a]
                changed = True
            elif b in owner and a not in owner:
                owner[a] = owner[b]
                changed = True
    return owner


def _transform_of_cdsr(model, cdsr_args):
    rr = model.entities.get(cdsr_args[0].n, {}) if isinstance(cdsr_args[0], Ref) else {}
    rep1 = rep2 = tr = None
    if "REPRESENTATION_RELATIONSHIP" in rr:
        a = rr["REPRESENTATION_RELATIONSHIP"]
        rep1, rep2 = a[2], a[3]
        for t, ta in rr.items():
            if "WITH_TRANSFORMATION" in t:
                tr = ta[0]
    else:
        for t, a in rr.items():
            if "WITH_TRANSFORMATION" in t and len(a) >= 5:
                rep1, rep2, tr = a[2], a[3], a[4]
    return rep1, rep2, tr


def _rep_context(model, n):
    """Контекст представления (последний аргумент REPRESENTATION и его подтипов)."""
    for t, a in model.entities.get(n, {}).items():
        if (t == "REPRESENTATION" or t.endswith("SHAPE_REPRESENTATION")) and len(a) >= 3 \
           and isinstance(a[2], Ref):
            return a[2]
    return None


def _structure(model):
    products = {}
    for n in model.of_type("PRODUCT"):
        a = model.entities[n]["PRODUCT"]
        products[n] = {"id": a[0] if isinstance(a[0], str) else "",
                       "name": a[1] if isinstance(a[1], str) else "",
                       "description": a[2] if isinstance(a[2], str) else ""}
        products[n]["label"] = products[n]["name"] or products[n]["id"]
    pd_to_prod = {}
    for t in ("PRODUCT_DEFINITION", "PRODUCT_DEFINITION_WITH_ASSOCIATED_DOCUMENTS"):
        for n in model.of_type(t):
            r = _pd_product(model, Ref(n))
            if r:
                pd_to_prod[n] = r[0]
    owner = _rep_owner_map(model)
    # NAUO -> положение
    nauo_loc = {}
    nauo_unit = {}
    for n in model.of_type("CONTEXT_DEPENDENT_SHAPE_REPRESENTATION"):
        a = model.entities[n]["CONTEXT_DEPENDENT_SHAPE_REPRESENTATION"]
        pds = model.get(a[1], "PRODUCT_DEFINITION_SHAPE")
        if pds is None or not isinstance(pds[2], Ref):
            continue
        nref = pds[2].n
        if "NEXT_ASSEMBLY_USAGE_OCCURRENCE" not in model.entities.get(nref, {}) and \
           "SPECIFIED_HIGHER_USAGE_OCCURRENCE" not in model.entities.get(nref, {}):
            continue
        rep1, rep2, tr = _transform_of_cdsr(model, a)
        idt = model.get(tr, "ITEM_DEFINED_TRANSFORMATION") if isinstance(tr, Ref) else None
        if idt is None or rep1 is None:
            continue
        f1, f2 = _frame(model, idt[2]), _frame(model, idt[3])
        if f1 is None or f2 is None:
            continue
        nauo_loc[nref] = (rep1.n, rep2.n, f1, f2)
    nauos = []
    for t in ("NEXT_ASSEMBLY_USAGE_OCCURRENCE", "SPECIFIED_HIGHER_USAGE_OCCURRENCE"):
        for n in model.of_type(t):
            a = model.entities[n][t]
            parent_pd, child_pd = a[3].n, a[4].n
            pp, cp = pd_to_prod.get(parent_pd), pd_to_prod.get(child_pd)
            rec = {"entity": n,
                   "id": a[0] if isinstance(a[0], str) else "",
                   "name": a[1] if isinstance(a[1], str) else "",
                   "reference_designator": (a[5] if len(a) > 5 and isinstance(a[5], str) else ""),
                   "parent": products[pp]["label"] if pp in products else None,
                   "parent_ref": pp,
                   "parent_id": products[pp]["id"] if pp in products else None,
                   "child": products[cp]["label"] if cp in products else None,
                   "child_ref": cp,
                   "child_id": products[cp]["id"] if cp in products else None,
                   "location_mm": None}
            if n in nauo_loc:
                r1, r2, f1, f2 = nauo_loc[n]
                o1, o2 = owner.get(r1), owner.get(r2)
                if o1 == child_pd and o2 == parent_pd or (o1 == child_pd and o2 is None):
                    child_f, parent_f = f1, f2
                elif o2 == child_pd and o1 == parent_pd or (o2 == child_pd and o1 is None):
                    child_f, parent_f = f2, f1
                else:
                    child_f, parent_f = f1, f2  # порядок не определён по владельцам
                    rec["location_basis"] = "assumed-order"
                p = _mul(parent_f, _inv(child_f))
                # единица длины контекста представления родителя
                ctx = None
                ctx = _rep_context(model, r1 if parent_f is f1 else r2)
                k = _context_length_mm(model, ctx) if ctx is not None else None
                if k is None:
                    k = 1.0
                    rec["location_basis"] = "assumed-mm"
                for i in range(3):
                    p[i][3] *= k
                rec["location_mm"] = [[round(x, 12) for x in row] for row in p]
            nauos.append(rec)
    return products, nauos


# --- геометрические проверочные свойства ---------------------------------------------------------

def _validation(model, products, pd_to_prod):
    out = []
    pdr_by_def = {}
    for n in model.of_type("PROPERTY_DEFINITION_REPRESENTATION"):
        a = model.entities[n]["PROPERTY_DEFINITION_REPRESENTATION"]
        if isinstance(a[0], Ref) and isinstance(a[1], Ref):
            pdr_by_def.setdefault(a[0].n, []).append(a[1])
    for n in model.of_type("PROPERTY_DEFINITION"):
        a = model.entities[n]["PROPERTY_DEFINITION"]
        if not isinstance(a[0], str) or "geometric validation property" not in a[0].lower():
            continue
        tgt = a[2]
        te = model.entities.get(tgt.n, {}) if isinstance(tgt, Ref) else {}
        scope, pds = None, None
        if "SHAPE_ASPECT" in te:
            sa = te["SHAPE_ASPECT"]
            pds = model.get(sa[2], "PRODUCT_DEFINITION_SHAPE")
            low = ((sa[0] or "") + " " + (sa[1] or "")).lower() if isinstance(sa[0], str) else ""
            scope = "surface" if "surface" in low else ("solid" if "solid" in low else "aspect")
        elif "PRODUCT_DEFINITION_SHAPE" in te:
            pds = te["PRODUCT_DEFINITION_SHAPE"]
            scope = "product"
        if pds is None or not isinstance(pds[2], Ref):
            continue
        prod = pd_to_prod.get(pds[2].n)
        if prod is None or prod not in products:
            continue
        for rep_ref in pdr_by_def.get(n, []):
            rep = model.get(rep_ref, "REPRESENTATION", "SHAPE_REPRESENTATION")
            if rep is None:
                continue
            ctx_k = _context_length_mm(model, rep[2]) or 1.0
            for it in rep[1]:
                ie = model.entities.get(it.n, {}) if isinstance(it, Ref) else {}
                if "CARTESIAN_POINT" in ie:
                    pt = [float(x) * ctx_k for x in ie["CARTESIAN_POINT"][1]]
                    out.append({"product": products[prod]["label"], "product_id": products[prod]["id"],
                                "scope": scope, "kind": "centroid", "value_mm": pt})
                    continue
                mri = ie.get("MEASURE_REPRESENTATION_ITEM")
                if mri is None or not isinstance(mri[1], Typed):
                    continue
                tname = mri[1].name
                kind = {"VOLUME_MEASURE": "volume", "AREA_MEASURE": "area"}.get(tname)
                if kind is None or not mri[1].args:
                    continue
                dim = 3 if kind == "volume" else 2
                u = _unit_to_mm(model, mri[2], dim)
                if u is None:
                    f = ctx_k ** dim
                else:
                    f = u[0]
                    if u[1] not in (None, dim):
                        continue
                out.append({"product": products[prod]["label"], "product_id": products[prod]["id"],
                            "scope": scope, "kind": kind,
                            "value_mm": float(mri[1].args[0]) * f})
    return out


def _solids_by_product(model, pd_to_prod):
    """Изделие (entity PRODUCT) -> (число тел, число граней их оболочек) по представлениям изделия."""
    owner = _rep_owner_map(model)
    seen = {}
    for n, parts in model.entities.items():
        rep_args = None
        for t, a in parts.items():
            if (t == "REPRESENTATION" or t.endswith("SHAPE_REPRESENTATION")) and len(a) >= 2 \
               and isinstance(a[1], list):
                rep_args = a
                break
        if rep_args is None or n not in owner:
            continue
        prod = pd_to_prod.get(owner[n])
        if prod is None:
            continue
        for it in rep_args[1]:
            if not isinstance(it, Ref):
                continue
            ie = model.entities.get(it.n, {})
            if "MANIFOLD_SOLID_BREP" in ie:
                shells = [ie["MANIFOLD_SOLID_BREP"][1]]
            elif "BREP_WITH_VOIDS" in ie:
                shells = [ie["BREP_WITH_VOIDS"][1]] + list(ie["BREP_WITH_VOIDS"][2])
            else:
                continue
            nf = 0
            for sh in shells:
                se = model.entities.get(sh.n, {}) if isinstance(sh, Ref) else {}
                for t in ("CLOSED_SHELL", "OPEN_SHELL", "ORIENTED_CLOSED_SHELL"):
                    if t in se:
                        # у ORIENTED_CLOSED_SHELL список граней берётся из исходной оболочки
                        a = se[t]
                        if t == "ORIENTED_CLOSED_SHELL":
                            inner = model.entities.get(a[2].n, {}).get("CLOSED_SHELL")
                            nf += len(inner[1]) if inner else 0
                        else:
                            nf += len(a[1])
            seen[(prod, it.n)] = nf
    res = {}
    for (prod, _), nf in seen.items():
        r = res.setdefault(prod, [0, 0])
        r[0] += 1
        r[1] += nf
    return res


def _expected_instances(solids_by_prod, children_by_parent, root_refs):
    """Тела и грани с учётом вхождений: обход дерева сборки от каждого корня (по entity PRODUCT)."""

    def count(pid, depth=0):
        if depth > 64:
            return 0, 0
        s, f = solids_by_prod.get(pid, [0, 0])
        for ch in children_by_parent.get(pid, []):
            cs, cf = count(ch, depth + 1)
            s += cs
            f += cf
        return s, f

    s = f = 0
    for r in root_refs:
        a, b = count(r)
        s += a
        f += b
    return s, f


def extract(path):
    with open(path, "rb") as fh:
        text = fh.read().decode("latin-1")
    model = Model(text)
    header = _header(model)
    products, nauos = _structure(model)
    pd_to_prod = {}
    for t in ("PRODUCT_DEFINITION", "PRODUCT_DEFINITION_WITH_ASSOCIATED_DOCUMENTS"):
        for n in model.of_type(t):
            r = _pd_product(model, Ref(n))
            if r:
                pd_to_prod[n] = r[0]
    child_refs = {x["child_ref"] for x in nauos if x["child_ref"] is not None}
    parent_set = {x["parent"] for x in nauos if x["parent"] is not None}
    prod_names = sorted({p["label"] for p in products.values()})
    used_products = {pd_to_prod[n] for n in pd_to_prod}
    root_refs = sorted(p for p in used_products if p not in child_refs)
    roots = sorted({products[p]["label"] for p in root_refs})
    solids = (len(model.of_type("MANIFOLD_SOLID_BREP")) + len(model.of_type("BREP_WITH_VOIDS")))
    sbp = _solids_by_product(model, pd_to_prod)
    by_parent = {}
    for x in nauos:
        if x["parent_ref"] is not None and x["child_ref"] is not None:
            by_parent.setdefault(x["parent_ref"], []).append(x["child_ref"])
    inst_solids, inst_faces = _expected_instances(sbp, by_parent, root_refs)
    per_product = {}
    for p, (ns, nf) in sbp.items():
        e = per_product.setdefault(products[p]["label"], {"solids": 0, "faces": 0})
        e["solids"] += ns
        e["faces"] += nf
    return {
        "instance_solids": inst_solids,
        "instance_faces": inst_faces,
        "own_solids": per_product,
        "header": header,
        "entity_count": len(model.entities),
        "products": [products[p] for p in sorted(used_products)],
        "product_names": prod_names,
        "roots": roots,
        "assemblies": sorted(parent_set),
        "nauo": nauos,
        "solid_breps": solids,
        "validation": _validation(model, products, pd_to_prod),
    }


def main(argv):
    res = {p: extract(p) for p in argv[1:]}
    json.dump(res, sys.stdout, indent=1, ensure_ascii=False)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main(sys.argv)
