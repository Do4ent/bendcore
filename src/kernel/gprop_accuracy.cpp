// Accurate volume and surface integrals by default: src/kernel/gprop_accuracy.hpp.
#include "gprop_accuracy.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_NurbsConvert.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Domain.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepGProp_MeshProps.hxx>
#include <BRepGProp_Vinert.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_Map.hxx>
#include <Poly_Triangulation.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

namespace bendcore::kernel::detail {
namespace {

bool analyticCurveType(GeomAbs_CurveType type) {
    return type == GeomAbs_Line || type == GeomAbs_Circle || type == GeomAbs_Ellipse;
}

// Planes and quadrics, and extrusions and revolutions of lines, circles and ellipses: the Gauss
// rule is exact on them (an extruded ellipse to 1e-9, where the adaptive rule on its NURBS copy
// stops at 1.4e-7).
bool analyticSurface(const TopoDS_Face& face) {
    if (BRep_Tool::Surface(face).IsNull()) return true;  // mesh-only face: nothing to integrate exactly
    const BRepAdaptor_Surface surface(face, false);
    switch (surface.GetType()) {
        case GeomAbs_Plane:
        case GeomAbs_Cylinder:
        case GeomAbs_Cone:
        case GeomAbs_Sphere:
        case GeomAbs_Torus: return true;
        case GeomAbs_SurfaceOfExtrusion:
        case GeomAbs_SurfaceOfRevolution: return analyticCurveType(surface.BasisCurve()->GetType());
        default: return false;
    }
}

bool analyticEdges(const TopoDS_Shape& shape) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    for (int i = 1; i <= edges.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(edges(i));
        if (BRep_Tool::Degenerated(edge) || !BRep_Tool::IsGeometric(edge)) continue;
        if (!analyticCurveType(BRepAdaptor_Curve(edge).GetType())) return false;
    }
    return true;
}

// B-spline and Bezier surfaces take the adaptive rule as they are; other non-analytic surfaces
// (extrusion, revolution, offset, ...) only on a NURBS copy.
bool needsNurbsCopy(const TopoDS_Face& face) {
    if (BRep_Tool::Surface(face).IsNull()) return false;
    switch (BRepAdaptor_Surface(face, false).GetType()) {
        case GeomAbs_BSplineSurface:
        case GeomAbs_BezierSurface: return false;
        default: return !analyticSurface(face);
    }
}

TopoDS_Face nurbsCopy(const TopoDS_Face& face) {
    try {
        BRepBuilderAPI_NurbsConvert convert(face, /*copy*/ true);
        if (convert.IsDone() && !convert.Shape().IsNull() && convert.Shape().ShapeType() == TopAbs_FACE)
            return TopoDS::Face(convert.Shape());
    } catch (const Standard_Failure&) {
        // The adaptive rule on the face itself: accurate on everything but extrusions of rational
        // curves; the caller still gets a value.
    }
    return face;
}

}  // namespace

bool hasFreeformGeometry(const TopoDS_Shape& shape) {
    if (shape.IsNull()) return false;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(shape, TopAbs_FACE, faces);
    for (int i = 1; i <= faces.Extent(); ++i)
        if (!analyticSurface(TopoDS::Face(faces(i)))) return true;
    return !analyticEdges(shape);
}

IntegrationShape::IntegrationShape(const TopoDS_Shape& shape, double relativeTolerance) : shape_(shape) {
    perFace_ = hasFreeformGeometry(shape);
    eps_ = relativeTolerance > 0.0 ? relativeTolerance : (perFace_ ? kFreeformRelativeTolerance : 0.0);
    if (!perFace_) return;
    auto add = [this](const TopoDS_Face& face, bool closed) {
        Face f;
        f.original = face;
        f.inClosedShell = closed;
        if (analyticSurface(face) && analyticEdges(face)) {
            f.integrated = face;
            f.adaptive = false;
        } else {
            f.integrated = needsNurbsCopy(face) ? nurbsCopy(face) : face;
            f.adaptive = true;
        }
        faces_.push_back(f);
    };
    // As BRepGProp: faces of the shells (closed or not), then faces outside any shell.
    for (TopExp_Explorer shell(shape, TopAbs_SHELL); shell.More(); shell.Next()) {
        const bool closed = BRep_Tool::IsClosed(shell.Current());
        for (TopExp_Explorer face(shell.Current(), TopAbs_FACE); face.More(); face.Next())
            add(TopoDS::Face(face.Current()), closed);
    }
    for (TopExp_Explorer face(shape, TopAbs_FACE, TopAbs_SHELL); face.More(); face.Next())
        add(TopoDS::Face(face.Current()), false);
}

