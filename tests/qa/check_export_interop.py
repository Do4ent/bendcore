#!/usr/bin/env python3
"""Проверка экспорта чертежей (DXF, PDF, SVG) независимыми программами (docs/qa/QA.md, раздел 8).

    python3 -I tests/qa/check_export_interop.py <каталог с файлами qa_export_sheets> [--keep]

Каталог выпускает tests/qa/export_sheets.cpp: <имя>_S<N>.dxf и .svg каждого листа и kit.pdf со
всеми листами комплекта examples/gearbox. Эталон не берётся из проверяемого кода: размеры
листа и рамки — ГОСТ 2.301 (форматы А0…А4) и ГОСТ 2.104 (поле подшивки 20 мм слева, по 5 мм с
остальных сторон), то есть рамка формата А3 — отрезки 420 x 297 (край листа) и 395 x 287 мм.
Каждая программа читает файл по-своему, и длина этих отрезков в мм сверяется с эталоном:
  DXF  ezdxf, GDAL/OGR (ogr2ogr), LibreCAD (dxf2pdf), импорт DXF Inkscape (dxf_input.py);
  PDF  pypdf, pdfminer, qpdf, MuPDF (mutool info/trace/draw), Ghostscript (bbox, растр),
       pdfium (pypdfium2), poppler (pdfinfo, pdftoppm), Inkscape (импорт PDF);
  SVG  rsvg-convert, Inkscape.
Программы нет — проверка пропускается с причиной (BENDCORE_QA_REQUIRE_TOOLS=1 — считать
отсутствие ошибкой, для CI). Код выхода: 0 — всё проверенное верно; 1 — расхождение; 77 — ни одна
программа не запускалась (ctest: пропуск).
"""
import glob
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

# Форматы ГОСТ 2.301-68 (короткая x длинная сторона, мм).
FORMATS = {"A0": (841, 1189), "A1": (594, 841), "A2": (420, 594), "A3": (297, 420), "A4": (210, 297)}
PT = 25.4 / 72.0     # мм в пункте PDF
PX = 25.4 / 96.0     # мм в пикселе SVG/Inkscape
REQUIRE = os.environ.get("BENDCORE_QA_REQUIRE_TOOLS") == "1"

results = []         # (статус, программа, проверка, подробности)


def record(status, tool, what, detail=""):
    results.append((status, tool, what, detail))
    print(f"[{status:4}] {tool:22} {what}" + (f" - {detail}" if detail else ""), flush=True)


def skip(tool, why):
    record("FAIL" if REQUIRE else "SKIP", tool, "программа недоступна", why)


# Inkscape без дисплея пишет «Failed to wrap object of type 'GtkRecentManager'» - свойство среды, а не файла
# (фильтруется в bad ниже); импорт DXF самой программой в этом режиме ждёт окна параметров, поэтому
# DXF читается её расширением dxf_input.py.
def which(name):
    return shutil.which(name)


def run(cmd, timeout=300, env=None, check=False):
    e = dict(os.environ)
    e["QT_QPA_PLATFORM"] = "offscreen"
    e["LC_ALL"] = "C.UTF-8"
    if env:
        e.update(env)
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, env=e, errors="replace")
    return p


def standard_format(w, h, tol=0.05):
    """Имя формата ГОСТ 2.301 по размерам листа (любая ориентация) или None."""
    for name, (s, l) in FORMATS.items():
        for a, b in ((s, l), (l, s)):
            if abs(w - a) <= tol and abs(h - b) <= tol:
                return name
    return None


def expected_lengths(w, h):
    """Эталонные длины: края листа, рамка (20 мм слева, 5 мм с остальных сторон) и основная надпись
    формы 1 (185 x 55 мм, ГОСТ 2.104-2006; на листах набора она есть везде)."""
    return {"край листа по X": w, "край листа по Y": h, "рамка по X": w - 25.0, "рамка по Y": h - 10.0,
            "основная надпись, ширина (ГОСТ 2.104, форма 1)": 185.0, "основная надпись, высота": 55.0}


