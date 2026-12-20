// Level-2 assembly analysis (docs/assembly/ANALYSIS.md): mass, centre of mass and inertia tensor with
// subassemblies (solid formulas and the parallel axis theorem), purchased item, clearances (spheres d - r1 - r2),
// hole coaxiality, level-2 interference check, format v8. The references are formulas in the test.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/interference.hpp>

#include <BRepPrimAPI_MakeSphere.hxx>

#include <nlohmann/json.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;
using Mat = Eigen::Matrix3d;

namespace {

constexpr double kMm3ToM3 = 1e-9;

// Tensor of a box a x b x c of mass m about its centre, axes along the sides.
Mat boxInertia(double m, double a, double b, double c) {
    Mat i = Mat::Zero();
    i(0, 0) = m / 12.0 * (b * b + c * c);
    i(1, 1) = m / 12.0 * (a * a + c * c);
    i(2, 2) = m / 12.0 * (a * a + b * b);
    return i;
}

// Cylinder of radius r and height h along Z.
Mat cylinderInertia(double m, double r, double h) {
    Mat i = Mat::Zero();
    i(0, 0) = i(1, 1) = m * (3 * r * r + h * h) / 12.0;
    i(2, 2) = 0.5 * m * r * r;
    return i;
}

Mat steiner(double m, const Vec3& d) { return m * (d.squaredNorm() * Mat::Identity() - d * d.transpose()); }

Mat toMat(const bendcore::kernel::Matrix3& t) {
    Mat m;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m(i, j) = t[i][j];
    return m;
}

Vec3 toVec(const bendcore::kernel::Point3& p) { return Vec3(p[0], p[1], p[2]); }

PartProperties steel(double density = 7850.0) {
    PartProperties p;
    p.material = "S235";
    p.density = density;
    return p;
}

const MassNode* nodeNamed(const AssemblyMassReport& r, const std::string& name) {
    for (const MassNode& n : r.nodes)
        if (n.pathName == name) return &n;
    return nullptr;
}

}  // namespace

// ------------------------------------------------------------------------------- mass

TEST(AssemblyAnalysisMass, TwoLevelAssemblyMatchesSumAndCenterFormula) {
    AssemblyDocument doc;
    const DefinitionId brick = doc.addPart("Brick", {box(0, 0, 0, 10, 20, 30), nullptr}, steel(7850)).value();
    const DefinitionId rod = doc.addPart("Rod", {cylinder(0, 0, 0, 5, 40), nullptr}, steel(2700)).value();
    const DefinitionId unit = doc.addSubassembly("Unit").value();
    ASSERT_TRUE(doc.addOccurrence(brick, Transform::fromTranslation(Vec3(100, 0, 0)), "B2", unit).ok());
    ASSERT_TRUE(doc.addOccurrence(rod, Transform::fromTranslation(Vec3(0, 50, 0)), "R1", unit).ok());
    ASSERT_TRUE(doc.addOccurrence(brick, Transform::identity(), "B1").ok());
    const Transform unitPlacement = Transform::fromAxisAngle(Vec3::UnitZ(), kPi / 2, Vec3(0, 0, 100));
    ASSERT_TRUE(doc.addOccurrence(unit, unitPlacement, "U").ok());

    auto r = computeAssemblyMass(doc);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const AssemblyMassReport& rep = r.value();
    EXPECT_TRUE(rep.complete);
    EXPECT_EQ(rep.parts, 3u);
    ASSERT_TRUE(rep.total.has_value());

    // Reference: mass and centre of mass by formulas, the tensor by Steiner from the solids.
    const double mBrick = 10 * 20 * 30 * kMm3ToM3 * 7850.0;
    const double mRod = kPi * 25 * 40 * kMm3ToM3 * 2700.0;
    const Mat R = unitPlacement.rotationMatrix();
    const Vec3 cB1(5, 10, 15);
    const Vec3 cB2 = unitPlacement.applyToPoint(Vec3(105, 10, 15));
    const Vec3 cR = unitPlacement.applyToPoint(Vec3(0, 50, 20));
    const double mTotal = 2 * mBrick + mRod;
    const Vec3 center = (mBrick * cB1 + mBrick * cB2 + mRod * cR) / mTotal;
    EXPECT_NEAR(rep.total->mass, mTotal, 1e-12 * mTotal);
    expectVecNear(toVec(rep.total->centerOfMass), center, 1e-9);

    const Mat iBrick = boxInertia(mBrick, 10, 20, 30);
    Mat expected = iBrick + steiner(mBrick, cB1 - center);
    expected += R * iBrick * R.transpose() + steiner(mBrick, cB2 - center);
    expected += R * cylinderInertia(mRod, 5, 40) * R.transpose() + steiner(mRod, cR - center);
    const Mat got = toMat(rep.total->inertiaAtCenter);
    EXPECT_LT((got - expected).norm(), 2e-8 * expected.norm());

    // A subassembly node: the sum of its parts.
    const MassNode* u = nodeNamed(rep, "U");
    ASSERT_NE(u, nullptr);
    EXPECT_EQ(u->kind, DefinitionKind::Assembly);
    EXPECT_EQ(u->level, 0);
    EXPECT_EQ(u->parts, 2u);
    ASSERT_TRUE(u->mass.has_value());
    EXPECT_NEAR(u->mass->mass, mBrick + mRod, 1e-12);
    expectVecNear(toVec(u->mass->centerOfMass), (mBrick * cB2 + mRod * cR) / (mBrick + mRod), 1e-9);
    const MassNode* r1 = nodeNamed(rep, "U/R1");
    ASSERT_NE(r1, nullptr);
    EXPECT_EQ(r1->level, 1);
    EXPECT_NEAR(r1->mass->mass, mRod, 1e-12);

    // Suppressing the subassembly removes its mass.
    ASSERT_TRUE(doc.setOccurrenceSuppressed(4, true).ok());
    auto s = computeAssemblyMass(doc);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(s.value().parts, 1u);
    EXPECT_NEAR(s.value().total->mass, mBrick, 1e-12);
    EXPECT_EQ(nodeNamed(s.value(), "U"), nullptr);
}

