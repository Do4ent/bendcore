// Пространственные кривые детали (docs/modeling/CURVES_LEVEL2.md, этап B2a).
//
// Винтовая линия: отрезок параметров цилиндра или конуса, BRepBuilderAPI_MakeEdge(Geom2d, Surface) и
// BRepLib::BuildCurves3d. Приём построения — по образцу Helix из build123d (Apache-2.0,
// https://github.com/gumyr/build123d, build123d/topology/one_d.py, Edge.make_helix): линия в
// параметрах поверхности и точная 3D-кривая из неё; код переписан под API OCCT 8 и расширен
// (левая спираль, начальный угол, коническая, спираль Архимеда, проверки).

#include "feature_common.hpp"

#include <bendcore/modeling/curves.hpp>

#include <BRepAlgoAPI_Section.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepFeat_SplitShape.hxx>
#include <BRepGProp.hxx>
#include <BRepLib.hxx>
#include <BRepOffsetAPI_NormalProjection.hxx>
#include <BRepProj_Projection.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_UniformAbscissa.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <GProp_GProps.hxx>
#include <Geom2d_Line.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomAPI_PointsToBSpline.hxx>
#include <Extrema_LocateExtPC.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <GeomAdaptor_Curve.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <Geom_ConicalSurface.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_HArray1.hxx>
#include <NCollection_HSequence.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <ShapeFix_Edge.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Vertex.hxx>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bendcore::modeling {

using namespace detail;

namespace {

constexpr double kTwoPi = 2.0 * M_PI;

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

TopoDS_Shape compoundOfWires(const std::vector<TopoDS_Shape>& wires) {
    if (wires.size() == 1) return wires.front();
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const auto& w : wires) b.Add(c, w);
    return c;
}

// Начало и конец проволоки в порядке обхода.
bool wireEnds(const TopoDS_Wire& w, gp_Pnt& start, gp_Pnt& end) {
    BRepTools_WireExplorer ex(w);
    if (!ex.More()) return false;
    bool first = true;
    for (; ex.More(); ex.Next()) {
        TopoDS_Vertex a, b;
        TopExp::Vertices(ex.Current(), a, b, true);
        if (a.IsNull() || b.IsNull()) return false;
        if (first) {
            start = BRep_Tool::Pnt(a);
            first = false;
        }
        end = BRep_Tool::Pnt(b);
    }
    return true;
}

}  // namespace

// ---------------------------------------------------------------- общее

double curveLength(const TopoDS_Shape& shape) {
    if (shape.IsNull()) return 0.0;
    GProp_GProps props;
    BRepGProp::LinearProperties(shape, props);
    return props.Mass();
}

std::vector<TopoDS_Wire> curveWires(const TopoDS_Shape& shape) {
    std::vector<TopoDS_Wire> out;
    if (shape.IsNull()) return out;
    if (shape.ShapeType() == TopAbs_WIRE) {
        out.push_back(TopoDS::Wire(shape));
    } else if (shape.ShapeType() == TopAbs_EDGE) {
        out.push_back(BRepBuilderAPI_MakeWire(TopoDS::Edge(shape)).Wire());
    } else {
        for (TopExp_Explorer ex(shape, TopAbs_WIRE); ex.More(); ex.Next()) out.push_back(TopoDS::Wire(ex.Current()));
    }
    return out;
}

std::vector<TopoDS_Edge> curveEdges(const TopoDS_Shape& shape) {
    std::vector<TopoDS_Edge> out;
    for (const TopoDS_Wire& w : curveWires(shape)) {
        for (BRepTools_WireExplorer ex(w); ex.More(); ex.Next()) out.push_back(ex.Current());
    }
    return out;
}

Result<TopoDS_Wire> singleWire(const TopoDS_Shape& shape) {
    const auto wires = curveWires(shape);
    if (wires.empty()) return invalid("the curve has no edges");
    if (wires.size() != 1)
        return invalid("the curve has " + std::to_string(wires.size()) + " separate parts, a connected curve is needed");
    return wires.front();
}

