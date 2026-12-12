// По сечениям уровня 2 (PART_LEVEL2_PLAN, B3; docs/modeling/LOFT_BOUNDARY.md): точки синхронизации
// вершин, условия на концах (нормаль к профилю, касание и кривизна смежной грани с весом),
// центральная кривая и одна направляющая (BRepOffsetAPI_MakePipeShell), сеть направляющих
// (поверхности Кунса на участках между сечениями и направляющими).

#include "feature_common.hpp"
#include "loft_network.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepFill_CompatibleWires.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <BSplCLib.hxx>
#include <GProp_GProps.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <GeomConvert_CompCurveToBSplineCurve.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomConvert_ApproxCurve.hxx>
#include <GeomFill_Profiler.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_BSplineSurface.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_Array2.hxx>
#include <Standard_Failure.hxx>
#include <TColgp_HArray1OfPnt.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_Vertex.hxx>
#include <math_Gauss.hxx>
#include <math_Matrix.hxx>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace bendcore::modeling {

using namespace detail;

bool loftUsesLevel2(const LoftParams& p) noexcept {
    return !p.guides.empty() || !p.centerline.IsNull() || p.start.type != LoftEndType::None ||
           p.end.type != LoftEndType::None || !p.syncPoints.empty();
}

namespace {

constexpr double kDegToRad = M_PI / 180.0;

Error err(ErrorCode code, std::string text) { return Error{code, std::move(text)}; }

// ---------------------------------------------------------------- подготовка сечений

struct Prepared {
    std::vector<TransformedCopy> copies;
    std::vector<gp_Pln> planes;
    std::vector<TopoDS_Wire> wires;  // внешний контур сечения, обход по ходу операции
    std::vector<TopoDS_Face> faces;  // копии граней сечений
    std::vector<gp_Pnt> centers;
    double diag = 1.0;
};

TopoDS_Wire outerWireOf(const TopoDS_Face& face) { return BRepTools::OuterWire(face); }

gp_Pnt faceCentroidOf(const TopoDS_Shape& s) {
    GProp_GProps g;
    BRepGProp::SurfaceProperties(s, g);
    return g.CentreOfMass();
}

Result<Prepared> prepareSections(const std::vector<Profile>& sections, const LoftParams& p) {
    using R = Result<Prepared>;
    if (sections.size() < 2) return R::failure(ErrorCode::InvalidInput, "loft needs at least two sections");
    if (p.closed && sections.size() < 3) return R::failure(ErrorCode::InvalidInput, "closed loft needs at least three sections");
    Prepared out;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        auto pln = validateProfile(sections[i]);
        if (!pln) return R::failure(pln.error().code, "section #" + std::to_string(i + 1) + ": " + pln.error().message);
        out.planes.push_back(pln.value());
    }
    {
        std::vector<TopoDS_Shape> faces;
        for (const auto& s : sections) faces.push_back(s.face);
        out.diag = boundingDiagonal(faces);
    }
    for (std::size_t i = 0; i + 1 < sections.size(); ++i) {
        const gp_Pln& a = out.planes[i];
        const gp_Pln& b = out.planes[i + 1];
        if (a.Axis().Direction().IsParallel(b.Axis().Direction(), 1e-9) &&
            a.Distance(b.Location()) <= 1e-6 * std::max(1.0, out.diag))
            return R::failure(ErrorCode::InvalidInput, "sections #" + std::to_string(i + 1) + " and #" + std::to_string(i + 2) +
                                                           " lie in the same plane");
    }
    for (std::size_t i = 0; i < sections.size(); ++i) {
        auto c = transformCopy(sections[i].face, gp_Trsf());
        if (!c) return R::failure(c.error().code, c.error().message);
        const TopoDS_Face face = TopoDS::Face(c.value().shape);
        int wires = 0;
        for (TopExp_Explorer ex(face, TopAbs_WIRE); ex.More(); ex.Next()) ++wires;
        if (wires != 1)
            return R::failure(ErrorCode::Unsupported,
                              "section #" + std::to_string(i + 1) +
                                  " has holes: sections with guides, end conditions or synchronisation points must be single contours");
        out.faces.push_back(face);
        out.wires.push_back(outerWireOf(face));
        out.copies.push_back(std::move(c).value());
        out.centers.push_back(faceCentroidOf(sections[i].face));
    }
    // Ориентация контуров: против часовой стрелки при взгляде по ходу к следующему сечению.
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const gp_Vec along = i + 1 < sections.size() ? gp_Vec(out.centers[i], out.centers[i + 1])
                                                      : gp_Vec(out.centers[i - 1], out.centers[i]);
        gp_Dir n = out.planes[i].Axis().Direction();
        if (sections[i].face.Orientation() == TopAbs_REVERSED) n.Reverse();
        if (along.Magnitude() > 1e-12 && gp_Vec(n).Dot(along) < 0) out.wires[i].Reverse();
    }
    return out;
}

std::vector<TopoDS_Edge> edgesInOrder(const TopoDS_Wire& w) {
    std::vector<TopoDS_Edge> out;
    for (BRepTools_WireExplorer ex(w); ex.More(); ex.Next())
        if (!BRep_Tool::Degenerated(ex.Current())) out.push_back(ex.Current());
    return out;
}

// ---------------------------------------------------------------- точки синхронизации

// Отрезки контура между точками синхронизации idx (упорядоченные номера вершин): каждый отрезок —
// рёбра по ходу контура. Одна точка — единственный отрезок: весь контур от этой вершины.
Result<std::vector<std::vector<TopoDS_Edge>>> segmentsBySync(const TopoDS_Wire& wire, const std::vector<int>& idx,
                                                             std::size_t section) {
    using R = Result<std::vector<std::vector<TopoDS_Edge>>>;
    const std::vector<TopoDS_Edge> edges = edgesInOrder(wire);
    const int n = static_cast<int>(edges.size());
    const std::string who = "section #" + std::to_string(section + 1);
    if (n == 0) return R::failure(ErrorCode::InvalidInput, who + " has no edges");
    for (std::size_t i = 0; i < idx.size(); ++i) {
        if (idx[i] < 0 || idx[i] >= n)
            return R::failure(ErrorCode::InvalidInput, who + ": synchronisation vertex " + std::to_string(idx[i] + 1) +
                                                           " does not exist (the contour has " + std::to_string(n) + ")");
        for (std::size_t k = 0; k < i; ++k)
            if (idx[k] == idx[i]) return R::failure(ErrorCode::InvalidInput, who + ": synchronisation vertices repeat");
    }
    std::vector<int> pos;  // положения относительно первой точки по ходу контура
    for (int v : idx) pos.push_back(((v - idx[0]) % n + n) % n);
    for (std::size_t i = 1; i < pos.size(); ++i)
        if (pos[i] <= pos[i - 1])
            return R::failure(ErrorCode::InvalidInput, who + ": synchronisation vertices must follow the contour direction");
    std::vector<std::vector<TopoDS_Edge>> out;
    for (std::size_t s = 0; s < idx.size(); ++s) {
        const int len = (s + 1 < idx.size() ? pos[s + 1] : n) - pos[s];
        std::vector<TopoDS_Edge> seg;
        for (int k = 0; k < len; ++k) seg.push_back(edges[(idx[s] + k) % n]);
        out.push_back(std::move(seg));
    }
    return out;
}

