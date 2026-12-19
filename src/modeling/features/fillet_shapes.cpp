// Скругления уровня 2, построенные из своих инструментов (docs/modeling/FEATURES.md,
// «Скругление уровня 2»): сечение коники и G2, «грань — грань» для несмежных плоских граней,
// полное скругление, отступы в вершинах.

#include "dress_up_internal.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepFill_Filling.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeHalfSpace.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Tool.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLProp_SLProps.hxx>
#include <GeomConvert.hxx>
#include <Geom_BezierCurve.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <ShapeFix_Solid.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Shell.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Mat.hxx>
#include <gp_Pln.hxx>

#include <array>
#include <cmath>
#include <optional>
#include <string>

namespace bendcore::modeling {

using namespace detail;

namespace {

using AncestorMap = NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher>;

std::string faceTag(const char* set, std::size_t i) { return std::string(set) + " face #" + std::to_string(i); }

// Экземпляр грани f в теле body (с ориентацией, которую грань имеет в теле).
TopoDS_Face bodyFace(const TopoDS_Shape& body, const TopoDS_Shape& f) {
    for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next())
        if (ex.Current().IsSame(f)) return TopoDS::Face(ex.Current());
    return {};
}

// Внешняя нормаль грани в ближайшей к p точке поверхности.
std::optional<gp_Dir> outwardNormal(const TopoDS_Face& f, const gp_Pnt& p) {
    Handle(Geom_Surface) s = BRep_Tool::Surface(f);
    if (s.IsNull()) return std::nullopt;
    GeomAPI_ProjectPointOnSurf proj(p, s);
    if (proj.NbPoints() == 0) return std::nullopt;
    double u, v;
    proj.LowerDistanceParameters(u, v);
    GeomLProp_SLProps props(s, u, v, 1, 1e-9);
    if (!props.IsNormalDefined()) return std::nullopt;
    gp_Dir n = props.Normal();
    if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
    return n;
}

// Положение точки относительно грани (проекция на поверхность, затем классификация по UV).
TopAbs_State stateOnFace(const TopoDS_Face& f, const gp_Pnt& p, double tol) {
    Handle(Geom_Surface) s = BRep_Tool::Surface(f);
    GeomAPI_ProjectPointOnSurf proj(p, s);
    if (proj.NbPoints() == 0 || proj.LowerDistance() > tol) return TopAbs_OUT;
    double u, v;
    proj.LowerDistanceParameters(u, v);
    BRepClass_FaceClassifier cls(f, gp_Pnt2d(u, v), tol);
    return cls.State();
}

bool onFace(const TopoDS_Face& f, const gp_Pnt& p, double tol) {
    const TopAbs_State st = stateOnFace(f, p, tol);
    return st == TopAbs_IN || st == TopAbs_ON;
}

std::optional<gp_Pln> planeOf(const TopoDS_Face& f) {
    BRepAdaptor_Surface s(f, false);
    if (s.GetType() != GeomAbs_Plane) return std::nullopt;
    gp_Pln pl = s.Plane();
    if (f.Orientation() == TopAbs_REVERSED) {
        gp_Ax3 ax = pl.Position();
        ax.ZReverse();
        pl.SetPosition(ax);
    }
    return pl;
}

// Две разные грани ребра (в ориентации тела).
std::optional<std::pair<TopoDS_Face, TopoDS_Face>> edgeFaces(const TopoDS_Shape& body, const AncestorMap& ef,
                                                             const TopoDS_Edge& e) {
    if (!ef.Contains(e)) return std::nullopt;
    std::vector<TopoDS_Face> distinct;
    for (const auto& f : ef.FindFromKey(e)) {
        bool seen = false;
        for (const auto& d : distinct) seen = seen || d.IsSame(f);
        if (!seen) distinct.push_back(bodyFace(body, f));
    }
    if (distinct.size() != 2) return std::nullopt;
    return std::make_pair(distinct[0], distinct[1]);
}

TopoDS_Face polygonFace(const std::vector<gp_Pnt>& pts) {
    BRepBuilderAPI_MakePolygon poly;
    for (const auto& p : pts) poly.Add(p);
    poly.Close();
    BRepBuilderAPI_MakeFace mf(poly.Wire(), true);
    return mf.IsDone() ? mf.Face() : TopoDS_Face();
}

// Образы грани инструмента в результате булевой операции (сама грань или её Modified).
// Элементы target, которых нет в result и у которых нет Modified-образов, помечаются удалёнными
// (Generated-образы остаются: скругление, построенное из удалённой средней грани).
History withRemovals(const TopoDS_Shape& target, const TopoDS_Shape& result, const History& h) {
    ShapeMap res, in;
    TopExp::MapShapes(result, res);
    TopExp::MapShapes(target, in);
    for (int k = 1; k <= in.Extent(); ++k) {
        const TopoDS_Shape& s = in(k);
        const TopAbs_ShapeEnum t = s.ShapeType();
        if (t != TopAbs_FACE && t != TopAbs_EDGE && t != TopAbs_VERTEX) continue;
        if (res.Contains(s) || h->IsRemoved(s)) continue;
        bool modified = false;
        for (const auto& m : h->Modified(s)) modified = modified || res.Contains(m);
        if (!modified) h->Remove(s);
    }
    return h;
}

std::vector<TopoDS_Shape> toolImages(const TopoDS_Shape& result, const History& h, const TopoDS_Shape& toolFace) {
    ShapeMap res;
    TopExp::MapShapes(result, TopAbs_FACE, res);
    std::vector<TopoDS_Shape> out;
    if (res.Contains(toolFace)) out.push_back(toolFace);
    for (const auto& m : h->Modified(toolFace))
        if (res.Contains(m)) out.push_back(m);
    return out;
}

// Решение 3×3: строки rows, правая часть rhs.
std::optional<gp_XYZ> solve3(const gp_XYZ rows[3], const double rhs[3]) {
    gp_Mat m(rows[0], rows[1], rows[2]);
    m.Transpose();  // gp_Mat(c1, c2, c3) задаёт столбцы
    const double det = m.Determinant();
    if (std::abs(det) < 1e-12) return std::nullopt;
    m.Invert();
    return m * gp_XYZ(rhs[0], rhs[1], rhs[2]);
}

// Применение инструментов: Cut — cutTools, затем Fuse — fuseTools; грани скругления каждого
// инструмента (filletFaces[i]) становятся Generated(sources[i]).
struct ToolSet {
    std::vector<TopoDS_Shape> tools;
    std::vector<std::vector<TopoDS_Shape>> filletFaces;
    std::vector<TopoDS_Shape> sources;
};

Result<FeatureResult> applyToolSets(const TopoDS_Shape& target, const ToolSet& cut, const ToolSet& fuse,
                                    const char* what) {
    TopoDS_Shape body = target;
    History history = newHistory();
    FeatureResult out;
    for (int pass = 0; pass < 2; ++pass) {
        const ToolSet& ts = pass == 0 ? cut : fuse;
        if (ts.tools.empty()) continue;
        auto step = booleanWithHistory(pass == 0 ? kernel::BooleanType::Cut : kernel::BooleanType::Fuse, {body},
                                       ts.tools, true, true);
        if (!step) return Error{step.error().code, std::string(what) + ": " + step.error().message};
        for (std::size_t i = 0; i < ts.tools.size(); ++i)
            for (const auto& ff : ts.filletFaces[i])
                for (const auto& img : toolImages(step.value().shape, step.value().history, ff))
                    step.value().history->AddGenerated(ts.sources[i], img);
        mergeInto(history, step.value().history);
        body = step.value().shape;
        out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
    }
    if (std::string pr = checkSolidResult(body); !pr.empty())
        return Error{ErrorCode::OperationFailed, std::string(what) + " result rejected: " + pr};
    out.shape = body;
    out.history = withRemovals(target, body, history);
    return out;
}

// Поверхность «прямая в сечении» кругового ребра: плоскость, перпендикулярная оси, или
// цилиндр / конус с той же осью.
bool straightInMeridian(const TopoDS_Face& f, const gp_Ax1& axis) {
    BRepAdaptor_Surface s(f, false);
    const double angTol = 1e-7, linTol = 1e-6;
    auto coaxial = [&](const gp_Ax1& a) {
        return a.Direction().IsParallel(axis.Direction(), angTol) &&
               gp_Lin(axis).Distance(a.Location()) < linTol;
    };
    switch (s.GetType()) {
        case GeomAbs_Plane: return s.Plane().Axis().Direction().IsParallel(axis.Direction(), angTol);
        case GeomAbs_Cylinder: return coaxial(s.Cylinder().Axis());
        case GeomAbs_Cone: return coaxial(s.Cone().Axis());
        default: return false;
    }
}

}  // namespace

