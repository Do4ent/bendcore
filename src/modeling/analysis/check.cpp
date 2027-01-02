// Geometry check: BRepCheck, small edges and faces, free edges and gaps, self-intersections
// (docs/modeling/ANALYSIS_LEVEL2.md).

#include "analysis_internal.hpp"

#include <BOPAlgo_ArgumentAnalyzer.hxx>
#include <BOPAlgo_CheckResult.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_Result.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <Precision.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <set>
#include <sstream>

namespace bendcore::modeling::analysis {

namespace {

using detail::ErrorCode;

std::string statusName(BRepCheck_Status status) {
    std::ostringstream out;
    BRepCheck::Print(status, out);
    std::string text = out.str();
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
    return text;
}

const char* kindName(TopAbs_ShapeEnum type) {
    switch (type) {
        case TopAbs_VERTEX: return "vertex";
        case TopAbs_EDGE: return "edge";
        case TopAbs_WIRE: return "wire";
        case TopAbs_FACE: return "face";
        case TopAbs_SHELL: return "shell";
        case TopAbs_SOLID: return "solid";
        default: return "shape";
    }
}

Vec3 centreOf(const TopoDS_Shape& s) {
    Bnd_Box box;
    BRepBndLib::Add(s, box, false);
    if (box.IsVoid()) return {0.0, 0.0, 0.0};
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return {0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1)};
}

// Faces, edges and vertices of `s` as TopologyIndex lists.
void addElements(const kernel::TopologyIndex& topo, const TopoDS_Shape& s, CheckItem& item) {
    auto push = [](std::vector<std::uint32_t>& v, std::optional<std::uint32_t> i) {
        if (i && std::find(v.begin(), v.end(), *i) == v.end()) v.push_back(*i);
    };
    switch (s.ShapeType()) {
        case TopAbs_VERTEX: push(item.vertices, topo.vertexIndex(s)); return;
        case TopAbs_EDGE: push(item.edges, topo.edgeIndex(s)); return;
        case TopAbs_FACE: push(item.faces, topo.faceIndex(s)); return;
        default: break;
    }
    for (TopExp_Explorer e(s, TopAbs_FACE); e.More(); e.Next()) push(item.faces, topo.faceIndex(e.Current()));
    if (item.faces.empty())
        for (TopExp_Explorer e(s, TopAbs_EDGE); e.More(); e.Next()) push(item.edges, topo.edgeIndex(e.Current()));
}

void checkValidity(const TopoDS_Shape& shape, const kernel::TopologyIndex& topo, CheckResult& out) {
    BRepCheck_Analyzer analyzer(shape, true);
    out.valid = analyzer.IsValid();
    if (out.valid) return;
    kernel::ShapeIndexMap all;
    TopExp::MapShapes(shape, all);
    for (int i = 1; i <= all.Extent(); ++i) {
        const TopoDS_Shape& sub = all(i);
        const TopAbs_ShapeEnum type = sub.ShapeType();
        if (type == TopAbs_COMPOUND || type == TopAbs_COMPSOLID) continue;
        occ::handle<BRepCheck_Result> result;
        try {
            result = analyzer.Result(sub);
        } catch (const Standard_Failure&) {
            continue;
        }
        if (result.IsNull()) continue;
        std::set<std::string> statuses;
        for (const BRepCheck_Status status : result->Status())
            if (status != BRepCheck_NoError) statuses.insert(statusName(status));
        for (result->InitContextIterator(); result->MoreShapeInContext(); result->NextShapeInContext())
            for (const BRepCheck_Status status : result->StatusOnShape())
                if (status != BRepCheck_NoError) statuses.insert(statusName(status));
        for (const std::string& status : statuses) {
            CheckItem item;
            item.category = CheckCategory::Invalid;
            item.kind = kindName(type);
            item.status = status;
            addElements(topo, sub, item);
            item.point = centreOf(sub);
            out.items.push_back(std::move(item));
        }
    }
}

void checkSmall(const kernel::TopologyIndex& topo, const CheckParams& params, CheckResult& out) {
    if (params.smallEdge > 0.0) {
        for (std::uint32_t i = 0; i < topo.edges().size(); ++i) {
            const TopoDS_Edge& edge = topo.edges()[i].edge;
            if (BRep_Tool::Degenerated(edge)) continue;
            BRepAdaptor_Curve curve(edge);
            const double len = GCPnts_AbscissaPoint::Length(curve);
            if (len < params.smallEdge) {
                CheckItem item;
                item.category = CheckCategory::SmallEdge;
                item.kind = "edge";
                item.edges.push_back(i);
                item.value = len;
                item.point = centreOf(edge);
                out.items.push_back(std::move(item));
            }
        }
    }
    if (params.smallFaceArea > 0.0) {
        for (std::uint32_t i = 0; i < topo.faces().size(); ++i) {
            GProp_GProps props;
            BRepGProp::SurfaceProperties(topo.faces()[i].face, props);
            if (props.Mass() < params.smallFaceArea) {
                CheckItem item;
                item.category = CheckCategory::SmallFace;
                item.kind = "face";
                item.faces.push_back(i);
                item.value = props.Mass();
                const gp_Pnt c = props.CentreOfMass();
                item.point = {c.X(), c.Y(), c.Z()};
                out.items.push_back(std::move(item));
            }
        }
    }
}

void checkFree(const TopoDS_Shape& shape, const kernel::TopologyIndex& topo, const CheckParams& params, CheckResult& out) {
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> edgeFaces;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, edgeFaces);
    std::vector<std::uint32_t> free;
    for (int i = 1; i <= edgeFaces.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(edgeFaces.FindKey(i));
        if (BRep_Tool::Degenerated(edge)) continue;
        std::vector<TopoDS_Shape> faces;
        for (const TopoDS_Shape& f : edgeFaces.FindFromIndex(i)) {
            if (std::none_of(faces.begin(), faces.end(), [&](const TopoDS_Shape& g) { return g.IsSame(f); })) faces.push_back(f);
        }
        if (faces.size() != 1) continue;
        if (BRep_Tool::IsClosed(edge, TopoDS::Face(faces[0]))) continue;  // a seam
        const auto index = topo.edgeIndex(edge);
        if (!index) continue;
        free.push_back(*index);
        CheckItem item;
        item.category = CheckCategory::FreeEdge;
        item.kind = "edge";
        item.edges.push_back(*index);
        if (const auto f = topo.faceIndex(faces[0])) item.faces.push_back(*f);
        BRepAdaptor_Curve curve(edge);
        item.value = GCPnts_AbscissaPoint::Length(curve);
        item.point = centreOf(edge);
        out.items.push_back(std::move(item));
    }
    if (free.empty()) return;

