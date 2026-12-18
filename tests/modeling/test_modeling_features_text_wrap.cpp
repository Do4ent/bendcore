// Wrapping onto a surface and embossing (C1, docs/modeling/TEXT_WRAP.md). References are
// independent formulas: an unrolled segment keeps its length, a segment of 2 pi R closes on the cylinder, the
// region area is kept, relief volume S h (1 + h / 2R) and engraving S d (1 - d / 2R) on a cylinder, S h on a plane.

#include "features_test_util.hpp"

#include <bendcore/modeling/text_wrap.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepGProp.hxx>
#include <Geom2d_Line.hxx>
#include <Geom_Ellipse.hxx>
#include <Geom_SurfaceOfLinearExtrusion.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <Geom_Plane.hxx>
#include <gtest/gtest.h>

using namespace ft;

namespace {

constexpr double kPi = 3.14159265358979323846;

double precise(const TopoDS_Shape& s, bool surface) {
    GProp_GProps p;
    if (surface)
        BRepGProp::SurfaceProperties(s, p, 1e-9);
    else
        BRepGProp::VolumeProperties(s, p, 1e-8, false, false);
    return p.Mass();
}

double edgeLength(const TopoDS_Edge& e) {
    GProp_GProps p;
    BRepGProp::LinearProperties(e, p);
    return p.Mass();
}

TopoDS_Face lateralFace(const TopoDS_Shape& s) {
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face f = TopoDS::Face(ex.Current());
        const auto t = BRepAdaptor_Surface(f, false).GetType();
        if (t == GeomAbs_Cylinder || t == GeomAbs_Cone || t == GeomAbs_Sphere) return f;
    }
    return {};
}

// Rectangle w x h centred at the origin of the plane z = 0.
TopoDS_Face flatRect(double w, double h) {
    return BRepBuilderAPI_MakeFace(gp_Pln(), -0.5 * w, 0.5 * w, -0.5 * h, 0.5 * h).Face();
}

SurfaceWrapper wrapper(const TopoDS_Face& f, double rot = 0.0, double sx = 0.0, double sy = 0.0) {
    WrapParams p;
    p.rotation = rot;
    p.shiftX = sx;
    p.shiftY = sy;
    auto w = SurfaceWrapper::create(f, p);
    EXPECT_TRUE(w.ok()) << (w.ok() ? "" : w.error().message);
    return w.value();
}

}  // namespace

TEST(TextWrap, CylinderSegmentKeepsItsLength) {
    const TopoDS_Face f = lateralFace(BRepPrimAPI_MakeCylinder(10.0, 40.0).Shape());
    const SurfaceWrapper w = wrapper(f);
    EXPECT_EQ(w.kind(), WrapKind::Cylinder);
    EXPECT_TRUE(w.warnings().empty());
    // Horizontal, vertical and oblique segments.
    for (const auto& dir : {gp_Dir2d(1, 0), gp_Dir2d(0, 1), gp_Dir2d(3, 4)}) {
        opencascade::handle<Geom2d_Line> line = new Geom2d_Line(gp_Pnt2d(-2, -3), dir);
        auto e = w.wrapCurve(line, 0.0, 12.5);
        ASSERT_TRUE(e.ok()) << e.error().message;
        // Oblique: the length of the helix of the unrolled line is the length of the flat one.
        EXPECT_NEAR(edgeLength(e.value()), 12.5, 1e-5);
    }
}

TEST(TextWrap, CylinderSegmentOfTheCircumferenceCloses) {
    const double R = 10.0;
    const TopoDS_Face f = lateralFace(BRepPrimAPI_MakeCylinder(R, 40.0).Shape());
    const SurfaceWrapper w = wrapper(f);
    opencascade::handle<Geom2d_Line> line = new Geom2d_Line(gp_Pnt2d(-kPi * R, 0), gp_Dir2d(1, 0));
    auto e = w.wrapCurve(line, 0.0, 2.0 * kPi * R);
    ASSERT_TRUE(e.ok()) << e.error().message;
    BRepAdaptor_Curve c(e.value());
    EXPECT_LT(c.Value(c.FirstParameter()).Distance(c.Value(c.LastParameter())), 1e-6);
    EXPECT_NEAR(edgeLength(e.value()), 2.0 * kPi * R, 1e-5);
    // It is a circle of radius R around the axis.
    for (double t : {0.1, 0.4, 0.9}) {
        const gp_Pnt p = c.Value(c.FirstParameter() + t * (c.LastParameter() - c.FirstParameter()));
        EXPECT_NEAR(std::hypot(p.X(), p.Y()), R, 1e-6);
    }
}