Result<TopoDS_Shape> connectEdges(const std::vector<TopoDS_Edge>& edges, double tolerance) {
    try {
        occ::handle<NCollection_HSequence<TopoDS_Shape>> seq = new NCollection_HSequence<TopoDS_Shape>();
        for (const auto& e : edges) {
            if (e.IsNull() || BRep_Tool::Degenerated(e)) continue;
            seq->Append(e);
        }
        if (seq->IsEmpty()) return invalid("there are no edges to join");
        occ::handle<NCollection_HSequence<TopoDS_Shape>> wires =
            ShapeAnalysis_FreeBounds::ConnectEdgesToWires(seq, std::max(tolerance, 1e-9), false);
        if (wires.IsNull() || wires->IsEmpty()) return invalid("edges do not form a wire");
        std::vector<TopoDS_Shape> list;
        for (int i = 1; i <= wires->Length(); ++i) list.push_back(wires->Value(i));
        return compoundOfWires(list);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("connectEdges", e.what())};
    }
}

bool curveClosed(const TopoDS_Shape& shape) {
    const auto wires = curveWires(shape);
    if (wires.empty()) return false;
    const double diag = std::max(1.0, boundingDiagonal({shape}));
    for (const auto& w : wires) {
        gp_Pnt a, b;
        if (!wireEnds(w, a, b) || a.Distance(b) > 1e-6 * diag) return false;
    }
    return true;
}

// ---------------------------------------------------------------- спираль и винтовая линия

Result<HelixSize> helixSize(const HelixParams& p) {
    using R = Result<HelixSize>;
    auto finitePositive = [](double v) { return std::isfinite(v) && v > 0.0; };
    HelixSize s;
    switch (p.definition) {
        case HelixDefinition::PitchTurns:
        case HelixDefinition::Spiral:
            if (!finitePositive(p.pitch)) return R::failure(ErrorCode::InvalidInput, "pitch must be greater than 0, got " + num(p.pitch));
            if (!finitePositive(p.turns)) return R::failure(ErrorCode::InvalidInput, "number of turns must be greater than 0, got " + num(p.turns));
            s.pitch = p.pitch;
            s.turns = p.turns;
            s.height = p.definition == HelixDefinition::Spiral ? 0.0 : p.pitch * p.turns;
            break;
        case HelixDefinition::HeightPitch:
            if (!finitePositive(p.height)) return R::failure(ErrorCode::InvalidInput, "height must be greater than 0, got " + num(p.height));
            if (!finitePositive(p.pitch)) return R::failure(ErrorCode::InvalidInput, "pitch must be greater than 0, got " + num(p.pitch));
            s.pitch = p.pitch;
            s.height = p.height;
            s.turns = p.height / p.pitch;
            break;
        case HelixDefinition::HeightTurns:
            if (!finitePositive(p.height)) return R::failure(ErrorCode::InvalidInput, "height must be greater than 0, got " + num(p.height));
            if (!finitePositive(p.turns)) return R::failure(ErrorCode::InvalidInput, "number of turns must be greater than 0, got " + num(p.turns));
            s.height = p.height;
            s.turns = p.turns;
            s.pitch = p.height / p.turns;
            break;
    }
    if (s.turns > kMaxHelixTurns)
        return R::failure(ErrorCode::InvalidInput, "number of turns " + num(s.turns) + " exceeds the limit " + num(kMaxHelixTurns));
    return s;
}