Result<TopoDS_Wire> wireOfEdges(const std::vector<TopoDS_Edge>& edges, const char* what) {
    using R = Result<TopoDS_Wire>;
    BRepBuilderAPI_MakeWire mw;
    for (const auto& e : edges) {
        mw.Add(e);
        if (!mw.IsDone()) return R::failure(ErrorCode::OperationFailed, std::string(what) + ": cannot rebuild the contour");
    }
    return mw.Wire();
}

// Контуры сечений с совпадающими точками синхронизации: отрезки между точками приводятся к одному
// числу рёбер (BRepFill_CompatibleWires по долям длины), контуры собираются заново.
Result<std::vector<TopoDS_Wire>> applySync(const Prepared& prep, const std::vector<std::vector<int>>& sync) {
    using R = Result<std::vector<TopoDS_Wire>>;
    if (sync.size() != prep.wires.size())
        return R::failure(ErrorCode::InvalidInput, "synchronisation points are given for " + std::to_string(sync.size()) +
                                                       " sections, the loft has " + std::to_string(prep.wires.size()));
    const std::size_t count = sync.front().size();
    if (count == 0) return R::failure(ErrorCode::InvalidInput, "section #1 has no synchronisation vertices");
    std::vector<std::vector<std::vector<TopoDS_Edge>>> seg;
    for (std::size_t i = 0; i < sync.size(); ++i) {
        if (sync[i].size() != count)
            return R::failure(ErrorCode::InvalidInput, "section #" + std::to_string(i + 1) + " has " + std::to_string(sync[i].size()) +
                                                           " synchronisation vertices, section #1 has " + std::to_string(count));
        auto s = segmentsBySync(prep.wires[i], sync[i], i);
        if (!s) return s.error();
        seg.push_back(std::move(s).value());
    }
    try {
        if (count == 1) {
            const std::size_t n0 = seg.front().front().size();
            for (std::size_t i = 1; i < seg.size(); ++i)
                if (seg[i].front().size() != n0)
                    return R::failure(ErrorCode::InvalidInput,
                                      "sections have different numbers of edges: give two or more synchronisation vertices per section");
        } else {
            for (std::size_t s = 0; s < count; ++s) {
                bool same = true;
                for (std::size_t i = 1; i < seg.size(); ++i) same = same && seg[i][s].size() == seg[0][s].size();
                if (same) continue;
                NCollection_Sequence<TopoDS_Shape> wires;
                for (std::size_t i = 0; i < seg.size(); ++i) {
                    auto w = wireOfEdges(seg[i][s], "synchronisation segment");
                    if (!w) return w.error();
                    wires.Append(w.value());
                }
                BRepFill_CompatibleWires cw(wires);
                cw.Perform(false);
                if (!cw.IsDone())
                    return R::failure(ErrorCode::OperationFailed, "segments between synchronisation vertices #" + std::to_string(s + 1) +
                                                                      " cannot be made compatible");
                for (std::size_t i = 0; i < seg.size(); ++i) seg[i][s] = edgesInOrder(TopoDS::Wire(cw.Shape().Value(static_cast<int>(i) + 1)));
            }
        }
        std::vector<TopoDS_Wire> out;
        for (std::size_t i = 0; i < seg.size(); ++i) {
            std::vector<TopoDS_Edge> all;
            for (const auto& s : seg[i]) all.insert(all.end(), s.begin(), s.end());
            auto w = wireOfEdges(all, "synchronisation");
            if (!w) return w.error();
            out.push_back(w.value());
        }
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("loft synchronisation", e.what()));
    }
}

// ---------------------------------------------------------------- сборка тела

struct LateralFace {
    TopoDS_Face face;
    // Кривые границы грани на сечениях (для истории): кривая у сечения j; пусто — не известна.
    std::vector<std::pair<std::size_t, Handle(Geom_Curve)>> boundaries;
    std::string role;
};

// Грани боковой поверхности и торцы → оболочка → тело (BRepBuilderAPI_Sewing + MakeSolid).
Result<TopoDS_Shape> closeToSolid(const std::vector<LateralFace>& lateral, const std::vector<TopoDS_Face>& caps, double tol,
                                  BRepBuilderAPI_Sewing& sew, const char* what) {
    using R = Result<TopoDS_Shape>;
    for (const auto& l : lateral) sew.Add(l.face);
    for (const auto& c : caps) sew.Add(c);
    sew.Perform();
    if (sew.NbFreeEdges() > 0)
        return R::failure(ErrorCode::OperationFailed, std::string(what) + ": the surfaces do not close into a shell (" +
                                                          std::to_string(sew.NbFreeEdges()) + " free edges)");
    TopoDS_Shape sewn = sew.SewedShape();
    TopoDS_Shell shell;
    for (TopExp_Explorer ex(sewn, TopAbs_SHELL); ex.More(); ex.Next()) {
        if (!shell.IsNull()) return R::failure(ErrorCode::OperationFailed, std::string(what) + ": the surfaces form several shells");
        shell = TopoDS::Shell(ex.Current());
    }
    if (shell.IsNull()) return R::failure(ErrorCode::OperationFailed, std::string(what) + ": sewing gave no shell");
    BRepBuilderAPI_MakeSolid ms(shell);
    if (!ms.IsDone()) return R::failure(ErrorCode::OperationFailed, std::string(what) + ": cannot make a solid from the shell");
    TopoDS_Solid solid = ms.Solid();
    GProp_GProps props;
    BRepGProp::VolumeProperties(solid, props);
    if (props.Mass() < 0.0) solid.Reverse();
    (void)tol;
    return TopoDS_Shape(solid);
}

// История: образ грани после сшивания.
TopoDS_Shape sewnImage(const BRepBuilderAPI_Sewing& sew, const TopoDS_Shape& face) {
    if (sew.IsModified(face)) return sew.Modified(face);
    return face;
}

// Рёбра контуров исходных сечений → боковые грани, у которых граница на этом сечении проходит
// через середину ребра; грани сечений → торцы.
void fillHistory(History& h, const std::vector<Profile>& sections, const Prepared& prep, const std::vector<LateralFace>& lateral,
                 const BRepBuilderAPI_Sewing& sew, const TopoDS_Shape& solid, const std::vector<TopoDS_Face>& caps,
                 std::vector<std::pair<TopoDS_Shape, std::string>>* roles, double diag) {
    ShapeMap solidMap;
    TopExp::MapShapes(solid, solidMap);
    const double tol = 1e-5 * std::max(1.0, diag);
    for (std::size_t k = 0; k < lateral.size(); ++k) {
        const TopoDS_Shape lat = sewnImage(sew, lateral[k].face);
        if (lat.IsNull() || !solidMap.Contains(lat)) continue;
        if (roles && !lateral[k].role.empty()) roles->emplace_back(lat, lateral[k].role);
        for (const auto& [sec, curve] : lateral[k].boundaries) {
            if (curve.IsNull()) continue;
            const gp_Pnt arcMid = curve->Value(0.5 * (curve->FirstParameter() + curve->LastParameter()));
            for (const auto& [orig, cp] : prep.copies[sec].pairs) {
                if (cp.ShapeType() != TopAbs_EDGE || BRep_Tool::Degenerated(TopoDS::Edge(cp))) continue;
                double f, l;
                Handle(Geom_Curve) ec = BRep_Tool::Curve(TopoDS::Edge(cp), f, l);
                if (ec.IsNull()) continue;
                const gp_Pnt mid = ec->Value(0.5 * (f + l));
                GeomAPI_ProjectPointOnCurve proj(mid, curve);
                GeomAPI_ProjectPointOnCurve back(arcMid, ec);
                const bool onArc = proj.NbPoints() > 0 && proj.LowerDistance() <= tol;
                const bool onEdge = back.NbPoints() > 0 && back.LowerDistance() <= tol;
                if (onArc || onEdge) h->AddGenerated(orig, lat);
            }
        }
    }
    if (!caps.empty()) {
        const TopoDS_Shape first = sewnImage(sew, caps.front());
        const TopoDS_Shape last = sewnImage(sew, caps.back());
        if (!first.IsNull() && solidMap.Contains(first)) h->AddModified(sections.front().face, first);
        if (caps.size() > 1 && !last.IsNull() && solidMap.Contains(last)) h->AddGenerated(sections.back().face, last);
    }
}

