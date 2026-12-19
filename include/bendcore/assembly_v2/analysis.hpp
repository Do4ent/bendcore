#pragma once

// Level-2 assembly analysis (docs/assembly/ANALYSIS.md): mass, centre of mass and inertia tensor with
// nested subassemblies, configurations and suppression; clearances between components and groups;
// coaxiality of holes of different parts. The level-2 interference check is in interference.hpp.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/kernel/mass_properties.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

// ---- mass (section 1)

// Report node: a part occurrence or a subassembly occurrence, properties in the world frame.
struct MassNode {
    OccurrencePath path;      // occurrence path; for a subassembly, the path of the subassembly itself
    std::string pathName;     // occurrence names joined with '/'
    DefinitionId definition = 0;
    DefinitionKind kind = DefinitionKind::Part;
    int level = 0;            // 0 - top-level occurrence
    std::size_t parts = 0;    // parts in the node (1 for a part)
    bool overridden = false;  // the mass of the part is given (purchased item)
    double volume = 0.0;      // mm^3 (sum over the parts for a subassembly; shape volume for a purchased item)
    // Mass, centre of mass, inertia tensor; empty when some part of the node has neither a density
    // nor a given mass (missing).
    std::optional<kernel::MassProperties> mass;
    std::vector<std::string> missing;  // parts without a mass: pathName
};

struct AssemblyMassReport {
    // Sum over the parts with a known mass (parallel axis theorem); empty when there are none.
    std::optional<kernel::MassProperties> total;
    bool complete = true;      // the mass of every part is known
    double volume = 0.0;       // mm^3, all parts
    double area = 0.0;         // mm^2
    std::size_t parts = 0;
    std::vector<std::string> missing;  // pathName of the parts without a mass
    // Nodes in traversal order: a subassembly, then its components. Suppressed occurrences are left out.
    std::vector<MassNode> nodes;
};

// The expansion of the document (placedParts) handles nested subassemblies, suppression and the active configuration;
// a part with neither a density nor a given mass goes to missing. The mass of a part with massOverride is
// the given one, the tensor has the shape of a uniform body of the same shape, the centre of mass is centerOfMassOverride
// (part frame) or the volume centre. Units: kg, mm, kg*mm^2.
// Errors: InvalidInput (a part without a body, density <= 0), InvalidShape, OperationFailed.
kernel::Result<AssemblyMassReport> computeAssemblyMass(const AssemblyDocument& document);

// ---- clearances (section 2)

// Group of components: occurrences (a path of any length; a subassembly means all its parts).
struct ClearanceGroup {
    std::string name;
    std::vector<OccurrencePath> members;
};

struct ClearanceOptions {
    double threshold = 1.0;        // mm: a smaller distance is a violation
    // Empty list: every part is its own group. Otherwise only the listed groups; a part
    // cannot be in two groups.
    std::vector<ClearanceGroup> groups;
    bool includeSameTopLevel = true;  // without groups: pairs of parts of one top-level subassembly
    // Pairs at zero distance (touching or overlapping) are of kind Contact; false leaves them out of the list.
    bool includeContacts = false;
    double contactTolerance = 1e-6;   // mm: a distance not above it is a Contact
    bool parallelPairs = true;
};

enum class ClearanceKind { Violation, Contact };
const char* toString(ClearanceKind kind) noexcept;

struct ClearanceBody {
    std::string name;                  // name of the group or pathName of the part
    std::vector<OccurrencePath> paths; // parts of the body
};

struct ClearancePair {
    std::size_t a = 0;  // indices into ClearanceReport::bodies
    std::size_t b = 0;
    ClearanceKind kind = ClearanceKind::Violation;
    double distance = 0.0;  // mm
    Vec3 pointA = Vec3::Zero();  // closest points, world frame
    Vec3 pointB = Vec3::Zero();
};

struct ClearanceReport {
    std::vector<ClearanceBody> bodies;
    std::vector<ClearancePair> pairs;  // ascending distance
    std::size_t totalPairs = 0;        // n(n-1)/2 taking includeSameTopLevel into account
    std::size_t candidatePairs = 0;    // boxes closer than the threshold
    std::size_t violations = 0;
    std::size_t contacts = 0;
    // Smallest distance among the checked pairs; empty when there was nothing to check.
    std::optional<double> minimum;
};

// Errors: InvalidInput (threshold < 0, empty group, path not found, a part in two groups), errors
// of the expansion and of OCCT.
kernel::Result<ClearanceReport> checkClearance(const AssemblyDocument& document, const ClearanceOptions& options = {});

struct MinimumDistance {
    double distance = 0.0;  // mm; 0 - touching or overlapping
    Vec3 pointA = Vec3::Zero();
    Vec3 pointB = Vec3::Zero();
};

// Smallest distance between two groups (no threshold). Errors as in checkClearance.
kernel::Result<MinimumDistance> minimumDistance(const AssemblyDocument& document, const ClearanceGroup& a,
                                                const ClearanceGroup& b);

// ---- hole coaxiality (section 3)

struct CoaxialityOptions {
    double tolerance = 0.1;          // mm: a larger axis offset is a deviation
    double angleTolerance = 0.5;     // degrees: a larger non-parallelism is a deviation
    double diameterTolerance = 1e-3; // mm: a larger diameter difference means different diameters
    // A pair of holes is a candidate when the axes make an angle of at most matchAngle (degrees) and
    // the offset is at most searchDistance (mm; 0 means the larger of the radii).
    double matchAngle = 5.0;
    double searchDistance = 0.0;
    // A hole is cylindrical faces with material outside and an angular coverage of at least minCoverage
    // (radians; the others - fillets and slot ends - are not holes).
    double minCoverage = 3.1;
    bool includeSameTopLevel = true;  // pairs of parts of one top-level subassembly
    bool reportAligned = true;        // the report includes the pairs within tolerance too (ok)
};

struct Hole {
    OccurrencePath path;     // the part
    std::string pathName;
    std::vector<std::uint32_t> faces;  // face indices of the part (TopExp::MapShapes)
    Vec3 point = Vec3::Zero();         // point of the axis, world frame (middle of the hole along the axis)
    Vec3 direction = Vec3::UnitZ();    // axis, unit vector
    double radius = 0.0;
    double length = 0.0;               // extent along the axis, mm
};

struct CoaxialPair {
    std::size_t a = 0;  // indices into CoaxialityReport::holes
    std::size_t b = 0;
    double offset = 0.0;       // mm: offset of the axes
    double angle = 0.0;        // degrees: angle between the axes (0..90)
    double diameterA = 0.0;
    double diameterB = 0.0;
    bool offsetExceeded = false;
    bool angleExceeded = false;
    bool diameterDiffers = false;
    bool ok() const { return !offsetExceeded && !angleExceeded && !diameterDiffers; }
};

struct CoaxialityReport {
    std::vector<Hole> holes;
    std::vector<CoaxialPair> pairs;  // order: by offset descending
    std::size_t deviations = 0;      // pairs with a deviation
};

kernel::Result<CoaxialityReport> checkCoaxiality(const AssemblyDocument& document, const CoaxialityOptions& options = {});

}  // namespace bendcore::assembly_v2
