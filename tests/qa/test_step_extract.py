#!/usr/bin/env python3
"""Самопроверка независимого разбора STEP (tests/corpus/external/step_extract.py).

1. Синтетический файл с известными ответами: сборка из двух вхождений детали, единицы дюймы,
   поворот на 90 градусов вокруг Z, validation properties в дюймах (объём, площадь, центр масс).
   Ожидаемые числа получены вручную из определения единиц и матриц, не из кода разбора.
2. Соответствие corpus.json свежему разбору файлов корпуса, которые есть локально
   (в git или в кэше fetch.py): манифест не устаревает относительно извлечения.
Запуск: python3 -I tests/qa/test_step_extract.py
"""
import json
import math
import os
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXT = os.path.join(ROOT, "tests", "corpus", "external")
sys.path.insert(0, EXT)
import step_extract as se  # noqa: E402

SYNTH = """ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('test'),'2;1');
FILE_NAME('s.stp','2020-01-01T00:00:00',(''),(''),'PREPROC 1.0','ORIGSYS 2.0','');
FILE_SCHEMA(('AUTOMOTIVE_DESIGN { 1 0 10303 214 1 1 1 1 }'));
ENDSEC;
DATA;
/* единицы: дюйм = 25.4 мм */
#1=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));
#2=LENGTH_MEASURE_WITH_UNIT(LENGTH_MEASURE(25.4),#1);
#3=(CONVERSION_BASED_UNIT('INCH',#2)LENGTH_UNIT()NAMED_UNIT(*));
#4=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNIT_ASSIGNED_CONTEXT((#3))REPRESENTATION_CONTEXT('c','3'));
#10=PRODUCT('PART','PART','',(#11));
#11=PRODUCT_CONTEXT('',#12,'mechanical');
#12=APPLICATION_CONTEXT('x');
#13=PRODUCT_DEFINITION_FORMATION('1','',#10);
#14=PRODUCT_DEFINITION('d','',#13,#15);
#15=PRODUCT_DEFINITION_CONTEXT('',#12,'design');
#20=PRODUCT('ASM','ASM','',(#11));
#21=PRODUCT_DEFINITION_FORMATION('1','',#20);
#22=PRODUCT_DEFINITION('d','',#21,#15);
#30=NEXT_ASSEMBLY_USAGE_OCCURRENCE('1','first','',#22,#14,$);
#31=NEXT_ASSEMBLY_USAGE_OCCURRENCE('2','second','',#22,#14,'R1');
#40=PRODUCT_DEFINITION_SHAPE('','',#14);
#41=PRODUCT_DEFINITION_SHAPE('','',#22);
#42=SHAPE_REPRESENTATION('',(#50),#4);
#43=SHAPE_REPRESENTATION('',(#51),#4);
#44=SHAPE_DEFINITION_REPRESENTATION(#40,#42);
#45=SHAPE_DEFINITION_REPRESENTATION(#41,#43);
#50=AXIS2_PLACEMENT_3D('',#52,$,$);
#51=AXIS2_PLACEMENT_3D('',#53,$,$);
#52=CARTESIAN_POINT('',(0.,0.,0.));
#53=CARTESIAN_POINT('',(0.,0.,0.));
/* вхождение 1: перенос (2, 0, 0) дюйма; вхождение 2: поворот 90 градусов вокруг Z и перенос (0, 1, 0) */
#60=AXIS2_PLACEMENT_3D('',#61,#62,#63);
#61=CARTESIAN_POINT('',(2.,0.,0.));
#62=DIRECTION('',(0.,0.,1.));
#63=DIRECTION('',(1.,0.,0.));
#64=AXIS2_PLACEMENT_3D('',#65,#62,#66);
#65=CARTESIAN_POINT('',(0.,1.,0.));
#66=DIRECTION('',(0.,1.,0.));
#70=ITEM_DEFINED_TRANSFORMATION('','',#50,#60);
#71=ITEM_DEFINED_TRANSFORMATION('','',#50,#64);
#72=(REPRESENTATION_RELATIONSHIP('','',#42,#43)REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION(#70)SHAPE_REPRESENTATION_RELATIONSHIP());
#73=(REPRESENTATION_RELATIONSHIP('','',#43,#42)REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION(#71)SHAPE_REPRESENTATION_RELATIONSHIP());
#74=PRODUCT_DEFINITION_SHAPE('','',#30);
#75=PRODUCT_DEFINITION_SHAPE('','',#31);
#76=CONTEXT_DEPENDENT_SHAPE_REPRESENTATION(#72,#74);
#77=CONTEXT_DEPENDENT_SHAPE_REPRESENTATION(#73,#75);
/* свойства детали: 10 дюйм^3, 5 дюйм^2, центр (1, 2, 3) дюйма */
#80=PROPERTY_DEFINITION('geometric validation property','volume of PART',#40);
#81=PROPERTY_DEFINITION_REPRESENTATION(#80,#82);
#82=REPRESENTATION('volume',(#83),#4);
#83=MEASURE_REPRESENTATION_ITEM('volume measure',VOLUME_MEASURE(10.),#84);
#84=VOLUME_UNIT((#85));
#85=DERIVED_UNIT_ELEMENT(#3,3.);
#90=PROPERTY_DEFINITION('geometric validation property','area of PART',#40);
#91=PROPERTY_DEFINITION_REPRESENTATION(#90,#92);
#92=REPRESENTATION('surface area',(#93),#4);
#93=MEASURE_REPRESENTATION_ITEM('surface area measure',AREA_MEASURE(5.),#94);
#94=AREA_UNIT((#95));
#95=DERIVED_UNIT_ELEMENT(#3,2.);
#100=PROPERTY_DEFINITION('geometric validation property','centroid of PART',#40);
#101=PROPERTY_DEFINITION_REPRESENTATION(#100,#102);
#102=REPRESENTATION('centroid',(#103),#4);
#103=CARTESIAN_POINT('centre point',(1.,2.,3.));
ENDSEC;
END-ISO-10303-21;
"""