    // Wires of free edges as ShapeAnalysis_FreeBounds sees them.
    try {
        ShapeAnalysis_FreeBounds bounds(shape, Precision::Confusion(), false, false);
        for (const TopoDS_Shape& compound : {static_cast<const TopoDS_Shape&>(bounds.GetClosedWires()), static_cast<const TopoDS_Shape&>(bounds.GetOpenWires())})
            for (TopExp_Explorer w(compound, TopAbs_WIRE); w.More(); w.Next()) ++out.freeBoundWires;
    } catch (const Standard_Failure&) {
    }

    // Gaps: free edges of different places that come closer than the tolerance without meeting.
    if (!(params.gapTolerance > 0.0) || free.size() > 4000) return;
    std::vector<Bnd_Box> boxes(free.size());
    for (std::size_t i = 0; i < free.size(); ++i) {
        BRepBndLib::Add(topo.edges()[free[i]].edge, boxes[i], false);
        boxes[i].Enlarge(params.gapTolerance);
    }
    const double joined = std::max(Precision::Confusion(), 1.0e-6);
    for (std::size_t i = 0; i < free.size(); ++i) {
        for (std::size_t j = i + 1; j < free.size(); ++j) {
            if (boxes[i].IsOut(boxes[j])) continue;
            const TopoDS_Edge& a = topo.edges()[free[i]].edge;
            const TopoDS_Edge& b = topo.edges()[free[j]].edge;
            bool shared = false;
            for (TopExp_Explorer va(a, TopAbs_VERTEX); va.More() && !shared; va.Next())
                for (TopExp_Explorer vb(b, TopAbs_VERTEX); vb.More(); vb.Next())
                    if (va.Current().IsSame(vb.Current())) {
                        shared = true;
                        break;
                    }
            if (shared) continue;
            BRepExtrema_DistShapeShape dist(a, b);
            if (!dist.IsDone() || dist.NbSolution() == 0) continue;
            const double d = dist.Value();
            if (d <= joined || d > params.gapTolerance) continue;
            CheckItem item;
            item.category = CheckCategory::Gap;
            item.kind = "edge";
            item.edges = {free[i], free[j]};
            item.value = d;
            const gp_Pnt p = dist.PointOnShape1(1), q = dist.PointOnShape2(1);
            item.point = {0.5 * (p.X() + q.X()), 0.5 * (p.Y() + q.Y()), 0.5 * (p.Z() + q.Z())};
            out.items.push_back(std::move(item));
        }
    }
}

