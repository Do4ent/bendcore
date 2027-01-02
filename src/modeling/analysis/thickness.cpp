// Wall thickness: a ray along the inverted outward normal from every vertex of the mesh
// (docs/modeling/ANALYSIS_LEVEL2.md).

#include "analysis_internal.hpp"

#include <algorithm>
#include <memory>
#include <set>

namespace bendcore::modeling::analysis {

kernel::Result<ThicknessResult> analyzeThickness(const TopoDS_Shape& shape, const ThicknessParams& params) {
    using R = kernel::Result<ThicknessResult>;
    using detail::ErrorCode;
    if (!(params.thinBelow >= 0.0) || !(params.thickAbove >= 0.0) || !(params.maxDistance >= 0.0))
        return R::failure(ErrorCode::InvalidInput, "the thickness limits must be non-negative numbers");
    if (params.thinBelow > 0.0 && params.thickAbove > 0.0 && params.thinBelow >= params.thickAbove)
        return R::failure(ErrorCode::InvalidInput, "the thin limit must be smaller than the thick limit");
    try {
        auto built = buildAnalysisMesh(shape, params.mesh);
        if (!built) return R::failure(built.error().code, built.error().message);
        auto topo = kernel::TopologyIndex::build(kernel::Shape(shape));
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        const auto& faces = topo.value().faces();
        for (std::uint32_t f : params.faces)
            if (f >= faces.size())
                return R::failure(ErrorCode::InvalidInput, "face " + std::to_string(f) + " does not exist (the shape has " +
                                                               std::to_string(faces.size()) + " faces)");
        const std::vector<bool> mask = detail::faceMask(faces.size(), params.faces);

        ThicknessResult out;
        out.mesh = std::move(built.value());
        const std::size_t count = out.mesh.vertexCount();
        out.thickness.assign(count, static_cast<float>(kNaN));

        const double size = detail::shapeSize(shape);
        const double start = std::max(1.0e-6 * size, 1.0e-4);
        detail::RayCaster rays(shape, 1.0e-6);
        std::vector<std::unique_ptr<BRepAdaptor_Surface>> surfaces(faces.size());
        std::set<std::uint32_t> thinFaces, thickFaces;
        double sum = 0.0;
        for (std::size_t v = 0; v < count; ++v) {
            const std::uint32_t f = out.mesh.vertexFace[v];
            if (f >= faces.size() || !mask[f]) continue;
            if (!surfaces[f]) surfaces[f] = std::make_unique<BRepAdaptor_Surface>(faces[f].face, false);
            const bool reversed = faces[f].face.Orientation() == TopAbs_REVERSED;
            Vec3 n{};
            Vec3 p = out.mesh.position(v);
            const auto& uv = out.mesh.uv[v];
            if (std::isfinite(uv[0]) && std::isfinite(uv[1])) {
                const gp_Pnt q = surfaces[f]->Value(uv[0], uv[1]);
                p = {q.X(), q.Y(), q.Z()};
            }
            if (!(std::isfinite(uv[0]) && std::isfinite(uv[1]) && detail::outwardNormal(*surfaces[f], reversed, uv[0], uv[1], n))) {
                n = {out.mesh.mesh.normals[3 * v], out.mesh.mesh.normals[3 * v + 1], out.mesh.mesh.normals[3 * v + 2]};
            }
            if (detail::length(n) < 0.5) continue;
            const Vec3 inward{-n[0], -n[1], -n[2]};
            double distance = 0.0;
            if (!rays.nearest(p, inward, start, params.maxDistance, distance)) continue;
            out.thickness[v] = static_cast<float>(distance);
            ++out.analysed;
            sum += distance;
            if (std::isnan(out.minThickness) || distance < out.minThickness) {
                out.minThickness = distance;
                out.minPoint = p;
            }
            if (std::isnan(out.maxThickness) || distance > out.maxThickness) {
                out.maxThickness = distance;
                out.maxPoint = p;
            }
            if (params.thinBelow > 0.0 && distance < params.thinBelow) {
                ++out.thin;
                thinFaces.insert(f);
            }
            if (params.thickAbove > 0.0 && distance > params.thickAbove) {
                ++out.thick;
                thickFaces.insert(f);
            }
        }
        if (out.analysed == 0)
            return R::failure(ErrorCode::OperationFailed, "no ray met a surface: the shape has no closed material to measure");
        out.meanThickness = sum / static_cast<double>(out.analysed);
        out.thinFaces.assign(thinFaces.begin(), thinFaces.end());
        out.thickFaces.assign(thickFaces.begin(), thickFaces.end());
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, detail::occtText(f));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

}  // namespace bendcore::modeling::analysis
