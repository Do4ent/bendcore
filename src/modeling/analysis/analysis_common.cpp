// Mesh, directions and rays shared by the geometry analyses (docs/modeling/ANALYSIS_LEVEL2.md).

#include "analysis_internal.hpp"

#include <BRepBndLib.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <GeomAbs_CurveType.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <Poly_Triangulation.hxx>
#include <Precision.hxx>
#include <ShapeAnalysis_Surface.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <gp_Ax1.hxx>
#include <gp_Pnt2d.hxx>

#include <algorithm>
#include <cctype>
#include <optional>

namespace bendcore::modeling::analysis {

namespace detail {

bool outwardNormal(const BRepAdaptor_Surface& surface, bool reversed, double u, double v, Vec3& normal) {
    BRepLProp_SLProps props(surface, u, v, 1, Precision::Confusion());
    if (!props.IsNormalDefined()) return false;
    const gp_Dir n = props.Normal();
    const double sign = reversed ? -1.0 : 1.0;
    normal = {sign * n.X(), sign * n.Y(), sign * n.Z()};
    return true;
}

std::array<double, 2> surfaceParameters(const TopoDS_Face& face, const Vec3& point) {
    const occ::handle<Geom_Surface> surface = BRep_Tool::Surface(face);
    if (surface.IsNull()) return {kNaN, kNaN};
    ShapeAnalysis_Surface projector(surface);
    const gp_Pnt2d uv = projector.ValueOfUV(gp_Pnt(point[0], point[1], point[2]), Precision::Confusion());
    return {uv.X(), uv.Y()};
}

double shapeSize(const TopoDS_Shape& shape) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box, false);
    if (box.IsVoid()) return 1.0;
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return std::max({x1 - x0, y1 - y0, z1 - z0, 1.0e-9});
}

RayCaster::RayCaster(const TopoDS_Shape& shape, double tolerance) { intersector_.Load(shape, tolerance); }

bool RayCaster::nearest(const Vec3& origin, const Vec3& direction, double minDistance, double maxDistance,
                        double& distance, Vec3* hitPoint) {
    const gp_Lin line(gp_Pnt(origin[0], origin[1], origin[2]), gp_Dir(direction[0], direction[1], direction[2]));
    const double far = maxDistance > 0.0 ? maxDistance : 1.0e9;
    intersector_.Perform(line, minDistance, far);
    if (!intersector_.IsDone() || intersector_.NbPnt() == 0) return false;
    double best = far + 1.0;
    int bestIndex = 0;
    for (int i = 1; i <= intersector_.NbPnt(); ++i) {
        const double w = intersector_.WParameter(i);
        if (w > minDistance && w < best) {
            best = w;
            bestIndex = i;
        }
    }
    if (bestIndex == 0) return false;
    distance = best;
    if (hitPoint) {
        const gp_Pnt& p = intersector_.Pnt(bestIndex);
        *hitPoint = {p.X(), p.Y(), p.Z()};
    }
    return true;
}

kernel::TessellationParams tessellationParams(const MeshParams& params) {
    kernel::TessellationParams p;
    p.linearDeflection = params.linearDeflection;
    p.angularDeflection = params.angularDeflection;
    p.requireAllFaces = false;
    return p;
}

std::vector<bool> faceMask(std::size_t faceCount, const std::vector<std::uint32_t>& selected) {
    std::vector<bool> mask(faceCount, selected.empty());
    for (std::uint32_t f : selected)
        if (f < faceCount) mask[f] = true;
    return mask;
}

}  // namespace detail

using detail::occtText;
using detail::ErrorCode;

