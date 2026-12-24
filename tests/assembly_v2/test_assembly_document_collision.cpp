// Collision detection while dragging and physical movement (docs/assembly/COLLISION.md). References are
// independent: gaps and positions by construction (a shaft in a bore with a given clearance, boxes with
// a given gap), analytic stop and push distances.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/collision.hpp>

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <gp_Vec.hxx>

#include <nlohmann/json.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

constexpr double kPos = 2e-5;  // mm: stop and push positions (the move is found to 1e-6, the push to 1e-7)

struct Scene {
    AssemblyDocument doc{"Collision"};
    CollisionScene scene;

    void build(const CollisionOptions& o = {}) {
        auto s = CollisionScene::build(doc, o);
        ASSERT_TRUE(s.ok()) << s.error().message;
        scene = std::move(s.value());
    }
};

OccurrenceId addBox(AssemblyDocument& doc, const std::string& name, double x, double size = 10.0, bool fixed = false,
                    double dy = 10.0, double dz = 10.0) {
    const DefinitionId d = doc.addPart(name, {box(0, 0, 0, size, dy, dz), nullptr}).value();
    const OccurrenceId o = doc.addOccurrence(d, Transform::fromTranslation(Vec3(x, 0, 0)), name).value();
    if (fixed) EXPECT_TRUE(doc.setFixed(o, true).ok());
    return o;
}

double xOf(const AssemblyDocument& doc, OccurrenceId o) { return occAt(doc, o).placement.position.x(); }

}  // namespace

// Shaft R10 in a bushing with a bore of radius 10 + clearance.
struct ShaftCase {
    AssemblyDocument doc{"Shaft"};
    OccurrenceId bush = 0, shaft = 0;
    explicit ShaftCase(double clearance, double shaftZ) {
        const DefinitionId b = doc.addPart("Bushing", {bushing(20, 10 + clearance, 30), nullptr}).value();
        const DefinitionId s = doc.addPart("Shaft", {cylinder(0, 0, 0, 10, 50), nullptr}).value();
        bush = doc.addOccurrence(b, Transform::identity(), "Bushing").value();
        EXPECT_TRUE(doc.setFixed(bush, true).ok());
        shaft = doc.addOccurrence(s, Transform::fromTranslation(Vec3(0, 0, shaftZ)), "Shaft").value();
    }
};

