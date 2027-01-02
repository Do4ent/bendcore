// Ribs and thin walls in a longitudinal section (format v9, step A1b; docs/drawing/SECTIONS_LEVEL2.md, "Ribs and thin walls"):
// the figure of a rib cut lengthwise is not hatched, a cross section hatches everything.
//
// The rib is found by its side faces: a planar face parallel to the section plane, with the parallel face that faces it on the
// other side of the wall (the wall is the slab between them) such that the plane passes through the slab. The part of a region that
// lies inside the projected outline of such a face is the rib; the region is cut by the outline with planar Boolean operations
// (faces in the plane z = 0 of view coordinates), so the pieces share the edges exactly and keep the holes.

#include <bendcore/drawing_v2/sections.hpp>

#include "views_internal.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepGProp.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::drawing_v2::views {

namespace {

using ShapeList = NCollection_List<TopoDS_Shape>;
using Loop = std::vector<Point2>;
using Loops = std::vector<Loop>;

double loopArea(const Loop& p) {
    double s = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Point2& a = p[i];
        const Point2& b = p[(i + 1) % p.size()];
        s += a.x * b.y - b.x * a.y;
    }
    return 0.5 * s;
}

bool insideLoop(const Loop& poly, Point2 p) {
    bool in = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Point2 a = poly[i], b = poly[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}

// Nesting depth of a loop among the loops of a region: the contours of a region are disjoint, so the first vertex decides.
int depthOf(const Loops& loops, std::size_t i) {
    int d = 0;
    for (std::size_t j = 0; j < loops.size(); ++j)
        if (j != i && insideLoop(loops[j], loops[i].front())) ++d;
    return d;
}

// Planar faces from contours in the even-odd rule: a contour of even nesting depth is an outer boundary, of odd depth a hole of
// the smallest enclosing outer one.
std::vector<TopoDS_Face> facesOf(const Loops& loops) {
    std::vector<TopoDS_Face> out;
    std::vector<int> depth(loops.size());
    for (std::size_t i = 0; i < loops.size(); ++i) depth[i] = depthOf(loops, i);
    auto wireOf = [](Loop p, bool ccw) {
        if ((loopArea(p) > 0) != ccw) std::reverse(p.begin(), p.end());
        BRepBuilderAPI_MakePolygon poly;
        for (const Point2& q : p) poly.Add(gp_Pnt(q.x, q.y, 0.0));
        poly.Close();
        return poly.Wire();
    };
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (depth[i] % 2 != 0 || loops[i].size() < 3 || std::abs(loopArea(loops[i])) < 1e-12) continue;
        BRepBuilderAPI_MakeFace mf(gp_Pln(), wireOf(loops[i], true));
        for (std::size_t j = 0; j < loops.size(); ++j)
            if (depth[j] == depth[i] + 1 && loops[j].size() >= 3 && insideLoop(loops[i], loops[j].front()))
                mf.Add(wireOf(loops[j], false));
        if (mf.IsDone()) out.push_back(mf.Face());
    }
    return out;
}

double areaOf(const TopoDS_Shape& s) {
    GProp_GProps g;
    BRepGProp::SurfaceProperties(s, g);
    return std::abs(g.Mass());
}

// Contours of the faces of a Boolean result (straight edges: the vertices in the order of the wire).
std::vector<Loops> piecesOf(const TopoDS_Shape& s, double minArea) {
    std::vector<Loops> out;
    for (TopExp_Explorer fx(s, TopAbs_FACE); fx.More(); fx.Next()) {
        const TopoDS_Face face = TopoDS::Face(fx.Current());
        if (areaOf(face) < minArea) continue;
        Loops loops;
        for (TopExp_Explorer wx(face, TopAbs_WIRE); wx.More(); wx.Next()) {
            Loop loop;
            for (BRepTools_WireExplorer we(TopoDS::Wire(wx.Current()), face); we.More(); we.Next()) {
                const gp_Pnt p = BRep_Tool::Pnt(TopExp::FirstVertex(we.Current(), true));
                loop.push_back({p.X(), p.Y()});
            }
            if (loop.size() >= 3) loops.push_back(std::move(loop));
        }
        if (!loops.empty()) out.push_back(std::move(loops));
    }
    return out;
}

double distToSegment(Point2 p, Point2 a, Point2 b) {
    const double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    double t = l2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2 : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

struct RibCandidate {
    Loops outline;  // contours of the face in view coordinates
    double lo = 0.0, hi = 0.0;  // the slab of the wall along `toward`
};

Box2 boxOf(const Loops& loops) {
    Box2 b;
    for (const Loop& l : loops)
        for (const Point2& p : l) b.add(p);
    return b;
}

}  // namespace

