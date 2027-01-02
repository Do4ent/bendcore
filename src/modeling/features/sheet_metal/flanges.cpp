// Базовый фланец, фланец по ребру, контурный фланец, подгибка (docs/modeling/SHEET_METAL.md).
// Сечение листа с гибами строится в плоскости: сторона A — ломаная со скруглениями радиуса
// стороны A, сторона B — эквидистанта на толщину; сечение выдавливается (BRepPrimAPI_MakePrism).
// Гиб фланца по ребру — тело вращения прямоугольника торца (BRepPrimAPI_MakeRevol).

#include "sheet_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeHalfSpace.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Tool.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GC_MakeSegment.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace sheet;

namespace {

using R = Result<FeatureResult>;

// Сечение листа: замкнутый контур и роли его рёбер.
struct Section {
    TopoDS_Face face;
    std::vector<std::pair<TopoDS_Edge, std::string>> roles;
    double firstSetback = 0.0;  // отступ первой точки касания от вершины (startAtTangent)
};

TopoDS_Edge segment(const gp_Pnt& a, const gp_Pnt& b) { return BRepBuilderAPI_MakeEdge(GC_MakeSegment(a, b).Value()).Edge(); }
TopoDS_Edge arc(const gp_Pnt& a, const gp_Pnt& m, const gp_Pnt& b) {
    return BRepBuilderAPI_MakeEdge(GC_MakeArcOfCircle(a, m, b).Value()).Edge();
}

// Ломаная pts (в плоскости с нормалью normal) → сечение листа толщины t: сторона A — ломаная со
// скруглениями, материал слева (side = +1) или справа (−1) от направления обхода.
// R — внутренний радиус гибов. skipFirst: первая стенка (до первого гиба) не строится, сечение
// начинается в точке касания первого гиба (продолжение существующей стенки).
Result<Section> buildSection(std::vector<gp_Pnt> pts, const gp_Dir& normal, double side, double R, double t, bool skipFirst) {
    using RS = Result<Section>;
    // Удаление совпадающих и коллинеарных точек.
    std::vector<gp_Pnt> p;
    for (const auto& q : pts)
        if (p.empty() || p.back().Distance(q) > 1e-9) p.push_back(q);
    for (std::size_t i = 1; i + 1 < p.size();) {
        const gp_Vec a(p[i - 1], p[i]), b(p[i], p[i + 1]);
        if (a.Crossed(b).Magnitude() <= 1e-12 * a.Magnitude() * b.Magnitude() && a.Dot(b) > 0) p.erase(p.begin() + long(i));
        else ++i;
    }
    if (p.size() < 2) return RS::failure(ErrorCode::InvalidInput, "profile needs at least one segment");
    const std::size_t n = p.size();
    struct Corner {
        gp_Pnt t1, t2, b1, b2, c;
        double rA = 0, rB = 0;
    };
    std::vector<Corner> corners(n);
    auto dir = [&](std::size_t i) { return gp_Dir(gp_Vec(p[i], p[i + 1])); };
    auto left = [&](const gp_Dir& d) { return gp_Dir(gp_Vec(normal).Crossed(gp_Vec(d))); };
    for (std::size_t i = 1; i + 1 < n; ++i) {
        const gp_Dir d1 = dir(i - 1), d2 = dir(i);
        const double cross = gp_Vec(d1).Crossed(gp_Vec(d2)).Dot(gp_Vec(normal));
        if (std::abs(cross) < 1e-12 && gp_Vec(d1).Dot(gp_Vec(d2)) < 0)
            return RS::failure(ErrorCode::InvalidInput, "profile turns back on itself (180° corner): use a hem");
        const double turn = cross > 0 ? 1.0 : -1.0;
        const double alpha = std::acos(std::clamp(gp_Vec(d1).Dot(gp_Vec(d2)), -1.0, 1.0));
        Corner& c = corners[i];
        const bool materialInside = side == turn;
        c.rA = materialInside ? R + t : R;
        c.rB = materialInside ? R : R + t;
        if (c.rB < 1e-6 || c.rA < 1e-6) return RS::failure(ErrorCode::InvalidInput, "profile bends need a radius > 0");
        const double sb = c.rA * std::tan(alpha / 2);
        c.t1 = p[i].Translated(gp_Vec(d1) * -sb);
        c.t2 = p[i].Translated(gp_Vec(d2) * sb);
        const gp_Dir bis(gp_Vec(d2) - gp_Vec(d1));
        c.c = p[i].Translated(gp_Vec(bis) * (c.rA / std::cos(alpha / 2)));
        c.b1 = c.t1.Translated(gp_Vec(left(d1)) * (side * t));
        c.b2 = c.t2.Translated(gp_Vec(left(d2)) * (side * t));
    }
    // Стенки: начало/конец каждой по стороне A.
    std::vector<gp_Pnt> wa(n - 1), wb(n - 1), wbA(n - 1), wbB(n - 1);
    for (std::size_t k = 0; k + 1 < n; ++k) {
        const gp_Dir d = dir(k);
        const gp_Vec off = gp_Vec(left(d)) * (side * t);
        wa[k] = k == 0 ? p[0] : corners[k].t2;
        wb[k] = k + 2 == n ? p[n - 1] : corners[k + 1].t1;
        wbA[k] = wa[k].Translated(off);
        wbB[k] = wb[k].Translated(off);
        const double len = gp_Vec(wa[k], wb[k]).Dot(gp_Vec(d));
        const bool skipped = skipFirst && k == 0;
        if (len < (skipped ? -1e-9 : 1e-6))
            return RS::failure(ErrorCode::InvalidInput, "profile segment " + std::to_string(k + 1) + " is shorter than the bend setbacks");
    }
    Section s;
    std::vector<std::pair<TopoDS_Edge, std::string>> fwd, back;
    const std::size_t k0 = skipFirst && n > 2 ? 1 : 0;
    if (skipFirst && n > 2) s.firstSetback = corners[1].t1.Distance(p[1]);
    for (std::size_t k = k0; k + 1 < n; ++k) {
        if (k >= 1) {
            const Corner& c = corners[k];
            const gp_Vec ma = gp_Vec(c.c, c.t1).Normalized() + gp_Vec(c.c, c.t2).Normalized();
            const gp_Pnt mA = c.c.Translated(ma.Normalized() * c.rA), mB = c.c.Translated(ma.Normalized() * c.rB);
            fwd.push_back({arc(c.t1, mA, c.t2), "G" + std::to_string(k) + ".A"});
            back.push_back({arc(c.b1, mB, c.b2), "G" + std::to_string(k) + ".B"});
        }
        if (wa[k].Distance(wb[k]) > 1e-9) {
            fwd.push_back({segment(wa[k], wb[k]), "W" + std::to_string(k + 1) + ".A"});
            back.push_back({segment(wbA[k], wbB[k]), "W" + std::to_string(k + 1) + ".B"});
        }
    }
    const gp_Pnt startA = k0 == 1 ? corners[1].t1 : wa[0];
    const gp_Pnt startB = k0 == 1 ? corners[1].b1 : wbA[0];
    const gp_Pnt endA = wb[n - 2], endB = wbB[n - 2];
    BRepBuilderAPI_MakeWire mw;
    // Рёбра в контуре могут быть копиями (общие вершины): роль — у ребра, которое вошло в контур.
    auto add = [&](const TopoDS_Edge& e, const std::string& role) {
        mw.Add(e);
        if (mw.IsDone()) s.roles.push_back({mw.Edge(), role});
    };
    for (auto& e : fwd) add(e.first, e.second);
    add(segment(endA, endB), "Cap.End");
    for (auto it = back.rbegin(); it != back.rend(); ++it) add(it->first, it->second);
    add(segment(startB, startA), "Cap.Start");
    if (!mw.IsDone()) return RS::failure(ErrorCode::OperationFailed, "sheet section contour is not closed");
    BRepBuilderAPI_MakeFace mf(mw.Wire(), Standard_True);
    if (!mf.IsDone()) return RS::failure(ErrorCode::OperationFailed, "sheet section face not built");
    s.face = mf.Face();
    return s;
}

// Призма сечения с ролями боковых граней.
Result<FeatureResult> extrudeSection(const Section& s, const gp_Vec& along) {
    BRepPrimAPI_MakePrism prism(s.face, along);
    if (!prism.IsDone()) return Error{ErrorCode::OperationFailed, "sheet section extrusion failed"};
    FeatureResult r;
    r.shape = prism.Shape();
    r.history = detail::newHistory();
    for (const auto& [e, role] : s.roles) {
        for (const TopoDS_Shape& g : prism.Generated(e))
            if (g.ShapeType() == TopAbs_FACE) r.roles.push_back({g, role});
    }
    r.roles.push_back({prism.FirstShape(), "Start"});
    r.roles.push_back({prism.LastShape(), "End"});
    return r;
}

// Грани ребра: лицевая плоская грань листа S и торец T.
struct EdgeFrame {
    TopoDS_Face sheetFace, endFace;
    gp_Dir nS, nT, along;
    gp_Pnt a, b;  // концы ребра, along — от a к b
    double length = 0.0;
};

double rayThickness(const TopoDS_Shape& body, const TopoDS_Face& f) {
    auto ip = interiorPoint(f);
    if (!ip) return 1e300;
    IntCurvesFace_ShapeIntersector inter;
    inter.Load(body, 1e-7);
    inter.Perform(gp_Lin(ip->point, ip->normal.Reversed()), 1e-6, 1e9);
    double best = 1e300;
    for (int i = 1; i <= inter.NbPnt(); ++i)
        if (!inter.Face(i).IsSame(f)) best = std::min(best, inter.WParameter(i));
    return best;
}

Result<EdgeFrame> edgeFrame(const TopoDS_Shape& body, const TopoDS_Shape& edgeShape, double t) {
    using RE = Result<EdgeFrame>;
    if (edgeShape.IsNull() || edgeShape.ShapeType() != TopAbs_EDGE) return RE::failure(ErrorCode::InvalidInput, "flange reference must be an edge");
    const TopoDS_Edge edge = TopoDS::Edge(edgeShape);
    BRepAdaptor_Curve c(edge);
    if (c.GetType() != GeomAbs_Line) return RE::failure(ErrorCode::InvalidInput, "flange edge must be straight");
    TopTools_IndexedDataMapOfShapeListOfShape ef;
    TopExp::MapShapesAndAncestors(body, TopAbs_EDGE, TopAbs_FACE, ef);
    const int idx = ef.FindIndex(edge);
    if (idx == 0) return RE::failure(ErrorCode::InvalidInput, "flange edge is not an edge of the body");
    std::vector<TopoDS_Face> faces;
    for (const auto& f : ef(idx)) faces.push_back(TopoDS::Face(f));
    if (faces.size() != 2) return RE::failure(ErrorCode::InvalidInput, "flange edge must border exactly two faces");
    for (const auto& f : faces)
        if (BRepAdaptor_Surface(f, false).GetType() != GeomAbs_Plane)
            return RE::failure(ErrorCode::InvalidInput, "flange edge must lie between a flat sheet face and a flat end face");
    EdgeFrame fr;
    const double d0 = rayThickness(body, faces[0]), d1 = rayThickness(body, faces[1]);
    const bool s0 = std::abs(d0 - t) < 1e-5 * std::max(1.0, t), s1 = std::abs(d1 - t) < 1e-5 * std::max(1.0, t);
    if (!s0 && !s1) return RE::failure(ErrorCode::InvalidInput, "neither face of the flange edge is a sheet face of thickness " + num(t));
    int si = s0 && s1 ? (areaOf(faces[0]) >= areaOf(faces[1]) ? 0 : 1) : (s0 ? 0 : 1);
    fr.sheetFace = faces[si];
    fr.endFace = faces[1 - si];
    auto ps = interiorPoint(fr.sheetFace), pt = interiorPoint(fr.endFace);
    if (!ps || !pt) return RE::failure(ErrorCode::InvalidInput, "flange faces have no interior point");
    fr.nS = ps->normal;
    fr.nT = pt->normal;
    if (std::abs(fr.nS.Dot(fr.nT)) > 1e-6) return RE::failure(ErrorCode::InvalidInput, "the end face at the flange edge is not perpendicular to the sheet");
    TopoDS_Vertex va, vb;
    TopExp::Vertices(edge, va, vb);
    fr.a = BRep_Tool::Pnt(va);
    fr.b = BRep_Tool::Pnt(vb);
    fr.length = fr.a.Distance(fr.b);
    if (fr.length < 1e-6) return RE::failure(ErrorCode::InvalidInput, "flange edge has zero length");
    fr.along = gp_Dir(gp_Vec(fr.a, fr.b));
    return fr;
}

// Призма прямоугольника в локальной системе (x — nT, y — b, z — along).
TopoDS_Shape localBox(const gp_Pnt& o, const gp_Dir& x, const gp_Dir& y, const gp_Dir& z, double x0, double x1, double y0,
                      double y1, double z0, double z1) {
    auto at = [&](double u, double v, double w) {
        return o.Translated(gp_Vec(x) * u + gp_Vec(y) * v + gp_Vec(z) * w);
    };
    BRepBuilderAPI_MakePolygon poly(at(x0, y0, z0), at(x1, y0, z0), at(x1, y1, z0), at(x0, y1, z0), Standard_True);
    BRepBuilderAPI_MakeFace f(poly.Wire(), Standard_True);
    return BRepPrimAPI_MakePrism(f.Face(), gp_Vec(z) * (z1 - z0)).Shape();
}

// Разгрузка гиба у конца фланца: паз шириной w, глубиной depth от торца (x ∈ [−depth, 0]),
// вдоль ребра [z0, z1]; скруглённая — со скруглением конца радиусом w/2.
TopoDS_Shape reliefTool(const gp_Pnt& o, const gp_Dir& x, const gp_Dir& y, const gp_Dir& z, double yLo, double yHi,
                        double depth, double z0, double z1, BendReliefType type) {
    const double w = z1 - z0;
    const double margin = 0.5 * (yHi - yLo);
    if (type == BendReliefType::Obround) {
        const double r = w / 2;
        TopoDS_Shape box = localBox(o, x, y, z, -(depth - r), 1.0, yLo - margin, yHi + margin, z0, z1);
        const gp_Pnt c = o.Translated(gp_Vec(x) * -(depth - r) + gp_Vec(y) * (yLo - margin) + gp_Vec(z) * (z0 + r));
        TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(c, y), r, (yHi - yLo) + 2 * margin).Shape();
        auto f = fuseAll({box, cyl});
        return f ? f.value().shape : box;
    }
    return localBox(o, x, y, z, -depth, 1.0, yLo - margin, yHi + margin, z0, z1);
}

