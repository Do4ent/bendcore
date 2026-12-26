// Скругление, фаска, оболочка, уклон граней (docs/modeling/FEATURES.md, разделы 5, 7).

#include "dress_up_internal.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepOffset_MakeOffset.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <NCollection_Array1.hxx>
#include <gp_Pnt2d.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepOffsetAPI_DraftAngle.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <ChFiDS_ErrorStatus.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <TopoDS.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <optional>
#include <functional>
#include <sstream>

namespace bendcore::modeling {

using namespace detail;

namespace {

const char* stripeStatusName(ChFiDS_ErrorStatus s) {
    switch (s) {
        case ChFiDS_Ok: return "Ok";
        case ChFiDS_Error: return "Error";
        case ChFiDS_WalkingFailure: return "WalkingFailure";
        case ChFiDS_StartsolFailure: return "StartsolFailure";
        case ChFiDS_TwistedSurface: return "TwistedSurface";
    }
    return "Unknown";
}

// Проверка списка рёбер: каждое — ребро target. Возвращает рёбра как TopoDS_Edge.
Result<std::vector<TopoDS_Edge>> targetEdges(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& edges) {
    if (edges.empty()) return Error{ErrorCode::InvalidInput, "no edges given"};
    ShapeMap m;
    TopExp::MapShapes(target, TopAbs_EDGE, m);
    std::vector<TopoDS_Edge> out;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        if (edges[i].IsNull() || edges[i].ShapeType() != TopAbs_EDGE)
            return Error{ErrorCode::InvalidInput, "item #" + std::to_string(i) + " is not an edge"};
        if (!m.Contains(edges[i]))
            return Error{ErrorCode::InvalidInput, "edge #" + std::to_string(i) + " does not belong to the target body"};
        out.push_back(TopoDS::Edge(edges[i]));
    }
    return out;
}

std::size_t inputIndex(const std::vector<TopoDS_Edge>& edges, const TopoDS_Shape& e) {
    for (std::size_t i = 0; i < edges.size(); ++i)
        if (edges[i].IsSame(e)) return i;
    return edges.size();
}

// Скругление; при неудаче — причина и (если известны) индексы неудачных рёбер.
struct FilletAttempt {
    TopoDS_Shape shape;
    History history;
    std::string failure;
    std::vector<EdgeFailure> faulty;
};

// Настройка контуров построителя после Add(e) для всех рёбер; непустая строка — отказ.
using ContourSetup = std::function<std::string(BRepFilletAPI_MakeFillet&)>;

FilletAttempt tryFillet(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& edges, double radius,
                        const ContourSetup& setup = {}) {
    FilletAttempt a;
    try {
        BRepFilletAPI_MakeFillet mk(target);
        for (const auto& e : edges) {
            if (setup) mk.Add(e);
            else mk.Add(radius, e);
        }
        if (setup) {
            a.failure = setup(mk);
            if (!a.failure.empty()) return a;
        }
        try {
            mk.Build();
        } catch (const Standard_Failure& e) {
            a.failure = occtMessage("BRepFilletAPI_MakeFillet::Build", e.what());
        }
        if (a.failure.empty() && !mk.IsDone()) a.failure = "BRepFilletAPI_MakeFillet failed";
        if (!a.failure.empty()) {
            for (int i = 1; i <= mk.NbFaultyContours(); ++i) {
                const int ic = mk.FaultyContour(i);
                const std::string reason = std::string("contour status ") + stripeStatusName(mk.StripeStatus(ic));
                for (int j = 1; j <= mk.NbEdges(ic); ++j) {
                    const std::size_t idx = inputIndex(edges, mk.Edge(ic, j));
                    if (idx < edges.size()) a.faulty.push_back({idx, edges[idx], reason});
                }
            }
            return a;
        }
        if (std::string p = checkSolidResult(mk.Shape()); !p.empty()) {
            a.failure = "fillet result rejected: " + p;
            return a;
        }
        a.shape = mk.Shape();
        a.history = algoHistory(target, mk);
    } catch (const Standard_Failure& e) {
        a.failure = occtMessage("fillet", e.what());
    }
    return a;
}

std::string failureText(const std::string& head, const std::vector<EdgeFailure>& faulty) {
    std::ostringstream msg;
    msg << head;
    if (!faulty.empty()) {
        msg << "; failed edges:";
        for (const auto& f : faulty) msg << " #" << f.index << " (" << f.reason << ")";
    }
    return msg.str();
}

}  // namespace

