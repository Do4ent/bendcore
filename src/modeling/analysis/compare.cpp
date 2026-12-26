// Comparison of two bodies: deviation of the mesh vertices of one from the surface of the other
// (docs/modeling/ANALYSIS_LEVEL2.md).

#include "analysis_internal.hpp"

#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>

namespace bendcore::modeling::analysis {

namespace {

bool hasSolid(const TopoDS_Shape& s) {
    TopExp_Explorer e(s, TopAbs_SOLID);
    return e.More();
}

// Distance of a point to the reference, signed (positive outside the material) when `solid`.
struct Prober {
    BRepExtrema_DistShapeShape dist;
    bool solid;
    const TopoDS_Shape& reference;
    TopoDS_Compound surfaces;
    explicit Prober(const TopoDS_Shape& ref, bool wantSigned) : solid(wantSigned && hasSolid(ref)), reference(ref) {
        // The faces only: the distance to a solid is 0 inside it, here it is the distance to its surface.
        BRep_Builder builder;
        builder.MakeCompound(surfaces);
        for (TopExp_Explorer f(ref, TopAbs_FACE); f.More(); f.Next()) builder.Add(surfaces, f.Current());
        if (TopExp_Explorer(ref, TopAbs_FACE).More()) dist.LoadS2(surfaces);
        else dist.LoadS2(ref);
        dist.SetDeflection(1.0e-9);
    }
    bool operator()(const Vec3& p, double& out) {
        const TopoDS_Vertex v = BRepBuilderAPI_MakeVertex(gp_Pnt(p[0], p[1], p[2]));
        dist.LoadS1(v);
        if (!dist.Perform() || dist.NbSolution() == 0) return false;
        double d = dist.Value();
        if (solid && d > 1.0e-9) {
            BRepClass3d_SolidClassifier cls(reference, gp_Pnt(p[0], p[1], p[2]), 1.0e-7);
            if (cls.State() == TopAbs_IN) d = -d;
        }
        out = d;
        return true;
    }
};

}  // namespace

kernel::Result<CompareResult> compareShapes(const TopoDS_Shape& shape, const TopoDS_Shape& reference, const CompareParams& params) {
    using R = kernel::Result<CompareResult>;
    using detail::ErrorCode;
    if (shape.IsNull() || reference.IsNull()) return R::failure(ErrorCode::InvalidInput, "both bodies to compare must exist");
    if (params.bins < 1 || params.bins > 1000) return R::failure(ErrorCode::InvalidInput, "the histogram has from 1 to 1000 bins");
    try {
        auto built = buildAnalysisMesh(shape, params.mesh);
        if (!built) return R::failure(built.error().code, built.error().message);
        CompareResult out;
        out.mesh = std::move(built.value());
        const std::size_t count = out.mesh.vertexCount();
        out.deviation.assign(count, static_cast<float>(kNaN));
        Prober prober(reference, params.signedDistance);
        out.isSigned = prober.solid;
        double sum = 0.0, sumSq = 0.0;
        std::size_t n = 0;
        bool first = true;
        for (std::size_t v = 0; v < count; ++v) {
            const Vec3 p = out.mesh.position(v);
            double d = 0.0;
            if (!prober(p, d)) continue;
            out.deviation[v] = static_cast<float>(d);
            const double a = std::fabs(d);
            sum += a;
            sumSq += a * a;
            ++n;
            if (first) {
                out.minSigned = out.maxSigned = d;
                first = false;
            } else {
                out.minSigned = std::min(out.minSigned, d);
                out.maxSigned = std::max(out.maxSigned, d);
            }
            if (a > out.maxDeviation) {
                out.maxDeviation = a;
                out.maxPoint = p;
            }
        }
        if (n == 0) return R::failure(ErrorCode::OperationFailed, "no distance to the reference could be computed");
        out.meanDeviation = sum / static_cast<double>(n);
        out.rmsDeviation = std::sqrt(sumSq / static_cast<double>(n));
        out.histogram.assign(static_cast<std::size_t>(params.bins), 0);
        for (std::size_t v = 0; v < count; ++v) {
            if (std::isnan(out.deviation[v])) continue;
            const double a = std::fabs(out.deviation[v]);
            std::size_t bin = out.maxDeviation > 0.0 ? static_cast<std::size_t>(a / out.maxDeviation * params.bins) : 0;
            bin = std::min<std::size_t>(bin, out.histogram.size() - 1);
            ++out.histogram[bin];
        }
        if (params.twoSided) {
            auto other = buildAnalysisMesh(reference, params.mesh);
            if (!other) return R::failure(other.error().code, other.error().message);
            Prober back(shape, false);
            double worst = 0.0;
            for (std::size_t v = 0; v < other.value().vertexCount(); ++v) {
                double d = 0.0;
                if (back(other.value().position(v), d)) worst = std::max(worst, std::fabs(d));
            }
            out.reverseMax = worst;
        }
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, detail::occtText(f));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

}  // namespace bendcore::modeling::analysis