kernel::Result<AnalysisMesh> buildAnalysisMesh(const TopoDS_Shape& shape, const MeshParams& params) {
    using R = kernel::Result<AnalysisMesh>;
    if (shape.IsNull()) return R::failure(ErrorCode::InvalidInput, "the shape is empty");
    if (!(params.linearDeflection > 0.0) || !std::isfinite(params.linearDeflection) || !(params.angularDeflection > 0.0))
        return R::failure(ErrorCode::InvalidInput, "the deflections of the analysis mesh must be positive");
    try {
        const kernel::Shape wrapped(shape);
        auto mesh = kernel::tessellate(wrapped, detail::tessellationParams(params));
        if (!mesh) return R::failure(mesh.error().code, mesh.error().message);
        auto topo = kernel::TopologyIndex::build(wrapped);
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        AnalysisMesh out;
        out.mesh = std::move(mesh.value());
        const std::size_t count = out.vertexCount();
        if (count == 0) return R::failure(ErrorCode::InvalidInput, "the shape has no faces to analyse");
        if (count > params.maxVertices)
            return R::failure(ErrorCode::InvalidInput, "the analysis mesh has " + std::to_string(count) +
                                                           " vertices, more than the limit " + std::to_string(params.maxVertices) +
                                                           ": increase the deflection or select faces");
        const double none = kNaN;
        out.vertexFace.assign(count, 0xFFFFFFFFu);
        out.uv.assign(count, {none, none});
        out.exact.resize(out.mesh.positions.size());
        for (std::size_t i = 0; i < out.exact.size(); ++i) out.exact[i] = out.mesh.positions[i];
        for (const kernel::FaceSpan& span : out.mesh.faceSpans) {
            std::uint32_t first = 0xFFFFFFFFu, last = 0;
            for (std::uint32_t k = 0; k < span.indexCount; ++k) {
                const std::uint32_t v = out.mesh.indices[span.firstIndex + k];
                first = std::min(first, v);
                last = std::max(last, v);
            }
            if (first == 0xFFFFFFFFu) continue;
            const TopoDS_Face& face = topo.value().faces()[span.faceIndex].face;
            TopLoc_Location location;
            const occ::handle<Poly_Triangulation>& tri = BRep_Tool::Triangulation(face, location);
            std::optional<BRepAdaptor_Surface> surface;
            if (!BRep_Tool::Surface(face).IsNull()) surface.emplace(face, false);
            const bool hasUv = !tri.IsNull() && tri->HasUVNodes() && static_cast<std::size_t>(tri->NbNodes()) == last - first + 1;
            for (std::uint32_t v = first; v <= last; ++v) {
                out.vertexFace[v] = span.faceIndex;
                if (hasUv) {
                    const gp_Pnt2d uv = tri->UVNode(static_cast<int>(v - first) + 1);
                    out.uv[v] = {uv.X(), uv.Y()};
                } else {
                    out.uv[v] = detail::surfaceParameters(face, out.position(v));
                }
                if (surface && std::isfinite(out.uv[v][0]) && std::isfinite(out.uv[v][1])) {
                    const gp_Pnt q = surface->Value(out.uv[v][0], out.uv[v][1]);
                    // Only where the parameters really give the vertex (a float mesh is within 1e-4 of it).
                    const Vec3 f = {out.mesh.positions[3 * v], out.mesh.positions[3 * v + 1], out.mesh.positions[3 * v + 2]};
                    if (std::fabs(q.X() - f[0]) + std::fabs(q.Y() - f[1]) + std::fabs(q.Z() - f[2]) < 1.0e-3 * std::max(1.0, std::fabs(f[0]) + std::fabs(f[1]) + std::fabs(f[2]))) {
                        out.exact[3 * v] = q.X();
                        out.exact[3 * v + 1] = q.Y();
                        out.exact[3 * v + 2] = q.Z();
                    }
                }
            }
        }
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, occtText(f));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

kernel::Result<Vec3> normalized(const Vec3& v) {
    using R = kernel::Result<Vec3>;
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
        return R::failure(ErrorCode::InvalidInput, "the direction is not a finite vector");
    const double len = detail::length(v);
    if (len < 1.0e-12) return R::failure(ErrorCode::InvalidInput, "the direction is a zero vector");
    return Vec3{v[0] / len, v[1] / len, v[2] / len};
}

kernel::Result<Vec3> axisDirection(const std::string& text) {
    using R = kernel::Result<Vec3>;
    std::string t;
    for (char c : text) t += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    double sign = 1.0;
    if (!t.empty() && (t[0] == '+' || t[0] == '-')) {
        sign = t[0] == '-' ? -1.0 : 1.0;
        t.erase(0, 1);
    }
    if (t == "X") return Vec3{sign, 0.0, 0.0};
    if (t == "Y") return Vec3{0.0, sign, 0.0};
    if (t == "Z") return Vec3{0.0, 0.0, sign};
    return R::failure(ErrorCode::InvalidInput, "the axis '" + text + "' is not X, Y or Z (with an optional sign)");
}

kernel::Result<Vec3> directionOfFace(const TopoDS_Face& face) {
    using R = kernel::Result<Vec3>;
    try {
        BRepAdaptor_Surface s(face, false);
        const bool reversed = face.Orientation() == TopAbs_REVERSED;
        switch (s.GetType()) {
            case GeomAbs_Plane: {
                Vec3 n;
                const double u = 0.5 * (s.FirstUParameter() + s.LastUParameter());
                const double v = 0.5 * (s.FirstVParameter() + s.LastVParameter());
                gp_Dir d = s.Plane().Axis().Direction();
                (void)u;
                (void)v;
                n = {d.X(), d.Y(), d.Z()};
                if (reversed) n = {-n[0], -n[1], -n[2]};
                return n;
            }
            case GeomAbs_Cylinder: {
                const gp_Dir d = s.Cylinder().Axis().Direction();
                return Vec3{d.X(), d.Y(), d.Z()};
            }
            case GeomAbs_Cone: {
                const gp_Dir d = s.Cone().Axis().Direction();
                return Vec3{d.X(), d.Y(), d.Z()};
            }
            case GeomAbs_Torus: {
                const gp_Dir d = s.Torus().Axis().Direction();
                return Vec3{d.X(), d.Y(), d.Z()};
            }
            case GeomAbs_SurfaceOfRevolution: {
                const gp_Dir d = s.AxeOfRevolution().Direction();
                return Vec3{d.X(), d.Y(), d.Z()};
            }
            default:
                return R::failure(ErrorCode::Unsupported,
                                  "a direction is taken from a plane, a cylinder, a cone, a torus or a surface of revolution; this face has none");
        }
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, occtText(f));
    }
}

