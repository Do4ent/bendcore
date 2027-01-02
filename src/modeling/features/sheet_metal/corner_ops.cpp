// Corners of walls of constant thickness (docs/modeling/SHEET_METAL_SM2.md): rip (a slit along a
// corner), insert bends (sharp corners become bends), weld corner (a fillet weld in a concave corner).

#include "sheet_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepTools.hxx>
#include <ElSLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace sheet;

namespace {

double extentOf(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::Add(s, b);
    return std::sqrt(b.SquareExtent());
}

bool insideSolid(const TopoDS_Shape& body, const gp_Pnt& p) {
    BRepClass3d_SolidClassifier c(body, p, 1e-7);
    return c.State() == TopAbs_IN;
}

// Thickness of the wall under a planar face: the distance to the first hit of the ray that leaves
// the interior point of the face against its outward normal, if the ray runs in the material.
std::optional<double> wallBelow(const TopoDS_Shape& body, const FacePoint& fp, double scale) {
    const gp_Dir down = fp.normal.Reversed();
    IntCurvesFace_ShapeIntersector hit;
    hit.Load(body, 1e-7);
    hit.PerformNearest(gp_Lin(fp.point, down), 1e-6 * scale, 2.0 * scale);
    if (hit.NbPnt() < 1) return std::nullopt;
    const double d = hit.WParameter(1);
    if (!(d > 1e-6 * scale)) return std::nullopt;
    if (!insideSolid(body, fp.point.Translated(gp_Vec(down) * (0.5 * d)))) return std::nullopt;
    return d;
}

// A wall of a sheet is at least this many thicknesses wide in its plane; a narrower "wall" is a bar or a
// block (assumption, SM-FIX; the reference sheets of SM-1 and SM-2 have walls of ten thicknesses and more).
constexpr double kMinWallWidths = 3.0;

double distanceToBoundary(const TopoDS_Face& face, const gp_Pnt& p) {
    const TopoDS_Shape v = BRepBuilderAPI_MakeVertex(p).Shape();
    double best = 1e300;
    for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepExtrema_DistShapeShape d(v, ex.Current());
        if (d.IsDone()) best = std::min(best, d.Value());
    }
    return best;
}

bool onFace(const TopoDS_Face& face, const gp_Pln& plane, const gp_Pnt& p) {
    double u, v;
    ElSLib::Parameters(plane, p, u, v);
    BRepClass_FaceClassifier c(face, gp_Pnt2d(u, v), 1e-7);
    return c.State() == TopAbs_IN;
}

// Points of a planar face for the thickness check: a grid over the face and points beside its edges. Points
// within 1.25 t of the boundary are left out: there the ray runs along the neighbouring wall.
std::vector<gp_Pnt> thicknessSamples(const TopoDS_Face& face, double t) {
    const gp_Pln plane = BRepAdaptor_Surface(face, false).Plane();
    const double margin = 1.25 * t;
    std::vector<gp_Pnt> out;
    auto add = [&](const gp_Pnt& p) {
        if (onFace(face, plane, p) && distanceToBoundary(face, p) >= margin) out.push_back(p);
    };
    double u0, u1, v0, v1;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    auto cells = [&](double length) { return std::clamp(int(std::ceil(length / (2.0 * t))) + 1, 5, 25); };
    const int nu = cells(u1 - u0), nv = cells(v1 - v0);
    for (int i = 0; i < nu; ++i)
        for (int j = 0; j < nv; ++j)
            add(ElSLib::Value(u0 + (u1 - u0) * (i + 0.5) / nu, v0 + (v1 - v0) * (j + 0.5) / nv, plane));
    const gp_Dir normal = plane.Axis().Direction();
    for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        for (const double k : {0.1, 0.5, 0.9}) {
            gp_Pnt p;
            gp_Vec tangent;
            c.D1(c.FirstParameter() + k * (c.LastParameter() - c.FirstParameter()), p, tangent);
            if (tangent.Magnitude() < 1e-12) continue;
            const gp_Vec side = gp_Vec(normal).Crossed(tangent).Normalized();
            add(p.Translated(side * (1.5 * t)));
            add(p.Translated(side * (-1.5 * t)));
        }
    }
    return out;
}

