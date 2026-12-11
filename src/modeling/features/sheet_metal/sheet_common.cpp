// Общие части листового металла (docs/modeling/SHEET_METAL.md).

#include "sheet_common.hpp"

#include <bendcore/kernel/boolean.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <ElCLib.hxx>
#include <gp_Lin.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepFill.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepLib.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GCE2d_MakeSegment.hxx>
#include <GProp_GProps.hxx>
#include <Geom2dConvert.hxx>
#include <Geom2dConvert_ApproxCurve.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom2d_Line.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <ShapeFix_Face.hxx>
#include <ShapeFix_Shell.hxx>
#include <ShapeFix_Solid.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>

#include <cmath>
#include <cstdio>

namespace bendcore::modeling::sheet {

std::string num(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

gp_Dir faceNormal(const TopoDS_Face& face, double u, double v) {
    BRepGProp_Face prop(face);
    gp_Pnt p;
    gp_Vec n;
    prop.Normal(u, v, p, n);
    if (n.Magnitude() < 1e-14) return gp_Dir(0, 0, 1);
    return gp_Dir(n);
}

std::optional<FacePoint> interiorPoint(const TopoDS_Face& face) {
    double u0, u1, v0, v1;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    Handle(Geom_Surface) s = BRep_Tool::Surface(face);
    if (s.IsNull()) return std::nullopt;
    const double tol = BRep_Tool::Tolerance(face);
    auto tryAt = [&](double fu, double fv) -> std::optional<FacePoint> {
        const double u = u0 + fu * (u1 - u0), v = v0 + fv * (v1 - v0);
        BRepClass_FaceClassifier cls(face, gp_Pnt2d(u, v), tol);
        if (cls.State() != TopAbs_IN) return std::nullopt;
        FacePoint fp;
        fp.point = s->Value(u, v);
        fp.normal = faceNormal(face, u, v);
        fp.u = u;
        fp.v = v;
        return fp;
    };
    if (auto p = tryAt(0.5, 0.5)) return p;
    for (int n : {5, 11, 23}) {
        for (int i = 1; i < n; ++i)
            for (int j = 1; j < n; ++j)
                if (auto p = tryAt(double(i) / n, double(j) / n)) return p;
    }
    return std::nullopt;
}

bool tangentAcross(const TopoDS_Edge& edge, const TopoDS_Face& f1, const TopoDS_Face& f2) {
    double a1, b1, a2, b2;
    Handle(Geom2d_Curve) c1 = BRep_Tool::CurveOnSurface(edge, f1, a1, b1);
    Handle(Geom2d_Curve) c2 = BRep_Tool::CurveOnSurface(edge, f2, a2, b2);
    if (c1.IsNull() || c2.IsNull()) return false;
    for (double t : {0.5, 0.25, 0.75}) {
        const gp_Pnt2d p1 = c1->Value(a1 + t * (b1 - a1));
        const gp_Pnt2d p2 = c2->Value(a2 + t * (b2 - a2));
        const gp_Dir n1 = faceNormal(f1, p1.X(), p1.Y());
        const gp_Dir n2 = faceNormal(f2, p2.X(), p2.Y());
        if (n1.Dot(n2) < 1.0 - 1e-6) return false;
    }
    return true;
}

std::vector<TopoDS_Face> facesOf(const TopoDS_Shape& shape) {
    std::vector<TopoDS_Face> out;
    detail::ShapeMap m;
    TopExp::MapShapes(shape, TopAbs_FACE, m);
    for (int i = 1; i <= m.Extent(); ++i) out.push_back(TopoDS::Face(m(i)));
    return out;
}

std::vector<TopoDS_Edge> edgesOf(const TopoDS_Shape& shape) {
    std::vector<TopoDS_Edge> out;
    detail::ShapeMap m;
    TopExp::MapShapes(shape, TopAbs_EDGE, m);
    for (int i = 1; i <= m.Extent(); ++i) out.push_back(TopoDS::Edge(m(i)));
    return out;
}

TopoDS_Shape solidContaining(const TopoDS_Shape& shape, const TopoDS_Shape& face) {
    for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) {
        for (TopExp_Explorer fx(ex.Current(), face.ShapeType()); fx.More(); fx.Next())
            if (fx.Current().IsSame(face)) return ex.Current();
    }
    return {};
}

bool sameShape(const std::vector<TopoDS_Face>& list, const TopoDS_Shape& s) {
    for (const auto& f : list)
        if (f.IsSame(s)) return true;
    return false;
}

Affine2 Affine2::inverse() const {
    const double d = det();
    Affine2 r;
    r.a11 = a22 / d;
    r.a12 = -a12 / d;
    r.a21 = -a21 / d;
    r.a22 = a11 / d;
    r.b1 = -(r.a11 * b1 + r.a12 * b2);
    r.b2 = -(r.a21 * b1 + r.a22 * b2);
    return r;
}

Handle(Geom2d_Curve) mapCurve(const Handle(Geom2d_Curve)& curve, double first, double last, const Affine2& map,
                              double& newFirst, double& newLast) {
    Handle(Geom2d_Curve) basis = curve;
    while (basis->IsKind(STANDARD_TYPE(Geom2d_TrimmedCurve)))
        basis = Handle(Geom2d_TrimmedCurve)::DownCast(basis)->BasisCurve();
    if (basis->IsKind(STANDARD_TYPE(Geom2d_Line))) {
        // Отрезок → отрезок; параметр — длина по образу (параметризация прямой естественная).
        const gp_Pnt2d a = map.apply(curve->Value(first)), b = map.apply(curve->Value(last));
        const double len = a.Distance(b);
        if (len < 1e-12) return {};
        Handle(Geom2d_Line) line = new Geom2d_Line(a, gp_Dir2d(b.X() - a.X(), b.Y() - a.Y()));
        newFirst = 0.0;
        newLast = len;
        return line;
    }
    Handle(Geom2d_BSplineCurve) bs;
    try {
        bs = Geom2dConvert::CurveToBSplineCurve(new Geom2d_TrimmedCurve(curve, first, last));
    } catch (const Standard_Failure&) {
        bs.Nullify();
    }
    if (bs.IsNull()) {
        Geom2dConvert_ApproxCurve approx(new Geom2d_TrimmedCurve(curve, first, last), 1e-9, GeomAbs_C1, 200, 9);
        if (!approx.HasResult()) return {};
        bs = approx.Curve();
    }
    bs = Handle(Geom2d_BSplineCurve)::DownCast(bs->Copy());
    for (int i = 1; i <= bs->NbPoles(); ++i) bs->SetPole(i, map.apply(bs->Pole(i)));
    newFirst = bs->FirstParameter();
    newLast = bs->LastParameter();
    return bs;
}

Result<TopoDS_Face> faceFromCurves(
    const Handle(Geom_Surface)& surface,
    const std::vector<std::vector<std::pair<Handle(Geom2d_Curve), std::pair<double, double>>>>& loops) {
    using R = Result<TopoDS_Face>;
    if (loops.empty()) return R::failure(ErrorCode::InvalidInput, "face without contours");
    std::vector<TopoDS_Wire> wires;
    try {
        for (const auto& loop : loops) {
            const std::size_t n = loop.size();
            if (n == 0) continue;
            // Вершины на стыках: стык i — конец кривой i и начало кривой i + 1.
            std::vector<TopoDS_Vertex> joints(n);
            for (std::size_t i = 0; i < n; ++i) {
                const auto& [c, range] = loop[i];
                const auto& [cn, rn] = loop[(i + 1) % n];
                const gp_Pnt2d e = c->Value(range.second), s = cn->Value(rn.first);
                const gp_Pnt pe = surface->Value(e.X(), e.Y()), ps = surface->Value(s.X(), s.Y());
                const gp_Pnt mid((pe.XYZ() + ps.XYZ()) / 2.0);
                BRep_Builder b;
                TopoDS_Vertex v;
                b.MakeVertex(v, mid, std::max(1e-7, 1.01 * pe.Distance(ps)));
                joints[i] = v;
            }
            BRepBuilderAPI_MakeWire mw;
            for (std::size_t i = 0; i < n; ++i) {
                const auto& [c, range] = loop[i];
                const TopoDS_Vertex& v1 = joints[(i + n - 1) % n];
                const TopoDS_Vertex& v2 = joints[i];
                BRepBuilderAPI_MakeEdge me(c, surface, v1, v2, range.first, range.second);
                if (!me.IsDone()) return R::failure(ErrorCode::OperationFailed, "edge on surface not built");
                TopoDS_Edge e = me.Edge();
                BRepLib::BuildCurves3d(e);
                mw.Add(e);
                if (!mw.IsDone()) return R::failure(ErrorCode::OperationFailed, "contour of a mapped face is not connected");
            }
            wires.push_back(mw.Wire());
        }
        if (wires.empty()) return R::failure(ErrorCode::InvalidInput, "face without contours");
        BRepBuilderAPI_MakeFace mf(surface, wires.front(), Standard_True);
        if (!mf.IsDone()) return R::failure(ErrorCode::OperationFailed, "face on mapped contours not built");
        for (std::size_t i = 1; i < wires.size(); ++i) mf.Add(wires[i]);
        TopoDS_Face face = mf.Face();
        Handle(ShapeFix_Face) fix = new ShapeFix_Face(face);
        fix->FixOrientationMode() = 1;
        fix->Perform();
        face = fix->Face();
        BRepLib::BuildCurves3d(face);
        return face;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("mapped face", e.GetMessageString()));
    }
}