kernel::Result<Vec3> directionOfEdge(const TopoDS_Edge& edge) {
    using R = kernel::Result<Vec3>;
    try {
        BRepAdaptor_Curve c(edge);
        switch (c.GetType()) {
            case GeomAbs_Line: {
                const gp_Dir d = c.Line().Direction();
                return Vec3{d.X(), d.Y(), d.Z()};
            }
            case GeomAbs_Circle: {
                const gp_Dir d = c.Circle().Axis().Direction();
                return Vec3{d.X(), d.Y(), d.Z()};
            }
            case GeomAbs_Ellipse: {
                const gp_Dir d = c.Ellipse().Axis().Direction();
                return Vec3{d.X(), d.Y(), d.Z()};
            }
            default:
                return R::failure(ErrorCode::Unsupported, "a direction is taken from a straight edge, a circle or an ellipse; this edge is a free-form curve");
        }
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, occtText(f));
    }
}

const char* toString(DraftClass cls) noexcept {
    switch (cls) {
        case DraftClass::Positive: return "positive";
        case DraftClass::Insufficient: return "insufficient";
        case DraftClass::Negative: return "negative";
        case DraftClass::Vertical: return "vertical";
        case DraftClass::Straddle: return "straddle";
    }
    return "vertical";
}

const char* toString(CheckCategory category) noexcept {
    switch (category) {
        case CheckCategory::Invalid: return "invalid";
        case CheckCategory::SmallEdge: return "smallEdge";
        case CheckCategory::SmallFace: return "smallFace";
        case CheckCategory::FreeEdge: return "freeEdge";
        case CheckCategory::Gap: return "gap";
        case CheckCategory::SelfIntersection: return "selfIntersection";
    }
    return "invalid";
}

std::size_t CheckResult::count(CheckCategory category) const {
    return static_cast<std::size_t>(std::count_if(items.begin(), items.end(), [&](const CheckItem& i) { return i.category == category; }));
}

}  // namespace bendcore::modeling::analysis
