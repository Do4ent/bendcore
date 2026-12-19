// Draft analysis: the angle of every face to the pull direction (docs/modeling/ANALYSIS_LEVEL2.md).

#include "analysis_internal.hpp"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <algorithm>
#include <memory>

namespace bendcore::modeling::analysis {

namespace {
constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
}

double draftAngle(const Vec3& normal, const Vec3& pull) noexcept {
    const double c = std::clamp(detail::dot(normal, pull), -1.0, 1.0);
    return std::asin(c) * kRadToDeg;
}

DraftClass classifyDraft(double angleDeg, double thresholdDeg, double verticalToleranceDeg) noexcept {
    if (std::fabs(angleDeg) <= verticalToleranceDeg) return DraftClass::Vertical;
    if (angleDeg >= thresholdDeg) return DraftClass::Positive;
    if (angleDeg <= -thresholdDeg) return DraftClass::Negative;
    return DraftClass::Insufficient;
}

kernel::Result<DraftResult> analyzeDraft(const TopoDS_Shape& shape, const DraftParams& params) {
    using R = kernel::Result<DraftResult>;
    using detail::ErrorCode;
    auto pull = normalized(params.pull);
    if (!pull) return R::failure(pull.error().code, "draft direction: " + pull.error().message);
    if (!(params.thresholdDeg > 0.0) || params.thresholdDeg >= 90.0)
        return R::failure(ErrorCode::InvalidInput, "the draft threshold must be between 0 and 90 degrees");
    if (!(params.verticalToleranceDeg >= 0.0) || params.verticalToleranceDeg >= params.thresholdDeg)
        return R::failure(ErrorCode::InvalidInput, "the vertical tolerance must be non-negative and smaller than the threshold");
    try {
        auto built = buildAnalysisMesh(shape, params.mesh);
        if (!built) return R::failure(built.error().code, built.error().message);
        auto topo = kernel::TopologyIndex::build(kernel::Shape(shape));
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        const auto& faces = topo.value().faces();

        DraftResult out;
        out.mesh = std::move(built.value());
        const std::size_t count = out.mesh.vertexCount();
        out.angle.assign(count, static_cast<float>(kNaN));
        out.vertexClass.assign(count, static_cast<std::uint8_t>(DraftClass::Vertical));

        std::vector<std::unique_ptr<BRepAdaptor_Surface>> surfaces(faces.size());
        std::vector<double> lo(faces.size(), 1.0e9), hi(faces.size(), -1.0e9);
        std::vector<std::array<bool, 4>> seen(faces.size(), {false, false, false, false});
        for (std::size_t v = 0; v < count; ++v) {
            const std::uint32_t f = out.mesh.vertexFace[v];
            if (f >= faces.size()) continue;
            if (!surfaces[f]) surfaces[f] = std::make_unique<BRepAdaptor_Surface>(faces[f].face, false);
            const bool reversed = faces[f].face.Orientation() == TopAbs_REVERSED;
            Vec3 n{};
            const auto& uv = out.mesh.uv[v];
            if (!(std::isfinite(uv[0]) && std::isfinite(uv[1]) && detail::outwardNormal(*surfaces[f], reversed, uv[0], uv[1], n))) {
                n = {out.mesh.mesh.normals[3 * v], out.mesh.mesh.normals[3 * v + 1], out.mesh.mesh.normals[3 * v + 2]};
            }
            const double a = draftAngle(n, pull.value());
            out.angle[v] = static_cast<float>(a);
            const DraftClass cls = classifyDraft(a, params.thresholdDeg, params.verticalToleranceDeg);
            out.vertexClass[v] = static_cast<std::uint8_t>(cls);
            lo[f] = std::min(lo[f], a);
            hi[f] = std::max(hi[f], a);
        }

        out.faces.reserve(faces.size());
        for (std::size_t f = 0; f < faces.size(); ++f) {
            DraftFace face;
            face.face = static_cast<std::uint32_t>(f);
            if (lo[f] <= hi[f]) {
                face.minAngle = lo[f];
                face.maxAngle = hi[f];
            } else {
                // A face without triangulation: the normal at the middle of its parameter range.
                BRepAdaptor_Surface s(faces[f].face, true);
                Vec3 n{};
                const bool reversed = faces[f].face.Orientation() == TopAbs_REVERSED;
                if (detail::outwardNormal(s, reversed, 0.5 * (s.FirstUParameter() + s.LastUParameter()),
                                          0.5 * (s.FirstVParameter() + s.LastVParameter()), n))
                    face.minAngle = face.maxAngle = draftAngle(n, pull.value());
            }
            const DraftClass a = classifyDraft(face.minAngle, params.thresholdDeg, params.verticalToleranceDeg);
            const DraftClass b = classifyDraft(face.maxAngle, params.thresholdDeg, params.verticalToleranceDeg);
            face.cls = a == b ? a : DraftClass::Straddle;
            GProp_GProps props;
            BRepGProp::SurfaceProperties(faces[f].face, props);
            face.area = props.Mass();
            out.faceCount[static_cast<std::size_t>(face.cls)] += 1;
            out.area[static_cast<std::size_t>(face.cls)] += face.area;
            out.faces.push_back(face);
        }
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, detail::occtText(f));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

}  // namespace bendcore::modeling::analysis