// ---------------------------------------------------------------- ThruSections с точками синхронизации

Result<FeatureResult> thruAligned(const std::vector<Profile>& sections, const TopoDS_Shape& target, const LoftParams& p,
                                  const Prepared& prep, const std::vector<TopoDS_Wire>& wires) {
    BRepOffsetAPI_ThruSections ts(true, p.ruled, 1e-6);
    ts.CheckCompatibility(false);
    for (const auto& w : wires) ts.AddWire(w);
    if (p.closed) ts.AddWire(wires.front());
    ts.Build();
    if (!ts.IsDone()) return err(ErrorCode::OperationFailed, "BRepOffsetAPI_ThruSections failed with the synchronisation points");
    const TopoDS_Shape solid = ts.Shape();
    if (countSolids(solid) != 1) return err(ErrorCode::OperationFailed, "loft with synchronisation points is not a solid");
    if (!isValidShape(solid)) return err(ErrorCode::OperationFailed, "loft with synchronisation points is invalid");
    if (!(volumeOf(solid) > 0.0)) return err(ErrorCode::OperationFailed, "loft with synchronisation points has no volume");
    History history = newHistory();
    ShapeMap resMap;
    TopExp::MapShapes(solid, resMap);
    // Контуры с вставленными точками синхронизации — новые рёбра: история по исходным рёбрам
    // сопоставляется геометрически.
    for (std::size_t i = 0; i < wires.size(); ++i) {
        std::vector<TopoDS_Edge> edges;
        for (BRepTools_WireExplorer ex(wires[i]); ex.More(); ex.Next()) edges.push_back(ex.Current());
        for (const auto& e : edges)
            for (const TopoDS_Shape& g : ts.Generated(e))
                if (g.ShapeType() == TopAbs_FACE && resMap.Contains(g)) {
                    for (const auto& [orig, cp] : prep.copies[i].pairs) {
                        if (cp.ShapeType() != TopAbs_EDGE || BRep_Tool::Degenerated(TopoDS::Edge(cp))) continue;
                        double f, l, f2, l2;
                        Handle(Geom_Curve) c1 = BRep_Tool::Curve(TopoDS::Edge(cp), f, l);
                        Handle(Geom_Curve) c2 = BRep_Tool::Curve(e, f2, l2);
                        if (c1.IsNull() || c2.IsNull()) continue;
                        GeomAPI_ProjectPointOnCurve proj(c1->Value(0.5 * (f + l)), c2);
                        if (proj.NbPoints() > 0 && proj.LowerDistance() <= 1e-5 * std::max(1.0, prep.diag))
                            history->AddGenerated(orig, g);
                    }
                }
    }
    if (!p.closed) {
        const TopoDS_Shape first = ts.FirstShape(), last = ts.LastShape();
        if (!first.IsNull() && resMap.Contains(first)) history->AddModified(sections.front().face, first);
        if (!last.IsNull() && resMap.Contains(last)) history->AddGenerated(sections.back().face, last);
    }
    return detail::applyTool(p.mode, target, solid, history, {});
}

// ---------------------------------------------------------------- B-сплайны для краевых условий

// Кривая без весов: приближение рациональной (допуск tol).
Result<Handle(Geom_BSplineCurve)> polynomialCurve(const Handle(Geom_BSplineCurve)& c, double tol) {
    using R = Result<Handle(Geom_BSplineCurve)>;
    if (!c->IsRational()) return c;
    GeomConvert_ApproxCurve approx(c, tol, GeomAbs_C2, 200, 8);
    if (!approx.IsDone() || approx.Curve().IsNull()) return R::failure(ErrorCode::OperationFailed, "cannot approximate a rational section curve");
    return approx.Curve();
}

struct Field {
    // Значения поля в точках u_i (по параметру кривой), коэффициенты в базисе кривой.
    std::vector<gp_Vec> values;
};

// Коэффициенты (в базисе кривой c, рациональном при весах) векторной функции f: коллокация в точках
// Шенберга. Значение функции в точке u равно Σ R_i(u)·T_i, R_i = w_i N_i / Σ w N.
Result<std::vector<gp_Vec>> fitInBasis(const Handle(Geom_BSplineCurve)& c, const std::function<gp_Vec(double)>& f) {
    using R = Result<std::vector<gp_Vec>>;
    const int n = c->NbPoles();
    const int deg = c->Degree();
    const NCollection_Array1<double>& flat = c->KnotSequence();
    NCollection_Array1<double> params(1, n);
    BSplCLib::BuildSchoenbergPoints(deg, flat, params);
    math_Matrix A(1, n, 1, n, 0.0);
    math_Vector rhs[3] = {math_Vector(1, n), math_Vector(1, n), math_Vector(1, n)};
    for (int k = 1; k <= n; ++k) {
        math_Matrix basis(1, 1, 1, deg + 1);
        int first = 0;
        BSplCLib::EvalBsplineBasis(0, deg + 1, flat, params(k), first, basis);
        double sum = 0.0;
        for (int t = 0; t <= deg; ++t) sum += c->Weight(first + t) * basis(1, t + 1);
        if (!(std::abs(sum) > 1e-14)) return R::failure(ErrorCode::OperationFailed, "degenerate section curve basis");
        for (int t = 0; t <= deg; ++t) A(k, first + t) = c->Weight(first + t) * basis(1, t + 1) / sum;
        const gp_Vec v = f(params(k));
        for (int d = 0; d < 3; ++d) rhs[d](k) = v.Coord(d + 1);
    }
    math_Gauss lu(A);
    if (!lu.IsDone()) return R::failure(ErrorCode::OperationFailed, "cannot fit the end field of the loft");
    math_Vector sol[3] = {math_Vector(1, n), math_Vector(1, n), math_Vector(1, n)};
    for (int d = 0; d < 3; ++d) lu.Solve(rhs[d], sol[d]);
    std::vector<gp_Vec> out;
    for (int i = 1; i <= n; ++i) out.emplace_back(sol[0](i), sol[1](i), sol[2](i));
    return out;
}

struct EndField {
    bool has = false;
    bool curvature = false;
    std::vector<gp_Vec> d1;  // коэффициенты dS/dv в базисе по u
    std::vector<gp_Vec> d2;  // коэффициенты d²S/dv² (кривизна)
};

// Нормаль и нормальная кривизна грани в направлении d (единичный вектор в касательной плоскости)
// в точке, ближайшей к point.
struct FaceFrame {
    gp_Vec normal;
    double curvature = 0.0;
    bool ok = false;
};