def check_lengths(tool, what, found, w, h, tol):
    """found - длины отрезков (мм), прочитанные программой. Каждая эталонная длина обязана найтись."""
    bad = []
    for name, want in expected_lengths(w, h).items():
        best = min(found, key=lambda x: abs(x - want), default=None)
        if best is None or abs(best - want) > tol:
            bad.append(f"{name}: нужно {want:.3f}, ближайший отрезок {best if best is None else format(best, '.3f')}")
    if bad:
        record("FAIL", tool, what, "; ".join(bad))
    else:
        record("ok", tool, what, f"6 эталонных отрезков в пределах {tol} мм ({w:g} x {h:g}, рамка {w - 25:g} x {h - 10:g})")
    return not bad


# ---------------------------------------------------------------------------------------------
# Растр: положение линий рамки в пикселях -> мм.
# ---------------------------------------------------------------------------------------------
def clusters(mask):
    out, start = [], None
    for i, v in enumerate(list(mask) + [False]):
        if v and start is None:
            start = i
        elif not v and start is not None:
            out.append((start + i - 1) / 2.0 + 0.5)   # центр в пикселях (по границам)
            start = None
    return out


def raster_dpi(w, h):
    return 254 if max(w, h) <= 600 else 127


def measure_raster(tool, what, png, w, h, dpi, size_tol_px=2):
    import numpy as np
    from PIL import Image
    Image.MAX_IMAGE_PIXELS = None
    im = np.asarray(Image.open(png).convert("L"))
    pxmm = dpi / 25.4
    ih, iw = im.shape
    bad = []
    if abs(iw - w * pxmm) > size_tol_px or abs(ih - h * pxmm) > size_tol_px:
        bad.append(f"размер растра {iw} x {ih} px, ожидалось {w * pxmm:.1f} x {h * pxmm:.1f}")
    dark = im < 160
    cols, rows = dark.sum(0), dark.sum(1)
    cv = clusters(cols >= 0.85 * (h - 10) * pxmm)
    rv = clusters(rows >= 0.85 * (w - 25) * pxmm)
    tol = max(0.2, 2.0 / pxmm)

    def near(cs, target_mm):
        c = min(cs, key=lambda x: abs(x / pxmm - target_mm), default=None)
        return None if c is None or abs(c / pxmm - target_mm) > 2.5 else c / pxmm

    x1, x2 = near(cv, 20.0), near(cv, w - 5.0)
    y1, y2 = near(rv, 5.0), near(rv, h - 5.0)   # строки сверху вниз
    if None in (x1, x2, y1, y2):
        bad.append(f"линии рамки не найдены (x: {x1}, {x2}; y: {y1}, {y2})")
    else:
        mw, mh = x2 - x1, y2 - y1
        if abs(mw - (w - 25)) > tol or abs(mh - (h - 10)) > tol:
            bad.append(f"рамка {mw:.2f} x {mh:.2f} мм, нужно {w - 25:g} x {h - 10:g} (допуск {tol:.2f})")
        if abs(x1 - 20.0) > tol or abs(y1 - 5.0) > tol:
            bad.append(f"левый верхний угол рамки ({x1:.2f}; {y1:.2f}) мм, нужно (20; 5)")
    if bad:
        record("FAIL", tool, what, "; ".join(bad))
        return False
    record("ok", tool, what, f"растр {dpi} dpi: рамка {mw:.2f} x {mh:.2f} мм (нужно {w - 25:g} x {h - 10:g}), допуск {tol:.2f} мм")
    return True


# ---------------------------------------------------------------------------------------------
# Файлы.
# ---------------------------------------------------------------------------------------------
class Sheet:
    def __init__(self, base, dxf, svg):
        self.base, self.dxf, self.svg = base, dxf, svg
        self.w = self.h = 0.0
        self.fmt = None