// ---------------------------------------------------------------- сечение коники и G2

namespace detail {

Result<FeatureResult> profiledFillet(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges,
                                     const FilletParams& params) {
    std::vector<TopoDS_Shape> input(edges.begin(), edges.end());
    auto chain = tangentChain(target, input);
    if (!chain) return chain.error();
    AncestorMap ef;
    TopExp::MapShapesAndAncestors(target, TopAbs_EDGE, TopAbs_FACE, ef);
    const double r = params.radius;
    ToolSet cut, fuse;
    try {
        for (std::size_t i = 0; i < chain.value().size(); ++i) {
            const TopoDS_Edge e = TopoDS::Edge(chain.value()[i]);
            const std::string tag = "edge #" + std::to_string(i);
            auto faces = edgeFaces(target, ef, e);
            if (!faces) return Error{ErrorCode::InvalidInput, tag + " is not shared by two faces"};
            const TopoDS_Face fA = faces->first, fB = faces->second;
            BRepAdaptor_Curve c(e);
            const double u0 = c.FirstParameter(), u1 = c.LastParameter();
            if (c.GetType() == GeomAbs_Line) {
                if (!planeOf(fA) || !planeOf(fB))
                    return Error{ErrorCode::Unsupported,
                                 tag + ": conic and curvature-continuous fillets of a straight edge need two planar faces"};
            } else if (c.GetType() == GeomAbs_Circle) {
                const gp_Ax1 axis = c.Circle().Axis();
                if (!straightInMeridian(fA, axis) || !straightInMeridian(fB, axis))
                    return Error{ErrorCode::Unsupported,
                                 tag + ": conic and curvature-continuous fillets of a circular edge need a plane, "
                                       "coaxial cylinder or cone on each side"};
            } else {
                return Error{ErrorCode::Unsupported,
                             tag + ": conic and curvature-continuous fillets need a straight or circular edge"};
            }
            gp_Pnt X;
            gp_Vec tv;
            c.D1(u0, X, tv);
            if (tv.Magnitude() < 1e-12) return Error{ErrorCode::InvalidInput, tag + " is degenerate"};
            const gp_Dir t(tv);
            const auto nA = outwardNormal(fA, X), nB = outwardNormal(fB, X);
            if (!nA || !nB) return Error{ErrorCode::OperationFailed, tag + ": face normal is not defined"};
            // Направления от ребра вдоль граней в плоскости сечения.
            auto alongFace = [&](const TopoDS_Face& f, const gp_Dir& n) -> std::optional<gp_Dir> {
                const gp_Dir d = t.Crossed(n);
                const double probe = 0.05 * r;
                if (onFace(f, X.Translated(gp_Vec(d) * probe), 1e-7)) return d;
                if (onFace(f, X.Translated(gp_Vec(d) * -probe), 1e-7)) return d.Reversed();
                return std::nullopt;
            };
            const auto dA = alongFace(fA, *nA), dB = alongFace(fB, *nB);
            if (!dA || !dB) return Error{ErrorCode::OperationFailed, tag + ": the faces are too narrow for the fillet"};
            const double phi = dA->Angle(*dB);
            if (phi < 1e-3 || phi > M_PI - 1e-3)
                return Error{ErrorCode::InvalidInput, tag + ": the faces meet tangentially, there is no corner to fillet"};
            const bool convex = gp_Vec(*dB).Dot(gp_Vec(*nA)) < 0;
            const double d = r / std::tan(phi / 2);
            const gp_Pnt PA = X.Translated(gp_Vec(*dA) * d), PB = X.Translated(gp_Vec(*dB) * d);
            if (!onFace(fA, PA, 1e-6) || !onFace(fB, PB, 1e-6))
                return Error{ErrorCode::OperationFailed,
                             tag + ": the fillet does not fit on the faces (radius " + std::to_string(r) + " is too large)"};
            Handle(Geom_BezierCurve) curve;
            if (params.profile == FilletProfile::Conic) {
                NCollection_Array1<gp_Pnt> poles(1, 3);
                poles(1) = PA;
                poles(2) = X;
                poles(3) = PB;
                NCollection_Array1<double> weights(1, 3);
                weights(1) = 1;
                weights(2) = params.rho / (1 - params.rho);
                weights(3) = 1;
                curve = new Geom_BezierCurve(poles, weights);
            } else {
                NCollection_Array1<gp_Pnt> poles(1, 5);
                poles(1) = PA;
                poles(2) = gp_Pnt((PA.XYZ() + X.XYZ()) / 2);
                poles(3) = X;
                poles(4) = gp_Pnt((PB.XYZ() + X.XYZ()) / 2);
                poles(5) = PB;
                curve = new Geom_BezierCurve(poles);
            }
            const double m = convex ? 1.0 : -1.0, h = d;
            const gp_Pnt QA = PA.Translated(gp_Vec(*nA) * (m * h)), QB = PB.Translated(gp_Vec(*nB) * (m * h));
            const gp_Pnt Q = X.Translated((gp_Vec(*nA) + gp_Vec(*nB)) * (m * h));
            const TopoDS_Edge curveEdge =
                BRepBuilderAPI_MakeEdge(Handle(Geom_Curve)(GeomConvert::CurveToBSplineCurve(curve))).Edge();
            BRepBuilderAPI_MakeWire wire;
            wire.Add(curveEdge);
            wire.Add(BRepBuilderAPI_MakeEdge(PB, QB).Edge());
            wire.Add(BRepBuilderAPI_MakeEdge(QB, Q).Edge());
            wire.Add(BRepBuilderAPI_MakeEdge(Q, QA).Edge());
            wire.Add(BRepBuilderAPI_MakeEdge(QA, PA).Edge());
            if (!wire.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": fillet section is not closed"};
            BRepBuilderAPI_MakeFace section(wire.Wire(), true);
            if (!section.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": fillet section is not planar"};
            TopoDS_Shape tool;
            std::vector<TopoDS_Shape> filletFaces;
            if (c.GetType() == GeomAbs_Line) {
                BRepPrimAPI_MakePrism prism(section.Face(), gp_Vec(X, c.Value(u1)));
                tool = prism.Shape();
                for (const auto& g : prism.Generated(curveEdge)) filletFaces.push_back(g);
            } else {
                BRepPrimAPI_MakeRevol revol(section.Face(), c.Circle().Axis(), u1 - u0);
                tool = revol.Shape();
                for (const auto& g : revol.Generated(curveEdge)) filletFaces.push_back(g);
            }
            ToolSet& ts = convex ? cut : fuse;
            ts.tools.push_back(tool);
            ts.filletFaces.push_back(filletFaces);
            ts.sources.push_back(e);
        }
        return applyToolSets(target, cut, fuse, "profiled fillet");
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("profiledFillet", e.what())};
    }
}

}  // namespace detail

// ---------------------------------------------------------------- «грань — грань»