namespace {

using Loop = std::vector<std::pair<Handle(Geom2d_Curve), std::pair<double, double>>>;

// Контуры грани как 2D-кривые на её поверхности в порядке обхода (внешний — первый).
Result<std::vector<Loop>> loopsOf(const TopoDS_Face& face) {
    std::vector<Loop> loops;
    const TopoDS_Wire outer = BRepTools::OuterWire(face);
    std::vector<TopoDS_Wire> wires{outer};
    for (TopExp_Explorer wx(face, TopAbs_WIRE); wx.More(); wx.Next())
        if (!wx.Current().IsSame(outer)) wires.push_back(TopoDS::Wire(wx.Current()));
    for (const auto& w : wires) {
        Loop loop;
        for (BRepTools_WireExplorer ex(w, face); ex.More(); ex.Next()) {
            const TopoDS_Edge& e = ex.Current();
            double f, l;
            Handle(Geom2d_Curve) c = BRep_Tool::CurveOnSurface(e, face, f, l);
            if (c.IsNull()) return Error{ErrorCode::OperationFailed, "edge without a curve on its face"};
            if (e.Orientation() == TopAbs_REVERSED) {
                Handle(Geom2d_Curve) r = c->Reversed();
                const double rf = c->ReversedParameter(l), rl = c->ReversedParameter(f);
                loop.push_back({r, {rf, rl}});
            } else {
                loop.push_back({c, {f, l}});
            }
        }
        if (!loop.empty()) loops.push_back(std::move(loop));
    }
    return loops;
}

}  // namespace