struct AttachSpec {
    double t = 1.0;
    double R = 1.0;
    double angle = M_PI / 2;
    double setback = 0.0;    // δ — укорочение стенки
    double straight = 0.0;   // длина прямой части (0 — без неё)
    double offsetStart = 0.0, offsetEnd = 0.0;
    bool flip = false;
    BendReliefType relief = BendReliefType::Rectangular;
    double reliefWidth = 0.0, reliefDepth = 0.0;
    std::string prefix = "";  // префикс ролей
};

// Гиб и прямая часть по ребру (общая часть фланца по ребру и подгибки).
Result<FeatureResult> attachBend(const TopoDS_Shape& body, const TopoDS_Shape& edgeShape, const AttachSpec& a) {
    auto frr = edgeFrame(body, edgeShape, a.t);
    if (!frr) return frr.error();
    const EdgeFrame& fr = frr.value();
    const double w0 = a.offsetStart, w1 = fr.length - a.offsetEnd;
    if (!(w1 - w0 > 1e-6)) return R::failure(ErrorCode::InvalidInput, "flange offsets leave no width on the edge");
    const gp_Dir X = fr.nT;
    const gp_Dir Y = a.flip ? fr.nS.Reversed() : fr.nS;  // сторона гиба
    const gp_Dir Z = fr.along;
    const gp_Pnt O = fr.a;
    const double y0 = a.flip ? 0.0 : -a.t;  // материал y ∈ [y0, y0 + t]
    const double yIn = y0 + a.t;
    auto P = [&](double x, double y, double z) { return O.Translated(gp_Vec(X) * x + gp_Vec(Y) * y + gp_Vec(Z) * z); };
    const double xc = -a.setback;
    std::vector<std::string> warnings;
    try {
        // Укорочение стенки и разгрузки.
        TopoDS_Shape target = body;
        History hist = detail::newHistory();
        std::vector<TopoDS_Shape> cutters;
        if (a.setback > 1e-9) {
            cutters.push_back(localBox(O, X, Y, Z, xc, 1.0, y0 - 0.1 * a.t, yIn + 0.1 * a.t, w0, w1));
            const bool partialStart = w0 > 1e-9, partialEnd = w1 < fr.length - 1e-9;
            if (a.relief != BendReliefType::Tear && (partialStart || partialEnd)) {
                const double rw = a.reliefWidth > 0 ? a.reliefWidth : a.t;
                const double depth = a.setback + (a.reliefDepth > 0 ? a.reliefDepth : 0.5 * a.t);
                if (partialStart) cutters.push_back(reliefTool(O, X, Y, Z, y0, yIn, depth, std::max(0.0, w0 - rw), w0, a.relief));
                if (partialEnd) cutters.push_back(reliefTool(O, X, Y, Z, y0, yIn, depth, w1, std::min(fr.length, w1 + rw), a.relief));
            }
            for (const auto& c : cutters) {
                auto step = detail::booleanWithHistory(kernel::BooleanType::Cut, {target}, {c}, true, false);
                if (!step) return R::failure(step.error().code, "flange: trimming the wall failed: " + step.error().message);
                detail::mergeInto(hist, step.value().history);
                target = step.value().shape;
            }
        }
        // Гиб: вращение прямоугольника торца вокруг оси гиба.
        BRepBuilderAPI_MakePolygon poly(P(xc, y0, w0), P(xc, yIn, w0), P(xc, yIn, w1), P(xc, y0, w1), Standard_True);
        // Рёбра торца: внутреннее (y = yIn), наружное (y = y0), стороны.
        TopoDS_Face section = BRepBuilderAPI_MakeFace(poly.Wire(), Standard_True).Face();
        const gp_Pnt axisPoint = P(xc, yIn + a.R, 0.0);
        const gp_Dir axisDir(gp_Vec(X).Crossed(gp_Vec(Y)));
        BRepPrimAPI_MakeRevol revol(section, gp_Ax1(axisPoint, axisDir), a.angle);
        if (!revol.IsDone()) return R::failure(ErrorCode::OperationFailed, "bend body not built");
        FeatureResult out;
        std::vector<TopoDS_Shape> tools{revol.Shape()};
        auto roleOfEdge = [&](const TopoDS_Edge& e) -> std::string {
            BRepAdaptor_Curve c(e);
            const gp_Pnt m = c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
            const double y = gp_Vec(O, m).Dot(gp_Vec(Y)), z = gp_Vec(O, m).Dot(gp_Vec(Z));
            if (std::abs(y - yIn) < 1e-9 * std::max(1.0, a.t) + 1e-9 && std::abs(z - 0.5 * (w0 + w1)) < 0.5 * (w1 - w0)) return "Inner";
            if (std::abs(y - y0) < 1e-9 * std::max(1.0, a.t) + 1e-9 && std::abs(z - 0.5 * (w0 + w1)) < 0.5 * (w1 - w0)) return "Outer";
            return std::abs(z - w0) < 1e-7 ? "Side1" : "Side2";
        };
        for (TopExp_Explorer ex(section, TopAbs_EDGE); ex.More(); ex.Next()) {
            const TopoDS_Edge& e = TopoDS::Edge(ex.Current());
            const std::string role = roleOfEdge(e);
            for (const TopoDS_Shape& g : revol.Generated(e))
                if (g.ShapeType() == TopAbs_FACE) out.roles.push_back({g, a.prefix + "Bend." + role});
        }
        if (a.straight > 1e-9) {
            const TopoDS_Shape last = revol.LastShape();
            const gp_Vec dirF = gp_Vec(X) * std::cos(a.angle) + gp_Vec(Y) * std::sin(a.angle);
            BRepPrimAPI_MakePrism prism(last, dirF * a.straight);
            if (!prism.IsDone()) return R::failure(ErrorCode::OperationFailed, "flange wall not built");
            for (TopExp_Explorer ex(last, TopAbs_EDGE); ex.More(); ex.Next()) {
                const TopoDS_Edge& e = TopoDS::Edge(ex.Current());
                BRepAdaptor_Curve c(e);
                const gp_Pnt m = c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
                const double r = gp_Vec(axisPoint, m).Crossed(gp_Vec(axisDir)).Magnitude();
                const double z = gp_Vec(O, m).Dot(gp_Vec(Z));
                std::string role = std::abs(r - a.R) < 1e-7 * std::max(1.0, a.R) + 1e-9 && std::abs(z - 0.5 * (w0 + w1)) < 0.5 * (w1 - w0) ? "Inner"
                                   : std::abs(r - a.R - a.t) < 1e-7 * std::max(1.0, a.R) + 1e-9 && std::abs(z - 0.5 * (w0 + w1)) < 0.5 * (w1 - w0) ? "Outer"
                                   : std::abs(z - w0) < 1e-7 ? "Side1" : "Side2";
                for (const TopoDS_Shape& g : prism.Generated(e))
                    if (g.ShapeType() == TopAbs_FACE) out.roles.push_back({g, a.prefix + "Flange." + role});
            }
            out.roles.push_back({prism.LastShape(), a.prefix + "Flange.End"});
            tools.push_back(prism.Shape());
        } else {
            out.roles.push_back({revol.LastShape(), a.prefix + "Bend.End"});
        }
        // Пересечение с телом (кроме касания по торцу).
        for (const auto& tool : tools) {
            BRepAlgoAPI_Common common(target, tool);
            if (common.IsDone() && volumeOf(common.Shape()) > 1e-6 * std::max(1.0, volumeOf(tool)))
                return R::failure(ErrorCode::InvalidInput, "flanges intersect: the new flange overlaps the body");
        }
        auto step = detail::booleanWithHistory(kernel::BooleanType::Fuse, {target}, tools, true, true);
        if (!step) return R::failure(step.error().code, "flange: " + step.error().message);
        detail::mergeInto(hist, step.value().history);
        out.shape = step.value().shape;
        out.history = hist;
        out.tool = makeCompound(tools);
        out.warnings = warnings;
        if (std::string p = detail::checkSolidResult(out.shape); !p.empty()) return R::failure(ErrorCode::OperationFailed, p);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("flange", e.GetMessageString()));
    }
}