namespace {

// Спираль Архимеда r = r0 + b*theta в плоскости XY системы frame: сплайн Эрмита по точкам,
// 90 отрезков на виток (погрешность порядка 1e-8 радиуса).
Result<TopoDS_Edge> spiralEdge(const HelixParams& p, const HelixSize& size) {
    using R = Result<TopoDS_Edge>;
    if (!std::isfinite(p.radius) || p.radius < 0.0)
        return R::failure(ErrorCode::InvalidInput, "spiral start radius must be >= 0, got " + num(p.radius));
    const double total = kTwoPi * size.turns;
    const int steps = std::max(8, static_cast<int>(std::ceil(90.0 * size.turns)));
    const double b = size.pitch / kTwoPi;
    const double s = p.leftHand ? -1.0 : 1.0;
    const gp_Pnt o = p.frame.Location();
    const gp_Vec x(p.frame.XDirection()), y(p.frame.YDirection());
    auto at = [&](double theta, gp_Pnt& pt, gp_Vec& tan) {
        const double radius = p.radius + b * theta;
        const double phi = p.startAngle + s * theta;
        const gp_Vec e(x * std::cos(phi) + y * std::sin(phi));
        const gp_Vec n(x * (-std::sin(phi)) + y * std::cos(phi));
        pt = o.Translated(e * radius);
        tan = e * b + n * (radius * s);
    };
    occ::handle<NCollection_HArray1<gp_Pnt>> pts = new NCollection_HArray1<gp_Pnt>(1, steps + 1);
    NCollection_Array1<gp_Vec> tangents(1, steps + 1);
    occ::handle<NCollection_HArray1<bool>> flags = new NCollection_HArray1<bool>(1, steps + 1);
    for (int i = 0; i <= steps; ++i) {
        const double theta = p.reversed ? total * (steps - i) / steps : total * i / steps;
        gp_Pnt pt;
        gp_Vec tan;
        at(theta, pt, tan);
        if (p.reversed) tan.Reverse();
        if (tan.Magnitude() < 1e-12) return R::failure(ErrorCode::InvalidInput, "spiral degenerates at its start: radius and pitch are 0");
        pts->SetValue(i + 1, pt);
        tangents.SetValue(i + 1, tan);
        flags->SetValue(i + 1, true);
    }
    try {
        GeomAPI_Interpolate interp(pts, false, 1e-9);
        interp.Load(tangents, flags, true);
        interp.Perform();
        if (!interp.IsDone()) return R::failure(ErrorCode::OperationFailed, "the spiral interpolation failed");
        return BRepBuilderAPI_MakeEdge(interp.Curve()).Edge();
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("spiral", e.what()));
    }
}

}  // namespace

Result<TopoDS_Edge> helixEdge(const HelixParams& p) {
    using R = Result<TopoDS_Edge>;
    auto size = helixSize(p);
    if (!size) return R::failure(size.error().code, size.error().message);
    if (!std::isfinite(p.startAngle) || !std::isfinite(p.taperAngle))
        return R::failure(ErrorCode::InvalidInput, "angles must be finite numbers");
    if (p.definition == HelixDefinition::Spiral) return spiralEdge(p, size.value());
    if (!std::isfinite(p.radius) || !(p.radius > 0.0))
        return R::failure(ErrorCode::InvalidInput, "helix radius must be greater than 0, got " + num(p.radius));
    if (std::abs(p.taperAngle) >= 80.0 * M_PI / 180.0)
        return R::failure(ErrorCode::InvalidInput, "taper angle must be within (-80, 80) degrees");
    const double alpha = p.taperAngle;
    const double endRadius = p.radius + size.value().height * std::tan(alpha);
    if (!(endRadius > 1e-6 * p.radius))
        return R::failure(ErrorCode::InvalidInput, "the cone of the helix closes before the end: the radius reaches " + num(endRadius) + " mm");
    try {
        occ::handle<Geom_Surface> surface;
        if (std::abs(alpha) < 1e-12) {
            surface = new Geom_CylindricalSurface(p.frame, p.radius);
        } else {
            surface = new Geom_ConicalSurface(p.frame, alpha, p.radius);
        }
        // Параметры поверхности (u, v): цилиндр v = z; конус z = v cos(alpha). Шаг p вдоль оси за виток.
        const double du = p.leftHand ? -1.0 : 1.0;
        const double dv = size.value().pitch / (kTwoPi * std::cos(alpha));
        const double norm = std::sqrt(1.0 + dv * dv);
        occ::handle<Geom2d_Line> line = new Geom2d_Line(gp_Pnt2d(p.startAngle, 0.0), gp_Dir2d(du, dv));
        const double tEnd = kTwoPi * size.value().turns * norm;
        occ::handle<Geom2d_TrimmedCurve> seg = new Geom2d_TrimmedCurve(line, 0.0, tEnd);
        TopoDS_Edge onSurface = BRepBuilderAPI_MakeEdge(seg, surface, 0.0, tEnd);
        if (onSurface.IsNull()) return R::failure(ErrorCode::OperationFailed, "the helix edge could not be built");
        const int maxSegments = std::max(100, static_cast<int>(std::ceil(size.value().turns)) * 40 + 100);
        if (!BRepLib::BuildCurves3d(onSurface, 1e-7, GeomAbs_C1, 14, maxSegments))
            return R::failure(ErrorCode::OperationFailed, "the 3D curve of the helix could not be approximated");
        double first = 0.0, last = 0.0;
        occ::handle<Geom_Curve> curve = BRep_Tool::Curve(onSurface, first, last);
        if (curve.IsNull()) return R::failure(ErrorCode::OperationFailed, "the helix has no 3D curve");
        // Чистое ребро: только трёхмерная кривая (без pcurve на поверхности-основе).
        TopoDS_Edge clean = BRepBuilderAPI_MakeEdge(curve, first, last);
        if (clean.IsNull()) return R::failure(ErrorCode::OperationFailed, "the helix edge could not be built");
        return p.reversed ? TopoDS::Edge(clean.Reversed()) : clean;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("helix", e.what()));
    }
}

