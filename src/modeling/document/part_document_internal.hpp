#pragma once

// Internal state of PartDocument shared by part_document.cpp, transactions.cpp and
// serialization.cpp.

#include <bendcore/formula.hpp>
#include <bendcore/modeling/part_document.hpp>

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace bendcore::modeling {

// External references of a node (B1a): the ids named by the options "limitExternal", "external" and "externalRefs"
// (comma-separated), in that order.
std::vector<std::string> externalIdsOf(const std::map<std::string, std::string>& options);
// Projection numbers of a sketch curve at or above this value designate the edge k - kExternalProjectionBase of the
// external edges of the sketch (the "externalRefs" ids in order, the edges of each in the order of its geometry).
constexpr int kExternalProjectionBase = 1 << 20;
// BRep text of a shape and back (null shape: empty text / failure).
std::string externalBrepText(const TopoDS_Shape& shape);
TopoDS_Shape externalBrepShape(const std::string& text);

// Everything a built node keeps; also the entries of the result pool and of the file cache.
struct CachedResult {
    std::uint64_t hash = 0;
    FeatureState state = FeatureState::Ok;
    std::vector<std::string> messages;
    std::map<std::string, double> values;
    std::vector<ReferenceReport> reports;
    std::shared_ptr<const NamedShape> output;
    TopoDS_Shape tool;
    std::optional<FeatureMode> toolMode;
    std::shared_ptr<const NamedShape> toolNamed;
    std::shared_ptr<const SketchResult> sketch;
    std::shared_ptr<const DatumResult> datum;
    std::shared_ptr<const CurveResult> curve;
    std::shared_ptr<const FrameResult> frame;
    std::shared_ptr<const MeshNodeResult> meshResult;
    std::vector<gp_Trsf> copies;
    int orientation = 1;
};

// Definition of a node: what the user edits, what undo restores and what the file stores.
struct NodeDefinition {
    std::string id;
    std::string type;
    std::string label;
    std::map<std::string, std::string> parameters;
    std::map<std::string, std::vector<TopoReference>> references;
    std::map<std::string, std::string> options;
    std::map<std::string, std::string> links;
    std::map<std::string, FeatureTable> tables;
    std::optional<SketchData> sketch;
    std::optional<Sketch3DData> sketch3d;
    bool suppressed = false;
};

struct PartDocument::Node : NodeDefinition {
    std::unique_ptr<Feature> feature;

    // Results of the last rebuild.
    FeatureState state = FeatureState::RolledBack;
    std::vector<std::string> messages;
    std::map<std::string, double> values;
    std::vector<ReferenceReport> reports;
    std::shared_ptr<const NamedShape> output;
    TopoDS_Shape tool;
    std::optional<FeatureMode> toolMode;
    std::shared_ptr<const NamedShape> toolNamed;
    std::shared_ptr<const SketchResult> sketchResult;
    std::shared_ptr<const DatumResult> datum;
    std::shared_ptr<const CurveResult> curve;
    std::shared_ptr<const FrameResult> frame;
    std::shared_ptr<const MeshNodeResult> meshResult;
    std::vector<gp_Trsf> copies;
    int orientation = 1;
    std::optional<std::uint64_t> hash;  // input hash of the stored result

    std::optional<CachedResult> cache;  // from a loaded file, consumed by the first rebuild
    // Recent results of this node by input hash (most recent last): undo/redo and edits that
    // return to an earlier value reuse them instead of recomputing.
    std::deque<CachedResult> pool;
    static constexpr std::size_t kPoolSize = 16;

    CachedResult snapshot() const;
    void apply(const CachedResult& r);
    void clearResults();
};

// The built source part of a derived source: its final shape and what the document shows about it.
struct DerivedEval {
    std::uint64_t key = 0;  // hash of the source content and configuration
    std::shared_ptr<const NamedShape> shape;
    std::string error;
    std::vector<std::string> warnings;
    std::vector<BodyInfo> bodies;
    int orientation = 1;
};

// Hash of the content of a derived source (json and configuration).
std::uint64_t derivedKey(const DerivedSource& source);

// Reference mesh: definition plus the parsed file (shared between undo states).
struct PartDocument::MeshEntry {
    std::string id;
    std::string label;
    std::string fileName;
    kernel::MeshFileFormat format = kernel::MeshFileFormat::Stl;
    std::shared_ptr<const std::string> data;
    std::shared_ptr<const kernel::ReferenceMeshData> parsed;
    std::string unit = "mm";
    kernel::Point3 rotationDegrees{0.0, 0.0, 0.0};
    kernel::Point3 translation{0.0, 0.0, 0.0};
    bool visible = true;
    double opacity = 0.5;
    std::shared_ptr<const kernel::TriangleMesh> placed;  // reset when the placement changes
};

struct PartDocument::State {
    std::vector<std::pair<std::string, std::string>> variables;
    std::optional<std::size_t> rollback;
    std::vector<NodeDefinition> nodes;
    ConfigurationTable table;
    DocumentProperties properties;
    std::optional<SheetMetalSettings> sheetMetal;
    std::vector<MeshEntry> meshes;
    std::vector<DerivedSource> derived;
    std::vector<SavedSection> sections;
    std::vector<SavedMeasurement> measurements;
    std::vector<SavedMateReference> mateReferences;
    std::vector<SavedExternalReference> externalReferences;
    std::vector<SavedPublication> publications;
    std::vector<SavedSeriesLink> seriesLinks;
    std::vector<std::string> hiddenSurfaces;
    std::vector<SavedAnalysis> analyses;
    std::vector<MeasureVariable> measureVariables;
    std::vector<ParameterRule> rules;
    std::vector<AdaptiveParameter> adaptive;
    std::optional<ProjectVariablesLink> project;
};

struct PartDocument::Transactions {
    struct Entry {
        std::string name;
        std::size_t edits = 0;
        State state;  // undo stack: state before; redo stack: state after
    };
    std::vector<Entry> undo;
    std::vector<Entry> redo;
    std::optional<Entry> open;  // state at beginTransaction
    static constexpr std::size_t kMaxEntries = 200;
};

// FNV-1a accumulator for input hashes.
class Hasher {
public:
    void add(std::string_view text) {
        for (unsigned char c : text) {
            h_ ^= c;
            h_ *= 1099511628211ULL;
        }
        h_ ^= 0xff;  // separator, so that ("ab","c") != ("a","bc")
        h_ *= 1099511628211ULL;
    }
    void add(double v);
    void add(std::uint64_t v);
    std::uint64_t value() const noexcept { return h_; }

private:
    std::uint64_t h_ = 1469598103934665603ULL;
};

std::optional<FeatureState> featureStateFromString(std::string_view text) noexcept;

// Expression support shared by part_document.cpp and parametrics.cpp (formula syntax of
// bendcore_formula, docs/modeling/EXPRESSIONS.md).
namespace expr {
// Letters, digits, '_', not starting with a digit.
bool isIdentifier(const std::string& name);
// Words of the expression language that cannot name a variable (and, or, not).
bool isReservedWord(const std::string& name);
// Parses and checks function names and arities.
Result<formula::ASTNodePtr> parse(const std::string& text);
// Variable names used by the expression ("$x" and "x" are the same variable).
std::set<std::string> usedVariables(const formula::ASTNodePtr& ast);
// Evaluates `text` with `vars`; an unknown name or a name whose value is an error fails with the
// cause. The constant pi is defined when no variable has that name.
Result<double> evaluate(const std::string& text, const std::map<std::string, Result<double>>& vars);
// Values of `vars` (name -> expression) in dependency order. `known` — values that exist before
// (names outside `vars`). Cycles and unknown names become errors of the variables involved.
std::map<std::string, Result<double>> evaluateAll(const std::vector<std::pair<std::string, std::string>>& vars,
                                                  const std::map<std::string, Result<double>>& known = {});
}  // namespace expr

// Value of a measure variable on `shape` (mass needs `density`, kg/m^3). Errors name the cause:
// no density, no solid, a reference that no longer resolves.
Result<double> measureValue(const MeasureVariable& variable, const NamedShape& shape, std::optional<double> density);

// Tool of a feature with element names "<feature>:Tool.F<k>" (faces in a canonical geometric
// order: geometry type, direction, radius, centre), edges and vertices derived from the faces.
// `known`: the named result of the feature, whose element signatures the tool reuses for the elements
// it shares with it (nullptr: every signature is integrated).
Result<NamedShape> nameTool(const std::string& featureId, const TopoDS_Shape& tool, const NamedShape* known = nullptr);

}  // namespace bendcore::modeling
