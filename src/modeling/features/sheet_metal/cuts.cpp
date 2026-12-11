// Вырез по нормали, разгрузка угла, замыкание угла, преобразование в листовое
// (docs/modeling/SHEET_METAL.md).

#include "sheet_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeHalfSpace.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <ElCLib.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Circ.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace sheet;

namespace {

using R = Result<FeatureResult>;

double diag(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::Add(s, b);
    return std::sqrt(b.SquareExtent());
}

// Вычитание набора инструментов из тела с историей.
Result<FeatureResult> cutTools(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& tools, const char* what) {
    if (tools.empty()) return R::failure(ErrorCode::InvalidInput, std::string(what) + " does not reach the sheet");
    auto step = detail::booleanWithHistory(kernel::BooleanType::Cut, {body}, tools, true, true);
    if (!step) return R::failure(step.error().code, std::string(what) + ": " + step.error().message);
    const double v0 = volumeOf(body), v1 = volumeOf(step.value().shape);
    if (std::abs(v0 - v1) <= 1e-9 * std::max(1.0, v0)) return R::failure(ErrorCode::InvalidInput, std::string(what) + " removes no material");
    if (detail::countSolids(step.value().shape) == 0) return R::failure(ErrorCode::InvalidInput, std::string(what) + " removes the whole sheet");
    FeatureResult out;
    out.shape = step.value().shape;
    out.history = step.value().history;
    out.tool = makeCompound(tools);
    out.warnings = step.value().warnings;
    return out;
}

// Утолщение кусков граней стороны A (вырез перпендикулярно листу в каждой зоне).
Result<std::vector<TopoDS_Shape>> normalTools(const SheetAnalysis& an, const std::vector<std::pair<int, TopoDS_Face>>& pieces) {
    std::vector<TopoDS_Shape> tools;
    for (const auto& [ri, f] : pieces) {
        (void)ri;
        auto th = thickenFace(f, -an.thickness);
        if (!th) return th.error();
        tools.push_back(th.value());
    }
    return tools;
}

// Куски граней стороны A внутри тела tool.
std::vector<std::pair<int, TopoDS_Face>> sideAPiecesIn(const SheetAnalysis& an, const TopoDS_Shape& tool) {
    std::vector<std::pair<int, TopoDS_Face>> out;
    for (std::size_t i = 0; i < an.regions.size(); ++i)
        for (const TopoDS_Face& f : an.regions[i].sideA) {
            BRepAlgoAPI_Common c(f, tool);
            if (!c.IsDone()) continue;
            for (TopExp_Explorer ex(c.Shape(), TopAbs_FACE); ex.More(); ex.Next())
                if (areaOf(ex.Current()) > 1e-9) out.push_back({int(i), TopoDS::Face(ex.Current())});
        }
    return out;
}

int regionOfFace(const SheetAnalysis& an, const TopoDS_Shape& f) {
    for (std::size_t i = 0; i < an.regions.size(); ++i)
        if (sameShape(an.regions[i].sideA, f) || sameShape(an.regions[i].sideB, f)) return int(i);
    return -1;
}

// Плоские грани листа, примыкающие к торцу end: пары параллельных граней стенки.
struct WallFaces {
    gp_Pln a, b;  // две грани листа (лицевые)
    gp_Dir endNormal;
    gp_Pnt endCenter;
};

Result<WallFaces> wallOfEnd(const TopoDS_Shape& body, const TopoDS_Shape& endShape, double t) {
    using RW = Result<WallFaces>;
    if (endShape.IsNull() || endShape.ShapeType() != TopAbs_FACE) return RW::failure(ErrorCode::InvalidInput, "corner closure needs flange end faces");
    const TopoDS_Face end = TopoDS::Face(endShape);
    if (BRepAdaptor_Surface(end, false).GetType() != GeomAbs_Plane) return RW::failure(ErrorCode::InvalidInput, "flange end face must be planar");
    auto ep = interiorPoint(end);
    if (!ep) return RW::failure(ErrorCode::InvalidInput, "end face has no interior point");
    TopTools_IndexedDataMapOfShapeListOfShape ef;
    TopExp::MapShapesAndAncestors(body, TopAbs_EDGE, TopAbs_FACE, ef);
    std::vector<gp_Pln> planes;
    for (TopExp_Explorer ex(end, TopAbs_EDGE); ex.More(); ex.Next()) {
        const int idx = ef.FindIndex(ex.Current());
        if (idx == 0) continue;
        for (const auto& nb : ef(idx)) {
            if (nb.IsSame(end)) continue;
            BRepAdaptor_Surface s(TopoDS::Face(nb), false);
            if (s.GetType() != GeomAbs_Plane) continue;
            if (std::abs(s.Plane().Axis().Direction().Dot(ep->normal)) > 1e-6) continue;
            planes.push_back(s.Plane());
        }
    }
    for (std::size_t i = 0; i < planes.size(); ++i)
        for (std::size_t j = i + 1; j < planes.size(); ++j) {
            if (!planes[i].Axis().Direction().IsParallel(planes[j].Axis().Direction(), 1e-7)) continue;
            if (std::abs(planes[i].Distance(planes[j].Location()) - t) > 1e-5 * std::max(1.0, t)) continue;
            WallFaces w;
            w.a = planes[i];
            w.b = planes[j];
            w.endNormal = ep->normal;
            w.endCenter = ep->point;
            return w;
        }
    return RW::failure(ErrorCode::InvalidInput, "the end face does not belong to a flat flange wall of thickness " + num(t));
}

// Прямая часть торца фланца: торец, включающий гиб (дуги), обрезается плоскостью через точки
// касания дуг и прямых рёбер стенки; зона гиба в углу не продлевается (она остаётся на разгрузку
// угла). Торец без дуг возвращается как есть.
TopoDS_Shape wallPartOfEnd(const TopoDS_Face& end) {
    std::vector<std::pair<gp_Pnt, gp_Pnt>> arcs;  // концы дуг и центры (пара: точка, центр)
    std::vector<std::pair<gp_Pnt, gp_Pnt>> lines;
    for (TopExp_Explorer ex(end, TopAbs_EDGE); ex.More(); ex.Next()) {
        const TopoDS_Edge e = TopoDS::Edge(ex.Current());
        BRepAdaptor_Curve c(e);
        if (c.GetType() == GeomAbs_Circle) {
            arcs.push_back({c.Value(c.FirstParameter()), c.Circle().Location()});
            arcs.push_back({c.Value(c.LastParameter()), c.Circle().Location()});
        } else if (c.GetType() == GeomAbs_Line) {
            lines.push_back({c.Value(c.FirstParameter()), c.Value(c.LastParameter())});
        }
    }
    if (arcs.empty()) return end;
    for (const auto& [a, b] : lines) {
        for (int k = 0; k < 2; ++k) {
            const gp_Pnt p = k == 0 ? a : b, q = k == 0 ? b : a;
            if (p.Distance(q) < 1e-6) continue;
            for (const auto& [ap, center] : arcs) {
                if (ap.Distance(p) > 1e-6) continue;
                const gp_Vec d(p, q), radial(center, p);
                if (std::abs(d.Normalized().Dot(radial.Normalized())) > 1e-6) continue;  // прямая касательна дуге
                const gp_Pln cutPlane(p, gp_Dir(d));
                TopoDS_Face big = BRepBuilderAPI_MakeFace(cutPlane, -1e5, 1e5, -1e5, 1e5).Face();
                BRepPrimAPI_MakeHalfSpace hs(big, q);
                BRepAlgoAPI_Common cm(end, hs.Solid());
                if (cm.IsDone() && !cm.Shape().IsNull()) {
                    for (TopExp_Explorer fx(cm.Shape(), TopAbs_FACE); fx.More(); fx.Next())
                        if (areaOf(fx.Current()) > 1e-9) return fx.Current();
                }
                return end;
            }
        }
    }
    return end;
}

// Продление торца end по нормали до плоскости target (материал — на стороне торца).
Result<TopoDS_Shape> extendTo(const TopoDS_Shape& body, const TopoDS_Face& end, const gp_Dir& n, const gp_Pln& target) {
    const double D = 2 * diag(body) + 10;
    BRepPrimAPI_MakePrism prism(wallPartOfEnd(end), gp_Vec(n) * D);
    if (!prism.IsDone()) return Error{ErrorCode::OperationFailed, "flange extension not built"};
    auto ep = interiorPoint(end);
    // Плоскость должна быть впереди торца.
    const gp_Lin ray(ep->point, n);
    const double denom = target.Axis().Direction().Dot(n);
    if (std::abs(denom) < 1e-9) return Error{ErrorCode::InvalidInput, "the flange end is parallel to the other flange"};
    const double s = gp_Vec(ep->point, target.Location()).Dot(gp_Vec(target.Axis().Direction())) / denom;
    if (s <= 1e-7) return Error{ErrorCode::InvalidInput, "the corner is already closed at this flange"};
    TopoDS_Face big = BRepBuilderAPI_MakeFace(target, -1e5, 1e5, -1e5, 1e5).Face();
    BRepPrimAPI_MakeHalfSpace hs(big, ep->point);
    BRepAlgoAPI_Common cm(prism.Shape(), hs.Solid());
    if (!cm.IsDone() || detail::countSolids(cm.Shape()) == 0) return Error{ErrorCode::OperationFailed, "flange extension trimming failed"};
    return cm.Shape();
}

// Плоскость листа wall, ближайшая к точке p, и дальняя.
std::pair<gp_Pln, gp_Pln> nearFar(const WallFaces& w, const gp_Pnt& p) {
    return w.a.Distance(p) <= w.b.Distance(p) ? std::make_pair(w.a, w.b) : std::make_pair(w.b, w.a);
}

gp_Pln shifted(const gp_Pln& pl, const gp_Pnt& toward, double d) {
    gp_Dir n = pl.Axis().Direction();
    if (gp_Vec(pl.Location(), toward).Dot(gp_Vec(n)) < 0) n.Reverse();
    return gp_Pln(pl.Location().Translated(gp_Vec(n) * d), n);
}

}  // namespace

