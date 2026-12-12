// Граничная операция (B3; docs/modeling/LOFT_BOUNDARY.md): поверхность или тело по сети кривых в
// двух направлениях (Кунс-поверхности GeomFill_ConstrainedFilling на ячейках сети, касание к
// смежной грани по GeomFill_BoundWithSurf) либо по замкнутому контуру из N кривых
// (BRepOffsetAPI_MakeFilling с условиями G0/G1/G2).

#include <bendcore/modeling/boundary.hpp>

#include "feature_common.hpp"
#include "loft_network.hpp"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakeFilling.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_Shape.hxx>
#include <GeomProjLib.hxx>
#include <Geom2d_Curve.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>

namespace bendcore::modeling {

using namespace detail;

namespace {

Error err(ErrorCode code, std::string text) { return Error{code, std::move(text)}; }

constexpr double kTolAngle = 1e-3;  // рад, угловой допуск заполнения
// BRepOffsetAPI_MakeFilling передаёт порядок как целое значение GeomAbs_Shape и принимает -1..2:
// условие кривизны (G2) в нём задаётся значением GeomAbs_C1 (=2), а GeomAbs_G2 (=3) отвергается.
constexpr GeomAbs_Shape kCurvatureOrder = GeomAbs_C1;

struct Piece {
    Handle(Geom_BSplineCurve) curve;
    BoundaryContinuity continuity = BoundaryContinuity::G0;
    TopoDS_Face support;
};

double diagonalOf(const std::vector<Handle(Geom_BSplineCurve)>& curves) {
    double lo[3] = {1e300, 1e300, 1e300}, hi[3] = {-1e300, -1e300, -1e300};
    for (const auto& c : curves)
        for (int i = 1; i <= c->NbPoles(); ++i) {
            const gp_Pnt p = c->Pole(i);
            const double xyz[3] = {p.X(), p.Y(), p.Z()};
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], xyz[k]);
                hi[k] = std::max(hi[k], xyz[k]);
            }
        }
    return std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) + (hi[2] - lo[2]) * (hi[2] - lo[2]));
}

std::string ord(std::size_t i) { return std::to_string(i + 1); }

// ---------------------------------------------------------------- контур из N кривых

// Замкнутая цепочка: кривые упорядочиваются по соединению (при необходимости разворачиваются).
Result<std::vector<std::size_t>> chainOrder(std::vector<Piece>& loop, double touch) {
    using R = Result<std::vector<std::size_t>>;
    const std::size_t n = loop.size();
    std::vector<std::size_t> order = {0};
    std::vector<bool> used(n, false);
    used[0] = true;
    gp_Pnt tail = loop[0].curve->EndPoint();
    for (std::size_t step = 1; step < n; ++step) {
        double best = 1e300;
        std::size_t pick = n;
        bool flip = false;
        for (std::size_t k = 0; k < n; ++k) {
            if (used[k]) continue;
            const double ds = loop[k].curve->StartPoint().Distance(tail), de = loop[k].curve->EndPoint().Distance(tail);
            if (ds < best) { best = ds; pick = k; flip = false; }
            if (de < best) { best = de; pick = k; flip = true; }
        }
        if (pick == n || best > touch)
            return R::failure(ErrorCode::InvalidInput, "the boundary curves do not form a closed loop: curve after #" + ord(order.back()) +
                                                           " is missing (gap " + std::to_string(best) + ")");
        if (flip) loop[pick].curve->Reverse();
        used[pick] = true;
        order.push_back(pick);
        tail = loop[pick].curve->EndPoint();
    }
    if (tail.Distance(loop[order.front()].curve->StartPoint()) > touch)
        return R::failure(ErrorCode::InvalidInput, "the boundary curves do not form a closed loop (gap " +
                                                       std::to_string(tail.Distance(loop[order.front()].curve->StartPoint())) + ")");
    return order;
}