template <class Integrate>
void IntegrationShape::integrate(GProp_GProps& props, bool skipShared, Integrate&& run) const {
    // Area, centre and inertia of a surface do not depend on BRepGProp's reference point:
    // two compounds (every face keeps its location inside), the results added.
    BRep_Builder builder;
    TopoDS_Compound gauss, adaptive;
    builder.MakeCompound(gauss);
    builder.MakeCompound(adaptive);
    bool anyGauss = false, anyAdaptive = false;
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> seen;
    for (const Face& f : faces_) {
        if (skipShared && !seen.Add(f.original)) continue;
        if (f.adaptive) {
            builder.Add(adaptive, f.integrated);
            anyAdaptive = true;
        } else {
            builder.Add(gauss, f.integrated);
            anyGauss = true;
        }
    }
    props = GProp_GProps(gp_Pnt(0, 0, 0));
    if (anyGauss) {
        GProp_GProps part;
        run(gauss, part, 0.0);
        props.Add(part);
    }
    if (anyAdaptive) {
        GProp_GProps part;
        run(adaptive, part, eps_);
        props.Add(part);
    }
}

void IntegrationShape::volumeProperties(GProp_GProps& props, bool onlyClosed, bool skipShared) const {
    if (!perFace_) {
        if (eps_ > 0.0)
            BRepGProp::VolumeProperties(shape_, props, eps_, onlyClosed, skipShared);
        else
            BRepGProp::VolumeProperties(shape_, props, onlyClosed, skipShared);
        return;
    }
    // The volume of a face is that of the cone from a reference point to the face: the faces of a
    // closed shell add up to the solid's volume only against one common point. BRepGProp picks a
    // point per call (the mean of the vertices), so the Gauss and the adaptive faces cannot go
    // through two calls; the loop below is BRepGProp's own (BRepGProp_Vinert per face) with one
    // point: the mean of the shape's vertices, as BRepGProp takes it.
    gp_XYZ sum(0, 0, 0);
    int vertices = 0;
    for (TopExp_Explorer v(shape_, TopAbs_VERTEX); v.More(); v.Next(), ++vertices)
        sum += BRep_Tool::Pnt(TopoDS::Vertex(v.Current())).XYZ();
    const gp_Pnt ref(vertices > 0 ? sum / vertices : gp_XYZ(0, 0, 0));
    props = GProp_GProps(gp_Pnt(0, 0, 0));
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> forward, reversed;
    for (const Face& f : faces_) {
        if (onlyClosed && !f.inClosedShell) continue;
        const TopAbs_Orientation orientation = f.original.Orientation();
        if (orientation != TopAbs_FORWARD && orientation != TopAbs_REVERSED) continue;  // as BRepGProp
        if (skipShared && !(orientation == TopAbs_FORWARD ? forward : reversed).Add(f.original)) continue;
        TopLoc_Location location;
        if (BRep_Tool::Surface(f.integrated, location).IsNull()) {
            const occ::handle<Poly_Triangulation>& mesh = BRep_Tool::Triangulation(f.integrated, location);
            if (mesh.IsNull() || mesh->NbTriangles() == 0) continue;
            BRepGProp_MeshProps meshProps(BRepGProp_MeshProps::Vinert);
            meshProps.SetLocation(ref);
            meshProps.Perform(mesh, location, orientation);
            props.Add(meshProps);
            continue;
        }
        BRepGProp_Face face(f.integrated);
        BRepGProp_Domain domain;
        const bool naturalBounds = f.integrated.NbChildren() == 0;
        if (!naturalBounds) domain.Init(f.integrated);
        BRepGProp_Vinert integral;
        integral.SetLocation(ref);
        if (f.adaptive)
            integral.Perform(face, domain, eps_);
        else if (naturalBounds)
            integral.Perform(face);
        else
            integral.Perform(face, domain);
        props.Add(integral);
    }
}

void IntegrationShape::surfaceProperties(GProp_GProps& props, bool skipShared) const {
    if (!perFace_) {
        if (eps_ > 0.0)
            BRepGProp::SurfaceProperties(shape_, props, eps_, skipShared);
        else
            BRepGProp::SurfaceProperties(shape_, props, skipShared);
        return;
    }
    integrate(props, skipShared, [](const TopoDS_Shape& faces, GProp_GProps& part, double eps) {
        if (eps > 0.0)
            BRepGProp::SurfaceProperties(faces, part, eps);
        else
            BRepGProp::SurfaceProperties(faces, part);
    });
}

}  // namespace bendcore::kernel::detail