Result<RibSplitResult> splitRibRegions(const SectionView& section, const kernel::Shape& shape, const ViewFrame& frame,
                                       const std::vector<Vec3>& planePoints, const std::vector<std::uint32_t>& sideFaces,
                                       double curveDeflection, double parallelTolerance) {
    using R = Result<RibSplitResult>;
    RibSplitResult result;
    if (sideFaces.empty() || planePoints.empty() || section.regions.empty()) return result;
    if (!(parallelTolerance >= 0) || !std::isfinite(parallelTolerance))
        return R::failure(ErrorCode::InvalidInput, "ribs: the parallel tolerance must be a non-negative number");
    auto index = kernel::TopologyIndex::build(shape);
    if (!index) return index.error();
    const kernel::TopologyIndex& idx = index.value();
    auto bbox = shape.boundingBox();
    if (!bbox) return bbox.error();
    const auto& bb = bbox.value();
    const double size = std::max(1.0, length(Vec3{bb.max[0] - bb.min[0], bb.max[1] - bb.min[1], bb.max[2] - bb.min[2]}));
    const double tol = 1e-6 * size;
    const Vec3 toward = (1.0 / length(frame.toward)) * frame.toward;
    try {
        struct PlanarFace {
            std::uint32_t index;
            Vec3 normal;    // outward
            double offset;  // along toward, of the centre of the face
        };
        auto describe = [&](std::uint32_t f) -> std::optional<PlanarFace> {
            if (f >= idx.faces().size()) return std::nullopt;
            const TopoDS_Face face = idx.faces()[f].face;
            BRepAdaptor_Surface surf(face, true);
            if (surf.GetType() != GeomAbs_Plane) return std::nullopt;
            gp_Dir d = surf.Plane().Axis().Direction();
            if (face.Orientation() == TopAbs_REVERSED) d.Reverse();
            GProp_GProps g;
            BRepGProp::SurfaceProperties(face, g);
            const gp_Pnt c = g.CentreOfMass();
            return PlanarFace{f, {d.X(), d.Y(), d.Z()}, dot(Vec3{c.X(), c.Y(), c.Z()}, toward)};
        };
        // Contours of a face in view coordinates.
        auto outlineOf = [&](std::uint32_t f) {
            const TopoDS_Face face = idx.faces()[f].face;
            Loops out;
            for (TopExp_Explorer wx(face, TopAbs_WIRE); wx.More(); wx.Next()) {
                Loop loop;
                for (BRepTools_WireExplorer we(TopoDS::Wire(wx.Current()), face); we.More(); we.Next())
                    for (const Point2& p : detail::edgePoints(we.Current(), frame, curveDeflection)) {
                        if (!loop.empty() && std::hypot(loop.back().x - p.x, loop.back().y - p.y) < 1e-9) continue;
                        loop.push_back(p);
                    }
                if (loop.size() > 1 && std::hypot(loop.front().x - loop.back().x, loop.front().y - loop.back().y) < 1e-9) loop.pop_back();
                if (loop.size() >= 3) out.push_back(std::move(loop));
            }
            return out;
        };
        std::vector<std::uint32_t> wanted = sideFaces;
        std::sort(wanted.begin(), wanted.end());
        wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
        std::vector<PlanarFace> all;  // every planar face, for the search of the opposite side of a wall
        bool allBuilt = false;
        std::vector<RibCandidate> ribs;
        for (std::uint32_t f : wanted) {
            auto pf = describe(f);
            if (!pf) continue;
            if (length(cross(pf->normal, toward)) > parallelTolerance) continue;  // not lengthwise
            Loops outline = outlineOf(f);
            if (outline.empty()) continue;
            // The opposite side of the wall: the nearest planar face with the opposite normal behind this one whose
            // projected outline overlaps it.
            const Box2 bf = boxOf(outline);
            const double side = dot(pf->normal, toward) >= 0 ? 1.0 : -1.0;
            if (!allBuilt) {
                for (std::uint32_t g = 0; g < idx.faces().size(); ++g)
                    if (auto q = describe(g)) all.push_back(*q);
                allBuilt = true;
            }
            double best = 1e300;
            std::optional<double> other;
            for (const PlanarFace& q : all) {
                if (q.index == f) continue;
                if (length(cross(q.normal, pf->normal)) > 1e-3 || dot(q.normal, pf->normal) >= 0) continue;
                const double behind = -(q.offset - pf->offset) * side;  // distance behind the face
                if (!(behind > tol) || behind >= best) continue;
                const Box2 bq = boxOf(outlineOf(q.index));
                if (bq.empty || std::min(bf.maxX, bq.maxX) - std::max(bf.minX, bq.minX) <= tol ||
                    std::min(bf.maxY, bq.maxY) - std::max(bf.minY, bq.minY) <= tol)
                    continue;
                best = behind;
                other = q.offset;
            }
            if (!other) continue;
            RibCandidate c;
            c.outline = std::move(outline);
            c.lo = std::min(*other, pf->offset);
            c.hi = std::max(*other, pf->offset);
            // The plane cuts the wall lengthwise when it passes between its two sides.
            bool through = false;
            for (const Vec3& p : planePoints) {
                const double o = dot(p, toward);
                through = through || (o >= c.lo - tol && o <= c.hi + tol);
            }
            if (through) ribs.push_back(std::move(c));
        }
        if (ribs.empty()) return result;

        std::vector<TopoDS_Face> tools;
        for (const RibCandidate& c : ribs)
            for (const TopoDS_Face& f : facesOf(c.outline)) tools.push_back(f);
        if (tools.empty()) return result;
        result.ribFaces = ribs.size();
        const double fuzz = std::max(1e-7, 1e-7 * size);
        std::vector<Loops> regionBoundaries;
        for (std::size_t ri = 0; ri < section.regions.size(); ++ri) {
            const std::vector<TopoDS_Face> regionFaces = facesOf(section.regions[ri]);
            if (regionFaces.empty()) continue;
            double regionArea = 0;
            for (const TopoDS_Face& f : regionFaces) regionArea += areaOf(f);
            // Pieces smaller than 0.01 mm2 are slivers between the separately flattened copies of one curve (a hole of the rib and
            // the same hole in the figure): invisible on a sheet, they are dropped.
            const double minArea = std::max(1e-2, 1e-7 * regionArea);
            ShapeList objects, cutters;
            for (const TopoDS_Face& f : regionFaces) objects.Append(f);
            for (const TopoDS_Face& f : tools) cutters.Append(f);
            BRepAlgoAPI_Cut hatchedCut;
            hatchedCut.SetArguments(objects);
            hatchedCut.SetTools(cutters);
            hatchedCut.SetFuzzyValue(fuzz);
            hatchedCut.Build();
            if (!hatchedCut.IsDone() || hatchedCut.HasErrors())
                return R::failure(ErrorCode::OperationFailed, "ribs: the Boolean cut of a section region failed");
            const TopoDS_Shape hatchedShape = hatchedCut.Shape();
            std::vector<Loops> hatched = piecesOf(hatchedShape, minArea);
            // The rib part is what the hatched part does not cover.
            ShapeList hatchedTools;
            for (TopExp_Explorer fx(hatchedShape, TopAbs_FACE); fx.More(); fx.Next())
                if (areaOf(fx.Current()) >= minArea) hatchedTools.Append(fx.Current());
            std::vector<Loops> ribParts;
            if (hatchedTools.IsEmpty()) {
                for (const TopoDS_Face& f : regionFaces) {
                    auto one = piecesOf(f, minArea);
                    ribParts.insert(ribParts.end(), one.begin(), one.end());
                }
            } else {
                BRepAlgoAPI_Cut ribCut;
                ribCut.SetArguments(objects);
                ribCut.SetTools(hatchedTools);
                ribCut.SetFuzzyValue(fuzz);
                ribCut.Build();
                if (!ribCut.IsDone() || ribCut.HasErrors())
                    return R::failure(ErrorCode::OperationFailed, "ribs: the Boolean cut of a section region failed");
                ribParts = piecesOf(ribCut.Shape(), minArea);
            }
            if (ribParts.empty()) continue;  // the region does not meet a rib
            RegionSplit split;
            split.region = ri;
            split.hatched = std::move(hatched);
            split.unhatched = ribParts;
            for (const Loops& part : split.unhatched) {
                // Area of a piece by the even-odd rule: outer loops minus holes.
                double a = 0;
                for (std::size_t i = 0; i < part.size(); ++i) a += (depthOf(part, i) % 2 == 0 ? 1.0 : -1.0) * std::abs(loopArea(part[i]));
                split.unhatchedArea += a;
            }
            result.unhatchedArea += split.unhatchedArea;
            // Lines where a rib meets the hatched part: the edges of the rib pieces that are not on the boundary of the region.
            for (const Loops& part : split.unhatched)
                for (const Loop& loop : part)
                    for (std::size_t i = 0; i < loop.size(); ++i) {
                        const Point2 a = loop[i], b = loop[(i + 1) % loop.size()];
                        if (std::hypot(b.x - a.x, b.y - a.y) < 1e-9) continue;
                        const Point2 m{0.5 * (a.x + b.x), 0.5 * (a.y + b.y)};
                        bool onBoundary = false;
                        for (const Loop& rl : section.regions[ri])
                            for (std::size_t k = 0; k < rl.size() && !onBoundary; ++k)
                                onBoundary = distToSegment(m, rl[k], rl[(k + 1) % rl.size()]) < std::max(1e-5, 10.0 * fuzz);
                        if (onBoundary) continue;
                        ViewEdge e;
                        e.curve = LineSeg{a, b};
                        e.cls = EdgeClass::SectionCut;
                        result.boundary.push_back(std::move(e));
                    }
            result.splits.push_back(std::move(split));
        }
        return result;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, std::string("ribs: OCCT failure: ") + f.what());
    }
}

}  // namespace bendcore::drawing_v2::views
