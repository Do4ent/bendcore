// Comparison of assemblies (docs/assembly/ANALYSIS.md, section 8): two assemblies with known changes
// (one occurrence added, one removed, one shifted by a given vector and rotated by a given angle, one
// replaced, one with another configuration source) give exactly that report. The references are the
// values given in the test.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/compare.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

struct Base {
    AssemblyDocument doc;
    DefinitionId brick{}, plate{}, rod{};
    OccurrenceId p1{}, p2{}, p3{};
};

Base makeBase() {
    Base b;
    b.brick = b.doc.addPart("Brick", {box(0, 0, 0, 10, 20, 30), nullptr}).value();
    b.plate = b.doc.addPart("Plate", {box(0, 0, 0, 50, 50, 5), nullptr}).value();
    b.rod = b.doc.addPart("Rod", {cylinder(0, 0, 0, 5, 40), nullptr}).value();
    b.p1 = b.doc.addOccurrence(b.brick, Transform::fromTranslation(Vec3(0, 0, 0)), "P1").value();
    b.p2 = b.doc.addOccurrence(b.plate, Transform::fromTranslation(Vec3(100, 0, 0)), "P2").value();
    b.p3 = b.doc.addOccurrence(b.rod, Transform::fromTranslation(Vec3(0, 100, 0)), "P3").value();
    return b;
}

const ComponentChange* find(const AssemblyComparison& c, const std::string& name) {
    for (const ComponentChange& x : c.changes)
        if (x.pathName == name) return &x;
    return nullptr;
}

}  // namespace

TEST(AssemblyCompare, IdenticalDocumentsHaveNoChanges) {
    Base a = makeBase();
    Base b = makeBase();
    auto r = compareAssemblies(a.doc, b.doc);
    ASSERT_TRUE(r.ok());
    EXPECT_TRUE(r.value().identical());
    EXPECT_EQ(r.value().unchanged, 3u);
    EXPECT_EQ(r.value().added + r.value().removed + r.value().changed, 0u);
}

TEST(AssemblyCompare, AddedRemovedAndMovedMatchTheGivenChanges) {
    Base a = makeBase();
    Base b = makeBase();
    // B: P2 removed, P4 added, P3 shifted by (3, -4, 12) and turned by 37 degrees about (1, 2, 2).
    ASSERT_TRUE(b.doc.removeOccurrence(b.p2).ok());
    ASSERT_TRUE(b.doc.addOccurrence(b.brick, Transform::fromTranslation(Vec3(7, 7, 7)), "P4").ok());
    const Vec3 shift(3.0, -4.0, 12.0);
    const Vec3 axis = Vec3(1.0, 2.0, 2.0).normalized();
    const double angle = 37.0;
    const Transform before = occAt(b.doc, b.p3).placement;
    Transform moved = Transform::fromAxisAngle(axis, angle * kPi / 180.0, before.position + shift);
    ASSERT_TRUE(b.doc.setPlacement(b.p3, moved).ok());

    auto r = compareAssemblies(a.doc, b.doc);
    ASSERT_TRUE(r.ok());
    const AssemblyComparison& c = r.value();
    EXPECT_EQ(c.added, 1u);
    EXPECT_EQ(c.removed, 1u);
    EXPECT_EQ(c.changed, 1u);
    EXPECT_EQ(c.unchanged, 1u);  // P1
    const ComponentChange* added = find(c, "P4");
    const ComponentChange* removed = find(c, "P2");
    const ComponentChange* mv = find(c, "P3");
    ASSERT_TRUE(added && removed && mv);
    EXPECT_EQ(added->kind, ChangeKind::Added);
    EXPECT_EQ(added->definitionB, "Brick");
    EXPECT_EQ(added->parts, 1u);
    EXPECT_EQ(removed->kind, ChangeKind::Removed);
    EXPECT_EQ(removed->definitionA, "Plate");
    EXPECT_EQ(mv->kind, ChangeKind::Changed);
    EXPECT_TRUE(mv->moved);
    EXPECT_FALSE(mv->replaced);
    expectVecNear(mv->shift, shift, 1e-9);
    EXPECT_NEAR(mv->shiftDistance, shift.norm(), 1e-9);
    EXPECT_NEAR(mv->angle, angle, 1e-9);
    expectVecNear(mv->axis, axis, 1e-9);
}

TEST(AssemblyCompare, ToleranceHidesSmallMoves) {
    Base a = makeBase();
    Base b = makeBase();
    ASSERT_TRUE(b.doc.setPlacement(b.p1, Transform::fromTranslation(Vec3(1e-4, 0, 0))).ok());
    CompareOptions loose;
    loose.positionTolerance = 1e-3;
    EXPECT_TRUE(compareAssemblies(a.doc, b.doc, loose).value().identical());
    CompareOptions tight;
    tight.positionTolerance = 1e-5;
    auto r = compareAssemblies(a.doc, b.doc, tight);
    EXPECT_EQ(r.value().changed, 1u);
    EXPECT_NEAR(find(r.value(), "P1")->shiftDistance, 1e-4, 1e-12);
    // Rotation about the part origin by 1e-3 degrees: below 0.01, above 1e-4.
    Base c = makeBase();
    ASSERT_TRUE(c.doc.setPlacement(c.p1, Transform::fromAxisAngle(Vec3::UnitZ(), 1e-3 * kPi / 180.0)).ok());
    CompareOptions a1;
    a1.angleTolerance = 1e-2;
    EXPECT_TRUE(compareAssemblies(a.doc, c.doc, a1).value().identical());
    a1.angleTolerance = 1e-4;
    EXPECT_NEAR(find(compareAssemblies(a.doc, c.doc, a1).value(), "P1")->angle, 1e-3, 1e-9);
    CompareOptions bad;
    bad.positionTolerance = -1.0;
    EXPECT_EQ(compareAssemblies(a.doc, b.doc, bad).error().code, ErrorCode::InvalidInput);
}