TEST(AssemblyCollision, ShaftInBoreWithClearanceMovesAlongAxisWithoutCollision) {
    ShaftCase c(0.1, 60.0);  // the shaft is above the bushing (z 60..110), the bushing is z 0..30
    auto scene = CollisionScene::build(c.doc);
    ASSERT_TRUE(scene.ok()) << scene.error().message;
    CollisionMoveOptions o;
    o.mode = CollisionMode::Stop;
    // Through the whole bore and out: the shaft origin from z = 60 to z = -70 (the shaft z -70..-20 ends below the bushing).
    auto r = moveWithCollision(c.doc, scene.value(), {c.shaft}, Vec3::Zero(), Vec3(0, 0, -70), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    EXPECT_NEAR(r.value().fraction, 1.0, 1e-12);
    EXPECT_TRUE(r.value().contacts.empty());
    expectVecNear(occAt(c.doc, c.shaft).placement.position, Vec3(0, 0, -70), 1e-9);
    // A step with the shaft half inserted (z -20..30): no collision either.
    ShaftCase half(0.1, -20.0);
    auto s2 = CollisionScene::build(half.doc);
    ASSERT_TRUE(s2.ok());
    auto contacts = s2.value().findContacts();
    ASSERT_TRUE(contacts.ok());
    EXPECT_TRUE(contacts.value().empty());
}

TEST(AssemblyCollision, ShaftWithInterferenceIsDetected) {
    // Bore radius 9.99, shaft radius 10: the shaft is 0.01 mm too big. Inserted (z -10..40 through the bushing 0..30).
    ShaftCase c(-0.01, -10.0);
    auto scene = CollisionScene::build(c.doc);
    ASSERT_TRUE(scene.ok());
    auto contacts = scene.value().findContacts();
    ASSERT_TRUE(contacts.ok());
    ASSERT_EQ(contacts.value().size(), 1u);
    EXPECT_FALSE(contacts.value()[0].containment);
    // A small box fully inside a big one: no surface crosses, found as containment; the coincident-face case (a box
    // pressed 2 mm into another one of the same section) is found too.
    AssemblyDocument d2("Inside");
    const DefinitionId big = d2.addPart("Big", {box(0, 0, 0, 40, 40, 40), nullptr}).value();
    const DefinitionId small = d2.addPart("Small", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    ASSERT_TRUE(d2.addOccurrence(big, Transform::identity(), "Big").ok());
    ASSERT_TRUE(d2.addOccurrence(small, Transform::fromTranslation(Vec3(15, 15, 15)), "Small").ok());
    ASSERT_TRUE(d2.addOccurrence(small, Transform::fromTranslation(Vec3(60, 0, 0)), "S1").ok());
    ASSERT_TRUE(d2.addOccurrence(small, Transform::fromTranslation(Vec3(68, 0, 0)), "S2").ok());  // 2 mm into S1, same section
    ASSERT_TRUE(d2.addOccurrence(small, Transform::fromTranslation(Vec3(78, 0, 0)), "S3").ok());  // touches S2
    auto sc2 = CollisionScene::build(d2);
    ASSERT_TRUE(sc2.ok());
    auto c2 = sc2.value().findContacts();
    ASSERT_TRUE(c2.ok());
    ASSERT_EQ(c2.value().size(), 2u);
    EXPECT_TRUE(c2.value()[0].containment);
    EXPECT_EQ(c2.value()[0].nameB, "Small");
    EXPECT_FALSE(c2.value()[1].containment);  // found by the crossing faces of the pressed-in box
    EXPECT_EQ(c2.value()[1].nameA, "S1");  // S3 touching S2 is not a collision
}

TEST(AssemblyCollision, ShaftWithInterferenceStopsAtTheBore) {
    // The shaft (r 10) is above the bushing with the bore r 9.99: it stops with its end face at the top face z = 30.
    ShaftCase c(-0.01, 60.0);
    auto scene = CollisionScene::build(c.doc);
    ASSERT_TRUE(scene.ok());
    CollisionMoveOptions o;
    auto r = moveWithCollision(c.doc, scene.value(), {c.shaft}, Vec3::Zero(), Vec3(0, 0, -40), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().blocked);
    EXPECT_NEAR(occAt(c.doc, c.shaft).placement.position.z(), 30.0, kPos);
    EXPECT_NEAR(r.value().fraction, 30.0 / 100.0, 1e-6);
    ASSERT_FALSE(r.value().contacts.empty());
    EXPECT_EQ(r.value().contacts[0].nameA == "Bushing" || r.value().contacts[0].nameB == "Bushing", true);
}

TEST(AssemblyCollision, StopAtContactIsAtTheAnalyticDistance) {
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    addBox(s.doc, "B", 14.5, 10, true);  // gap 4.5 in x
    s.build();
    CollisionMoveOptions o;
    o.mode = CollisionMode::Stop;
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(10, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, a), 4.5, kPos);
    EXPECT_NEAR(r.value().fraction, 0.45, 1e-5);
    ASSERT_EQ(r.value().contacts.size(), 1u);
    // Clearance: stops 1 mm before the contact.
    Scene s2;
    const OccurrenceId a2 = addBox(s2.doc, "A", 0);
    addBox(s2.doc, "B", 14.5, 10, true);
    CollisionOptions co;
    co.clearance = 1.0;
    s2.build(co);
    auto r2 = moveWithCollision(s2.doc, s2.scene, {a2}, Vec3::Zero(), Vec3(10, 0, 0), o);
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    EXPECT_NEAR(xOf(s2.doc, a2), 3.5, kPos);
}

TEST(AssemblyCollision, HighlightReportsTheCollisionAndDoesNotLimit) {
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    addBox(s.doc, "B", 14.5, 10, true);
    s.build();
    CollisionMoveOptions o;
    o.mode = CollisionMode::Highlight;
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(8, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, a), 8.0, 1e-9);
    ASSERT_EQ(r.value().contacts.size(), 1u);
    EXPECT_EQ(r.value().contacts[0].nameA, "A");
    EXPECT_EQ(r.value().contacts[0].nameB, "B");
    // Off: nothing is reported.
    o.mode = CollisionMode::Off;
    auto r2 = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(9, 0, 0), o);
    ASSERT_TRUE(r2.ok());
    EXPECT_TRUE(r2.value().contacts.empty());
    EXPECT_NEAR(xOf(s.doc, a), 9.0, 1e-9);
}