// A thickness under the face that differs from t: the ray from a sample point reaches an opposite parallel
// planar face at another depth. Slanted and curved faces (countersinks, chamfers, forms) are not walls.
std::optional<double> otherThickness(const TopoDS_Shape& body, const TopoDS_Face& face, double t, double scale) {
    auto fp = interiorPoint(face);
    if (!fp) return std::nullopt;
    const gp_Dir down = fp->normal.Reversed();
    IntCurvesFace_ShapeIntersector hit;
    hit.Load(body, 1e-7);
    for (const gp_Pnt& p : thicknessSamples(face, t)) {
        hit.PerformNearest(gp_Lin(p, down), 1e-6 * scale, 2.0 * scale);
        if (hit.NbPnt() < 1) continue;
        const double d = hit.WParameter(1);
        if (std::abs(d - t) <= 1e-6 * std::max(1.0, t)) continue;
        const TopoDS_Face back = hit.Face(1);
        if (BRepAdaptor_Surface(back, false).GetType() != GeomAbs_Plane) continue;
        auto bp = interiorPoint(back);
        if (!bp || gp_Vec(bp->normal).Dot(gp_Vec(fp->normal)) > -1.0 + 1e-6) continue;
        if (!insideSolid(body, p.Translated(gp_Vec(down) * (0.5 * d)))) continue;
        return d;
    }
    return std::nullopt;
}

// The smaller size of a planar face: along the direction of the edge and across it.
double smallestWidth(const TopoDS_Face& face, const gp_Dir& along) {
    const gp_Dir across = BRepAdaptor_Surface(face, false).Plane().Axis().Direction().Crossed(along);
    double lo[2] = {1e300, 1e300}, hi[2] = {-1e300, -1e300};
    for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        for (int i = 0; i <= 16; ++i) {
            const gp_Vec p(c.Value(c.FirstParameter() + (c.LastParameter() - c.FirstParameter()) * i / 16.0).XYZ());
            const double x[2] = {p.Dot(gp_Vec(along)), p.Dot(gp_Vec(across))};
            for (int k = 0; k < 2; ++k) {
                lo[k] = std::min(lo[k], x[k]);
                hi[k] = std::max(hi[k], x[k]);
            }
        }
    }
    return std::min(hi[0] - lo[0], hi[1] - lo[1]);
}

struct Side {
    TopoDS_Face face;
    FacePoint at;
};

// Interval of the edge along `dir` from `origin`.
std::pair<double, double> span(const TopoDS_Edge& e, const gp_Pnt& origin, const gp_Dir& dir) {
    TopoDS_Vertex v1, v2;
    TopExp::Vertices(e, v1, v2);
    const double a = gp_Vec(origin, BRep_Tool::Pnt(v1)).Dot(gp_Vec(dir));
    const double b = gp_Vec(origin, BRep_Tool::Pnt(v2)).Dot(gp_Vec(dir));
    return {std::min(a, b), std::max(a, b)};
}

bool sameLine(const TopoDS_Edge& e, const gp_Pnt& q, const gp_Dir& dir, double tol) {
    BRepAdaptor_Curve c(e);
    if (c.GetType() != GeomAbs_Line) return false;
    if (gp_Vec(c.Line().Direction()).Crossed(gp_Vec(dir)).Magnitude() > 1e-6) return false;
    return gp_Lin(q, dir).Distance(c.Value(0.5 * (c.FirstParameter() + c.LastParameter()))) < tol;
}

// The plane of a face holds the point q and the outward normal of the face is n.
bool planeOf(const TopoDS_Face& f, const gp_Pnt& q, const gp_Dir& n, double tol) {
    BRepAdaptor_Surface s(f, false);
    if (s.GetType() != GeomAbs_Plane) return false;
    auto fp = interiorPoint(f);
    if (!fp) return false;
    if (gp_Vec(fp->normal).Dot(gp_Vec(n)) < 1.0 - 1e-6) return false;
    return std::abs(gp_Vec(s.Plane().Location(), q).Dot(gp_Vec(n))) < tol;
}

}  // namespace