// Ребро на кривой между заданными вершинами; для касательной грани — с p-кривой на ней.
Result<TopoDS_Edge> edgeOn(const Piece& piece, const TopoDS_Vertex& v0, const TopoDS_Vertex& v1, double tol) {
    using R = Result<TopoDS_Edge>;
    BRepBuilderAPI_MakeEdge me(piece.curve, v0, v1, piece.curve->FirstParameter(), piece.curve->LastParameter());
    if (!me.IsDone()) return R::failure(ErrorCode::OperationFailed, "cannot make an edge on a boundary curve");
    TopoDS_Edge e = me.Edge();
    if (piece.continuity != BoundaryContinuity::G0) {
        Handle(Geom_Surface) surf = BRep_Tool::Surface(piece.support);
        if (surf.IsNull()) return R::failure(ErrorCode::InvalidInput, "the support face has no surface");
        Handle(Geom2d_Curve) pc = GeomProjLib::Curve2d(piece.curve, piece.curve->FirstParameter(), piece.curve->LastParameter(), surf);
        if (pc.IsNull()) return R::failure(ErrorCode::InvalidInput, "the boundary curve does not lie on its support face");
        BRep_Builder().UpdateEdge(e, pc, piece.support, tol);
    }
    return e;
}

Result<TopoDS_Shape> fillLoop(std::vector<Piece> loop, const std::vector<Handle(Geom_BSplineCurve)>& inner, double diag) {
    using R = Result<TopoDS_Shape>;
    const double touch = 1e-5 * std::max(1.0, diag);
    auto order = chainOrder(loop, touch);
    if (!order) return order.error();
    const std::size_t n = loop.size();
    std::vector<TopoDS_Vertex> vs(n);
    BRep_Builder bb;
    for (std::size_t k = 0; k < n; ++k) {
        const Piece& p = loop[order.value()[k]];
        vs[k] = BRepBuilderAPI_MakeVertex(p.curve->StartPoint());
        bb.UpdateVertex(vs[k], 2.0 * touch);
    }
    BRepOffsetAPI_MakeFilling fill(3, 15, 3, false, 1e-5, std::max(1e-5, 1e-6 * diag), kTolAngle, 0.01 / std::max(diag, 1e-9), 8, 9);
    for (std::size_t k = 0; k < n; ++k) {
        const Piece& p = loop[order.value()[k]];
        auto e = edgeOn(p, vs[k], vs[(k + 1) % n], touch);
        if (!e) return e.error();
        if (p.continuity == BoundaryContinuity::G0)
            fill.Add(e.value(), GeomAbs_C0, true);
        else
            fill.Add(e.value(), p.support, p.continuity == BoundaryContinuity::G1 ? GeomAbs_G1 : kCurvatureOrder, true);
    }
    for (const auto& c : inner) {
        BRepBuilderAPI_MakeEdge me(c);
        if (!me.IsDone()) return R::failure(ErrorCode::OperationFailed, "cannot make an edge on an inner constraint curve");
        fill.Add(me.Edge(), GeomAbs_C0, false);
    }
    fill.Build();
    if (!fill.IsDone()) return R::failure(ErrorCode::OperationFailed, "BRepOffsetAPI_MakeFilling could not fill the loop");
    const TopoDS_Shape face = fill.Shape();
    if (face.IsNull()) return R::failure(ErrorCode::OperationFailed, "BRepOffsetAPI_MakeFilling returned no face");
    return face;
}

// ---------------------------------------------------------------- тело из поверхностей