Result<std::vector<EdgeFailure>> filletFailures(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& edges,
                                                double radius) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (!(std::isfinite(radius) && radius > 0.0)) return Error{ErrorCode::InvalidInput, "fillet radius must be > 0"};
    auto list = targetEdges(target, edges);
    if (!list) return list.error();
    std::vector<EdgeFailure> out;
    for (std::size_t i = 0; i < list.value().size(); ++i) {
        FilletAttempt a = tryFillet(target, {list.value()[i]}, radius);
        if (!a.failure.empty()) out.push_back({i, list.value()[i], a.failure});
    }
    if (out.empty()) {
        FilletAttempt all = tryFillet(target, list.value(), radius);
        if (!all.failure.empty()) {
            if (all.faulty.empty())
                for (std::size_t i = 0; i < list.value().size(); ++i)
                    out.push_back({i, list.value()[i], "fails only together with the other edges: " + all.failure});
            else
                out = all.faulty;
        }
    }
    return out;
}

Result<FeatureResult> fillet(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& edges, double radius) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (!(std::isfinite(radius) && radius > 0.0)) return Error{ErrorCode::InvalidInput, "fillet radius must be > 0"};
    auto list = targetEdges(target, edges);
    if (!list) return list.error();
    FilletAttempt a = tryFillet(target, list.value(), radius);
    if (a.failure.empty()) {
        FeatureResult out;
        out.shape = a.shape;
        out.history = a.history;
        return out;
    }
    std::vector<EdgeFailure> faulty = a.faulty;
    if (faulty.empty()) {
        auto diag = filletFailures(target, edges, radius);
        if (diag) faulty = diag.value();
    }
    return Error{ErrorCode::OperationFailed, failureText("fillet radius " + std::to_string(radius) + " failed: " + a.failure,
                                                         faulty)};
}

Result<FeatureResult> chamfer(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& edges,
                              const ChamferParams& p) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    auto list = targetEdges(target, edges);
    if (!list) return list.error();
    auto positive = [](double v) { return std::isfinite(v) && v > 0.0; };
    if (!positive(p.distance)) return Error{ErrorCode::InvalidInput, "chamfer distance must be > 0"};
    if (p.type == ChamferType::TwoDistances && !positive(p.distance2))
        return Error{ErrorCode::InvalidInput, "second chamfer distance must be > 0"};
    if (p.type == ChamferType::DistanceAngle && !(std::isfinite(p.angle) && p.angle > 0.0 && p.angle < M_PI / 2))
        return Error{ErrorCode::InvalidInput, "chamfer angle must be in (0, pi/2)"};

    try {
        NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher> edgeFaces;
        TopExp::MapShapesAndAncestors(target, TopAbs_EDGE, TopAbs_FACE, edgeFaces);
        FeatureResult out;
        BRepFilletAPI_MakeChamfer mk(target);
        for (std::size_t i = 0; i < list.value().size(); ++i) {
            const TopoDS_Edge& e = list.value()[i];
            if (p.type == ChamferType::EqualDistance) {
                mk.Add(p.distance, e);
                continue;
            }
            const auto& faces = edgeFaces.FindFromKey(e);
            if (faces.IsEmpty()) return Error{ErrorCode::InvalidInput, "edge #" + std::to_string(i) + " has no faces"};
            TopoDS_Face ref;
            if (!p.referenceFace.IsNull()) {
                for (const auto& f : faces)
                    if (f.IsSame(p.referenceFace)) ref = TopoDS::Face(f);
                if (ref.IsNull())
                    return Error{ErrorCode::InvalidInput,
                                 "reference face is not adjacent to edge #" + std::to_string(i)};
            } else {
                ref = TopoDS::Face(faces.First());
                out.warnings.push_back("edge #" + std::to_string(i) + ": reference face chosen automatically");
            }
            if (p.flip) {
                TopoDS_Face other;
                for (const auto& f : faces)
                    if (!f.IsSame(ref)) { other = TopoDS::Face(f); break; }
                if (other.IsNull())
                    return Error{ErrorCode::InvalidInput,
                                 "chamfer flip: edge #" + std::to_string(i) + " has no second face"};
                ref = other;
            }
            if (p.type == ChamferType::TwoDistances) mk.Add(p.distance, p.distance2, e, ref);
            else mk.AddDA(p.distance, p.angle, e, ref);
        }
        try {
            mk.Build();
        } catch (const Standard_Failure& e) {
            return Error{ErrorCode::OperationFailed, occtMessage("BRepFilletAPI_MakeChamfer::Build", e.what())};
        }
        if (!mk.IsDone()) return Error{ErrorCode::OperationFailed, "BRepFilletAPI_MakeChamfer failed (distance too large?)"};
        if (std::string pr = checkSolidResult(mk.Shape()); !pr.empty())
            return Error{ErrorCode::OperationFailed, "chamfer result rejected: " + pr};
        out.shape = mk.Shape();
        out.history = algoHistory(target, mk);
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("chamfer", e.what())};
    }
}