Result<WallCorner> wallCorner(const TopoDS_Shape& body, const TopoDS_Shape& edge) {
    using RW = Result<WallCorner>;
    try {
        if (edge.IsNull() || edge.ShapeType() != TopAbs_EDGE) return RW::failure(ErrorCode::InvalidInput, "the reference must be an edge");
        const TopoDS_Edge e = TopoDS::Edge(edge);
        BRepAdaptor_Curve curve(e);
        if (curve.GetType() != GeomAbs_Line) return RW::failure(ErrorCode::InvalidInput, "the edge must be straight");
        const double scale = std::max(1.0, extentOf(body));
        const double tol = 1e-6 * scale;
        TopTools_IndexedDataMapOfShapeListOfShape ef;
        TopExp::MapShapesAndAncestors(body, TopAbs_EDGE, TopAbs_FACE, ef);
        const int idx = ef.FindIndex(e);
        if (idx == 0 || ef(idx).Extent() != 2) return RW::failure(ErrorCode::InvalidInput, "the edge must border two faces of the body");
        std::vector<Side> sides;
        for (const auto& f : ef(idx)) {
            const TopoDS_Face face = TopoDS::Face(f);
            if (BRepAdaptor_Surface(face, false).GetType() != GeomAbs_Plane)
                return RW::failure(ErrorCode::InvalidInput, "both faces at the edge must be planar");
            auto fp = interiorPoint(face);
            if (!fp) return RW::failure(ErrorCode::InvalidInput, "a face at the edge has no interior point");
            sides.push_back({face, *fp});
        }
        const gp_Vec n1(sides[0].at.normal), n2(sides[1].at.normal);
        const double c = n1.Dot(n2);
        if (c > 1.0 - 1e-9 || c < -1.0 + 1e-9)
            return RW::failure(ErrorCode::InvalidInput, "the faces at the edge are tangent or parallel: not a corner");
        // Thickness of the walls behind both faces: they must agree.
        auto t1 = wallBelow(body, sides[0].at, scale), t2 = wallBelow(body, sides[1].at, scale);
        if (!t1 || !t2)
            return RW::failure(ErrorCode::InvalidInput, "the wall behind a face at the edge was not found: the body is not a sheet of constant thickness");
        if (std::abs(*t1 - *t2) > 1e-6 * std::max(1.0, *t1))
            return RW::failure(ErrorCode::InvalidInput, "the walls at the edge differ in thickness (" + num(*t1) + " and " + num(*t2) +
                                                            " mm): not a sheet of constant thickness");
        const double t = *t1;
        WallCorner w;
        w.thickness = t;
        w.separation = t * std::sqrt(2.0 / (1.0 + c));
        w.along = curve.Line().Direction();
        const gp_Pnt mid = curve.Value(0.5 * (curve.FirstParameter() + curve.LastParameter()));
        // The line where the planes of both faces, shifted into the material by t, meet.
        const gp_Vec sum = n1 + n2;
        const gp_Pnt q = mid.Translated(sum * (-t / (1.0 + c)));
        w.inward = gp_Dir(sum.Reversed());
        // Candidates: straight edges on that line bordering two faces of the opposite walls.
        std::vector<TopoDS_Edge> found;
        for (int i = 1; i <= ef.Extent(); ++i) {
            const TopoDS_Edge cand = TopoDS::Edge(ef.FindKey(i));
            if (cand.IsSame(e) || ef(i).Extent() != 2 || !sameLine(cand, q, w.along, tol)) continue;
            const TopoDS_Face g1 = TopoDS::Face(ef(i).First()), g2 = TopoDS::Face(ef(i).Last());
            const gp_Dir m1 = sides[0].at.normal.Reversed(), m2 = sides[1].at.normal.Reversed();
            if (!((planeOf(g1, q, m1, tol) && planeOf(g2, q, m2, tol)) || (planeOf(g2, q, m1, tol) && planeOf(g1, q, m2, tol)))) continue;
            const auto sp = span(cand, mid, w.along), own = span(e, mid, w.along);
            if (std::min(sp.second, own.second) - std::max(sp.first, own.first) <= tol) continue;
            found.push_back(cand);
        }
        if (found.empty())
            return RW::failure(ErrorCode::InvalidInput, "no edge of the opposite walls of thickness " + num(t) +
                                                            " mm matches the edge: not a corner of a wall of constant thickness");
        if (found.size() > 1)
            return RW::failure(ErrorCode::InvalidInput,
                               "several edges match the opposite corner of the wall of thickness " + num(t) + " mm: the corner is ambiguous");
        // The outer edge has material inside the dihedral angle only: a point a little aside of the edge (along n1 - n2)
        // lies in the air for a convex edge and in the wall for a concave one.
        const gp_Pnt probe = mid.Translated((n1 - n2).Normalized() * (1e-3 * t));
        const bool selectedOuter = !insideSolid(body, probe);
        const TopoDS_Edge partner = found.front();
        // The faces at the edge and at its partner: the thickness is the same all over them.
        std::vector<TopoDS_Face> walls{sides[0].face, sides[1].face};
        const int pi = ef.FindIndex(partner);
        walls.push_back(TopoDS::Face(ef(pi).First()));
        walls.push_back(TopoDS::Face(ef(pi).Last()));
        for (const TopoDS_Face& f : walls)
            if (auto other = otherThickness(body, f, t, scale))
                return RW::failure(ErrorCode::InvalidInput, "the walls at the edge differ in thickness (" + num(t) + " and " + num(*other) +
                                                                " mm): not a sheet of constant thickness");
        // The outer faces (the larger pair) must be wide compared with the thickness.
        for (std::size_t i = selectedOuter ? 0 : 2; i < (selectedOuter ? 2u : 4u); ++i) {
            const double width = smallestWidth(walls[i], w.along);
            if (width < kMinWallWidths * t - tol)
                return RW::failure(ErrorCode::InvalidInput, "too thick for a sheet: a wall " + num(width) + " mm wide has thickness " + num(t) +
                                                                " mm (a sheet wall is at least 3 thicknesses wide)");
        }
        w.outer = selectedOuter ? e : partner;
        w.inner = selectedOuter ? partner : e;
        if (selectedOuter) {
            w.outerOrigin = mid;
        } else {
            w.inward = gp_Dir(sum);
            w.outerOrigin = mid.Translated(gp_Vec(gp_Dir(sum.Reversed())) * w.separation);
        }
        std::tie(w.outerLo, w.outerHi) = span(w.outer, w.outerOrigin, w.along);
        std::tie(w.innerLo, w.innerHi) = span(w.inner, w.outerOrigin, w.along);
        return w;
    } catch (const Standard_Failure& ex) {
        return RW::failure(ErrorCode::OperationFailed, detail::occtMessage("wall corner", ex.GetMessageString()));
    }
}