// Грани → оболочка; свободные плоские замкнутые контуры закрываются плоскими гранями. Иначе ошибка.
Result<TopoDS_Shape> closeFaces(const std::vector<TopoDS_Face>& faces, double tol, BRepBuilderAPI_Sewing& sew, std::unique_ptr<BRepBuilderAPI_Sewing>& second) {
    using R = Result<TopoDS_Shape>;
    for (const auto& f : faces) sew.Add(f);
    sew.Perform();
    TopoDS_Shape sewn = sew.SewedShape();
    std::vector<TopoDS_Face> caps;
    if (sew.NbFreeEdges() > 0) {
        ShapeAnalysis_FreeBounds fb(sewn, tol, false, false);
        if (!fb.GetOpenWires().IsNull() && fb.GetOpenWires().NbChildren() > 0)
            return R::failure(ErrorCode::Unsupported, "boundary solid: the surface is not closed (" + std::to_string(sew.NbFreeEdges()) +
                                                          " free edges, the free boundary is not a closed loop)");
        for (TopExp_Explorer ex(fb.GetClosedWires(), TopAbs_WIRE); ex.More(); ex.Next()) {
            BRepBuilderAPI_MakeFace mf(TopoDS::Wire(ex.Current()), true);
            if (!mf.IsDone())
                return R::failure(ErrorCode::Unsupported, "boundary solid: the surface is not closed (" + std::to_string(sew.NbFreeEdges()) +
                                                              " free edges, the free boundary is not planar and cannot be capped)");
            caps.push_back(mf.Face());
        }
        second = std::make_unique<BRepBuilderAPI_Sewing>(tol);
        BRepBuilderAPI_Sewing& again = *second;
        for (TopExp_Explorer ex(sewn, TopAbs_FACE); ex.More(); ex.Next()) again.Add(ex.Current());
        for (const auto& c : caps) again.Add(c);
        again.Perform();
        if (again.NbFreeEdges() > 0)
            return R::failure(ErrorCode::Unsupported,
                              "boundary solid: the surface is not closed (" + std::to_string(again.NbFreeEdges()) + " free edges after capping)");
        sewn = again.SewedShape();
    }
    TopoDS_Shell shell;
    for (TopExp_Explorer ex(sewn, TopAbs_SHELL); ex.More(); ex.Next()) {
        if (!shell.IsNull()) return R::failure(ErrorCode::OperationFailed, "boundary solid: the surfaces form several shells");
        shell = TopoDS::Shell(ex.Current());
    }
    if (shell.IsNull()) return R::failure(ErrorCode::OperationFailed, "boundary solid: sewing gave no shell");
    BRepBuilderAPI_MakeSolid ms(shell);
    if (!ms.IsDone()) return R::failure(ErrorCode::OperationFailed, "boundary solid: cannot make a solid from the shell");
    TopoDS_Solid solid = ms.Solid();
    GProp_GProps props;
    BRepGProp::VolumeProperties(solid, props);
    if (props.Mass() < 0.0) solid.Reverse();
    return TopoDS_Shape(solid);
}

TopoDS_Shape sewnShell(const std::vector<TopoDS_Face>& faces, double tol, BRepBuilderAPI_Sewing& sew) {
    (void)tol;
    for (const auto& f : faces) sew.Add(f);
    sew.Perform();
    return sew.SewedShape();
}

// ---------------------------------------------------------------- сеть

struct Cell {
    TopoDS_Face face;
    std::string role;
};