double straightFromLength(double L, double R, double t, double angle, FlangeLength type) {
    switch (type) {
        case FlangeLength::Tangent: return L;
        case FlangeLength::OuterVirtualSharp:
            return angle <= M_PI / 2 + 1e-12 ? L - (R + t) * std::tan(angle / 2) : L - (R + t);
        case FlangeLength::InnerVirtualSharp:
            return angle <= M_PI / 2 + 1e-12 ? L - R * std::tan(angle / 2) : L - R;
    }
    return L;
}

}  // namespace

Result<FeatureResult> baseFlange(const Profile& closed, const BaseFlangeParams& params) {
    auto ok = validateSheetParams(params.sheet);
    if (!ok) return ok.error();
    ExtrudeParams ep;
    ep.distance = params.sheet.thickness;
    ep.reversed = params.reversed;
    auto r = extrude(closed, TopoDS_Shape(), ep);
    if (!r) return r.error();
    FeatureResult out = std::move(r).value();
    // Роли A (грань в плоскости эскиза) и B (противоположная).
    const gp_Pln plane(closed.placement);
    for (const TopoDS_Face& f : facesOf(out.shape)) {
        auto ip = interiorPoint(f);
        if (!ip) continue;
        if (!ip->normal.IsParallel(closed.placement.Direction(), 1e-9)) continue;
        out.roles.push_back({f, plane.Distance(ip->point) < 1e-7 ? "A" : "B"});
    }
    return out;
}