TEST(AssemblyAnalysisMass, SteinerForTwoCylindersOnAnAxis) {
    // Two cylinders R = 5, h = 20 at a distance d = 30 along X: Izz = 2*(m*R^2/2 + m*(d/2)^2),
    // Ixx = 2·m·(3R² + h²)/12, Iyy = Ixx + 2·m·(d/2)².
    AssemblyDocument doc;
    const DefinitionId c = doc.addPart("Cyl", {cylinder(0, 0, 0, 5, 20), nullptr}, steel()).value();
    ASSERT_TRUE(doc.addOccurrence(c, Transform::identity(), "A").ok());
    ASSERT_TRUE(doc.addOccurrence(c, Transform::fromTranslation(Vec3(30, 0, 0)), "B").ok());
    auto r = computeAssemblyMass(doc);
    ASSERT_TRUE(r.ok());
    const double m = kPi * 25 * 20 * kMm3ToM3 * 7850.0;
    const Mat i = toMat(r.value().total->inertiaAtCenter);
    EXPECT_NEAR(i(2, 2), 2 * (0.5 * m * 25 + m * 15 * 15), 1e-9 * m * 1000);
    EXPECT_NEAR(i(0, 0), 2 * m * (3 * 25 + 400) / 12.0, 1e-9 * m * 1000);
    EXPECT_NEAR(i(1, 1), 2 * m * (3 * 25 + 400) / 12.0 + 2 * m * 15 * 15, 1e-9 * m * 1000);
    EXPECT_NEAR(i(0, 1), 0.0, 1e-9 * m * 1000);
    expectVecNear(toVec(r.value().total->centerOfMass), Vec3(15, 0, 10), 1e-9);
    // Principal moments ascending, Ixx is the smallest.
    EXPECT_LE(r.value().total->principal.moments[0], r.value().total->principal.moments[1]);
    EXPECT_NEAR(r.value().total->principal.moments[0], i(0, 0), 1e-9 * m * 1000);
}