Result<FeatureResult> faceFillet(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& facesA,
                                 const std::vector<TopoDS_Shape>& facesB, double radius, BallSide side) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (!(std::isfinite(radius) && radius > 0.0)) return Error{ErrorCode::InvalidInput, "fillet radius must be > 0"};
    if (facesA.empty() || facesB.empty())
        return Error{ErrorCode::InvalidInput, "face fillet needs faces in both sets"};
    std::vector<TopoDS_Face> A, B;
    for (int set = 0; set < 2; ++set) {
        const auto& in = set == 0 ? facesA : facesB;
        auto& out = set == 0 ? A : B;
        for (std::size_t i = 0; i < in.size(); ++i) {
            TopoDS_Face f;
            if (!in[i].IsNull() && in[i].ShapeType() == TopAbs_FACE) f = bodyFace(target, in[i]);
            if (f.IsNull())
                return Error{ErrorCode::InvalidInput, faceTag(set == 0 ? "set A" : "set B", i) + " is not a face of the body"};
            out.push_back(f);
        }
    }
    for (const auto& a : A)
        for (const auto& b : B)
            if (a.IsSame(b)) return Error{ErrorCode::InvalidInput, "a face is in both sets of the face fillet"};
    // Смежные наборы: общие рёбра.
    ShapeMap edgesA;
    for (const auto& a : A) TopExp::MapShapes(a, TopAbs_EDGE, edgesA);
    std::vector<TopoDS_Shape> common;
    ShapeMap taken;
    for (const auto& b : B)
        for (TopExp_Explorer ex(b, TopAbs_EDGE); ex.More(); ex.Next())
            if (edgesA.Contains(ex.Current()) && !BRep_Tool::Degenerated(TopoDS::Edge(ex.Current())) &&
                addNew(taken, ex.Current()))
                common.push_back(ex.Current());
    if (!common.empty()) {
        FilletParams p;
        p.radius = radius;
        auto res = filletEdges(target, common, p);
        if (!res) return res;
        FeatureResult out = std::move(res).value();
        // Сторона шара у смежных граней задана выпуклостью общего ребра.
        out.warnings.push_back("face fillet: the sets share " + std::to_string(common.size()) +
                               " edge(s), the shared edges are filleted");
        return out;
    }
    // Несмежные плоские наборы.
    auto commonPlane = [](const std::vector<TopoDS_Face>& fs, const char* set) -> Result<gp_Pln> {
        std::optional<gp_Pln> pl;
        for (std::size_t i = 0; i < fs.size(); ++i) {
            auto p = planeOf(fs[i]);
            if (!p)
                return Error{ErrorCode::Unsupported,
                             faceTag(set, i) + ": a fillet between faces that share no edge needs planar faces"};
            if (!pl) {
                pl = p;
                continue;
            }
            if (!p->Axis().Direction().IsEqual(pl->Axis().Direction(), 1e-7) || pl->Distance(p->Location()) > 1e-6)
                return Error{ErrorCode::Unsupported, faceTag(set, i) + " is not in the plane of the other faces of its set"};
        }
        return *pl;
    };
    auto plA = commonPlane(A, "set A");
    if (!plA) return plA.error();
    auto plB = commonPlane(B, "set B");
    if (!plB) return plB.error();
    const gp_Dir nA = plA.value().Axis().Direction(), nB = plB.value().Axis().Direction();
    const gp_Vec uv = gp_Vec(nA).Crossed(gp_Vec(nB));
    if (uv.Magnitude() < 1e-7)
        return Error{ErrorCode::Unsupported, "face fillet: the face sets are parallel (use a full round fillet)"};
    const gp_Dir u(uv);
    const double sigma = side == BallSide::Outside ? 1.0 : -1.0;
    const gp_Pnt a0 = plA.value().Location(), b0 = plB.value().Location();
    try {
        // Линия центров: пересечение плоскостей, смещённых на sigma·r.
        const gp_XYZ rows[3] = {nA.XYZ(), nB.XYZ(), u.XYZ()};
        const double rhs[3] = {nA.XYZ().Dot(a0.XYZ()) + sigma * radius, nB.XYZ().Dot(b0.XYZ()) + sigma * radius,
                               u.XYZ().Dot(a0.XYZ())};
        auto c0 = solve3(rows, rhs);
        if (!c0) return Error{ErrorCode::Unsupported, "face fillet: the face sets are parallel (use a full round fillet)"};
        // Участок, где существуют обе грани (проекции вершин на линию центров).
        auto range = [&](const std::vector<TopoDS_Face>& fs) {
            double lo = 1e300, hi = -1e300;
            for (const auto& f : fs)
                for (TopExp_Explorer vx(f, TopAbs_VERTEX); vx.More(); vx.Next()) {
                    const double s = (BRep_Tool::Pnt(TopoDS::Vertex(vx.Current())).XYZ() - *c0).Dot(u.XYZ());
                    lo = std::min(lo, s);
                    hi = std::max(hi, s);
                }
            return std::make_pair(lo, hi);
        };
        const auto rA = range(A), rB = range(B);
        const double s0 = std::max(rA.first, rB.first), s1 = std::min(rA.second, rB.second);
        if (!(s1 - s0 > 1e-6)) return Error{ErrorCode::OperationFailed, "face fillet: the face sets do not overlap along the fillet"};
        const gp_Pnt C(*c0 + u.XYZ() * s0);
        const gp_Pnt PA = C.Translated(gp_Vec(nA) * (-sigma * radius)), PB = C.Translated(gp_Vec(nB) * (-sigma * radius));
        const gp_XYZ rowsX[3] = {nA.XYZ(), nB.XYZ(), u.XYZ()};
        const double rhsX[3] = {nA.XYZ().Dot(a0.XYZ()), nB.XYZ().Dot(b0.XYZ()), u.XYZ().Dot(C.XYZ())};
        auto xs = solve3(rowsX, rhsX);
        if (!xs) return Error{ErrorCode::Unsupported, "face fillet: the face sets are parallel (use a full round fillet)"};
        const gp_Pnt X(*xs);
        if (gp_Vec(C, X).Dot(gp_Vec(C, PA)) <= 0 || gp_Vec(C, X).Dot(gp_Vec(C, PB)) <= 0)
            return Error{ErrorCode::OperationFailed, "face fillet: the ball cannot touch both faces on this side"};
        // Точки касания должны лежать на гранях наборов (посередине участка).
        const gp_Vec mid = gp_Vec(u) * ((s1 - s0) / 2);
        bool touchA = false, touchB = false;
        for (const auto& f : A) touchA = touchA || onFace(f, PA.Translated(mid), 1e-6);
        for (const auto& f : B) touchB = touchB || onFace(f, PB.Translated(mid), 1e-6);
        if (!touchA || !touchB)
            return Error{ErrorCode::OperationFailed, std::string("face fillet: the ball does not touch face set ") +
                                                         (touchA ? "B" : "A") + " inside its boundary"};
        const TopoDS_Face kite = polygonFace({C, PA, X, PB});
        if (kite.IsNull()) return Error{ErrorCode::OperationFailed, "face fillet: degenerate fillet section"};
        const TopoDS_Shape prism = BRepPrimAPI_MakePrism(kite, gp_Vec(u) * (s1 - s0)).Shape();
        const TopoDS_Shape ball = BRepPrimAPI_MakeCylinder(gp_Ax2(C, u), radius, s1 - s0).Shape();
        BRepAlgoAPI_Cut toolCut(prism, ball);
        if (!toolCut.IsDone()) return Error{ErrorCode::OperationFailed, "face fillet: fillet tool not built"};
        const TopoDS_Shape tool = toolCut.Shape();
        std::vector<TopoDS_Shape> filletFaces;
        for (TopExp_Explorer fx(tool, TopAbs_FACE); fx.More(); fx.Next())
            if (BRepAdaptor_Surface(TopoDS::Face(fx.Current()), false).GetType() == GeomAbs_Cylinder)
                filletFaces.push_back(fx.Current());
        ToolSet ts;
        ts.tools = {tool};
        ts.filletFaces = {filletFaces};
        ts.sources = {A.front()};
        return side == BallSide::Outside ? applyToolSets(target, {}, ts, "face fillet")
                                         : applyToolSets(target, ts, {}, "face fillet");
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("faceFillet", e.what())};
    }
}

// ---------------------------------------------------------------- полное скругление

// Полупространство плоскости (точка pt и нормаль nrm), содержащее точку inside.
TopoDS_Shape halfSpace(const gp_Pnt& pt, const gp_Dir& nrm, const gp_Pnt& inside, double extent) {
    const TopoDS_Face f = BRepBuilderAPI_MakeFace(gp_Pln(pt, nrm), -extent, extent, -extent, extent).Face();
    return BRepPrimAPI_MakeHalfSpace(f, inside).Solid();
}

// Выпуклое тело — пересечение полупространств planes[i] = {точка, нормаль, внутренняя точка}.
struct HalfPlane {
    gp_Pnt point;
    gp_Dir normal;
    gp_Pnt inside;
};
TopoDS_Shape convexOf(const std::vector<HalfPlane>& planes, const gp_Pnt& seedCenter, double extent) {
    TopoDS_Shape body = BRepPrimAPI_MakeBox(gp_Pnt(seedCenter.X() - extent, seedCenter.Y() - extent, seedCenter.Z() - extent),
                                            2 * extent, 2 * extent, 2 * extent)
                            .Shape();
    for (const auto& h : planes) {
        BRepAlgoAPI_Common common(body, halfSpace(h.point, h.normal, h.inside, 4 * extent));
        if (!common.IsDone() || common.HasErrors()) return TopoDS_Shape();
        body = common.Shape();
    }
    return body;
}

