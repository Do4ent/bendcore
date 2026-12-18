// Surface modelling, part 2 (B4b), the helpers that the trim, replace face, cut with a surface, delete face
// and mid surface share: the surface bodies of faces, the side of a piece against a tool, bodies from faces,
// the grown tool surface (docs/modeling/SURFACES.md).

#include "surface_common.hpp"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLProp_SLProps.hxx>
#include <GeomLib.hxx>
#include <Geom_BSplineSurface.hxx>
#include <Geom_BoundedSurface.hxx>
#include <Geom_RectangularTrimmedSurface.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shell.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace bendcore::modeling {

using namespace detail;

Result<std::vector<TopoDS_Shape>> surfaceBodiesHolding(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces) {
    using R = Result<std::vector<TopoDS_Shape>>;
    const PartBodies pb = partBodiesOf(target);
    std::vector<TopoDS_Shape> out;
    for (const auto& f : faces) {
        bool found = false;
        for (const auto& s : pb.surfaces) {
            ShapeMap m;
            TopExp::MapShapes(s, TopAbs_FACE, m);
            if (!m.Contains(f)) continue;
            found = true;
            if (!indexIn(out, s)) out.push_back(s);
            break;
        }
        if (!found) return R::failure(ErrorCode::InvalidInput, "a chosen face belongs to a solid, not to a surface body");
    }
    if (out.empty()) return R::failure(ErrorCode::InvalidInput, "choose the faces of surface bodies");
    return out;
}

std::vector<TopoDS_Face> uniqueFacesOf(const TopoDS_Shape& shape) {
    std::vector<TopoDS_Face> out;
    ShapeMap seen;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next())
        if (seen.Add(ex.Current()) > 0) out.push_back(TopoDS::Face(ex.Current()));
    return out;
}

double toolSignedDistance(const gp_Pnt& p, const std::vector<TopoDS_Face>& tool, double tol) {
    try {
        const TopoDS_Vertex vertex = BRepBuilderAPI_MakeVertex(p);
        double best = 1e300;
        std::size_t at = tool.size();
        gp_Pnt onTool;
        for (std::size_t k = 0; k < tool.size(); ++k) {
            BRepExtrema_DistShapeShape dist(vertex, tool[k]);
            if (!dist.IsDone() || dist.NbSolution() < 1) continue;
            if (dist.Value() < best) {
                best = dist.Value();
                at = k;
                onTool = dist.PointOnShape2(1);
            }
        }
        if (at == tool.size() || best <= tol) return 0.0;
        const TopoDS_Face& f = tool[at];
        // The sign comes from the surface of the nearest face continued past its outline (a plane gives the
        // exact signed distance), and from the normal at the nearest point of the face when that is ambiguous.
        double s = 0.0;
        const opencascade::handle<Geom_Surface> surf = BRep_Tool::Surface(f);
        if (!surf.IsNull()) {
            GeomAPI_ProjectPointOnSurf proj(p, surf);
            if (proj.NbPoints() > 0) {
                double u, v;
                proj.LowerDistanceParameters(u, v);
                GeomLProp_SLProps props(surf, u, v, 1, 1e-9);
                if (props.IsNormalDefined()) {
                    gp_Dir n = props.Normal();
                    if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
                    s = gp_Vec(proj.NearestPoint(), p).Dot(gp_Vec(n));
                }
            }
        }
        if (std::abs(s) <= 1e-9 * std::max(1.0, best)) {
            const auto n = outwardNormal(f, onTool);
            if (!n) return 0.0;
            s = gp_Vec(onTool, p).Dot(gp_Vec(*n));
            if (std::abs(s) <= 1e-9 * std::max(1.0, best)) return 0.0;
        }
        return s > 0.0 ? best : -best;
    } catch (const Standard_Failure&) {
        return 0.0;
    }
}