TEST(AssemblyAnalysisMass, PurchasedItemOverridesMassAndCenter) {
    AssemblyDocument doc;
    // Purchased item: a 20x20x20 box of 5 kg, centre of mass shifted by (3, 0, 0) in the part frame.
    PartProperties bought;
    bought.massOverride = 5.0;
    bought.centerOfMassOverride = std::array<double, 3>{13.0, 10.0, 10.0};
    const DefinitionId motor = doc.addPart("Motor", {box(0, 0, 0, 20, 20, 20), nullptr}, bought).value();
    PartProperties plain;
    plain.massOverride = 2.0;  // centre is the volume centre
    const DefinitionId cap = doc.addPart("Cap", {box(0, 0, 0, 10, 10, 10), nullptr}, plain).value();
    ASSERT_TRUE(doc.addOccurrence(motor, Transform::fromTranslation(Vec3(100, 0, 0)), "M").ok());
    ASSERT_TRUE(doc.addOccurrence(cap, Transform::identity(), "C").ok());
    auto r = computeAssemblyMass(doc);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().complete);
    EXPECT_NEAR(r.value().total->mass, 7.0, 1e-12);
    expectVecNear(toVec(r.value().total->centerOfMass), (5.0 * Vec3(113, 10, 10) + 2.0 * Vec3(5, 5, 5)) / 7.0, 1e-9);
    const MassNode* m = nodeNamed(r.value(), "M");
    ASSERT_NE(m, nullptr);
    EXPECT_TRUE(m->overridden);
    // The tensor is that of a uniform box of the same shape, mass 5 kg.
    EXPECT_LT((toMat(m->mass->inertiaAtCenter) - boxInertia(5.0, 20, 20, 20)).norm(), 1e-9);
    EXPECT_NEAR(m->volume, 8000.0, 1e-9);

    // The BOM takes the same mass.
    auto bom = flatBom(doc);
    ASSERT_TRUE(bom.ok());
    ASSERT_TRUE(bom.value().totalMass.has_value());
    EXPECT_NEAR(*bom.value().totalMass, 7.0, 1e-12);

    // Invalid: mass <= 0, centre without a mass, mass of a subassembly.
    PartProperties bad;
    bad.massOverride = -1.0;
    EXPECT_EQ(doc.setProperties(motor, bad).error().code, ErrorCode::InvalidInput);
    PartProperties lone;
    lone.centerOfMassOverride = std::array<double, 3>{1, 2, 3};
    EXPECT_EQ(doc.setProperties(motor, lone).error().code, ErrorCode::InvalidInput);
    const DefinitionId unit = doc.addSubassembly("Unit").value();
    PartProperties sub;
    sub.massOverride = 1.0;
    EXPECT_EQ(doc.setProperties(unit, sub).error().code, ErrorCode::InvalidInput);
}

TEST(AssemblyAnalysisMass, PartWithoutDensityIsListedAndTotalsCoverTheRest) {
    AssemblyDocument doc;
    const DefinitionId a = doc.addPart("A", {box(0, 0, 0, 10, 10, 10), nullptr}, steel()).value();
    const DefinitionId b = doc.addPart("B", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    const DefinitionId unit = doc.addSubassembly("Unit").value();
    ASSERT_TRUE(doc.addOccurrence(a, Transform::identity(), "A1", unit).ok());
    ASSERT_TRUE(doc.addOccurrence(b, Transform::fromTranslation(Vec3(20, 0, 0)), "B1", unit).ok());
    ASSERT_TRUE(doc.addOccurrence(unit, Transform::identity(), "U").ok());
    auto r = computeAssemblyMass(doc);
    ASSERT_TRUE(r.ok());
    EXPECT_FALSE(r.value().complete);
    ASSERT_EQ(r.value().missing.size(), 1u);
    EXPECT_EQ(r.value().missing[0], "U/B1");
    EXPECT_NEAR(r.value().total->mass, 1000 * kMm3ToM3 * 7850.0, 1e-12);
    EXPECT_NEAR(r.value().volume, 2000.0, 1e-9);
    const MassNode* u = nodeNamed(r.value(), "U");
    ASSERT_NE(u, nullptr);
    EXPECT_FALSE(u->mass.has_value());  // a part without a mass in the subassembly
    EXPECT_EQ(u->missing.size(), 1u);
    EXPECT_TRUE(nodeNamed(r.value(), "U/A1")->mass.has_value());
}

// ------------------------------------------------------------------------------- clearances

TEST(AssemblyAnalysisClearance, SphereGapIsDistanceMinusRadii) {
    AssemblyDocument doc;
    const DefinitionId s1 = doc.addPart("S1", {BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), 5.0).Shape(), nullptr}).value();
    const DefinitionId s2 = doc.addPart("S2", {BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), 3.0).Shape(), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(s1, Transform::identity(), "A").ok());
    ASSERT_TRUE(doc.addOccurrence(s2, Transform::fromTranslation(Vec3(20, 0, 0)), "B").ok());
    ClearanceOptions o;
    o.threshold = 20.0;
    auto r = checkClearance(doc, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(r.value().pairs.size(), 1u);
    const ClearancePair& p = r.value().pairs[0];
    EXPECT_EQ(p.kind, ClearanceKind::Violation);
    EXPECT_NEAR(p.distance, 20.0 - 5.0 - 3.0, 1e-6);
    expectVecNear(p.pointA, Vec3(5, 0, 0), 1e-6);
    expectVecNear(p.pointB, Vec3(17, 0, 0), 1e-6);
    EXPECT_NEAR(*r.value().minimum, 12.0, 1e-6);
    // A threshold below the gap: no violation.
    o.threshold = 12.0;
    auto none = checkClearance(doc, o);
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().pairs.empty());
    EXPECT_EQ(none.value().violations, 0u);
    // Minimum distance between groups, no threshold.
    auto d = minimumDistance(doc, {"a", {{1}}}, {"b", {{2}}});
    ASSERT_TRUE(d.ok());
    EXPECT_NEAR(d.value().distance, 12.0, 1e-6);
}