// Решение 4×4 методом Гаусса с выбором главного элемента.
std::optional<std::array<double, 4>> solve4(std::array<std::array<double, 5>, 4> a) {
    for (int c = 0; c < 4; ++c) {
        int piv = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::abs(a[r][c]) > std::abs(a[piv][c])) piv = r;
        if (std::abs(a[piv][c]) < 1e-12) return std::nullopt;
        std::swap(a[c], a[piv]);
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double k = a[r][c] / a[c][c];
            for (int j = c; j < 5; ++j) a[r][j] -= k * a[c][j];
        }
    }
    return std::array<double, 4>{a[0][4] / a[0][0], a[1][4] / a[1][1], a[2][4] / a[2][2], a[3][4] / a[3][3]};
}

// Полное скругление между непараллельными боковыми гранями: шар, касающийся трёх плоскостей.
// Три плоскости с общим направлением (грани ребра с уклоном) — цилиндр постоянного радиуса, три
// независимые плоскости (ребро сужается по длине) — конус с вершиной в общей точке плоскостей:
// центры шаров c(ρ) = A + ρ·e, n_i·(c − p_i) = −σρ, касание F_i = c + σρ·n_i. Инструмент — выпуклая
// область между боковыми плоскостями, за хордой касания и до средней плоскости (со сдвигом наружу)
// без цилиндра или конуса; у ребра (σ = 1) снимается, у паза (σ = −1) — заполняется.
static Result<FeatureResult> fullRoundTapered(const TopoDS_Shape& target, const TopoDS_Face f[3], const gp_Pln pl[3]) {
    const gp_Dir n[3] = {pl[0].Axis().Direction(), pl[1].Axis().Direction(), pl[2].Axis().Direction()};  // боковая 1, средняя, боковая 2
    const gp_Pnt p[3] = {pl[0].Location(), pl[1].Location(), pl[2].Location()};
    if (gp_Vec(n[0]).Crossed(gp_Vec(n[2])).Magnitude() < 1e-7)
        return Error{ErrorCode::Unsupported, "full round fillet: the side faces must face away from each other"};
    if (gp_Vec(n[0]).Crossed(gp_Vec(n[1])).Magnitude() < 1e-7 || gp_Vec(n[2]).Crossed(gp_Vec(n[1])).Magnitude() < 1e-7)
        return Error{ErrorCode::InvalidInput, "full round fillet: the middle face is parallel to the side faces"};
    try {
        // Сторона шара: у ребра центр внутри материала (σ = 1), у паза — снаружи (σ = −1).
        gp_XYZ g(0, 0, 0);
        int nv = 0;
        for (TopExp_Explorer vx(f[1], TopAbs_VERTEX); vx.More(); vx.Next(), ++nv)
            g += BRep_Tool::Pnt(TopoDS::Vertex(vx.Current())).XYZ();
        if (nv == 0) return Error{ErrorCode::InvalidInput, "full round fillet: the middle face has no length"};
        g /= nv;
        const double t1 = gp_Vec(n[0]).Dot(gp_Vec(p[0], gp_Pnt(g))), t2 = gp_Vec(n[2]).Dot(gp_Vec(p[2], gp_Pnt(g)));
        double sigma = 0;
        if (t1 < -1e-9 && t2 < -1e-9) sigma = 1;
        if (t1 > 1e-9 && t2 > 1e-9) sigma = -1;
        if (sigma == 0)
            return Error{ErrorCode::Unsupported, "full round fillet: the middle face does not lie between the side faces"};
        const gp_XYZ rows[3] = {n[0].XYZ(), n[1].XYZ(), n[2].XYZ()};
        const double det = gp_Mat(rows[0], rows[1], rows[2]).Determinant();
        Bnd_Box bb;
        BRepBndLib::Add(target, bb);
        const double extent = 4 * std::max(1.0, std::sqrt(bb.SquareExtent()));
        std::vector<HalfPlane> region;
        TopoDS_Shape round;  // цилиндр или конус
        GeomAbs_SurfaceType roundType;
        gp_Pnt cMid;
        double rhoMid = 0;
        gp_Pnt Fchord[3];  // три точки плоскости хорды
        if (std::abs(det) < 1e-9) {
            // Цилиндр: плоскости параллельны одному направлению u.
            const gp_Dir u(gp_Vec(n[0]).Crossed(gp_Vec(n[2])));
            if (std::abs(gp_Vec(n[1]).Dot(gp_Vec(u))) > 1e-7)
                return Error{ErrorCode::Unsupported, "full round fillet: the faces are not parallel to one direction"};
            std::array<std::array<double, 5>, 4> a{};
            for (int i = 0; i < 3; ++i) {
                a[i] = {n[i].X(), n[i].Y(), n[i].Z(), sigma, gp_Vec(n[i]).Dot(gp_Vec(gp_Pnt(0, 0, 0), p[i]))};
            }
            a[3] = {u.X(), u.Y(), u.Z(), 0.0, gp_Vec(u).Dot(gp_Vec(gp_Pnt(0, 0, 0), p[1]))};
            auto x = solve4(a);
            if (!x || !((*x)[3] > 1e-9))
                return Error{ErrorCode::OperationFailed, "full round fillet: no ball touches the three faces on the side of the material"};
            const double rho = (*x)[3];
            const gp_XYZ c0((*x)[0], (*x)[1], (*x)[2]);
            double l = 1e300, h = -1e300;
            for (TopExp_Explorer vx(f[1], TopAbs_VERTEX); vx.More(); vx.Next()) {
                const double sv = (BRep_Tool::Pnt(TopoDS::Vertex(vx.Current())).XYZ() - c0).Dot(u.XYZ());
                l = std::min(l, sv);
                h = std::max(h, sv);
            }
            if (!(h - l > 1e-6)) return Error{ErrorCode::InvalidInput, "full round fillet: the middle face has no length"};
            const gp_Pnt C(c0 + u.XYZ() * l);
            const gp_Vec mid = gp_Vec(u) * ((h - l) / 2);
            const gp_Pnt F1 = C.Translated(gp_Vec(n[0]) * (sigma * rho)), F2 = C.Translated(gp_Vec(n[2]) * (sigma * rho));
            if (!onFace(f[0], F1.Translated(mid), 1e-6) || !onFace(f[2], F2.Translated(mid), 1e-6))
                return Error{ErrorCode::OperationFailed,
                             "full round fillet: the side faces end before the tangent line (the faces are shorter than half the width)"};
            const double ext = sigma > 0 ? std::max(h - l, 1.0) : 0.0;  // у ребра инструмент выходит за торцы
            const gp_Pnt Cs = C.Translated(gp_Vec(u) * -ext);
            const double span = (h - l) + 2 * ext;
            round = BRepPrimAPI_MakeCylinder(gp_Ax2(Cs, u), rho, span).Shape();
            roundType = GeomAbs_Cylinder;
            cMid = C.Translated(mid);
            rhoMid = rho;
            Fchord[0] = F1.Translated(mid);
            Fchord[1] = F2.Translated(mid);
            Fchord[2] = F1.Translated(mid).Translated(gp_Vec(u));
            region.push_back({Cs, gp_Dir(u), C.Translated(mid)});
            region.push_back({Cs.Translated(gp_Vec(u) * span), gp_Dir(u).Reversed(), C.Translated(mid)});
        } else {
            // Конус: плоскости независимы, вершина — их общая точка.
            const double rhsA[3] = {n[0].XYZ().Dot(p[0].XYZ()), n[1].XYZ().Dot(p[1].XYZ()), n[2].XYZ().Dot(p[2].XYZ())};
            const double rhsE[3] = {-sigma, -sigma, -sigma};
            auto A = solve3(rows, rhsA);
            auto E = solve3(rows, rhsE);
            if (!A || !E) return Error{ErrorCode::Unsupported, "full round fillet: the three faces do not meet at a point"};
            const gp_Pnt apex(*A);
            const gp_Vec e(*E);
            const double e2 = e.SquareMagnitude();
            // Отрезок линии касания средней плоскости (образующая через вершину) внутри средней грани.
            const gp_Vec gen = e + gp_Vec(n[1]) * sigma;
            double reach = 0;
            for (TopExp_Explorer vx(f[1], TopAbs_VERTEX); vx.More(); vx.Next())
                reach = std::max(reach, apex.Distance(BRep_Tool::Pnt(TopoDS::Vertex(vx.Current()))));
            const double rMax = 2 * reach / std::max(gen.Magnitude(), 1e-9);
            auto inFace = [&](double rho) { return onFace(f[1], apex.Translated(gen * rho), 1e-7); };
            const int steps = 4000;
            double first = -1, last = -1;
            for (int i = 1; i <= steps; ++i) {
                const double rho = rMax * i / steps;
                if (!inFace(rho)) continue;
                if (first < 0) first = rho;
                last = rho;
            }
            if (first < 0) return Error{ErrorCode::OperationFailed, "full round fillet: the tangent line misses the middle face"};
            auto refine = [&](double out, double in) {
                for (int k = 0; k < 50; ++k) {
                    const double mid = 0.5 * (out + in);
                    (inFace(mid) ? in : out) = mid;
                }
                return in;
            };
            const double l = first > rMax / steps ? refine(first - rMax / steps, first) : first;
            const double h = last < rMax ? refine(last + rMax / steps, last) : last;
            if (!(l > 1e-9))
                return Error{ErrorCode::OperationFailed,
                             "full round fillet: the tangent balls shrink to a point inside the middle face (the faces converge)"};
            if (!(h - l > 1e-6)) return Error{ErrorCode::InvalidInput, "full round fillet: the middle face has no length"};
            auto centre = [&](double rho) { return apex.Translated(e * rho); };
            {
                const double rho = 0.5 * (l + h);
                const gp_Pnt c = centre(rho);
                if (!onFace(f[0], c.Translated(gp_Vec(n[0]) * (sigma * rho)), 1e-6) ||
                    !onFace(f[2], c.Translated(gp_Vec(n[2]) * (sigma * rho)), 1e-6))
                    return Error{ErrorCode::OperationFailed,
                                 "full round fillet: the side faces end before the tangent line (the faces are shorter than half the width)"};
            }
            const double ext = sigma > 0 ? (h - l) : 0.0;
            const double rl = std::max(l - ext, 1e-3 * l), rh = h + ext;
            const double tanA = 1.0 / std::sqrt(e2 - 1.0);  // sin(полуугла) = 1/|e|
            const double len = std::sqrt(e2);
            round = BRepPrimAPI_MakeCone(gp_Ax2(centre(rl), gp_Dir(e)), rl * len * tanA, rh * len * tanA, (rh - rl) * len).Shape();
            roundType = GeomAbs_Cone;
            rhoMid = 0.5 * (l + h);
            cMid = centre(rhoMid);
            const gp_Pnt F1 = cMid.Translated(gp_Vec(n[0]) * (sigma * rhoMid)), F2 = cMid.Translated(gp_Vec(n[2]) * (sigma * rhoMid));
            Fchord[0] = apex;
            Fchord[1] = F1;
            Fchord[2] = F2;
            region.push_back({centre(rl), gp_Dir(e), cMid});
            region.push_back({centre(rh), gp_Dir(e).Reversed(), cMid});
        }
        // Боковые плоскости, сторона шара (центр), хорда (сторона средней грани) и средняя плоскость со сдвигом наружу.
        region.push_back({p[0], n[0], cMid});
        region.push_back({p[2], n[2], cMid});
        const gp_Pnt FM = cMid.Translated(gp_Vec(n[1]) * (sigma * rhoMid));
        gp_Vec chordN = gp_Vec(Fchord[0], Fchord[1]).Crossed(gp_Vec(Fchord[0], Fchord[2]));
        if (chordN.Magnitude() < 1e-12) return Error{ErrorCode::OperationFailed, "full round fillet: degenerate section"};
        region.push_back({Fchord[0], gp_Dir(chordN), FM});
        const double shift = sigma * std::max(1.0, rhoMid);
        region.push_back({p[1].Translated(gp_Vec(n[1]) * shift), n[1], cMid});
        const TopoDS_Shape wedge = convexOf(region, cMid, extent);
        if (wedge.IsNull()) return Error{ErrorCode::OperationFailed, "full round fillet: tool not built"};
        BRepAlgoAPI_Cut tc(wedge, round);
        if (!tc.IsDone() || tc.HasErrors()) return Error{ErrorCode::OperationFailed, "full round fillet: tool not built"};
        const TopoDS_Shape tool = tc.Shape();
        std::vector<TopoDS_Shape> filletFaces;
        for (TopExp_Explorer fx(tool, TopAbs_FACE); fx.More(); fx.Next())
            if (BRepAdaptor_Surface(TopoDS::Face(fx.Current()), false).GetType() == roundType) filletFaces.push_back(fx.Current());
        if (filletFaces.empty()) return Error{ErrorCode::OperationFailed, "full round fillet: tool not built"};
        ToolSet ts;
        ts.tools = {tool};
        ts.filletFaces = {filletFaces};
        ts.sources = {f[1]};
        auto res = sigma > 0 ? applyToolSets(target, ts, {}, "full round fillet") : applyToolSets(target, {}, ts, "full round fillet");
        if (!res) return res;
        ShapeMap resFaces;
        TopExp::MapShapes(res.value().shape, TopAbs_FACE, resFaces);
        bool middleLeft = resFaces.Contains(f[1]);
        for (const auto& mod : res.value().history->Modified(f[1])) middleLeft = middleLeft || resFaces.Contains(mod);
        if (middleLeft) return Error{ErrorCode::OperationFailed, "full round fillet: the middle face is not fully replaced"};
        return res;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("fullRoundFillet", e.what())};
    }
}

