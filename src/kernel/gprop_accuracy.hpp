#pragma once

// Private helper of bendcore_kernel: volume and surface integrals (BRepGProp) that are accurate
// for every kind of geometry by default (docs/kernel/ANALYSIS.md, «Точность интегрирования»;
// docs/qa/CORPUS_EXTERNAL.md, находка K1).
//
// BRepGProp's default integration (a fixed-order Gauss rule over each face and along its edges)
// is exact within floating point for planes and quadrics bounded by lines, circles and ellipses.
// On B-spline and other freeform faces, and on faces bounded by B-spline (also rational) edges,
// it is off by up to 1.5 % on real parts (NX, I-DEAS files of the CAx-IF corpus) and by 0.1–0.4 %
// on simple bodies (a cylinder whose profile circle is a rational B-spline, as from a DXF sketch).
// BRepGProp's adaptive integration (a relative error bound) is accurate on B-spline and Bezier
// faces and on analytic faces with any edges, but not on a surface of linear extrusion of a
// rational curve (+6 % volume, −0.6 % area on that cylinder, at any bound); the Gauss–Kronrod
// variant (VolumePropertiesGK) is accurate but takes a minute on a NURBS sphere. So, face by face
// of a shape with freeform geometry:
//   - analytic surface (plane, cylinder, cone, sphere, torus; extrusion or revolution of a line,
//     circle or ellipse) bounded by lines, circles and ellipses: the Gauss rule (exact, fast);
//   - B-spline or Bezier surface, or an analytic surface with other edges: the adaptive rule;
//   - any other surface (extrusion, revolution, offset, ...): the adaptive rule on a NURBS copy
//     of the face (BRepBuilderAPI_NurbsConvert).
// Within 3e-7 of the formulas on the test bodies and within 6e-5 of the validation properties
// of the K1 corpus files, at about the time of the Gauss rule on the whole shape (the NURBS
// copies are per face). The volume of every face is taken against one reference point (the mean
// of the shape's vertices), so the contributions of both rules add up.
//
//   - relativeTolerance > 0: that bound for the adaptive faces (and for every face of a shape
//     without freeform geometry, as before);
//   - relativeTolerance == 0 (automatic): kFreeformRelativeTolerance; a shape without freeform
//     geometry keeps the Gauss rule on the whole shape, bit for bit as before.

#include <TopoDS_Shape.hxx>
#include <TopoDS_Face.hxx>

#include <vector>

class GProp_GProps;

namespace bendcore::kernel::detail {

// Relative error bound of the automatic choice for freeform geometry.
inline constexpr double kFreeformRelativeTolerance = 1e-9;

// True when a face of `shape` lies on a surface other than plane, cylinder, cone, sphere,
// torus and extrusion or revolution of a line, circle or ellipse (B-spline, Bezier, extrusion of
// a B-spline, offset, ...) or a non-degenerated edge has a 3D curve other than line, circle and
// ellipse (B-spline, Bezier, offset, ...).
bool hasFreeformGeometry(const TopoDS_Shape& shape);

// How the integrals run on a shape: prepared once (NURBS copies of the faces that need them),
// used for both the volume and the surface integrals.
class IntegrationShape {
public:
    IntegrationShape(const TopoDS_Shape& shape, double relativeTolerance = 0.0);

    // BRepGProp::VolumeProperties / SurfaceProperties semantics: onlyClosed — only faces of
    // closed shells; skipShared — a face shared by several shells counted once.
    void volumeProperties(GProp_GProps& props, bool onlyClosed = false, bool skipShared = false) const;
    void surfaceProperties(GProp_GProps& props, bool skipShared = false) const;

private:
    struct Face {
        TopoDS_Face original;   // as in the shape (location and orientation composed)
        TopoDS_Face integrated; // the original, or its NURBS copy
        bool adaptive = false;
        bool inClosedShell = false;
    };
    template <class Integrate>
    void integrate(GProp_GProps& props, bool skipShared, Integrate&& integrate) const;

    TopoDS_Shape shape_;
    double eps_ = 0.0;
    bool perFace_ = false;
    std::vector<Face> faces_;
};

}  // namespace bendcore::kernel::detail