Result<FeatureResult> normalCut(const TopoDS_Shape& body, const TopoDS_Face& fixedFace, const Profile& profile, double thickness) {
    auto an = analyzeSheet(body, fixedFace, SheetAnalysisOptions{thickness, 0.44});
    if (!an) return an.error();
    auto pl = detail::validateProfile(profile);
    if (!pl) return pl.error();
    const double D = 2 * diag(body) + 10;
    try {
        const gp_Vec n(profile.placement.Direction());
        gp_Trsf back;
        back.SetTranslation(n * -D);
        const TopoDS_Shape start = BRepBuilderAPI_Transform(profile.face, back, true).Shape();
        BRepPrimAPI_MakePrism prism(start, n * (2 * D));
        if (!prism.IsDone()) return R::failure(ErrorCode::OperationFailed, "normal cut: projection prism failed");
        auto pieces = sideAPiecesIn(an.value(), prism.Shape());
        auto tools = normalTools(an.value(), pieces);
        if (!tools) return tools.error();
        auto out = cutTools(an.value().body, tools.value(), "normal cut");
        if (!out) return out;
        if (!an.value().body.IsSame(body)) {
            // Многотельная деталь: остальные тела переходят без изменений.
            std::vector<TopoDS_Shape> all;
            for (TopExp_Explorer ex(body, TopAbs_SOLID); ex.More(); ex.Next())
                all.push_back(ex.Current().IsSame(an.value().body) ? out.value().shape : ex.Current());
            out.value().shape = makeCompound(all);
        }
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("normal cut", e.GetMessageString()));
    }
}