TEST(AssemblyCompare, ReplacementSuppressionAndNestedChanges) {
    Base a = makeBase();
    Base b = makeBase();
    ASSERT_TRUE(b.doc.replaceOccurrenceDefinition(b.p1, b.rod).ok());
    ASSERT_TRUE(b.doc.setOccurrenceSuppressed(b.p2, true).ok());
    const ComponentChange* none = nullptr;
    auto r = compareAssemblies(a.doc, b.doc);
    ASSERT_TRUE(r.ok());
    const ComponentChange* rep = find(r.value(), "P1");
    const ComponentChange* sup = find(r.value(), "P2");
    ASSERT_TRUE(rep && sup);
    EXPECT_TRUE(rep->replaced);
    EXPECT_EQ(rep->definitionA, "Brick");
    EXPECT_EQ(rep->definitionB, "Rod");
    EXPECT_TRUE(sup->suppressionChanged);
    EXPECT_FALSE(sup->suppressedA);
    EXPECT_TRUE(sup->suppressedB);
    EXPECT_FALSE(sup->moved);
    EXPECT_EQ(find(r.value(), "P3"), none);

    // Subassembly: moving the subassembly is one change; a component moved inside it is another, the unmoved
    // component shows nothing.
    auto build = [](double dx, double inner) {
        AssemblyDocument d;
        const DefinitionId brick = d.addPart("Brick", {box(0, 0, 0, 10, 20, 30), nullptr}).value();
        const DefinitionId unit = d.addSubassembly("Unit").value();
        d.addOccurrence(brick, Transform::fromTranslation(Vec3(0, 0, 0)), "In1", unit).value();
        d.addOccurrence(brick, Transform::fromTranslation(Vec3(inner, 0, 0)), "In2", unit).value();
        d.addOccurrence(unit, Transform::fromTranslation(Vec3(dx, 0, 0)), "U").value();
        return d;
    };
    AssemblyDocument u0 = build(0.0, 50.0);
    AssemblyDocument u1 = build(25.0, 60.0);
    auto n = compareAssemblies(u0, u1);
    ASSERT_TRUE(n.ok());
    ASSERT_EQ(n.value().changes.size(), 2u);
    const ComponentChange* whole = find(n.value(), "U");
    const ComponentChange* inner = find(n.value(), "U/In2");
    ASSERT_TRUE(whole && inner);
    expectVecNear(whole->shift, Vec3(25, 0, 0), 1e-12);
    expectVecNear(inner->shift, Vec3(10, 0, 0), 1e-12);
    EXPECT_EQ(find(n.value(), "U/In1"), none);
}

TEST(AssemblyCompare, AddedSubassemblyCountsParts) {
    AssemblyDocument a;
    AssemblyDocument b;
    const DefinitionId brick = b.addPart("Brick", {box(0, 0, 0, 10, 20, 30), nullptr}).value();
    const DefinitionId unit = b.addSubassembly("Unit").value();
    b.addOccurrence(brick, Transform::identity(), "In1", unit).value();
    b.addOccurrence(brick, Transform::fromTranslation(Vec3(20, 0, 0)), "In2", unit).value();
    b.addOccurrence(unit, Transform::identity(), "U").value();
    auto r = compareAssemblies(a, b);
    ASSERT_TRUE(r.ok());
    ASSERT_EQ(r.value().changes.size(), 1u);  // the children are not listed separately
    EXPECT_EQ(r.value().changes[0].kind, ChangeKind::Added);
    EXPECT_EQ(r.value().changes[0].parts, 2u);
    EXPECT_EQ(r.value().changes[0].definitionKind, DefinitionKind::Assembly);
}

TEST(AssemblyCompare, ChangedGeometryOfTheSameNamedPart) {
    AssemblyDocument a;
    AssemblyDocument b;
    const DefinitionId pa = a.addPart("Block", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    const DefinitionId pb = b.addPart("Block", {box(0, 0, 0, 10, 10, 12), nullptr}).value();
    a.addOccurrence(pa, Transform::identity(), "B").value();
    b.addOccurrence(pb, Transform::identity(), "B").value();
    auto r = compareAssemblies(a, b);
    ASSERT_TRUE(r.ok());
    ASSERT_EQ(r.value().changes.size(), 1u);
    EXPECT_TRUE(r.value().changes[0].geometryChanged);
    EXPECT_FALSE(r.value().changes[0].replaced);
}