Result<FeatureResult> shell(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& removedFaces, double thickness,
                            ShellDirection direction) {
    if (std::string e = checkSolidInput(body, "body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (!(std::isfinite(thickness) && thickness > 0.0)) return Error{ErrorCode::InvalidInput, "shell thickness must be > 0"};
    ShapeMap faces;
    TopExp::MapShapes(body, TopAbs_FACE, faces);
    ShapeList closing;
    for (std::size_t i = 0; i < removedFaces.size(); ++i) {
        if (removedFaces[i].IsNull() || removedFaces[i].ShapeType() != TopAbs_FACE || !faces.Contains(removedFaces[i]))
            return Error{ErrorCode::InvalidInput, "removed face #" + std::to_string(i) + " is not a face of the body"};
        closing.Append(removedFaces[i]);
    }
    try {
        const double offset = direction == ShellDirection::Inward ? -thickness : thickness;
        BRepOffsetAPI_MakeThickSolid mk;
        mk.MakeThickSolidByJoin(body, closing, offset, 1e-6, BRepOffset_Skin, false, false, GeomAbs_Intersection);
        if (!mk.IsDone()) return Error{ErrorCode::OperationFailed, "BRepOffsetAPI_MakeThickSolid failed (thickness too large?)"};
        if (std::string pr = checkSolidResult(mk.Shape()); !pr.empty())
            return Error{ErrorCode::OperationFailed, "shell result rejected: " + pr};
        const double v0 = volumeOf(body), v1 = volumeOf(mk.Shape());
        if (direction == ShellDirection::Inward && !(v1 < v0))
            return Error{ErrorCode::OperationFailed, "inward shell did not reduce the volume"};
        FeatureResult out;
        out.shape = mk.Shape();
        out.history = algoHistory(body, mk);
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("shell", e.what())};
    }
}

Result<FeatureResult> draftFaces(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& faces,
                                 const gp_Dir& pullDirection, double angle, const gp_Ax3& neutralPlane) {
    if (std::string e = checkSolidInput(body, "body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (!(std::isfinite(angle) && angle != 0.0 && std::abs(angle) < M_PI / 2))
        return Error{ErrorCode::InvalidInput, "draft angle must be non-zero and in (-pi/2, pi/2)"};
    if (faces.empty()) return Error{ErrorCode::InvalidInput, "no faces given"};
    ShapeMap all;
    TopExp::MapShapes(body, TopAbs_FACE, all);
    try {
        BRepOffsetAPI_DraftAngle da(body);
        const gp_Pln neutral(neutralPlane);
        for (std::size_t i = 0; i < faces.size(); ++i) {
            if (faces[i].IsNull() || faces[i].ShapeType() != TopAbs_FACE || !all.Contains(faces[i]))
                return Error{ErrorCode::InvalidInput, "draft face #" + std::to_string(i) + " is not a face of the body"};
            // Ориентация грани берётся из тела: внешняя нормаль определяет сторону наклона.
            TopoDS_Face f;
            for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next())
                if (ex.Current().IsSame(faces[i])) { f = TopoDS::Face(ex.Current()); break; }
            da.Add(f, pullDirection, angle, neutral);
            if (!da.AddDone())
                return Error{ErrorCode::OperationFailed, "draft cannot be applied to face #" + std::to_string(i)};
        }
        da.Build();
        if (!da.IsDone()) return Error{ErrorCode::OperationFailed, "BRepOffsetAPI_DraftAngle failed"};
        if (std::string pr = checkSolidResult(da.Shape()); !pr.empty())
            return Error{ErrorCode::OperationFailed, "draft result rejected: " + pr};
        FeatureResult out;
        out.shape = da.Shape();
        out.history = algoHistory(body, da);
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("draftFaces", e.what())};
    }
}


// ---------------------------------------------------------------- уровень 2: выбор рёбер

namespace {

// Направление ребра e из вершины v (касательная в вершине, в сторону ребра).
std::optional<gp_Dir> outgoingTangent(const TopoDS_Edge& e, const TopoDS_Vertex& v) {
    if (BRep_Tool::Degenerated(e)) return std::nullopt;
    BRepAdaptor_Curve c(e);
    const double u = BRep_Tool::Parameter(v, e);
    gp_Pnt p;
    gp_Vec d;
    c.D1(u, p, d);
    if (d.Magnitude() < 1e-12) return std::nullopt;
    const bool atFirst = std::abs(u - c.FirstParameter()) <= std::abs(u - c.LastParameter());
    return gp_Dir(atFirst ? d : d.Reversed());
}

using EdgeFaceMap = NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher>;

// Острое ребро: две разные грани, не шов, грани стыкуются не гладко.
bool sharpEdge(const TopoDS_Edge& e, const EdgeFaceMap& ef) {
    if (BRep_Tool::Degenerated(e) || !ef.Contains(e)) return false;
    const ShapeList& faces = ef.FindFromKey(e);
    ShapeMap distinct;
    for (const auto& f : faces) distinct.Add(f);
    if (distinct.Extent() != 2) return false;
    return BRep_Tool::Continuity(e, TopoDS::Face(distinct(1)), TopoDS::Face(distinct(2))) < GeomAbs_G1;
}

}  // namespace

Result<std::vector<TopoDS_Shape>> tangentChain(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& edges,
                                               double angularTolerance) {
    auto list = targetEdges(body, edges);
    if (!list) return list.error();
    EdgeFaceMap ef, ve;
    TopExp::MapShapesAndAncestors(body, TopAbs_EDGE, TopAbs_FACE, ef);
    TopExp::MapShapesAndAncestors(body, TopAbs_VERTEX, TopAbs_EDGE, ve);
    ShapeMap taken;
    std::vector<TopoDS_Shape> out;
    for (const auto& e : list.value())
        if (addNew(taken, e)) out.push_back(e);
    for (std::size_t k = 0; k < out.size(); ++k) {
        const TopoDS_Edge cur = TopoDS::Edge(out[k]);
        for (TopExp_Explorer vx(cur, TopAbs_VERTEX); vx.More(); vx.Next()) {
            const TopoDS_Vertex v = TopoDS::Vertex(vx.Current());
            const auto dirCur = outgoingTangent(cur, v);
            if (!dirCur || !ve.Contains(v)) continue;
            std::vector<TopoDS_Edge> next;
            for (const auto& cand : ve.FindFromKey(v)) {
                const TopoDS_Edge ce = TopoDS::Edge(cand);
                if (ce.IsSame(cur) || !sharpEdge(ce, ef)) continue;
                const auto d = outgoingTangent(ce, v);
                if (d && d->Angle(dirCur->Reversed()) <= angularTolerance) {
                    bool dup = false;
                    for (const auto& n : next) dup = dup || n.IsSame(ce);
                    if (!dup) next.push_back(ce);
                }
            }
            // Ветвление (несколько гладких продолжений) — цепочка не продолжается.
            if (next.size() == 1 && addNew(taken, next.front())) out.push_back(next.front());
        }
    }
    return out;
}

Result<std::vector<TopoDS_Shape>> edgesOfFaces(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& faces) {
    if (faces.empty()) return Error{ErrorCode::InvalidInput, "no faces given"};
    ShapeMap all;
    TopExp::MapShapes(body, TopAbs_FACE, all);
    ShapeMap taken;
    std::vector<TopoDS_Shape> out;
    for (std::size_t i = 0; i < faces.size(); ++i) {
        if (faces[i].IsNull() || faces[i].ShapeType() != TopAbs_FACE || !all.Contains(faces[i]))
            return Error{ErrorCode::InvalidInput, "face #" + std::to_string(i) + " is not a face of the body"};
        const TopoDS_Face f = TopoDS::Face(faces[i]);
        for (TopExp_Explorer ex(f, TopAbs_EDGE); ex.More(); ex.Next()) {
            const TopoDS_Edge e = TopoDS::Edge(ex.Current());
            if (BRep_Tool::Degenerated(e) || BRep_Tool::IsClosed(e, f)) continue;
            if (addNew(taken, e)) out.push_back(e);
        }
    }
    return out;
}

// ---------------------------------------------------------------- уровень 2: скругление рёбер

namespace {

// Закон радиуса r(t) по точкам: кусочно-линейный или кубический сплайн с r'(0) = r'(1) = 0.
class RadiusLawFn {
public:
    RadiusLawFn(std::vector<RadiusPoint> pts, RadiusLaw law) : p_(std::move(pts)), law_(law) {
        const std::size_t n = p_.size();
        m_.assign(n, 0.0);
        if (law_ != RadiusLaw::Smooth || n < 2) return;
        // Вторые производные закреплённого сплайна (прогонка), s'(t0) = s'(tn) = 0.
        std::vector<double> h(n - 1), a(n, 0.0), b(n, 0.0), c(n, 0.0), d(n, 0.0);
        for (std::size_t i = 0; i + 1 < n; ++i) h[i] = p_[i + 1].t - p_[i].t;
        auto slope = [&](std::size_t i) { return (p_[i + 1].radius - p_[i].radius) / h[i]; };
        b[0] = 2 * h[0];
        c[0] = h[0];
        d[0] = 6 * slope(0);
        for (std::size_t i = 1; i + 1 < n; ++i) {
            a[i] = h[i - 1];
            b[i] = 2 * (h[i - 1] + h[i]);
            c[i] = h[i];
            d[i] = 6 * (slope(i) - slope(i - 1));
        }
        a[n - 1] = h[n - 2];
        b[n - 1] = 2 * h[n - 2];
        d[n - 1] = -6 * slope(n - 2);
        for (std::size_t i = 1; i < n; ++i) {
            const double w = a[i] / b[i - 1];
            b[i] -= w * c[i - 1];
            d[i] -= w * d[i - 1];
        }
        m_[n - 1] = d[n - 1] / b[n - 1];
        for (std::size_t i = n - 1; i-- > 0;) m_[i] = (d[i] - c[i] * m_[i + 1]) / b[i];
    }
    double operator()(double t) const {
        std::size_t i = 0;
        while (i + 2 < p_.size() && t > p_[i + 1].t) ++i;
        const double t0 = p_[i].t, t1 = p_[i + 1].t, h = t1 - t0;
        const double r0 = p_[i].radius, r1 = p_[i + 1].radius;
        if (law_ == RadiusLaw::Linear) return r0 + (r1 - r0) * (t - t0) / h;
        const double A = (t1 - t) / h, B = (t - t0) / h;
        return A * r0 + B * r1 + ((A * A * A - A) * m_[i] + (B * B * B - B) * m_[i + 1]) * h * h / 6.0;
    }

private:
    std::vector<RadiusPoint> p_;
    RadiusLaw law_;
    std::vector<double> m_;
};

std::string checkFilletParams(const FilletParams& p) {
    auto positive = [](double v) { return std::isfinite(v) && v > 0.0; };
    if (p.variable.empty()) {
        if (!positive(p.radius)) return "fillet radius must be > 0";
    } else {
        if (p.variable.size() < 2) return "variable radius needs at least two points";
        if (std::abs(p.variable.front().t) > 1e-12 || std::abs(p.variable.back().t - 1.0) > 1e-12)
            return "variable radius points must start at t = 0 and end at t = 1";
        for (std::size_t i = 0; i < p.variable.size(); ++i) {
            if (!positive(p.variable[i].radius))
                return "variable radius point #" + std::to_string(i) + ": radius must be > 0";
            if (i > 0 && !(p.variable[i].t > p.variable[i - 1].t)) return "variable radius points must have increasing t";
        }
    }
    if (p.profile == FilletProfile::Conic && !(std::isfinite(p.rho) && p.rho > 0.0 && p.rho < 1.0))
        return "conic fillet rho must be in (0, 1)";
    if (!p.setbackVertices.empty() && !positive(p.setback)) return "fillet setback distance must be > 0";
    return {};
}

// Контуры переменного радиуса: плотная выборка закона на каждом ребре контура
// (SetRadius(UandR, IC, IinC) с относительным параметром ребра IinC).
ContourSetup variableSetup(const std::vector<TopoDS_Edge>& edges, const FilletParams& p) {
    return [&edges, &p](BRepFilletAPI_MakeFillet& mk) -> std::string {
        const RadiusLawFn law(p.variable, p.law);
        const int per = 24;  // точек выборки на участок между точками закона
        for (int ic = 1; ic <= mk.NbContours(); ++ic) {
            TopoDS_Edge first;
            for (const auto& e : edges)
                if (mk.Contour(e) == ic) {
                    first = e;
                    break;
                }
            if (first.IsNull()) return "variable radius: contour #" + std::to_string(ic) + " has no selected edge";
            const double length = mk.Length(ic);
            if (!(length > 0)) return "variable radius: contour #" + std::to_string(ic) + " has zero length";
            const bool closed = mk.Closed(ic);
            if (closed && std::abs(p.variable.front().radius - p.variable.back().radius) > 1e-9)
                return "variable radius on a closed contour needs equal radii at t = 0 and t = 1";
            bool reversed = !closed && mk.RelativeAbscissa(ic, TopExp::FirstVertex(first)) > 0.5;
            if (p.reverseLaw) reversed = !reversed;
            std::vector<double> ts;
            for (std::size_t i = 0; i + 1 < p.variable.size(); ++i)
                for (int k = 0; k < per; ++k)
                    ts.push_back(p.variable[i].t + (p.variable[i + 1].t - p.variable[i].t) * k / per);
            ts.push_back(1.0);
            auto radiusAt = [&](double s) {
                double t = std::clamp(s / length, 0.0, 1.0);
                if (reversed) t = 1.0 - t;
                return law(t);
            };
            const int nbEdges = mk.NbEdges(ic);
            for (int j = 1; j <= nbEdges; ++j) {
                const TopoDS_Edge& e = mk.Edge(ic, j);
                double a = mk.Abscissa(ic, TopExp::FirstVertex(e));
                double b = mk.Abscissa(ic, TopExp::LastVertex(e));
                if (a > b) std::swap(a, b);
                if (closed && (j == nbEdges || nbEdges == 1) && b <= 1e-9) b = length;
                if (closed && nbEdges == 1) {
                    a = 0.0;
                    b = length;
                }
                if (!(b > a))
                    return "variable radius: edge #" + std::to_string(j) + " of contour #" + std::to_string(ic) +
                           " has zero length";
                std::vector<std::pair<double, double>> pts{{a, radiusAt(a)}};
                for (double t : ts) {
                    const double s = (reversed ? 1.0 - t : t) * length;
                    if (s > a + 1e-9 && s < b - 1e-9) pts.push_back({s, radiusAt(s)});
                }
                pts.push_back({b, radiusAt(b)});
                std::sort(pts.begin(), pts.end());
                NCollection_Array1<gp_Pnt2d> arr(1, static_cast<int>(pts.size()));
                for (std::size_t k = 0; k < pts.size(); ++k)
                    arr(static_cast<int>(k) + 1) = gp_Pnt2d((pts[k].first - a) / (b - a), pts[k].second);
                mk.SetRadius(arr, ic, j);
            }
        }
        return {};
    };
}

}  // namespace

Result<FeatureResult> filletEdges(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& edges,
                                  const FilletParams& params) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (std::string e = checkFilletParams(params); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    auto list = targetEdges(target, edges);
    if (!list) return list.error();
    if (params.profile != FilletProfile::Circular) {
        if (!params.variable.empty())
            return Error{ErrorCode::Unsupported, "variable radius is available for the circular section only"};
        if (!params.setbackVertices.empty())
            return Error{ErrorCode::Unsupported, "fillet setback is available for the circular section only"};
        return profiledFillet(target, list.value(), params);
    }
    if (!params.setbackVertices.empty() && !params.variable.empty())
        return Error{ErrorCode::Unsupported, "fillet setback is available for a constant radius only"};
    FilletAttempt a = params.variable.empty()
                          ? tryFillet(target, list.value(), params.radius)
                          : tryFillet(target, list.value(), params.radius, variableSetup(list.value(), params));
    if (!a.failure.empty()) {
        std::vector<EdgeFailure> faulty = a.faulty;
        if (faulty.empty() && params.variable.empty()) {
            auto diag = filletFailures(target, edges, params.radius);
            if (diag) faulty = diag.value();
        }
        if (params.variable.empty())
            return Error{ErrorCode::OperationFailed,
                         failureText("fillet radius " + std::to_string(params.radius) + " failed: " + a.failure, faulty)};
        return Error{ErrorCode::OperationFailed, failureText("variable radius fillet failed: " + a.failure, faulty)};
    }
    FeatureResult out;
    out.shape = a.shape;
    out.history = a.history;
    if (params.setbackVertices.empty()) return out;
    return applySetbacks(target, list.value(), params, out);
}

// ---------------------------------------------------------------- уровень 2: фаска в вершине

namespace {

// Порядок рёбер вершины: по убыванию координат направления (x, затем y, затем z).
bool directionBefore(const gp_Dir& a, const gp_Dir& b) {
    for (int k = 1; k <= 3; ++k)
        if (std::abs(a.Coord(k) - b.Coord(k)) > 1e-9) return a.Coord(k) > b.Coord(k);
    return false;
}

// Грани результата, которые не являются гранями тела before и их Modified-образами.
std::vector<TopoDS_Shape> newFaces(const TopoDS_Shape& before, const TopoDS_Shape& after, const History& h) {
    ShapeMap old, images;
    TopExp::MapShapes(before, TopAbs_FACE, old);
    for (int k = 1; k <= old.Extent(); ++k) {
        images.Add(old(k));
        for (const auto& m : h->Modified(old(k))) images.Add(m);
    }
    std::vector<TopoDS_Shape> out;
    for (TopExp_Explorer fx(after, TopAbs_FACE); fx.More(); fx.Next())
        if (!images.Contains(fx.Current())) out.push_back(fx.Current());
    return out;
}

}  // namespace

Result<FeatureResult> vertexChamfer(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& vertices,
                                    const std::vector<double>& distances) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (vertices.empty()) return Error{ErrorCode::InvalidInput, "no vertices given"};
    if (distances.size() != 1 && distances.size() != 3)
        return Error{ErrorCode::InvalidInput, "vertex chamfer needs one or three distances"};
    for (double d : distances)
        if (!(std::isfinite(d) && d > 0)) return Error{ErrorCode::InvalidInput, "chamfer distance must be > 0"};
    EdgeFaceMap ve;
    TopExp::MapShapesAndAncestors(target, TopAbs_VERTEX, TopAbs_EDGE, ve);
    struct Cut {
        TopoDS_Vertex vertex;
        TopoDS_Shape tool;
    };
    std::vector<Cut> cuts;
    try {
        for (std::size_t iv = 0; iv < vertices.size(); ++iv) {
            const std::string tag = "vertex #" + std::to_string(iv);
            if (vertices[iv].IsNull() || vertices[iv].ShapeType() != TopAbs_VERTEX || !ve.Contains(vertices[iv]))
                return Error{ErrorCode::InvalidInput, tag + " is not a vertex of the target body"};
            const TopoDS_Vertex v = TopoDS::Vertex(vertices[iv]);
            const gp_Pnt pv = BRep_Tool::Pnt(v);
            ShapeMap distinct;
            for (const auto& e : ve.FindFromKey(v))
                if (!BRep_Tool::Degenerated(TopoDS::Edge(e))) distinct.Add(e);
            if (distinct.Extent() != 3)
                return Error{ErrorCode::InvalidInput, tag + ": vertex chamfer needs exactly three edges at the vertex, has " +
                                                          std::to_string(distinct.Extent())};
            struct Arm {
                TopoDS_Edge edge;
                gp_Dir dir;
            };
            std::vector<Arm> arms;
            for (int k = 1; k <= 3; ++k) {
                const TopoDS_Edge e = TopoDS::Edge(distinct(k));
                auto d = outgoingTangent(e, v);
                if (!d) return Error{ErrorCode::InvalidInput, tag + ": an edge has no tangent at the vertex"};
                arms.push_back({e, *d});
            }
            std::sort(arms.begin(), arms.end(), [](const Arm& a, const Arm& b) { return directionBefore(a.dir, b.dir); });
            gp_Pnt pts[3];
            for (int k = 0; k < 3; ++k) {
                const double d = distances.size() == 1 ? distances[0] : distances[k];
                BRepAdaptor_Curve c(arms[k].edge);
                const double len = GCPnts_AbscissaPoint::Length(c);
                if (!(d < len - 1e-7))
                    return Error{ErrorCode::InvalidInput, tag + ": chamfer distance " + std::to_string(d) +
                                                              " is not shorter than edge #" + std::to_string(k + 1)};
                const double u0 = BRep_Tool::Parameter(v, arms[k].edge);
                const bool atFirst = std::abs(u0 - c.FirstParameter()) <= std::abs(u0 - c.LastParameter());
                GCPnts_AbscissaPoint ap(c, atFirst ? d : -d, u0);
                if (!ap.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": chamfer point on an edge not found"};
                pts[k] = c.Value(ap.Parameter());
            }
            const gp_Pnt g((pts[0].XYZ() + pts[1].XYZ() + pts[2].XYZ()) / 3.0);
            const gp_Vec w(g, pv);
            if (w.Magnitude() < 1e-7) return Error{ErrorCode::InvalidInput, tag + ": chamfer plane passes through the vertex"};
            // Выпуклость: центр треугольника среза — в материале, точка за вершиной — снаружи.
            BRepClass3d_SolidClassifier cls(target);
            cls.Perform(g, 1e-7);
            const TopAbs_State inG = cls.State();
            cls.Perform(pv.Translated(w * 0.05), 1e-7);
            if (inG != TopAbs_IN || cls.State() != TopAbs_OUT)
                return Error{ErrorCode::Unsupported, tag + ": vertex chamfer needs a convex vertex"};
            BRepBuilderAPI_MakePolygon tri(pts[0], pts[1], pts[2], true);
            BRepBuilderAPI_MakeFace triFace(tri.Wire(), true);
            if (!triFace.IsDone()) return Error{ErrorCode::OperationFailed, tag + ": chamfer triangle is degenerate"};
            // Призма треугольника в сторону вершины содержит тетраэдр (вершина, три точки);
            // её боковые грани лежат снаружи граней вершины (docs/modeling/FEATURES.md).
            cuts.push_back({v, BRepPrimAPI_MakePrism(triFace.Face(), w * 2.0).Shape()});
        }
        TopoDS_Shape body = target;
        History history = newHistory();
        FeatureResult out;
        for (const Cut& c : cuts) {
            auto step = booleanWithHistory(kernel::BooleanType::Cut, {body}, {c.tool}, true, false);
            if (!step) return Error{step.error().code, "vertex chamfer: " + step.error().message};
            for (const auto& f : newFaces(body, step.value().shape, step.value().history))
                step.value().history->AddGenerated(c.vertex, f);
            mergeInto(history, step.value().history);
            body = step.value().shape;
            out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
        }
        if (std::string pr = checkSolidResult(body); !pr.empty())
            return Error{ErrorCode::OperationFailed, "vertex chamfer result rejected: " + pr};
        out.shape = body;
        out.history = history;
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("vertexChamfer", e.what())};
    }
}