Result<FeatureResult> baseFlangeOpen(const std::vector<gp_Pnt>& polyline, const gp_Ax3& placement, const BaseFlangeParams& params) {
    auto ok = validateSheetParams(params.sheet);
    if (!ok) return ok.error();
    if (!(params.depth > 0.0)) return R::failure(ErrorCode::InvalidInput, "base flange depth must be > 0");
    const double t = params.sheet.thickness;
    auto s = buildSection(polyline, placement.Direction(), params.thicknessLeft ? 1.0 : -1.0, params.sheet.radius, t, false);
    if (!s) return s.error();
    const gp_Vec along = gp_Vec(placement.Direction()) * (params.reversed ? -params.depth : params.depth);
    return extrudeSection(s.value(), along);
}

Result<FeatureResult> edgeFlange(const TopoDS_Shape& body, const TopoDS_Shape& edge, const EdgeFlangeParams& p) {
    auto ok = validateSheetParams(p.sheet);
    if (!ok) return ok.error();
    if (!(p.angle > 1e-6 && p.angle < M_PI - 1e-6)) return R::failure(ErrorCode::InvalidInput, "flange angle must be in (0°, 180°)");
    if (!(p.length > 0)) return R::failure(ErrorCode::InvalidInput, "flange length must be > 0");
    AttachSpec a;
    a.t = p.sheet.thickness;
    a.R = p.radius > 0 ? p.radius : p.sheet.radius;
    if (a.R < 1e-6) return R::failure(ErrorCode::InvalidInput, "flange bend radius must be > 0");
    a.angle = p.angle;
    a.setback = p.position == FlangePosition::MaterialInside ? a.R + a.t : p.position == FlangePosition::MaterialOutside ? a.R : 0.0;
    a.straight = straightFromLength(p.length, a.R, a.t, p.angle, p.lengthType);
    if (a.straight < 1e-6) return R::failure(ErrorCode::InvalidInput, "flange length is shorter than the bend");
    a.offsetStart = p.offsetStart;
    a.offsetEnd = p.offsetEnd;
    a.flip = p.flip;
    a.relief = p.sheet.relief;
    a.reliefWidth = p.sheet.reliefWidth;
    a.reliefDepth = p.sheet.reliefDepth;
    return attachBend(body, edge, a);
}