TEST(AssemblyCollision, FastMoveDoesNotTunnelThroughAThinPlate) {
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    // A plate 1 mm thick at x = 30..31.
    const DefinitionId plate = s.doc.addPart("Plate", {box(0, 0, 0, 1, 10, 10), nullptr}).value();
    const OccurrenceId p = s.doc.addOccurrence(plate, Transform::fromTranslation(Vec3(30, 0, 0)), "Plate").value();
    ASSERT_TRUE(s.doc.setFixed(p, true).ok());
    s.build();
    CollisionMoveOptions o;
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(100, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, a), 20.0, kPos);  // the box front x = 30 meets the plate
}

TEST(AssemblyCollision, PushedBoxMovesByTheMoveMinusTheGap) {
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    const OccurrenceId b = addBox(s.doc, "B", 12);  // gap 2
    s.build();
    CollisionMoveOptions o;
    o.physical = true;
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(7, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, a), 7.0, 1e-9);
    EXPECT_NEAR(xOf(s.doc, b), 12.0 + (7.0 - 2.0), kPos);
    ASSERT_EQ(r.value().pushed.size(), 1u);
    EXPECT_EQ(r.value().pushed[0], b);
    // Frictionless: the push has no component across the move.
    EXPECT_NEAR(occAt(s.doc, b).placement.position.y(), 0.0, 1e-9);
    EXPECT_NEAR(occAt(s.doc, b).placement.position.z(), 0.0, 1e-9);
    // Not reached: a move shorter than the gap pushes nothing.
    Scene s2;
    const OccurrenceId a2 = addBox(s2.doc, "A", 0);
    const OccurrenceId b2 = addBox(s2.doc, "B", 12);
    s2.build();
    auto r2 = moveWithCollision(s2.doc, s2.scene, {a2}, Vec3::Zero(), Vec3(1.5, 0, 0), o);
    ASSERT_TRUE(r2.ok());
    EXPECT_TRUE(r2.value().pushed.empty());
    EXPECT_NEAR(xOf(s2.doc, b2), 12.0, 1e-12);
}

TEST(AssemblyCollision, ChainOfBoxesIsPushedInOrder) {
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    const OccurrenceId b = addBox(s.doc, "B", 11);  // gap 1
    const OccurrenceId c = addBox(s.doc, "C", 22);  // gap 1
    s.build();
    CollisionMoveOptions o;
    o.physical = true;
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(6, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, b), 11.0 + 5.0, kPos);  // A moved 6: B by 6 - 1
    EXPECT_NEAR(xOf(s.doc, c), 22.0 + 4.0, kPos);  // C by 6 - 1 - 1
    EXPECT_EQ(r.value().pushed.size(), 2u);
}

TEST(AssemblyCollision, PushAgainstFixedWallStopsTheMove) {
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    const OccurrenceId b = addBox(s.doc, "B", 12);               // gap 2 to A
    addBox(s.doc, "Wall", 25, 10, true);                        // gap 3 from B
    s.build();
    CollisionMoveOptions o;
    o.physical = true;
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(20, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, b), 15.0, kPos);  // B moved 3 up to the wall
    EXPECT_NEAR(xOf(s.doc, a), 5.0, kPos);   // A moved 2 + 3
    EXPECT_NEAR(r.value().fraction, 0.25, 1e-5);
}

