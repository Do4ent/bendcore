#pragma once

// Collision detection while a component is dragged and physical movement (docs/assembly/COLLISION.md):
// a BVH of the tessellation triangles of every part (BRepExtrema_ShapeProximity) is tested on every step
// of the move; the move stops at the contact, the colliding components are reported, or the component
// pushes the other movable components through the contact (frictionless, mates kept by the solver).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/solver.hpp>

#include <Bnd_Box.hxx>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

struct CollisionOptions {
    // Tessellation of the parts (mm, rad). Two surfaces closer than about the deflection are not
    // told apart: a clearance of 0.1 mm needs deflection well below 0.1.
    double deflection = 0.01;
    double angularDeflection = 0.5;
    // Two parts closer than clearance count as colliding (0 - only surfaces that cross).
    double clearance = 0.0;
    // Bodies that overlap without crossing triangles (one inside the other, faces coinciding on the whole
    // overlap) are found by testing sample points of each against the other: a collision too.
    bool detectContainment = true;
    // Exact rule of the clearance == 0 mode (docs/assembly/COLLISION.md, section 2.2): parts closer than
    // contactTolerance are in contact, and a contact is a collision only when the common part of the two
    // bodies is larger than volumeTolerance (mm^3) or its mean thickness 2 V / A exceeds contactTolerance (a
    // corner pressed into a face). A fit with zero clearance, a face or an edge contact are not collisions.
    double contactTolerance = 1e-6;
    double volumeTolerance = 1e-6;
};

// A colliding pair of parts. Parts of one top-level occurrence are one rigid body and are not tested
// against each other (unless the occurrence is a flexible subassembly).
struct CollisionContact {
    std::size_t a = 0;  // indices into CollisionScene::part
    std::size_t b = 0;
    OccurrencePath pathA;
    OccurrencePath pathB;
    std::string nameA;
    std::string nameB;
    bool containment = false;  // the bodies overlap although no triangles cross (one inside the other, or coincident faces)
    double volume = 0.0;       // volume of the common part, mm^3; 0 when it was not computed (clearance mode, failed boolean)
    std::string note;          // reason the pair is reported without a volume (the boolean operation failed), empty otherwise
    Vec3 point = Vec3::Zero();  // centre of the common region of the boxes, world frame
};

// The parts of the document in the world frame with their tessellation and boxes. Built once (a drag
// begins), then follows the poses of the document with sync().
class CollisionScene {
public:
    // Errors: the expansion of the document (placedParts), OperationFailed (a part cannot be tessellated).
    static kernel::Result<CollisionScene> build(const AssemblyDocument& document, const CollisionOptions& options = {});

    std::size_t partCount() const noexcept { return parts_.size(); }
    const PlacedOccurrence& part(std::size_t i) const { return parts_[i].placed; }
    const CollisionOptions& options() const noexcept { return options_; }
    // Half of the smallest box dimension over all parts (mm), 0 when there are no parts.
    double smallestFeature() const noexcept { return smallest_; }

    // Moves the parts to the current placements of the document (the occurrences must be the ones
    // the scene was built from: a changed set of occurrences is an error InvalidInput).
    Status sync(const AssemblyDocument& document);
    // Remembers the current poses: movedSinceMark() lists the parts that differ from them.
    void mark();
    std::vector<std::size_t> movedSinceMark() const;
    // Parts of the top-level occurrence.
    std::vector<std::size_t> partsOf(OccurrenceId topLevel) const;
    // World pose of a part (the placement of its occurrence times the shape's location).
    const Transform& pose(std::size_t i) const { return parts_[i].world; }
    const Transform& markedPose(std::size_t i) const { return parts_[i].marked; }
    // Centre of the box of the part at its pose.
    Vec3 centre(std::size_t i) const;