Result<FeatureResult> hem(const TopoDS_Shape& body, const TopoDS_Shape& edge, const HemParams& p) {
    auto ok = validateSheetParams(p.sheet);
    if (!ok) return ok.error();
    AttachSpec a;
    a.t = p.sheet.thickness;
    a.offsetStart = p.offsetStart;
    a.offsetEnd = p.offsetEnd;
    a.flip = p.flip;
    a.relief = p.sheet.relief;
    a.reliefWidth = p.sheet.reliefWidth;
    a.reliefDepth = p.sheet.reliefDepth;
    a.prefix = "Hem.";
    switch (p.type) {
        case HemType::Closed:
            a.R = 0.0005;
            a.angle = M_PI;
            a.straight = p.length;
            break;
        case HemType::Open:
            if (!(p.gap > 0)) return R::failure(ErrorCode::InvalidInput, "open hem gap must be > 0");
            a.R = p.gap / 2;
            a.angle = M_PI;
            a.straight = p.length;
            break;
        case HemType::Teardrop:
            if (!(p.angle > M_PI && p.angle < 2 * M_PI)) return R::failure(ErrorCode::InvalidInput, "teardrop hem angle must be in (180°, 360°)");
            if (!(p.radius > 0)) return R::failure(ErrorCode::InvalidInput, "hem radius must be > 0");
            a.R = p.radius;
            a.angle = p.angle;
            a.straight = p.length;
            break;
        case HemType::Rolled:
            if (!(p.angle > 0 && p.angle < 2 * M_PI)) return R::failure(ErrorCode::InvalidInput, "rolled hem angle must be in (0°, 360°)");
            if (!(p.radius > 0)) return R::failure(ErrorCode::InvalidInput, "hem radius must be > 0");
            a.R = p.radius;
            a.angle = p.angle;
            a.straight = 0.0;
            break;
    }
    if (p.type != HemType::Rolled && !(a.straight > 0)) return R::failure(ErrorCode::InvalidInput, "hem length must be > 0");
    a.setback = p.bendOutside ? 0.0 : a.R + a.t;
    return attachBend(body, edge, a);
}