// ---------------------------------------------------------------- кривая через точки

Result<TopoDS_Edge> curveThroughPoints(const std::vector<gp_Pnt>& points, bool closed) {
    using R = Result<TopoDS_Edge>;
    const std::size_t minPoints = closed ? 3 : 2;
    if (points.size() < minPoints)
        return R::failure(ErrorCode::InvalidInput, std::string("a ") + (closed ? "closed " : "") + "curve needs at least " +
                                                       std::to_string(minPoints) + " points, got " + std::to_string(points.size()));
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (!std::isfinite(points[i].X()) || !std::isfinite(points[i].Y()) || !std::isfinite(points[i].Z()))
            return R::failure(ErrorCode::InvalidInput, "point " + std::to_string(i + 1) + " is not a finite number");
    }
    constexpr double kCoincident = 1e-7;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        if (points[i].Distance(points[i + 1]) < kCoincident)
            return R::failure(ErrorCode::InvalidInput, "points " + std::to_string(i + 1) + " and " + std::to_string(i + 2) + " coincide");
    }
    if (closed && points.front().Distance(points.back()) < kCoincident)
        return R::failure(ErrorCode::InvalidInput, "closed curve: the last point repeats the first, remove it");
    try {
        occ::handle<NCollection_HArray1<gp_Pnt>> pts = new NCollection_HArray1<gp_Pnt>(1, static_cast<int>(points.size()));
        for (std::size_t i = 0; i < points.size(); ++i) pts->SetValue(static_cast<int>(i) + 1, points[i]);
        GeomAPI_Interpolate interp(pts, closed, kCoincident * 0.5);
        interp.Perform();
        if (!interp.IsDone()) return R::failure(ErrorCode::OperationFailed, "the interpolation through the points failed");
        return BRepBuilderAPI_MakeEdge(interp.Curve()).Edge();
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("curve through points", e.what()));
    }
}

// ---------------------------------------------------------------- проекция

TopoDS_Face planeFace(const gp_Pln& plane, const gp_Pnt& origin, double half) {
    gp_Ax3 ax = plane.Position();
    const gp_Vec toPlane(origin, plane.Location());
    const gp_Vec n(ax.Direction());
    ax.SetLocation(origin.Translated(n * toPlane.Dot(n)));
    return BRepBuilderAPI_MakeFace(gp_Pln(ax), -half, half, -half, half);
}

