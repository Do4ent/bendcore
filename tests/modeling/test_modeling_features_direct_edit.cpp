// Прямое редактирование (B5). Эталоны — формулы: смещение грани куба на d даёт a^2 (a+d); удаление скругления
// возвращает объём a^3; скругление радиуса r на ребре длины L снимает (1 - pi/4) r^2 L; поворот боковой грани
// куба на угол phi вокруг нижнего ребра даёт трапецию a^3 (1 + tan(phi)/2); отверстие — цилиндр pi r^2 h и
// конус сверла pi r^2 h_c / 3; распознанное отверстие совпадает с построенным и записанным в STEP.

#include "features_test_util.hpp"

#include <bendcore/kernel/boolean.hpp>
#include <bendcore/kernel/step_io.hpp>
#include <bendcore/modeling/direct_edit.hpp>

#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Ax2.hxx>
#include <gp_Trsf.hxx>
#include <gtest/gtest.h>

using namespace ft;
namespace kernel = bendcore::kernel;

namespace {

constexpr double kPi = 3.14159265358979323846;

TopoDS_Shape filletedCube(double a, double r) {
    TopoDS_Shape cube = box(a, a, a);
    TopoDS_Edge e = edgeThrough(cube, gp_Pnt(a, 0, a), gp_Pnt(a, a, a));
    auto res = fillet(cube, {e}, r);
    EXPECT_TRUE(res.ok());
    return res.value().shape;
}

std::vector<TopoDS_Face> cylinderFaces(const TopoDS_Shape& s) {
    std::vector<TopoDS_Face> out;
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface a(TopoDS::Face(ex.Current()));
        if (a.GetType() == GeomAbs_Cylinder) out.push_back(TopoDS::Face(ex.Current()));
    }
    return out;
}

// STEP round trip: the body as an imported one (no history).
TopoDS_Shape imported(const TopoDS_Shape& s) {
    auto text = bendcore::kernel::writeStep(bendcore::kernel::Shape(s));
    EXPECT_TRUE(text.ok());
    auto back = bendcore::kernel::readStep(text.value());
    EXPECT_TRUE(back.ok());
    return back.value().occt();
}

}  // namespace

TEST(DirectEdit, DeleteFilletHealsToCube) {
    const double a = 10.0;
    const TopoDS_Shape body = filletedCube(a, 1.5);
    EXPECT_LT(volume(body), a * a * a - 1.0);
    auto res = deleteFacesHeal(body, cylinderFaces(body));
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_NEAR(volume(res.value().shape), a * a * a, 1e-6);
    EXPECT_EQ(count(res.value().shape, TopAbs_FACE), 6);
    EXPECT_TRUE(valid(res.value().shape));
}

TEST(DirectEdit, OffsetFaceOfCube) {
    const double a = 10.0;
    const TopoDS_Shape cube = box(a, a, a);
    TopoDS_Face top = planeFaceAt(cube, 2, a);
    for (double d : {2.0, -3.0}) {
        auto res = offsetFaces(cube, {top}, d);
        ASSERT_TRUE(res.ok()) << res.error().message;
        EXPECT_NEAR(volume(res.value().shape), a * a * (a + d), 1e-6);
        EXPECT_EQ(count(res.value().shape, TopAbs_FACE), 6);
        // The top face keeps its identity through the history.
        EXPECT_FALSE(res.value().history->Modified(top).IsEmpty());
    }
}

TEST(DirectEdit, OffsetTwoFaces) {
    const double a = 10.0;
    const TopoDS_Shape cube = box(a, a, a);
    auto res = offsetFaces(cube, {planeFaceAt(cube, 2, a), planeFaceAt(cube, 0, a)}, 2.0);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_NEAR(volume(res.value().shape), (a + 2) * a * (a + 2), 1e-6);
}

TEST(DirectEdit, MoveTopFaceAlongNormal) {
    const double a = 10.0;
    const TopoDS_Shape cube = box(a, a, a);
    TopoDS_Face top = planeFaceAt(cube, 2, a);
    for (double d : {4.0, -4.0}) {
        gp_Trsf t;
        t.SetTranslation(gp_Vec(0, 0, d));
        auto res = moveFaces(cube, {top}, t);
        ASSERT_TRUE(res.ok()) << res.error().message;
        EXPECT_NEAR(volume(res.value().shape), a * a * (a + d), 1e-6);
        EXPECT_EQ(count(res.value().shape, TopAbs_FACE), 6);
        EXPECT_TRUE(valid(res.value().shape));
        ASSERT_EQ(res.value().history->Modified(top).Extent(), 1);
        EXPECT_NEAR(faceCentroid(res.value().history->Modified(top).First()).Z(), a + d, 1e-6);
    }
}

