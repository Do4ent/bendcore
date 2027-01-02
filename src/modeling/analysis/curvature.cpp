// Curvature maps of surfaces and the comb of curvature of edges (docs/modeling/ANALYSIS_LEVEL2.md).

#include "analysis_internal.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepLProp_CLProps.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <Precision.hxx>
#include <TopoDS.hxx>
#include <gp_Dir.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <limits>
#include <memory>

namespace bendcore::modeling::analysis {

SurfaceCurvature surfaceCurvature(const TopoDS_Face& face, double u, double v) {
    SurfaceCurvature out;
    try {
        BRepAdaptor_Surface surface(face, false);
        BRepLProp_SLProps props(surface, u, v, 2, 1.0e-9);
        if (!props.IsNormalDefined() || !props.IsCurvatureDefined()) return out;
        // OCCT measures the curvature against its own normal N = Du x Dv: positive when the surface bends
        // towards N. The outward normal of the face is N for a forward face and -N for a reversed one; the
        // curvature of a convex surface is positive in the outward frame, i.e. negative against N when
        // N is the outward normal. Principal curvatures flip sign with the normal.
        const double sign = (face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0) * -1.0;
        const double k1 = sign * props.MinCurvature();
        const double k2 = sign * props.MaxCurvature();
        out.minimum = std::min(k1, k2);
        out.maximum = std::max(k1, k2);
        out.gaussian = props.GaussianCurvature();
        out.mean = 0.5 * (k1 + k2);
    } catch (const Standard_Failure&) {
    }
    return out;
}

kernel::Result<CurvatureResult> analyzeCurvature(const TopoDS_Shape& shape, const CurvatureParams& params) {
    using R = kernel::Result<CurvatureResult>;
    using detail::ErrorCode;
    try {
        auto built = buildAnalysisMesh(shape, params.mesh);
        if (!built) return R::failure(built.error().code, built.error().message);
        auto topo = kernel::TopologyIndex::build(kernel::Shape(shape));
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        const auto& faces = topo.value().faces();
        CurvatureResult out;
        out.mesh = std::move(built.value());
        const std::size_t count = out.mesh.vertexCount();
        out.gaussian.assign(count, static_cast<float>(kNaN));
        out.mean.assign(count, static_cast<float>(kNaN));
        bool first = true;
        for (std::size_t v = 0; v < count; ++v) {
            const std::uint32_t f = out.mesh.vertexFace[v];
            if (f >= faces.size()) continue;
            const auto& uv = out.mesh.uv[v];
            if (!(std::isfinite(uv[0]) && std::isfinite(uv[1]))) continue;
            const SurfaceCurvature c = surfaceCurvature(faces[f].face, uv[0], uv[1]);
            if (!std::isfinite(c.gaussian) || !std::isfinite(c.mean)) continue;
            out.gaussian[v] = static_cast<float>(c.gaussian);
            out.mean[v] = static_cast<float>(c.mean);
            if (first) {
                out.minGaussian = out.maxGaussian = c.gaussian;
                out.minMean = out.maxMean = c.mean;
                first = false;
            } else {
                out.minGaussian = std::min(out.minGaussian, c.gaussian);
                out.maxGaussian = std::max(out.maxGaussian, c.gaussian);
                out.minMean = std::min(out.minMean, c.mean);
                out.maxMean = std::max(out.maxMean, c.mean);
            }
        }
        if (first) return R::failure(ErrorCode::OperationFailed, "the curvature is not defined at any vertex of the mesh");
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, detail::occtText(f));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

namespace {

// Curvature vector at a parameter: the curvature in 1/mm and the unit principal normal (towards the
// centre of curvature); false where the curve is straight or the tangent is not defined.
bool curveCurvatureAt(const BRepAdaptor_Curve& curve, double parameter, double& curvature, Vec3& normal) {
    BRepLProp_CLProps props(curve, parameter, 2, 1.0e-9);
    if (!props.IsTangentDefined()) return false;
    curvature = props.Curvature();
    if (!(curvature > 1.0e-12)) {
        curvature = 0.0;
        return true;
    }
    gp_Dir n;
    props.Normal(n);
    normal = {n.X(), n.Y(), n.Z()};
    return true;
}

}  // namespace

double edgeCurvature(const TopoDS_Edge& edge, double parameter) {
    try {
        BRepAdaptor_Curve curve(edge);
        double k = 0.0;
        Vec3 n{};
        return curveCurvatureAt(curve, parameter, k, n) ? k : 0.0;
    } catch (const Standard_Failure&) {
        return 0.0;
    }
}

kernel::Result<CombResult> curvatureComb(const TopoDS_Shape& shape, const std::vector<std::uint32_t>& edges, const CombParams& params) {
    using R = kernel::Result<CombResult>;
    using detail::ErrorCode;
    if (shape.IsNull()) return R::failure(ErrorCode::InvalidInput, "the shape is empty");
    if (params.density < 2 || params.density > 5000)
        return R::failure(ErrorCode::InvalidInput, "the density of the comb is the number of hairs per edge, from 2 to 5000");
    if (!(params.scale > 0.0) || !std::isfinite(params.scale))
        return R::failure(ErrorCode::InvalidInput, "the scale of the comb must be a positive number");
    try {
        auto topo = kernel::TopologyIndex::build(kernel::Shape(shape));
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        const auto& all = topo.value().edges();
        std::vector<std::uint32_t> list = edges;
        if (list.empty()) {
            for (std::uint32_t i = 0; i < all.size(); ++i) list.push_back(i);
        }
        for (std::uint32_t e : list)
            if (e >= all.size())
                return R::failure(ErrorCode::InvalidInput, "edge " + std::to_string(e) + " does not exist (the shape has " +
                                                               std::to_string(all.size()) + " edges)");
        CombResult out;
        for (std::uint32_t index : list) {
            const TopoDS_Edge& edge = all[index].edge;
            if (BRep_Tool::Degenerated(edge)) continue;
            BRepAdaptor_Curve curve(edge);
            CombEdge ce;
            ce.edge = index;
            const double first = curve.FirstParameter(), last = curve.LastParameter();
            double minRadius = std::numeric_limits<double>::infinity();
            for (int i = 0; i < params.density; ++i) {
                const double t = first + (last - first) * static_cast<double>(i) / static_cast<double>(params.density - 1);
                double k = 0.0;
                Vec3 n{};
                if (!curveCurvatureAt(curve, t, k, n)) continue;
                const gp_Pnt p = curve.Value(t);
                CombHair h;
                h.base = {p.X(), p.Y(), p.Z()};
                h.parameter = t;
                h.curvature = k;
                // Away from the centre of curvature, on the convex side.
                h.tip = {h.base[0] - n[0] * k * params.scale, h.base[1] - n[1] * k * params.scale, h.base[2] - n[2] * k * params.scale};
                if (k > 0.0) minRadius = std::min(minRadius, 1.0 / k);
                ce.maxCurvature = std::max(ce.maxCurvature, k);
                ce.hairs.push_back(h);
            }
            ce.minRadius = minRadius;
            out.maxCurvature = std::max(out.maxCurvature, ce.maxCurvature);
            out.edges.push_back(std::move(ce));
        }
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, detail::occtText(f));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

}  // namespace bendcore::modeling::analysis