FaceFrame faceFrameAt(const Handle(Geom_Surface)& surf, const gp_Pnt& point, const gp_Vec& dir) {
    FaceFrame out;
    GeomAPI_ProjectPointOnSurf proj(point, surf);
    if (proj.NbPoints() == 0) return out;
    double u, v;
    proj.LowerDistanceParameters(u, v);
    gp_Pnt p;
    gp_Vec su, sv, suu, svv, suv;
    surf->D2(u, v, p, su, sv, suu, svv, suv);
    gp_Vec n = su.Crossed(sv);
    if (n.Magnitude() < 1e-14) return out;
    n.Normalize();
    out.normal = n;
    // dir = a·su + b·sv (метод наименьших квадратов в касательной плоскости).
    const double e = su.Dot(su), f = su.Dot(sv), g = sv.Dot(sv);
    const double det = e * g - f * f;
    if (std::abs(det) < 1e-18) return out;
    const double a = (dir.Dot(su) * g - dir.Dot(sv) * f) / det;
    const double b = (dir.Dot(sv) * e - dir.Dot(su) * f) / det;
    const double II = a * a * suu.Dot(n) + 2 * a * b * suv.Dot(n) + b * b * svv.Dot(n);
    const double I = a * a * e + 2 * a * b * f + b * b * g;
    out.curvature = I > 1e-18 ? II / I : 0.0;
    out.ok = true;
    return out;
}

// Поле краевых производных для условия cond у сечения, чья кривая — curve0; curveAdj — кривая
// соседнего сечения (следующего у начала, предыдущего у конца), dv — шаг параметра v до него;
// toward — направление хода от сечения внутрь операции. Длина производной в точке u —
// weight · |проекция хорды curveAdj(u) - curve0(u) на направление| / dv (при весе 1 — естественная).
Result<EndField> buildEndField(const LoftEnd& cond, const Handle(Geom_BSplineCurve)& curve0,
                               const Handle(Geom_BSplineCurve)& curveAdj, const gp_Dir& planeNormal, const gp_Vec& toward,
                               double dv) {
    using R = Result<EndField>;
    EndField out;
    if (cond.type == LoftEndType::None) return out;
    out.has = true;
    out.curvature = cond.type == LoftEndType::CurvatureToFace;
    auto chordAt = [&](double u) { return gp_Vec(curve0->Value(u), curveAdj->Value(u)); };
    auto magnitude = [&](double u, const gp_Vec& dir) {
        const gp_Vec c = chordAt(u);
        return cond.weight * std::max(std::abs(c.Dot(dir)), 1e-3 * c.Magnitude()) / dv;
    };
    if (cond.type == LoftEndType::NormalToProfile) {
        gp_Vec n(planeNormal);
        if (n.Dot(toward) < 0) n.Reverse();
        if (std::abs(n.Dot(toward.Normalized())) < 1e-6)
            return R::failure(ErrorCode::InvalidInput, "the section plane is parallel to the direction of the loft: the normal condition is undefined");
        auto d1 = fitInBasis(curve0, [&](double u) { return n * magnitude(u, n); });
        if (!d1) return d1.error();
        out.d1 = std::move(d1).value();
        return out;
    }
    if (cond.face.IsNull()) return R::failure(ErrorCode::InvalidInput, "the tangent or curvature end condition needs a face");
    Handle(Geom_Surface) surf = BRep_Tool::Surface(cond.face);
    if (surf.IsNull()) return R::failure(ErrorCode::InvalidInput, "the face of the end condition has no surface");
    // Знак направления: по большинству точек в сторону хода.
    double vote = 0.0;
    const double f = curve0->FirstParameter(), l = curve0->LastParameter();
    for (int i = 0; i <= 16; ++i) {
        const double u = f + (l - f) * i / 16;
        gp_Pnt p;
        gp_Vec t;
        curve0->D1(u, p, t);
        const FaceFrame fr = faceFrameAt(surf, p, t.Magnitude() > 1e-14 ? t.Normalized() : gp_Vec(1, 0, 0));
        if (!fr.ok) return R::failure(ErrorCode::InvalidInput, "the section contour does not lie on the face of the end condition");
        vote += fr.normal.Crossed(t).Dot(toward);
    }
    const double sign = vote >= 0 ? 1.0 : -1.0;
    if (std::abs(vote) < 1e-9) return R::failure(ErrorCode::InvalidInput, "the face of the end condition is perpendicular to the loft direction");
    auto direction = [&](double u) {
        gp_Pnt p;
        gp_Vec t;
        curve0->D1(u, p, t);
        const gp_Vec tt = t.Magnitude() > 1e-14 ? t.Normalized() : gp_Vec(1, 0, 0);
        const FaceFrame fr = faceFrameAt(surf, p, tt);
        const gp_Vec d = fr.normal.Crossed(tt);
        if (d.Magnitude() < 1e-12) return gp_Vec(0, 0, 0);
        return d.Normalized() * sign;
    };
    auto d1 = fitInBasis(curve0, [&](double u) {
        const gp_Vec d = direction(u);
        return d * magnitude(u, d);
    });
    if (!d1) return d1.error();
    out.d1 = std::move(d1).value();
    if (out.curvature) {
        auto d2 = fitInBasis(curve0, [&](double u) {
            const gp_Pnt p = curve0->Value(u);
            const gp_Vec d = direction(u);
            const FaceFrame fr = faceFrameAt(surf, p, d);
            if (!fr.ok) return gp_Vec(0, 0, 0);
            const double a = magnitude(u, d);
            return fr.normal * (fr.curvature * a * a);
        });
        if (!d2) return d2.error();
        out.d2 = std::move(d2).value();
    }
    return out;
}

// Углы стыка контура: у соседних рёбер поле в общей вершине усредняется, чтобы боковые грани
// имели общее ребро.
void averageCorners(std::vector<EndField>& fields, bool closedWire) {
    const std::size_t n = fields.size();
    auto join = [&](std::vector<gp_Vec>& a, std::vector<gp_Vec>& b) {
        if (a.empty() || b.empty()) return;
        const gp_Vec m = (a.back() + b.front()) * 0.5;
        a.back() = m;
        b.front() = m;
    };
    for (std::size_t k = 0; k + 1 < n; ++k) {
        join(fields[k].d1, fields[k + 1].d1);
        join(fields[k].d2, fields[k + 1].d2);
    }
    if (closedWire) {
        if (n > 1) {
            join(fields[n - 1].d1, fields[0].d1);
            join(fields[n - 1].d2, fields[0].d2);
        } else {
            if (!fields[0].d1.empty()) {
                const gp_Vec m = (fields[0].d1.back() + fields[0].d1.front()) * 0.5;
                fields[0].d1.back() = m;
                fields[0].d1.front() = m;
            }
            if (!fields[0].d2.empty()) {
                const gp_Vec m = (fields[0].d2.back() + fields[0].d2.front()) * 0.5;
                fields[0].d2.back() = m;
                fields[0].d2.front() = m;
            }
        }
    }
}

// ---------------------------------------------------------------- интерполяция по v с краевыми производными

struct SkinData {
    std::vector<double> v;  // параметры сечений
    int nd1Start = 0, nd2Start = 0, nd1End = 0, nd2End = 0;
};