TEST(AssemblyCollision, PushIsAlongTheNormalOfASlopedFace) {
    // B is a wedge with the face x - z = 12 sloped 45 degrees to the move. The lower front edge of A (10, 0) meets
    // it after a move of 2; further, the penetration along the face normal is (move - 2)/sqrt2 and the frictionless push
    // sends B along the normal (1, 0, -1)/sqrt2 by that depth: (delta/2, 0, -delta/2), delta = move - 2.
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    BRepBuilderAPI_MakePolygon poly;
    poly.Add(gp_Pnt(12, 0, 0));
    poly.Add(gp_Pnt(30, 0, 18));
    poly.Add(gp_Pnt(30, 0, 0));
    poly.Close();
    const TopoDS_Shape wedge = BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(poly.Wire()).Face(), gp_Vec(0, 10, 0)).Shape();
    ASSERT_NEAR(volumeOf(wedge), 0.5 * 18 * 18 * 10, 1e-6);
    const DefinitionId wd = s.doc.addPart("Wedge", {wedge, nullptr}).value();
    const OccurrenceId w = s.doc.addOccurrence(wd, Transform::identity(), "Wedge").value();
    s.build();
    CollisionMoveOptions o;
    o.physical = true;
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(6, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    const double delta = 6.0 - 2.0;
    expectVecNear(occAt(s.doc, w).placement.position, Vec3(delta / 2, 0, -delta / 2), 1e-4);
}

TEST(AssemblyCollision, PushedBodyKeepsItsMates) {
    // B is mated to slide along x only (a concentric-free setup: a rail is not available, so a distance mate to a fixed
    // plate keeps B at the plate: B moves in the plane of the mate). A pushes B in x and in y: B follows in x only.
    Scene s;
    const DefinitionId plateDef = s.doc.addPart("Plate", {box(0, 0, -5, 200, 100, 5), nullptr}).value();
    const OccurrenceId plate = s.doc.addOccurrence(plateDef, Transform::identity(), "Plate").value();
    ASSERT_TRUE(s.doc.setFixed(plate, true).ok());
    const TopoDS_Shape blockShape = box(0, 0, 0, 10, 10, 10);
    const DefinitionId blockDef = s.doc.addPart("Block", {blockShape, nullptr}).value();
    const OccurrenceId a = s.doc.addOccurrence(blockDef, Transform::fromTranslation(Vec3(10, 40, 0)), "A").value();
    const OccurrenceId b = s.doc.addOccurrence(blockDef, Transform::fromTranslation(Vec3(32, 40, 0)), "B").value();
    // B stays on the plate (its bottom face on the plate top z = 0): z and the tilt are fixed, x and y free.
    auto m = s.doc.addMate(MateSpec::coincident(faceRef(b, horizontalFace(blockShape, 0, -1)),
                                                faceRef(plate, horizontalFace(box(0, 0, -5, 200, 100, 5), 0, 1))));
    ASSERT_TRUE(m.ok()) << m.error().message;
    ASSERT_TRUE(s.doc.solve().ok());
    s.build();
    CollisionMoveOptions o;
    o.physical = true;
    // A moves in +x by 20 (gap to B 12): B must go 8 further in x.
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(30, 40, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, b), 32.0 + 8.0, kPos);
    EXPECT_NEAR(occAt(s.doc, b).placement.position.z(), 0.0, 1e-8);  // the mate holds B on the plate
}

TEST(AssemblyCollision, PreexistingCollisionDoesNotFreezeTheMove) {
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    addBox(s.doc, "B", 8, 10, true);  // overlaps A by 2 at the start
    addBox(s.doc, "C", 60, 10, true);
    s.build();
    CollisionMoveOptions o;
    // Moving away from B toward C: not blocked by B, blocked by C at x = 50.
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(55, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().baseline.size(), 1u);
    EXPECT_TRUE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, a), 50.0, kPos);
}

