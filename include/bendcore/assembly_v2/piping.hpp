#pragma once

// Pipelines (assembly plan E1, docs/assembly/PIPING.md): route from points, connection ports or a 3D
// sketch of a part; pipes of GOST 3262, 8732, 10704; fittings of GOST 17375, 17376, 17378, 17379;
// flanges of GOST 33259; bent tubes with an LRA table (through the tube module, bend_output.hpp);
// pipeline specification. A route is stored in the assembly document (format v28) as JSON.
//
// The dimension tables are written from memory without the texts of the standards and REQUIRE A HUMAN
// CHECK (verified == false, docs/qa/STANDARD_TABLES_CHECKLIST.md).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/trace.hpp>
#include <bendcore/bend_output.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::assembly_v2::piping {

// ---- standard tables

enum class PipeStandard { Gost3262, Gost8732, Gost10704 };

const char* toString(PipeStandard s) noexcept;       // "gost3262"
const char* standardName(PipeStandard s) noexcept;   // "ГОСТ 3262-75"
std::optional<PipeStandard> pipeStandardFromString(std::string_view text) noexcept;
std::vector<PipeStandard> allPipeStandards();

struct PipeSize {
    std::string key;  // "57x3.5"; GOST 3262: "25x3.2" (nominal bore x wall)
    double D = 0.0;   // outer diameter, mm
    double s = 0.0;   // wall, mm
    int dn = 0;       // nominal bore
};
std::vector<PipeSize> pipeSizes(PipeStandard standard);
std::optional<PipeSize> findPipeSize(PipeStandard standard, std::string_view key);

// Fittings are selected by the outer diameter of the pipe (tolerance 0.8 mm: the diameters of GOST 3262
// and of the fitting standards differ by tenths). Empty: the standard has no fitting of this diameter.
struct ElbowRow { double D, R; };               // GOST 17375: bend radius
struct TeeRow { double D, C, M; };              // GOST 17376: centre to run end, centre to branch end
struct ReducerRow { double D, H; };             // GOST 17378: length by the larger diameter
struct CapRow { double D, H; };                 // GOST 17379: height
struct FlangeRow {                              // GOST 33259, type 01 (flat welded)
    int dn = 0, pn = 0;
    double D = 0.0, D1 = 0.0, b = 0.0, d = 0.0;  // outer, bolt circle, thickness, hole
    int n = 0;                                   // number of holes
};
std::vector<ElbowRow> elbowTable();
std::vector<TeeRow> teeTable();
std::vector<ReducerRow> reducerTable();
std::vector<CapRow> capTable();
std::vector<FlangeRow> flangeTable();
std::optional<ElbowRow> elbowFor(double D);
std::optional<TeeRow> teeFor(double D);
std::optional<ReducerRow> reducerFor(double D);
std::optional<CapRow> capFor(double D);
std::optional<FlangeRow> flangeFor(int dn, int pn);

inline constexpr double kSteelDensity = 7850.0;  // kg/m3

// Mass of a pipe of length L (mm): density * pi (D^2 - d^2) / 4 * L, kg.
double pipeMass(double D, double s, double length, double density = kSteelDensity);

// ---- route

enum class RouteMode { Fittings, Bent };
enum class EndKind { None, Flange, Cap };

struct PipeSpec {
    PipeStandard standard = PipeStandard::Gost10704;
    std::string size;
};
struct BranchSpec {
    int segment = 0;          // segment of the trace (0-based)
    double at = 0.0;          // distance from the start point of the segment to the tee centre, mm
    // 90 degrees to the segment: a tee of GOST 17376; 30..90 degrees: a set-on branch (saddle cut end of the
    // branch, hole in the run, no fitting); less than 30 degrees is refused.
    Vec3 direction = Vec3::UnitZ();
    double length = 0.0;      // from the tee centre to the branch end, mm
    std::string size;         // empty: the size of the run
    EndKind end = EndKind::None;
};
struct ReducerSpec {
    int segment = 0;
    double at = 0.0;          // distance from the start point of the segment to the start of the reducer
    std::string size;         // size after the reducer (standard of the route)
};