// Поверхность, проходящая через кривые curves (совместимые, одного базиса по u) в параметрах v,
// с краевыми производными по v: startField / endField (коэффициенты в базисе по u).
Result<Handle(Geom_BSplineSurface)> hermiteSkin(const std::vector<Handle(Geom_BSplineCurve)>& curves, const std::vector<double>& v,
                                                const EndField& startField, const EndField& endField) {
    using R = Result<Handle(Geom_BSplineSurface)>;
    const int m = static_cast<int>(curves.size());
    const int nu = curves.front()->NbPoles();
    const int degU = curves.front()->Degree();
    struct Condition {
        double param;
        int order;
        int kind;  // 0 — значение сечения, 1 — начало, 2 — конец
    };
    std::vector<Condition> conds;
    auto addEnd = [&](const EndField& f, double param, int kind) {
        if (!f.has) return;
        conds.push_back({param, 1, kind});
        if (f.curvature) conds.push_back({param, 2, kind});
    };
    for (int j = 0; j < m; ++j) {
        conds.push_back({v[j], 0, 0});
        if (j == 0) addEnd(startField, v[0], 1);
        if (j == m - 1) addEnd(endField, v[m - 1], 2);
    }
    const int nv = static_cast<int>(conds.size());
    const bool second = (startField.has && startField.curvature) || (endField.has && endField.curvature);
    const int q = std::min(nv - 1, second ? 5 : 3);
    if (q < 1) return R::failure(ErrorCode::InvalidInput, "too few sections for the end condition");
    // Узлы по v: усреднение параметров условий.
    NCollection_Array1<double> flat(1, nv + q + 1);
    for (int i = 0; i <= q; ++i) {
        flat(1 + i) = v.front();
        flat(nv + q + 1 - i) = v.back();
    }
    for (int j = 1; j <= nv - q - 1; ++j) {
        double s = 0.0;
        for (int i = j; i <= j + q - 1; ++i) s += conds[i].param;
        flat(1 + j + q) = s / q;
    }
    // Матрица условий.
    math_Matrix A(1, nv, 1, nv, 0.0);
    for (int r = 0; r < nv; ++r) {
        math_Matrix basis(1, conds[r].order + 1, 1, q + 1);
        int first = 0;
        BSplCLib::EvalBsplineBasis(conds[r].order, q + 1, flat, conds[r].param, first, basis);
        for (int k = 0; k <= q; ++k) A(r + 1, first + k) = basis(conds[r].order + 1, k + 1);
    }
    math_Gauss lu(A);
    if (!lu.IsDone()) return R::failure(ErrorCode::OperationFailed, "the end conditions of the loft are inconsistent (degenerate system)");
    NCollection_Array2<gp_Pnt> poles(1, nu, 1, nv);
    NCollection_Array2<double> weights(1, nu, 1, nv);
    const bool rational = curves.front()->IsRational();
    for (int c = 0; c < nu; ++c) {
        math_Vector rhs[3] = {math_Vector(1, nv), math_Vector(1, nv), math_Vector(1, nv)};
        for (int r = 0; r < nv; ++r) {
            gp_Vec data;
            if (conds[r].kind == 0) {
                int j = 0;
                while (j < m && std::abs(v[j] - conds[r].param) > 0.0) ++j;
                const gp_Pnt pt = curves[std::min(j, m - 1)]->Pole(c + 1);
                data = gp_Vec(pt.XYZ());
            } else {
                const EndField& f = conds[r].kind == 1 ? startField : endField;
                data = conds[r].order == 1 ? f.d1[c] : f.d2[c];
            }
            for (int d = 0; d < 3; ++d) rhs[d](r + 1) = data.Coord(d + 1);
        }
        math_Vector sol[3] = {math_Vector(1, nv), math_Vector(1, nv), math_Vector(1, nv)};
        for (int d = 0; d < 3; ++d) lu.Solve(rhs[d], sol[d]);
        for (int r = 1; r <= nv; ++r) {
            poles(c + 1, r) = gp_Pnt(sol[0](r), sol[1](r), sol[2](r));
            weights(c + 1, r) = curves.front()->Weight(c + 1);
        }
    }
    // Узлы и кратности.
    NCollection_Array1<double> uk(1, curves.front()->NbKnots());
    NCollection_Array1<int> um(1, curves.front()->NbKnots());
    uk = curves.front()->Knots();
    um = curves.front()->Multiplicities();
    std::vector<double> vk;
    std::vector<int> vm;
    for (int i = flat.Lower(); i <= flat.Upper(); ++i) {
        if (!vk.empty() && std::abs(vk.back() - flat(i)) < 1e-14) ++vm.back();
        else { vk.push_back(flat(i)); vm.push_back(1); }
    }
    NCollection_Array1<double> vkArr(1, static_cast<int>(vk.size()));
    NCollection_Array1<int> vmArr(1, static_cast<int>(vk.size()));
    for (std::size_t i = 0; i < vk.size(); ++i) {
        vkArr(static_cast<int>(i) + 1) = vk[i];
        vmArr(static_cast<int>(i) + 1) = vm[i];
    }
    try {
        if (rational) return Handle(Geom_BSplineSurface)(new Geom_BSplineSurface(poles, weights, uk, vkArr, um, vmArr, degU, q));
        return Handle(Geom_BSplineSurface)(new Geom_BSplineSurface(poles, uk, vkArr, um, vmArr, degU, q));
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("hermiteSkin", e.what()));
    }
}

// Уплотняет базис кривых (одинаковых узлов): вставка середин всех интервалов.
void refineKnots(std::vector<Handle(Geom_BSplineCurve)>& curves) {
    std::vector<double> mids;
    const Handle(Geom_BSplineCurve)& c = curves.front();
    for (int i = 1; i < c->NbKnots(); ++i) mids.push_back(0.5 * (c->Knot(i) + c->Knot(i + 1)));
    NCollection_Array1<double> k(1, static_cast<int>(mids.size()));
    NCollection_Array1<int> mm(1, static_cast<int>(mids.size()));
    for (std::size_t i = 0; i < mids.size(); ++i) {
        k(static_cast<int>(i) + 1) = mids[i];
        mm(static_cast<int>(i) + 1) = 1;
    }
    for (auto& cc : curves) cc->InsertKnots(k, mm, 1e-12, true);
}

// ---------------------------------------------------------------- гладкая поверхность с краевыми условиями