Result<TopoDS_Shape> projectCurve(const TopoDS_Shape& source, const TopoDS_Shape& target, const ProjectionDirection& direction,
                                  double tolerance) {
    using R = Result<TopoDS_Shape>;
    if (source.IsNull()) return R::failure(ErrorCode::InvalidInput, "nothing to project");
    if (target.IsNull() || !TopExp_Explorer(target, TopAbs_FACE).More())
        return R::failure(ErrorCode::InvalidInput, "projection needs at least one face to project onto");
    const auto wires = curveWires(source);
    if (wires.empty()) return R::failure(ErrorCode::InvalidInput, "the curve to project has no edges");
    std::vector<TopoDS_Edge> result;
    try {
        for (const TopoDS_Wire& w : wires) {
            if (direction.along) {
                BRepProj_Projection proj(w, target, *direction.along);
                if (!proj.IsDone()) continue;
                for (TopExp_Explorer ex(proj.Shape(), TopAbs_EDGE); ex.More(); ex.Next()) result.push_back(TopoDS::Edge(ex.Current()));
            } else {
                BRepOffsetAPI_NormalProjection np(target);
                np.Add(w);
                np.SetParams(1e-6, 1e-6, GeomAbs_C1, 14, 16);
                np.Build();
                if (!np.IsDone()) continue;
                for (TopExp_Explorer ex(np.Projection(), TopAbs_EDGE); ex.More(); ex.Next()) result.push_back(TopoDS::Edge(ex.Current()));
            }
        }
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("projection", e.what()));
    }
    if (result.empty()) return R::failure(ErrorCode::InvalidInput, "the curve does not project onto the faces");
    return connectEdges(result, tolerance);
}

// ---------------------------------------------------------------- пересечение

namespace {

Result<TopoDS_Shape> sectionEdges(BRepAlgoAPI_Section& section, double tolerance, const char* what) {
    using R = Result<TopoDS_Shape>;
    if (!section.IsDone()) return R::failure(ErrorCode::OperationFailed, std::string(what) + ": the section failed");
    std::vector<TopoDS_Edge> edges;
    for (TopExp_Explorer ex(section.Shape(), TopAbs_EDGE); ex.More(); ex.Next()) edges.push_back(TopoDS::Edge(ex.Current()));
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, std::string(what) + ": there is no intersection");
    return connectEdges(edges, tolerance);
}

}  // namespace

Result<TopoDS_Shape> intersectFaces(const TopoDS_Shape& a, const TopoDS_Shape& b, double tolerance) {
    using R = Result<TopoDS_Shape>;
    if (a.IsNull() || b.IsNull()) return R::failure(ErrorCode::InvalidInput, "intersection needs two faces");
    try {
        BRepAlgoAPI_Section section(a, b, false);
        section.ComputePCurveOn1(true);
        section.ComputePCurveOn2(true);
        section.Approximation(true);
        section.Build();
        return sectionEdges(section, tolerance, "faces");
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("intersection", e.what()));
    }
}

Result<TopoDS_Shape> intersectBodyPlane(const TopoDS_Shape& body, const gp_Pln& plane, double tolerance) {
    using R = Result<TopoDS_Shape>;
    if (body.IsNull()) return R::failure(ErrorCode::InvalidInput, "intersection needs a body");
    try {
        BRepAlgoAPI_Section section(body, plane, false);
        section.Approximation(true);
        section.Build();
        return sectionEdges(section, tolerance, "plane and body");
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("intersection", e.what()));
    }
}

// ---------------------------------------------------------------- составная кривая