def load_sheets(d):
    import ezdxf
    sheets = []
    for dxf in sorted(glob.glob(os.path.join(d, "*_S*.dxf"))):
        base = os.path.basename(dxf)[:-4]
        sh = Sheet(base, dxf, os.path.join(d, base + ".svg"))
        doc = ezdxf.readfile(dxf)
        lm = doc.header["$LIMMAX"]
        sh.w, sh.h = float(lm[0]), float(lm[1])
        sh.fmt = standard_format(sh.w, sh.h)
        sheets.append(sh)
    return sheets


def one_per_format(sheets):
    """По одному (самому лёгкому) листу каждого формата - для тяжёлых программ."""
    best = {}
    for s in sheets:
        if s.fmt is None:
            continue
        if s.fmt not in best or os.path.getsize(s.dxf) < os.path.getsize(best[s.fmt].dxf):
            best[s.fmt] = s
    return list(best.values())


# ---------------------------------------------------------------------------------------------
# DXF.
# ---------------------------------------------------------------------------------------------
def dxf_ezdxf(sheets):
    try:
        import ezdxf
        from ezdxf import recover  # noqa: F401
    except ImportError as e:
        return skip("ezdxf", f"pip install ezdxf ({e})")
    for s in sheets:
        doc = ezdxf.readfile(s.dxf)
        aud = doc.audit()
        ok = not aud.errors and not aud.has_fixes if hasattr(aud, "has_fixes") else not aud.errors
        units = doc.header.get("$INSUNITS")
        ver = doc.dxfversion
        if not ok or units != 4:
            record("FAIL", "ezdxf", f"{s.base} аудит/единицы", f"ошибок аудита {len(aud.errors)}, исправлений {len(aud.fixes)}, $INSUNITS={units}")
            continue
        found = []
        for e in doc.modelspace().query("LINE"):
            if e.dxf.layer == "FRAME":
                found.append((e.dxf.start - e.dxf.end).magnitude)
        record("ok", "ezdxf", f"{s.base} аудит без ошибок, {ver}, $INSUNITS=4")
        if s.fmt is None:
            record("SKIP", "ezdxf", f"{s.base} рамка", f"нестандартный формат {s.w:g} x {s.h:g}")
        else:
            check_lengths("ezdxf", f"{s.base} длины отрезков слоя FRAME", found, s.w, s.h, 0.001)


def dxf_ogr(sheets):
    if not which("ogr2ogr"):
        return skip("GDAL/OGR", "apt install gdal-bin")
    import json
    ver = run(["ogr2ogr", "--version"]).stdout.strip()
    for s in sheets:
        p = run(["ogr2ogr", "-f", "GeoJSON", "/vsistdout/", s.dxf])
        warn = [l for l in p.stderr.splitlines() if l.strip()]
        if p.returncode != 0 or warn:
            record("FAIL", "GDAL/OGR", f"{s.base} открытие без ошибок/предупреждений", f"код {p.returncode}; {' | '.join(warn[:3])}")
            continue
        gj = json.loads(p.stdout)
        found, n = [], len(gj["features"])
        for f in gj["features"]:
            g = f["geometry"]
            if g and g["type"] == "LineString" and f["properties"].get("Layer") == "FRAME":
                pts = g["coordinates"]
                for a, b in zip(pts, pts[1:]):
                    found.append(math.dist(a[:2], b[:2]))
        if n == 0:
            record("FAIL", "GDAL/OGR", f"{s.base} объекты", "ни одного объекта")
        elif s.fmt:
            check_lengths(f"GDAL/OGR {ver.split(',')[0]}", f"{s.base} ({n} объектов, без предупреждений)", found, s.w, s.h, 0.001)