double pieceSide(const TopoDS_Shape& piece, const std::vector<TopoDS_Face>& tool, double tol) {
    std::vector<gp_Pnt> samples;
    if (piece.ShapeType() == TopAbs_FACE) {
        samples = pointsInsideFace(TopoDS::Face(piece), 6);
        if (samples.empty()) {
            ShapeMap vertices;
            TopExp::MapShapes(piece, TopAbs_VERTEX, vertices);
            for (int i = 1; i <= vertices.Extent(); ++i) samples.push_back(BRep_Tool::Pnt(TopoDS::Vertex(vertices(i))));
        }
    } else {
        ShapeMap vertices;
        TopExp::MapShapes(piece, TopAbs_VERTEX, vertices);
        for (int i = 1; i <= vertices.Extent(); ++i) samples.push_back(BRep_Tool::Pnt(TopoDS::Vertex(vertices(i))));
    }
    double best = 0.0;
    for (const gp_Pnt& p : samples) {
        const double d = toolSignedDistance(p, tool, tol);
        if (std::abs(d) > std::abs(best)) best = d;
    }
    return best;
}

std::vector<TopoDS_Shape> groupFacesIntoBodies(const std::vector<TopoDS_Face>& faces) {
    const std::size_t n = faces.size();
    std::vector<std::size_t> parent(n);
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    std::function<std::size_t(std::size_t)> find = [&](std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    ShapeMap edgeOwner;
    std::map<int, std::size_t> owner;
    for (std::size_t i = 0; i < n; ++i)
        for (TopExp_Explorer ex(faces[i], TopAbs_EDGE); ex.More(); ex.Next()) {
            if (BRep_Tool::Degenerated(TopoDS::Edge(ex.Current()))) continue;
            int at = edgeOwner.FindIndex(ex.Current());
            if (at == 0) {
                at = edgeOwner.Add(ex.Current());
                owner[at] = i;
            } else {
                parent[find(i)] = find(owner[at]);
            }
        }
    std::vector<std::vector<std::size_t>> groups;
    std::map<std::size_t, std::size_t> groupOf;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t r = find(i);
        auto it = groupOf.find(r);
        if (it == groupOf.end()) {
            it = groupOf.emplace(r, groups.size()).first;
            groups.emplace_back();
        }
        groups[it->second].push_back(i);
    }
    std::vector<TopoDS_Shape> out;
    for (const auto& g : groups) {
        if (g.size() == 1) {
            out.push_back(faces[g.front()]);
            continue;
        }
        TopoDS_Shell shell;
        BRep_Builder bb;
        bb.MakeShell(shell);
        for (std::size_t i : g) bb.Add(shell, faces[i]);
        shell.Closed(freeEdgesOf(shell).empty());
        out.push_back(shell);
    }
    return out;
}

FeatureResult assembleParts(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& removed,
                            const std::vector<TopoDS_Shape>& added, History history) {
    const PartBodies b = partBodiesOf(target);
    std::vector<TopoDS_Shape> parts;
    for (const auto& s : b.solids)
        if (!indexIn(removed, s)) parts.push_back(s);
    for (const auto& s : b.surfaces)
        if (!indexIn(removed, s)) parts.push_back(s);
    for (const auto& s : added) parts.push_back(s);
    FeatureResult out;
    out.shape = compoundOf(parts);
    out.tool = compoundOf(added);
    out.history = history;
    return out;
}

