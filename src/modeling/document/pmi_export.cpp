#include <bendcore/modeling/pmi_export.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopoDS.hxx>

#include <cmath>
#include <numbers>

namespace bendcore::modeling {

namespace k = bendcore::kernel;

k::Result<k::PmiElement> pmiElementOf(const NamedShape& shape, const k::TopologyIndex& index, ElementKind kind,
                                      std::size_t position, const std::string& what) {
    using R = k::Result<k::PmiElement>;
    if (position >= shape.count(kind)) {
        return R::failure(k::ErrorCode::InvalidInput, what + ": element " + std::to_string(position) + " does not exist");
    }
    const TopoDS_Shape& sub = shape.element(kind, position);
    std::optional<std::uint32_t> found;
    k::PmiElement e;
    switch (kind) {
        case ElementKind::Face: found = index.faceIndex(sub); e.kind = k::PmiElementKind::Face; break;
        case ElementKind::Edge: found = index.edgeIndex(sub); e.kind = k::PmiElementKind::Edge; break;
        case ElementKind::Vertex: found = index.vertexIndex(sub); e.kind = k::PmiElementKind::Vertex; break;
    }
    if (!found) return R::failure(k::ErrorCode::InvalidInput, what + ": the element is not part of the exported shape");
    e.index = *found;
    return e;
}

k::Result<k::PmiDimension> pmiDimensionOf(const MeasurementInfo& info, const NamedShape& shape,
                                          const k::TopologyIndex& index, bool asDiameter, const std::string& what) {
    using R = k::Result<k::PmiDimension>;
    if (info.dangling) return R::failure(k::ErrorCode::InvalidInput, what + ": the measurement is dangling (" + info.reason + ")");
    k::PmiDimension d;
    switch (info.saved.type) {
        case MeasurementType::Distance: d.type = k::PmiDimensionType::LinearDistance; break;
        case MeasurementType::Angle: d.type = k::PmiDimensionType::Angle; break;
        case MeasurementType::Radius: d.type = asDiameter ? k::PmiDimensionType::Diameter : k::PmiDimensionType::Radius; break;
        case MeasurementType::Length: d.type = k::PmiDimensionType::Length; break;
        case MeasurementType::Area: return R::failure(k::ErrorCode::InvalidInput, what + ": an area is not a dimension");
    }
    d.value = d.type == k::PmiDimensionType::Diameter ? info.diameter : info.value;
    if (!(d.value > 0.0)) return R::failure(k::ErrorCode::InvalidInput, what + ": the value is not positive");
    auto a = pmiElementOf(shape, index, info.saved.a.kind, info.indexA, what + ".a");
    if (!a) return R(a.error());
    d.elements.push_back(a.value());
    if (info.saved.b) {
        auto b = pmiElementOf(shape, index, info.saved.b->kind, info.indexB, what + ".b");
        if (!b) return R(b.error());
        d.elements.push_back(b.value());
    }
    return d;
}

bool isWholeCircle(const MeasurementInfo& info, const NamedShape& shape) {
    if (info.saved.type != MeasurementType::Radius || info.dangling || info.indexA >= shape.count(info.saved.a.kind)) return false;
    const TopoDS_Shape& element = shape.element(info.saved.a.kind, info.indexA);
    constexpr double kFullTurn = 2.0 * std::numbers::pi;
    if (info.saved.a.kind == ElementKind::Face) {
        const BRepAdaptor_Surface surface(TopoDS::Face(element), true);
        return surface.GetType() == GeomAbs_Cylinder && surface.LastUParameter() - surface.FirstUParameter() > kFullTurn - 1e-6;
    }
    if (info.saved.a.kind == ElementKind::Edge) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(element));
        return curve.GetType() == GeomAbs_Circle && curve.LastParameter() - curve.FirstParameter() > kFullTurn - 1e-6;
    }
    return false;
}

k::Result<std::vector<k::PmiDimension>> pmiDimensionsOf(const std::vector<MeasurementInfo>& measurements,
                                                        const NamedShape& shape, const k::TopologyIndex& index,
                                                        std::vector<std::string>* skipped, bool wholeCirclesAsDiameter,
                                                        const std::string& scope) {
    using R = k::Result<std::vector<k::PmiDimension>>;
    std::vector<k::PmiDimension> out;
    for (const MeasurementInfo& info : measurements) {
        if (info.dangling) {
            if (skipped) skipped->push_back(info.saved.id + ": the measurement is dangling (" + info.reason + ")");
            continue;
        }
        if (info.saved.type == MeasurementType::Area) continue;
        const bool asDiameter = wholeCirclesAsDiameter && isWholeCircle(info, shape);
        auto d = pmiDimensionOf(info, shape, index, asDiameter, scope + "[" + info.saved.id + "]");
        if (!d) return R(d.error());
        out.push_back(std::move(d).value());
    }
    return out;
}

}  // namespace bendcore::modeling