def dxf_inkscape_import(sheets):
    script = "/usr/share/inkscape/extensions/dxf_input.py"
    if not which("inkscape") or not os.path.exists(script):
        return skip("Inkscape (DXF)", "apt install inkscape (импорт DXF - расширение dxf_input.py)")
    for s in sheets:
        p = run([sys.executable, script, s.dxf], timeout=600)
        if p.returncode != 0 or "<svg" not in p.stdout:
            tail = (p.stderr.strip().splitlines() or ["?"])[-1]
            record("FAIL" if "No module named" not in p.stderr else "SKIP", "Inkscape (DXF)", f"{s.base} импорт", tail)
            continue
        root = ET.fromstring(p.stdout)
        ns = "{http://www.w3.org/2000/svg}"
        found = []
        for g in root.iter(ns + "g"):
            label = g.get("{http://www.inkscape.org/namespaces/inkscape}label")
            if label != "FRAME":
                continue
            for path in g.iter(ns + "path"):
                nums = [float(x) for x in re.findall(r"-?\d+\.?\d*(?:e-?\d+)?", path.get("d", ""))]
                pts = list(zip(nums[0::2], nums[1::2]))
                for a, b in zip(pts, pts[1:]):
                    found.append(math.dist(a, b) * PX)
        warn = [l for l in p.stderr.splitlines() if l.strip() and "PDMODE" not in l]
        if warn:
            record("FAIL", "Inkscape (DXF)", f"{s.base} предупреждения импорта", warn[0])
        elif s.fmt:
            check_lengths("Inkscape 1.2 dxf_input", f"{s.base} слой FRAME, px -> мм", found, s.w, s.h, 0.01)


def pdf_segments(pdf, page_no):
    """Длины отрезков (мм) страницы PDF, прочитанные pdfminer.six."""
    from pdfminer.high_level import extract_pages
    from pdfminer.layout import LTCurve, LTFigure, LTLine, LTRect
    out = []

    def walk(obj):
        for c in obj:
            if isinstance(c, (LTLine, LTRect, LTCurve)):
                pts = c.pts
                for a, b in zip(pts, pts[1:]):
                    out.append(math.dist(a, b) * PT)
            elif isinstance(c, LTFigure):
                walk(c)
    for pg in extract_pages(pdf, page_numbers=[page_no - 1]):
        walk(pg)
    return out


def dxf_librecad(sheets):
    if not which("librecad"):
        return skip("LibreCAD", "apt install librecad (dxf2pdf, QT_QPA_PLATFORM=offscreen)")
    try:
        import pdfminer  # noqa: F401
    except ImportError:
        return skip("LibreCAD", "нужен pdfminer.six для чтения PDF LibreCAD")
    # librecad --version запускает графическое окно и не завершается: версия - из пакета.
    dv = run(["dpkg-query", "-W", "-f=${Version}", "librecad"]) if which("dpkg-query") else None
    ver = "LibreCAD " + (dv.stdout.strip() if dv and dv.returncode == 0 else "")
    for s in one_per_format(sheets):
        with tempfile.TemporaryDirectory() as t:
            p = run(["librecad", "dxf2pdf", "-s", "1", "-f", "0,0,0,0", "-t", t, s.dxf], timeout=600)
            out = os.path.join(t, os.path.basename(s.dxf)[:-4] + ".pdf")
            bad_lines = [l for l in (p.stdout + p.stderr).splitlines()
                         if re.search(r"error|warn|cannot|can't|fail|invalid|unknown", l, re.I) and "RS_DEBUG" not in l]
            if p.returncode != 0 or not os.path.exists(out):
                record("FAIL", "LibreCAD", f"{s.base} dxf2pdf", f"код {p.returncode}; {(p.stderr or p.stdout)[-200:]}")
                continue
            if bad_lines:
                record("FAIL", "LibreCAD", f"{s.base} сообщения при открытии", " | ".join(bad_lines[:3]))
                continue
            found = pdf_segments(out, 1)
            # LibreCAD уменьшает отрезок на половину ширины пера (~0,07 мм): допуск шире векторного.
            check_lengths(ver.strip(), f"{s.base} dxf2pdf -s 1 (масштаб 1:1), длины в PDF", found, s.w, s.h, 0.15)