Result<TopoDS_Face> grownToolFace(const TopoDS_Face& face, double size, const gp_Pnt& center) {
    try {
        opencascade::handle<Geom_Surface> surf = BRep_Tool::Surface(face);
        if (surf.IsNull()) return Error{ErrorCode::InvalidInput, "a tool face has no surface"};
        while (surf->IsKind(STANDARD_TYPE(Geom_RectangularTrimmedSurface)))
            surf = opencascade::handle<Geom_RectangularTrimmedSurface>::DownCast(surf)->BasisSurface();
        opencascade::handle<Geom_BSplineSurface> spline = opencascade::handle<Geom_BSplineSurface>::DownCast(surf);
        if (!spline.IsNull()) {
            opencascade::handle<Geom_BSplineSurface> grown = opencascade::handle<Geom_BSplineSurface>::DownCast(spline->Copy());
            bool ok = true;
            for (bool inU : {true, false})
                for (bool after : {false, true}) {
                    try {
                        opencascade::handle<Geom_BoundedSurface> b = grown;
                        GeomLib::ExtendSurfByLength(b, size, 1, inU, after);
                        grown = opencascade::handle<Geom_BSplineSurface>::DownCast(b);
                    } catch (const Standard_Failure&) {
                        ok = false;
                    }
                }
            if (ok && !grown.IsNull()) {
                double u0, u1, v0, v1;
                grown->Bounds(u0, u1, v0, v1);
                BRepBuilderAPI_MakeFace mf(grown, u0, u1, v0, v1, 1e-7);
                if (mf.IsDone()) {
                    TopoDS_Face g = mf.Face();
                    if (face.Orientation() == TopAbs_REVERSED) g.Reverse();
                    return g;
                }
            }
        }
        auto ext = extendFace(face, size, center);
        if (!ext) return ext.error();
        TopoDS_Face g = ext.value();
        // The grown face keeps the orientation of the face it grows from, so that the sides do not swap.
        const auto gs = BRep_Tool::Surface(g);
        const auto fs = BRep_Tool::Surface(face);
        double u0, u1, v0, v1;
        BRepTools::UVBounds(face, u0, u1, v0, v1);
        GeomLProp_SLProps pf(fs, 0.5 * (u0 + u1), 0.5 * (v0 + v1), 1, 1e-9);
        GeomAPI_ProjectPointOnSurf proj(fs->Value(0.5 * (u0 + u1), 0.5 * (v0 + v1)), gs);
        if (pf.IsNormalDefined() && proj.NbPoints() > 0) {
            double gu, gv;
            proj.LowerDistanceParameters(gu, gv);
            GeomLProp_SLProps pg(gs, gu, gv, 1, 1e-9);
            if (pg.IsNormalDefined()) {
                gp_Dir nf = pf.Normal(), ng = pg.Normal();
                if (face.Orientation() == TopAbs_REVERSED) nf.Reverse();
                if (g.Orientation() == TopAbs_REVERSED) ng.Reverse();
                if (nf.Dot(ng) < 0.0) g.Reverse();
            }
        }
        return g;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("grow the tool surface", e.what())};
    }
}

std::vector<TopoDS_Shape> solidPiecesOf(const TopoDS_Shape& solid, const History& raw, const TopoDS_Shape& result) {
    ShapeMap resMap;
    TopExp::MapShapes(result, resMap);
    std::vector<TopoDS_Shape> out;
    if (!raw.IsNull())
        for (const TopoDS_Shape& img : raw->Modified(solid))
            for (const TopoDS_Shape& s : solidsOf(img))
                if (resMap.Contains(s) && !indexIn(out, s)) out.push_back(s);
    if (out.empty() && resMap.Contains(solid)) out.push_back(solid);
    return out;
}

void addToolRoles(FeatureResult& out, const std::vector<TopoDS_Face>& tools, const History& raw, const TopoDS_Shape& result,
                  const char* prefix) {
    ShapeMap faceMap;
    TopExp::MapShapes(result, TopAbs_FACE, faceMap);
    for (std::size_t i = 0; i < tools.size(); ++i) {
        std::vector<TopoDS_Shape> images;
        if (!raw.IsNull())
            for (const ShapeList* list : {&raw->Modified(tools[i]), &raw->Generated(tools[i])})
                for (const TopoDS_Shape& f : *list)
                    if (f.ShapeType() == TopAbs_FACE && faceMap.Contains(f) && !indexIn(images, f)) images.push_back(f);
        std::sort(images.begin(), images.end(), [](const TopoDS_Shape& a, const TopoDS_Shape& b) {
            GProp_GProps ga, gb;
            BRepGProp::SurfaceProperties(a, ga);
            BRepGProp::SurfaceProperties(b, gb);
            for (int k = 1; k <= 3; ++k) {
                const double d = ga.CentreOfMass().Coord(k) - gb.CentreOfMass().Coord(k);
                if (std::abs(d) > 1e-7) return d < 0;
            }
            return ga.Mass() < gb.Mass();
        });
        for (std::size_t k = 0; k < images.size(); ++k)
            out.roles.emplace_back(images[k], std::string(prefix) + std::to_string(i + 1) + "." + std::to_string(k + 1));
    }
}

}  // namespace bendcore::modeling