Result<FeatureResult> skinWithEnds(const std::vector<Profile>& sections, const TopoDS_Shape& target, const LoftParams& p,
                                   const Prepared& prep, std::vector<TopoDS_Wire> wires) {
    const double tol = 1e-6 * std::max(1.0, prep.diag);
    if (p.ruled) return err(ErrorCode::Unsupported, "end conditions need a smooth loft: switch off the ruled surface");
    if (p.closed) return err(ErrorCode::Unsupported, "end conditions are not available for a closed loft");
    // Совместимые контуры.
    std::vector<TopoDS_Wire> compat;
    {
        const std::size_t n0 = edgesInOrder(wires.front()).size();
        bool same = true;
        for (const auto& w : wires) same = same && edgesInOrder(w).size() == n0;
        if (same && !p.syncPoints.empty()) {
            compat = wires;
        } else {
            NCollection_Sequence<TopoDS_Shape> seq;
            for (const auto& w : wires) seq.Append(w);
            BRepFill_CompatibleWires cw(seq);
            cw.Perform();
            if (!cw.IsDone()) return err(ErrorCode::OperationFailed, "the section contours cannot be made compatible");
            for (const auto& s : cw.Shape()) compat.push_back(TopoDS::Wire(s));
        }
    }
    const std::size_t m = compat.size();
    const std::size_t edgeCount = edgesInOrder(compat.front()).size();
    for (const auto& w : compat)
        if (edgesInOrder(w).size() != edgeCount) return err(ErrorCode::OperationFailed, "section contours have different numbers of edges");
    // Параметры сечений по v и длина хода.
    std::vector<double> v(m, 0.0);
    double total = 0.0;
    for (std::size_t j = 1; j < m; ++j) total += std::max(prep.centers[j].Distance(prep.centers[j - 1]), 1e-3 * prep.diag);
    {
        double acc = 0.0;
        for (std::size_t j = 1; j < m; ++j) {
            acc += std::max(prep.centers[j].Distance(prep.centers[j - 1]), 1e-3 * prep.diag);
            v[j] = acc / total;
        }
    }
    // Кривые рёбер по сечениям: curves[k][j].
    std::vector<std::vector<Handle(Geom_BSplineCurve)>> curves(edgeCount);
    std::vector<std::vector<TopoDS_Edge>> edgeLists;
    for (const auto& w : compat) edgeLists.push_back(edgesInOrder(w));
    for (std::size_t k = 0; k < edgeCount; ++k) {
        std::vector<Handle(Geom_BSplineCurve)> raw;
        for (std::size_t j = 0; j < m; ++j) {
            auto c = chainCurve(edgeLists[j][k], tol);
            if (!c) return c.error();
            raw.push_back(c.value());
        }
        // Рациональные кривые с одинаковыми весами (окружности, дуги) остаются точными; иначе —
        // приближение многочленами.
        auto unify = [&](const std::vector<Handle(Geom_BSplineCurve)>& in) -> std::optional<std::vector<Handle(Geom_BSplineCurve)>> {
            GeomFill_Profiler prof;
            for (const auto& c : in) prof.AddCurve(c);
            prof.Perform(1e-7);
            std::vector<Handle(Geom_BSplineCurve)> out;
            for (std::size_t j = 0; j < m; ++j) {
                Handle(Geom_BSplineCurve) c = Handle(Geom_BSplineCurve)::DownCast(prof.Curve(static_cast<int>(j) + 1));
                if (c.IsNull()) return std::nullopt;
                out.push_back(c);
            }
            return out;
        };
        auto unified = unify(raw);
        if (!unified) return err(ErrorCode::OperationFailed, "cannot make the section curves compatible");
        bool anyRational = false;
        for (const auto& c : *unified) anyRational = anyRational || c->IsRational();
        bool sameWeights = true;
        if (anyRational)
            for (const auto& c : *unified) {
                sameWeights = sameWeights && c->NbPoles() == unified->front()->NbPoles();
                for (int i = 1; sameWeights && i <= c->NbPoles(); ++i)
                    sameWeights = std::abs(c->Weight(i) - unified->front()->Weight(i)) <= 1e-9 * std::max(1.0, unified->front()->Weight(i));
            }
        if (anyRational && !sameWeights) {
            std::vector<Handle(Geom_BSplineCurve)> poly;
            for (const auto& c : raw) {
                auto pc = polynomialCurve(c, tol);
                if (!pc) return pc.error();
                poly.push_back(pc.value());
            }
            unified = unify(poly);
            if (!unified) return err(ErrorCode::OperationFailed, "cannot make the section curves compatible");
        }
        curves[k] = *unified;
        refineKnots(curves[k]);
        refineKnots(curves[k]);
    }
    const gp_Vec towardStart(prep.centers[0], prep.centers[1]);
    const gp_Vec towardEnd(prep.centers[m - 2], prep.centers[m - 1]);
    std::vector<LateralFace> lateral;
    double worstAngle = 0.0;
    for (int pass = 0; pass < 5; ++pass) {
        std::vector<EndField> startF(edgeCount), endF(edgeCount);
        for (std::size_t k = 0; k < edgeCount; ++k) {
            auto fs = buildEndField(p.start, curves[k].front(), curves[k][1], prep.planes.front().Axis().Direction(), towardStart, v[1] - v[0]);
            if (!fs) return fs.error();
            startF[k] = std::move(fs).value();
            auto fe = buildEndField(p.end, curves[k].back(), curves[k][m - 2], prep.planes.back().Axis().Direction(), towardEnd, v[m - 1] - v[m - 2]);
            if (!fe) return fe.error();
            endF[k] = std::move(fe).value();
        }
        averageCorners(startF, true);
        averageCorners(endF, true);
        lateral.clear();
        for (std::size_t k = 0; k < edgeCount; ++k) {
            auto s = hermiteSkin(curves[k], v, startF[k], endF[k]);
            if (!s) return s.error();
            BRepBuilderAPI_MakeFace mf(s.value(), 1e-7);
            if (!mf.IsDone()) return err(ErrorCode::OperationFailed, "cannot make a face of the loft surface");
            LateralFace lf;
            lf.face = mf.Face();
            lf.role = "Side" + std::to_string(k + 1);
            for (std::size_t j = 0; j < m; ++j) lf.boundaries.emplace_back(j, Handle(Geom_Curve)(curves[k][j]));
            lateral.push_back(lf);
            // Контроль касания: отклонение нормали боковой поверхности от грани условия.
            if (p.start.type != LoftEndType::None && !p.start.face.IsNull()) {
                const double a = normalDeviationAlong(s.value(), 0, p.start.face, 24);
                worstAngle = std::max(worstAngle, a);
            }
            if (p.end.type != LoftEndType::None && !p.end.face.IsNull())
                worstAngle = std::max(worstAngle, normalDeviationAlong(s.value(), 2, p.end.face, 24));
        }
        if (worstAngle <= 0.02 * kDegToRad || (p.start.face.IsNull() && p.end.face.IsNull())) break;
        if (pass == 4) {
            if (worstAngle > 0.1 * kDegToRad)
                return err(ErrorCode::OperationFailed, "the loft does not reach the tangency to the face (deviation " +
                                                           std::to_string(worstAngle / kDegToRad) + " degrees)");
            break;
        }
        worstAngle = 0.0;
        for (auto& cs : curves) refineKnots(cs);
    }
    std::vector<TopoDS_Face> caps = {prep.faces.front(), prep.faces.back()};
    BRepBuilderAPI_Sewing sew(1e-5 * std::max(1.0, prep.diag));
    auto solid = closeToSolid(lateral, caps, tol, sew, "loft");
    if (!solid) return solid.error();
    const TopoDS_Shape body = solid.value();
    if (!isValidShape(body)) return err(ErrorCode::OperationFailed, "loft is invalid");
    if (!(volumeOf(body) > 0.0)) return err(ErrorCode::OperationFailed, "loft has no volume");
    History history = newHistory();
    std::vector<std::pair<TopoDS_Shape, std::string>> roles;
    fillHistory(history, sections, prep, lateral, sew, body, caps, &roles, prep.diag);
    auto res = detail::applyTool(p.mode, target, body, history, {});
    if (res) {
        for (auto& r : roles) res.value().roles.push_back(r);
    }
    return res;
}

// ---------------------------------------------------------------- центральная кривая и одна направляющая