TEST(AssemblyCollision, SettingsAreSavedInTheDocument) {
    AssemblyDocument doc("Settings");
    EXPECT_EQ(doc.collision(), CollisionSettings{});
    auto text0 = doc.toJson();
    ASSERT_TRUE(text0.ok());
    EXPECT_EQ(text0.value().find("\"collision\""), std::string::npos);  // default is not written

    CollisionSettings cs;
    cs.mode = CollisionMode::Stop;
    cs.physical = true;
    cs.sound = false;
    ASSERT_TRUE(doc.setCollision(cs).ok());
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    EXPECT_GE(AssemblyDocument::kFormatVersion, 16);
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().document.collision(), cs);
    // The file after a round trip is the same text.
    auto again = loaded.value().document.toJson();
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value(), text.value());

    // An older file (version 13, no field) reads with the defaults.
    auto j = nlohmann::json::parse(text0.value());
    j["version"] = 13;
    auto old = AssemblyDocument::fromJson(j.dump(), {});
    ASSERT_TRUE(old.ok()) << old.error().message;
    EXPECT_EQ(old.value().document.collision(), CollisionSettings{});
    EXPECT_TRUE(old.value().report.migrated);

    // Errors: unknown mode, a field that is not an object.
    auto bad = nlohmann::json::parse(text.value());
    bad["collision"]["mode"] = "bounce";
    EXPECT_EQ(AssemblyDocument::fromJson(bad.dump(), {}).error().code, ErrorCode::ParseError);
    bad["collision"] = 3;
    EXPECT_EQ(AssemblyDocument::fromJson(bad.dump(), {}).error().code, ErrorCode::ParseError);
    // A newer version is refused.
    auto newer = nlohmann::json::parse(text.value());
    newer["version"] = AssemblyDocument::kFormatVersion + 1;
    EXPECT_EQ(AssemblyDocument::fromJson(newer.dump(), {}).error().code, ErrorCode::Unsupported);
    EXPECT_EQ(std::string(toString(CollisionMode::Highlight)), "highlight");
    EXPECT_EQ(collisionModeFromString("stop"), CollisionMode::Stop);
    EXPECT_FALSE(collisionModeFromString("x").has_value());
}

TEST(AssemblyCollision, Errors) {
    Scene s;
    const OccurrenceId a = addBox(s.doc, "A", 0);
    s.build();
    CollisionMoveOptions o;
    o.tolerance = 0;
    EXPECT_EQ(moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(1, 0, 0), o).error().code, ErrorCode::InvalidInput);
    o = CollisionMoveOptions{};
    o.maxSteps = 0;
    EXPECT_EQ(moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(1, 0, 0), o).error().code, ErrorCode::InvalidInput);
    o = CollisionMoveOptions{};
    EXPECT_EQ(moveWithCollision(s.doc, s.scene, {}, Vec3::Zero(), Vec3(1, 0, 0), o).error().code, ErrorCode::InvalidInput);
    CollisionOptions bad;
    bad.deflection = 0;
    EXPECT_EQ(CollisionScene::build(s.doc, bad).error().code, ErrorCode::InvalidInput);
    // A fixed component cannot be dragged.
    ASSERT_TRUE(s.doc.setFixed(a, true).ok());
    EXPECT_FALSE(moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(1, 0, 0), o).ok());
    // The scene of another set of occurrences is refused.
    AssemblyDocument other("Other");
    EXPECT_EQ(s.scene.sync(other).error().code, ErrorCode::InvalidInput);
}