Result<FeatureResult> fullRoundFillet(const TopoDS_Shape& target, const TopoDS_Shape& side1, const TopoDS_Shape& middle,
                                      const TopoDS_Shape& side2) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    const TopoDS_Shape in[3] = {side1, middle, side2};
    const char* names[3] = {"side face 1", "middle face", "side face 2"};
    TopoDS_Face f[3];
    gp_Pln pl[3];
    for (int k = 0; k < 3; ++k) {
        if (!in[k].IsNull() && in[k].ShapeType() == TopAbs_FACE) f[k] = bodyFace(target, in[k]);
        if (f[k].IsNull()) return Error{ErrorCode::InvalidInput, std::string("full round fillet: ") + names[k] + " is not a face of the body"};
        auto p = planeOf(f[k]);
        if (!p) return Error{ErrorCode::Unsupported, std::string("full round fillet: ") + names[k] + " must be planar"};
        pl[k] = *p;
    }
    if (f[0].IsSame(f[1]) || f[1].IsSame(f[2]) || f[0].IsSame(f[2]))
        return Error{ErrorCode::InvalidInput, "full round fillet needs three different faces"};
    auto adjacent = [](const TopoDS_Face& a, const TopoDS_Face& b) {
        ShapeMap ea;
        TopExp::MapShapes(a, TopAbs_EDGE, ea);
        for (TopExp_Explorer ex(b, TopAbs_EDGE); ex.More(); ex.Next())
            if (ea.Contains(ex.Current())) return true;
        return false;
    };
    if (!adjacent(f[0], f[1]) || !adjacent(f[2], f[1]))
        return Error{ErrorCode::InvalidInput, "full round fillet: both side faces must share an edge with the middle face"};
    const gp_Dir n1 = pl[0].Axis().Direction(), nM = pl[1].Axis().Direction(), n2 = pl[2].Axis().Direction();
    if (!n1.IsOpposite(n2, 1e-7)) return fullRoundTapered(target, f, pl);
    const gp_Vec uv = gp_Vec(n1).Crossed(gp_Vec(nM));
    if (uv.Magnitude() < 1e-7)
        return Error{ErrorCode::InvalidInput, "full round fillet: the middle face is parallel to the side faces"};
    const gp_Dir u(uv);
    const gp_Pnt p1 = pl[0].Location(), p2 = pl[2].Location(), pM = pl[1].Location();
    const double gap = gp_Vec(n1).Dot(gp_Vec(p1, p2));  // < 0: S2 позади S1 (ребро), > 0 — паз
    const double w = std::abs(gap);
    if (w < 1e-7) return Error{ErrorCode::InvalidInput, "full round fillet: the side faces are coplanar"};
    const double sigma = gap < 0 ? 1.0 : -1.0;  // 1: шар в материале (срез), -1: шар снаружи (добавление)
    const double rho = w / 2;
    try {
        // Центр: средняя плоскость и плоскость, смещённая от средней грани на rho.
        const gp_XYZ rows[3] = {n1.XYZ(), nM.XYZ(), u.XYZ()};
        const double rhs[3] = {n1.XYZ().Dot(p1.XYZ()) - sigma * rho, nM.XYZ().Dot(pM.XYZ()) - sigma * rho,
                               u.XYZ().Dot(pM.XYZ())};
        auto c0 = solve3(rows, rhs);
        if (!c0) return Error{ErrorCode::InvalidInput, "full round fillet: the middle face is parallel to the side faces"};
        double lo = 1e300, hi = -1e300;
        for (TopExp_Explorer vx(f[1], TopAbs_VERTEX); vx.More(); vx.Next()) {
            const double s = (BRep_Tool::Pnt(TopoDS::Vertex(vx.Current())).XYZ() - *c0).Dot(u.XYZ());
            lo = std::min(lo, s);
            hi = std::max(hi, s);
        }
        if (!(hi - lo > 1e-6)) return Error{ErrorCode::InvalidInput, "full round fillet: the middle face has no length"};
        const gp_Pnt C(*c0 + u.XYZ() * lo);
        const gp_Pnt F1 = C.Translated(gp_Vec(n1) * (sigma * rho)), F2 = C.Translated(gp_Vec(n2) * (sigma * rho));
        const gp_Vec midShift = gp_Vec(u) * ((hi - lo) / 2);
        if (!onFace(f[0], F1.Translated(midShift), 1e-6) || !onFace(f[2], F2.Translated(midShift), 1e-6))
            return Error{ErrorCode::OperationFailed,
                         "full round fillet: the side faces end before the tangent line (the faces are shorter than half the width)"};
        // Направление вдоль боковых граней к средней грани.
        gp_Vec m = gp_Vec(nM) - gp_Vec(n1) * gp_Vec(nM).Dot(gp_Vec(n1));
        if (m.Magnitude() < 1e-9) return Error{ErrorCode::InvalidInput, "full round fillet: the middle face is parallel to the side faces"};
        m.Normalize();
        m *= sigma;
        // Длина до средней грани и запас за ней.
        const double reach = std::abs(gp_Vec(nM).Dot(gp_Vec(F1, pM)) / gp_Vec(nM).Dot(m)) + rho;
        const gp_Pnt T1 = F1.Translated(m * reach), T2 = F2.Translated(m * reach);
        const TopoDS_Face section = polygonFace({F1, T1, T2, F2});
        if (section.IsNull()) return Error{ErrorCode::OperationFailed, "full round fillet: degenerate section"};
        const TopoDS_Shape prism = BRepPrimAPI_MakePrism(section, gp_Vec(u) * (hi - lo)).Shape();
        const TopoDS_Shape ball = BRepPrimAPI_MakeCylinder(gp_Ax2(C, u), rho, hi - lo).Shape();
        // Область сечения за хордой касания без круга: у ребра она снимается, у паза —
        // заполняется (между дном, стенками и шаром).
        BRepAlgoAPI_Cut tc(prism, ball);
        if (!tc.IsDone()) return Error{ErrorCode::OperationFailed, "full round fillet: tool not built"};
        const TopoDS_Shape tool = tc.Shape();
        std::vector<TopoDS_Shape> filletFaces;
        for (TopExp_Explorer fx(tool, TopAbs_FACE); fx.More(); fx.Next())
            if (BRepAdaptor_Surface(TopoDS::Face(fx.Current()), false).GetType() == GeomAbs_Cylinder)
                filletFaces.push_back(fx.Current());
        ToolSet ts;
        ts.tools = {tool};
        ts.filletFaces = {filletFaces};
        ts.sources = {f[1]};
        auto res = sigma > 0 ? applyToolSets(target, ts, {}, "full round fillet")
                             : applyToolSets(target, {}, ts, "full round fillet");
        if (!res) return res;
        // Средняя грань заменена: в результате её нет.
        ShapeMap resFaces;
        TopExp::MapShapes(res.value().shape, TopAbs_FACE, resFaces);
        bool middleLeft = resFaces.Contains(f[1]);
        for (const auto& mod : res.value().history->Modified(f[1])) middleLeft = middleLeft || resFaces.Contains(mod);
        if (middleLeft)
            return Error{ErrorCode::OperationFailed, "full round fillet: the middle face is not fully replaced"};
        return res;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("fullRoundFillet", e.what())};
    }
}