Result<std::vector<Loop>> faceLoops(const TopoDS_Face& face) { return loopsOf(face); }

Result<TopoDS_Shape> thickenFace(const TopoDS_Face& face, double offset) {
    using R = Result<TopoDS_Shape>;
    try {
        BRepAdaptor_Surface s(face, false);
        if (s.GetType() == GeomAbs_Plane) {
            auto fp = interiorPoint(face);
            if (!fp) return R::failure(ErrorCode::OperationFailed, "planar face has no interior point");
            BRepPrimAPI_MakePrism prism(face, gp_Vec(fp->normal) * offset);
            if (!prism.IsDone()) return R::failure(ErrorCode::OperationFailed, "prism of a sheet face failed");
            return prism.Shape();
        }
        if (s.GetType() != GeomAbs_Cylinder) return R::failure(ErrorCode::InvalidInput, "only planar and cylindrical sheet faces can be thickened");
        const gp_Cylinder cyl = s.Cylinder();
        auto fp = interiorPoint(face);
        if (!fp) return R::failure(ErrorCode::OperationFailed, "cylindrical face has no interior point");
        // Внешняя нормаль от оси (+1) или к оси (−1).
        const gp_Pnt c = ElCLib::Value(ElCLib::Parameter(gp_Lin(cyl.Axis()), fp->point), gp_Lin(cyl.Axis()));
        const double radial = gp_Vec(c, fp->point).Normalized().Dot(gp_Vec(fp->normal)) > 0 ? 1.0 : -1.0;
        const double r2 = cyl.Radius() + radial * offset;
        if (!(r2 > 1e-9)) return R::failure(ErrorCode::InvalidInput, "thickening reaches the bend axis");
        Handle(Geom_Surface) surfA = BRep_Tool::Surface(face);
        // Тот же параметрический вид (u, v) на соосном цилиндре: базовая поверхность грани
        // может быть смещена (Location) — берём её геометрию с учётом положения.
        TopLoc_Location loc;
        Handle(Geom_Surface) raw = BRep_Tool::Surface(face, loc);
        Handle(Geom_CylindricalSurface) rawCyl = Handle(Geom_CylindricalSurface)::DownCast(raw);
        if (rawCyl.IsNull()) return R::failure(ErrorCode::InvalidInput, "bend face is not a cylindrical surface");
        Handle(Geom_CylindricalSurface) surfB = new Geom_CylindricalSurface(rawCyl->Position(), r2);
        if (!loc.IsIdentity()) surfB = Handle(Geom_CylindricalSurface)::DownCast(surfB->Transformed(loc.Transformation()));
        Handle(Geom_CylindricalSurface) surfAt = new Geom_CylindricalSurface(rawCyl->Position(), rawCyl->Radius());
        if (!loc.IsIdentity()) surfAt = Handle(Geom_CylindricalSurface)::DownCast(surfAt->Transformed(loc.Transformation()));
        auto loops = loopsOf(face);
        if (!loops) return loops.error();
        auto fa = faceFromCurves(surfAt, loops.value());
        if (!fa) return fa.error();
        auto fb = faceFromCurves(surfB, loops.value());
        if (!fb) return fb.error();
        // Пары рёбер с одинаковыми 2D-кривыми: по порядку обхода в контурах.
        BRepBuilderAPI_Sewing sew(1e-6);
        sew.Add(fa.value());
        sew.Add(fb.value());
        for (const Loop& loop : loops.value()) {
            for (const auto& [c2d, range] : loop) {
                BRepBuilderAPI_MakeEdge ea(c2d, surfAt, range.first, range.second);
                BRepBuilderAPI_MakeEdge eb(c2d, surfB, range.first, range.second);
                if (!ea.IsDone() || !eb.IsDone()) return R::failure(ErrorCode::OperationFailed, "side edge of a bend not built");
                TopoDS_Edge a = ea.Edge(), b = eb.Edge();
                BRepLib::BuildCurves3d(a);
                BRepLib::BuildCurves3d(b);
                TopoDS_Face side = BRepFill::Face(a, b);
                if (side.IsNull()) return R::failure(ErrorCode::OperationFailed, "ruled side face of a bend not built");
                sew.Add(side);
            }
        }
        sew.Perform();
        TopoDS_Shape sewn = sew.SewedShape();
        TopoDS_Shell shell;
        for (TopExp_Explorer ex(sewn, TopAbs_SHELL); ex.More(); ex.Next()) {
            shell = TopoDS::Shell(ex.Current());
            break;
        }
        if (shell.IsNull()) return R::failure(ErrorCode::OperationFailed, "bend faces did not sew into a shell");
        BRepBuilderAPI_MakeSolid ms(shell);
        if (!ms.IsDone()) return R::failure(ErrorCode::OperationFailed, "bend shell is not closed");
        ShapeFix_Solid fix(ms.Solid());
        fix.Perform();
        TopoDS_Shape solid = fix.Solid();
        if (!BRepCheck_Analyzer(solid).IsValid()) return R::failure(ErrorCode::OperationFailed, "thickened bend is not a valid solid");
        if (volumeOf(solid) <= 0.0) return R::failure(ErrorCode::OperationFailed, "thickened bend has no volume");
        return solid;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("thicken sheet face", e.GetMessageString()));
    }
}