TEST(DirectEdit, RotateSideFaceAboutBottomEdge) {
    const double a = 10.0;
    const TopoDS_Shape cube = box(a, a, a);
    TopoDS_Face side = planeFaceAt(cube, 0, a);
    for (double deg : {20.0, -20.0}) {
        const double phi = deg * kPi / 180.0;
        gp_Trsf t;
        t.SetRotation(gp_Ax1(gp_Pnt(a, 0, 0), gp::DY()), phi);
        auto res = moveFaces(cube, {side}, t);
        ASSERT_TRUE(res.ok()) << res.error().message;
        // Positive rotation about +Y tips the top of the face toward +X.
        const double expected = a * a * a * (1.0 + std::abs(std::tan(phi)) / 2.0 * (std::sin(phi) > 0 ? 1.0 : -1.0));
        EXPECT_NEAR(volume(res.value().shape), expected, 1e-5) << deg;
        EXPECT_EQ(count(res.value().shape, TopAbs_FACE), 6);
    }
}

TEST(DirectEdit, MoveThroughNeighbourChangesTopologyIsRefused) {
    // A plate with a boss: the face around the boss moves up past the top of the boss.
    TopoDS_Shape plate = box(20, 20, 5);
    TopoDS_Shape boss = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(10, 10, 5), gp::DZ()), 3.0, 4.0).Shape();
    auto fused = kernel::booleanOp(kernel::BooleanType::Fuse, plate, boss);
    ASSERT_TRUE(fused.ok());
    TopoDS_Face around = planeFaceAt(fused.value().shape, 2, 5.0);
    ASSERT_FALSE(around.IsNull());
    gp_Trsf t;
    t.SetTranslation(gp_Vec(0, 0, 8));
    DirectEditReport report;
    auto res = moveFaces(fused.value().shape, {around}, t, &report);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, ErrorCode::Unsupported);
    EXPECT_NE(res.error().message.find("topology change is not supported for this face"), std::string::npos);
    EXPECT_FALSE(report.faces.empty());
}

TEST(DirectEdit, MoveHoleFaces) {
    const double a = 40.0;
    TopoDS_Shape cube = box(a, a, a);
    HoleParams hp;
    hp.diameter = 6.0;
    hp.depth = 10.0;
    TopoDS_Face top = planeFaceAt(cube, 2, a);
    auto made = hole(cube, top, gp_Pnt(10, 20, a), hp);
    ASSERT_TRUE(made.ok()) << made.error().message;
    const TopoDS_Shape body = imported(made.value().shape);
    auto elements = recognizeElements(body);
    ASSERT_EQ(elements.size(), 1u);
    gp_Trsf t;
    t.SetTranslation(gp_Vec(15, 0, 0));
    auto res = moveFaces(body, elements[0].faces, t);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_NEAR(volume(res.value().shape), volume(body), 1e-5);
    auto moved = recognizeElements(res.value().shape);
    ASSERT_EQ(moved.size(), 1u);
    EXPECT_NEAR(moved[0].origin.X(), 25.0, 1e-6);
    EXPECT_NEAR(moved[0].origin.Y(), 20.0, 1e-6);
}

TEST(DirectEdit, ChangeFilletRadiusOnImportedBody) {
    const double a = 10.0, L = 10.0;
    const TopoDS_Shape body = imported(filletedCube(a, 1.0));
    auto elements = recognizeElements(body);
    ASSERT_EQ(elements.size(), 1u);
    ASSERT_EQ(elements[0].kind, RecognizedKind::Fillet);
    EXPECT_NEAR(elements[0].radius, 1.0, 1e-6);
    EXPECT_NEAR(elements[0].length, L, 1e-6);
    for (double r : {2.0, 0.5}) {
        auto res = changeFilletRadius(body, elements[0].faces, r);
        ASSERT_TRUE(res.ok()) << res.error().message;
        EXPECT_NEAR(volume(res.value().shape), a * a * a - (1.0 - kPi / 4.0) * r * r * L, 1e-6);
        auto again = recognizeElements(res.value().shape);
        ASSERT_EQ(again.size(), 1u);
        EXPECT_NEAR(again[0].radius, r, 1e-6);
    }
}