Result<TopoDS_Shape> compositeCurve(const std::vector<TopoDS_Edge>& edges, double tolerance) {
    using R = Result<TopoDS_Shape>;
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, "composite curve has no edges");
    if (!(tolerance > 0.0) || !std::isfinite(tolerance)) return R::failure(ErrorCode::InvalidInput, "tolerance must be greater than 0");
    // Степени узлов: больше двух рёбер в узле — ветвление.
    std::vector<gp_Pnt> nodes;
    std::vector<int> degree;
    auto node = [&](const gp_Pnt& pt) {
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].Distance(pt) <= tolerance) return i;
        nodes.push_back(pt);
        degree.push_back(0);
        return nodes.size() - 1;
    };
    std::vector<TopoDS_Edge> usable;
    for (const auto& e : edges) {
        if (e.IsNull() || BRep_Tool::Degenerated(e)) continue;
        TopoDS_Vertex a, b;
        TopExp::Vertices(e, a, b);
        if (a.IsNull() || b.IsNull()) return R::failure(ErrorCode::InvalidInput, "an edge of the composite curve has no end vertices");
        ++degree[node(BRep_Tool::Pnt(a))];
        ++degree[node(BRep_Tool::Pnt(b))];
        usable.push_back(e);
    }
    if (usable.empty()) return R::failure(ErrorCode::InvalidInput, "composite curve has no edges");
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (degree[i] > 2)
            return R::failure(ErrorCode::InvalidInput, "composite curve branches: more than two edges meet at (" + num(nodes[i].X()) + ", " +
                                                           num(nodes[i].Y()) + ", " + num(nodes[i].Z()) + ")");
    auto joined = connectEdges(usable, tolerance);
    if (!joined) return joined;
    const auto wires = curveWires(joined.value());
    if (wires.size() == 1) return joined;
    // Разрыв: наименьшее расстояние между концами разных цепочек.
    double gap = std::numeric_limits<double>::infinity();
    std::vector<std::pair<gp_Pnt, gp_Pnt>> ends;
    for (const auto& w : wires) {
        gp_Pnt a, b;
        if (wireEnds(w, a, b)) ends.emplace_back(a, b);
    }
    for (std::size_t i = 0; i < ends.size(); ++i)
        for (std::size_t j = i + 1; j < ends.size(); ++j)
            for (const gp_Pnt& p : {ends[i].first, ends[i].second})
                for (const gp_Pnt& q : {ends[j].first, ends[j].second}) gap = std::min(gap, p.Distance(q));
    return R::failure(ErrorCode::InvalidInput, "composite curve is not connected: " + std::to_string(wires.size()) +
                                                   " separate chains, the smallest gap is " + num(gap) + " mm (tolerance " + num(tolerance) +
                                                   " mm)");
}

// ---------------------------------------------------------------- линия разделения грани

namespace {

// Точки ребра внутри грани: на поверхности в пределах tolerance и внутри её границы.
bool edgeOnFace(const TopoDS_Edge& edge, const TopoDS_Face& face, double tolerance) {
    BRepAdaptor_Curve c(edge);
    occ::handle<Geom_Surface> surface = BRep_Tool::Surface(face);
    constexpr int kSamples = 7;
    for (int i = 0; i <= kSamples; ++i) {
        const double t = c.FirstParameter() + (c.LastParameter() - c.FirstParameter()) * i / kSamples;
        const gp_Pnt p = c.Value(t);
        GeomAPI_ProjectPointOnSurf proj(p, surface);
        if (proj.NbPoints() == 0 || proj.LowerDistance() > tolerance) return false;
        double u = 0.0, v = 0.0;
        proj.LowerDistanceParameters(u, v);
        BRepClass_FaceClassifier cl(face, gp_Pnt2d(u, v), std::max(tolerance, 1e-6));
        if (cl.State() == TopAbs_OUT) return false;
    }
    return true;
}

}  // namespace