Result<FeatureResult> ripCorners(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& edges, double gap) {
    using R = Result<FeatureResult>;
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, "select at least one edge");
    if (!(gap > 0) || !std::isfinite(gap)) return R::failure(ErrorCode::InvalidInput, "rip gap must be > 0");
    try {
        std::vector<TopoDS_Shape> tools;
        std::vector<TopoDS_Edge> used;
        for (const auto& e : edges) {
            auto wc = wallCorner(body, e);
            if (!wc) return R::failure(wc.error().code, "sheet rip: " + wc.error().message);
            const WallCorner& w = wc.value();
            if (std::any_of(used.begin(), used.end(), [&](const TopoDS_Edge& u) { return u.IsSame(w.outer); })) continue;
            used.push_back(w.outer);
            const double t = w.thickness;
            const double ext = 0.25 * t;
            // The slit runs where both edges exist; at an end where they stop together it sticks out a little
            // into the air, at an end where the inner edge stops short (a floor) it stops at that end.
            const double tol = 1e-6 * std::max(1.0, extentOf(body));
            double lo = std::max(w.outerLo, w.innerLo), hi = std::min(w.outerHi, w.innerHi);
            if (std::abs(w.outerLo - w.innerLo) < tol) lo -= ext;
            if (std::abs(w.outerHi - w.innerHi) < tol) hi += ext;
            const gp_Dir side(gp_Vec(w.along).Crossed(gp_Vec(w.inward)));
            const double depth = w.separation + gap + ext;
            const gp_Pnt base = w.outerOrigin.Translated(gp_Vec(w.along) * lo);
            auto at = [&](double s, double d) { return base.Translated(gp_Vec(side) * s + gp_Vec(w.inward) * d); };
            BRepBuilderAPI_MakePolygon poly(at(-gap / 2, -ext), at(gap / 2, -ext), at(gap / 2, depth), at(-gap / 2, depth), Standard_True);
            const TopoDS_Face f = BRepBuilderAPI_MakeFace(poly.Wire(), Standard_True).Face();
            tools.push_back(BRepPrimAPI_MakePrism(f, gp_Vec(w.along) * (hi - lo)).Shape());
        }
        auto cut = detail::booleanWithHistory(kernel::BooleanType::Cut, {body}, tools, true, true);
        if (!cut) return R::failure(cut.error().code, "sheet rip: " + cut.error().message);
        const double v0 = volumeOf(body), v1 = volumeOf(cut.value().shape);
        if (!(v1 < v0 - 1e-9 * std::max(1.0, v0))) return R::failure(ErrorCode::InvalidInput, "sheet rip: the slit removes no material");
        FeatureResult out;
        out.shape = cut.value().shape;
        out.history = cut.value().history;
        out.warnings = cut.value().warnings;
        out.tool = makeCompound(tools);
        return out;
    } catch (const Standard_Failure& ex) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("sheet rip", ex.GetMessageString()));
    }
}

