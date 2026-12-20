"""Независимая фикстура сплайнов для tests/dxf/test_dxf_reader_roundtrip.cpp (EzdxfSplines).

Запуск: python ezdxf_spline_fixture.py <выходной .dxf> <файл ожиданий>.
SPLINE пишет ezdxf (MIT); ожидания — точки кривых, которые строит сам ezdxf по прочитанному
файлу (Spline.construction_tool: BSpline по управляющим точкам или fit_points_to_cad_cv по
определяющим точкам), т. е. независимо от читателя bendcore.
Формат: на сплайн строка «SPLINE <слой> <число точек> u x y u x y …» (u — параметр в области
[U_p, U_count] кривой ezdxf) и строка «DENSE <n> x y …» — 400 точек для проверки ломаной.
"""
import math
import sys

import ezdxf
from ezdxf.math import closed_uniform_bspline

out_path, expect_path = sys.argv[1], sys.argv[2]

doc = ezdxf.new("R2018")
doc.units = ezdxf.units.MM
msp = doc.modelspace()

ctrl = [(0, 0), (10, 25), (30, 30), (45, 5), (60, 20), (80, 0)]

# 1. Зажатый кубический по управляющим точкам, неравномерные узлы.
s = msp.add_spline(dxfattribs={"layer": "CLAMPED"})
s.dxf.degree = 3
s.control_points = ctrl
s.knots = [0, 0, 0, 0, 0.2, 0.7, 1, 1, 1, 1]

# 2. Рациональный квадратичный (окружность R 10 из четырёх четвертей).
w = math.sqrt(0.5)
circle = [(10, 0), (10, 10), (0, 10), (-10, 10), (-10, 0), (-10, -10), (0, -10), (10, -10), (10, 0)]
s = msp.add_rational_spline(circle, [1, w, 1, w, 1, w, 1, w, 1], degree=2,
                            knots=[0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 4], dxfattribs={"layer": "NURBS"})

# 3. Незажатый равномерный кубический (open uniform без кратных концов).
s = msp.add_open_spline(ctrl, degree=3, knots=list(range(len(ctrl) + 4)), dxfattribs={"layer": "UNCLAMPED"})

# 4. Замкнутый периодический кубический.
s = msp.add_spline(dxfattribs={"layer": "PERIODIC"})
s.apply_construction_tool(closed_uniform_bspline([(0, 0), (40, -10), (60, 20), (30, 45), (-5, 30)], order=4))
s.closed = True  # флаги 1 и 2 (замкнутый, периодический)

# 5. По определяющим точкам без касательных (C'' = 0 на концах).
fit = [(0, 0), (12, 8), (25, 3), (40, 15), (55, -4), (70, 6)]
s = msp.add_spline(fit, degree=3, dxfattribs={"layer": "FIT"})

# 6. По определяющим точкам с касательными на концах.
s = msp.add_spline(fit, degree=3, dxfattribs={"layer": "FIT_TAN"})
s.dxf.start_tangent = (0, 1, 0)
s.dxf.end_tangent = (1, -1, 0)

# 7. Две определяющие точки с касательными; 8. три точки без касательных.
s = msp.add_spline([(0, 0), (20, 10)], degree=3, dxfattribs={"layer": "FIT2"})
s.dxf.start_tangent = (1, 0, 0)
s.dxf.end_tangent = (0, 1, 0)
msp.add_spline([(0, 0), (10, 10), (30, 0)], degree=3, dxfattribs={"layer": "FIT3"})

# 9. Квадратичный с внутренним кратным узлом (излом кривой).
s = msp.add_spline(dxfattribs={"layer": "DEG2"})
s.dxf.degree = 2
s.control_points = [(0, 0), (5, 10), (10, 0), (15, 10), (20, 0)]
s.knots = [0, 0, 0, 1, 1, 2, 2, 2]

doc.saveas(out_path)

rd = ezdxf.readfile(out_path)
lines = []
for e in rd.modelspace().query("SPLINE"):
    bs = e.construction_tool()
    kn = bs.knots()
    t0, t1 = kn[bs.degree], kn[bs.count]
    ts = [t0 + (t1 - t0) * i / 24 for i in range(25)]
    pts = list(bs.points(ts))
    lines.append(f"SPLINE {e.dxf.layer} {len(ts)} " +
                 " ".join(f"{t!r} {p.x!r} {p.y!r}" for t, p in zip(ts, pts)))
    dense = [t0 + (t1 - t0) * i / 399 for i in range(400)]
    lines.append("DENSE 400 " + " ".join(f"{p.x!r} {p.y!r}" for p in bs.points(dense)))
with open(expect_path, "w", encoding="ascii") as f:
    f.write("\n".join(lines) + "\n")