# ---------------------------------------------------------------------------------------------
# PDF.
# ---------------------------------------------------------------------------------------------
def pdf_pages_info(pdf):
    """Размеры страниц (мм) через pypdf."""
    from pypdf import PdfReader
    r = PdfReader(pdf, strict=True)
    return [(float(pg.mediabox.width) * PT, float(pg.mediabox.height) * PT) for pg in r.pages]


def pick_pages(sizes):
    """Номер (с 1) страницы каждого формата - для тяжёлых программ."""
    pick = {}
    for i, (w, h) in enumerate(sizes, 1):
        f = standard_format(w, h)
        if f and f not in pick:
            pick[f] = (i, w, h)
    return list(pick.values())


def pdf_tools(pdf, sheets):
    try:
        sizes = pdf_pages_info(pdf)
    except ImportError as e:
        skip("pypdf", f"pip install pypdf ({e})")
        sizes = None
    except Exception as e:  # noqa: BLE001 - любая ошибка strict-чтения - расхождение
        record("FAIL", "pypdf", "открытие strict", str(e))
        return
    if sizes is not None:
        bad = []
        for i, (w, h) in enumerate(sizes, 1):
            f = standard_format(w, h, 0.02)
            if f is None:
                bad.append(f"стр. {i}: {w:.3f} x {h:.3f} мм не формат ГОСТ 2.301")
        if bad:
            record("FAIL", "pypdf", "размер страницы = формат", "; ".join(bad))
        else:
            record("ok", "pypdf", f"{len(sizes)} стр., размер каждой = формат ГОСТ 2.301 (допуск 0,02 мм)",
                   ", ".join(sorted({standard_format(w, h, 0.02) for w, h in sizes})))
    # Эталон числа страниц: листов в наборе DXF.
    if sizes is not None and len(sizes) != len(sheets):
        record("FAIL", "pypdf", "число страниц", f"в PDF {len(sizes)}, листов DXF {len(sheets)}")
    pages = pick_pages(sizes) if sizes else []

    if which("qpdf"):
        p = run(["qpdf", "--check", pdf])
        ok = p.returncode == 0 and "No syntax or stream encoding errors" in p.stdout and "WARNING" not in p.stderr
        record("ok" if ok else "FAIL", "qpdf " + run(["qpdf", "--version"]).stdout.split()[2], "--check структура", "" if ok else (p.stdout + p.stderr)[-300:])
    else:
        skip("qpdf", "apt install qpdf")

    if which("pdfinfo"):
        p = run(["pdfinfo", "-f", "1", "-l", "9999", pdf])
        poppler = [(float(m.group(1)) * PT, float(m.group(2)) * PT) for m in re.finditer(r"Page\s+\d+ size:\s+([\d.]+) x ([\d.]+) pts", p.stdout)]
        err = p.stderr.strip()
        if p.returncode != 0 or err or (sizes and len(poppler) != len(sizes)):
            record("FAIL", "poppler pdfinfo", "размер страниц", f"код {p.returncode}; {err[:200]}; страниц {len(poppler)}")
        else:
            bad = [i for i, (w, h) in enumerate(poppler, 1) if standard_format(w, h, 0.2) is None]
            record("ok" if not bad else "FAIL", "poppler pdfinfo", f"{len(poppler)} стр., размеры = форматы ГОСТ 2.301 (допуск 0,2 мм: pdfinfo округляет)", f"страницы вне формата: {bad}" if bad else "")
    else:
        skip("poppler pdfinfo", "apt install poppler-utils")

    # pdfminer: векторные отрезки.
    try:
        import pdfminer  # noqa: F401
        for i, w, h in pages:
            check_lengths("pdfminer.six", f"стр. {i} длины отрезков в PDF", pdf_segments(pdf, i), w, h, 0.01)
    except ImportError as e:
        skip("pdfminer.six", f"pip install pdfminer.six ({e})")

    # MuPDF.
    if which("mutool"):
        p = run(["mutool", "info", pdf])
        ok = p.returncode == 0 and not p.stderr.strip()
        record("ok" if ok else "FAIL", "MuPDF " + run(["mutool", "-v"]).stderr.split()[-1], "info без ошибок/предупреждений", "" if ok else (p.stderr or p.stdout)[-200:])
        for i, w, h in pages:
            t = run(["mutool", "trace", pdf, str(i)], timeout=600)
            if t.returncode != 0 or t.stderr.strip():
                record("FAIL", "MuPDF trace", f"стр. {i}", t.stderr[-200:])
                continue
            found = []
            for m in re.finditer(r"<(?:stroke|fill)_path[^>]*>(.*?)</(?:stroke|fill)_path>", t.stdout, re.S):
                pts = [(float(a), float(b)) for a, b in re.findall(r'<(?:moveto|lineto) x="([-\d.e]+)" y="([-\d.e]+)"', m.group(1))]
                for a, b in zip(pts, pts[1:]):
                    found.append(math.dist(a, b) * PT)
            check_lengths("MuPDF trace", f"стр. {i} длины отрезков", found, w, h, 0.01)
        with tempfile.TemporaryDirectory() as tmp:
            for i, w, h in pages:
                dpi = raster_dpi(w, h)
                png = os.path.join(tmp, f"mu{i}.png")
                p = run(["mutool", "draw", "-r", str(dpi), "-c", "gray", "-o", png, pdf, str(i)], timeout=600)
                # «ICC support is not available» - свойство сборки mutool Ubuntu, к файлу не относится;
                # «page <файл> <N>» - служебная строка mutool.
                msgs = [l for l in p.stderr.splitlines()
                        if l.strip() and "ICC support is not available" not in l and not l.startswith("page ")]
                if p.returncode != 0 or msgs:
                    record("FAIL", "MuPDF draw", f"стр. {i}", " | ".join(msgs)[-200:])
                else:
                    measure_raster("MuPDF draw", f"стр. {i} растр", png, w, h, dpi)
    else:
        skip("MuPDF", "apt install mupdf-tools")

    # Ghostscript.
    if which("gs"):
        gv = run(["gs", "--version"]).stdout.strip()
        with tempfile.TemporaryDirectory() as tmp:
            for i, w, h in pages:
                p = run(["gs", "-q", "-dNOPAUSE", "-dBATCH", "-dSAFER", "-sDEVICE=bbox", f"-dFirstPage={i}", f"-dLastPage={i}", pdf], timeout=600)
                m = re.search(r"%%HiResBoundingBox: ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)", p.stderr)
                if p.returncode != 0 or not m or re.search(r"error|warning", p.stderr.replace("%%", ""), re.I):
                    record("FAIL", f"Ghostscript {gv}", f"стр. {i} bbox", p.stderr[-200:])
                else:
                    bw = (float(m.group(3)) - float(m.group(1))) * PT
                    bh = (float(m.group(4)) - float(m.group(2))) * PT
                    ok = abs(bw - w) < 0.1 and abs(bh - h) < 0.1 and abs(float(m.group(1))) < 0.1 and abs(float(m.group(2))) < 0.1
                    record("ok" if ok else "FAIL", f"Ghostscript {gv}", f"стр. {i} bbox видимого = лист", f"{bw:.3f} x {bh:.3f} мм, нужно {w:.3f} x {h:.3f} (допуск 0,1)")
                dpi = raster_dpi(w, h)
                png = os.path.join(tmp, f"gs{i}.png")
                p = run(["gs", "-q", "-dNOPAUSE", "-dBATCH", "-dSAFER", "-sDEVICE=pnggray", f"-r{dpi}", "-dTextAlphaBits=1", "-dGraphicsAlphaBits=1",
                         f"-dFirstPage={i}", f"-dLastPage={i}", f"-sOutputFile={png}", pdf], timeout=900)
                if p.returncode != 0 or p.stderr.strip():
                    record("FAIL", f"Ghostscript {gv}", f"стр. {i} растр", (p.stderr or p.stdout)[-200:])
                else:
                    measure_raster(f"Ghostscript {gv}", f"стр. {i} растр", png, w, h, dpi)
    else:
        skip("Ghostscript", "apt install ghostscript")

    # pdfium.
    try:
        import pypdfium2 as pdfium
        doc = pdfium.PdfDocument(pdf)
        with tempfile.TemporaryDirectory() as tmp:
            for i, w, h in pages:
                pg = doc[i - 1]
                pw, ph = pg.get_size()
                ok = abs(pw * PT - w) < 0.02 and abs(ph * PT - h) < 0.02
                record("ok" if ok else "FAIL", "pdfium " + str(pdfium.PDFIUM_INFO.version), f"стр. {i} размер страницы", f"{pw * PT:.3f} x {ph * PT:.3f} мм")
                dpi = raster_dpi(w, h)
                bmp = pg.render(scale=dpi / 72.0, grayscale=True)
                png = os.path.join(tmp, f"pdfium{i}.png")
                bmp.to_pil().save(png)
                measure_raster("pdfium", f"стр. {i} растр", png, w, h, dpi)
    except ImportError as e:
        skip("pdfium", f"pip install pypdfium2 ({e})")

    # poppler.
    if which("pdftoppm"):
        with tempfile.TemporaryDirectory() as tmp:
            for i, w, h in pages:
                dpi = raster_dpi(w, h)
                out = os.path.join(tmp, f"pp{i}")
                p = run(["pdftoppm", "-r", str(dpi), "-gray", "-png", "-f", str(i), "-l", str(i), "-singlefile", pdf, out], timeout=600)
                if p.returncode != 0 or p.stderr.strip():
                    record("FAIL", "poppler pdftoppm", f"стр. {i}", p.stderr[-200:])
                else:
                    measure_raster("poppler pdftoppm", f"стр. {i} растр", out + ".png", w, h, dpi)
    else:
        skip("poppler pdftoppm", "apt install poppler-utils")

    # Inkscape: импорт PDF (poppler внутри) и экспорт PNG.
    if which("inkscape"):
        with tempfile.TemporaryDirectory() as tmp:
            for i, w, h in pages:
                dpi = raster_dpi(w, h)
                png = os.path.join(tmp, f"ink{i}.png")
                p = run(["inkscape", pdf, f"--pdf-page={i}", "--export-type=png", f"--export-dpi={dpi}", "--export-background=white",
                         "--export-background-opacity=1", f"--export-filename={png}"], timeout=900)
                bad = [l for l in p.stderr.splitlines() if re.search(r"error|warning|critical", l, re.I) and "GtkRecentManager" not in l]
                if p.returncode != 0 or not os.path.exists(png) or bad:
                    record("FAIL", "Inkscape (PDF)", f"стр. {i} импорт", f"код {p.returncode}; {' | '.join(bad[:2]) or p.stderr[-150:]}")
                else:
                    measure_raster("Inkscape (PDF)", f"стр. {i} растр", png, w, h, dpi)
    else:
        skip("Inkscape (PDF)", "apt install inkscape")