namespace {

Result<FuseResult> booleanList(kernel::BooleanType type, const std::vector<TopoDS_Shape>& args,
                               const std::vector<TopoDS_Shape>& tools) {
    kernel::BooleanOptions opt;
    opt.checkVolumeBounds = type != kernel::BooleanType::Fuse;
    opt.checkInputs = false;
    auto r = kernel::booleanOp(type, args, tools, opt);
    if (!r) return r.error();
    FuseResult out;
    out.shape = r.value().shape;
    out.history = r.value().history.IsNull() ? detail::newHistory() : r.value().history;
    return out;
}

}  // namespace

Result<FuseResult> fuseAll(const std::vector<TopoDS_Shape>& solids) {
    if (solids.empty()) return Error{ErrorCode::InvalidInput, "nothing to fuse"};
    if (solids.size() == 1) {
        FuseResult out;
        out.shape = solids.front();
        out.history = detail::newHistory();
        return out;
    }
    std::vector<TopoDS_Shape> tools(solids.begin() + 1, solids.end());
    return booleanList(kernel::BooleanType::Fuse, {solids.front()}, tools);
}

Result<FuseResult> commonOf(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    return booleanList(kernel::BooleanType::Common, {a}, {b});
}

Result<FuseResult> cutOf(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    return booleanList(kernel::BooleanType::Cut, {a}, {b});
}

TopoDS_Face outerFace(const TopoDS_Face& face) {
    const TopoDS_Wire outer = BRepTools::OuterWire(face);
    TopoDS_Face f = TopoDS::Face(face.EmptyCopied());
    BRep_Builder().Add(f, outer);
    return f;
}

double areaOf(const TopoDS_Shape& shape) {
    GProp_GProps g;
    BRepGProp::SurfaceProperties(shape, g, 1e-8);
    return g.Mass();
}

double volumeOf(const TopoDS_Shape& shape) {
    GProp_GProps g;
    // Адаптивное интегрирование: фиксированный порядок Гаусса на B-сплайновых гранях даёт ошибку ~1e-5.
    BRepGProp::VolumeProperties(shape, g, 1e-8, false, false);
    return g.Mass();
}

}  // namespace bendcore::modeling::sheet