TEST(TextWrap, ConeSegmentKeepsItsLength) {
    const double a = 20.0 * kPi / 180.0;
    const TopoDS_Face f = lateralFace(BRepPrimAPI_MakeCone(10.0 , 10.0 - 40.0 * std::tan(a) * 0.5, 40.0).Shape());
    const SurfaceWrapper w = wrapper(f);
    EXPECT_EQ(w.kind(), WrapKind::Cone);
    for (const auto& dir : {gp_Dir2d(1, 0), gp_Dir2d(0, 1), gp_Dir2d(1, 1)}) {
        opencascade::handle<Geom2d_Line> line = new Geom2d_Line(gp_Pnt2d(-4, -5), dir);
        auto e = w.wrapCurve(line, 0.0, 9.0);
        ASSERT_TRUE(e.ok()) << e.error().message;
        EXPECT_NEAR(edgeLength(e.value()), 9.0, 2e-5);
    }
}

TEST(TextWrap, WrappedRegionKeepsTheAreaOnTheCylinder) {
    const TopoDS_Face f = lateralFace(BRepPrimAPI_MakeCylinder(10.0, 40.0).Shape());
    const SurfaceWrapper w = wrapper(f);
    auto face = w.wrapFace(flatRect(20.0, 10.0));
    ASSERT_TRUE(face.ok()) << face.error().message;
    EXPECT_TRUE(valid(face.value()));
    EXPECT_NEAR(precise(face.value(), true), 200.0, 1e-4);
}

TEST(TextWrap, WrappedRegionKeepsTheAreaOnTheCone) {
    const TopoDS_Face f = lateralFace(BRepPrimAPI_MakeCone(15.0, 8.0, 40.0).Shape());
    const SurfaceWrapper w = wrapper(f);
    auto face = w.wrapFace(flatRect(12.0, 8.0));
    ASSERT_TRUE(face.ok()) << face.error().message;
    EXPECT_TRUE(valid(face.value()));
    EXPECT_NEAR(precise(face.value(), true), 96.0, 96.0 * 1e-5);
}

TEST(TextWrap, ReliefAndEngravingOnTheCylinder) {
    const double R = 10.0, S = 200.0;
    const TopoDS_Shape body = BRepPrimAPI_MakeCylinder(R, 40.0).Shape();
    const TopoDS_Face f = lateralFace(body);
    auto face = wrapper(f).wrapFace(flatRect(20.0, 10.0));
    ASSERT_TRUE(face.ok()) << face.error().message;
    const double v0 = precise(body, false);
    {
        const double h = 1.0;
        auto r = emboss(body, {face.value()}, f, EmbossParams{h, false, false});
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_TRUE(valid(r.value().shape));
        EXPECT_NEAR(precise(r.value().shape, false) - v0, S * h * (1.0 + h / (2.0 * R)), 1e-3);
        EXPECT_FALSE(r.value().roles.empty());
    }
    {
        const double d = 1.0;
        auto r = emboss(body, {face.value()}, f, EmbossParams{d, true, false});
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_TRUE(valid(r.value().shape));
        EXPECT_NEAR(v0 - precise(r.value().shape, false), S * d * (1.0 - d / (2.0 * R)), 1e-3);
    }
}

