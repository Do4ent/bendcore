// Распознавание листового тела: стороны A/B по касательным рёбрам, зоны (стенки и гибы),
// дерево зон от неподвижной грани, отображения зон в плоскость развёртки
// (docs/modeling/SHEET_METAL.md, «Распознавание»).

#include "sheet_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepTools.hxx>
#include <ElCLib.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRep_Tool.hxx>
#include <ElSLib.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <numeric>

namespace bendcore::modeling {

using namespace sheet;

namespace {

std::string describe(const TopoDS_Face& f) {
    auto p = interiorPoint(f);
    if (!p) return "face";
    char buf[96];
    std::snprintf(buf, sizeof buf, "face at (%.3f, %.3f, %.3f)", p->point.X(), p->point.Y(), p->point.Z());
    return buf;
}

const char* typeName(GeomAbs_SurfaceType t) {
    switch (t) {
        case GeomAbs_Plane: return "plane";
        case GeomAbs_Cylinder: return "cylinder";
        case GeomAbs_Cone: return "cone";
        case GeomAbs_Sphere: return "sphere";
        case GeomAbs_Torus: return "torus";
        case GeomAbs_BSplineSurface: return "B-spline";
        default: return "free-form";
    }
}

bool excluded(const std::vector<TopoDS_Shape>& list, const TopoDS_Shape& f) {
    return std::any_of(list.begin(), list.end(), [&](const TopoDS_Shape& s) { return s.IsSame(f); });
}

// Связная по касательным рёбрам компонента граней от seed (только плоскости и цилиндры).
Result<std::vector<TopoDS_Face>> tangentComponent(const TopTools_IndexedDataMapOfShapeListOfShape& edgeFaces,
                                                  const TopoDS_Face& seed, const std::vector<TopoDS_Shape>& skip) {
    std::vector<TopoDS_Face> out{seed};
    std::deque<TopoDS_Face> queue{seed};
    while (!queue.empty()) {
        TopoDS_Face f = queue.front();
        queue.pop_front();
        for (TopExp_Explorer ex(f, TopAbs_EDGE); ex.More(); ex.Next()) {
            const TopoDS_Edge& e = TopoDS::Edge(ex.Current());
            if (BRep_Tool::Degenerated(e)) continue;
            const int idx = edgeFaces.FindIndex(e);
            if (idx == 0) continue;
            for (const TopoDS_Shape& nbs : edgeFaces(idx)) {
                const TopoDS_Face& nb = TopoDS::Face(nbs);
                if (nb.IsSame(f) || sameShape(out, nb) || excluded(skip, nb)) continue;
                if (!tangentAcross(e, f, nb)) continue;
                BRepAdaptor_Surface s(nb, false);
                if (s.GetType() != GeomAbs_Plane && s.GetType() != GeomAbs_Cylinder)
                    return Error{ErrorCode::InvalidInput, std::string("sheet face is not developable (") + typeName(s.GetType()) +
                                                              "): " + describe(nb)};
                out.push_back(nb);
                queue.push_back(nb);
            }
        }
    }
    return out;
}

// Толщина: луч из внутренней точки грани против её внешней нормали до ближайшей грани тела.
Result<std::pair<double, TopoDS_Face>> measureThickness(const TopoDS_Shape& body, const TopoDS_Face& face) {
    auto fp = interiorPoint(face);
    if (!fp) return Error{ErrorCode::InvalidInput, "fixed face has no interior point"};
    IntCurvesFace_ShapeIntersector inter;
    inter.Load(body, 1e-7);
    const gp_Lin ray(fp->point, fp->normal.Reversed());
    inter.Perform(ray, 1e-6, 1e9);
    double best = 1e300;
    TopoDS_Face hit;
    for (int i = 1; i <= inter.NbPnt(); ++i) {
        if (inter.Face(i).IsSame(face)) continue;
        if (inter.WParameter(i) < best) {
            best = inter.WParameter(i);
            hit = inter.Face(i);
        }
    }
    if (hit.IsNull()) return Error{ErrorCode::InvalidInput, "no opposite face under the fixed face: not a sheet"};
    BRepAdaptor_Surface s(hit, false);
    if (s.GetType() != GeomAbs_Plane) return Error{ErrorCode::InvalidInput, "the face opposite the fixed face is not planar: not a sheet"};
    double u0, u1, v0, v1;
    BRepTools::UVBounds(hit, u0, u1, v0, v1);
    const gp_Dir n = faceNormal(hit, 0.5 * (u0 + u1), 0.5 * (v0 + v1));
    if (n.Dot(fp->normal) > -1.0 + 1e-6) return Error{ErrorCode::InvalidInput, "the face opposite the fixed face is not parallel: not a sheet"};
    return std::make_pair(best, hit);
}

double unwrapNear(double u, double ref) {
    while (u - ref > M_PI) u -= 2 * M_PI;
    while (u - ref <= -M_PI) u += 2 * M_PI;
    return u;
}

// Параметр u точки в системе координат цилиндра (как ElSLib).
double angleOf(const gp_Ax3& frame, const gp_Pnt& p) {
    const gp_Vec d(frame.Location(), p);
    return std::atan2(d.Dot(gp_Vec(frame.YDirection())), d.Dot(gp_Vec(frame.XDirection())));
}

struct Group {
    SheetRegionKind kind;
    std::vector<TopoDS_Face> faces;
    gp_Pln plane;
    gp_Cylinder cyl;
};

bool sameGeometry(const Group& g, const TopoDS_Face& f) {
    BRepAdaptor_Surface s(f, false);
    if (g.kind == SheetRegionKind::Wall) {
        if (s.GetType() != GeomAbs_Plane) return false;
        const gp_Pln p = s.Plane();
        return p.Axis().Direction().IsParallel(g.plane.Axis().Direction(), 1e-7) && g.plane.Distance(p.Location()) < kTol;
    }
    if (s.GetType() != GeomAbs_Cylinder) return false;
    const gp_Cylinder c = s.Cylinder();
    return c.Axis().Direction().IsParallel(g.cyl.Axis().Direction(), 1e-7) &&
           gp_Lin(g.cyl.Axis()).Distance(c.Location()) < kTol && std::abs(c.Radius() - g.cyl.Radius()) < kTol;
}

}  // namespace

Result<TopoDS_Face> defaultFixedFace(const TopoDS_Shape& body) {
    TopoDS_Face best;
    double bestArea = 0.0;
    for (const TopoDS_Face& f : facesOf(body)) {
        BRepAdaptor_Surface s(f, false);
        if (s.GetType() != GeomAbs_Plane) continue;
        const double a = areaOf(f);
        if (a <= bestArea) continue;
        const TopoDS_Shape solid = solidContaining(body, f);
        auto t = measureThickness(solid.IsNull() ? body : solid, f);
        if (!t) continue;
        best = f;
        bestArea = a;
    }
    if (best.IsNull()) return Error{ErrorCode::InvalidInput, "the body has no planar face with an opposite parallel face: not a sheet"};
    return best;
}

Result<SheetAnalysis> analyzeSheet(const TopoDS_Shape& shape, const TopoDS_Face& fixedFace, const SheetAnalysisOptions& options) {
    using R = Result<SheetAnalysis>;
    if (shape.IsNull() || fixedFace.IsNull()) return R::failure(ErrorCode::InvalidInput, "sheet body or fixed face is empty");
    TopoDS_Shape body = solidContaining(shape, fixedFace);
    if (body.IsNull()) return R::failure(ErrorCode::InvalidInput, "the fixed face is not a face of a solid of the body");
    BRepAdaptor_Surface fs(fixedFace, false);
    if (fs.GetType() != GeomAbs_Plane) return R::failure(ErrorCode::InvalidInput, "the fixed face must be planar");

    SheetAnalysis an;
    an.body = body;
    auto measured = measureThickness(body, fixedFace);
    if (!measured) return measured.error();
    an.thickness = options.thickness > 0.0 ? options.thickness : measured.value().first;
    if (options.thickness > 0.0 && std::abs(measured.value().first - options.thickness) > 1e-5 * std::max(1.0, options.thickness))
        return R::failure(ErrorCode::InvalidInput, "measured thickness " + num(measured.value().first) +
                                                       " differs from the sheet thickness " + num(options.thickness));
    const double t = an.thickness;

    TopTools_IndexedDataMapOfShapeListOfShape edgeFaces;
    TopExp::MapShapesAndAncestors(body, TopAbs_EDGE, TopAbs_FACE, edgeFaces);
    for (const auto& f : options.formFaces)
        if (!solidContaining(body, f).IsNull()) an.forms.push_back(TopoDS::Face(f));
    std::vector<TopoDS_Shape> skip(an.forms.begin(), an.forms.end());

    auto sideA = tangentComponent(edgeFaces, fixedFace, skip);
    if (!sideA) return sideA.error();
    const TopoDS_Face oppositeSeed = measured.value().second;
    if (sameShape(sideA.value(), oppositeSeed))
        return R::failure(ErrorCode::InvalidInput, "sides A and B of the sheet are joined by tangent faces (rounded edge): not a sheet");
    auto sideB = tangentComponent(edgeFaces, oppositeSeed, skip);
    if (!sideB) return sideB.error();
    for (const auto& f : sideB.value())
        if (sameShape(sideA.value(), f)) return R::failure(ErrorCode::InvalidInput, "sides A and B of the sheet are joined: not a sheet");

    // Зоны: грани стороны A одной геометрии, связанные касательными рёбрами.
    std::vector<Group> groups;
    std::map<int, int> groupOf;  // индекс грани в sideA → группа
    const auto& A = sideA.value();
    for (std::size_t i = 0; i < A.size(); ++i) {
        BRepAdaptor_Surface s(A[i], false);
        int found = -1;
        for (std::size_t g = 0; g < groups.size() && found < 0; ++g) {
            if (!sameGeometry(groups[g], A[i])) continue;
            // смежность с гранью группы
            for (const auto& gf : groups[g].faces) {
                for (TopExp_Explorer ex(A[i], TopAbs_EDGE); ex.More() && found < 0; ex.Next())
                    for (TopExp_Explorer ey(gf, TopAbs_EDGE); ey.More(); ey.Next())
                        if (ex.Current().IsSame(ey.Current())) {
                            found = int(g);
                            break;
                        }
            }
        }
        if (found < 0) {
            Group g;
            g.kind = s.GetType() == GeomAbs_Plane ? SheetRegionKind::Wall : SheetRegionKind::Bend;
            if (g.kind == SheetRegionKind::Wall) g.plane = s.Plane();
            else g.cyl = s.Cylinder();
            groups.push_back(g);
            found = int(groups.size() - 1);
        }
        groups[found].faces.push_back(A[i]);
        groupOf[int(i)] = found;
    }
    auto groupOfFace = [&](const TopoDS_Shape& f) -> int {
        for (std::size_t i = 0; i < A.size(); ++i)
            if (A[i].IsSame(f)) return groupOf[int(i)];
        return -1;
    };
    // Смежность групп: (группа, общее ребро).
    std::vector<std::vector<std::pair<int, TopoDS_Edge>>> adj(groups.size());
    for (std::size_t g = 0; g < groups.size(); ++g) {
        for (const auto& f : groups[g].faces) {
            for (TopExp_Explorer ex(f, TopAbs_EDGE); ex.More(); ex.Next()) {
                const TopoDS_Edge& e = TopoDS::Edge(ex.Current());
                const int idx = edgeFaces.FindIndex(e);
                if (idx == 0) continue;
                for (const TopoDS_Shape& nb : edgeFaces(idx)) {
                    const int h = groupOfFace(nb);
                    if (h < 0 || h == int(g)) continue;
                    if (!tangentAcross(e, f, TopoDS::Face(nb))) continue;
                    adj[g].push_back({h, e});
                }
            }
        }
    }

    // Система координат развёртки.
    auto fixedPoint = interiorPoint(fixedFace);
    if (!fixedPoint) return R::failure(ErrorCode::InvalidInput, "fixed face has no interior point");
    {
        const gp_Pln pl = fs.Plane();
        gp_Dir x = pl.Position().XDirection();
        if (std::abs(x.Dot(fixedPoint->normal)) > 1e-9) x = pl.Position().YDirection();
        an.flatFrame = gp_Ax3(fixedPoint->point, fixedPoint->normal, x);
    }
    const gp_Dir flatZ = an.flatFrame.Direction();

    // Обход от неподвижной зоны.
    const int root = groupOfFace(fixedFace);
    std::vector<int> regionOf(groups.size(), -1);
    std::deque<int> queue{root};
    regionOf[root] = 0;
    SheetRegion r0;
    r0.kind = SheetRegionKind::Wall;
    r0.sideA = groups[root].faces;
    r0.plane = gp_Ax3(fixedPoint->point, fixedPoint->normal, an.flatFrame.XDirection());
    an.regions.push_back(r0);
    std::vector<int> parentGroup(groups.size(), -1);

    auto kFor = [&](const Group& g) {
        for (const auto& [face, k] : options.bendKFactors)
            if (sameShape(g.faces, face)) return k;
        return options.kFactor;
    };
    // Selected bends (options.bendsToUnfold): a face of side A of a bend group, or a face of side B
    // coaxial with the group at the thickness distance and lying over one of its faces. Every
    // selected face must be a face of a bend, otherwise the selection names no bend at all.
    std::vector<bool> groupSelected(groups.size(), false);
    for (const auto& s : options.bendsToUnfold) {
        bool matched = false;
        for (std::size_t g = 0; g < groups.size() && !matched; ++g) {
            if (groups[g].kind != SheetRegionKind::Bend) continue;
            if (sameShape(groups[g].faces, s)) {
                matched = true;
            } else if (s.ShapeType() == TopAbs_FACE && sameShape(sideB.value(), s)) {
                BRepAdaptor_Surface bs(TopoDS::Face(s), false);
                if (bs.GetType() != GeomAbs_Cylinder) continue;
                const gp_Cylinder c = bs.Cylinder();
                const gp_Cylinder& gc = groups[g].cyl;
                if (!c.Axis().Direction().IsParallel(gc.Axis().Direction(), 1e-7)) continue;
                if (gp_Lin(gc.Axis()).Distance(c.Location()) > kTol) continue;
                if (std::abs(std::abs(c.Radius() - gc.Radius()) - t) > 1e-5 * std::max(1.0, t)) continue;
                auto bp = interiorPoint(TopoDS::Face(s));
                if (!bp) continue;
                for (const auto& af : groups[g].faces) {
                    // Parameters in the frame of this face; u is periodic, and the classifier takes only
                    // the values inside the range of the face, so u is shifted into that range.
                    const gp_Cylinder ac = BRepAdaptor_Surface(af, false).Cylinder();
                    double u, v, u0, u1, v0, v1;
                    ElSLib::CylinderParameters(ac.Position(), ac.Radius(), bp->point, u, v);
                    BRepTools::UVBounds(af, u0, u1, v0, v1);
                    u = u0 - 1e-9 + std::fmod(std::fmod(u - u0 + 1e-9, 2 * M_PI) + 2 * M_PI, 2 * M_PI);
                    BRepClass_FaceClassifier cls(af, gp_Pnt2d(u, v), 1e-6);
                    if (cls.State() != TopAbs_OUT) {
                        matched = true;
                        break;
                    }
                }
            }
            if (matched) groupSelected[g] = true;
        }
        if (!matched)
            return R::failure(ErrorCode::InvalidInput, "the selected face is not a bend of the sheet: choose a cylindrical bend face (" +
                                                           (s.ShapeType() == TopAbs_FACE ? describe(TopoDS::Face(s)) : std::string("not a face")) + ")");
    }
    auto unfoldBend = [&](const Group& g) {
        if (options.bendsToUnfold.empty()) return true;
        return bool(groupSelected[std::size_t(&g - groups.data())]);
    };

    while (!queue.empty()) {
        const int g = queue.front();
        queue.pop_front();
        const int ri = regionOf[g];
        for (const auto& [h, edge] : adj[g]) {
            if (h == parentGroup[g]) continue;
            if (regionOf[h] >= 0) {
                if (parentGroup[h] == g) continue;
                return R::failure(ErrorCode::InvalidInput,
                                  "closed loop of bends: the sheet cannot be unfolded without a rip (" + describe(groups[h].faces.front()) + ")");
            }
            // A copy: an.regions.push_back below reallocates the vector, a reference would dangle.
            const SheetRegion parent = an.regions[ri];
            const Group& G = groups[h];
            SheetRegion reg;
            reg.kind = G.kind;
            reg.parent = ri;
            reg.sideA = G.faces;
            if (G.kind == SheetRegionKind::Wall) {
                if (parent.kind == SheetRegionKind::Wall)
                    return R::failure(ErrorCode::InvalidInput, "walls joined without a bend: " + describe(G.faces.front()));
                // Стенка после гиба: переход описан при обработке гиба (ниже), сюда не попадаем.
                return R::failure(ErrorCode::OperationFailed, "internal: wall reached before its bend");
            }
            if (parent.kind == SheetRegionKind::Bend)
                return R::failure(ErrorCode::Unsupported, "consecutive bends without a wall between them are not supported: " +
                                                              describe(G.faces.front()));
            // Гиб.
            const gp_Cylinder cyl = G.cyl;
            reg.frame = cyl.Position();
            reg.radiusA = cyl.Radius();
            BRepAdaptor_Curve ec(edge);
            const gp_Pnt em = ec.Value(0.5 * (ec.FirstParameter() + ec.LastParameter()));
            reg.u0 = angleOf(reg.frame, em);
            // Направление σ: родительская стенка лежит против касательной ∂P/∂u·σ от линии примыкания.
            {
                const gp_Pnt e0 = ElSLib::CylinderValue(reg.u0, 0.0, reg.frame, reg.radiusA);
                const gp_Vec tu = gp_Vec(reg.frame.XDirection()) * -std::sin(reg.u0) + gp_Vec(reg.frame.YDirection()) * std::cos(reg.u0);
                auto pp = interiorPoint(parent.sideA.front());
                if (!pp) return R::failure(ErrorCode::OperationFailed, "wall face has no interior point");
                double u, v;
                ElSLib::CylinderParameters(reg.frame, reg.radiusA, em, u, v);
                const gp_Pnt base = ElSLib::CylinderValue(reg.u0, v, reg.frame, reg.radiusA);
                (void)e0;
                reg.sigma = gp_Vec(base, pp->point).Dot(tu) < 0 ? 1.0 : -1.0;
            }
            // Угол и протяжённость: вершины и точки рёбер граней гиба, σ·(u − u0) в [0, 2π).
            double wMax = 0.0, vMin = 1e300, vMax = -1e300;
            for (const auto& f : G.faces) {
                for (TopExp_Explorer ex(f, TopAbs_EDGE); ex.More(); ex.Next()) {
                    BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
                    for (double sp : {0.0, 0.25, 0.5, 0.75, 1.0}) {
                        const gp_Pnt p = c.Value(c.FirstParameter() + sp * (c.LastParameter() - c.FirstParameter()));
                        double u, v;
                        ElSLib::CylinderParameters(reg.frame, reg.radiusA, p, u, v);
                        double w = std::fmod(reg.sigma * (u - reg.u0) + 8 * M_PI, 2 * M_PI);
                        if (w > 2 * M_PI - 1e-6) w = 0.0;
                        wMax = std::max(wMax, w);
                        vMin = std::min(vMin, v);
                        vMax = std::max(vMax, v);
                    }
                }
            }
            reg.angle = wMax;
            if (!(reg.angle > 1e-9)) return R::failure(ErrorCode::InvalidInput, "bend of zero angle: " + describe(G.faces.front()));
            reg.vMin = vMin;
            reg.vMax = vMax;
            // Сторона A — внутренняя (нормаль к оси) или наружная.
            auto fp = interiorPoint(G.faces.front());
            if (!fp) return R::failure(ErrorCode::OperationFailed, "bend face has no interior point");
            const gp_Pnt onAxis = ElCLib::Value(ElCLib::Parameter(gp_Lin(cyl.Axis()), fp->point), gp_Lin(cyl.Axis()));
            const bool aOuter = gp_Vec(onAxis, fp->point).Dot(gp_Vec(fp->normal)) > 0;
            reg.radiusB = aOuter ? reg.radiusA - t : reg.radiusA + t;
            if (reg.radiusB < -1e-9) return R::failure(ErrorCode::InvalidInput, "bend radius smaller than the thickness: " + describe(G.faces.front()));
            reg.radiusB = std::max(reg.radiusB, 0.0);
            reg.innerRadius = std::min(reg.radiusA, reg.radiusB);
            reg.up = !aOuter;
            reg.kFactor = kFor(G);
            reg.neutral = reg.innerRadius + reg.kFactor * t;
            reg.unfolded = unfoldBend(G);
            reg.toFlat = parent.toFlat;
            const gp_Dir X = reg.frame.XDirection(), Y = reg.frame.YDirection(), Z = reg.frame.Direction();
            const gp_Pnt e0 = ElSLib::CylinderValue(reg.u0, 0.0, reg.frame, reg.radiusA);
            gp_Vec tau0 = (gp_Vec(X) * -std::sin(reg.u0) + gp_Vec(Y) * std::cos(reg.u0)) * reg.sigma;
            reg.devOrigin = e0.Transformed(parent.toFlat);
            reg.devAlong = tau0.Normalized().Transformed(parent.toFlat);
            reg.devAxis = gp_Vec(Z).Transformed(parent.toFlat);
            const int bi = int(an.regions.size());
            an.regions.push_back(reg);
            regionOf[h] = bi;
            parentGroup[h] = g;
            // Дочерние стенки гиба.
            for (const auto& [w, wedge] : adj[h]) {
                if (w == g) continue;
                if (groups[w].kind != SheetRegionKind::Wall)
                    return R::failure(ErrorCode::Unsupported, "consecutive bends without a wall between them are not supported: " +
                                                                  describe(groups[w].faces.front()));
                if (regionOf[w] >= 0 && parentGroup[w] == h) continue;
                if (regionOf[w] >= 0)
                    return R::failure(ErrorCode::InvalidInput,
                                      "closed loop of bends: the sheet cannot be unfolded without a rip (" + describe(groups[w].faces.front()) + ")");
                BRepAdaptor_Curve wc(wedge);
                const gp_Pnt wm = wc.Value(0.5 * (wc.FirstParameter() + wc.LastParameter()));
                double wu = std::fmod(reg.sigma * (angleOf(reg.frame, wm) - reg.u0) + 8 * M_PI, 2 * M_PI);
                if (wu > 2 * M_PI - 1e-7) wu = 0.0;
                if (std::abs(wu - reg.angle) > 1e-5)
                    return R::failure(ErrorCode::InvalidInput, "a wall joins a bend not at its end: " + describe(groups[w].faces.front()));
                SheetRegion wall;
                wall.kind = SheetRegionKind::Wall;
                wall.parent = bi;
                wall.sideA = groups[w].faces;
                {
                    auto wp = interiorPoint(groups[w].faces.front());
                    if (!wp) return R::failure(ErrorCode::OperationFailed, "wall face has no interior point");
                    gp_Dir wx = groups[w].plane.Position().XDirection();
                    if (std::abs(wx.Dot(wp->normal)) > 1e-9) wx = groups[w].plane.Position().YDirection();
                    wall.plane = gp_Ax3(wp->point, wp->normal, wx);
                }
                gp_Trsf rot, tr;
                rot.SetRotation(gp_Ax1(reg.frame.Location(), gp_Dir(gp_Vec(X).Crossed(gp_Vec(Y)))), -reg.sigma * reg.angle);
                if (reg.unfolded) tr.SetTranslation(tau0.Normalized() * (reg.neutral * reg.angle));
                wall.toFlat = reg.unfolded ? parent.toFlat * tr * rot : parent.toFlat;
                const int wi = int(an.regions.size());
                an.regions.push_back(wall);
                regionOf[w] = wi;
                parentGroup[w] = h;
                queue.push_back(w);
            }
        }
    }
    // Грани стороны B по зонам.
    for (const auto& f : sideB.value()) {
        BRepAdaptor_Surface s(f, false);
        auto fp = interiorPoint(f);
        if (!fp) continue;
        int best = -1;
        for (std::size_t i = 0; i < an.regions.size() && best < 0; ++i) {
            const SheetRegion& r = an.regions[i];
            if (r.kind == SheetRegionKind::Wall && s.GetType() == GeomAbs_Plane) {
                const gp_Pln pa(r.plane);
                if (!s.Plane().Axis().Direction().IsParallel(pa.Axis().Direction(), 1e-7)) continue;
                if (std::abs(pa.Distance(fp->point) - t) > 1e-5 * std::max(1.0, t)) continue;
                const gp_Pnt proj = fp->point.Translated(gp_Vec(r.plane.Direction()) * t);
                for (const auto& af : r.sideA) {
                    BRepAdaptor_Surface as(af, false);
                    double u, v;
                    ElSLib::Parameters(as.Plane(), proj, u, v);
                    BRepClass_FaceClassifier cls(af, gp_Pnt2d(u, v), 1e-6);
                    if (cls.State() != TopAbs_OUT) {
                        best = int(i);
                        break;
                    }
                }
            } else if (r.kind == SheetRegionKind::Bend && s.GetType() == GeomAbs_Cylinder) {
                const gp_Cylinder c = s.Cylinder();
                if (!c.Axis().Direction().IsParallel(r.frame.Direction(), 1e-7)) continue;
                if (gp_Lin(gp_Ax1(r.frame.Location(), r.frame.Direction())).Distance(c.Location()) > kTol) continue;
                if (std::abs(c.Radius() - r.radiusB) > 1e-5 * std::max(1.0, t)) continue;
                best = int(i);
            }
        }
        if (best >= 0) an.regions[best].sideB.push_back(f);
        else an.warnings.push_back("side B " + describe(f) + " has no matching side A zone");
    }
    for (const SheetRegion& r : an.regions)
        if (r.kind == SheetRegionKind::Bend && r.sideB.empty())
            return R::failure(ErrorCode::InvalidInput, "bend without the coaxial face on side B (thickness is not constant): " +
                                                           describe(r.sideA.front()));
    for (const auto& f : facesOf(body)) {
        if (sameShape(A, f) || sameShape(sideB.value(), f) || sameShape(an.forms, f)) continue;
        an.lateral.push_back(f);
    }
    (void)flatZ;
    return an;
}

gp_Pnt sheetToFlat(const SheetAnalysis& an, const SheetRegion& r, const gp_Pnt& p) {
    if (r.kind == SheetRegionKind::Wall || !r.unfolded) return p.Transformed(r.toFlat);
    const gp_Vec d(r.frame.Location(), p);
    const double x = d.Dot(gp_Vec(r.frame.XDirection())), y = d.Dot(gp_Vec(r.frame.YDirection()));
    const double v = d.Dot(gp_Vec(r.frame.Direction()));
    double w = std::fmod(r.sigma * (std::atan2(y, x) - r.u0) + 8 * M_PI, 2 * M_PI);
    if (w > r.angle + 0.5 * (2 * M_PI - r.angle)) w -= 2 * M_PI;
    const double rad = std::hypot(x, y);
    const double depth = (rad - r.radiusA) / (r.radiusB - r.radiusA) * an.thickness;
    return r.devOrigin.Translated(r.devAlong * (w * r.neutral) + r.devAxis * v -
                                  gp_Vec(an.flatFrame.Direction()) * depth);
}

gp_Pnt sheetFromFlat(const SheetAnalysis& an, const SheetRegion& r, const gp_Pnt& q) {
    if (r.kind == SheetRegionKind::Wall || !r.unfolded) return q.Transformed(r.toFlat.Inverted());
    const gp_Vec d(r.devOrigin, q);
    const double s = d.Dot(r.devAlong), v = d.Dot(r.devAxis);
    const double depth = -d.Dot(gp_Vec(an.flatFrame.Direction()));
    const double u = r.u0 + r.sigma * s / r.neutral;
    const double rad = r.radiusA + (r.radiusB - r.radiusA) * depth / an.thickness;
    return ElSLib::CylinderValue(u, v, r.frame, rad);
}

}  // namespace bendcore::modeling