// ---------------------------------------------------------------- уровень 2: оболочка

Result<FeatureResult> shellFaces(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& removedFaces,
                                 double thickness, ShellDirection direction,
                                 const std::vector<FaceThickness>& faceThickness) {
    if (faceThickness.empty()) return shell(body, removedFaces, thickness, direction);
    if (std::string e = checkSolidInput(body, "body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (!(std::isfinite(thickness) && thickness > 0.0)) return Error{ErrorCode::InvalidInput, "shell thickness must be > 0"};
    ShapeMap faces;
    TopExp::MapShapes(body, TopAbs_FACE, faces);
    for (std::size_t i = 0; i < removedFaces.size(); ++i)
        if (removedFaces[i].IsNull() || removedFaces[i].ShapeType() != TopAbs_FACE || !faces.Contains(removedFaces[i]))
            return Error{ErrorCode::InvalidInput, "removed face #" + std::to_string(i) + " is not a face of the body"};
    for (std::size_t i = 0; i < faceThickness.size(); ++i) {
        const auto& ft = faceThickness[i];
        if (ft.face.IsNull() || ft.face.ShapeType() != TopAbs_FACE || !faces.Contains(ft.face))
            return Error{ErrorCode::InvalidInput, "thickness face #" + std::to_string(i) + " is not a face of the body"};
        if (!(std::isfinite(ft.thickness) && ft.thickness > 0.0))
            return Error{ErrorCode::InvalidInput, "thickness of face #" + std::to_string(i) + " must be > 0"};
        for (const auto& r : removedFaces)
            if (r.IsSame(ft.face))
                return Error{ErrorCode::InvalidInput,
                             "face #" + std::to_string(i) + " is both removed and given its own thickness"};
    }
    try {
        const double sign = direction == ShellDirection::Inward ? -1.0 : 1.0;
        BRepOffset_MakeOffset mk;
        mk.Initialize(body, sign * thickness, 1e-6, BRepOffset_Skin, false, false, GeomAbs_Intersection);
        for (const auto& r : removedFaces) mk.AddFace(TopoDS::Face(r));
        for (const auto& ft : faceThickness) mk.SetOffsetOnFace(TopoDS::Face(ft.face), sign * ft.thickness);
        mk.MakeThickSolid();
        if (!mk.IsDone())
            return Error{ErrorCode::OperationFailed, "BRepOffset_MakeOffset failed for the shell with face thicknesses"};
        if (std::string pr = checkSolidResult(mk.Shape()); !pr.empty())
            return Error{ErrorCode::OperationFailed, "shell result rejected: " + pr};
        const double v0 = volumeOf(body), v1 = volumeOf(mk.Shape());
        if (direction == ShellDirection::Inward && !(v1 < v0))
            return Error{ErrorCode::OperationFailed, "inward shell did not reduce the volume"};
        FeatureResult out;
        out.shape = mk.Shape();
        out.history = algoHistory(body, mk);
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("shellFaces", e.what())};
    }
}

}  // namespace bendcore::modeling
