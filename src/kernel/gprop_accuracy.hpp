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
// BRepGProp's adaptive integration (a relative error bound) is accurate on B-spline faces, but
// not on a surface of linear extrusion of a rational curve (+6 % volume, −0.6 % area on that
// cylinder, at any bound), and the Gauss–Kronrod variant (VolumePropertiesGK) is accurate but
// takes a minute on a NURBS sphere. So for a shape with freeform geometry the integrals run
// adaptively on a NURBS copy of the shape (BRepBuilderAPI_NurbsConvert: every face a B-spline
// surface): within 3e-7 of the formulas on the test bodies, in milliseconds.
//
//   - relativeTolerance > 0: that bound, as asked (with the NURBS copy for freeform geometry);
//   - relativeTolerance == 0 (automatic): kFreeformRelativeTolerance with freeform geometry,
//     the fixed Gauss rule on the shape itself otherwise (analytic bodies keep their exact values
//     and speed, bit for bit).

#include <TopoDS_Shape.hxx>

class GProp_GProps;

namespace bendcore::kernel::detail {

// Relative error bound of the automatic choice for freeform geometry.
inline constexpr double kFreeformRelativeTolerance = 1e-9;

// True when a face of `shape` lies on a surface other than plane, cylinder, cone, sphere and
// torus (B-spline, Bezier, extrusion, revolution, offset, ...) or a non-degenerated edge has a
// 3D curve other than line, circle and ellipse (B-spline, Bezier, offset, ...).
bool hasFreeformGeometry(const TopoDS_Shape& shape);

// What the integrals run on: the shape itself with the Gauss rule (eps == 0), or, for freeform
// geometry or an explicit bound, the NURBS copy (the shape itself when the conversion fails)
// with the adaptive rule at eps.
struct IntegrationShape {
    TopoDS_Shape shape;
    double eps = 0.0;
};
IntegrationShape integrationShape(const TopoDS_Shape& shape, double relativeTolerance = 0.0);

// BRepGProp::VolumeProperties / SurfaceProperties on an IntegrationShape; onlyClosed and
// skipShared as in BRepGProp.
void volumeProperties(const IntegrationShape& in, GProp_GProps& props, bool onlyClosed = false,
                      bool skipShared = false);
void surfaceProperties(const IntegrationShape& in, GProp_GProps& props, bool skipShared = false);

}  // namespace bendcore::kernel::detail