failures = 0


def check(cond, msg):
    global failures
    if not cond:
        failures += 1
        print("FAIL:", msg)


def near(a, b, tol=1e-9):
    return abs(a - b) <= tol * max(1.0, abs(b))


def synthetic():
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "s.stp")
        with open(p, "w") as f:
            f.write(SYNTH)
        r = se.extract(p)
    check(r["header"]["originating_system"] == "ORIGSYS 2.0", "originating_system")
    check(r["roots"] == ["ASM"], "roots %r" % r["roots"])
    check(len(r["nauo"]) == 2, "two NAUO")
    n1 = next(n for n in r["nauo"] if n["id"] == "1")
    n2 = next(n for n in r["nauo"] if n["id"] == "2")
    check(n1["parent"] == "ASM" and n1["child"] == "PART", "parent/child")
    check(n2["reference_designator"] == "R1" and n1["reference_designator"] == "", "reference designator")
    # вхождение 1: P = A_parent * A_child^-1, A_child = единица, A_parent = перенос (2,0,0) дюйма = 50.8 мм
    loc = n1["location_mm"]
    check(near(loc[0][3], 50.8) and near(loc[1][3], 0.0) and near(loc[2][3], 0.0), "translation 1 %r" % loc)
    check(all(near(loc[i][j], 1.0 if i == j else 0.0) for i in range(3) for j in range(3)), "rotation 1")
    # вхождение 2: связь записана в обратном порядке (потомок во втором представлении):
    # P = A_item1 * A_item2^-1 при item2 = поворот 90 градусов вокруг Z (x = (0,1,0)... ) и перенос (0,1,0)
    loc2 = n2["location_mm"]
    # A2: z=(0,0,1), x по ref (0,1,0), y = z x x = (-1,0,0); столбцы x,y,z = (0,1,0),(-1,0,0),(0,0,1), o=(0,25.4,0)
    # P = A1 * A2^-1; A1 = единица (item1 = #50) -> P = A2^-1: R^T, t = -R^T o = (-25.4*1, 0, 0) в строках
    check(near(loc2[0][0], 0.0) and near(loc2[0][1], 1.0) and near(loc2[1][0], -1.0), "rotation 2 %r" % loc2)
    check(near(loc2[0][3], -25.4) and near(loc2[1][3], 0.0), "translation 2 %r" % loc2)
    v = {x["kind"]: x for x in r["validation"]}
    check(near(v["volume"]["value_mm"], 10 * 25.4 ** 3), "volume mm3 %r" % v["volume"]["value_mm"])
    check(near(v["area"]["value_mm"], 5 * 25.4 ** 2), "area mm2")
    check(all(near(a, b) for a, b in zip(v["centroid"]["value_mm"], [25.4, 50.8, 76.2])), "centroid mm")
    check(v["volume"]["product"] == "PART" and v["volume"]["scope"] == "product", "validation scope")


def manifest():
    corpus = json.load(open(os.path.join(EXT, "corpus.json"), encoding="utf-8"))
    cache = os.environ.get("BENDCORE_CORPUS_CACHE") or os.path.join(
        os.path.expanduser("~"), ".cache", "bendcore-corpus")
    n = 0
    for f in corpus["files"]:
        p = os.path.join(EXT, "files", f["group"], f["member"])
        if not os.path.isfile(p):
            p = os.path.join(cache, f["group"], f["member"])
        if not os.path.isfile(p):
            continue
        n += 1
        fresh = json.loads(json.dumps(se.extract(p)))
        check(fresh == f["extract"], "corpus.json устарел для %s: перезапустите fetch.py update" % f["id"])
    check(n > 0, "нет ни одного локального файла корпуса")
    print("manifest: сверено файлов %d" % n)


if __name__ == "__main__":
    synthetic()
    manifest()
    print("failures:", failures)
    sys.exit(1 if failures else 0)
