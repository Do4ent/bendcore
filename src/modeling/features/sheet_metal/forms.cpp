// Формующие элементы на плоской грани листа: жалюзи, выдавка, отбортовка отверстия, ребро
// жёсткости (docs/modeling/SHEET_METAL.md, «Формующие инструменты»). Геометрия каждого элемента
// задана параметрами (библиотека из четырёх типов); элемент ставится только на плоскую грань и
// целиком в её пределах — на гибе и у края грани операция возвращает ошибку.

#include "sheet_common.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GC_MakeSegment.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>

#include <cmath>

namespace bendcore::modeling {

using namespace sheet;

namespace {

using R = Result<FeatureResult>;

TopoDS_Face polygonFace(const std::vector<gp_Pnt>& pts) {
    BRepBuilderAPI_MakePolygon poly;
    for (const auto& p : pts) poly.Add(p);
    poly.Close();
    return BRepBuilderAPI_MakeFace(poly.Wire(), Standard_True).Face();
}

Result<TopoDS_Shape> fuse2(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    auto f = fuseAll({a, b});
    if (!f) return f.error();
    return f.value().shape;
}

Result<TopoDS_Shape> cut2(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    auto f = cutOf(a, b);
    if (!f) return f.error();
    return f.value().shape;
}

Result<TopoDS_Shape> common2(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    auto f = commonOf(a, b);
    if (!f) return f.error();
    return f.value().shape;
}

}  // namespace

Result<FeatureResult> formTool(const TopoDS_Shape& body, const TopoDS_Face& face, const gp_Pnt& center, const FormParams& p) {
    if (face.IsNull()) return R::failure(ErrorCode::InvalidInput, "forming tool needs a face");
    BRepAdaptor_Surface s(face, false);
    if (s.GetType() != GeomAbs_Plane)
        return R::failure(ErrorCode::InvalidInput, "forming tools only on flat faces: the face is a bend or a curved face");
    const double t = p.thickness;
    if (!(t > 0)) return R::failure(ErrorCode::InvalidInput, "sheet thickness must be > 0");
    auto ip = interiorPoint(face);
    if (!ip) return R::failure(ErrorCode::InvalidInput, "face has no interior point");
    const gp_Pln plane(ip->point, ip->normal);
    if (plane.Distance(center) > 1e-6) return R::failure(ErrorCode::InvalidInput, "the forming tool centre is not on the face");
    // Локальная система: начало на грани со стороны формовки, z — направление формовки,
    // материал листа z ∈ [−t, 0].
    const gp_Dir n = ip->normal;
    const gp_Dir zd = p.reversed ? n.Reversed() : n;
    const gp_Pnt O = p.reversed ? center.Translated(gp_Vec(n) * -t) : center;
    gp_Dir ud = plane.Position().XDirection();
    ud.Rotate(gp_Ax1(O, n), p.angleDeg * M_PI / 180.0);
    const gp_Dir vd(gp_Vec(zd).Crossed(gp_Vec(ud)));
    auto P = [&](double u, double v, double z) { return O.Translated(gp_Vec(ud) * u + gp_Vec(vd) * v + gp_Vec(zd) * z); };
    try {
        TopoDS_Shape added, removed;
        TopoDS_Face footprint;
        switch (p.type) {
            case FormType::Dimple: {
                // Выдавка: стенки 45°, верхняя площадка радиусом D/2 − H; сечение постоянной
                // толщины s по нормали стенок.
                const double Ro = p.diameter / 2, H = p.height;
                if (!(Ro > 0 && H > t)) return R::failure(ErrorCode::InvalidInput, "dimple: diameter > 0 and height > thickness required");
                const double r2 = Ro - H, ri = r2 - t * (std::sqrt(2.0) - 1);
                if (!(ri > 1e-6)) return R::failure(ErrorCode::InvalidInput, "dimple: diameter too small for the height (needs D/2 > H + 0,42·s)");
                const double rb = Ro - t * (std::sqrt(2.0) - 1);
                TopoDS_Face sec = polygonFace({P(0, 0, H), P(r2, 0, H), P(Ro, 0, 0), P(Ro, 0, -t), P(rb, 0, -t), P(ri, 0, H - t), P(0, 0, H - t)});
                added = BRepPrimAPI_MakeRevol(sec, gp_Ax1(O, zd), 2 * M_PI).Shape();
                removed = BRepPrimAPI_MakeCylinder(gp_Ax2(P(0, 0, -t), zd), Ro, t).Shape();
                footprint = BRepBuilderAPI_MakeFace(gp_Pln(O, zd),
                                                    BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(O, zd), Ro + t)).Edge()).Wire())
                                .Face();
                break;
            }
            case FormType::ExtrudedHole: {
                // Отбортовка: трубка внутренним диаметром d, стенка s, высота H над гранью.
                const double ri = p.diameter / 2, H = p.height;
                if (!(ri > 0 && H > 0)) return R::failure(ErrorCode::InvalidInput, "extruded hole: diameter and height must be > 0");
                TopoDS_Shape outer = BRepPrimAPI_MakeCylinder(gp_Ax2(P(0, 0, -t), zd), ri + t, H + t).Shape();
                TopoDS_Shape inner = BRepPrimAPI_MakeCylinder(gp_Ax2(P(0, 0, -t), zd), ri, H + t).Shape();
                auto ring = cut2(outer, inner);
                if (!ring) return ring.error();
                added = ring.value();
                // Из листа вырезается круг радиуса ri + s: стенка отбортовки заменяет его материал.
                removed = BRepPrimAPI_MakeCylinder(gp_Ax2(P(0, 0, -t), zd), ri + t, t).Shape();
                footprint = BRepBuilderAPI_MakeFace(gp_Pln(O, zd),
                                                    BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(O, zd), ri + 2 * t)).Edge()).Wire())
                                .Face();
                break;
            }
            case FormType::Louver: {
                // Жалюзи: прорезь L × W, язычок — сектор цилиндрической оболочки, примыкающий к
                // кромке v = 0, поднят на H у кромки v = W.
                const double L = p.length, W = p.width, H = p.height;
                if (!(L > 0 && W > 0)) return R::failure(ErrorCode::InvalidInput, "louver: length and width must be > 0");
                if (!(H > t && H < W)) return R::failure(ErrorCode::InvalidInput, "louver: height must be in (thickness, width)");
                const double rc = (W * W + H * H) / (2 * H);
                const double phi = std::asin(W / rc);
                const gp_Pnt c = P(-L / 2, 0, rc);
                const gp_Dir toDown = zd.Reversed();
                auto onArc = [&](double r, double a) {
                    return c.Translated((gp_Vec(toDown) * std::cos(a) + gp_Vec(vd) * std::sin(a)) * r);
                };
                BRepBuilderAPI_MakeWire mw;
                mw.Add(BRepBuilderAPI_MakeEdge(GC_MakeArcOfCircle(onArc(rc, 0), onArc(rc, phi / 2), onArc(rc, phi)).Value()).Edge());
                mw.Add(BRepBuilderAPI_MakeEdge(GC_MakeSegment(onArc(rc, phi), onArc(rc + t, phi)).Value()).Edge());
                mw.Add(BRepBuilderAPI_MakeEdge(GC_MakeArcOfCircle(onArc(rc + t, phi), onArc(rc + t, phi / 2), onArc(rc + t, 0)).Value()).Edge());
                mw.Add(BRepBuilderAPI_MakeEdge(GC_MakeSegment(onArc(rc + t, 0), onArc(rc, 0)).Value()).Edge());
                TopoDS_Face sec = BRepBuilderAPI_MakeFace(mw.Wire(), Standard_True).Face();
                added = BRepPrimAPI_MakePrism(sec, gp_Vec(ud) * L).Shape();
                const double vmax = (rc + t) * std::sin(phi);
                removed = BRepPrimAPI_MakePrism(polygonFace({P(-L / 2, 0, -t), P(L / 2, 0, -t), P(L / 2, vmax, -t), P(-L / 2, vmax, -t)}),
                                                gp_Vec(zd) * t)
                              .Shape();
                footprint = polygonFace({P(-L / 2 - t, -t, 0), P(L / 2 + t, -t, 0), P(L / 2 + t, vmax + t, 0), P(-L / 2 - t, vmax + t, 0)});
                break;
            }
            case FormType::Bead: {
                // Ребро жёсткости: полутрубка радиусом r = ширина/2 (внутренняя поверхность) и
                // r + s, со сферическими концами, вдоль u на длину L.
                const double r = p.diameter / 2, L = p.length;
                if (!(r > 0 && L > 0)) return R::failure(ErrorCode::InvalidInput, "bead: width and length must be > 0");
                auto stadium = [&](double rr) -> Result<TopoDS_Shape> {
                    TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(P(-L / 2, 0, 0), ud), rr, L).Shape();
                    TopoDS_Shape s1 = BRepPrimAPI_MakeSphere(P(-L / 2, 0, 0), rr).Shape();
                    TopoDS_Shape s2 = BRepPrimAPI_MakeSphere(P(L / 2, 0, 0), rr).Shape();
                    auto f = fuseAll({cyl, s1, s2});
                    if (!f) return f.error();
                    return f.value().shape;
                };
                auto outer = stadium(r + t), inner = stadium(r);
                if (!outer) return outer.error();
                if (!inner) return inner.error();
                const double big = L + 4 * (r + t);
                TopoDS_Shape upper = BRepPrimAPI_MakePrism(polygonFace({P(-big, -big, 0), P(big, -big, 0), P(big, big, 0), P(-big, big, 0)}),
                                                           gp_Vec(zd) * big)
                                         .Shape();
                TopoDS_Shape slab = BRepPrimAPI_MakePrism(polygonFace({P(-big, -big, -t), P(big, -big, -t), P(big, big, -t), P(-big, big, -t)}),
                                                          gp_Vec(zd) * t)
                                        .Shape();
                auto shellAll = cut2(outer.value(), inner.value());
                if (!shellAll) return shellAll.error();
                auto shell = common2(shellAll.value(), upper);
                if (!shell) return shell.error();
                added = shell.value();
                auto slot = common2(inner.value(), slab);
                if (!slot) return slot.error();
                removed = slot.value();
                auto fp = common2(outer.value(), BRepPrimAPI_MakePrism(polygonFace({P(-big, -big, 0), P(big, -big, 0), P(big, big, 0), P(-big, big, 0)}),
                                                                         gp_Vec(zd) * 1e-3).Shape());
                if (!fp) return fp.error();
                for (TopExp_Explorer ex(fp.value(), TopAbs_FACE); ex.More(); ex.Next()) {
                    auto q = interiorPoint(TopoDS::Face(ex.Current()));
                    if (q && gp_Pln(O, zd).Distance(q->point) < 1e-9) footprint = TopoDS::Face(ex.Current());
                }
                if (footprint.IsNull()) return R::failure(ErrorCode::OperationFailed, "bead footprint not found");
                break;
            }
        }
        // Элемент целиком на плоской грани: след на плоскости грани внутри грани.
        TopoDS_Face sideFace = face;
        {
            BRepAlgoAPI_Common c(footprint, sideFace);
            const double inside = c.IsDone() ? areaOf(c.Shape()) : 0.0;
            if (p.reversed) {
                // Сторона формовки — противоположная грань: след сравнивается с проекцией грани.
                gp_Trsf sh;
                sh.SetTranslation(gp_Vec(n) * t);
                BRepAlgoAPI_Common c2(footprint.Moved(TopLoc_Location(sh)), sideFace);
                const double in2 = c2.IsDone() ? areaOf(c2.Shape()) : 0.0;
                if (std::abs(in2 - areaOf(footprint)) > 1e-6 * std::max(1.0, areaOf(footprint)))
                    return R::failure(ErrorCode::InvalidInput,
                                      "forming tools only on flat faces: the tool does not fit on the face (it reaches a bend or an edge)");
            } else if (std::abs(inside - areaOf(footprint)) > 1e-6 * std::max(1.0, areaOf(footprint))) {
                return R::failure(ErrorCode::InvalidInput,
                                  "forming tools only on flat faces: the tool does not fit on the face (it reaches a bend or an edge)");
            }
        }
        // Вырез под элемент и сам элемент.
        auto cut = detail::booleanWithHistory(kernel::BooleanType::Cut, {body}, {removed}, true, false);
        if (!cut) return R::failure(cut.error().code, "forming tool: " + cut.error().message);
        {
            BRepAlgoAPI_Common c(cut.value().shape, added);
            if (c.IsDone() && volumeOf(c.Shape()) > 1e-6 * std::max(1.0, volumeOf(added)))
                return R::failure(ErrorCode::InvalidInput, "forming tool overlaps other material of the part");
        }
        auto fuse = detail::booleanWithHistory(kernel::BooleanType::Fuse, {cut.value().shape}, {added}, true, true);
        if (!fuse) return R::failure(fuse.error().code, "forming tool: " + fuse.error().message);
        FeatureResult out;
        out.history = cut.value().history;
        detail::mergeInto(out.history, fuse.value().history);
        out.shape = fuse.value().shape;
        out.tool = added;
        int k = 0;
        for (const TopoDS_Face& f : facesOf(added)) out.roles.push_back({f, "Form.F" + std::to_string(++k)});
        // Стенки выреза — тоже грани элемента.
        for (const TopoDS_Face& f : facesOf(removed)) out.roles.push_back({f, "Form.F" + std::to_string(++k)});
        if (std::string pr = detail::checkSolidResult(out.shape); !pr.empty()) return R::failure(ErrorCode::OperationFailed, pr);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("forming tool", e.GetMessageString()));
    }
}

}  // namespace bendcore::modeling