// ---------------------------------------------------------------- отступы в вершине

namespace detail {

namespace {

// Объединение историй двух путей от target к одному результату.
History unionHistory(const TopoDS_Shape& target, const TopoDS_Shape& result, const std::vector<History>& paths,
                     const TopoDS_Shape& skipGenerated) {
    ShapeMap res, in;
    TopExp::MapShapes(result, res);
    TopExp::MapShapes(target, in);
    History h = newHistory();
    for (int k = 1; k <= in.Extent(); ++k) {
        const TopoDS_Shape& s = in(k);
        if (s.ShapeType() != TopAbs_FACE && s.ShapeType() != TopAbs_EDGE && s.ShapeType() != TopAbs_VERTEX) continue;
        ShapeMap mods, gens;
        for (const auto& p : paths) {
            for (const auto& m : p->Modified(s))
                if (res.Contains(m)) mods.Add(m);
            if (!skipGenerated.IsNull() && s.IsSame(skipGenerated)) continue;
            for (const auto& g : p->Generated(s))
                if (res.Contains(g)) gens.Add(g);
        }
        for (int i = 1; i <= mods.Extent(); ++i) h->AddModified(s, mods(i));
        for (int i = 1; i <= gens.Extent(); ++i) h->AddGenerated(s, gens(i));
        if (mods.IsEmpty() && !res.Contains(s)) h->Remove(s);
    }
    return h;
}

}  // namespace

Result<FeatureResult> applySetbacks(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges,
                                    const FilletParams& params, const FeatureResult& filleted) {
    (void)edges;
    const double r = params.radius, sb = params.setback;
    AncestorMap vf, ve;
    TopExp::MapShapesAndAncestors(target, TopAbs_VERTEX, TopAbs_FACE, vf);
    TopExp::MapShapesAndAncestors(target, TopAbs_VERTEX, TopAbs_EDGE, ve);
    TopoDS_Shape R = filleted.shape;
    History hR = detail::copyHistory(filleted.history);
    std::vector<History> extraGenerated;
    try {
        for (std::size_t iv = 0; iv < params.setbackVertices.size(); ++iv) {
            const std::string tag = "setback vertex #" + std::to_string(iv);
            const TopoDS_Shape& vs = params.setbackVertices[iv];
            if (vs.IsNull() || vs.ShapeType() != TopAbs_VERTEX || !ve.Contains(vs))
                return Error{ErrorCode::InvalidInput, tag + " is not a vertex of the target body"};
            const TopoDS_Vertex V = TopoDS::Vertex(vs);
            const gp_Pnt pV = BRep_Tool::Pnt(V);
            std::vector<TopoDS_Edge> E;
            for (const auto& e : ve.FindFromKey(V)) {
                bool dup = false;
                for (const auto& x : E) dup = dup || x.IsSame(e);
                if (!dup && !BRep_Tool::Degenerated(TopoDS::Edge(e))) E.push_back(TopoDS::Edge(e));
            }
            std::vector<TopoDS_Face> F;
            for (const auto& f : vf.FindFromKey(V)) {
                bool dup = false;
                for (const auto& x : F) dup = dup || x.IsSame(f);
                if (!dup) F.push_back(bodyFace(target, f));
            }
            if (E.size() != 3 || F.size() != 3)
                return Error{ErrorCode::Unsupported, tag + ": a setback needs a vertex of three edges and three faces"};
            std::vector<gp_Pln> P(3);
            for (int k = 0; k < 3; ++k) {
                auto p = planeOf(F[k]);
                if (!p) return Error{ErrorCode::Unsupported, tag + ": a setback needs planar faces at the vertex"};
                P[k] = *p;
            }
            // Рёбра: прямые, скруглены, направление от вершины.
            gp_Dir t[3];
            gp_Pnt Ept[3];
            TopoDS_Face fil[3];
            for (int k = 0; k < 3; ++k) {
                BRepAdaptor_Curve c(E[k]);
                if (c.GetType() != GeomAbs_Line) return Error{ErrorCode::Unsupported, tag + ": a setback needs straight edges"};
                const gp_Pnt a = BRep_Tool::Pnt(TopExp::FirstVertex(E[k])), b = BRep_Tool::Pnt(TopExp::LastVertex(E[k]));
                const gp_Pnt far = a.Distance(pV) > b.Distance(pV) ? a : b;
                const double len = far.Distance(pV);
                if (!(sb < len - r))
                    return Error{ErrorCode::InvalidInput, tag + ": setback " + std::to_string(sb) + " is too large for edge #" + std::to_string(k)};
                t[k] = gp_Dir(gp_Vec(pV, far));
                Ept[k] = pV.Translated(gp_Vec(t[k]) * sb);
                for (const auto& g : hR->Generated(E[k]))
                    if (g.ShapeType() == TopAbs_FACE && fil[k].IsNull()) fil[k] = TopoDS::Face(g);
                if (fil[k].IsNull())
                    return Error{ErrorCode::InvalidInput, tag + ": every edge at the vertex must be filleted"};
            }
            // Выпуклость вершины.
            {
                BRepClass3d_SolidClassifier cls(target);
                const gp_Vec out = -(gp_Vec(t[0]) + gp_Vec(t[1]) + gp_Vec(t[2]));
                cls.Perform(pV.Translated(out.Normalized() * (0.05 * r)), 1e-7);
                if (cls.State() != TopAbs_OUT) return Error{ErrorCode::Unsupported, tag + ": a setback needs a convex vertex"};
            }
            // Дуги сечения скруглений плоскостями отступа.
            TopoDS_Edge arc[3];
            TopoDS_Face planeFace[3];
            const double L = 10 * (sb + r);
            for (int k = 0; k < 3; ++k) {
                const gp_Pln cutPl(Ept[k], t[k]);
                planeFace[k] = BRepBuilderAPI_MakeFace(cutPl, -L, L, -L, L).Face();
                BRepAlgoAPI_Section sec(fil[k], planeFace[k], false);
                sec.ComputePCurveOn1(true);
                sec.Approximation(true);
                sec.Build();
                if (!sec.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": fillet section failed"};
                int n = 0;
                for (TopExp_Explorer ex(sec.Shape(), TopAbs_EDGE); ex.More(); ex.Next(), ++n) arc[k] = TopoDS::Edge(ex.Current());
                if (n != 1)
                    return Error{ErrorCode::OperationFailed,
                                 tag + ": the setback plane of edge #" + std::to_string(k) + " does not cut its fillet in one arc"};
                // Угловая заплатка скругления не должна доходить до плоскости отступа.
                for (const auto& g : hR->Generated(V)) {
                    if (g.ShapeType() != TopAbs_FACE) continue;
                    BRepAlgoAPI_Section s2(g, planeFace[k], true);
                    if (s2.IsDone() && TopExp_Explorer(s2.Shape(), TopAbs_EDGE).More())
                        return Error{ErrorCode::OperationFailed, tag + ": setback " + std::to_string(sb) +
                                                                     " is too small, it must exceed the corner of the fillets"};
                }
            }
            // Концы дуг на гранях.
            auto endOn = [&](int k, int face) -> std::optional<gp_Pnt> {
                for (const gp_Pnt& p : {BRep_Tool::Pnt(TopExp::FirstVertex(arc[k])), BRep_Tool::Pnt(TopExp::LastVertex(arc[k]))})
                    if (P[face].Distance(p) < 1e-5) return p;
                return std::nullopt;
            };
            // Грань f содержит рёбра j и k.
            auto edgesOfFace = [&](int f, int& j, int& k) {
                ShapeMap fe;
                TopExp::MapShapes(F[f], TopAbs_EDGE, fe);
                j = k = -1;
                for (int i = 0; i < 3; ++i)
                    if (fe.Contains(E[i])) (j < 0 ? j : k) = i;
                return j >= 0 && k >= 0;
            };
            std::vector<TopoDS_Face> kFaces;
            TopoDS_Edge seg[3];  // V → E_k
            for (int k = 0; k < 3; ++k) seg[k] = BRepBuilderAPI_MakeEdge(pV, Ept[k]).Edge();
            BRepFill_Filling fill(3, 25, 4, false, 1e-6, 1e-6, 1e-2, 0.1, 9, 30);
            std::vector<TopoDS_Edge> curves;
            std::vector<TopoDS_Face> curveSupports;
            for (int f = 0; f < 3; ++f) {
                int j, k;
                if (!edgesOfFace(f, j, k)) return Error{ErrorCode::Unsupported, tag + ": a face at the vertex does not hold two of its edges"};
                const auto Qj = endOn(j, f), Qk = endOn(k, f);
                if (!Qj || !Qk) return Error{ErrorCode::OperationFailed, tag + ": the fillet does not end on the faces of the vertex"};
                const double a = 0.4 * Qj->Distance(*Qk);
                NCollection_Array1<gp_Pnt> poles(1, 4);
                poles(1) = *Qj;
                poles(2) = Qj->Translated(gp_Vec(t[j]) * -a);
                poles(3) = Qk->Translated(gp_Vec(t[k]) * -a);
                poles(4) = *Qk;
                const TopoDS_Edge cv = BRepBuilderAPI_MakeEdge(Handle(Geom_BezierCurve)(new Geom_BezierCurve(poles))).Edge();
                BRepBuilderAPI_MakeWire w;
                w.Add(seg[j]);
                w.Add(BRepBuilderAPI_MakeEdge(Ept[j], *Qj).Edge());
                w.Add(cv);
                w.Add(BRepBuilderAPI_MakeEdge(*Qk, Ept[k]).Edge());
                w.Add(seg[k]);
                if (!w.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": corner face outline is not closed"};
                BRepBuilderAPI_MakeFace mf(P[f], w.Wire(), true);
                if (!mf.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": corner face not built"};
                kFaces.push_back(mf.Face());
                curves.push_back(cv);
                curveSupports.push_back(mf.Face());
            }
            for (int k = 0; k < 3; ++k) {
                const gp_Pnt a = BRep_Tool::Pnt(TopExp::FirstVertex(arc[k])), b = BRep_Tool::Pnt(TopExp::LastVertex(arc[k]));
                BRepBuilderAPI_MakeWire w;
                w.Add(BRepBuilderAPI_MakeEdge(Ept[k], a).Edge());
                w.Add(arc[k]);
                w.Add(BRepBuilderAPI_MakeEdge(b, Ept[k]).Edge());
                if (!w.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": setback section outline is not closed"};
                BRepBuilderAPI_MakeFace mf(gp_Pln(Ept[k], t[k]), w.Wire(), true);
                if (!mf.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": setback section face not built"};
                kFaces.push_back(mf.Face());
                fill.Add(arc[k], fil[k], GeomAbs_G1, true);
            }
            for (std::size_t c = 0; c < curves.size(); ++c) fill.Add(curves[c], curveSupports[c], GeomAbs_G1, true);
            fill.Build();
            if (!fill.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": corner patch (BRepFill_Filling) not built"};
            const TopoDS_Face patch = fill.Face();
            if (fill.G0Error() > 1e-3 || fill.G1Error() > 0.05)
                return Error{ErrorCode::OperationFailed, tag + ": corner patch deviates from its boundary (G0 " +
                                                             std::to_string(fill.G0Error()) + ", G1 " + std::to_string(fill.G1Error()) + ")"};
            kFaces.push_back(patch);
            BRepBuilderAPI_Sewing sew(1e-4);
            for (const auto& f : kFaces) sew.Add(f);
            sew.Perform();
            TopoDS_Shell shellK;
            for (TopExp_Explorer ex(sew.SewedShape(), TopAbs_SHELL); ex.More(); ex.Next()) {
                if (!shellK.IsNull()) return Error{ErrorCode::OperationFailed, tag + ": corner region is not one shell"};
                shellK = TopoDS::Shell(ex.Current());
            }
            if (shellK.IsNull() || !BRep_Tool::IsClosed(shellK))
                return Error{ErrorCode::OperationFailed, tag + ": corner region is not closed"};
            BRepBuilderAPI_MakeSolid ms(shellK);
            Handle(ShapeFix_Solid) fix = new ShapeFix_Solid(ms.Solid());
            fix->Perform();
            const TopoDS_Shape K = fix->Solid();
            if (!(volumeOf(K) > 0)) return Error{ErrorCode::OperationFailed, tag + ": corner region has no volume"};
            // Окрестность вершины: параллелепипед t_i·(x − V) ∈ [−3·sb, sb].
            gp_XYZ rows[3] = {t[0].XYZ(), t[1].XYZ(), t[2].XYZ()};
            auto corner = [&](double a, double b, double c) -> std::optional<gp_Pnt> {
                const double rhs[3] = {a + t[0].XYZ().Dot(pV.XYZ()), b + t[1].XYZ().Dot(pV.XYZ()), c + t[2].XYZ().Dot(pV.XYZ())};
                auto x = solve3(rows, rhs);
                if (!x) return std::nullopt;
                return gp_Pnt(*x);
            };
            const double lo = -3 * sb;
            const auto c000 = corner(lo, lo, lo), c100 = corner(sb, lo, lo), c110 = corner(sb, sb, lo), c010 = corner(lo, sb, lo),
                       c001 = corner(lo, lo, sb);
            if (!c000 || !c100 || !c110 || !c010 || !c001)
                return Error{ErrorCode::Unsupported, tag + ": the edges at the vertex are coplanar"};
            const TopoDS_Face base = polygonFace({*c000, *c100, *c110, *c010});
            const TopoDS_Shape Z = BRepPrimAPI_MakePrism(base, gp_Vec(*c000, *c001)).Shape();
            // Результат: скругление вне окрестности ∪ (тело в окрестности − угловая область).
            auto outside = booleanWithHistory(kernel::BooleanType::Cut, {R}, {Z}, true, false);
            if (!outside) return Error{outside.error().code, tag + ": " + outside.error().message};
            auto local = booleanWithHistory(kernel::BooleanType::Common, {target}, {Z}, true, false);
            if (!local) return Error{local.error().code, tag + ": " + local.error().message};
            // Остаток окрестности (окрестность минус угловая область K) собирается напрямую, без
            // булевых операций над заплаткой: у заплатки и плоской грани касание G1 вдоль кривой,
            // и булево вычитание/разделение в этой конфигурации неустойчиво. Грани окрестности,
            // которых касается K (три грани вершины и три плоскости отступа), заменяются своими
            // остатками (плоская грань минус плоская грань K в той же плоскости), остальные
            // остаются как есть; к ним добавляется заплатка, и всё сшивается в тело.
            ShapeMap localFaces;
            TopExp::MapShapes(local.value().shape, TopAbs_FACE, localFaces);
            std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>> sewInputs;  // грань окрестности → грань для сшивки
            for (int li = 1; li <= localFaces.Extent(); ++li) {
                const TopoDS_Face L = TopoDS::Face(localFaces(li));
                const TopoDS_Face* tool = nullptr;
                for (int f = 0; f < 3; ++f) {
                    bool img = L.IsSame(F[f]);
                    for (const auto& m : local.value().history->Modified(F[f])) img = img || m.IsSame(L);
                    if (img) tool = &kFaces[f];
                }
                BRepAdaptor_Surface las(L, false);
                if (las.GetType() == GeomAbs_Plane) {
                    const gp_Pln lp = las.Plane();
                    for (int k = 0; k < 3; ++k)
                        if (std::abs(lp.Axis().Direction().Dot(gp_Vec(t[k]))) > 1.0 - 1e-9 && std::abs(lp.Distance(Ept[k])) < 1e-6)
                            tool = &kFaces[3 + k];
                }
                if (!tool) {
                    sewInputs.emplace_back(L, L);
                    continue;
                }
                BRepAlgoAPI_Cut rem(L, *tool);
                rem.SetFuzzyValue(1e-7);
                rem.Build();
                if (!rem.IsDone() || rem.HasErrors())
                    return Error{ErrorCode::OperationFailed, tag + ": a face near the vertex cannot be trimmed by the corner region"};
                TopoDS_Shape piece;
                int nf = 0;
                for (TopExp_Explorer fx(rem.Shape(), TopAbs_FACE); fx.More(); fx.Next(), ++nf) piece = fx.Current();
                if (nf != 1)
                    return Error{ErrorCode::OperationFailed, tag + ": the corner region splits a face near the vertex into " +
                                                                 std::to_string(nf) + " parts (the setback is too large for the body)"};
                sewInputs.emplace_back(L, piece);
            }
            sewInputs.emplace_back(patch, patch);
            BRepBuilderAPI_Sewing sewRest(1e-4);
            for (const auto& in : sewInputs) sewRest.Add(in.second);
            sewRest.Perform();
            TopoDS_Shell shellRest;
            for (TopExp_Explorer ex(sewRest.SewedShape(), TopAbs_SHELL); ex.More(); ex.Next()) {
                if (!shellRest.IsNull()) return Error{ErrorCode::OperationFailed, tag + ": the body near the vertex is not one shell"};
                shellRest = TopoDS::Shell(ex.Current());
            }
            if (shellRest.IsNull() || !BRep_Tool::IsClosed(shellRest))
                return Error{ErrorCode::OperationFailed, tag + ": the body near the vertex is not closed"};
            BRepBuilderAPI_MakeSolid msRest(shellRest);
            Handle(ShapeFix_Solid) fixRest = new ShapeFix_Solid(msRest.Solid());
            fixRest->Perform();
            const TopoDS_Shape rest = fixRest->Solid();
            const double vLocal = volumeOf(local.value().shape), vK = volumeOf(K);
            if (!isValidShape(rest) || std::abs(vLocal - vK - volumeOf(rest)) > 1e-3 * std::max(1.0, vK))
                return Error{ErrorCode::OperationFailed, tag + ": the body near the vertex is invalid after the corner is cut (try another setback)"};
            struct {
                TopoDS_Shape shape;
                History history;
            } cutStep{rest, nullptr};
            {
                ShapeMap restFaces;
                TopExp::MapShapes(rest, TopAbs_FACE, restFaces);
                History hs = new BRepTools_History;
                for (const auto& in : sewInputs) {
                    TopoDS_Shape img = sewRest.IsModified(in.second) ? sewRest.Modified(in.second) : in.second;
                    if (!restFaces.Contains(img)) continue;
                    hs->AddModified(in.first, img);
                }
                cutStep.history = hs;
            }
            auto* localCut = &cutStep;
            auto joined = booleanWithHistory(kernel::BooleanType::Fuse, {outside.value().shape}, {localCut->shape},
                                             true, true);
            if (!joined) return Error{joined.error().code, tag + ": " + joined.error().message};
            History path1 = copyHistory(hR);
            mergeInto(path1, outside.value().history);
            mergeInto(path1, joined.value().history);
            History path2 = copyHistory(local.value().history);
            mergeInto(path2, localCut->history);
            mergeInto(path2, joined.value().history);
            History h = unionHistory(target, joined.value().shape, {path1, path2}, V);
            // Заплатка — Generated(вершина).
            History patchPath = copyHistory(localCut->history);
            mergeInto(patchPath, joined.value().history);
            ShapeMap resFaces;
            TopExp::MapShapes(joined.value().shape, TopAbs_FACE, resFaces);
            ShapeMap patchImgs;
            if (resFaces.Contains(patch)) patchImgs.Add(patch);
            // Образы заплатки — её части (сплайновая поверхность заплатки, не плоскости окрестности).
            const Handle(Geom_Surface) patchSurface = BRep_Tool::Surface(patch);
            for (const auto& m : patchPath->Modified(patch))
                if (resFaces.Contains(m) && BRep_Tool::Surface(TopoDS::Face(m)) == patchSurface) patchImgs.Add(m);
            if (patchImgs.IsEmpty()) return Error{ErrorCode::OperationFailed, tag + ": corner patch is missing from the result"};
            for (int i = 1; i <= patchImgs.Extent(); ++i) h->AddGenerated(V, patchImgs(i));
            if (std::string pr = checkSolidResult(joined.value().shape); !pr.empty())
                return Error{ErrorCode::OperationFailed, tag + ": result rejected: " + pr};
            R = joined.value().shape;
            hR = h;
        }
        FeatureResult out;
        out.shape = R;
        out.history = hR;
        out.warnings = filleted.warnings;
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("fillet setback", e.what())};
    }
}

}  // namespace detail

}  // namespace bendcore::modeling