TEST(AssemblyCollision, PushedBodyMatedToThePusherDoesNotDragItBack) {
    // A and B stand on a fixed plate (bottom faces on its top) and their front faces (y = 40) are mated to each other:
    // the relative motion along x is free. A is dragged, B is pushed; B's mate to A must not pull A back.
    Scene s;
    const TopoDS_Shape plateShape = box(0, 0, -5, 200, 100, 5);
    const DefinitionId plateDef = s.doc.addPart("Plate", {plateShape, nullptr}).value();
    const OccurrenceId plate = s.doc.addOccurrence(plateDef, Transform::identity(), "Plate").value();
    ASSERT_TRUE(s.doc.setFixed(plate, true).ok());
    const TopoDS_Shape blockShape = box(0, 0, 0, 10, 10, 10);
    const DefinitionId blockDef = s.doc.addPart("Block", {blockShape, nullptr}).value();
    const OccurrenceId a = s.doc.addOccurrence(blockDef, Transform::fromTranslation(Vec3(10, 40, 0)), "A").value();
    const OccurrenceId b = s.doc.addOccurrence(blockDef, Transform::fromTranslation(Vec3(32, 40, 0)), "B").value();
    const std::uint32_t bottom = horizontalFace(blockShape, 0, -1);
    const std::uint32_t top = horizontalFace(plateShape, 0, 1);
    ASSERT_TRUE(s.doc.addMate(MateSpec::coincident(faceRef(a, bottom), faceRef(plate, top))).ok());
    ASSERT_TRUE(s.doc.addMate(MateSpec::coincident(faceRef(b, bottom), faceRef(plate, top))).ok());
    auto front = findFace(blockShape, [](const BRepAdaptor_Surface& surf, const TopoDS_Face& f) {
        if (surf.GetType() != GeomAbs_Plane) return false;
        const gp_Ax3 ax = surf.Plane().Position();
        gp_Dir n = ax.XDirection().Crossed(ax.YDirection());
        if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
        return std::abs(n.Y() + 1.0) < 1e-9;
    });
    ASSERT_TRUE(front.has_value());
    ASSERT_TRUE(s.doc.addMate(MateSpec::coincident(faceRef(a, *front), faceRef(b, *front))).ok());
    ASSERT_TRUE(s.doc.solve().ok());
    s.build();
    CollisionMoveOptions o;
    o.physical = true;
    auto r = moveWithCollision(s.doc, s.scene, {a}, Vec3::Zero(), Vec3(30, 40, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, a), 30.0, 1e-6);
    EXPECT_NEAR(xOf(s.doc, b), 32.0 + (30.0 - 10.0 - 12.0), 5e-5);  // A moved 20, the gap was 12
}