    // Collisions of every part with every other part. `volumes` false: the contacts carry no common volume,
    // which lets a penetration be proved by a point of one body inside the other without a boolean operation.
    kernel::Result<std::vector<CollisionContact>> findContacts() const;
    // Collisions of the given parts with all the others (each pair once).
    kernel::Result<std::vector<CollisionContact>> findContacts(const std::vector<std::size_t>& movers, bool volumes = true) const;
    // The pair a-b; false - no collision.
    kernel::Result<bool> pairCollides(std::size_t a, std::size_t b, CollisionContact* out = nullptr, bool volumes = true) const;
    // True when the pair is tested at all (different bodies, or a flexible subassembly).
    bool testable(std::size_t a, std::size_t b) const noexcept;
    // Do two placed shapes collide by the rules of the options of the scene (also used to test a shape moved
    // away from its part). Fills `containment`, `volume` and `note` of `out` when it collides; with `volumes`
    // false (or no `out`) the volume may stay 0.
    kernel::Result<bool> shapesOverlap(const TopoDS_Shape& a, const TopoDS_Shape& b, CollisionContact* out = nullptr,
                                       bool volumes = true) const;
    // Number of boolean operations made by the scene (verdicts are cached by the two shapes and their
    // relative position).
    std::size_t booleanCount() const noexcept { return booleans_; }

private:
    struct Verdict {
        bool hit = false;
        double volume = 0.0;
        std::string note;
    };
    // The two shapes (TShape addresses) and the 3 x 4 matrix of the position of b in the frame of a, rounded.
    using VerdictKey = std::array<std::int64_t, 14>;
    struct Part {
        PlacedOccurrence placed;  // placed.shape follows the pose
        TopoDS_Shape initialShape;
        Transform initialWorld;
        Transform world;
        Transform marked;
        Transform reference;  // worldPlacement of the path at build
        Bnd_Box initialBox;  // world box at build
        Bnd_Box box;         // at the pose, enlarged by the deflection and the clearance
        bool flexible = false;
    };
    void applyPose(Part& p, const Transform& world);

    std::vector<Part> parts_;
    CollisionOptions options_;
    double smallest_ = 0.0;
    mutable std::map<VerdictKey, Verdict> verdicts_;
    mutable std::size_t booleans_ = 0;
};

struct CollisionMoveOptions {
    // Stop - the move ends at the contact; Highlight - the move is not limited, the colliding pairs are
    // reported; Off - no detection (physical movement still works when `physical`).
    CollisionMode mode = CollisionMode::Stop;
    // Pushing: a colliding movable component is moved out along the contact normal (the least translation
    // among the normals of the faces in contact and the direction of the move); a push that cannot be made
    // (fixed component, the mates of the pushed one) stops the move.
    bool physical = false;
    CollisionOptions detect;
    SolverOptions solver;
    // Longest part of the move tested without a step in between (mm); 0 - a quarter of the smallest
    // dimension of the parts. The move is cut into at most maxSteps steps.
    double maxStep = 0.0;
    int maxSteps = 64;
    // The stop position is found to this accuracy along the move (mm).
    double tolerance = 1e-6;
    int maxPushPasses = 16;
    // Pairs that collide at the start are ignored while they are not pushed apart (a component that
    // starts in a collision can be moved out). Empty/null - computed at the start of the move.
    const std::vector<CollisionContact>* baseline = nullptr;
};

struct CollisionMoveResult {
    DocumentSolveReport solve;      // the last solution of the accepted state
    double fraction = 1.0;          // accepted part of the move, 0..1
    bool blocked = false;           // the move ended before the target
    // Highlight: the pairs colliding in the final state (not in the baseline). Stop or blocked push: the pairs
    // that stopped the move (colliding just beyond the stop position).
    std::vector<CollisionContact> contacts;
    std::vector<CollisionContact> baseline;  // pairs colliding at the start
    std::vector<OccurrenceId> pushed;        // occurrences moved by the contact, in order of pushing
    Vec3 grabbed = Vec3::Zero();             // the grabbed point (world) in the final state
    std::size_t evaluations = 0;             // solutions with a collision check
};

// Moves the point localPoint of the component (a top-level occurrence or a part of a flexible
// subassembly, as in AssemblyDocument::dragComponent) to `target` with the mates kept and the collision
// rules of the options. `document` receives the final state; `scene` must follow it (it is synced).
// Errors: as dragComponent, InvalidInput (negative tolerances, maxSteps < 1), OperationFailed (tessellation).
kernel::Result<CollisionMoveResult> moveWithCollision(AssemblyDocument& document, CollisionScene& scene,
                                                      const OccurrencePath& component, const Vec3& localPoint,
                                                      const Vec3& target, const CollisionMoveOptions& options = {});

}  // namespace bendcore::assembly_v2