# ---------------------------------------------------------------------------------------------
# SVG.
# ---------------------------------------------------------------------------------------------
def svg_tools(sheets):
    pick = one_per_format(sheets)
    for s in pick:
        try:
            root = ET.parse(s.svg).getroot()
        except (ET.ParseError, OSError) as e:
            record("FAIL", "SVG", f"{s.base} разбор XML", str(e))
            continue
        w_attr, h_attr = root.get("width", ""), root.get("height", "")
        ok = w_attr == f"{s.w:g}mm" and h_attr == f"{s.h:g}mm"
        if not ok:
            record("FAIL", "SVG", f"{s.base} width/height в мм", f"{w_attr} x {h_attr}, нужно {s.w:g}mm x {s.h:g}mm")
    for name, exe in (("rsvg-convert", "rsvg-convert"), ("Inkscape (SVG)", "inkscape")):
        if not which(exe):
            skip(name, "apt install librsvg2-bin" if exe == "rsvg-convert" else "apt install inkscape")
            continue
        with tempfile.TemporaryDirectory() as tmp:
            for s in pick:
                dpi = raster_dpi(s.w, s.h)
                png = os.path.join(tmp, s.base + ".png")
                if exe == "rsvg-convert":
                    p = run(["rsvg-convert", "-f", "png", "-d", str(dpi), "-p", str(dpi), "-b", "white", "-o", png, s.svg], timeout=600)
                    ver = run(["rsvg-convert", "--version"]).stdout.strip().split()[-1]
                    label = f"rsvg-convert {ver}"
                else:
                    p = run(["inkscape", s.svg, "--export-type=png", f"--export-dpi={dpi}", "--export-background=white",
                             "--export-background-opacity=1", f"--export-filename={png}"], timeout=900)
                    label = name
                bad = [l for l in p.stderr.splitlines() if re.search(r"error|warning|critical", l, re.I) and "GtkRecentManager" not in l]
                if p.returncode != 0 or not os.path.exists(png) or bad:
                    record("FAIL", label, f"{s.base} открытие без ошибок/предупреждений", f"код {p.returncode}; {' | '.join(bad[:2]) or p.stderr[-150:]}")
                else:
                    measure_raster(label, f"{s.base} растр", png, s.w, s.h, dpi)