Result<FeatureResult> splitFacesByCurve(const TopoDS_Shape& body, const std::vector<TopoDS_Face>& faces, const TopoDS_Shape& curve,
                                        double tolerance) {
    using R = Result<FeatureResult>;
    if (body.IsNull()) return R::failure(ErrorCode::InvalidInput, "split line needs a body");
    if (faces.empty()) return R::failure(ErrorCode::InvalidInput, "split line needs at least one face");
    if (curve.IsNull() || !TopExp_Explorer(curve, TopAbs_EDGE).More()) return R::failure(ErrorCode::InvalidInput, "split line needs a curve");
    try {
        ShapeMap bodyFaces;
        TopExp::MapShapes(body, TopAbs_FACE, bodyFaces);
        BRepFeat_SplitShape split(body);
        const auto edges = curveEdges(curve);
        int added = 0;
        std::vector<TopoDS_Face> splitFaces;
        for (const TopoDS_Face& face : faces) {
            if (!bodyFaces.Contains(face)) return R::failure(ErrorCode::InvalidInput, "a face to split does not belong to the body");
            int onThisFace = 0;
            for (const TopoDS_Edge& e : edges) {
                if (!edgeOnFace(e, face, tolerance)) continue;
                // Копия ребра: pcurve на грани и допуск вершин не должны менять кривую узла.
                TopoDS_Edge copy = TopoDS::Edge(BRepBuilderAPI_Copy(e).Shape());
                BRep_Builder bb;
                for (TopExp_Explorer vx(copy, TopAbs_VERTEX); vx.More(); vx.Next())
                    bb.UpdateVertex(TopoDS::Vertex(vx.Current()), std::max(tolerance, BRep_Tool::Tolerance(TopoDS::Vertex(vx.Current()))));
                double f = 0.0, l = 0.0;
                if (BRep_Tool::CurveOnSurface(copy, face, f, l).IsNull()) {
                    ShapeFix_Edge fix;
                    fix.FixAddPCurve(copy, face, false, tolerance);
                    if (BRep_Tool::CurveOnSurface(copy, face, f, l).IsNull())
                        return R::failure(ErrorCode::OperationFailed, "the curve has no representation on the face to split");
                }
                split.Add(copy, face);
                ++onThisFace;
            }
            if (onThisFace > 0) {
                ++added;
                splitFaces.push_back(face);
            }
        }
        if (added == 0) return R::failure(ErrorCode::InvalidInput, "the curve does not lie on any of the selected faces (tolerance " + num(tolerance) + " mm)");
        split.Build();
        if (!split.IsDone()) return R::failure(ErrorCode::OperationFailed, "the faces could not be split by the curve");
        FeatureResult out;
        out.shape = split.Shape();
        if (std::string p = checkSolidResult(out.shape); !p.empty()) return R::failure(ErrorCode::OperationFailed, "split line: " + p);
        out.history = algoHistory(body, split);
        ShapeMap resultFaces;
        TopExp::MapShapes(out.shape, TopAbs_FACE, resultFaces);
        if (resultFaces.Extent() <= bodyFaces.Extent())
            return R::failure(ErrorCode::InvalidInput, "the curve does not divide the face: it must cross it from edge to edge or close inside it");
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("split line", e.what()));
    }
}

// ---------------------------------------------------------------- кривая по уравнению

// Подгонка сплайна растёт быстрее квадрата числа точек (1024 отрезка — секунды, 4096 — минуты),
// поэтому уточнение останавливается на 1024 отрезках.
constexpr int kMaxFitSegments = 1024;

