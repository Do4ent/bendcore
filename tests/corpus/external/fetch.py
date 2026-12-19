#!/usr/bin/env python3
"""Загрузка и проверка внешнего корпуса STEP (tests/corpus/external, docs/qa/CORPUS_EXTERNAL.md).

Файлы корпуса сторонних CAD делятся на два класса (поле `committed` в corpus.json):
  * committed  — лицензия разрешает распространение и файл невелик: лежит в
                 tests/corpus/external/files/<группа>/<файл> и проверяется по SHA-256;
  * fetched    — лицензия не подтверждена или файл велик: не хранится в git, скачивается по
                 закреплённому адресу (архив с SHA-256 или git-коммит + путь) в кэш вне
                 репозитория и проверяется по SHA-256 из corpus.json.

Кэш: $BENDCORE_CORPUS_CACHE или ~/.cache/bendcore-corpus.

Команды:
    fetch.py sync [--best-effort] [--only ГРУППА]...   скачать недостающие файлы в кэш и проверить
                                                      SHA-256 всех файлов; без сети с
                                                      --best-effort выходит с кодом 0 и печатает,
                                                      чего не хватает (тесты тогда пропускаются
                                                      с причиной)
    fetch.py verify                                   проверить SHA-256 имеющихся файлов, без сети
    fetch.py update                                   (сопровождающий) заново скачать всё по
                                                      sources.json, посчитать SHA-256, размеры,
                                                      систему-источник, эталонные данные
                                                      (step_extract.py) и переписать corpus.json;
                                                      пригодные файлы копируются в files/
    fetch.py path ID                                  печатает локальный путь файла
Коды выхода: 0 — всё на месте; 1 — ошибка или несовпадение SHA-256; 2 — файлов не хватает
(нет сети) без --best-effort.
"""
import hashlib
import json
import os
import shutil
import sys
import urllib.parse
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import step_extract  # noqa: E402

SOURCES = os.path.join(HERE, "sources.json")
CORPUS = os.path.join(HERE, "corpus.json")
FILES = os.path.join(HERE, "files")


def cache_dir():
    d = os.environ.get("BENDCORE_CORPUS_CACHE") or os.path.join(
        os.path.expanduser("~"), ".cache", "bendcore-corpus")
    return d


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def download(url, dest):
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": "corpus-fetch/1"})
    with urllib.request.urlopen(req, timeout=120) as r, open(dest + ".part", "wb") as out:
        shutil.copyfileobj(r, out)
    os.replace(dest + ".part", dest)


def raw_url(group, member):
    return "https://raw.githubusercontent.com/%s/%s/%s%s" % (
        group["repo"], group["commit"], group["base"], urllib.parse.quote(member))


def local_path(group_id, member, cache):
    p = os.path.join(FILES, group_id, member)
    if os.path.isfile(p):
        return p
    return os.path.join(cache, group_id, member)


def get_zip(group, cache):
    z = os.path.join(cache, "_zips", group["id"] + ".zip")
    if not (os.path.isfile(z) and sha256_of(z) == group["zip_sha256"]):
        download(group["url"], z)
    got = sha256_of(z)
    if got != group["zip_sha256"]:
        os.remove(z)
        raise RuntimeError("архив %s: SHA-256 %s, ожидался %s" % (group["id"], got, group["zip_sha256"]))
    return z


def fetch_missing(groups, files, cache, only):
    """Скачивает файлы, которых нет локально. Возвращает список (id, причина) недоступных."""
    missing = []
    by_group = {}
    for f in files:
        if only and f["group"] not in only:
            continue
        p = local_path(f["group"], f["member"], cache)
        if os.path.isfile(p) and sha256_of(p) == f["sha256"]:
            continue
        by_group.setdefault(f["group"], []).append(f)
    for gid, fl in by_group.items():
        g = groups[gid]
        try:
            if g["kind"] == "zip":
                z = zipfile.ZipFile(get_zip(g, cache))
                for f in fl:
                    dst = os.path.join(cache, gid, f["member"])
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    with z.open(g["strip_prefix"] + f["member"]) as src, open(dst, "wb") as out:
                        shutil.copyfileobj(src, out)
            else:
                for f in fl:
                    download(raw_url(g, f["member"]), os.path.join(cache, gid, f["member"]))
        except Exception as e:  # сеть, прокси, архив
            for f in fl:
                missing.append((f["id"], "%s: %s" % (type(e).__name__, e)))
    return missing


def load_corpus():
    with open(CORPUS, encoding="utf-8") as fh:
        return json.load(fh)