Result<FeatureResult> pipeLoft(const std::vector<Profile>& sections, const TopoDS_Shape& target, const LoftParams& p,
                               const Prepared& prep) {
    if (p.ruled) return err(ErrorCode::Unsupported, "a centre line or a guide curve needs a smooth loft: switch off the ruled surface");
    if (p.closed) return err(ErrorCode::Unsupported, "a centre line or a guide curve is not available for a closed loft");
    if (p.start.type != LoftEndType::None || p.end.type != LoftEndType::None)
        return err(ErrorCode::Unsupported, "end conditions are not available together with a centre line or a guide curve");
    if (!p.syncPoints.empty()) return err(ErrorCode::Unsupported, "synchronisation points are not available together with a centre line or a guide curve");
    if (p.guides.size() > 1) return err(ErrorCode::Unsupported, "a centre line cannot be combined with several guide curves");
    try {
        TopoDS_Wire spine = p.centerline;
        if (spine.IsNull()) {
            // Ось по центрам сечений.
            Handle(TColgp_HArray1OfPnt) pts = new TColgp_HArray1OfPnt(1, static_cast<int>(prep.centers.size()));
            for (std::size_t i = 0; i < prep.centers.size(); ++i) pts->SetValue(static_cast<int>(i) + 1, prep.centers[i]);
            if (prep.centers.size() == 2) {
                spine = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(prep.centers[0], prep.centers[1]).Edge()).Wire();
            } else {
                GeomAPI_Interpolate interp(pts, false, 1e-6);
                interp.Perform();
                if (!interp.IsDone()) return err(ErrorCode::OperationFailed, "cannot build the axis of the loft through the section centres");
                spine = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(interp.Curve()).Edge()).Wire();
            }
        }
        BRepOffsetAPI_MakePipeShell ps(spine);
        if (!p.guides.empty())
            ps.SetMode(p.guides.front(), true, BRepFill_ContactOnBorder);
        else
            ps.SetMode(false);
        ps.SetTransitionMode(BRepBuilderAPI_RightCorner);
        for (const auto& w : prep.wires) ps.Add(w, false, false);
        ps.Build();
        if (!ps.IsDone() || !ps.MakeSolid())
            return err(ErrorCode::OperationFailed, "BRepOffsetAPI_MakePipeShell failed for the sections along the centre line or the guide curve");
        const TopoDS_Shape solid = ps.Shape();
        if (countSolids(solid) != 1) return err(ErrorCode::OperationFailed, "the loft along the centre line is not a solid");
        if (!isValidShape(solid)) return err(ErrorCode::OperationFailed, "the loft along the centre line is invalid");
        if (!(volumeOf(solid) > 0.0)) return err(ErrorCode::OperationFailed, "the loft along the centre line has no volume");
        History history = newHistory();
        ShapeMap resMap;
        TopExp::MapShapes(solid, resMap);
        for (std::size_t i = 0; i < prep.wires.size(); ++i) {
            ShapeMap wireMap;
            TopExp::MapShapes(prep.wires[i], wireMap);
            for (const auto& [orig, cp] : prep.copies[i].pairs) {
                if (cp.ShapeType() != TopAbs_EDGE || !wireMap.Contains(cp)) continue;
                for (const TopoDS_Shape& g : ps.Generated(cp))
                    if (!g.IsNull() && resMap.Contains(g)) history->AddGenerated(orig, g);
            }
        }
        const TopoDS_Shape first = ps.FirstShape(), last = ps.LastShape();
        if (!first.IsNull() && resMap.Contains(first)) history->AddModified(sections.front().face, first);
        if (!last.IsNull() && resMap.Contains(last)) history->AddGenerated(sections.back().face, last);
        return detail::applyTool(p.mode, target, solid, history, {});
    } catch (const Standard_Failure& e) {
        return err(ErrorCode::OperationFailed, occtMessage("loft along a centre line", e.what()));
    }
}


// ---------------------------------------------------------------- сеть направляющих

// Излом кривой: касательные по обе стороны внутреннего узла расходятся (кривая с разрывом по
// параметру, но гладкая геометрически — окружность, — изломом не считается).
bool hasCorner(const Handle(Geom_BSplineCurve)& c) {
    for (int i = 2; i < c->NbKnots(); ++i) {
        if (c->Multiplicity(i) < c->Degree()) continue;
        const double span = c->LastParameter() - c->FirstParameter();
        gp_Pnt a, b;
        gp_Vec ta, tb;
        c->D1(c->Knot(i) - 1e-7 * span, a, ta);
        c->D1(c->Knot(i) + 1e-7 * span, b, tb);
        if (ta.Magnitude() > 1e-12 && tb.Magnitude() > 1e-12 && ta.Angle(tb) > 1e-3) return true;
    }
    return false;
}

// Часть замкнутого контура от параметра ua до ub в сторону возрастания параметра (через стык).
Handle(Geom_BSplineCurve) contourArc(const Handle(Geom_BSplineCurve)& contour, double ua, double ub, double tol) {
    const double eps = 1e-9 * (contour->LastParameter() - contour->FirstParameter());
    if (ub > ua + eps) return trimmedCopy(contour, ua, ub);
    if (ub <= contour->FirstParameter() + eps) return trimmedCopy(contour, ua, contour->LastParameter());
    Handle(Geom_BSplineCurve) head = trimmedCopy(contour, ua, contour->LastParameter());
    Handle(Geom_BSplineCurve) tail = trimmedCopy(contour, contour->FirstParameter(), ub);
    GeomConvert_CompCurveToBSplineCurve cc(head);
    if (!cc.Add(tail, tol, true, false, 0)) return Handle(Geom_BSplineCurve)();
    return cc.BSplineCurve();
}

