// Accurate volume and surface integrals by default: src/kernel/gprop_accuracy.hpp.
#include "gprop_accuracy.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_NurbsConvert.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedMap.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>

namespace bendcore::kernel::detail {

bool hasFreeformGeometry(const TopoDS_Shape& shape) {
    if (shape.IsNull()) return false;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(shape, TopAbs_FACE, faces);
    for (int i = 1; i <= faces.Extent(); ++i) {
        const TopoDS_Face& face = TopoDS::Face(faces(i));
        if (BRep_Tool::Surface(face).IsNull()) continue;  // mesh-only face: nothing to integrate exactly
        switch (BRepAdaptor_Surface(face, false).GetType()) {
            case GeomAbs_Plane:
            case GeomAbs_Cylinder:
            case GeomAbs_Cone:
            case GeomAbs_Sphere:
            case GeomAbs_Torus: break;
            default: return true;
        }
    }
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    for (int i = 1; i <= edges.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(edges(i));
        if (BRep_Tool::Degenerated(edge) || !BRep_Tool::IsGeometric(edge)) continue;
        switch (BRepAdaptor_Curve(edge).GetType()) {
            case GeomAbs_Line:
            case GeomAbs_Circle:
            case GeomAbs_Ellipse: break;
            default: return true;
        }
    }
    return false;
}

IntegrationShape integrationShape(const TopoDS_Shape& shape, double relativeTolerance) {
    const bool freeform = hasFreeformGeometry(shape);
    IntegrationShape in{shape, relativeTolerance > 0.0 ? relativeTolerance : (freeform ? kFreeformRelativeTolerance : 0.0)};
    if (!freeform) return in;
    try {
        BRepBuilderAPI_NurbsConvert convert(shape, /*copy*/ true);
        if (convert.IsDone() && !convert.Shape().IsNull()) in.shape = convert.Shape();
    } catch (const Standard_Failure&) {
        // The adaptive rule on the shape itself: accurate on everything but extrusions of rational
        // curves. The caller still gets a value.
    }
    return in;
}

void volumeProperties(const IntegrationShape& in, GProp_GProps& props, bool onlyClosed, bool skipShared) {
    if (in.eps > 0.0)
        BRepGProp::VolumeProperties(in.shape, props, in.eps, onlyClosed, skipShared);
    else
        BRepGProp::VolumeProperties(in.shape, props, onlyClosed, skipShared);
}

void surfaceProperties(const IntegrationShape& in, GProp_GProps& props, bool skipShared) {
    if (in.eps > 0.0)
        BRepGProp::SurfaceProperties(in.shape, props, in.eps, skipShared);
    else
        BRepGProp::SurfaceProperties(in.shape, props, skipShared);
}

}  // namespace bendcore::kernel::detail
