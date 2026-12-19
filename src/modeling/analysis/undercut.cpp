// Undercuts for moulding: surface that a ray along the pull direction cannot leave
// (docs/modeling/ANALYSIS_LEVEL2.md).

#include "analysis_internal.hpp"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <algorithm>
#include <memory>

namespace bendcore::modeling::analysis {

kernel::Result<UndercutResult> analyzeUndercut(const TopoDS_Shape& shape, const UndercutParams& params) {
    using R = kernel::Result<UndercutResult>;
    using detail::ErrorCode;
    auto pull = normalized(params.pull);
    if (!pull) return R::failure(pull.error().code, "pull direction: " + pull.error().message);
    try {
        auto built = buildAnalysisMesh(shape, params.mesh);
        if (!built) return R::failure(built.error().code, built.error().message);
        auto topo = kernel::TopologyIndex::build(kernel::Shape(shape));
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        const auto& faces = topo.value().faces();
        UndercutResult out;
        out.mesh = std::move(built.value());
        const AnalysisMesh& m = out.mesh;
        const std::size_t count = m.vertexCount();
        const auto& idx = m.mesh.indices;
        const std::size_t triangles = idx.size() / 3;
        const double size = detail::shapeSize(shape);
        const double start = std::max(1.0e-6 * size, 1.0e-4);
        detail::RayCaster rays(shape, 1.0e-6);
        const double sinVertical = std::sin(params.verticalToleranceDeg * 3.14159265358979323846 / 180.0);
        const Vec3 d = pull.value();

        std::vector<std::unique_ptr<BRepAdaptor_Surface>> surfaces(faces.size());
        std::vector<double> faceArea(faces.size(), 0.0), blockedArea(faces.size(), 0.0), distance(faces.size(), 0.0);
        std::vector<bool> hasBox(faces.size(), false);
        std::vector<Vec3> lo(faces.size()), hi(faces.size());
        std::vector<double> vertexSum(count, 0.0);
        std::vector<int> vertexCountTri(count, 0);
        bool anyBox = false;
        Vec3 allLo{}, allHi{};
        for (std::size_t t = 0; t < triangles; ++t) {
            const std::uint32_t a = idx[3 * t], b = idx[3 * t + 1], c = idx[3 * t + 2];
            const std::uint32_t f = m.vertexFace[a];
            if (f >= faces.size()) continue;
            const Vec3 pa = m.position(a), pb = m.position(b), pc = m.position(c);
            const Vec3 e1 = detail::sub(pb, pa), e2 = detail::sub(pc, pa);
            const Vec3 cross{e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const double area = 0.5 * detail::length(cross);
            const Vec3 centre{(pa[0] + pb[0] + pc[0]) / 3.0, (pa[1] + pb[1] + pc[1]) / 3.0, (pa[2] + pb[2] + pc[2]) / 3.0};
            // Outward normal of the face at the centre of the triangle (the mesh winds outward).
            Vec3 n = detail::length(cross) > 0.0 ? detail::scaled(cross, 1.0 / detail::length(cross)) : Vec3{0, 0, 0};
            if (detail::length(n) < 0.5) continue;
            faceArea[f] += area;
            const double along = detail::dot(n, d);
            // Directions to try: the side the triangle looks to; a wall parallel to the pull is freed by either.
            std::vector<double> signs;
            if (std::fabs(along) <= sinVertical) {
                signs = params.bothSides ? std::vector<double>{1.0, -1.0} : std::vector<double>{1.0};
            } else if (along > 0.0) {
                signs = {1.0};
            } else {
                signs = params.bothSides ? std::vector<double>{-1.0} : std::vector<double>{1.0};
            }
            bool freed = false;
            double blockDist = 0.0;
            for (double s : signs) {
                const Vec3 dir{s * d[0], s * d[1], s * d[2]};
                // A face that looks against the ray is blocked by itself in a one-sided analysis.
                double hit = 0.0;
                const Vec3 origin = detail::add(centre, detail::scaled(n, start));
                if (!rays.nearest(origin, dir, start, 0.0, hit)) {
                    freed = true;
                    break;
                }
                blockDist = std::max(blockDist, hit);
            }
            const double value = freed ? 0.0 : 1.0;
            for (std::uint32_t v : {a, b, c}) {
                vertexSum[v] += value;
                vertexCountTri[v] += 1;
            }
            if (!freed) {
                blockedArea[f] += area;
                out.blockedArea += area;
                distance[f] = std::max(distance[f], blockDist);
                for (const Vec3& p : {pa, pb, pc}) {
                    if (!hasBox[f]) {
                        lo[f] = hi[f] = p;
                        hasBox[f] = true;
                    }
                    if (!anyBox) {
                        allLo = allHi = p;
                        anyBox = true;
                    }
                    for (int k = 0; k < 3; ++k) {
                        lo[f][k] = std::min(lo[f][k], p[k]);
                        hi[f][k] = std::max(hi[f][k], p[k]);
                        allLo[k] = std::min(allLo[k], p[k]);
                        allHi[k] = std::max(allHi[k], p[k]);
                    }
                }
            }
        }
        out.blocked.assign(count, 0.0f);
        for (std::size_t v = 0; v < count; ++v)
            if (vertexCountTri[v] > 0) out.blocked[v] = static_cast<float>(vertexSum[v] / vertexCountTri[v]);
        for (std::size_t f = 0; f < faces.size(); ++f) {
            if (!(blockedArea[f] > 0.0) || !(faceArea[f] > 0.0)) continue;
            UndercutFace uf;
            uf.face = static_cast<std::uint32_t>(f);
            uf.blockedRatio = std::min(1.0, blockedArea[f] / faceArea[f]);
            uf.blockDistance = distance[f];
            uf.boxMin = lo[f];
            uf.boxMax = hi[f];
            out.faces.push_back(uf);
        }
        out.boxMin = allLo;
        out.boxMax = allHi;
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, detail::occtText(f));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

}  // namespace bendcore::modeling::analysis