Result<FeatureResult> cornerRelief(const TopoDS_Shape& body, const TopoDS_Face& fixedFace, const TopoDS_Shape& bendA,
                                   const TopoDS_Shape& bendB, CornerReliefType type, double size, const SheetAnalysisOptions& options) {
    SheetAnalysisOptions opt = options;
    opt.bendsToUnfold.clear();
    auto an = analyzeSheet(body, fixedFace, opt);
    if (!an) return an.error();
    const SheetAnalysis& A = an.value();
    const int ia = regionOfFace(A, bendA), ib = regionOfFace(A, bendB);
    if (ia < 0 || ib < 0 || A.regions[ia].kind != SheetRegionKind::Bend || A.regions[ib].kind != SheetRegionKind::Bend)
        return R::failure(ErrorCode::InvalidInput, "corner relief needs two bend faces of the sheet");
    if (ia == ib) return R::failure(ErrorCode::InvalidInput, "corner relief needs two different bends");
    const SheetRegion& ra = A.regions[ia];
    const SheetRegion& rb = A.regions[ib];
    if (ra.parent != rb.parent) return R::failure(ErrorCode::InvalidInput, "the bends of a corner relief must start from the same wall");
    if (size < 0) return R::failure(ErrorCode::InvalidInput, "corner relief size must be >= 0");
    // Пересечение начальных линий зон гибов в развёртке.
    const gp_Vec ua = ra.devAxis, ub = rb.devAxis;
    const gp_Vec cr = ua.Crossed(ub);
    if (cr.Magnitude() < 1e-9) return R::failure(ErrorCode::InvalidInput, "the bends are parallel: no corner between them");
    const gp_Vec d(ra.devOrigin, rb.devOrigin);
    const double sa = d.Crossed(ub).Dot(cr) / cr.SquareMagnitude();
    const gp_Pnt corner = ra.devOrigin.Translated(ua * sa);
    const double baA = ra.neutral * ra.angle, baB = rb.neutral * rb.angle;
    const gp_Dir z = A.flatFrame.Direction();
    try {
        TopoDS_Face tool;
        if (type == CornerReliefType::Square) {
            const double side = size > 0 ? size : std::max(baA, baB);
            const gp_Pnt p0 = corner, p1 = corner.Translated(ra.devAlong * side),
                         p2 = corner.Translated(ra.devAlong * side + rb.devAlong * side), p3 = corner.Translated(rb.devAlong * side);
            BRepBuilderAPI_MakePolygon poly(p0, p1, p2, p3, Standard_True);
            tool = BRepBuilderAPI_MakeFace(gp_Pln(corner, z), poly.Wire(), Standard_True).Face();
        } else {
            const gp_Pnt c = corner.Translated(ra.devAlong * (baA / 2) + rb.devAlong * (baB / 2));
            const double r = size > 0 ? size / 2 : 0.5 * std::sqrt(baA * baA + baB * baB);
            TopoDS_Edge e = BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(c, z), r)).Edge();
            tool = BRepBuilderAPI_MakeFace(gp_Pln(c, z), BRepBuilderAPI_MakeWire(e).Wire(), Standard_True).Face();
        }
        // Кусок выреза в каждой зоне развёртки → обратно на согнутое тело → утолщение.
        std::vector<TopoDS_Shape> tools;
        for (std::size_t i = 0; i < A.regions.size(); ++i) {
            const SheetRegion& r = A.regions[i];
            for (const TopoDS_Face& f : r.sideA) {
                TopoDS_Face flat;
                if (r.kind == SheetRegionKind::Bend) {
                    auto dev = developBendFace(A, r, f);
                    if (!dev) return dev.error();
                    flat = dev.value();
                } else {
                    flat = TopoDS::Face(BRepBuilderAPI_Transform(f, r.toFlat, true).Shape());
                }
                BRepAlgoAPI_Common c(flat, tool);
                if (!c.IsDone()) continue;
                for (TopExp_Explorer ex(c.Shape(), TopAbs_FACE); ex.More(); ex.Next()) {
                    TopoDS_Face piece = TopoDS::Face(ex.Current());
                    if (areaOf(piece) < 1e-9) continue;
                    auto ip = interiorPoint(piece);
                    if (ip && ip->normal.Dot(z) < 0) piece.Reverse();
                    TopoDS_Face folded;
                    if (r.kind == SheetRegionKind::Bend) {
                        auto w = wrapFlatFace(A, r, piece);
                        if (!w) return w.error();
                        folded = w.value();
                    } else {
                        folded = TopoDS::Face(BRepBuilderAPI_Transform(piece, r.toFlat.Inverted(), true).Shape());
                    }
                    auto th = thickenFace(folded, -A.thickness);
                    if (!th) return th.error();
                    tools.push_back(th.value());
                }
            }
        }
        return cutTools(A.body, tools, "corner relief");
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("corner relief", e.GetMessageString()));
    }
}