Result<EquationCurveResult> equationCurve(const CurveFunction& function, const EquationCurveParams& params) {
    using R = Result<EquationCurveResult>;
    if (!std::isfinite(params.tMin) || !std::isfinite(params.tMax) || !(params.tMax > params.tMin))
        return R::failure(ErrorCode::InvalidInput, "t range must satisfy tMin < tMax, got [" + num(params.tMin) + ", " + num(params.tMax) + "]");
    if (!(params.tolerance > 0.0) || !std::isfinite(params.tolerance))
        return R::failure(ErrorCode::InvalidInput, "deviation tolerance must be greater than 0");
    if (params.samples < 4 || params.samples > 1024)
        return R::failure(ErrorCode::InvalidInput, "number of segments must be between 4 and 1024, got " + std::to_string(params.samples));
    auto eval = [&](double t) -> Result<gp_Pnt> {
        auto p = function(t);
        if (!p) return Result<gp_Pnt>::failure(p.error().code, "t = " + num(t) + ": " + p.error().message);
        const gp_Pnt& q = p.value();
        if (!std::isfinite(q.X()) || !std::isfinite(q.Y()) || !std::isfinite(q.Z()))
            return Result<gp_Pnt>::failure(ErrorCode::InvalidInput, "t = " + num(t) + ": the equation gives a value that is not finite");
        return q;
    };
    try {
        double best = std::numeric_limits<double>::infinity();
        int n = params.samples;
        for (;;) {
            NCollection_Array1<gp_Pnt> pts(1, n + 1);
            for (int i = 0; i <= n; ++i) {
                auto p = eval(params.tMin + (params.tMax - params.tMin) * i / n);
                if (!p) return R::failure(p.error().code, p.error().message);
                pts.SetValue(i + 1, p.value());
            }
            if (params.closed) {
                if (pts.First().Distance(pts.Last()) > params.tolerance)
                    return R::failure(ErrorCode::InvalidInput, "closed curve: P(tMin) and P(tMax) are " + num(pts.First().Distance(pts.Last())) +
                                                                   " mm apart, more than the tolerance");
                pts.SetValue(n + 1, pts.First());
            }
            // Кубический сплайн через точки: интерполяция линейна по числу точек (подгонка
            // GeomAPI_PointsToBSpline на тысяче точек занимает минуты).
            const int count = params.closed ? n : n + 1;
            occ::handle<NCollection_HArray1<gp_Pnt>> through = new NCollection_HArray1<gp_Pnt>(1, count);
            for (int i = 1; i <= count; ++i) through->SetValue(i, pts.Value(i));
            GeomAPI_Interpolate fit(through, params.closed, std::max(1e-9, params.tolerance * 1e-3));
            fit.Perform();
            if (!fit.IsDone() || fit.Curve().IsNull()) return R::failure(ErrorCode::OperationFailed, "the spline through the equation points failed");
            const occ::handle<Geom_BSplineCurve> curve = fit.Curve();
            // Отклонение: аналитические точки между узлами (четверти и середина отрезка).
            // Параметры сплайна приближённо известны (хордовая параметризация), поэтому точка
            // ищется локально от догадки; глобальная проекция по сотням полюсов — запасной путь.
            std::vector<double> chord(n + 1, 0.0);
            for (int i = 1; i <= n; ++i) chord[i] = chord[i - 1] + pts.Value(i).Distance(pts.Value(i + 1));
            const double u0 = curve->FirstParameter(), u1 = curve->LastParameter();
            const double total = std::max(chord[n], 1e-300);
            GeomAdaptor_Curve adaptor(curve);
            double dev = 0.0;
            for (int i = 0; i < n && dev <= params.tolerance; ++i) {
                for (int q = 1; q <= 3 && dev <= params.tolerance; ++q) {
                    auto p = eval(params.tMin + (params.tMax - params.tMin) * (i + q * 0.25) / n);
                    if (!p) return R::failure(p.error().code, p.error().message);
                    const double guess = u0 + (u1 - u0) * (chord[i] + (chord[i + 1] - chord[i]) * q * 0.25) / total;
                    double d = std::numeric_limits<double>::infinity();
                    Extrema_LocateExtPC loc(p.value(), adaptor, std::clamp(guess, u0, u1), u0, u1, 1e-10);
                    if (loc.IsDone()) d = std::sqrt(loc.SquareDistance());
                    if (!loc.IsDone() || d > params.tolerance) {
                        GeomAPI_ProjectPointOnCurve proj(p.value(), curve);
                        if (proj.NbPoints() > 0) d = std::min(d, proj.LowerDistance());
                    }
                    dev = std::max(dev, d);
                }
            }
            best = std::min(best, dev);
            if (dev <= params.tolerance) {
                EquationCurveResult out;
                out.edge = BRepBuilderAPI_MakeEdge(curve).Edge();
                out.deviation = dev;
                out.samples = n;
                return out;
            }
            if (n >= kMaxFitSegments)
                return R::failure(ErrorCode::InvalidInput, "the equation curve cannot be approximated within " + num(params.tolerance) +
                                                               " mm: the best deviation is " + num(best) + " mm");
            n = std::min(kMaxFitSegments, n * 2);
        }
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("equation curve", e.what()));
    }
}

}  // namespace bendcore::modeling