Result<InsertBendsResult> insertBends(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& edges, double radius) {
    using R = Result<InsertBendsResult>;
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, "select at least one edge");
    if (!(radius > 0) || !std::isfinite(radius)) return R::failure(ErrorCode::InvalidInput, "bend radius must be > 0");
    try {
        std::vector<WallCorner> corners;
        for (const auto& e : edges) {
            auto wc = wallCorner(body, e);
            if (!wc) return R::failure(wc.error().code, "insert bends: " + wc.error().message);
            bool dup = false;
            for (const auto& c : corners) dup = dup || c.outer.IsSame(wc.value().outer);
            if (!dup) corners.push_back(wc.value());
        }
        const double t = corners.front().thickness;
        for (const auto& c : corners)
            if (std::abs(c.thickness - t) > 1e-6 * std::max(1.0, t))
                return R::failure(ErrorCode::InvalidInput, "insert bends: the corners belong to walls of different thickness (" + num(t) + " and " +
                                                               num(c.thickness) + " mm)");
        BRepFilletAPI_MakeFillet mk(body);
        for (const auto& c : corners) {
            mk.Add(radius + t, c.outer);
            mk.Add(radius, c.inner);
        }
        mk.Build();
        if (!mk.IsDone()) return R::failure(ErrorCode::OperationFailed, "insert bends: the bends do not fit at radius " + num(radius) + " mm");
        if (!BRepCheck_Analyzer(mk.Shape()).IsValid() || detail::countSolids(mk.Shape()) != detail::countSolids(body))
            return R::failure(ErrorCode::OperationFailed, "insert bends: the bends do not fit at radius " + num(radius) + " mm");
        InsertBendsResult out;
        out.thickness = t;
        out.result.shape = mk.Shape();
        out.result.history = detail::algoHistory(body, mk);
        return out;
    } catch (const Standard_Failure& ex) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("insert bends", ex.GetMessageString()));
    }
}