Result<FeatureResult> closeCorner(const TopoDS_Shape& body, const TopoDS_Shape& endA, const TopoDS_Shape& endB, CornerClosure type,
                                  double gap, double thickness) {
    if (!(thickness > 0)) return R::failure(ErrorCode::InvalidInput, "sheet thickness must be > 0");
    if (gap < 0) return R::failure(ErrorCode::InvalidInput, "corner gap must be >= 0");
    if (endA.IsSame(endB)) return R::failure(ErrorCode::InvalidInput, "corner closure needs two different flange ends");
    auto wa = wallOfEnd(body, endA, thickness);
    if (!wa) return wa.error();
    auto wb = wallOfEnd(body, endB, thickness);
    if (!wb) return wb.error();
    const WallFaces& A = wa.value();
    const WallFaces& B = wb.value();
    if (A.a.Axis().Direction().IsParallel(B.a.Axis().Direction(), 1e-6))
        return R::failure(ErrorCode::InvalidInput, "the flanges are parallel: no corner between them");
    // Ближняя к другому фланцу плоскость — внутренняя.
    auto [innerB, outerB] = nearFar(B, A.endCenter);
    auto [innerA, outerA] = nearFar(A, B.endCenter);
    gp_Pln targetA, targetB;
    switch (type) {
        case CornerClosure::Gap:
            targetA = shifted(innerB, A.endCenter, gap);
            targetB = shifted(innerA, B.endCenter, gap);
            break;
        case CornerClosure::Overlap:
            targetA = outerB;
            targetB = shifted(innerA, B.endCenter, gap);
            break;
        case CornerClosure::Butt: {
            // Стык по плоскости через линии пересечения наружных и внутренних плоскостей.
            const gp_Dir L(gp_Vec(A.a.Axis().Direction()).Crossed(gp_Vec(B.a.Axis().Direction())));
            auto meet = [&](const gp_Pln& p, const gp_Pln& q) {
                // Точка на линии пересечения p и q в плоскости через endCenter A, перпендикулярной L.
                const gp_Pln m(A.endCenter, L);
                const gp_Dir n1 = p.Axis().Direction(), n2 = q.Axis().Direction(), n3 = m.Axis().Direction();
                const double d1 = gp_Vec(n1).Dot(gp_Vec(p.Location().XYZ())), d2 = gp_Vec(n2).Dot(gp_Vec(q.Location().XYZ())),
                             d3 = gp_Vec(n3).Dot(gp_Vec(m.Location().XYZ()));
                const gp_Vec c23 = gp_Vec(n2).Crossed(gp_Vec(n3)), c31 = gp_Vec(n3).Crossed(gp_Vec(n1)), c12 = gp_Vec(n1).Crossed(gp_Vec(n2));
                const double det = gp_Vec(n1).Dot(c23);
                return gp_Pnt((c23 * d1 + c31 * d2 + c12 * d3).XYZ() / det);
            };
            const gp_Pnt po = meet(outerA, outerB), pi = meet(innerA, innerB);
            const gp_Vec nrm = gp_Vec(po, pi).Crossed(gp_Vec(L));
            if (nrm.Magnitude() < 1e-9) return R::failure(ErrorCode::InvalidInput, "butt corner plane is undefined");
            const gp_Pln mid(po, gp_Dir(nrm));
            targetA = shifted(mid, A.endCenter, gap / 2);
            targetB = shifted(mid, B.endCenter, gap / 2);
            break;
        }
    }
    try {
        auto ea = extendTo(body, TopoDS::Face(endA), A.endNormal, targetA);
        if (!ea) return R::failure(ea.error().code, "corner closure, first flange: " + ea.error().message);
        auto eb = extendTo(body, TopoDS::Face(endB), B.endNormal, targetB);
        if (!eb) return R::failure(eb.error().code, "corner closure, second flange: " + eb.error().message);
        {
            BRepAlgoAPI_Common c(ea.value(), eb.value());
            if (c.IsDone() && volumeOf(c.Shape()) > 1e-9) return R::failure(ErrorCode::InvalidInput, "flanges intersect: the corner extensions overlap");
        }
        for (const auto& e : {ea.value(), eb.value()}) {
            BRepAlgoAPI_Common c(body, e);
            if (c.IsDone() && volumeOf(c.Shape()) > 1e-6 * std::max(1.0, volumeOf(e)))
                return R::failure(ErrorCode::InvalidInput, "flanges intersect: the corner extension overlaps the body");
        }
        auto step = detail::booleanWithHistory(kernel::BooleanType::Fuse, {body}, {ea.value(), eb.value()}, true, true);
        if (!step) return R::failure(step.error().code, "corner closure: " + step.error().message);
        FeatureResult out;
        out.shape = step.value().shape;
        out.history = step.value().history;
        out.tool = makeCompound({ea.value(), eb.value()});
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("corner closure", e.GetMessageString()));
    }
}

