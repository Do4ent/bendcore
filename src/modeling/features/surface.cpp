// Surface modelling, the profile based operations and the planar surface, fill and offset
// (docs/modeling/SURFACES.md). The extension, knit and thicken are in surface_edit.cpp.

#include "surface_common.hpp"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepTools.hxx>
#include <BRepClass3d.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <cmath>

namespace bendcore::modeling {

using namespace detail;

namespace {

TopoDS_Shape outerShellOf(const TopoDS_Shape& solid) {
    for (TopExp_Explorer ex(solid, TopAbs_SOLID); ex.More(); ex.Next()) return BRepClass3d::OuterShell(TopoDS::Solid(ex.Current()));
    return solid;
}

template <class Algo>
void addGenerations(History& h, Algo& algo, const std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>>& pairs,
                    const ShapeMap& resultMap) {
    for (const auto& [orig, cp] : pairs) {
        if (cp.ShapeType() != TopAbs_EDGE && cp.ShapeType() != TopAbs_VERTEX) continue;
        for (const TopoDS_Shape& g : algo.Generated(cp))
            if (!g.IsNull() && resultMap.Contains(g)) h->AddGenerated(orig, g);
    }
}

Error notFinite(const char* what) { return Error{ErrorCode::InvalidInput, std::string(what) + " must be a finite number"}; }

}  // namespace

// ---------------------------------------------------------------- common

PartBodies partBodiesOf(const TopoDS_Shape& shape) {
    PartBodies out;
    std::vector<TopoDS_Shape> stack;
    std::function<void(const TopoDS_Shape&)> walk = [&](const TopoDS_Shape& s) {
        switch (s.ShapeType()) {
            case TopAbs_COMPOUND:
            case TopAbs_COMPSOLID:
                for (TopoDS_Iterator it(s); it.More(); it.Next()) walk(it.Value());
                break;
            case TopAbs_SOLID: out.solids.push_back(s); break;
            case TopAbs_SHELL:
            case TopAbs_FACE: out.surfaces.push_back(s); break;
            default: break;
        }
    };
    if (!shape.IsNull()) walk(shape);
    return out;
}

TopoDS_Shape solidsOnlyShape(const TopoDS_Shape& target) {
    const PartBodies b = partBodiesOf(target);
    if (b.solids.empty()) return TopoDS_Shape();
    if (b.solids.size() == 1) return b.solids.front();
    return compoundOf(b.solids);
}

FeatureResult partResult(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& removed,
                         const std::vector<TopoDS_Shape>& added, History history) {
    const PartBodies b = partBodiesOf(target);
    std::vector<TopoDS_Shape> parts = b.solids;
    for (const auto& s : b.surfaces)
        if (!indexIn(removed, s)) parts.push_back(s);
    for (const auto& s : added) parts.push_back(s);
    FeatureResult out;
    out.shape = compoundOf(parts);
    out.tool = compoundOf(added);
    out.history = history;
    return out;
}

std::vector<TopoDS_Shape> newSurfaceBodies(const TopoDS_Shape& shape) {
    PartBodies b = partBodiesOf(shape);
    return b.surfaces;
}

Result<std::vector<TopoDS_Shape>> checkedBodies(const TopoDS_Shape& shape, const char* what) {
    using R = Result<std::vector<TopoDS_Shape>>;
    std::vector<TopoDS_Shape> bodies = newSurfaceBodies(shape);
    if (bodies.empty()) return R::failure(ErrorCode::OperationFailed, std::string(what) + " built no surface");
    for (const auto& b : bodies)
        if (!isValidShape(b)) return R::failure(ErrorCode::OperationFailed, std::string(what) + " built an invalid surface");
    return bodies;
}

SurfaceContour contourOfProfile(const Profile& profile) {
    SurfaceContour c;
    c.face = profile.face;
    c.placement = profile.placement;
    const TopoDS_Wire outer = BRepTools::OuterWire(profile.face);
    c.wires.push_back(outer);
    for (TopExp_Explorer ex(profile.face, TopAbs_WIRE); ex.More(); ex.Next())
        if (!ex.Current().IsSame(outer)) c.wires.push_back(TopoDS::Wire(ex.Current()));
    return c;
}

std::vector<TopoDS_Edge> freeEdgesOf(const TopoDS_Shape& shape) {
    ShapeMap edges;
    std::vector<int> uses;
    for (TopExp_Explorer fx(shape, TopAbs_FACE); fx.More(); fx.Next())
        for (TopExp_Explorer ex(fx.Current(), TopAbs_EDGE); ex.More(); ex.Next()) {
            int at = edges.FindIndex(ex.Current());
            if (at == 0) {
                at = edges.Add(ex.Current());
                uses.push_back(0);
            }
            ++uses[static_cast<std::size_t>(at - 1)];
        }
    std::vector<TopoDS_Edge> out;
    for (int i = 1; i <= edges.Extent(); ++i)
        if (uses[static_cast<std::size_t>(i - 1)] == 1 && !BRep_Tool::Degenerated(TopoDS::Edge(edges(i))))
            out.push_back(TopoDS::Edge(edges(i)));
    return out;
}

// ---------------------------------------------------------------- extrusion

Result<FeatureResult> extrudeSurface(const SurfaceContour& c, const TopoDS_Shape& target, const SurfaceExtrudeParams& p) {
    if (c.wires.empty()) return Error{ErrorCode::InvalidInput, "surface extrusion has no contour"};
    if (p.caps && !c.closed()) return Error{ErrorCode::InvalidInput, "the end caps need a closed contour"};
    switch (p.extent) {
        case ExtentType::Blind:
        case ExtentType::Symmetric:
            if (!(std::isfinite(p.distance) && p.distance > 0.0)) return Error{ErrorCode::InvalidInput, "extrude distance must be > 0"};
            break;
        case ExtentType::TwoSided:
            if (!(std::isfinite(p.distance) && std::isfinite(p.distance2) && p.distance >= 0.0 && p.distance2 >= 0.0 &&
                  p.distance + p.distance2 > 0.0))
                return Error{ErrorCode::InvalidInput, "two-sided distances must be >= 0 and not both zero"};
            break;
        default:
            return Error{ErrorCode::Unsupported,
                         "a surface extrusion supports the extents blind, symmetric and two-sided (up-to and through-all extents build solids)"};
    }
    if (!std::isfinite(p.startOffset)) return notFinite("start offset");
    try {
        const gp_Dir dir = p.reversed ? c.placement.Direction().Reversed() : c.placement.Direction();
        double lo = 0.0, hi = p.distance;
        if (p.extent == ExtentType::Symmetric) lo = -p.distance / 2, hi = p.distance / 2;
        if (p.extent == ExtentType::TwoSided) lo = -p.distance2, hi = p.distance;
        lo += p.startOffset;
        hi += p.startOffset;
        gp_Trsf shift;
        shift.SetTranslation(gp_Vec(dir) * lo);
        const gp_Vec vec = gp_Vec(dir) * (hi - lo);
        History history = newHistory();
        std::vector<TopoDS_Shape> added;
        if (p.caps) {
            auto base = transformCopy(c.face, shift);
            if (!base) return base.error();
            BRepPrimAPI_MakePrism prism(base.value().shape, vec, false, true);
            if (!prism.IsDone()) return Error{ErrorCode::OperationFailed, "BRepPrimAPI_MakePrism failed"};
            const TopoDS_Shape solid = prism.Shape();
            history = sweepHistory(prism, solid, base.value());
            added.push_back(outerShellOf(solid));
        } else {
            for (const auto& w : c.wires) {
                auto base = transformCopy(w, shift);
                if (!base) return base.error();
                BRepPrimAPI_MakePrism prism(base.value().shape, vec, false, true);
                if (!prism.IsDone()) return Error{ErrorCode::OperationFailed, "BRepPrimAPI_MakePrism failed"};
                const TopoDS_Shape tool = prism.Shape();
                mergeInto(history, sweepHistory(prism, tool, base.value()));
                for (const auto& b : newSurfaceBodies(tool)) added.push_back(b);
            }
        }
        auto bodies = checkedBodies(compoundOf(added), "surface extrusion");
        if (!bodies) return bodies.error();
        return partResult(target, {}, bodies.value(), history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("surface extrusion", e.what())};
    }
}

// ---------------------------------------------------------------- revolution

Result<FeatureResult> revolveSurface(const SurfaceContour& c, const TopoDS_Shape& target, const SurfaceRevolveParams& p) {
    if (c.wires.empty()) return Error{ErrorCode::InvalidInput, "surface revolution has no contour"};
    if (p.caps && !c.closed()) return Error{ErrorCode::InvalidInput, "the end caps need a closed contour"};
    const double twoPi = 2.0 * M_PI;
    double lo = 0.0, sweep = 0.0;
    switch (p.extent) {
        case RevolveExtent::Full: sweep = twoPi; break;
        case RevolveExtent::Angle:
        case RevolveExtent::Symmetric:
            if (!(std::isfinite(p.angle) && p.angle > 0.0 && p.angle <= twoPi + 1e-12))
                return Error{ErrorCode::InvalidInput, "revolve angle must be in (0, 2*pi]"};
            sweep = std::min(p.angle, twoPi);
            lo = p.extent == RevolveExtent::Symmetric ? -sweep / 2 : 0.0;
            break;
        case RevolveExtent::TwoSided:
            if (!(std::isfinite(p.angle) && std::isfinite(p.angle2) && p.angle >= 0.0 && p.angle2 >= 0.0 &&
                  p.angle + p.angle2 > 0.0 && p.angle + p.angle2 <= twoPi + 1e-12))
                return Error{ErrorCode::InvalidInput, "two-sided revolve angles must be >= 0 with the sum in (0, 2*pi]"};
            sweep = std::min(p.angle + p.angle2, twoPi);
            lo = -p.angle2;
            break;
    }
    try {
        const gp_Ax1 axis(p.axis.Location(), p.reversed ? p.axis.Direction().Reversed() : p.axis.Direction());
        if (std::abs(axis.Direction().Dot(c.placement.Direction())) > 1e-7)
            return Error{ErrorCode::InvalidInput, "revolve axis must lie in the sketch plane"};
        const bool full = sweep >= twoPi - 1e-12;
        gp_Trsf rot;
        rot.SetRotation(axis, lo);
        History history = newHistory();
        std::vector<TopoDS_Shape> added;
        auto one = [&](const TopoDS_Shape& source, bool solid) -> Result<std::monostate> {
            auto base = transformCopy(source, rot);
            if (!base) return base.error();
            std::optional<BRepPrimAPI_MakeRevol> made;
            if (full) made.emplace(base.value().shape, axis, false);
            else made.emplace(base.value().shape, axis, sweep, false);
            if (!made->IsDone()) return Error{ErrorCode::OperationFailed, "BRepPrimAPI_MakeRevol failed (the contour crosses the axis?)"};
            const TopoDS_Shape tool = made->Shape();
            mergeInto(history, sweepHistory(*made, tool, base.value()));
            if (solid) added.push_back(outerShellOf(tool));
            else for (const auto& b : newSurfaceBodies(tool)) added.push_back(b);
            return std::monostate{};
        };
        if (p.caps) {
            if (auto r = one(c.face, true); !r) return r.error();
        } else {
            for (const auto& w : c.wires)
                if (auto r = one(w, false); !r) return r.error();
        }
        auto bodies = checkedBodies(compoundOf(added), "surface revolution");
        if (!bodies) return bodies.error();
        return partResult(target, {}, bodies.value(), history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("surface revolution", e.what())};
    }
}

// ---------------------------------------------------------------- sweep

Result<FeatureResult> sweepSurface(const SurfaceContour& c, const TopoDS_Wire& pathIn, const TopoDS_Shape& target,
                                   const SweepParams& p, bool caps) {
    if (c.wires.empty()) return Error{ErrorCode::InvalidInput, "surface sweep has no contour"};
    if (caps && !c.closed()) return Error{ErrorCode::InvalidInput, "the end caps need a closed contour"};
    if (caps && c.wires.size() > 1) return Error{ErrorCode::Unsupported, "the end caps of a contour with holes are not supported: use the surface without caps"};
    if (pathIn.IsNull() || !TopExp_Explorer(pathIn, TopAbs_EDGE).More()) return Error{ErrorCode::InvalidInput, "sweep path is empty"};
    if (p.twist) return Error{ErrorCode::Unsupported, "a surface sweep does not support the twist"};
    if (p.thin) return Error{ErrorCode::Unsupported, "a surface sweep does not support a thin wall"};
    if (p.orientation == SweepOrientation::Guide && p.guide.IsNull()) return Error{ErrorCode::InvalidInput, "guide orientation needs a guide curve"};
    if (p.orientation == SweepOrientation::Support && p.support.IsNull()) return Error{ErrorCode::InvalidInput, "support orientation needs a support face"};
    try {
        const gp_Pln plane(c.placement.Location(), c.placement.Direction());
        TopoDS_Wire path = pathIn;
        {
            BRepTools_WireExplorer first(pathIn);
            if (!first.More()) return Error{ErrorCode::InvalidInput, "sweep path is not a connected wire"};
            const gp_Pnt s0 = BRep_Tool::Pnt(first.CurrentVertex());
            gp_Pnt s1 = s0;
            for (; first.More(); first.Next()) {
                TopoDS_Vertex a, b;
                TopExp::Vertices(first.Current(), a, b, true);
                s1 = BRep_Tool::Pnt(b);
            }
            const double tolPlane = 1e-6 * std::max(1.0, boundingDiagonal({c.wires.front(), pathIn}));
            if (plane.Distance(s0) > tolPlane && plane.Distance(s1) <= tolPlane) path = TopoDS::Wire(pathIn.Reversed());
        }
        BRepTools_WireExplorer wex(path);
        const gp_Pnt start = BRep_Tool::Pnt(wex.CurrentVertex());
        if (plane.Distance(start) > 1e-6 * std::max(1.0, boundingDiagonal({c.wires.front(), path})))
            return Error{ErrorCode::InvalidInput, "sweep path does not start in the profile plane"};
        History history = newHistory();
        std::vector<TopoDS_Shape> added;
        for (std::size_t w = 0; w < c.wires.size(); ++w) {
            auto base = transformCopy(c.wires[w], gp_Trsf());
            if (!base) return base.error();
            TopoDS_Shape tool;
            std::optional<BRepOffsetAPI_MakePipeShell> ps;
            for (BRepBuilderAPI_TransitionMode transition : {BRepBuilderAPI_RightCorner, BRepBuilderAPI_Transformed}) {
                ps.emplace(path);
                switch (p.orientation) {
                    case SweepOrientation::CorrectedFrenet: ps->SetMode(false); break;
                    case SweepOrientation::Frenet: ps->SetMode(true); break;
                    case SweepOrientation::Fixed: ps->SetMode(gp_Ax2(start, c.placement.Direction(), c.placement.XDirection())); break;
                    case SweepOrientation::Binormal: ps->SetMode(p.binormal); break;
                    case SweepOrientation::Guide: ps->SetMode(p.guide, true, BRepFill_NoContact); break;
                    case SweepOrientation::Support:
                        if (!ps->SetMode(p.support))
                            return Error{ErrorCode::OperationFailed, "the support face is not accepted by BRepOffsetAPI_MakePipeShell"};
                        break;
                }
                ps->SetTransitionMode(transition);
                ps->Add(TopoDS::Wire(base.value().shape), false, false);
                ps->Build();
                if (ps->IsDone() && (!caps || ps->MakeSolid())) {
                    tool = ps->Shape();
                    break;
                }
                ps.reset();
            }
            if (!ps) return Error{ErrorCode::OperationFailed, "BRepOffsetAPI_MakePipeShell failed for the contour #" + std::to_string(w + 1)};
            ShapeMap resMap;
            TopExp::MapShapes(tool, resMap);
            addGenerations(history, *ps, base.value().pairs, resMap);
            if (caps) added.push_back(outerShellOf(tool));
            else for (const auto& b : newSurfaceBodies(tool)) added.push_back(b);
        }
        auto bodies = checkedBodies(compoundOf(added), "surface sweep");
        if (!bodies) return bodies.error();
        return partResult(target, {}, bodies.value(), history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("surface sweep", e.what())};
    }
}

// ---------------------------------------------------------------- loft

Result<FeatureResult> loftSurface(const std::vector<SurfaceContour>& sections, const TopoDS_Shape& target, const LoftParams& p,
                                  bool caps) {
    if (loftUsesLevel2(p))
        return Error{ErrorCode::Unsupported, "a surface loft supports the sections only (smooth, ruled or closed): guides, centre line, end conditions and synchronisation build solids; use the boundary operation"};
    if (sections.size() < 2) return Error{ErrorCode::InvalidInput, "loft needs at least two sections"};
    if (p.closed && sections.size() < 3) return Error{ErrorCode::InvalidInput, "closed loft needs at least three sections"};
    const std::size_t contours = sections.front().wires.size();
    for (std::size_t i = 0; i < sections.size(); ++i) {
        if (sections[i].wires.size() != contours)
            return Error{ErrorCode::InvalidInput, "section #" + std::to_string(i + 1) + " has " + std::to_string(sections[i].wires.size()) +
                                                     " contours, section #1 has " + std::to_string(contours)};
        if (caps && !sections[i].closed()) return Error{ErrorCode::InvalidInput, "the end caps need closed sections"};
    }
    if (caps && (contours > 1 || p.closed)) return Error{ErrorCode::Unsupported, "caps are available for sections with one contour and a loft that is not closed"};
    try {
        std::vector<std::vector<TopoDS_Wire>> wires(sections.size());
        std::vector<std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>>> pairs(sections.size());
        for (std::size_t i = 0; i < sections.size(); ++i)
            for (const auto& w : sections[i].wires) {
                auto cp = transformCopy(w, gp_Trsf());
                if (!cp) return cp.error();
                wires[i].push_back(TopoDS::Wire(cp.value().shape));
                pairs[i].insert(pairs[i].end(), cp.value().pairs.begin(), cp.value().pairs.end());
            }
        History history = newHistory();
        std::vector<TopoDS_Shape> added;
        for (std::size_t w = 0; w < contours; ++w) {
            BRepOffsetAPI_ThruSections ts(caps, p.ruled, 1e-6);
            ts.CheckCompatibility(true);
            for (std::size_t i = 0; i < wires.size(); ++i) ts.AddWire(wires[i][w]);
            if (p.closed) ts.AddWire(wires.front()[w]);
            ts.Build();
            if (!ts.IsDone()) return Error{ErrorCode::OperationFailed, "BRepOffsetAPI_ThruSections failed for the contour #" + std::to_string(w + 1)};
            const TopoDS_Shape tool = ts.Shape();
            ShapeMap resMap;
            TopExp::MapShapes(tool, resMap);
            for (const auto& pr : pairs) addGenerations(history, ts, pr, resMap);
            if (caps) added.push_back(outerShellOf(tool));
            else for (const auto& b : newSurfaceBodies(tool)) added.push_back(b);
        }
        auto bodies = checkedBodies(compoundOf(added), "surface loft");
        if (!bodies) return bodies.error();
        return partResult(target, {}, bodies.value(), history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("surface loft", e.what())};
    }
}

// ---------------------------------------------------------------- planar surface

Result<FeatureResult> planarSurface(const TopoDS_Shape& target, const std::vector<std::vector<TopoDS_Wire>>& contours,
                                    const std::optional<gp_Pln>& plane) {
    if (contours.empty()) return Error{ErrorCode::InvalidInput, "planar surface has no contour"};
    try {
        History history = newHistory();
        std::vector<TopoDS_Shape> faces;
        std::vector<std::pair<TopoDS_Shape, std::string>> roles;
        for (std::size_t k = 0; k < contours.size(); ++k) {
            const std::string where = contours.size() > 1 ? " (contour " + std::to_string(k + 1) + ")" : "";
            if (contours[k].empty()) return Error{ErrorCode::InvalidInput, "planar surface: empty contour" + where};
            std::vector<TopoDS_Wire> wires;
            for (const auto& w : contours[k]) {
                if (!BRep_Tool::IsClosed(w)) return Error{ErrorCode::InvalidInput, "planar surface: the contour is not closed" + where};
                auto cp = transformCopy(w, gp_Trsf());
                if (!cp) return cp.error();
                for (const auto& [o, c] : cp.value().pairs) history->AddModified(o, c);
                wires.push_back(TopoDS::Wire(cp.value().shape));
            }
            gp_Pln pln;
            if (plane) {
                pln = *plane;
            } else {
                BRepBuilderAPI_MakeFace probe(wires.front(), true);
                if (!probe.IsDone()) return Error{ErrorCode::InvalidInput, "planar surface: the contour is not planar" + where};
                BRep_Tool::Surface(probe.Face());
                pln = BRepAdaptor_Surface(probe.Face()).Plane();
            }
            BRepBuilderAPI_MakeFace mf(pln, wires.front(), true);
            if (!mf.IsDone()) return Error{ErrorCode::InvalidInput, "planar surface: the contour does not lie in the plane" + where};
            // The holes are added against the outer contour; their given orientation does not matter.
            for (std::size_t i = 1; i < wires.size(); ++i) {
                const TopoDS_Wire hole = TopoDS::Wire(wires[i]);
                BRepBuilderAPI_MakeFace probe(pln, wires.front(), true);
                probe.Add(hole);
                mf.Add(isValidShape(probe.Face()) ? hole : TopoDS::Wire(hole.Reversed()));
            }
            TopoDS_Face face = mf.Face();
            if (!isValidShape(face)) return Error{ErrorCode::InvalidInput, "planar surface: the contours do not bound a valid face (a hole outside the outer contour or crossing it)" + where};
            faces.push_back(face);
            roles.emplace_back(face, "Face" + std::to_string(k + 1));
        }
        FeatureResult out = partResult(target, {}, faces, history);
        out.roles = roles;
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("planar surface", e.what())};
    }
}