void checkSelfIntersection(const TopoDS_Shape& shape, const kernel::TopologyIndex& topo, CheckResult& out) {
    BOPAlgo_ArgumentAnalyzer analyzer;
    analyzer.SetShape1(shape);
    analyzer.ArgumentTypeMode() = false;
    analyzer.SelfInterMode() = true;
    analyzer.SmallEdgeMode() = false;
    analyzer.RebuildFaceMode() = false;
    analyzer.TangentMode() = false;
    analyzer.MergeVertexMode() = false;
    analyzer.MergeEdgeMode() = false;
    analyzer.ContinuityMode() = false;
    analyzer.CurveOnSurfaceMode() = false;
    analyzer.Perform();
    if (!analyzer.HasFaulty()) return;
    for (const BOPAlgo_CheckResult& r : analyzer.GetCheckResult()) {
        CheckItem item;
        item.category = CheckCategory::SelfIntersection;
        item.kind = "face";
        item.status = "SelfIntersection";
        Bnd_Box box;
        for (const TopoDS_Shape& s : r.GetFaultyShapes1()) {
            addElements(topo, s, item);
            BRepBndLib::Add(s, box, false);
        }
        for (const TopoDS_Shape& s : r.GetFaultyShapes2()) {
            addElements(topo, s, item);
            BRepBndLib::Add(s, box, false);
        }
        if (!box.IsVoid()) {
            double x0, y0, z0, x1, y1, z1;
            box.Get(x0, y0, z0, x1, y1, z1);
            item.point = {0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1)};
        }
        out.items.push_back(std::move(item));
    }
}

}  // namespace

kernel::Result<CheckResult> checkGeometry(const TopoDS_Shape& shape, const CheckParams& params) {
    using R = kernel::Result<CheckResult>;
    if (shape.IsNull()) return R::failure(ErrorCode::InvalidInput, "the shape is empty");
    if (!(params.smallEdge >= 0.0) || !(params.smallFaceArea >= 0.0) || !(params.gapTolerance >= 0.0))
        return R::failure(ErrorCode::InvalidInput, "the thresholds of the check must be non-negative numbers");
    try {
        auto topo = kernel::TopologyIndex::build(kernel::Shape(shape));
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        CheckResult out;
        checkValidity(shape, topo.value(), out);
        checkSmall(topo.value(), params, out);
        checkFree(shape, topo.value(), params, out);
        if (params.selfIntersection) checkSelfIntersection(shape, topo.value(), out);
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, detail::occtText(f));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

}  // namespace bendcore::modeling::analysis