// A connection point of a route (shared with the harnesses, trace.hpp).
using trace::PortSpec;

enum class SourceKind { Points, Ports, Sketch3D };

// Supports on the straight pipes: n = ceil((L - 2 endOffset) / spacing) + 1 supports on a pipe of length L,
// evenly spaced from endOffset to L - endOffset.
struct SupportSpec {
    double spacing = 0.0;    // largest distance between supports, mm
    double endOffset = 0.0;  // from the pipe ends to the outer supports, mm
};
// Obstacle avoidance of a route by ports: orthogonal search between the ends of the port straights.
struct AvoidSpec {
    double clearance = 0.0;  // between the pipe surface and the boxes of the components, mm
    double step = 50.0;      // grid step, mm
};
// What a route by ports or by a 3D sketch was built from; written by createRoute and updateRoute.
struct BuiltState {
    std::vector<Vec3> ends;  // resolved source: the trace; with avoidance {port, lead end, lead end, port}
    std::vector<Vec3> path;  // found trace (avoidance only)
    std::string error;       // last failed automatic rebuild
};

struct RouteSpec {
    RouteMode mode = RouteMode::Fittings;
    PipeSpec pipe;
    double bendRadius = 0.0;  // bent mode, mm
    std::string material = "Сталь 20";
    int pressure = 16;        // flanges, PN
    SourceKind source = SourceKind::Points;
    std::vector<Vec3> points;           // Points: the trace; Ports: intermediate points
    PortSpec from, to;                  // Ports
    double lead = 100.0;                // Ports: straight length at a port, mm
    OccurrencePath sketchComponent;     // Sketch3D
    std::string sketchFeature;
    EndKind start = EndKind::None, end = EndKind::None;
    std::vector<BranchSpec> branches;
    std::vector<ReducerSpec> reducers;
    double slope = 0.0;                  // fall in mm per metre of horizontal run (0..100)
    std::optional<SupportSpec> supports;
    std::optional<AvoidSpec> avoid;      // Ports only, stored in "source"
    std::optional<bool> autoUpdate;      // absent: off (routes stored before automatic rebuilding)
    std::optional<BuiltState> built;
};

// InvalidInput: not the JSON object described in docs/assembly/PIPING.md.
kernel::Result<RouteSpec> parseRoute(const std::string& json);
std::string routeToJson(const RouteSpec& spec);

// Trace through two ports: leave each port along its direction by `lead`, then axis-parallel
// steps (X, then Y, then Z) between the lead ends unless intermediate points are given.
std::vector<Vec3> routeBetweenPorts(const Vec3& a, const Vec3& dirA, const Vec3& b, const Vec3& dirB, double lead,
                                    const std::vector<Vec3>& via);

enum class ItemKind { Pipe, BentPipe, Elbow, Tee, Reducer, Cap, Flange, Support };

// Hole of a set-on branch in a straight pipe, in the frame of the pipe.
struct Hole {
    double z = 0.0;          // position of the crossing of the axes along the pipe, mm
    Vec3 direction = Vec3::UnitX();
    double radius = 0.0;
};

struct RouteItem {
    ItemKind kind = ItemKind::Pipe;
    std::string name;          // full designation (GOST 2.106 "Наименование")
    std::string role;          // component name in the subassembly, unique
    double D = 0.0, s = 0.0;   // main pipe size
    double D2 = 0.0, s2 = 0.0; // reducer: smaller size; tee: branch size
    double length = 0.0;       // pipe: axial length; elbow: arc; other: overall length, mm
    double R = 0.0;            // elbow radius
    double angle = 0.0;        // elbow angle, degrees
    double C = 0.0, M = 0.0;   // tee
    FlangeRow flange;
    double nominalAngle = 0.0;  // elbow: the angle of the designation
    // Straight pipe: holes of set-on branches. Set-on branch (runD > 0): the saddle end on the run of diameter
    // runD at branchAngle degrees; the pipe starts where its axis leaves the run.
    std::vector<Hole> holes;
    double runD = 0.0;
    double branchAngle = 0.0;
    // Placement: origin and axes (z = flow direction, x = turn or branch direction).
    Vec3 origin = Vec3::Zero(), x = Vec3::UnitX(), z = Vec3::UnitZ();
    // Bent pipe: the trace (world), bend radius.
    std::vector<Vec3> trace;
};