// ---------------------------------------------------------------- fill

Result<FeatureResult> fillSurface(const TopoDS_Shape& target, const std::vector<FillEdge>& edges, const std::vector<TopoDS_Shape>& constraints) {
    if (edges.size() < 3 && !(edges.size() >= 1 && std::any_of(edges.begin(), edges.end(), [](const FillEdge& e) { return e.edge.ShapeType() == TopAbs_WIRE; })))
        return Error{ErrorCode::InvalidInput, "fill needs a closed chain of at least three edges (or one closed wire)"};
    BoundaryParams bp;
    bp.layout = BoundaryLayout::Loop;
    bp.result = BoundaryResult::Surface;
    for (const auto& e : edges) {
        BoundaryCurve c;
        c.curve = e.edge;
        c.continuity = e.continuity;
        c.support = e.support;
        bp.dir1.push_back(std::move(c));
    }
    for (const auto& k : constraints) {
        BoundaryCurve c;
        c.curve = k;
        bp.dir2.push_back(std::move(c));
    }
    auto res = boundary(TopoDS_Shape(), bp);
    if (!res) return res.error();
    auto bodies = checkedBodies(res.value().shape, "fill");
    if (!bodies) return bodies.error();
    FeatureResult out = partResult(target, {}, bodies.value(), res.value().history);
    out.roles = res.value().roles;
    out.warnings = res.value().warnings;
    return out;
}

