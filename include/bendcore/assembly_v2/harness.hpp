#pragma once

// Cables and harnesses (assembly plan E2, docs/assembly/HARNESS.md): connectors with contacts, wires and
// cables, a harness routed through supports and clamps with a minimal bend radius, the connection table and
// the flat development of the harness (GOST 2.414). Connectors and harnesses are stored in the assembly
// document (format v29).
//
// The wire table and the bundle packing coefficient are written from memory and REQUIRE A HUMAN CHECK
// (verified == false, docs/qa/STANDARD_TABLES_CHECKLIST.md). The connector library is generic (own
// dimensions, no standard is claimed).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/assembly_v2/trace.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::assembly_v2::harness {

// ---- connectors

// Connector frame: origin - the cable entry, +Z - out of the connector along the cable, the mating face at
// z = -depth; contacts point along -Z.
struct Contact {
    std::string name;  // "1", "2", ...
    Vec3 position = Vec3::Zero();
    Vec3 direction = -Vec3::UnitZ();
};
struct ConnectorType {
    std::string key, nameRu, nameEn;
    bool round = false;
    double width = 0.0, height = 0.0;  // round: width = diameter
    double depth = 0.0;
    std::vector<Contact> contacts;
};
std::vector<ConnectorType> connectorTypes();
std::optional<ConnectorType> findConnectorType(std::string_view key);

// A connector of the document with the world pose of its contacts.
struct ConnectorInfo {
    ConnectorId id = 0;
    std::string name, type;
    OccurrenceId occurrence = 0;
    Vec3 entry = Vec3::Zero(), exit = Vec3::UnitZ();
    std::vector<Contact> contacts;  // world
};
std::vector<ConnectorInfo> connectorsOf(const AssemblyDocument& document);

// {type, name?, position?: [x,y,z], direction?: [x,y,z]} or {type, name?, component: [..], face: n}
// (position - where the cable leaves, direction - along the cable; on a face the body stands on it).
kernel::Result<ConnectorId> insertConnector(AssemblyDocument& document, const std::string& json);

// ---- wires

struct WireSize {
    double section = 0.0;   // mm2
    double diameter = 0.0;  // outer diameter of the insulated wire, mm
};
std::vector<WireSize> wireTable();
std::optional<WireSize> wireSize(double section);
std::vector<std::string> wireColors();  // keys "red", "black", ...

inline constexpr double kDefaultPacking = 1.2;       // D = k sqrt(sum d^2), requires a human check
inline constexpr double kDefaultMinBendFactor = 6.0;  // minimal bend radius / bundle diameter, the same
inline constexpr double kDefaultJacket = 0.8;         // mm

// Diameter of a bundle of round elements: one element - itself, otherwise k sqrt(sum d^2).
double bundleDiameter(const std::vector<double>& diameters, double packing);

// ---- the harness

struct End {
    std::string connector, contact;
};
struct WireSpec {
    std::string name;
    double section = 0.5;
    std::string color = "black";
    std::string cable;  // empty - a single wire
    End from, to;
};
struct CableSpec {
    std::string name;
    double jacket = kDefaultJacket;
};
// A point of the route: an explicit point, or a planar face of a component raised by `offset` along its normal.
struct PointSpec {
    std::optional<Vec3> point;
    OccurrencePath component;
    std::optional<std::uint32_t> face;
    double offset = 0.0;
};
struct NodeSpec {  // a junction
    std::string name;
    PointSpec at;
};
struct BranchSpec {
    std::string from, to;  // connector or junction names
    std::vector<PointSpec> via;  // supports and clamps
};
struct HarnessSpec {
    std::vector<WireSpec> wires;
    std::vector<CableSpec> cables;
    std::vector<NodeSpec> nodes;
    std::vector<BranchSpec> branches;
    double lead = 40.0;        // straight length out of a connector
    double bendRadius = 0.0;   // 0 - minBendFactor * bundle diameter of the branch
    double minBendFactor = kDefaultMinBendFactor;
    double packing = kDefaultPacking;
    double slackPercent = 5.0;
    double slackPerEnd = 30.0;  // mm, stripping and fitting
};

// InvalidInput: not the JSON object described in docs/assembly/HARNESS.md.
kernel::Result<HarnessSpec> parseHarness(const std::string& json);
std::string harnessToJson(const HarnessSpec& spec);

// World geometry of the route: connector poses and resolved points.
struct Geometry {
    struct Connector {
        Vec3 entry, exit;
        std::vector<std::string> contacts;
    };
    std::vector<std::pair<std::string, Connector>> connectors;
    std::vector<std::pair<std::string, Vec3>> nodes;
    std::vector<std::vector<Vec3>> via;  // per branch
};

struct BranchPlan {
    std::string from, to;
    trace::Rounded trace;
    double radius = 0.0;    // requested bend radius
    double minRadius = 0.0;
    double diameter = 0.0;
    std::vector<std::string> wires;
};
struct WirePlan {
    WireSpec wire;
    double outer = 0.0;  // outer diameter, mm
    std::vector<int> path;  // branch indices from `from` to `to`
    double length = 0.0;    // along the route
    double cut = 0.0;       // with slack
};
struct HarnessPlan {
    std::vector<BranchPlan> branches;
    std::vector<WirePlan> wires;
    std::vector<std::pair<std::string, std::string>> notes;  // RU, EN
};

// Pure geometry and wiring of the harness. InvalidInput with the reason: unknown connector, contact or
// node, a contact used twice, a cycle or a gap in the branches, a junction with fewer than three branches.
kernel::Result<HarnessPlan> planHarness(const HarnessSpec& spec, const Geometry& geometry);

// ---- flat development (GOST 2.414)

struct FlatNode {
    std::string name;
    double x = 0.0, y = 0.0;  // true millimetres
    bool connector = false;
};
struct FlatBranch {
    int branch = 0;
    std::size_t a = 0, b = 0;  // indices of nodes; the distance between them is the branch length
    double length = 0.0;
};
struct FlatLayout {
    std::vector<FlatNode> nodes;
    std::vector<FlatBranch> branches;
};
// The longest path of the tree lies along +X, side branches leave at right angles, alternately up and down
// (45 degrees for further ones). Branches are not checked against overlaps.
FlatLayout flatten(const HarnessPlan& plan);

struct FlatDrawing {
    std::string dxf, svg;
    std::string format;   // sheet, "А3" ... "А1"
    double scale = 1.0;   // 1 : scale
};
kernel::Result<FlatDrawing> flatDrawing(const HarnessPlan& plan, const std::string& title);

// Connection table (UTF-8, ';').
std::string connectionCsv(const HarnessPlan& plan, bool russian);

// ---- document

kernel::Result<Geometry> resolveGeometry(const AssemblyDocument& document, const HarnessSpec& spec);

// Creates the subassembly of the harness (one part per branch and a clamp per support) and records it. The
// document is unchanged on error.
kernel::Result<HarnessId> createHarness(AssemblyDocument& document, const std::string& json, const std::string& name = {});
// Rebuilds (json empty: with the stored parameters, e.g. after a connector has moved).
Status updateHarness(AssemblyDocument& document, HarnessId id, const std::string& json = {});
kernel::Result<HarnessPlan> harnessReport(const AssemblyDocument& document, HarnessId id);

}  // namespace bendcore::assembly_v2::harness