TEST(TextWrap, ReliefAndEngravingOnAPlane) {
    const TopoDS_Shape body = BRepPrimAPI_MakeBox(50.0, 40.0, 10.0).Shape();
    TopoDS_Face top;
    for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face f = TopoDS::Face(ex.Current());
        GProp_GProps p;
        BRepGProp::SurfaceProperties(f, p);
        if (std::abs(p.CentreOfMass().Z() - 10.0) < 1e-9) top = f;
    }
    ASSERT_FALSE(top.IsNull());
    // A label in the plane z = 3 (not on the face): it is moved onto the face.
    gp_Trsf t;
    t.SetTranslation(gp_Vec(25, 20, 3));
    const TopoDS_Face label = TopoDS::Face(BRepBuilderAPI_Transform(flatRect(20.0, 6.0), t, true).Shape());
    const double v0 = volume(body);
    auto up = emboss(body, {label}, top, EmbossParams{2.0, false, false});
    ASSERT_TRUE(up.ok()) << up.error().message;
    EXPECT_NEAR(volume(up.value().shape) - v0, 120.0 * 2.0, 1e-6);
    auto down = emboss(body, {label}, top, EmbossParams{1.5, true, false});
    ASSERT_TRUE(down.ok()) << down.error().message;
    EXPECT_NEAR(v0 - volume(down.value().shape), 120.0 * 1.5, 1e-6);
    // Reversed relief goes into the material.
    auto rev = emboss(body, {label}, top, EmbossParams{1.5, false, true});
    ASSERT_TRUE(rev.ok()) << rev.error().message;
    EXPECT_NEAR(v0 - volume(rev.value().shape), 120.0 * 1.5, 1e-6);
    // A plane that is not parallel is an error.
    gp_Trsf r;
    r.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(1, 0, 0)), 0.3);
    const TopoDS_Face tilted = TopoDS::Face(BRepBuilderAPI_Transform(label, r, true).Shape());
    EXPECT_FALSE(emboss(body, {tilted}, top, EmbossParams{1.0, false, false}).ok());
}

TEST(TextWrap, SphereIsProjectedWithAWarning) {
    const TopoDS_Face f = lateralFace(BRepPrimAPI_MakeSphere(20.0).Shape());
    WrapParams p;
    p.frame = gp_Ax3(gp_Pnt(0, 0, 40), gp_Dir(0, 0, -1), gp_Dir(1, 0, 0));
    auto w = SurfaceWrapper::create(f, p);
    ASSERT_TRUE(w.ok()) << w.error().message;
    EXPECT_EQ(w.value().kind(), WrapKind::Projected);
    EXPECT_FALSE(w.value().developable());
    ASSERT_FALSE(w.value().warnings().empty());
    EXPECT_NE(w.value().warnings()[0].find("cannot be developed"), std::string::npos);
}

TEST(TextWrap, ExtrusionOfAnEllipseKeepsLengthsAndArea) {
    // A cylindrical wall over an ellipse arc: developable, unrolled along the arc length of the ellipse.
    opencascade::handle<Geom_Ellipse> ell = new Geom_Ellipse(gp_Ax2(gp_Pnt(), gp_Dir(0, 0, 1)), 20.0, 10.0);
    opencascade::handle<Geom_TrimmedCurve> arc = new Geom_TrimmedCurve(ell, 0.3, 2.6);
    opencascade::handle<Geom_SurfaceOfLinearExtrusion> surf = new Geom_SurfaceOfLinearExtrusion(arc, gp_Dir(0, 0, 1));
    const TopoDS_Face f = BRepBuilderAPI_MakeFace(surf, 0.3, 2.6, 0.0, 30.0, 1e-7).Face();
    const SurfaceWrapper w = wrapper(f);
    EXPECT_EQ(w.kind(), WrapKind::Extrusion);
    EXPECT_TRUE(w.warnings().empty());
    for (const auto& dir : {gp_Dir2d(1, 0), gp_Dir2d(0, 1), gp_Dir2d(1, 1)}) {
        opencascade::handle<Geom2d_Line> line = new Geom2d_Line(gp_Pnt2d(-6, -4), dir);
        auto e = w.wrapCurve(line, 0.0, 12.0);
        ASSERT_TRUE(e.ok()) << e.error().message;
        EXPECT_NEAR(edgeLength(e.value()), 12.0, 1e-4);
    }
    auto face = w.wrapFace(flatRect(10.0, 8.0));
    ASSERT_TRUE(face.ok()) << face.error().message;
    EXPECT_TRUE(valid(face.value()));
    EXPECT_NEAR(precise(face.value(), true), 80.0, 80.0 * 1e-4);
}