TEST(DirectEdit, RecognisedHoleMatchesTheBuiltOneThroughStep) {
    const double a = 30.0;
    TopoDS_Shape cube = box(a, a, a);
    TopoDS_Face top = planeFaceAt(cube, 2, a);
    HoleParams blind;
    blind.diameter = 8.0;
    blind.depth = 12.0;
    auto h1 = hole(cube, top, gp_Pnt(10, 10, a), blind);
    ASSERT_TRUE(h1.ok());
    HoleParams through;
    through.diameter = 5.0;
    through.end = HoleEnd::Through;
    auto h2 = hole(h1.value().shape, planeFaceAt(h1.value().shape, 2, a), gp_Pnt(22, 22, a), through);
    ASSERT_TRUE(h2.ok()) << h2.error().message;
    const TopoDS_Shape body = imported(h2.value().shape);
    auto elements = recognizeElements(body);
    ASSERT_EQ(elements.size(), 2u);
    const RecognizedElement* b = nullptr;
    const RecognizedElement* t = nullptr;
    for (const auto& e : elements) {
        ASSERT_EQ(e.kind, RecognizedKind::Hole);
        (e.through ? t : b) = &e;
    }
    ASSERT_TRUE(b && t);
    EXPECT_NEAR(b->diameter, 8.0, 1e-6);
    EXPECT_NEAR(b->depth, 12.0, 1e-6);
    EXPECT_EQ(b->bottom, HoleBottom::Cone);
    EXPECT_NEAR(b->origin.Z(), a, 1e-6);
    EXPECT_NEAR(b->direction.Z(), -1.0, 1e-9);
    EXPECT_NEAR(t->diameter, 5.0, 1e-6);
    EXPECT_NEAR(t->depth, a, 1e-6);
    EXPECT_EQ(t->bottom, HoleBottom::None);
}

TEST(DirectEdit, EditHoleOnImportedBody) {
    const double a = 30.0;
    TopoDS_Shape cube = box(a, a, a);
    HoleParams hp;
    hp.diameter = 8.0;
    hp.depth = 12.0;
    auto made = hole(cube, planeFaceAt(cube, 2, a), gp_Pnt(15, 15, a), hp);
    ASSERT_TRUE(made.ok());
    const TopoDS_Shape body = imported(made.value().shape);
    auto el = recognizeElements(body);
    ASSERT_EQ(el.size(), 1u);
    DirectEditReport rep;
    auto res = editHole(body, el[0].faces, 10.0, 5.0, false, &rep);
    ASSERT_TRUE(res.ok()) << res.error().message << " faces=" << rep.faces.size() << " first centroid z=" << (rep.faces.empty() ? 0.0 : faceCentroid(rep.faces[0]).Z());
    const double r = 5.0, depth = 5.0;
    const double cone = kPi * r * r * (r / std::tan(2.0594885173533086 / 2)) / 3.0;
    EXPECT_NEAR(volume(res.value().shape), a * a * a - kPi * r * r * depth - cone, 1e-4);
    auto again = recognizeElements(res.value().shape);
    ASSERT_EQ(again.size(), 1u);
    EXPECT_NEAR(again[0].diameter, 10.0, 1e-6);
    EXPECT_NEAR(again[0].depth, 5.0, 1e-6);
    // Through hole.
    auto thr = editHole(body, el[0].faces, 8.0, 0.0, true);
    ASSERT_TRUE(thr.ok()) << thr.error().message;
    EXPECT_NEAR(volume(thr.value().shape), a * a * a - kPi * 16.0 * a, 1e-4);
}