Result<ConvertResult> convertToSheet(const TopoDS_Shape& body, const TopoDS_Face& fixedFace, const std::vector<TopoDS_Shape>& ripEdges,
                                     double ripGap) {
    using RC = Result<ConvertResult>;
    ConvertResult out;
    out.result.shape = body;
    out.result.history = detail::newHistory();
    TopoDS_Face fixed = fixedFace;
    try {
        if (!ripEdges.empty()) {
            if (!(ripGap > 0)) return RC::failure(ErrorCode::InvalidInput, "rip gap must be > 0");
            TopTools_IndexedDataMapOfShapeListOfShape ef;
            TopExp::MapShapesAndAncestors(body, TopAbs_EDGE, TopAbs_FACE, ef);
            std::vector<TopoDS_Shape> tools;
            const double D = diag(body);
            for (const auto& e : ripEdges) {
                if (e.ShapeType() != TopAbs_EDGE) return RC::failure(ErrorCode::InvalidInput, "rip reference must be an edge");
                BRepAdaptor_Curve c(TopoDS::Edge(e));
                if (c.GetType() != GeomAbs_Line) return RC::failure(ErrorCode::InvalidInput, "rip edges must be straight");
                const int idx = ef.FindIndex(e);
                if (idx == 0 || ef(idx).Extent() != 2) return RC::failure(ErrorCode::InvalidInput, "rip edge must border two faces of the body");
                gp_Vec nsum(0, 0, 0);
                for (const auto& f : ef(idx)) {
                    auto ip = interiorPoint(TopoDS::Face(f));
                    if (!ip) return RC::failure(ErrorCode::InvalidInput, "rip face has no interior point");
                    nsum += gp_Vec(ip->normal);
                }
                if (nsum.Magnitude() < 1e-9) return RC::failure(ErrorCode::InvalidInput, "rip edge is not a corner edge");
                const gp_Dir into(-nsum);
                TopoDS_Vertex v1, v2;
                TopExp::Vertices(TopoDS::Edge(e), v1, v2);
                const gp_Pnt a = BRep_Tool::Pnt(v1), b = BRep_Tool::Pnt(v2);
                const gp_Dir along(gp_Vec(a, b));
                const gp_Dir side(gp_Vec(along).Crossed(gp_Vec(into)));
                // Щель: в плоскости (ребро, биссектриса), ширина ripGap, вглубь на длину габарита.
                const double ext = 1e-3 * std::max(1.0, D);
                auto at = [&](const gp_Pnt& o, double s, double w) { return o.Translated(gp_Vec(side) * s + gp_Vec(into) * w); };
                const gp_Pnt a0 = a.Translated(gp_Vec(along) * -ext), b0 = b.Translated(gp_Vec(along) * ext);
                BRepBuilderAPI_MakePolygon poly(at(a0, -ripGap / 2, -ext), at(a0, ripGap / 2, -ext), at(a0, ripGap / 2, D),
                                                at(a0, -ripGap / 2, D), Standard_True);
                TopoDS_Face f = BRepBuilderAPI_MakeFace(poly.Wire(), Standard_True).Face();
                tools.push_back(BRepPrimAPI_MakePrism(f, gp_Vec(a0, b0)).Shape());
            }
            auto cut = detail::booleanWithHistory(kernel::BooleanType::Cut, {body}, tools, true, false);
            if (!cut) return RC::failure(cut.error().code, "rip: " + cut.error().message);
            out.result.shape = cut.value().shape;
            out.result.history = cut.value().history;
            const auto& mods = cut.value().history->Modified(fixedFace);
            if (!mods.IsEmpty()) fixed = TopoDS::Face(mods.First());
            out.result.tool = makeCompound(tools);
        }
        auto an = analyzeSheet(out.result.shape, fixed);
        if (!an) return an.error();
        const SheetAnalysis& A = an.value();
        out.thickness = A.thickness;
        // Объём листа по зонам: стенки — площадь стороны A × s, гибы — с поправкой на радиус.
        double expected = 0.0;
        for (const SheetRegion& r : A.regions) {
            for (const auto& f : r.sideA) {
                const double a = areaOf(f);
                if (r.kind == SheetRegionKind::Wall) expected += a * A.thickness;
                else expected += a * A.thickness * (0.5 * (r.radiusA + r.radiusB)) / r.radiusA;
            }
            if (r.kind == SheetRegionKind::Bend) out.radii.push_back(r.innerRadius);
        }
        const double actual = volumeOf(A.body);
        if (std::abs(expected - actual) > 1e-4 * std::max(1.0, actual))
            return RC::failure(ErrorCode::InvalidInput,
                               "the body is not a sheet of constant thickness " + num(A.thickness) + " (" + num(actual - expected) +
                                   " mm3 outside the walls and bends found from the fixed face): sharp edges between walls must "
                                   "be bends (inner radius R and outer R + s) or ripped");
        return out;
    } catch (const Standard_Failure& e) {
        return RC::failure(ErrorCode::OperationFailed, detail::occtMessage("convert to sheet metal", e.GetMessageString()));
    }
}

}  // namespace bendcore::modeling
