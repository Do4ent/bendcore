// Recognition of the elements of an imported body: holes, fillets, chamfers, bosses
// (docs/modeling/DIRECT_EDIT.md, "Распознавание элементов").

#include "direct_edit_internal.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Geom_Surface.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>

#include <algorithm>
#include <cmath>
#include <map>

namespace bendcore::modeling {

using namespace direct;

namespace {

constexpr double kPi = 3.14159265358979323846;

// Outward unit normal of the face at a point near `p` (orientation applied).
std::optional<gp_Dir> normalAt(const TopoDS_Face& f, const gp_Pnt& p) { return detail::outwardNormal(f, p); }

// Point in the middle of the edge.
gp_Pnt midPoint(const TopoDS_Edge& e) {
    BRepAdaptor_Curve c(e);
    return c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
}

// Faces a and b join smoothly (G1) along the edge.
bool smoothAcross(const TopoDS_Edge& e, const TopoDS_Face& a, const TopoDS_Face& b) {
    try {
        const gp_Pnt p = midPoint(e);
        auto na = normalAt(a, p), nb = normalAt(b, p);
        return na && nb && na->Dot(*nb) > 1.0 - 1e-6;
    } catch (const Standard_Failure&) {
        return false;
    }
}

bool isLineParallel(const TopoDS_Edge& e, const gp_Dir& d) {
    BRepAdaptor_Curve c(e);
    return c.GetType() == GeomAbs_Line && c.Line().Direction().IsParallel(d, 1e-6);
}

bool isCircleOnAxis(const TopoDS_Edge& e, const gp_Ax1& axis) {
    BRepAdaptor_Curve c(e);
    return c.GetType() == GeomAbs_Circle && c.Circle().Axis().Direction().IsParallel(axis.Direction(), 1e-6);
}

double axisCoordinate(const gp_Ax1& axis, const gp_Pnt& p) { return gp_Vec(axis.Location(), p).Dot(gp_Vec(axis.Direction())); }
double radialDistance(const gp_Ax1& axis, const gp_Pnt& p) {
    const gp_Vec v(axis.Location(), p);
    return v.Crossed(gp_Vec(axis.Direction())).Magnitude();
}

struct Cyl {
    TopoDS_Face face;
    gp_Ax1 axis;
    double radius = 0.0;
    bool convex = false;
    double span = 0.0;  // angle
};

std::optional<Cyl> cylinderInfo(const TopoDS_Face& f) {
    BRepAdaptor_Surface s(f, false);
    if (s.GetType() != GeomAbs_Cylinder) return std::nullopt;
    Cyl c;
    c.face = f;
    c.axis = s.Cylinder().Axis();
    c.radius = s.Cylinder().Radius();
    auto p = detail::pointInsideFace(f);
    if (!p) return std::nullopt;
    auto n = normalAt(f, *p);
    if (!n) return std::nullopt;
    const gp_Vec v(c.axis.Location(), *p);
    const gp_Vec radial = v - gp_Vec(c.axis.Direction()) * v.Dot(gp_Vec(c.axis.Direction()));
    c.convex = gp_Vec(*n).Dot(radial) > 0.0;
    double u0, u1, v0, v1;
    BRepTools::UVBounds(f, u0, u1, v0, v1);
    c.span = u1 - u0;
    return c;
}

// Union-find over small integer ids.
struct Groups {
    std::vector<int> parent;
    explicit Groups(int n) : parent(n) { for (int i = 0; i < n; ++i) parent[i] = i; }
    int find(int i) { return parent[i] == i ? i : parent[i] = find(parent[i]); }
    void join(int a, int b) { parent[find(a)] = find(b); }
};

std::pair<double, double> axisRange(const gp_Ax1& axis, const std::vector<TopoDS_Face>& faces) {
    double lo = 1e300, hi = -1e300;
    for (const auto& f : faces) {
        ShapeMap vs;
        TopExp::MapShapes(f, TopAbs_VERTEX, vs);
        for (int i = 1; i <= vs.Extent(); ++i) {
            const double t = axisCoordinate(axis, BRep_Tool::Pnt(TopoDS::Vertex(vs(i))));
            lo = std::min(lo, t);
            hi = std::max(hi, t);
        }
    }
    return {lo, hi};
}

double maxRadial(const gp_Ax1& axis, const TopoDS_Face& f) {
    double m = 0.0;
    ShapeMap vs;
    TopExp::MapShapes(f, TopAbs_VERTEX, vs);
    for (int i = 1; i <= vs.Extent(); ++i) m = std::max(m, radialDistance(axis, BRep_Tool::Pnt(TopoDS::Vertex(vs(i)))));
    return m;
}

enum class EndKind { Open, Floor, Cone, Free };

// What closes (or opens) a wall at the circle edges at axis coordinate `t`.
struct WallEnd {
    EndKind kind = EndKind::Free;
    std::vector<TopoDS_Face> faces;  // closing faces (floor, cone)
};

WallEnd classifyEnd(const EdgeFaces& map, const std::vector<TopoDS_Face>& wall, const gp_Ax1& axis, double radius, double t) {
    WallEnd out;
    bool anyOpen = false, anyFloor = false, anyCone = false, anyOther = false;
    for (const auto& w : wall) {
        for (TopExp_Explorer ex(w, TopAbs_EDGE); ex.More(); ex.Next()) {
            const TopoDS_Edge e = TopoDS::Edge(ex.Current());
            if (!isCircleOnAxis(e, axis) || std::abs(axisCoordinate(axis, midPoint(e)) - t) > 1e-5) continue;
            if (!map.Contains(e)) continue;
            for (const TopoDS_Shape& g : map.FindFromKey(e)) {
                if (inList(wall, g)) continue;
                const TopoDS_Face gf = TopoDS::Face(g);
                BRepAdaptor_Surface s(gf, false);
                if (s.GetType() == GeomAbs_Plane && s.Plane().Axis().Direction().IsParallel(axis.Direction(), 1e-6)) {
                    if (maxRadial(axis, gf) > radius + 1e-6) anyOpen = true;
                    else {
                        anyFloor = true;
                        addUnique(out.faces, gf);
                    }
                } else if (s.GetType() == GeomAbs_Cone && sameAxis(s.Cone().Axis(), axis, 1e-6)) {
                    if (maxRadial(axis, gf) > radius + 1e-6) anyOpen = true;
                    else {
                        anyCone = true;
                        addUnique(out.faces, gf);
                    }
                } else {
                    anyOther = true;
                }
            }
        }
    }
    if (anyOpen) out.kind = EndKind::Open;
    else if (anyFloor) out.kind = EndKind::Floor;
    else if (anyCone) out.kind = EndKind::Cone;
    else out.kind = anyOther ? EndKind::Open : EndKind::Free;
    if (out.kind == EndKind::Open) out.faces.clear();
    return out;
}

void recognizeCylinders(const TopoDS_Shape& body, const EdgeFaces& map, const std::vector<TopoDS_Face>& faces,
                        std::vector<bool>& used, std::vector<RecognizedElement>& out) {
    std::vector<Cyl> cyls;
    std::vector<int> faceIndex;
    for (std::size_t i = 0; i < faces.size(); ++i) {
        if (used[i]) continue;
        if (auto c = cylinderInfo(faces[i])) {
            cyls.push_back(*c);
            faceIndex.push_back(static_cast<int>(i));
        }
    }
    Groups g(static_cast<int>(cyls.size()));
    for (std::size_t a = 0; a < cyls.size(); ++a)
        for (std::size_t b = a + 1; b < cyls.size(); ++b) {
            if (cyls[a].convex != cyls[b].convex || std::abs(cyls[a].radius - cyls[b].radius) > kTol ||
                !sameAxis(cyls[a].axis, cyls[b].axis))
                continue;
            // Adjacent by an edge.
            bool adjacent = false;
            for (TopExp_Explorer ex(cyls[a].face, TopAbs_EDGE); ex.More() && !adjacent; ex.Next())
                if (map.Contains(ex.Current()))
                    for (const auto& f : map.FindFromKey(ex.Current()))
                        if (f.IsSame(cyls[b].face)) adjacent = true;
            if (adjacent) g.join(static_cast<int>(a), static_cast<int>(b));
        }
    std::map<int, std::vector<std::size_t>> comps;
    for (std::size_t i = 0; i < cyls.size(); ++i) comps[g.find(static_cast<int>(i))].push_back(i);
    for (const auto& [root, members] : comps) {
        double span = 0.0;
        std::vector<TopoDS_Face> wall;
        for (std::size_t m : members) {
            span += cyls[m].span;
            wall.push_back(cyls[m].face);
        }
        if (span < 2.0 * kPi - 1e-3) continue;  // a part of a cylinder: a round or a fillet, not a hole or a boss
        const Cyl& c0 = cyls[members[0]];
        const auto [lo, hi] = axisRange(c0.axis, wall);
        if (!(hi - lo > kTol)) continue;
        const WallEnd e0 = classifyEnd(map, wall, c0.axis, c0.radius, lo);
        const WallEnd e1 = classifyEnd(map, wall, c0.axis, c0.radius, hi);
        auto at = [&](double t) { return c0.axis.Location().Translated(gp_Vec(c0.axis.Direction()) * t); };
        RecognizedElement el;
        el.diameter = 2.0 * c0.radius;
        el.depth = hi - lo;
        el.faces = wall;
        if (!c0.convex) {
            // Hole: at least one open end.
            if (e0.kind != EndKind::Open && e1.kind != EndKind::Open) continue;
            el.kind = RecognizedKind::Hole;
            const bool throughHole = e0.kind == EndKind::Open && e1.kind == EndKind::Open;
            if (throughHole) {
                el.through = true;
                el.bottom = HoleBottom::None;
                el.origin = at(lo);
                el.direction = c0.axis.Direction();
            } else {
                const bool entryLow = e0.kind == EndKind::Open;
                const WallEnd& closing = entryLow ? e1 : e0;
                if (closing.kind == EndKind::Free) continue;
                el.origin = at(entryLow ? lo : hi);
                gp_Dir d = c0.axis.Direction();
                if (!entryLow) d.Reverse();
                el.direction = d;
                el.bottom = closing.kind == EndKind::Cone ? HoleBottom::Cone : HoleBottom::Flat;
                for (const auto& f : closing.faces) addUnique(el.faces, f);
            }
        } else {
            // Boss: one open end (the base) and one closing plane (the cap).
            const bool baseLow = e0.kind == EndKind::Open && e1.kind == EndKind::Floor;
            const bool baseHigh = e1.kind == EndKind::Open && e0.kind == EndKind::Floor;
            if (!baseLow && !baseHigh) continue;
            el.kind = RecognizedKind::Boss;
            el.origin = at(baseLow ? lo : hi);
            gp_Dir d = c0.axis.Direction();
            if (!baseLow) d.Reverse();
            el.direction = d;
            for (const auto& f : (baseLow ? e1 : e0).faces) addUnique(el.faces, f);
        }
        for (const auto& f : el.faces)
            for (std::size_t i = 0; i < faces.size(); ++i)
                if (faces[i].IsSame(f)) used[i] = true;
        out.push_back(std::move(el));
    }
    (void)body;
}

// The long edges of a blend strip (cylinder: lines parallel to the axis): the two faces it joins.
bool fillCylinderBlend(const EdgeFaces& map, const Cyl& c, RecognizedElement& el) {
    if (c.span >= kPi - 1e-3 || c.span <= 1e-6) return false;
    std::vector<std::pair<TopoDS_Edge, TopoDS_Face>> sides;
    for (TopExp_Explorer ex(c.face, TopAbs_EDGE); ex.More(); ex.Next()) {
        const TopoDS_Edge e = TopoDS::Edge(ex.Current());
        if (!isLineParallel(e, c.axis.Direction()) || !map.Contains(e)) continue;
        for (const auto& f : map.FindFromKey(e))
            if (!f.IsSame(c.face) && smoothAcross(e, c.face, TopoDS::Face(f))) sides.push_back({e, TopoDS::Face(f)});
    }
    if (sides.size() != 2 || sides[0].second.IsSame(sides[1].second)) return false;
    el.side1 = sides[0].second;
    el.side2 = sides[1].second;
    return true;
}

void recognizeFillets(const EdgeFaces& map, const std::vector<TopoDS_Face>& faces, std::vector<bool>& used,
                      std::vector<RecognizedElement>& out) {
    std::vector<std::size_t> idx;      // blend faces (indices into faces)
    std::vector<double> radii;
    std::vector<bool> convexOf;
    std::map<std::size_t, RecognizedElement> proto;  // seeds
    std::vector<double> lengths;
    for (std::size_t i = 0; i < faces.size(); ++i) {
        if (used[i]) continue;
        auto c = cylinderInfo(faces[i]);
        if (!c) continue;
        RecognizedElement el;
        if (!fillCylinderBlend(map, *c, el)) continue;
        idx.push_back(i);
        radii.push_back(c->radius);
        convexOf.push_back(c->convex);
        double u0, u1, v0, v1;
        BRepTools::UVBounds(faces[i], u0, u1, v0, v1);
        lengths.push_back(v1 - v0);
        proto[i] = el;
    }
    // Corner patches: tori and spheres of the same radius that join a blend cylinder smoothly.
    for (std::size_t i = 0; i < faces.size(); ++i) {
        if (used[i] || proto.count(i)) continue;
        BRepAdaptor_Surface s(faces[i], false);
        double r = 0.0;
        if (s.GetType() == GeomAbs_Torus) r = s.Torus().MinorRadius();
        else if (s.GetType() == GeomAbs_Sphere) r = s.Sphere().Radius();
        else continue;
        bool touches = false;
        for (TopExp_Explorer ex(faces[i], TopAbs_EDGE); ex.More() && !touches; ex.Next()) {
            if (!map.Contains(ex.Current())) continue;
            for (const auto& f : map.FindFromKey(ex.Current())) {
                for (std::size_t k = 0; k < idx.size(); ++k)
                    if (f.IsSame(faces[idx[k]]) && std::abs(radii[k] - r) < kTol &&
                        smoothAcross(TopoDS::Edge(ex.Current()), faces[i], faces[idx[k]]))
                        touches = true;
            }
        }
        if (touches) {
            idx.push_back(i);
            radii.push_back(r);
            convexOf.push_back(true);
            lengths.push_back(0.0);
        }
    }
    Groups g(static_cast<int>(idx.size()));
    for (std::size_t a = 0; a < idx.size(); ++a)
        for (std::size_t b = a + 1; b < idx.size(); ++b) {
            if (std::abs(radii[a] - radii[b]) > kTol) continue;
            for (TopExp_Explorer ex(faces[idx[a]], TopAbs_EDGE); ex.More(); ex.Next()) {
                if (!map.Contains(ex.Current())) continue;
                bool joined = false;
                for (const auto& f : map.FindFromKey(ex.Current()))
                    if (f.IsSame(faces[idx[b]]) && smoothAcross(TopoDS::Edge(ex.Current()), faces[idx[a]], faces[idx[b]])) joined = true;
                if (joined) {
                    g.join(static_cast<int>(a), static_cast<int>(b));
                    break;
                }
            }
        }
    std::map<int, std::vector<std::size_t>> comps;
    for (std::size_t i = 0; i < idx.size(); ++i) comps[g.find(static_cast<int>(i))].push_back(i);
    for (const auto& [root, members] : comps) {
        RecognizedElement el;
        el.kind = RecognizedKind::Fillet;
        el.radius = radii[members[0]];
        bool seeded = false;
        for (std::size_t m : members) {
            el.faces.push_back(faces[idx[m]]);
            el.length += lengths[m];
            if (!seeded && proto.count(idx[m])) {
                el.convex = convexOf[m];
                el.side1 = proto[idx[m]].side1;
                el.side2 = proto[idx[m]].side2;
                seeded = true;
            }
        }
        if (!seeded) continue;
        for (const auto& f : el.faces)
            for (std::size_t i = 0; i < faces.size(); ++i)
                if (faces[i].IsSame(f)) used[i] = true;
        out.push_back(std::move(el));
    }
}

void recognizeChamfers(const EdgeFaces& map, const std::vector<TopoDS_Face>& faces, std::vector<bool>& used,
                       std::vector<RecognizedElement>& out) {
    for (std::size_t i = 0; i < faces.size(); ++i) {
        if (used[i]) continue;
        const TopoDS_Face& f = faces[i];
        auto pl = planeOf(f);
        if (!pl) continue;
        std::vector<TopoDS_Edge> edges;
        for (TopExp_Explorer ex(f, TopAbs_EDGE); ex.More(); ex.Next()) {
            if (BRep_Tool::Degenerated(TopoDS::Edge(ex.Current()))) continue;
            bool dup = false;
            for (const auto& e : edges) dup = dup || e.IsSame(ex.Current());
            if (!dup) edges.push_back(TopoDS::Edge(ex.Current()));
        }
        if (edges.size() != 4) continue;
        std::vector<BRepAdaptor_Curve> cs;
        bool lines = true;
        for (const auto& e : edges) {
            cs.emplace_back(e);
            lines = lines && cs.back().GetType() == GeomAbs_Line;
        }
        if (!lines) continue;
        // A strip: two pairs of parallel edges; the longer pair holds the long edges.
        auto lenOf = [&](int k) { return gp_Vec(cs[k].Value(cs[k].FirstParameter()), cs[k].Value(cs[k].LastParameter())).Magnitude(); };
        int partner = -1;
        for (int b = 1; b < 4; ++b)
            if (cs[0].Line().Direction().IsParallel(cs[b].Line().Direction(), 1e-6)) partner = b;
        if (partner < 0) continue;
        std::vector<int> rest;
        for (int k = 1; k < 4; ++k)
            if (k != partner) rest.push_back(k);
        if (!cs[rest[0]].Line().Direction().IsParallel(cs[rest[1]].Line().Direction(), 1e-6)) continue;
        int pairA = 0, pairB = partner;
        if (lenOf(rest[0]) + lenOf(rest[1]) > lenOf(0) + lenOf(partner)) {
            pairA = rest[0];
            pairB = rest[1];
        }
        const gp_Dir longDir = cs[pairA].Line().Direction();
        // Faces across the long edges.
        TopoDS_Face fa, fb;
        for (const auto& [k, dst] : {std::pair<int, TopoDS_Face*>{pairA, &fa}, {pairB, &fb}}) {
            if (!map.Contains(edges[k])) break;
            for (const auto& g : map.FindFromKey(edges[k]))
                if (!g.IsSame(f)) *dst = TopoDS::Face(g);
        }
        if (fa.IsNull() || fb.IsNull() || fa.IsSame(fb)) continue;
        auto pa = planeOf(fa), pb = planeOf(fb);
        if (!pa || !pb) continue;
        auto nf = normalOf(f), na = normalOf(fa), nb = normalOf(fb);
        if (!nf || !na || !nb) continue;
        // Convex chamfer: the interior angles with both faces are obtuse (the normals differ by less than 90 degrees).
        if (nf->Dot(*na) < 1e-3 || nf->Dot(*nb) < 1e-3 || nf->Dot(*na) > 1.0 - 1e-6 || nf->Dot(*nb) > 1.0 - 1e-6) continue;
        // The virtual edge (where the planes of the two sides meet) is parallel to the long edges.
        const gp_Vec virt = gp_Vec(pa->Axis().Direction()).Crossed(gp_Vec(pb->Axis().Direction()));
        if (virt.Magnitude() < 1e-6 || !gp_Dir(virt).IsParallel(longDir, 1e-6)) continue;
        // Distances from the virtual edge: the long edge on each side lies in its plane.
        const double ca = pa->Axis().Direction().Dot(pb->Axis().Direction());
        const double ha = gp_Vec(gp_Pnt(0, 0, 0), pa->Location()).Dot(gp_Vec(pa->Axis().Direction()));
        const double hb = gp_Vec(gp_Pnt(0, 0, 0), pb->Location()).Dot(gp_Vec(pb->Axis().Direction()));
        const double den = 1.0 - ca * ca;
        const gp_Vec p0 = gp_Vec(pa->Axis().Direction()) * ((ha - hb * ca) / den) + gp_Vec(pb->Axis().Direction()) * ((hb - ha * ca) / den);
        const gp_Ax1 virtualEdge(gp_Pnt(p0.X(), p0.Y(), p0.Z()), gp_Dir(virt));
        const double d1 = radialDistance(virtualEdge, midPoint(edges[pairA])), d2 = radialDistance(virtualEdge, midPoint(edges[pairB]));
        if (!(d1 > kTol && d2 > kTol)) continue;
        // The chamfer does not take the whole side face.
        if (!(d1 < maxRadial(virtualEdge, fa) - 1e-6 && d2 < maxRadial(virtualEdge, fb) - 1e-6)) continue;
        RecognizedElement el;
        el.kind = RecognizedKind::Chamfer;
        el.faces = {f};
        el.convex = true;
        el.length = lenOf(pairA);
        // Which long edge lies on which side is arbitrary: side1 is the face across the edge nearer the first side.
        el.side1 = fa;
        el.side2 = fb;
        el.distance1 = d1;
        el.distance2 = d2;
        used[i] = true;
        out.push_back(std::move(el));
    }
}

}  // namespace

std::vector<RecognizedElement> recognizeElements(const TopoDS_Shape& body) {
    std::vector<RecognizedElement> out;
    if (body.IsNull()) return out;
    try {
        const EdgeFaces map = edgeFaces(body);
        const auto faces = facesOf(body);
        std::vector<bool> used(faces.size(), false);
        std::vector<RecognizedElement> holesBosses, fillets, chamfers;
        recognizeCylinders(body, map, faces, used, holesBosses);
        recognizeFillets(map, faces, used, fillets);
        recognizeChamfers(map, faces, used, chamfers);
        for (auto& e : holesBosses)
            if (e.kind == RecognizedKind::Hole) out.push_back(e);
        for (auto& e : fillets) out.push_back(e);
        for (auto& e : chamfers) out.push_back(e);
        for (auto& e : holesBosses)
            if (e.kind == RecognizedKind::Boss) out.push_back(e);
    } catch (const Standard_Failure&) {
        out.clear();
    }
    return out;
}

std::optional<RecognizedElement> recognizedElementOf(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces,
                                                     RecognizedKind kind) {
    for (auto& e : recognizeElements(target)) {
        if (e.kind != kind) continue;
        for (const auto& f : faces)
            if (inList(e.faces, f)) return e;
    }
    return std::nullopt;
}

}  // namespace bendcore::modeling