// ---------------------------------------------------------------- offset

Result<FeatureResult> offsetSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double distance) {
    if (faces.empty()) return Error{ErrorCode::InvalidInput, "offset surface needs at least one face"};
    if (!(std::isfinite(distance) && std::abs(distance) > 1e-9)) return Error{ErrorCode::InvalidInput, "offset distance must be a non-zero finite number"};
    try {
        TopoDS_Shape source;
        History history = newHistory();
        BRepBuilderAPI_Sewing sew(1e-6 * std::max(1.0, boundingDiagonal(std::vector<TopoDS_Shape>(faces.begin(), faces.end()))));
        const bool sewn = faces.size() > 1;
        if (!sewn) {
            source = faces.front();
        } else {
            for (const auto& f : faces) sew.Add(f);
            sew.Perform();
            source = sew.SewedShape();
        }
        BRepOffsetAPI_MakeOffsetShape mk;
        mk.PerformByJoin(source, distance, 1e-6 * std::max(1.0, boundingDiagonal({source})), BRepOffset_Skin, false, false, GeomAbs_Arc);
        if (!mk.IsDone()) return Error{ErrorCode::OperationFailed, "BRepOffsetAPI_MakeOffsetShape failed (the offset is larger than the radius of curvature, or the surface is not offsettable)"};
        const TopoDS_Shape result = mk.Shape();
        ShapeMap resMap;
        TopExp::MapShapes(result, resMap);
        for (const auto& f : faces) {
            TopoDS_Shape img = f;
            if (sewn && sew.IsModified(f)) img = sew.Modified(f);
            for (const TopoDS_Shape* list : {&img}) {
                for (const TopoDS_Shape& m : mk.Modified(*list))
                    if (resMap.Contains(m)) history->AddGenerated(f, m);
                for (const TopoDS_Shape& g : mk.Generated(*list))
                    if (resMap.Contains(g) && g.ShapeType() == TopAbs_FACE) history->AddGenerated(f, g);
            }
        }
        auto bodies = checkedBodies(result, "offset surface");
        if (!bodies) return bodies.error();
        return partResult(target, {}, bodies.value(), history);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("offset surface", e.what())};
    }
}

}  // namespace bendcore::modeling