Result<std::vector<Cell>> networkCells(const std::vector<Piece>& C, const std::vector<Piece>& D, double diag) {
    using R = Result<std::vector<Cell>>;
    const double tol = 1e-6 * std::max(1.0, diag), touch = 1e-5 * std::max(1.0, diag);
    const std::size_t a = C.size(), b = D.size();
    bool tube = true;
    for (const auto& c : C) tube = tube && c.curve->StartPoint().Distance(c.curve->EndPoint()) <= touch;
    std::vector<std::vector<CurveHit>> hit(a, std::vector<CurveHit>(b));  // hit[i][j]: C_i с D_j
    for (std::size_t i = 0; i < a; ++i)
        for (std::size_t j = 0; j < b; ++j) {
            auto h = closestPoints(C[i].curve, D[j].curve);
            if (!h) return R::failure(ErrorCode::OperationFailed, "cannot intersect curve #" + ord(i) + " of direction 1 with curve #" + ord(j) + " of direction 2");
            if (h->distance > touch)
                return R::failure(ErrorCode::InvalidInput, "curve #" + ord(j) + " of direction 2 does not meet curve #" + ord(i) +
                                                               " of direction 1 (distance " + std::to_string(h->distance) + ")");
            hit[i][j] = *h;
            if (tube) {
                const double range = C[i].curve->LastParameter() - C[i].curve->FirstParameter();
                if (hit[i][j].u1 > C[i].curve->LastParameter() - 1e-9 * range) hit[i][j].u1 = C[i].curve->FirstParameter();
            }
        }
    // Порядок кривых направления 2 вдоль кривой направления 1.
    std::vector<std::size_t> ord2(b);
    std::iota(ord2.begin(), ord2.end(), 0);
    if (tube) {
        auto sortedBy = [&](std::size_t i) {
            std::vector<std::size_t> idx(b);
            std::iota(idx.begin(), idx.end(), 0);
            std::sort(idx.begin(), idx.end(), [&](std::size_t p, std::size_t q) { return hit[i][p].u1 < hit[i][q].u1; });
            return idx;
        };
        ord2 = sortedBy(0);
        for (std::size_t i = 1; i < a; ++i) {
            const auto seq = sortedBy(i);
            const auto at = std::find(seq.begin(), seq.end(), ord2[0]) - seq.begin();
            for (std::size_t k = 0; k < b; ++k)
                if (seq[(static_cast<std::size_t>(at) + k) % b] != ord2[k])
                    return R::failure(ErrorCode::InvalidInput, "the curves of direction 2 cross or follow another order on curve #" + ord(i) + " of direction 1");
        }
    } else {
        for (std::size_t i = 0; i < a; ++i) {
            const double s = hit[i][1].u1 - hit[i][0].u1;
            for (std::size_t j = 0; j + 1 < b; ++j) {
                const double d = hit[i][j + 1].u1 - hit[i][j].u1;
                if (!(std::abs(d) > 1e-12) || (d > 0) != (s > 0))
                    return R::failure(ErrorCode::InvalidInput, "the curves of direction 2 do not cross curve #" + ord(i) + " of direction 1 in their order");
            }
        }
    }
    // Порядок кривых направления 1 вдоль каждой кривой направления 2.
    for (std::size_t j = 0; j < b; ++j) {
        const double s = hit[1][j].u2 - hit[0][j].u2;
        for (std::size_t i = 0; i + 1 < a; ++i) {
            const double d = hit[i + 1][j].u2 - hit[i][j].u2;
            if (!(std::abs(d) > 1e-12) || (d > 0) != (s > 0))
                return R::failure(ErrorCode::InvalidInput, "the curves of direction 1 do not cross curve #" + ord(j) + " of direction 2 in their order");
        }
    }
    auto arcD = [&](std::size_t j, std::size_t i) {
        const double u = hit[i][j].u2, v = hit[i + 1][j].u2;
        return trimmedCopy(D[j].curve, std::min(u, v), std::max(u, v));
    };
    std::vector<Cell> cells;
    const std::size_t cols = tube ? b : b - 1;
    for (std::size_t i = 0; i + 1 < a; ++i)
        for (std::size_t k = 0; k < cols; ++k) {
            const std::size_t j0 = ord2[k], j1 = ord2[(k + 1) % b];
            Handle(Geom_BSplineCurve) c0, c2;
            for (int pass = 0; pass < 2; ++pass) {
                const std::size_t ci = i + static_cast<std::size_t>(pass);
                Handle(Geom_BSplineCurve) arc;
                if (tube) {
                    arc = contourArc(C[ci].curve, hit[ci][j0].u1, hit[ci][j1].u1, tol);
                } else {
                    const double u = hit[ci][j0].u1, v = hit[ci][j1].u1;
                    arc = trimmedCopy(C[ci].curve, std::min(u, v), std::max(u, v));
                }
                if (arc.IsNull()) return R::failure(ErrorCode::OperationFailed, "cannot cut curve #" + ord(ci) + " of direction 1");
                (pass == 0 ? c0 : c2) = arc;
            }
            const std::vector<Handle(Geom_BSplineCurve)> sides = {c0, arcD(j1, i), c2, arcD(j0, i)};
            std::vector<CellSupport> sup;
            auto want = [&](const Piece& p, int side) {
                if (p.continuity == BoundaryContinuity::G1 && !p.support.IsNull()) sup.push_back({side, p.support});
            };
            if (i == 0) want(C[0], 0);
            if (i + 2 == a) want(C[a - 1], 2);
            if (!tube) {
                if (k == 0) want(D[0], 3);
                if (k + 2 == b) want(D[b - 1], 1);
            }
            auto s = fillCell(sides, sup, tol, 1e-4);
            if (!s) return R::failure(s.error().code, "network cell " + ord(i) + "/" + ord(k) + ": " + s.error().message);
            BRepBuilderAPI_MakeFace mf(s.value(), 1e-7);
            if (!mf.IsDone()) return R::failure(ErrorCode::OperationFailed, "cannot make a face of a network cell");
            cells.push_back({mf.Face(), "Cell" + ord(i) + "_" + ord(k)});
        }
    return cells;
}

}  // namespace