def cmd_sync(args):
    best = "--best-effort" in args
    only = [args[i + 1] for i, a in enumerate(args) if a == "--only" and i + 1 < len(args)]
    c = load_corpus()
    cache = cache_dir()
    missing = fetch_missing(c["groups"], c["files"], cache, only)
    bad = []
    n_ok = 0
    for f in c["files"]:
        if only and f["group"] not in only:
            continue
        p = local_path(f["group"], f["member"], cache)
        if not os.path.isfile(p):
            continue
        if sha256_of(p) != f["sha256"]:
            bad.append(f["id"])
        else:
            n_ok += 1
    for i in bad:
        print("SHA-256 НЕ СОВПАДАЕТ: %s" % i)
    reasons = sorted({r for _, r in missing})
    for r in reasons:
        print("НЕДОСТУПНО: %s" % r)
    print("corpus: проверено %d, недоступно %d, повреждено %d, кэш %s" % (
        n_ok, len(missing), len(bad), cache))
    if bad:
        return 1
    if missing:
        return 0 if best else 2
    return 0


def cmd_verify(_args):
    c = load_corpus()
    cache = cache_dir()
    bad = 0
    absent = 0
    for f in c["files"]:
        p = local_path(f["group"], f["member"], cache)
        if not os.path.isfile(p):
            absent += 1
        elif sha256_of(p) != f["sha256"]:
            print("SHA-256 НЕ СОВПАДАЕТ: %s" % f["id"])
            bad += 1
    print("verify: файлов %d, отсутствует %d, повреждено %d" % (len(c["files"]), absent, bad))
    return 1 if bad else 0


def detect_system(header, default):
    """Система-источник по полям FILE_NAME: сначала originating_system, затем preprocessor_version."""
    rules = [("catia", "CATIA V5"), ("pro/engineer", "Pro/ENGINEER (Creo)"), ("creo", "Creo"),
             ("i-deas", "I-DEAS"), ("cocreate", "CoCreate Modeling"), ("freecad", "FreeCAD"),
             ("solidworks", "SolidWorks"), ("autodesk inventor", "Autodesk Inventor"),
             ("autodesk translation", "Autodesk (облачный транслятор)"),
             ("euclid", "Euclid (Matra Datavision)"), ("siemens", "Siemens NX"),
             ("unigraphics", "Siemens NX"), ("open cascade", "Open CASCADE (Datakit)")]
    for field in ("originating_system", "preprocessor_version"):
        t = header.get(field, "").lower()
        for key, name in rules:
            if key in t:
                return name, "заголовок файла, " + field
    if header.get("originating_system", "").strip().upper() == "UG":
        return "Siemens NX (Unigraphics)", "заголовок файла (UG, Theorem Solutions)"
    return default, "группа источников (в заголовке файла системы нет)"


def cmd_update(_args):
    src = json.load(open(SOURCES, encoding="utf-8"))
    cache = cache_dir()
    groups = {}
    files = []
    for g in src["groups"]:
        gd = {k: v for k, v in g.items() if k != "members"}
        groups[g["id"]] = gd
        lic = src["licenses"][g["license"]]
        for m in g["members"]:
            p = os.path.join(cache, g["id"], m)
            if not os.path.isfile(p):
                if g["kind"] == "zip":
                    z = zipfile.ZipFile(get_zip(g, cache))
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    with z.open(g["strip_prefix"] + m) as s, open(p, "wb") as out:
                        shutil.copyfileobj(s, out)
                else:
                    download(raw_url(g, m), p)
            size = os.path.getsize(p)
            commit = lic["redistribute"] and size <= g.get("commit_max_bytes", 0)
            if commit:
                dst = os.path.join(FILES, g["id"], m)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(p, dst)
            ex = step_extract.extract(p)
            system, basis = detect_system(ex["header"], g.get("system", "не указана"))
            files.append({"id": g["id"] + "/" + m, "group": g["id"], "member": m,
                          "sha256": sha256_of(p), "size": size, "committed": bool(commit),
                          "system": system, "system_basis": basis, "extract": ex})
    out = {"version": 1, "licenses": src["licenses"], "groups": groups, "files": files}
    with open(CORPUS, "w", encoding="utf-8") as fh:
        json.dump(out, fh, indent=1, ensure_ascii=False)
        fh.write("\n")
    print("corpus.json: %d файлов, из них в git %d" % (len(files), sum(f["committed"] for f in files)))
    return 0


def cmd_path(args):
    c = load_corpus()
    for f in c["files"]:
        if f["id"] == args[0]:
            print(local_path(f["group"], f["member"], cache_dir()))
            return 0
    return 1


def main(argv):
    if len(argv) < 2 or argv[1] not in ("sync", "verify", "update", "path"):
        print(__doc__)
        return 1
    return {"sync": cmd_sync, "verify": cmd_verify, "update": cmd_update, "path": cmd_path}[argv[1]](argv[2:])


if __name__ == "__main__":
    sys.exit(main(sys.argv))