Result<FeatureResult> weldCorner(const TopoDS_Shape& body, const TopoDS_Shape& faceA, const TopoDS_Shape& faceB, double leg) {
    using R = Result<FeatureResult>;
    if (!(leg > 0) || !std::isfinite(leg)) return R::failure(ErrorCode::InvalidInput, "sheet weld corner: the weld leg must be > 0");
    try {
        if (faceA.IsNull() || faceB.IsNull() || faceA.ShapeType() != TopAbs_FACE || faceB.ShapeType() != TopAbs_FACE)
            return R::failure(ErrorCode::InvalidInput, "sheet weld corner: the references must be faces");
        if (faceA.IsSame(faceB)) return R::failure(ErrorCode::InvalidInput, "sheet weld corner: select two different faces");
        const TopoDS_Face fa = TopoDS::Face(faceA), fb = TopoDS::Face(faceB);
        if (BRepAdaptor_Surface(fa, false).GetType() != GeomAbs_Plane || BRepAdaptor_Surface(fb, false).GetType() != GeomAbs_Plane)
            return R::failure(ErrorCode::InvalidInput, "sheet weld corner: the faces must be planar (flat sides of the flanges)");
        auto pa = interiorPoint(fa), pb = interiorPoint(fb);
        if (!pa || !pb) return R::failure(ErrorCode::InvalidInput, "sheet weld corner: a face has no interior point");
        const gp_Vec nA(pa->normal), nB(pb->normal);
        const double c = nA.Dot(nB);
        if (c > 1.0 - 1e-9 || c < -1.0 + 1e-9)
            return R::failure(ErrorCode::InvalidInput, "sheet weld corner: the faces are parallel: no corner between them");
        gp_Vec L = nA.Crossed(nB);
        L.Normalize();
        // Overlap of the faces along the corner line.
        const gp_Pnt O = BRepAdaptor_Surface(fa, false).Plane().Location();
        auto range = [&](const TopoDS_Face& f) {
            double lo = 1e300, hi = -1e300;
            for (TopExp_Explorer ex(f, TopAbs_VERTEX); ex.More(); ex.Next()) {
                const double s = gp_Vec(O, BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()))).Dot(L);
                lo = std::min(lo, s);
                hi = std::max(hi, s);
            }
            return std::make_pair(lo, hi);
        };
        const auto ra = range(fa), rb = range(fb);
        const double lo = std::max(ra.first, rb.first), hi = std::min(ra.second, rb.second);
        const double tol = 1e-6 * std::max(1.0, extentOf(body));
        if (hi - lo <= tol) return R::failure(ErrorCode::InvalidInput, "sheet weld corner: the faces do not overlap along the corner line");
        // Apex of the weld on the corner line at the start of the overlap: the intersection of the planes of both faces
        // with the plane s = lo.
        const gp_Pnt OB = BRepAdaptor_Surface(fb, false).Plane().Location();
        const double d1 = nA.Dot(gp_Vec(O.XYZ())), d2 = nB.Dot(gp_Vec(OB.XYZ())), d3 = L.Dot(gp_Vec(O.XYZ())) + lo;
        const gp_Vec c23 = nB.Crossed(L), c31 = L.Crossed(nA), c12 = nA.Crossed(nB);
        const double det = nA.Dot(c23);
        const gp_Pnt P((c23 * d1 + c31 * d2 + c12 * d3).XYZ() / det);
        // A concave corner: each face lies in front of the plane of the other one (the weld fills the angle between them).
        if (!(gp_Vec(P, pa->point).Dot(nB) > tol) || !(gp_Vec(P, pb->point).Dot(nA) > tol))
            return R::failure(ErrorCode::InvalidInput, "sheet weld corner: the faces do not form a concave corner: the weld lies in the angle between the flanges");
        // Legs: in the plane of a face, normal to the corner line, into the wedge in front of the other face.
        gp_Vec dA = L.Crossed(nA), dB = L.Crossed(nB);
        dA.Normalize();
        dB.Normalize();
        if (dA.Dot(nB) < 0) dA.Reverse();
        if (dB.Dot(nA) < 0) dB.Reverse();
        BRepBuilderAPI_MakePolygon poly(P, P.Translated(dA * leg), P.Translated(dB * leg), Standard_True);
        const TopoDS_Face tri = BRepBuilderAPI_MakeFace(poly.Wire(), Standard_True).Face();
        const TopoDS_Shape tool = BRepPrimAPI_MakePrism(tri, L * (hi - lo)).Shape();
        const double vt = volumeOf(tool);
        const double v0 = volumeOf(body);
        auto fuse = detail::booleanWithHistory(kernel::BooleanType::Fuse, {body}, {tool}, true, true);
        if (!fuse) return R::failure(fuse.error().code, "sheet weld corner: " + fuse.error().message);
        const double v1 = volumeOf(fuse.value().shape);
        if (std::abs((v1 - v0) - vt) > 1e-6 * std::max(1.0, vt))
            return R::failure(ErrorCode::InvalidInput, "sheet weld corner: the weld overlaps the sheet: check the faces");
        if (detail::countSolids(fuse.value().shape) != detail::countSolids(body))
            return R::failure(ErrorCode::InvalidInput, "sheet weld corner: the weld does not touch the flanges: increase the leg or check the faces");
        FeatureResult out;
        out.shape = fuse.value().shape;
        out.history = fuse.value().history;
        out.warnings = fuse.value().warnings;
        out.tool = tool;
        // The face of the weld opposite to the corner line.
        const gp_Vec hyp = nA + nB;
        for (const TopoDS_Face& f : facesOf(tool)) {
            auto fp = interiorPoint(f);
            if (fp && gp_Vec(fp->normal).Crossed(hyp).Magnitude() < 1e-6 * hyp.Magnitude() && gp_Vec(fp->normal).Dot(hyp) > 0.0)
                out.roles.push_back({f, "Weld.Face"});
        }
        return out;
    } catch (const Standard_Failure& ex) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("sheet weld corner", ex.GetMessageString()));
    }
}

}  // namespace bendcore::modeling