Result<FeatureResult> networkLoft(const std::vector<Profile>& sections, const TopoDS_Shape& target, const LoftParams& p,
                                  const Prepared& prep) {
    if (p.ruled) return err(ErrorCode::Unsupported, "guide curves define the surface: switch off the ruled surface");
    if (p.closed) return err(ErrorCode::Unsupported, "guide curves are not available for a closed loft");
    if (p.start.type != LoftEndType::None || p.end.type != LoftEndType::None)
        return err(ErrorCode::Unsupported, "end conditions are not available together with several guide curves");
    if (!p.centerline.IsNull()) return err(ErrorCode::Unsupported, "a centre line cannot be combined with several guide curves");
    const double tol = 1e-6 * std::max(1.0, prep.diag);
    const double touch = 1e-5 * std::max(1.0, prep.diag);
    const std::size_t g = p.guides.size(), m = prep.wires.size();
    try {
        std::vector<Handle(Geom_BSplineCurve)> G(g), W(m);
        for (std::size_t j = 0; j < m; ++j) {
            auto c = chainCurve(prep.wires[j], tol);
            if (!c) return c.error();
            W[j] = c.value();
        }
        for (std::size_t k = 0; k < g; ++k) {
            auto c = chainCurve(p.guides[k], tol);
            if (!c) return err(c.error().code, "guide #" + std::to_string(k + 1) + ": " + c.error().message);
            G[k] = c.value();
            // Направление: от первого сечения к последнему.
            const double d0 = G[k]->StartPoint().Distance(prep.centers.front()), d1 = G[k]->StartPoint().Distance(prep.centers.back());
            if (d1 < d0) G[k]->Reverse();
        }
        std::vector<std::vector<CurveHit>> hit(g, std::vector<CurveHit>(m));
        for (std::size_t k = 0; k < g; ++k)
            for (std::size_t j = 0; j < m; ++j) {
                auto h = closestPoints(G[k], W[j]);
                if (!h) return err(ErrorCode::OperationFailed, "cannot intersect guide #" + std::to_string(k + 1) + " with section #" + std::to_string(j + 1));
                if (h->distance > touch)
                    return err(ErrorCode::InvalidInput, "guide #" + std::to_string(k + 1) + " does not meet the contour of section #" +
                                                            std::to_string(j + 1) + " (distance " + std::to_string(h->distance) + ")");
                hit[k][j] = *h;
                // Стык замкнутого контура: конец и начало — одна точка, берём начало.
                const double range = W[j]->LastParameter() - W[j]->FirstParameter();
                if (hit[k][j].u2 > W[j]->LastParameter() - 1e-9 * range) hit[k][j].u2 = W[j]->FirstParameter();
            }
        // Порядок направляющих по контуру: по первому сечению; у остальных тот же циклический порядок.
        auto sortedBy = [&](std::size_t j) {
            std::vector<std::size_t> idx(g);
            std::iota(idx.begin(), idx.end(), 0);
            std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return hit[a][j].u2 < hit[b][j].u2; });
            return idx;
        };
        const std::vector<std::size_t> order = sortedBy(0);
        for (std::size_t j = 1; j < m; ++j) {
            const auto seq = sortedBy(j);
            const auto at = std::find(seq.begin(), seq.end(), order[0]) - seq.begin();
            for (std::size_t i = 0; i < g; ++i)
                if (seq[(static_cast<std::size_t>(at) + i) % g] != order[i])
                    return err(ErrorCode::InvalidInput, "the guide curves cross or follow another order on section #" + std::to_string(j + 1));
        }
        // Участки направляющих между сечениями.
        std::vector<std::vector<Handle(Geom_BSplineCurve)>> seg(g, std::vector<Handle(Geom_BSplineCurve)>(m - 1));
        for (std::size_t k = 0; k < g; ++k)
            for (std::size_t j = 0; j + 1 < m; ++j) {
                const double a = hit[k][j].u1, b = hit[k][j + 1].u1;
                if (!(b > a + 1e-12))
                    return err(ErrorCode::InvalidInput, "guide #" + std::to_string(k + 1) + " does not pass the sections in their order");
                seg[k][j] = trimmedCopy(G[k], a, b);
            }
        std::vector<std::vector<Handle(Geom_BSplineCurve)>> arc(m, std::vector<Handle(Geom_BSplineCurve)>(g));
        for (std::size_t j = 0; j < m; ++j)
            for (std::size_t i = 0; i < g; ++i) {
                arc[j][i] = contourArc(W[j], hit[order[i]][j].u2, hit[order[(i + 1) % g]][j].u2, tol);
                if (arc[j][i].IsNull()) return err(ErrorCode::OperationFailed, "cannot cut the contour of section #" + std::to_string(j + 1));
                if (hasCorner(arc[j][i]))
                    return err(ErrorCode::InvalidInput, "the contour of section #" + std::to_string(j + 1) + " between guides #" +
                                                            std::to_string(order[i] + 1) + " and #" + std::to_string(order[(i + 1) % g] + 1) +
                                                            " has a corner: add a guide curve through every corner of the contour");
            }
        for (std::size_t k = 0; k < g; ++k)
            for (std::size_t j = 0; j + 1 < m; ++j)
                if (hasCorner(seg[k][j]))
                    return err(ErrorCode::InvalidInput, "guide #" + std::to_string(k + 1) + " has a corner between sections #" +
                                                            std::to_string(j + 1) + " and #" + std::to_string(j + 2) +
                                                            ": a guide must be smooth between sections");
        std::vector<LateralFace> lateral;
        for (std::size_t j = 0; j + 1 < m; ++j)
            for (std::size_t i = 0; i < g; ++i) {
                const std::vector<Handle(Geom_BSplineCurve)> cell = {arc[j][i], seg[order[(i + 1) % g]][j], arc[j + 1][i], seg[order[i]][j]};
                auto s = fillCell(cell, {}, tol, 1e-4);
                if (!s) return err(s.error().code, "loft cell " + std::to_string(i + 1) + "/" + std::to_string(j + 1) + ": " + s.error().message);
                BRepBuilderAPI_MakeFace mf(s.value(), 1e-7);
                if (!mf.IsDone()) return err(ErrorCode::OperationFailed, "cannot make a face of a loft cell");
                LateralFace lf;
                lf.face = mf.Face();
                lf.role = "Cell" + std::to_string(i + 1) + "_" + std::to_string(j + 1);
                lf.boundaries.emplace_back(j, Handle(Geom_Curve)(arc[j][i]));
                lf.boundaries.emplace_back(j + 1, Handle(Geom_Curve)(arc[j + 1][i]));
                lateral.push_back(std::move(lf));
            }
        std::vector<TopoDS_Face> caps = {prep.faces.front(), prep.faces.back()};
        BRepBuilderAPI_Sewing sew(1e-5 * std::max(1.0, prep.diag));
        auto solid = closeToSolid(lateral, caps, tol, sew, "loft with guide curves");
        if (!solid) return solid.error();
        const TopoDS_Shape body = solid.value();
        if (!isValidShape(body)) return err(ErrorCode::OperationFailed, "the loft with guide curves is invalid");
        if (!(volumeOf(body) > 0.0)) return err(ErrorCode::OperationFailed, "the loft with guide curves has no volume");
        History history = newHistory();
        std::vector<std::pair<TopoDS_Shape, std::string>> roles;
        fillHistory(history, sections, prep, lateral, sew, body, caps, &roles, prep.diag);
        auto res = detail::applyTool(p.mode, target, body, history, {});
        if (res)
            for (auto& r : roles) res.value().roles.push_back(r);
        return res;
    } catch (const Standard_Failure& e) {
        return err(ErrorCode::OperationFailed, occtMessage("loft with guide curves", e.what()));
    }
}

}  // namespace

Result<FeatureResult> detail::loftLevel2(const std::vector<Profile>& sections, const TopoDS_Shape& target, const LoftParams& p) {
    auto prepared = prepareSections(sections, p);
    if (!prepared) return prepared.error();
    const Prepared& prep = prepared.value();
    for (const LoftEnd* e : {&p.start, &p.end})
        if (e->type != LoftEndType::None && !(std::isfinite(e->weight) && e->weight > 0.0))
            return err(ErrorCode::InvalidInput, "the weight of an end condition must be a number greater than zero");
    const bool hasEnds = p.start.type != LoftEndType::None || p.end.type != LoftEndType::None;
    if (!p.syncPoints.empty() && (!p.guides.empty() || !p.centerline.IsNull()))
        return err(ErrorCode::Unsupported, "synchronisation points are not available together with guide curves or a centre line");
    if (p.guides.size() >= 2) return networkLoft(sections, target, p, prep);
    if (!p.guides.empty() || !p.centerline.IsNull()) return pipeLoft(sections, target, p, prep);
    std::vector<TopoDS_Wire> wires = prep.wires;
    if (!p.syncPoints.empty()) {
        auto aligned = applySync(prep, p.syncPoints);
        if (!aligned) return aligned.error();
        wires = std::move(aligned).value();
    }
    try {
        if (hasEnds) return skinWithEnds(sections, target, p, prep, std::move(wires));
        return thruAligned(sections, target, p, prep, wires);
    } catch (const Standard_Failure& e) {
        return err(ErrorCode::OperationFailed, occtMessage("loft", e.what()));
    }
}

}  // namespace bendcore::modeling