Result<FeatureResult> contourFlange(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& edges, const ContourFlangeParams& p) {
    auto ok = validateSheetParams(p.sheet);
    if (!ok) return ok.error();
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, "contour flange needs at least one edge");
    if (p.profile.size() < 2) return R::failure(ErrorCode::InvalidInput, "contour flange profile needs at least two points");
    if (std::abs(p.profile.front().first) > 1e-9 || std::abs(p.profile.front().second) > 1e-9)
        return R::failure(ErrorCode::InvalidInput, "contour flange profile must start at the edge (0, 0)");
    const double t = p.sheet.thickness, Rr = p.sheet.radius;
    std::vector<EdgeFrame> frames;
    for (const auto& e : edges) {
        auto fr = edgeFrame(body, e, t);
        if (!fr) return fr.error();
        frames.push_back(fr.value());
    }
    // Цепочка: рёбра одной лицевой грани; общая вершина соседних рёбер.
    for (std::size_t i = 1; i < frames.size(); ++i) {
        if (!frames[i].sheetFace.IsSame(frames[0].sheetFace))
            return R::failure(ErrorCode::InvalidInput, "contour flange edges must bound one sheet face");
    }
    try {
        TopoDS_Shape target = body;
        History hist = detail::newHistory();
        std::vector<TopoDS_Shape> pieces;
        FeatureResult out;
        const double ext = 4.0 * (Rr + t) + [&] {
            double m = 0;
            for (const auto& [x, y] : p.profile) m = std::max({m, std::abs(x), std::abs(y)});
            return 2 * m;
        }();
        for (std::size_t i = 0; i < frames.size(); ++i) {
            const EdgeFrame& fr = frames[i];
            const gp_Dir X = fr.nT;
            const gp_Dir Y = p.flip ? fr.nS.Reversed() : fr.nS;
            const gp_Dir Z(gp_Vec(X).Crossed(gp_Vec(Y)));
            const double side = p.flip ? 1.0 : -1.0;  // материал от линии стороны A: −Y или +Y
            // Ломаная с предшествующей точкой на стенке: гиб и на стыке со стенкой.
            std::vector<gp_Pnt> pts{fr.a.Translated(gp_Vec(X) * -ext)};
            for (const auto& [x, y] : p.profile) pts.push_back(fr.a.Translated(gp_Vec(X) * x + gp_Vec(Y) * y));
            // Плоскость сечения с нормалью Z; сечение строится в точке a и выдавливается вдоль ребра.
            auto sec = buildSection(pts, Z, side, Rr, t, true);
            if (!sec) return R::failure(sec.error().code, "contour flange: " + sec.error().message);
            // Сечение начинается в точке касания первого гиба (стенка укорачивается на её отступ).
            const double setback = sec.value().firstSetback;
            const gp_Vec alongVec = gp_Vec(fr.along) * (fr.length + 2 * ext);
            Section s = sec.value();
            gp_Trsf shift;
            shift.SetTranslation(gp_Vec(fr.along) * -ext);
            s.face = TopoDS::Face(s.face.Moved(TopLoc_Location(shift)));
            for (auto& [e, role] : s.roles) e = TopoDS::Edge(e.Moved(TopLoc_Location(shift)));
            auto pr = extrudeSection(s, alongVec);
            if (!pr) return pr.error();
            TopoDS_Shape piece = pr.value().shape;
            std::vector<std::pair<TopoDS_Shape, std::string>> pieceRoles = pr.value().roles;
            // Обрезка по концам ребра или по биссектрисам стыков с соседними рёбрами.
            auto trimAt = [&](const gp_Pnt& v, const gp_Dir& keepDir, const gp_Dir& planeNormal, double gapShift) -> Result<std::monostate> {
                gp_Pln pl(v.Translated(gp_Vec(planeNormal) * gapShift), planeNormal);
                TopoDS_Face big = BRepBuilderAPI_MakeFace(pl, -1e5, 1e5, -1e5, 1e5).Face();
                const gp_Pnt ref = v.Translated(gp_Vec(keepDir) * (gapShift + 1.0 * std::max(1.0, fr.length)));
                BRepPrimAPI_MakeHalfSpace hs(big, ref);
                BRepAlgoAPI_Common cm(piece, hs.Solid());
                if (!cm.IsDone()) return Result<std::monostate>::failure(ErrorCode::OperationFailed, "contour flange: trimming failed");
                // Роли граней призмы переходят на их образы после обрезки.
                std::vector<std::pair<TopoDS_Shape, std::string>> moved;
                for (auto& [f, role] : pieceRoles) {
                    if (cm.IsDeleted(f)) continue;
                    const auto& mods = cm.Modified(f);
                    if (mods.IsEmpty()) moved.push_back({f, role});
                    else
                        for (const auto& m : mods) moved.push_back({m, role});
                }
                pieceRoles = moved;
                piece = cm.Shape();
                return std::monostate{};
            };
            auto neighbourAt = [&](const gp_Pnt& v) -> const EdgeFrame* {
                for (std::size_t j = 0; j < frames.size(); ++j)
                    if (j != i && (frames[j].a.Distance(v) < 1e-6 || frames[j].b.Distance(v) < 1e-6)) return &frames[j];
                return nullptr;
            };
            for (int end = 0; end < 2; ++end) {
                const gp_Pnt v = end == 0 ? fr.a : fr.b;
                const gp_Dir inward = end == 0 ? fr.along : fr.along.Reversed();
                const EdgeFrame* nb = neighbourAt(v);
                if (!nb) {
                    auto st = trimAt(v, inward, inward, 0.0);
                    if (!st) return st.error();
                    continue;
                }
                const gp_Dir otherIn = nb->a.Distance(v) < 1e-6 ? nb->along : nb->along.Reversed();
                // Биссекторная плоскость угла между рёбрами (содержит нормаль листа).
                const gp_Vec bis = gp_Vec(inward) - gp_Vec(otherIn);
                if (bis.Magnitude() < 1e-9) return R::failure(ErrorCode::InvalidInput, "contour flange edges are collinear at a joint");
                const gp_Dir n(bis);
                auto st = trimAt(v, n, n, p.gap / 2);
                if (!st) return st.error();
            }
            pieces.push_back(piece);
            const std::string pre = "C" + std::to_string(i + 1) + ".";
            for (auto& [f, role] : pieceRoles) out.roles.push_back({f, pre + role});
            if (setback > 1e-9) {
                auto step = detail::booleanWithHistory(
                    kernel::BooleanType::Cut, {target},
                    {localBox(fr.a, X, Y, Z, -setback, 1.0, (p.flip ? 0.0 : -t) - 0.1 * t, (p.flip ? t : 0.0) + 0.1 * t,
                              gp_Vec(Z).Dot(gp_Vec(fr.along)) > 0 ? 0.0 : -fr.length, gp_Vec(Z).Dot(gp_Vec(fr.along)) > 0 ? fr.length : 0.0)},
                    true, false);
                if (!step) return R::failure(step.error().code, "contour flange: trimming the wall failed: " + step.error().message);
                detail::mergeInto(hist, step.value().history);
                target = step.value().shape;
            }
        }
        for (const auto& piece : pieces) {
            BRepAlgoAPI_Common common(target, piece);
            if (common.IsDone() && volumeOf(common.Shape()) > 1e-6 * std::max(1.0, volumeOf(piece)))
                return R::failure(ErrorCode::InvalidInput, "flanges intersect: the contour flange overlaps the body");
        }
        auto step = detail::booleanWithHistory(kernel::BooleanType::Fuse, {target}, pieces, true, true);
        if (!step) return R::failure(step.error().code, "contour flange: " + step.error().message);
        detail::mergeInto(hist, step.value().history);
        out.shape = step.value().shape;
        out.history = hist;
        out.tool = makeCompound(pieces);
        if (std::string pr = detail::checkSolidResult(out.shape); !pr.empty()) return R::failure(ErrorCode::OperationFailed, pr);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("contour flange", e.GetMessageString()));
    }
}

}  // namespace bendcore::modeling