struct LraTable {
    std::string pipe;                        // role of the bent pipe
    std::vector<output::LraRow> rows;
    double length = 0.0;                     // developed length, mm
};

struct RoutePlan {
    RouteMode mode = RouteMode::Fittings;
    std::vector<Vec3> trace;                 // corner points
    double axisLength = 0.0;                 // length of the axis: straights + sum R*alpha (branches included)
    std::vector<RouteItem> items;
    std::optional<LraTable> lra;             // bent mode
    std::vector<std::pair<std::string, std::string>> notes;  // RU, EN
    std::vector<std::pair<std::string, int>> setOns;          // set-on branch designations and their quantity
    int supports = 0;
};

// Pure geometry of the route along the resolved trace. InvalidInput / Unsupported with the reason.
kernel::Result<RoutePlan> planRoute(const RouteSpec& spec, const std::vector<Vec3>& trace);

// ---- obstacle avoidance

struct Box3 {
    Vec3 lo = Vec3::Zero(), hi = Vec3::Zero();
};
struct PathQuery {
    Vec3 from = Vec3::Zero(), fromDirection = Vec3::UnitX();  // end of the first port straight, its direction
    Vec3 to = Vec3::Zero(), toDirection = Vec3::UnitX();      // end of the last one, the direction INTO the port
    double lead = 0.0;       // length of the port straights
    double margin = 0.0;     // smallest distance of the axis from the boxes: D / 2 + clearance
    double bendRadius = 0.0;
    double step = 50.0;
};
// Axis-parallel path from `from` to `to` around the boxes (A*, penalty for turns), the rounded corners
// included in the distance check; deterministic. Returns the corner points, both ends included.
// InvalidInput: no path, an end inside the zone of a box, the grid is too large.
kernel::Result<std::vector<Vec3>> findPath(const PathQuery& query, const std::vector<Box3>& boxes);

// ---- specification of the pipeline

struct SpecRow {
    std::string name;
    int quantity = 0;
    double length = 0.0;  // pipes: total length of the row, mm; otherwise 0
    double mass = 0.0;    // total, kg (analytic volume of the part * density)
};
struct PipelineSpec {
    std::vector<SpecRow> rows;  // pipes first, then fittings; order of first appearance
    double pipeLength = 0.0;    // mm
    double mass = 0.0;          // kg
};

// ---- document

struct RouteBuildResult {
    RoutePlan plan;
    PipelineSpec specification;
};

// Trace of the spec in the document (ports and 3D sketch resolved against the components).
kernel::Result<std::vector<Vec3>> resolveTrace(const AssemblyDocument& document, const RouteSpec& spec);

// Creates the subassembly of the pipeline (fixed component of the root) and records the route. The
// document is unchanged on error.
kernel::Result<PipeRouteId> createRoute(AssemblyDocument& document, const std::string& json, const std::string& name = {});
// Rebuilds every route with autoUpdate whose ports or 3D sketch moved (HistoryOptions::afterEdit). A route
// that cannot be rebuilt keeps its geometry and the message (BuiltState::error). True: components changed.
bool refreshStaleRoutes(AssemblyDocument& document);
struct RouteStatus {
    bool stale = false;  // the ports or the sketch differ from those the route was built from
    std::string error;   // why they cannot be resolved, or why the last automatic rebuild failed
};
RouteStatus routeStatus(const AssemblyDocument& document, PipeRouteId id);
// Rebuilds the subassembly (json empty: with the stored parameters, e.g. after a port has moved);
// components with the same names keep their ids. The document is unchanged on error.
Status updateRoute(AssemblyDocument& document, PipeRouteId id, const std::string& json = {});
// Plan and specification of a stored route; masses are those of the OCCT models.
kernel::Result<RouteBuildResult> routeReport(const AssemblyDocument& document, PipeRouteId id);

std::string specificationCsv(const PipelineSpec& spec, bool russian);
std::string lraCsv(const LraTable& table, bool russian);

}  // namespace bendcore::assembly_v2::piping
