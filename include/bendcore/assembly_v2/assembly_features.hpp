#pragma once

// Data of the assembly features (cut, hole, fillet, chamfer) and of hole series (B3, format v24,
// docs/assembly/ASSEMBLY_FEATURES.md). Included by assembly_document.hpp after GeometryRef.
// Assembly features live in the assembly document only: the part documents never change; the
// machined shapes are derived per component from the placements. A hole series is different: it
// writes a hole operation into the document of every part of the stack and links it to the series.

#ifndef BENDCORE_ASSEMBLY_FEATURES_AFTER_GEOMETRY_REF
#error "include <bendcore/assembly_v2/assembly_document.hpp> instead"
#endif

namespace bendcore::assembly_v2 {

enum class AssemblyFeatureKind { Cut, Hole, Fillet, Chamfer };
const char* toString(AssemblyFeatureKind kind) noexcept;
std::optional<AssemblyFeatureKind> assemblyFeatureKindFromString(std::string_view text) noexcept;

// Where a cut or a hole starts: on a planar face of a component (the frame follows the component),
// offset by (u, v) from the centre of the face, or a frame given in the world. The tool goes
// against the normal (into the material).
struct FeaturePlacement {
    std::optional<GeometryRef> face;
    double u = 0.0, v = 0.0;
    Vec3 origin = Vec3::Zero();    // used without a face, world
    Vec3 normal = Vec3::UnitZ();   // used without a face, world, outward
    Vec3 xAxis = Vec3::UnitX();    // used without a face, world
};

// Sketch (v32): an arbitrary closed profile (AssemblyFeature::sketch), e.g. vertex lists, circles or
// the data of a graphical sketch editor. A hole by a sketch is a cut with a profile of circles.
enum class CutProfile { Rectangle, Circle, Sketch };
enum class AssemblyHoleType { Simple, Counterbore, Countersink };

struct AssemblyFeature {
    std::string id;    // "AsmFeature001"
    std::string name;  // empty: the id
    AssemblyFeatureKind kind = AssemblyFeatureKind::Cut;
    bool suppressed = false;
    // Components that are machined (a subassembly occurrence: all its parts). Fillet and chamfer
    // take the components of their edges, so `targets` is ignored for them.
    std::vector<OccurrencePath> targets;
    FeaturePlacement placement;          // Cut, Hole
    CutProfile profile = CutProfile::Rectangle;
    double width = 10.0, height = 10.0;  // Cut: rectangle sides; Circle: width is the diameter
    double diameter = 10.0;              // Hole
    double depth = 0.0;                  // Cut, Hole: 0 - through all
    AssemblyHoleType holeType = AssemblyHoleType::Simple;
    double headDiameter = 0.0;           // counterbore / countersink diameter
    double headDepth = 0.0;              // counterbore depth
    double headAngle = 90.0;             // countersink angle, degrees
    // Cut with profile Sketch (v32): curves in the coordinates of the placement frame, millimetres:
    // X = frame x, Y = normal x X (seen from outside, against the tool direction, the profile is not
    // mirrored). The closed contours bound the removed regions (inner contours are islands).
    std::optional<modeling::SketchData> sketch;
    std::vector<GeometryRef> edges;      // Fillet, Chamfer
    double radius = 1.0;                 // Fillet
    double distance = 1.0;               // Chamfer (equal distances)
};

// A placement resolved at the current positions, world.
struct PlacementFrame {
    Vec3 origin = Vec3::Zero();
    Vec3 normal = Vec3::UnitZ();  // outward; the tool goes against it
    Vec3 x = Vec3::UnitX();
};

struct AssemblyFeatureStatus {
    std::string id;
    // Problems on some component (the component keeps the shape before the failed step).
    std::vector<std::string> messages;
    int machined = 0;  // number of parts the feature changed
};

// Number of a feature id "AsmFeature007" (the target of configuration columns); 0 for other ids.
std::uint32_t assemblyFeatureNumber(std::string_view id) noexcept;
std::string assemblyFeatureId(std::uint32_t number);
// Numeric parameters of a feature that a configuration column may set (v32): depth, width, height,
// diameter, headDiameter, headDepth, headAngle, radius, distance, u, v. nullptr for another name or
// a parameter the kind (profile) does not use.
double* assemblyFeatureParameter(AssemblyFeature& feature, std::string_view parameter) noexcept;

// ---- hole series

struct HoleSeriesSpec {
    std::string name;
    int thread = 8;                            // fastener size, mm (M8 - 8)
    double pitch = 0.0;                        // 0 - coarse
    std::string standard = "GOST 11284";       // clearance table ("GOST 11284" or "ISO 273")
    int row = 2;                               // clearance row 1..3
    bool tappedLast = true;                    // false: the last part is through too (bolt and nut)
    double threadDepth = 0.0;                  // tapped last: 0 - through, else blind with this thread length
    FeaturePlacement start;                    // axis: `start` point, direction against the normal
    std::vector<OccurrencePath> parts;         // from the first (head side) to the last
};

enum class SeriesHoleRole { Clearance, Tapped };

struct HoleSeriesMember {
    OccurrencePath path;
    SeriesHoleRole role = SeriesHoleRole::Clearance;
    std::string featureId;  // operation in the part document; empty - an existing hole was adopted
    std::string stamp;      // relative position of the axis the operation was written for
    std::uint32_t definition = 0;  // DefinitionId of the part that holds the operation
};

// Fasteners put into a series (placed by fasteners::insertSmartFastener).
struct SeriesFastener {
    std::string screwStandard = "ISO 4017";
    std::string nutStandard;         // empty: the screw goes into the tapped part
    std::string headWasherStandard;  // empty: no washer under the head
    std::string nutWasherStandard;   // empty: no washer under the nut
    double protrusionPitches = 2.0;  // thread beyond the nut, in pitches (1..3)
    double engagement = 1.0;         // tapped: thread engagement as a multiple of the diameter
    std::string strengthClass;
    double length = 0.0;             // chosen length (result)
    std::vector<OccurrenceId> occurrences;
};

struct HoleSeries {
    std::string id;  // "HoleSeries001"
    HoleSeriesSpec spec;
    std::vector<HoleSeriesMember> members;
    std::optional<SeriesFastener> fastener;
    // v32: update the series (holes and fasteners) by itself after an edit that moved a part of the
    // stack (fasteners::refreshStaleSeries, HistoryOptions::afterEdit). On for new series; off for series
    // of files without the key (v31 and older). Always saved.
    bool autoUpdate = true;
    std::string updateError;  // last failed automatic update; not saved
};

// Geometry of the stack of a series, measured along its axis from the start point (mm).
struct SeriesStackPart {
    OccurrencePath path;
    double entry = 0.0;  // where the hole begins
    double exit = 0.0;   // where it ends
    GeometryRef hole;    // cylindrical face of the hole
    GeometryRef entryFace;
    std::optional<GeometryRef> exitFace;
};

struct SeriesStack {
    Vec3 point = Vec3::Zero();      // world
    Vec3 direction = Vec3::UnitZ();  // world, from the head into the stack
    std::vector<SeriesStackPart> parts;
};

}  // namespace bendcore::assembly_v2