Result<FeatureResult> boundary(const TopoDS_Shape& target, const BoundaryParams& p) {
    using R = Result<FeatureResult>;
    try {
        const std::size_t a = p.dir1.size(), b = p.dir2.size();
        if (p.layout == BoundaryLayout::Network) {
            if (a < 2) return err(ErrorCode::InvalidInput, "a network needs at least two curves in direction 1");
            if (b == 1) return err(ErrorCode::InvalidInput, "direction 2 needs at least two curves (or none: the surface is lofted through direction 1)");
        } else if (a < 3) {
            return err(ErrorCode::InvalidInput, "a boundary loop needs at least three curves");
        }
        std::vector<Handle(Geom_BSplineCurve)> all;
        auto convert = [&](const std::vector<BoundaryCurve>& src, const char* dir, std::vector<Piece>& out) -> std::optional<Error> {
            for (std::size_t i = 0; i < src.size(); ++i) {
                if (src[i].curve.IsNull()) return err(ErrorCode::InvalidInput, std::string("curve #") + ord(i) + " of " + dir + " is empty");
                auto c = chainCurve(src[i].curve, 1e-6);
                if (!c) return err(c.error().code, std::string("curve #") + ord(i) + " of " + dir + ": " + c.error().message);
                if (src[i].continuity != BoundaryContinuity::G0 && src[i].support.IsNull())
                    return err(ErrorCode::InvalidInput, std::string("curve #") + ord(i) + " of " + dir + ": a tangency condition needs a support face");
                out.push_back({c.value(), src[i].continuity, src[i].support});
                all.push_back(c.value());
            }
            return std::nullopt;
        };
        std::vector<Piece> C, D;
        if (auto e = convert(p.dir1, "direction 1", C)) return *e;
        if (auto e = convert(p.dir2, "direction 2", D)) return *e;
        const double diag = std::max(1e-9, diagonalOf(all));
        const double tol = 1e-5 * std::max(1.0, diag);

        std::vector<TopoDS_Face> faces;
        std::vector<std::string> roles;
        TopoDS_Shape surface;
        bool anyG2 = false;
        for (const auto* v : {&C, &D})
            for (const auto& pc : *v) anyG2 = anyG2 || pc.continuity == BoundaryContinuity::G2;

        if (p.layout == BoundaryLayout::Loop) {
            std::vector<Handle(Geom_BSplineCurve)> inner;
            for (const auto& d : D) {
                if (d.continuity != BoundaryContinuity::G0) return err(ErrorCode::InvalidInput, "an inner constraint curve has no tangency condition");
                inner.push_back(d.curve);
            }
            auto f = fillLoop(C, inner, diag);
            if (!f) return f.error();
            surface = f.value();
            roles.push_back("Fill");
            for (TopExp_Explorer ex(surface, TopAbs_FACE); ex.More(); ex.Next()) faces.push_back(TopoDS::Face(ex.Current()));
        } else if (b == 0) {
            for (const auto& c : C)
                if (c.continuity != BoundaryContinuity::G0)
                    return err(ErrorCode::Unsupported, "tangency conditions need curves in both directions: add curves of direction 2");
            BRepOffsetAPI_ThruSections ts(false, false, 1e-6);
            ts.CheckCompatibility(false);
            for (const auto& c : C) {
                BRepBuilderAPI_MakeWire mw;
                mw.Add(BRepBuilderAPI_MakeEdge(c.curve).Edge());
                ts.AddWire(mw.Wire());
            }
            ts.Build();
            if (!ts.IsDone()) return err(ErrorCode::OperationFailed, "BRepOffsetAPI_ThruSections could not skin the curves");
            surface = ts.Shape();
            for (TopExp_Explorer ex(surface, TopAbs_FACE); ex.More(); ex.Next()) {
                faces.push_back(TopoDS::Face(ex.Current()));
                roles.push_back("Cell" + ord(faces.size() - 1) + "_1");
            }
        } else if (anyG2) {
            if (a != 2 || b != 2)
                return err(ErrorCode::Unsupported, "the G2 condition in a network is available for one cell (two curves in each direction); "
                                                   "use the loop layout for a larger network");
            const double ta = 1e-5 * std::max(1.0, diag);
            std::vector<CurveHit> h;
            std::vector<Piece> sides;
            std::vector<std::vector<CurveHit>> hit(2, std::vector<CurveHit>(2));
            for (std::size_t i = 0; i < 2; ++i)
                for (std::size_t j = 0; j < 2; ++j) {
                    auto x = closestPoints(C[i].curve, D[j].curve);
                    if (!x || x->distance > ta) return err(ErrorCode::InvalidInput, "the curves of the network do not meet");
                    hit[i][j] = *x;
                }
            auto trim = [&](const Piece& src, double u, double v) {
                Piece q = src;
                q.curve = trimmedCopy(src.curve, std::min(u, v), std::max(u, v));
                return q;
            };
            sides.push_back(trim(C[0], hit[0][0].u1, hit[0][1].u1));
            sides.push_back(trim(D[1], hit[0][1].u2, hit[1][1].u2));
            sides.push_back(trim(C[1], hit[1][1].u1, hit[1][0].u1));
            sides.push_back(trim(D[0], hit[1][0].u2, hit[0][0].u2));
            auto f = fillLoop(sides, {}, diag);
            if (!f) return f.error();
            surface = f.value();
            roles.push_back("Cell1_1");
            for (TopExp_Explorer ex(surface, TopAbs_FACE); ex.More(); ex.Next()) faces.push_back(TopoDS::Face(ex.Current()));
        } else {
            auto cells = networkCells(C, D, diag);
            if (!cells) return cells.error();
            for (auto& c : cells.value()) {
                faces.push_back(c.face);
                roles.push_back(c.role);
            }
        }
        if (faces.empty()) return err(ErrorCode::OperationFailed, "the boundary operation built no surface");
        for (const auto& f : faces)
            if (!isValidShape(f)) return err(ErrorCode::OperationFailed, "the boundary operation built an invalid surface");

        FeatureResult out;
        out.history = newHistory();
        if (p.result == BoundaryResult::Surface) {
            BRepBuilderAPI_Sewing sew(tol);
            TopoDS_Shape shell = faces.size() == 1 ? TopoDS_Shape(faces[0]) : sewnShell(faces, tol, sew);
            if (faces.size() > 1)
                for (std::size_t k = 0; k < faces.size(); ++k) {
                    const TopoDS_Shape img = sew.IsModified(faces[k]) ? sew.Modified(faces[k]) : TopoDS_Shape(faces[k]);
                    if (!img.IsNull()) out.roles.emplace_back(img, roles[std::min(k, roles.size() - 1)]);
                }
            else
                out.roles.emplace_back(faces[0], roles[0]);
            out.tool = shell;
            TopoDS_Compound comp;
            BRep_Builder bb;
            bb.MakeCompound(comp);
            if (!target.IsNull()) bb.Add(comp, target);
            bb.Add(comp, shell);
            out.shape = comp;
            return out;
        }
        BRepBuilderAPI_Sewing sew(tol);
        std::unique_ptr<BRepBuilderAPI_Sewing> second;
        auto solid = closeFaces(faces, tol, sew, second);
        if (!solid) return solid.error();
        if (!isValidShape(solid.value())) return err(ErrorCode::OperationFailed, "the boundary solid is invalid");
        if (!(volumeOf(solid.value()) > 0.0)) return err(ErrorCode::OperationFailed, "the boundary solid has no volume");
        ShapeMap solidMap;
        TopExp::MapShapes(solid.value(), solidMap);
        std::vector<std::pair<TopoDS_Shape, std::string>> named;
        for (std::size_t k = 0; k < faces.size(); ++k) {
            TopoDS_Shape img = sew.IsModified(faces[k]) ? sew.Modified(faces[k]) : TopoDS_Shape(faces[k]);
            if (second && !img.IsNull() && second->IsModified(img)) img = second->Modified(img);
            if (!img.IsNull() && solidMap.Contains(img)) named.emplace_back(img, roles[std::min(k, roles.size() - 1)]);
        }
        auto res = applyTool(p.mode, target, solid.value(), newHistory(), {});
        if (res)
            for (auto& r : named) res.value().roles.push_back(r);
        return res;
    } catch (const Standard_Failure& e) {
        return err(ErrorCode::OperationFailed, occtMessage("boundary", e.what()));
    }
}

}  // namespace bendcore::modeling