TEST(AssemblyAnalysisClearance, GroupsAndContacts) {
    AssemblyDocument doc;
    const DefinitionId b = doc.addPart("Box", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    const DefinitionId unit = doc.addSubassembly("Unit").value();
    ASSERT_TRUE(doc.addOccurrence(b, Transform::identity(), "P1", unit).ok());
    ASSERT_TRUE(doc.addOccurrence(b, Transform::fromTranslation(Vec3(10, 0, 0)), "P2", unit).ok());  // touches P1
    const OccurrenceId u = doc.addOccurrence(unit, Transform::identity(), "U").value();
    const OccurrenceId c = doc.addOccurrence(b, Transform::fromTranslation(Vec3(22.5, 0, 0)), "C").value();  // gap of 2.5 to P2
    const OccurrenceId e = doc.addOccurrence(b, Transform::fromTranslation(Vec3(100, 0, 0)), "Far").value();

    ClearanceOptions o;
    o.threshold = 5.0;
    auto parts = checkClearance(doc, o);  // every part is a body
    ASSERT_TRUE(parts.ok());
    EXPECT_EQ(parts.value().totalPairs, 6u);
    ASSERT_EQ(parts.value().pairs.size(), 1u);  // the P1-P2 contact is not listed
    EXPECT_NEAR(parts.value().pairs[0].distance, 2.5, 1e-9);
    EXPECT_EQ(parts.value().contacts, 1u);
    EXPECT_EQ(parts.value().violations, 1u);
    o.includeContacts = true;
    auto withContacts = checkClearance(doc, o);
    ASSERT_EQ(withContacts.value().pairs.size(), 2u);
    EXPECT_EQ(withContacts.value().pairs[0].kind, ClearanceKind::Contact);  // ascending distance
    // Without pairs of one subassembly.
    o.includeSameTopLevel = false;
    auto noSame = checkClearance(doc, o);
    EXPECT_EQ(noSame.value().totalPairs, 5u);
    EXPECT_EQ(noSame.value().pairs.size(), 1u);

    // Groups: subassembly U against C and Far.
    ClearanceOptions g;
    g.threshold = 5.0;
    g.groups = {{"Unit", {{u}}}, {"C", {{c}}}, {"Far", {{e}}}};
    auto groups = checkClearance(doc, g);
    ASSERT_TRUE(groups.ok()) << groups.error().message;
    EXPECT_EQ(groups.value().totalPairs, 3u);
    ASSERT_EQ(groups.value().pairs.size(), 1u);
    EXPECT_NEAR(groups.value().pairs[0].distance, 2.5, 1e-9);
    EXPECT_EQ(groups.value().bodies[groups.value().pairs[0].a].name, "Unit");
    // A part in two groups and an empty path are errors.
    g.groups = {{"X", {{u}}}, {"Y", {{u, 1}}}};
    EXPECT_EQ(checkClearance(doc, g).error().code, ErrorCode::InvalidInput);
    g.groups = {{"X", {{999}}}};
    EXPECT_EQ(checkClearance(doc, g).error().code, ErrorCode::InvalidInput);
    g.groups = {};
    g.threshold = -1;
    EXPECT_EQ(checkClearance(doc, g).error().code, ErrorCode::InvalidInput);
}

// ------------------------------------------------------------------------------- coaxiality

namespace {

TopoDS_Shape plateWithHole(double thickness, double hx, double hy, double r) {
    return cut(box(0, 0, 0, 60, 60, thickness), cylinder(hx, hy, -1, r, thickness + 2));
}

}  // namespace

TEST(AssemblyAnalysisCoaxiality, OffsetAngleAndDiameterAreReported) {
    AssemblyDocument doc;
    const DefinitionId p1 = doc.addPart("P1", {plateWithHole(10, 30, 30, 5), nullptr}).value();
    const DefinitionId p2 = doc.addPart("P2", {plateWithHole(10, 30.05, 30, 5), nullptr}).value();  // offset 0.05
    const DefinitionId p3 = doc.addPart("P3", {plateWithHole(10, 30, 30, 6), nullptr}).value();     // another diameter
    const DefinitionId p4 = doc.addPart("P4", {plateWithHole(10, 30, 30.3, 5), nullptr}).value();   // offset 0.3
    ASSERT_TRUE(doc.addOccurrence(p1, Transform::identity(), "A").ok());
    ASSERT_TRUE(doc.addOccurrence(p2, Transform::fromTranslation(Vec3(0, 0, 10)), "B").ok());
    ASSERT_TRUE(doc.addOccurrence(p3, Transform::fromTranslation(Vec3(0, 0, 20)), "C").ok());
    ASSERT_TRUE(doc.addOccurrence(p4, Transform::fromTranslation(Vec3(0, 0, 30)), "D").ok());
    auto r = checkCoaxiality(doc);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const CoaxialityReport& rep = r.value();
    ASSERT_EQ(rep.holes.size(), 4u);
    EXPECT_NEAR(rep.holes[0].radius, 5.0, 1e-9);
    EXPECT_NEAR(rep.holes[0].length, 10.0 + 2.0, 1e-9 + 2.0);  // the hole face spans the plate thickness
    EXPECT_EQ(rep.pairs.size(), 6u);

    auto pair = [&](const std::string& a, const std::string& b) -> const CoaxialPair* {
        for (const CoaxialPair& p : rep.pairs) {
            const std::string& x = rep.holes[p.a].pathName;
            const std::string& y = rep.holes[p.b].pathName;
            if ((x == a && y == b) || (x == b && y == a)) return &p;
        }
        return nullptr;
    };
    const CoaxialPair* ab = pair("A", "B");
    ASSERT_NE(ab, nullptr);
    EXPECT_NEAR(ab->offset, 0.05, 1e-9);
    EXPECT_TRUE(ab->ok());
    const CoaxialPair* ac = pair("A", "C");
    EXPECT_NEAR(ac->offset, 0.0, 1e-9);
    EXPECT_TRUE(ac->diameterDiffers);
    EXPECT_FALSE(ac->offsetExceeded);
    EXPECT_NEAR(ac->diameterB, 12.0, 1e-9);
    const CoaxialPair* ad = pair("A", "D");
    EXPECT_NEAR(ad->offset, 0.3, 1e-9);
    EXPECT_TRUE(ad->offsetExceeded);
    EXPECT_FALSE(ad->diameterDiffers);
    EXPECT_EQ(rep.deviations, 5u);  // all pairs except A-B
    EXPECT_FALSE(rep.pairs.front().ok());  // pairs with a deviation come first
    EXPECT_TRUE(rep.pairs.back().ok());

    // A tolerance above the offset: the pair is within tolerance; pairs within tolerance are left out of the report unless asked for.
    CoaxialityOptions o;
    o.tolerance = 0.5;
    o.reportAligned = false;
    auto loose = checkCoaxiality(doc, o);
    ASSERT_TRUE(loose.ok());
    for (const CoaxialPair& p : loose.value().pairs) EXPECT_FALSE(p.ok());
    EXPECT_EQ(loose.value().pairs.size(), 3u);  // pairs with C (diameter): A-C, B-C, C-D
    EXPECT_EQ(checkCoaxiality(doc, CoaxialityOptions{-1}).error().code, ErrorCode::InvalidInput);
}

TEST(AssemblyAnalysisCoaxiality, TiltedAxisAndFarHolesAndShafts) {
    AssemblyDocument doc;
    const DefinitionId p1 = doc.addPart("P1", {plateWithHole(10, 30, 30, 5), nullptr}).value();
    // A second hole 20 mm away (more than the radius): another hole, no pair.
    const DefinitionId p2 = doc.addPart("P2", {plateWithHole(10, 50, 30, 5), nullptr}).value();
    // A shaft - an outer cylinder - is not a hole.
    const DefinitionId shaft = doc.addPart("Shaft", {cylinder(30, 30, 0, 5, 40), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(p1, Transform::identity(), "A").ok());
    ASSERT_TRUE(doc.addOccurrence(p2, Transform::fromTranslation(Vec3(0, 0, 10)), "B").ok());
    ASSERT_TRUE(doc.addOccurrence(shaft, Transform::identity(), "S").ok());
    auto r = checkCoaxiality(doc);
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().holes.size(), 2u);
    EXPECT_TRUE(r.value().pairs.empty());

    // The plate is tilted by 2 degrees about Y through the hole centre: the axis deviates by 2 degrees.
    AssemblyDocument d2;
    const DefinitionId q1 = d2.addPart("Q1", {plateWithHole(10, 30, 30, 5), nullptr}).value();
    ASSERT_TRUE(d2.addOccurrence(q1, Transform::identity(), "A").ok());
    const Transform tilt = Transform::fromAxisAngle(Vec3::UnitY(), 2.0 * kPi / 180.0, Vec3::Zero());
    const Vec3 hole(30, 30, 5);
    Transform t = tilt;
    t.position = Vec3(0, 0, 10) + hole - tilt.rotation * hole;  // the hole stays on the axis x = 30, y = 30
    ASSERT_TRUE(d2.addOccurrence(q1, t, "B").ok());
    auto tr = checkCoaxiality(d2);
    ASSERT_TRUE(tr.ok());
    ASSERT_EQ(tr.value().pairs.size(), 1u);
    EXPECT_NEAR(tr.value().pairs[0].angle, 2.0, 1e-6);
    EXPECT_TRUE(tr.value().pairs[0].angleExceeded);
    EXPECT_LT(tr.value().pairs[0].offset, 0.5);
}

// ------------------------------------------------------------------------------- level-2 interference

TEST(AssemblyAnalysisInterference, OverlapVolumeIsProductOfOverlapLengthsAndSorted) {
    AssemblyDocument doc;
    const DefinitionId a = doc.addPart("A", {box(0, 0, 0, 30, 20, 10), nullptr}).value();
    const DefinitionId b = doc.addPart("B", {box(10, 5, -5, 40, 20, 9), nullptr}).value();
    const DefinitionId c = doc.addPart("C", {box(25, 15, 8, 20, 20, 20), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(a, Transform::identity(), "A").ok());
    ASSERT_TRUE(doc.addOccurrence(c, Transform::identity(), "C").ok());  // C ∩ A: 5·5·2 = 50
    ASSERT_TRUE(doc.addOccurrence(b, Transform::identity(), "B").ok());  // B and A: 20*15*4 = 1200
    InterferenceOptions o;
    o.sortByVolume = true;
    auto r = checkInterference(doc, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    // A [0,30]x[0,20]x[0,10], B [10,50]x[5,25]x[-5,4]: overlap 20 x 15 x 4 = 1200 (z overlap [0,4]).
    // A and C [25,45]x[15,35]x[8,28]: 5 x 5 x 2 = 50. B and C: z ranges [-5,4] and [8,28] do not meet.
    ASSERT_EQ(r.value().pairs.size(), 2u);
    EXPECT_NEAR(r.value().pairs[0].volume, 1200.0, 1e-6);
    EXPECT_NEAR(r.value().pairs[1].volume, 50.0, 1e-6);
    EXPECT_NEAR(r.value().totalVolume, 1250.0, 1e-6);
    o.sortByVolume = false;
    auto plain = checkInterference(doc, o);
    ASSERT_EQ(plain.value().pairs.size(), 2u);
    EXPECT_NEAR(plain.value().totalVolume, 1250.0, 1e-6);
}

TEST(AssemblyAnalysisInterference, CoincidentFacesAreAClassOfTheirOwn) {
    AssemblyDocument doc;
    const DefinitionId b = doc.addPart("Box", {box(0, 0, 0, 20, 20, 20), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(b, Transform::identity(), "A").ok());
    ASSERT_TRUE(doc.addOccurrence(b, Transform::fromTranslation(Vec3(20, 5, 0)), "B").ok());   // face x = 20, overlap 15x20 = 300
    ASSERT_TRUE(doc.addOccurrence(b, Transform::fromTranslation(Vec3(20, -20, 0)), "E").ok());  // edge x = 20, y = 0: edge contact only
    InterferenceOptions o;
    auto base = checkInterference(doc, o);
    ASSERT_TRUE(base.ok());
    for (const InterferencePair& p : base.value().pairs) EXPECT_EQ(p.kind, ContactKind::Touching);
    o.separateCoincidentFaces = true;
    auto r = checkInterference(doc, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    bool sawFace = false;
    for (const InterferencePair& p : r.value().pairs) {
        const std::string& x = r.value().parts[p.a].pathName;
        const std::string& y = r.value().parts[p.b].pathName;
        if ((x == "A" && y == "B") || (x == "B" && y == "A")) {
            EXPECT_EQ(p.kind, ContactKind::CoincidentFaces);
            EXPECT_NEAR(p.coincidentArea, 300.0, 1e-6);
            sawFace = true;
        } else if ((x == "A" && y == "E") || (x == "E" && y == "A")) {
            EXPECT_EQ(p.kind, ContactKind::Touching);  // edge only: no area
            EXPECT_NEAR(p.coincidentArea, 0.0, 1e-9);
        }
    }
    EXPECT_TRUE(sawFace);
}

TEST(AssemblyAnalysisInterference, FastenerThreadInTappedHoleIsNotAnError) {
    AssemblyDocument doc;
    // A 60x60x20 plate with a through hole r = 4.2 (threaded for a shank r = 5), a bolt: shank
    // r = 5 from z = -30 to 0 (part frame), head r = 8, height 5. The bolt sits with its head on z = 20.
    const DefinitionId plate = doc.addPart("Plate", {plateWithHole(20, 30, 30, 4.2), nullptr}).value();
    const DefinitionId blt = doc.addPart("Bolt", {bolt(5, 30, 8, 5), nullptr}).value();
    // A bolt in a second hole without thread clearance: a plate without a hole.
    const DefinitionId solid = doc.addPart("Solid", {box(0, 0, 0, 60, 60, 20), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(plate, Transform::identity(), "Plate").ok());
    ASSERT_TRUE(doc.addOccurrence(blt, Transform::fromTranslation(Vec3(30, 30, 20)), "Bolt").ok());
    InterferenceOptions o;
    auto without = checkInterference(doc, o);
    ASSERT_TRUE(without.ok()) << without.error().message;
    const double ring = kPi * (25.0 - 4.2 * 4.2) * 20.0;  // ring between r = 4.2 and r = 5 over the plate thickness
    bool found = false;
    for (const InterferencePair& p : without.value().pairs)
        if (p.kind == ContactKind::Interference) {
            EXPECT_NEAR(p.volume, ring, 1e-6 * ring);
            found = true;
        }
    EXPECT_TRUE(found);

    o.fastenerFilter = true;
    o.fastenerDefinitions = {blt};
    auto r = checkInterference(doc, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NEAR(r.value().totalVolume, 0.0, 1e-9);
    EXPECT_NEAR(r.value().fastenerVolume, ring, 1e-6 * ring);
    int threads = 0;
    for (const InterferencePair& p : r.value().pairs)
        if (p.kind == ContactKind::FastenerThread) {
            ++threads;
            EXPECT_NEAR(p.volume, ring, 1e-6 * ring);
        }
    EXPECT_EQ(threads, 1);

    // Without a hole it is a real interference, the filter does not hide it.
    AssemblyDocument d2;
    const DefinitionId b2 = d2.addPart("Bolt", {bolt(5, 30, 8, 5), nullptr}).value();
    const DefinitionId s2 = d2.addPart("Solid", {box(0, 0, 0, 60, 60, 20), nullptr}).value();
    ASSERT_TRUE(d2.addOccurrence(s2, Transform::identity(), "Solid").ok());
    ASSERT_TRUE(d2.addOccurrence(b2, Transform::fromTranslation(Vec3(30, 30, 20)), "Bolt").ok());
    o.fastenerDefinitions = {b2};
    auto solidR = checkInterference(d2, o);
    ASSERT_TRUE(solidR.ok());
    EXPECT_NEAR(solidR.value().totalVolume, kPi * 25.0 * 20.0, 1e-6 * kPi * 25.0 * 20.0);
    EXPECT_EQ(solidR.value().fastenerVolume, 0.0);
    (void)solid;

    // The hole is too small for a thread (r = 3, depth 40% of the shank radius): interference.
    AssemblyDocument d3;
    const DefinitionId p3 = d3.addPart("Plate", {plateWithHole(20, 30, 30, 3.0), nullptr}).value();
    const DefinitionId b3 = d3.addPart("Bolt", {bolt(5, 30, 8, 5), nullptr}).value();
    ASSERT_TRUE(d3.addOccurrence(p3, Transform::identity(), "Plate").ok());
    ASSERT_TRUE(d3.addOccurrence(b3, Transform::fromTranslation(Vec3(30, 30, 20)), "Bolt").ok());
    o.fastenerDefinitions = {b3};
    auto small = checkInterference(d3, o);
    ASSERT_TRUE(small.ok());
    EXPECT_NEAR(small.value().totalVolume, kPi * (25.0 - 9.0) * 20.0, 1e-6 * 1000);
    EXPECT_EQ(small.value().fastenerVolume, 0.0);

    // The bolt is 1 mm off the hole axis: not a threaded joint, an interference.
    AssemblyDocument d4;
    const DefinitionId p4 = d4.addPart("Plate", {plateWithHole(20, 30, 30, 4.2), nullptr}).value();
    const DefinitionId b4 = d4.addPart("Bolt", {bolt(5, 30, 8, 5), nullptr}).value();
    ASSERT_TRUE(d4.addOccurrence(p4, Transform::identity(), "Plate").ok());
    ASSERT_TRUE(d4.addOccurrence(b4, Transform::fromTranslation(Vec3(31, 30, 20)), "Bolt").ok());
    o.fastenerDefinitions = {b4};
    auto off = checkInterference(d4, o);
    ASSERT_TRUE(off.ok());
    EXPECT_EQ(off.value().fastenerVolume, 0.0);
    EXPECT_GT(off.value().totalVolume, 0.0);
}

// ------------------------------------------------------------------------------- format v8

TEST(AssemblyAnalysisFormat, Version8RoundTripAndMigration) {
    EXPECT_GE(AssemblyDocument::kFormatVersion, 8);
    AssemblyDocument doc;
    PartProperties bought;
    bought.massOverride = 3.5;
    bought.centerOfMassOverride = std::array<double, 3>{1.5, 2.5, 3.5};
    const DefinitionId def = doc.addPart("Motor", {box(0, 0, 0, 20, 20, 20), nullptr}, bought).value();
    ASSERT_TRUE(doc.addOccurrence(def, Transform::identity(), "M").ok());
    AnalysisSettings s;
    s.clearanceThreshold = 2.5;
    s.coaxialityTolerance = 0.2;
    s.fastenerFilter = false;
    ASSERT_TRUE(doc.setAnalysisSettings(s).ok());
    AnalysisSettings bad;
    bad.clearanceThreshold = -1;
    EXPECT_EQ(doc.setAnalysisSettings(bad).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(doc.analysisSettings(), s);

    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    auto back = AssemblyDocument::fromJson(text.value(), LoadOptions{});
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_FALSE(back.value().report.migrated);
    EXPECT_EQ(back.value().document.analysisSettings(), s);
    const PartProperties& p = back.value().document.definition(def).properties;
    ASSERT_TRUE(p.massOverride.has_value());
    EXPECT_NEAR(*p.massOverride, 3.5, 0.0);
    EXPECT_NEAR((*p.centerOfMassOverride)[2], 3.5, 0.0);
    auto again = back.value().document.toJson();
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value(), text.value());

    // A v5 file: no v8 fields - defaults, migration.
    auto j = nlohmann::json::parse(text.value());
    j["version"] = 5;
    j.erase("analysis");
    for (auto& d : j["definitions"]) {
        d["properties"].erase("massOverride");
        d["properties"].erase("centerOfMass");
    }
    auto old = AssemblyDocument::fromJson(j.dump(), LoadOptions{});
    ASSERT_TRUE(old.ok()) << old.error().message;
    EXPECT_TRUE(old.value().report.migrated);
    EXPECT_EQ(old.value().report.fileVersion, 5);
    EXPECT_EQ(old.value().document.analysisSettings(), AnalysisSettings{});
    EXPECT_FALSE(old.value().document.definition(def).properties.massOverride.has_value());
    // A newer version is Unsupported; corrupted fields are ParseError.
    j["version"] = AssemblyDocument::kFormatVersion + 1;
    EXPECT_EQ(AssemblyDocument::fromJson(j.dump(), LoadOptions{}).error().code, ErrorCode::Unsupported);
    auto broken = nlohmann::json::parse(text.value());
    broken["definitions"][0]["properties"]["massOverride"] = -2.0;
    EXPECT_EQ(AssemblyDocument::fromJson(broken.dump(), LoadOptions{}).error().code, ErrorCode::ParseError);
    broken = nlohmann::json::parse(text.value());
    broken["analysis"]["clearanceThreshold"] = -1.0;
    EXPECT_EQ(AssemblyDocument::fromJson(broken.dump(), LoadOptions{}).error().code, ErrorCode::ParseError);
}

TEST(AssemblyAnalysisFormat, HistoryUndoesSettingsAndMassOverride) {
    AssemblyDocument doc;
    const DefinitionId def = doc.addPart("Motor", {box(0, 0, 0, 20, 20, 20), nullptr}, steel()).value();
    ASSERT_TRUE(doc.addOccurrence(def, Transform::identity(), "M").ok());
    AssemblyHistory history(std::move(doc));
    AnalysisSettings s;
    s.clearanceThreshold = 7.0;
    ASSERT_TRUE(history.apply("Analysis thresholds", [&](AssemblyDocument& d) { return d.setAnalysisSettings(s); }).ok());
    ASSERT_TRUE(history.apply("Mass", [&](AssemblyDocument& d) {
                    PartProperties p = d.definition(def).properties;
                    p.massOverride = 9.0;
                    return d.setProperties(def, p);
                }).ok());
    EXPECT_EQ(history.document().analysisSettings().clearanceThreshold, 7.0);
    EXPECT_NEAR(computeAssemblyMass(history.document()).value().total->mass, 9.0, 1e-12);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_NEAR(computeAssemblyMass(history.document()).value().total->mass, 8000 * kMm3ToM3 * 7850.0, 1e-12);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().analysisSettings(), AnalysisSettings{});
    ASSERT_TRUE(history.redo().ok());
    ASSERT_TRUE(history.redo().ok());
    EXPECT_NEAR(computeAssemblyMass(history.document()).value().total->mass, 9.0, 1e-12);
}