TEST(DirectEdit, RecogniseBossAndChamfer) {
    TopoDS_Shape plate = box(30, 30, 5);
    TopoDS_Shape boss = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(15, 15, 5), gp::DZ()), 4.0, 6.0).Shape();
    auto fused = kernel::booleanOp(kernel::BooleanType::Fuse, plate, boss);
    ASSERT_TRUE(fused.ok());
    const TopoDS_Shape body = imported(fused.value().shape);
    auto el = recognizeElements(body);
    ASSERT_EQ(el.size(), 1u);
    ASSERT_EQ(el[0].kind, RecognizedKind::Boss);
    EXPECT_NEAR(el[0].diameter, 8.0, 1e-6);
    EXPECT_NEAR(el[0].depth, 6.0, 1e-6);
    auto edited = editBoss(body, el[0].faces, 12.0, 3.0);
    ASSERT_TRUE(edited.ok()) << edited.error().message;
    EXPECT_NEAR(volume(edited.value().shape), 30 * 30 * 5 + kPi * 36.0 * 3.0, 1e-4);

    TopoDS_Shape cube = box(10, 10, 10);
    TopoDS_Edge e = edgeThrough(cube, gp_Pnt(10, 0, 10), gp_Pnt(10, 10, 10));
    auto ch = chamfer(cube, {e}, ChamferParams{ChamferType::EqualDistance, 2.0});
    ASSERT_TRUE(ch.ok());
    const TopoDS_Shape chBody = imported(ch.value().shape);
    auto cel = recognizeElements(chBody);
    ASSERT_EQ(cel.size(), 1u);
    ASSERT_EQ(cel[0].kind, RecognizedKind::Chamfer);
    EXPECT_NEAR(cel[0].distance1, 2.0, 1e-6);
    EXPECT_NEAR(cel[0].distance2, 2.0, 1e-6);
    auto changed = changeChamfer(chBody, cel[0].faces, 3.0, 0.0);
    ASSERT_TRUE(changed.ok()) << changed.error().message;
    EXPECT_NEAR(volume(changed.value().shape), 1000.0 - 0.5 * 9.0 * 10.0, 1e-6);
}

TEST(DirectEdit, FaceDimensionDistanceAndAngle) {
    const double a = 10.0;
    const TopoDS_Shape cube = box(a, a, a);
    TopoDS_Face bottom = planeFaceAt(cube, 2, 0.0), top = planeFaceAt(cube, 2, a);
    auto d0 = measureFaces(bottom, top, DimensionKind::Distance);
    ASSERT_TRUE(d0.ok());
    EXPECT_NEAR(d0.value(), a, 1e-9);
    FaceDimensionParams p;
    p.value = 17.5;
    auto res = setFaceDimension(cube, bottom, top, p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_NEAR(volume(res.value().shape), a * a * 17.5, 1e-6);
    TopoDS_Face movedTop = TopoDS::Face(res.value().history->Modified(top).First());
    TopoDS_Face bottomAfter = planeFaceAt(res.value().shape, 2, 0.0);
    EXPECT_NEAR(measureFaces(bottomAfter, movedTop, DimensionKind::Distance).value(), 17.5, 1e-9);

    TopoDS_Face side = planeFaceAt(cube, 0, a);
    auto angle = measureFaces(bottom, side, DimensionKind::Angle);
    ASSERT_TRUE(angle.ok());
    EXPECT_NEAR(angle.value(), kPi / 2, 1e-9);
    FaceDimensionParams q;
    q.kind = DimensionKind::Angle;
    q.value = 100.0 * kPi / 180.0;
    auto rot = setFaceDimension(cube, bottom, side, q);
    ASSERT_TRUE(rot.ok()) << rot.error().message;
    EXPECT_NEAR(volume(rot.value().shape), a * a * a * (1.0 + std::tan(10.0 * kPi / 180.0) / 2.0), 1e-5);
    TopoDS_Face movedSide = TopoDS::Face(rot.value().history->Modified(side).First());
    EXPECT_NEAR(measureFaces(planeFaceAt(rot.value().shape, 2, 0.0), movedSide, DimensionKind::Angle).value(), q.value, 1e-8);
}

TEST(DirectEdit, FaceDimensionKeepsCoaxialFaces) {
    // A counterbored hole: moving the hole wall to a new distance from a side face keeps the counterbore concentric.
    const double a = 60.0;
    TopoDS_Shape cube = box(a, a, a);
    HoleParams hp;
    hp.type = HoleType::Counterbore;
    hp.diameter = 6.0;
    hp.depth = 20.0;
    hp.counterboreDiameter = 12.0;
    hp.counterboreDepth = 5.0;
    auto made = hole(cube, planeFaceAt(cube, 2, a), gp_Pnt(20, 30, a), hp);
    ASSERT_TRUE(made.ok()) << made.error().message;
    const TopoDS_Shape body = made.value().shape;
    TopoDS_Face side = planeFaceAt(body, 0, 0.0);
    auto cyl = cylinderFaces(body);
    ASSERT_EQ(cyl.size(), 2u);
    FaceDimensionParams p;
    p.value = 35.0;
    auto res = setFaceDimension(body, side, cyl[0], p);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_NEAR(volume(res.value().shape), volume(body), 1e-4);
    for (const auto& f : cylinderFaces(res.value().shape)) {
        BRepAdaptor_Surface s(f);
        EXPECT_NEAR(s.Cylinder().Location().X() , 35.0, 1e-6);
    }
}