def main():
    if len(sys.argv) < 2 or not os.path.isdir(sys.argv[1]):
        print(__doc__)
        return 2
    d = sys.argv[1]
    for mod in ("numpy", "PIL"):
        try:
            __import__(mod)
        except ImportError:
            print(f"нужен модуль {mod} (pip install numpy pillow)")
            return 77 if not REQUIRE else 1
    try:
        sheets = load_sheets(d)
    except ImportError:
        print("нужен ezdxf (pip install ezdxf) для чтения размеров листов")
        return 77 if not REQUIRE else 1
    pdf = os.path.join(d, "kit.pdf")
    if not sheets or not os.path.exists(pdf):
        print(f"в {d} нет файлов qa_export_sheets (DXF: {len(sheets)}, kit.pdf: {os.path.exists(pdf)})")
        return 1
    print(f"листов: {len(sheets)}; форматы: {sorted({s.fmt or 'нестандартный' for s in sheets})}")
    for fn in (lambda: dxf_ezdxf(sheets), lambda: dxf_ogr(sheets), lambda: dxf_inkscape_import(sheets), lambda: dxf_librecad(sheets),
               lambda: pdf_tools(pdf, sheets), lambda: svg_tools(sheets)):
        try:
            fn()
        except subprocess.TimeoutExpired as e:
            record("FAIL", "таймаут", str(e.cmd)[:80])
    n_ok = sum(1 for r in results if r[0] == "ok")
    n_fail = sum(1 for r in results if r[0] == "FAIL")
    n_skip = sum(1 for r in results if r[0] == "SKIP")
    print(f"\nитого: проверок {n_ok} ok, {n_fail} FAIL, {n_skip} SKIP")
    for r in results:
        if r[0] == "SKIP":
            print(f"  пропущено: {r[1]}: {r[3]}")
    if n_fail:
        return 1
    return 0 if n_ok else 77


if __name__ == "__main__":
    sys.exit(main())