TEST(AssemblyCollision, FreeBodiesMatedToEachOtherPushThroughTheContact) {
    // Two free blocks whose top and front faces are coplanar: the pair has one relative degree of freedom (x). The
    // solver takes the mated block along a little when the other is dragged, so both "moved"; the one that went
    // less is pushed.
    Scene s;
    const TopoDS_Shape blockShape = box(0, 0, 0, 10, 10, 10);
    const DefinitionId blockDef = s.doc.addPart("Block", {blockShape, nullptr}).value();
    const OccurrenceId a = s.doc.addOccurrence(blockDef, Transform::fromTranslation(Vec3(0, 0, 0)), "A").value();
    const OccurrenceId b = s.doc.addOccurrence(blockDef, Transform::fromTranslation(Vec3(22, 0, 0)), "B").value();
    const std::uint32_t top = horizontalFace(blockShape, 10, 1);
    ASSERT_TRUE(s.doc.addMate(MateSpec::coincident(faceRef(b, top), faceRef(a, top))).ok());
    auto front = findFace(blockShape, [](const BRepAdaptor_Surface& surf, const TopoDS_Face& f) {
        if (surf.GetType() != GeomAbs_Plane) return false;
        const gp_Ax3 ax = surf.Plane().Position();
        gp_Dir n = ax.XDirection().Crossed(ax.YDirection());
        if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
        return std::abs(n.Y() + 1.0) < 1e-9;
    });
    ASSERT_TRUE(front.has_value());
    ASSERT_TRUE(s.doc.addMate(MateSpec::coincident(faceRef(b, *front), faceRef(a, *front))).ok());
    ASSERT_TRUE(s.doc.solve().ok());
    s.build();
    CollisionMoveOptions o;
    o.physical = true;
    auto r = moveWithCollision(s.doc, s.scene, {b}, Vec3(0, 0, 0), Vec3(22 - 20, 0, 0), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    EXPECT_NEAR(xOf(s.doc, b), 2.0, 1e-3);   // dragged by 20
    EXPECT_NEAR(xOf(s.doc, a), -8.0, 1e-3);  // touching: a's right face (x + 10) on b's left face (2); gap was 12
}

TEST(AssemblyCollision, ExactFitAndContactAreNotCollisions) {
    // Shaft r 10 in a bore r 10 (zero clearance), inserted: no pair, and the move along the axis is free.
    ShaftCase fit(0.0, -10.0);
    auto scene = CollisionScene::build(fit.doc);
    ASSERT_TRUE(scene.ok());
    auto contacts = scene.value().findContacts();
    ASSERT_TRUE(contacts.ok()) << contacts.error().message;
    EXPECT_TRUE(contacts.value().empty());
    CollisionMoveOptions o;
    auto r = moveWithCollision(fit.doc, scene.value(), {fit.shaft}, Vec3::Zero(), Vec3(0, 0, 40), o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_FALSE(r.value().blocked);
    EXPECT_NEAR(occAt(fit.doc, fit.shaft).placement.position.z(), 40.0, 1e-9);
    // Cubes sharing an edge only.
    Scene s;
    addBox(s.doc, "A", 0);
    const DefinitionId d = s.doc.addPart("E", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    s.doc.addOccurrence(d, Transform::fromTranslation(Vec3(10, 10, 0)), "E").value();
    s.build();
    auto edge = s.scene.findContacts();
    ASSERT_TRUE(edge.ok()) << edge.error().message;
    EXPECT_TRUE(edge.value().empty());
}

TEST(AssemblyCollision, HundredthsOfAMillimetreDecideTheFit) {
    // Shaft r 10.005 (diameter 20.01) through a bushing of height 30 with a bore r 10: the common volume is pi/4 (20.01^2 - 20^2) 30.
    AssemblyDocument doc("Fit");
    const DefinitionId b = doc.addPart("Bushing", {bushing(20, 10, 30), nullptr}).value();
    const DefinitionId s = doc.addPart("Shaft", {cylinder(0, 0, 0, 10.005, 50), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(b, Transform::identity(), "Bushing").ok());
    ASSERT_TRUE(doc.addOccurrence(s, Transform::fromTranslation(Vec3(0, 0, -10)), "Shaft").ok());
    auto scene = CollisionScene::build(doc);
    ASSERT_TRUE(scene.ok());
    auto contacts = scene.value().findContacts();
    ASSERT_TRUE(contacts.ok()) << contacts.error().message;
    ASSERT_EQ(contacts.value().size(), 1u);
    EXPECT_NEAR(contacts.value()[0].volume, kPi / 4.0 * (20.01 * 20.01 - 20.0 * 20.0) * 30.0, 1e-3);
    // Shaft r 9.995 (diameter 19.99): clear.
    ShaftCase loose(0.005, -10.0);
    auto sc2 = CollisionScene::build(loose.doc);
    ASSERT_TRUE(sc2.ok());
    auto c2 = sc2.value().findContacts();
    ASSERT_TRUE(c2.ok()) << c2.error().message;
    EXPECT_TRUE(c2.value().empty());
}

TEST(AssemblyCollision, SlightlyPressedFaceIsFound) {
    // Boxes 10 x 10 x 10 overlapping by 1e-4 across the whole face: 0.01 mm^3.
    Scene s;
    addBox(s.doc, "A", 0);
    addBox(s.doc, "B", 10.0 - 1e-4);
    s.build();
    auto c = s.scene.findContacts();
    ASSERT_TRUE(c.ok()) << c.error().message;
    ASSERT_EQ(c.value().size(), 1u);
    EXPECT_NEAR(c.value()[0].volume, 0.01, 1e-6);
}
