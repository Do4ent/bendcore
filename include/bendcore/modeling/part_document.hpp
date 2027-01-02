#pragma once

// Документ детали: упорядоченное дерево операций с параметрами-выражениями, ссылками на
// топологию по именам (naming.hpp), состояниями, перестроением от изменённой операции,
// откатом, подавлением, переносом и сохранением в JSON (docs/modeling/PART_DOCUMENT.md).

#include <bendcore/modeling/configuration_table.hpp>
#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/feature_table.hpp>
#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/frame.hpp>
#include <bendcore/modeling/gear.hpp>
#include <bendcore/modeling/mesh_body.hpp>
#include <bendcore/modeling/naming.hpp>
#include <bendcore/modeling/parametrics.hpp>
#include <bendcore/modeling/saved_analysis.hpp>
#include <bendcore/modeling/saved_views.hpp>
#include <bendcore/modeling/part_sketch.hpp>
#include <bendcore/modeling/sketch3d.hpp>
#include <bendcore/kernel/reference_mesh.hpp>

#include <BRepTools_History.hxx>
#include <Standard_Handle.hxx>
#include <TopoDS_Shape.hxx>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace bendcore::modeling {

using Status = Result<std::monostate>;

enum class FeatureState {
    Ok,          // built, references resolved exactly or through history
    Warning,     // built, but with a remark (signature fallback, cut removed nothing, ...)
    Error,       // not built; the next features receive the last valid shape
    Suppressed,  // skipped by the user; the shape passes through
    RolledBack,  // after the rollback marker; not evaluated
};

const char* toString(FeatureState state) noexcept;

struct ParameterSpec {
    std::string name;
    std::string defaultExpression;
};

struct ReferenceSlot {
    std::string name;
    ElementKind kind = ElementKind::Edge;
    bool multiple = false;  // false: exactly one reference (zero allowed when optional)
    bool optional = false;  // true: the slot may stay empty (the feature decides by its options)
};

// Link to an earlier node of the tree: a sketch, a datum, the source feature of a pattern.
struct LinkSlot {
    std::string name;
    std::vector<std::string> types;  // accepted feature types; empty = any type
    bool optional = false;
};

struct OptionSpec {
    std::string name;
    std::vector<std::string> allowed;  // first value is the default
    // true: the value is free text without line breaks (the id of a source part, a list of body
    // names), not one of `allowed`; `allowed` then holds the default value only (A6).
    bool freeText = false;
};

// Table of a feature after evaluation: every cell is a number, an empty cell has no value.
struct EvaluatedTable {
    std::vector<std::string> columns;
    std::vector<std::vector<std::optional<double>>> rows;
    // Column index by name (nullopt: no such column).
    std::optional<std::size_t> column(const std::string& name) const {
        for (std::size_t i = 0; i < columns.size(); ++i)
            if (columns[i] == name) return i;
        return std::nullopt;
    }
};

// What a feature returns: the new shape and how its elements relate to the input shape
// and to the feature's own elements (roles).
// A null shape means that the feature does not change the body (sketch, datum): it must then
// return a sketch or datum result, and the body passes through.
struct FeatureOutput {
    TopoDS_Shape shape;
    opencascade::handle<BRepTools_History> history;
    std::vector<ElementRole> roles;
    // Attributes of result elements without a history source (NamingRequest::attributes): the
    // thread of the copies made by patterns and mirrors.
    std::vector<std::pair<TopoDS_Shape, ElementAttributes>> attributes;
    std::vector<std::string> warnings;
    // Further named inputs of the history besides the input body (the sketch profile faces,
    // the tool of a pattern source): their element names become history sources.
    std::vector<std::shared_ptr<const NamedShape>> namingInputs;
    // Tool body applied to the input (patterns and mirrors of this feature reuse it) and
    // whether it added or removed material.
    TopoDS_Shape tool;
    std::optional<FeatureMode> toolMode;
    std::shared_ptr<const SketchResult> sketch;
    std::shared_ptr<const DatumResult> datum;
    // Curve nodes (Helix, CurveThroughPoints, ProjectedCurve, IntersectionCurve, CompositeCurve,
    // EquationCurve; docs/modeling/CURVES_LEVEL2.md): the curve that the node adds. Like a sketch or a
    // datum it does not change the body.
    std::shared_ptr<const CurveResult> curve;
    // Frame nodes (Frame, TrimExtendMember; docs/modeling/FRAMES.md): the members and the cut list.
    std::shared_ptr<const FrameResult> frame;
    // Mesh nodes (MeshToBody, MeshFitSurfaces, MeshBoolean; docs/modeling/MESH_TO_BREP.md): sewing check, regions, warnings.
    std::shared_ptr<const MeshNodeResult> meshResult;
    // Names of result solids that the feature gives itself (the position of a frame member): the solid and its name.
    std::vector<std::pair<TopoDS_Shape, std::string>> bodyNames;
    // Patterns (LinearPattern, CircularPattern, BodyLinearPattern, BodyCircularPattern): rigid
    // transforms of the copies in part coordinates, seed excluded, in the order of the feature
    // (FeatureResult::copies). Mirrors are not listed (a reflection is no component placement).
    std::vector<gp_Trsf> copies;
    // Sign of the reflection that this feature applies to the whole part: -1 for a mirror part
    // (an opposite-hand execution), 1 otherwise. PartDocument::orientationSign() multiplies them.
    int orientation = 1;
    // true: the result is a surface (free faces, a shell), not a solid (B3 Boundary; B4a surface
    // features). `shape` is then the whole new state of the part: a compound of the solids, the
    // surface bodies that stay and the new ones. The part may hold several surface bodies next to the
    // solids (NamedShape::surface...); their faces and edges are named, visible and selectable like
    // any face. Solid features see the solids only (Feature::usesSurfaceBodies).
    bool surface = false;
};

// Result of an earlier node seen through a link.
struct LinkedFeature {
    std::string id;
    std::string type;
    std::shared_ptr<const NamedShape> output;      // body after the node (null for sketch/datum)
    TopoDS_Shape tool;
    std::optional<FeatureMode> toolMode;
    std::shared_ptr<const NamedShape> toolNamed;   // tool with element names "<id>:Tool.F<k>"
    std::shared_ptr<const SketchResult> sketch;
    std::shared_ptr<const DatumResult> datum;
    std::shared_ptr<const CurveResult> curve;
    std::shared_ptr<const FrameResult> frame;
    // Runs the node again with other values of its parameters (name -> value replaces the
    // evaluated parameter) on the body the node saw at the last rebuild, with its references,
    // options, links and sketch. Used by the variational pattern. Failure: unknown parameter, a
    // reference that no longer resolves, the failure of the node itself. Empty when the link was
    // not made by the rebuild.
    std::function<Result<FeatureOutput>(const std::map<std::string, double>& overrides)> reexecute;
};

// Everything a feature sees while executing.
class FeatureContext {
public:
    FeatureContext(std::string featureId, const NamedShape& input, std::map<std::string, double> parameters,
                   std::map<std::string, std::vector<TopoDS_Shape>> references,
                   std::map<std::string, std::string> options,
                   std::map<std::string, const LinkedFeature*> links = {}, const SketchData* sketch = nullptr,
                   std::vector<double> sketchValues = {}, std::map<std::string, EvaluatedTable> tables = {},
                   std::shared_ptr<const NamedShape> external = nullptr,
                   std::map<std::string, double> variables = {})
        : featureId_(std::move(featureId)), input_(input), parameters_(std::move(parameters)),
          references_(std::move(references)), options_(std::move(options)), links_(std::move(links)),
          sketch_(sketch), sketchValues_(std::move(sketchValues)), tables_(std::move(tables)),
          external_(std::move(external)), variables_(std::move(variables)) {}

    const std::string& featureId() const noexcept { return featureId_; }
    // Shape produced by the last valid feature before this one (may be null).
    const NamedShape& input() const noexcept { return input_; }
    // Evaluated parameter in document units (mm, rad). Throws std::out_of_range for a name
    // that is not among the feature's parameterSpecs().
    double parameter(const std::string& name) const { return parameters_.at(name); }
    // Resolved elements of a reference slot (a split reference contributes all its parts).
    const std::vector<TopoDS_Shape>& references(const std::string& slot) const { return references_.at(slot); }
    const std::string& option(const std::string& name) const { return options_.at(name); }
    // Linked node of a link slot; nullptr for an empty optional slot.
    const LinkedFeature* link(const std::string& slot) const {
        auto it = links_.find(slot);
        return it == links_.end() ? nullptr : it->second;
    }
    // Sketch data of a sketch node (nullptr for other features) and the values of
    // sketchExpressions(*sketch()) in the same order.
    const SketchData* sketch() const noexcept { return sketch_; }
    // Data of a Sketch3D node (nullptr for other features); its values (sketch3dExpressions order) are in sketchValues().
    const Sketch3DData* sketch3d() const noexcept { return sketch3d_; }
    void setSketch3D(const Sketch3DData* data) noexcept { sketch3d_ = data; }
    const std::vector<double>& sketchValues() const noexcept { return sketchValues_; }
    // Evaluated table of the feature's tableSpecs(); throws std::out_of_range for another name.
    const EvaluatedTable& table(const std::string& name) const { return tables_.at(name); }
    // Final shape of the source part named by the option "sourcePart" (a derived part, A6); nullptr
    // when the feature has no such option or it is empty.
    const NamedShape* external() const noexcept { return external_.get(); }
    // Values of the document variables that the expression options of the feature use
    // (Feature::expressionOptions); the free variables of the expressions are not among them.
    const std::map<std::string, double>& variables() const noexcept { return variables_; }
    // Placed reference mesh named by the option "mesh" of a mesh node (nullptr for other features).
    const kernel::TriangleMesh* mesh() const noexcept { return mesh_.get(); }
    void setMesh(std::shared_ptr<const kernel::TriangleMesh> mesh) noexcept { mesh_ = std::move(mesh); }
    // Geometry of the external references that the node names (options "limitExternal", "external" and
    // "externalRefs"; B1a), in the order of the ids; empty without such an option.
    const std::vector<TopoDS_Shape>& externalShapes() const noexcept { return externalShapes_; }
    // The ids of the references, in the order of externalShapes().
    const std::vector<std::string>& externalIds() const noexcept { return externalIds_; }
    void setExternalShapes(std::vector<TopoDS_Shape> shapes, std::vector<std::string> ids) {
        externalShapes_ = std::move(shapes);
        externalIds_ = std::move(ids);
    }

private:
    std::string featureId_;
    const NamedShape& input_;
    std::map<std::string, double> parameters_;
    std::map<std::string, std::vector<TopoDS_Shape>> references_;
    std::map<std::string, std::string> options_;
    std::map<std::string, const LinkedFeature*> links_;
    const SketchData* sketch_ = nullptr;
    const Sketch3DData* sketch3d_ = nullptr;
    std::vector<double> sketchValues_;
    std::map<std::string, EvaluatedTable> tables_;
    std::shared_ptr<const NamedShape> external_;
    std::map<std::string, double> variables_;
    std::shared_ptr<const kernel::TriangleMesh> mesh_;
    std::vector<TopoDS_Shape> externalShapes_;
    std::vector<std::string> externalIds_;
};

// A feature type: stateless description plus the geometric operation. The document stores
// the per-instance data (parameters, references, options).
class Feature {
public:
    virtual ~Feature() = default;
    virtual std::string type() const = 0;
    virtual std::vector<ParameterSpec> parameterSpecs() const = 0;
    virtual std::vector<ReferenceSlot> referenceSlots() const = 0;
    virtual std::vector<OptionSpec> optionSpecs() const = 0;
    // Links to earlier nodes; features without links keep the empty list.
    virtual std::vector<LinkSlot> linkSlots() const { return {}; }
    // Tables of the feature (patterns of level 2: points, skipped and mirrored instances, the
    // values of a variational pattern); features without tables keep the empty list.
    virtual std::vector<TableSpec> tableSpecs() const { return {}; }
    // Options whose text is an expression of the document variables with free variables of its own
    // (the equation of a curve, x(t)); the document checks the syntax, evaluates the variables the
    // expressions use (FeatureContext::variables) and rebuilds the node when their values change.
    virtual std::vector<std::string> expressionOptions() const { return {}; }
    // Names of the free variables of those expressions ("t").
    virtual std::vector<std::string> expressionFreeVariables() const { return {}; }
    // true: the node carries SketchData (sketch features).
    virtual bool hasSketchData() const { return false; }
    // true: the node carries Sketch3DData (the Sketch3D feature, B2b).
    virtual bool hasSketch3DData() const { return false; }
    // false: execute() never reads context.input() and returns no shape (sketch, datum). A node
    // of such a feature without references does not depend on the body before it: its input
    // hash leaves the body chain out, so an edit upstream does not recompute it.
    virtual bool readsInputBody() const { return true; }
    // true: the feature works with the surface bodies of the part (B4a: it adds, changes or consumes
    // them) and sees the whole shape. false: a solid operation, it sees the solids only; the document
    // gives it the part without its surface bodies and puts them back, unchanged, into the result
    // (docs/modeling/SURFACES.md). A node whose option "result" is "surface" is surface-aware too.
    virtual bool usesSurfaceBodies() const { return false; }
    virtual Result<FeatureOutput> execute(const FeatureContext& context) const = 0;
};

class FeatureRegistry {
public:
    using Factory = std::function<std::unique_ptr<Feature>()>;
    Status add(const std::string& type, Factory factory);
    bool contains(const std::string& type) const { return factories_.count(type) != 0; }
    std::unique_ptr<Feature> create(const std::string& type) const;
    std::vector<std::string> types() const;

private:
    std::map<std::string, Factory> factories_;
};

// Data needed to add a feature.
struct FeatureSpec {
    std::string type;
    std::string id;     // empty: generated as <type><NNN>
    std::string label;  // empty: equal to the id
    std::map<std::string, std::string> parameters;  // expressions; missing ones take defaults
    std::map<std::string, std::vector<TopoReference>> references;
    std::map<std::string, std::string> options;     // missing ones take defaults
    bool suppressed = false;
    std::map<std::string, std::string> links;       // slot -> id of an earlier feature
    std::optional<SketchData> sketch;               // sketch features only
    std::optional<Sketch3DData> sketch3d;           // Sketch3D only
    std::map<std::string, FeatureTable> tables;     // by FeatureTable name; cells are expressions
};

struct ReferenceReport {
    std::string slot;
    TopoReference reference;  // as stored before this rebuild
    Resolution resolution;
};

// Read-only view of a feature node.
struct FeatureInfo {
    std::string id;
    std::string type;
    std::string label;
    bool suppressed = false;
    FeatureState state = FeatureState::RolledBack;
    std::vector<std::string> messages;
    std::map<std::string, std::string> parameters;  // expressions
    std::map<std::string, double> values;           // evaluated at the last rebuild
    std::map<std::string, std::vector<TopoReference>> references;
    std::map<std::string, std::string> options;
    std::vector<ReferenceReport> referenceReports;
    std::shared_ptr<const NamedShape> output;       // null unless Ok/Warning; null for sketch/datum
    std::map<std::string, std::string> links;
    std::map<std::string, FeatureTable> tables;     // expressions as stored
    std::optional<SketchData> sketch;
    std::optional<Sketch3DData> sketch3d;
    std::shared_ptr<const SketchResult> sketchResult;
    std::shared_ptr<const DatumResult> datum;
    std::shared_ptr<const CurveResult> curve;
    std::shared_ptr<const FrameResult> frame;  // Frame and TrimExtendMember nodes
    std::shared_ptr<const MeshNodeResult> meshResult;  // MeshToBody, MeshFitSurfaces, MeshBoolean nodes
    TopoDS_Shape tool;
    std::vector<gp_Trsf> copies;  // FeatureOutput::copies of the last build
    int orientation = 1;          // FeatureOutput::orientation of the last build
};

// Body of a multibody part (NamedShape::bodyNames).
struct BodyInfo {
    std::string name;
    double volume = 0.0;      // mm^3
    std::size_t faces = 0;
};

// Surface body of a part (B4a): a free shell or face; NamedShape::surfaceName.
struct SurfaceInfo {
    std::string name;
    double area = 0.0;          // mm^2
    std::size_t faces = 0;
    std::size_t freeEdges = 0;  // edges that one face of the body bounds: 0 - a closed shell
    bool closed = false;        // a shell without free edges (it can become a solid: KnitSurface)
    bool visible = true;
};

// Face with a cosmetic thread (attributes "thread.*" in the element map).
struct ThreadInfo {
    std::size_t face = 0;      // face index in the NamedShape
    std::string name;          // element name of the face
    std::string body;          // name of the body that holds it
    ThreadSpec thread;
};

// Cosmetic threads of a shape: every face whose record carries thread attributes.
std::vector<ThreadInfo> threadsOf(const NamedShape& shape);

// Gear rim of a shape (attributes "gear.*", operation GearTeeth): faces of one rim (same
// attributes) — flanks, fillets and roots of the teeth, the tips and end faces when the rim is a
// body of its own.
struct GearInfo {
    std::vector<std::size_t> faces;  // face indices in the NamedShape
    std::vector<std::string> names;  // element names of the faces
    std::string body;                // body of the first face
    GearSpec gear;
};

// Gear rims of a shape, in the order of their first face.
std::vector<GearInfo> gearsOf(const NamedShape& shape);

// Reference to a body: a face reference to the face of the body with the smallest element name
// (body nodes take any face of a body). Error: no body with this name.
Result<TopoReference> makeBodyReference(const NamedShape& shape, std::string_view bodyName);

// Source part of derived parts (docs/modeling/BODIES_LEVEL2.md): a part of the "bendcore-part"
// format kept in the document together with the name it was taken from. The feature DerivedPart
// names it by id in its option "sourcePart" and inserts its bodies with a scale and a mirror. The
// document keeps a copy, so that it opens without the source file; updateDerivedSource takes a
// new version of the source and the next rebuild() brings the change to every derived feature.
struct DerivedSource {
    std::string id;             // "Source001"
    std::string name;           // the part it was taken from (file name, designation)
    std::string json;           // the source part, toJson()
    std::string configuration;  // configuration of the source that is built ("" - the base values)
    std::uint64_t revision = 1; // +1 at every updateDerivedSource that changed the content
    mutable std::uint64_t contentKey = 0;  // cache of the hash of json and configuration
};

struct DerivedSourceInfo {
    DerivedSource source;
    std::string error;                  // empty when the source part builds and has a solid
    std::vector<std::string> warnings;  // failed features of the source part, ...
    std::vector<BodyInfo> bodies;       // bodies of the source part
    std::vector<std::string> usedBy;    // ids of the features that insert it
    bool mirrored = false;              // orientationSign() of the source part is -1
};

struct RebuildReport {
    std::vector<std::string> recomputed;  // executed in this rebuild
    std::vector<std::string> reused;      // inputs unchanged, previous result kept
    std::vector<std::string> fromCache;   // taken from the BRep cache of a loaded file
    std::vector<std::string> failed;      // state Error
    // Rules of the document (parametrics.hpp) that are not satisfied; severity Error makes the
    // rebuild refused (rulesOk() == false), Warning only reports.
    std::vector<RuleViolation> violations;
    bool rulesOk() const noexcept {
        for (const auto& v : violations) {
            if (v.severity == RuleSeverity::Error) return false;
        }
        return true;
    }
};

// Entry of the undo/redo history.
struct TransactionInfo {
    std::string name;
    std::size_t edits = 0;  // number of editing calls grouped in the transaction
};

struct SaveOptions {
    bool includeCache = false;  // BRep + element map of each built feature, keyed by input hash
};

// Saved measurement of the part (docs/modeling/PART_DOCUMENT.md, "Сохранённые сечения и
// измерения"): type and the elements measured, kept as topological references into the final
// shape. The value follows the model; an element that no longer resolves makes it dangling.
struct SavedMeasurement {
    std::string id;     // "Measure001"
    std::string label;  // empty: the id
    MeasurementType type = MeasurementType::Distance;
    TopoReference a;
    std::optional<TopoReference> b;  // distance and angle
    double value = 0.0;              // last value found (kept when dangling)
    std::string unit;
};

struct MeasurementInfo {
    SavedMeasurement saved;
    bool dangling = false;
    std::string reason;        // dangling: which element and why
    double value = 0.0;        // current value, the last one when dangling
    std::string unit;
    std::vector<kernel::Point3> points;
    double diameter = 0.0;
    std::string nameA, nameB;  // current names of the elements (after history / signature resolution)
    std::size_t indexA = 0, indexB = 0;  // their indices in the final shape
};

// Mate reference of the part (A1b, docs/modeling/PART_DOCUMENT.md, "Ссылки сопряжений"): a named
// element of the final shape ("axis", "seat", "hole edge") that the assembly mates to a reference of
// the same name on another component. `use` chooses the entity taken from the element: Auto (plane
// of a flat face, axis of a cylindrical or conical face or of a circular edge, a point of a vertex),
// Axis, or Point (centre of a sphere or a circular edge). The element is a topological reference, so
// it follows rebuilds; an element that no longer resolves makes the reference dangling.
enum class MateReferenceUse { Auto, Axis, Point };

const char* toString(MateReferenceUse use) noexcept;
std::optional<MateReferenceUse> mateReferenceUseFromString(std::string_view text) noexcept;

// Key that decides whether two mate reference names are the same: trimmed, letters of the Latin,
// Greek and Cyrillic alphabets (and Latin-1 accents) folded to lower case. The assembly matches
// references of different parts by this key.
std::string mateReferenceKey(const std::string& name);

struct SavedMateReference {
    std::string id;    // "MateRef001"
    std::string name;  // the name the assembly matches by: non-empty, unique in the part (case-insensitive)
    TopoReference element;
    MateReferenceUse use = MateReferenceUse::Auto;
};

struct MateReferenceInfo {
    SavedMateReference saved;
    bool dangling = false;
    std::string reason;
    std::string elementName;  // current element name (after history / signature resolution)
    std::size_t index = 0;    // its index in the final shape
};

// ---- external references (B1a, docs/modeling/PART_DOCUMENT.md, "Внешние ссылки"), format version 28.
// Geometry of another component of an assembly that the part uses while it is edited in the context of
// the assembly: the edges that a sketch projects, or a face that an extrude goes up to or that a datum
// plane is offset from. The reference keeps the topological names of the elements in the SOURCE part and
// the path of the source occurrence in the assembly; the assembly fills in the geometry (in the
// coordinates of THIS part) and a stamp of the source state. The last geometry is stored in the file, so a
// part with references builds without the assembly.
enum class ExternalGeometryKind { Edges, Face };

const char* toString(ExternalGeometryKind kind) noexcept;
std::optional<ExternalGeometryKind> externalGeometryKindFromString(std::string_view text) noexcept;

// State of the link as the user sees it (the tree icon).
//  Current - the geometry matches the source;  Stale - the source changed and the part is not rebuilt yet;
//  Frozen - updates are stopped by the user (geometry as at freezing);  Broken - the link is cut, the last
//  geometry stays as plain geometry;  Lost - the source element is gone (the last geometry stays).
enum class ExternalLinkState { Current, Stale, Frozen, Broken, Lost };

const char* toString(ExternalLinkState state) noexcept;

struct SavedExternalReference {
    std::string id;    // "ExtRef001"
    std::string name;  // shown in the list; empty: the id
    ExternalGeometryKind kind = ExternalGeometryKind::Face;
    std::vector<std::uint32_t> sourcePath;  // occurrence path of the source in the assembly (empty: unknown / broken)
    std::vector<std::uint32_t> hostPath;    // occurrence path of the component that holds the part (the context)
    std::string sourceName;                 // name of the source component, for the list
    std::vector<TopoReference> elements;    // elements of the source part: one face, or one or more edges
    std::string publication;                // id of the source publication (B2); "" - direct element reference
    std::string brep;                       // geometry in the coordinates of this part (BRep text)
    std::string stamp;                      // state of the source that `brep` was built from
    bool frozen = false;
    bool locked = false;  // protected: holds its last geometry like a frozen link and cannot be unfrozen, broken, removed or renamed until unlocked
    bool broken = false;
    bool lost = false;
    std::string lostReason;
    // Not written: geometry parsed from `brep`; stamp of the source as the assembly sees it now (empty: not
    // known, the link is not stale).
    TopoDS_Shape shape;
    std::string liveStamp;
};

// ---- published geometry (B2, docs/assembly/SKELETON.md), format version 30. A part declares the elements that
// consumers may refer to: a face or an edge of the final shape, or a datum plane, datum axis or sketch of the
// tree. A consumer stores the publication id, so renaming the publication or redefining it (another element)
// does not break the link, and neither does a rebuild that renames elements (names resolve through history).
enum class PublicationKind { Face, Edge, Plane, Axis, Sketch };

const char* toString(PublicationKind kind) noexcept;
std::optional<PublicationKind> publicationKindFromString(std::string_view text) noexcept;

struct SavedPublication {
    std::string id;    // "Pub001"
    std::string name;  // unique in the part, shown to consumers
    PublicationKind kind = PublicationKind::Face;
    TopoReference element;  // Face, Edge: element of the final shape
    std::string feature;    // Plane, Axis, Sketch: id of the datum or sketch node
};

struct PublicationInfo {
    SavedPublication saved;
    bool dangling = false;  // the element or the node is gone or not built
    std::string reason;
    TopoDS_Shape shape;      // face (Face, Plane), edge (Edge, Axis) or compound of edges (Sketch)
    TopoDS_Shape plane;      // Sketch: planar face of the sketch plane (empty otherwise)
    TopoReference element;   // Face, Edge: the element as it resolves now
};

// ---- hole series of an assembly (B3), format version 31. The operation `feature` was written by the hole series
// `series` of an assembly (docs/assembly/ASSEMBLY_FEATURES.md): the assembly updates its parameters when the series or
// the positions change. Not part of the tree: recorded for undo; removing the operation removes the link.
struct SavedSeriesLink {
    std::string feature;
    std::string series;  // id of the series in the assembly ("HoleSeries001")
    std::string role;    // "clearance" or "tapped"
    bool operator==(const SavedSeriesLink&) const = default;
};

struct ExternalReferenceSpec {
    std::string name;
    std::string publication;  // id of the source publication ("" - direct element reference)
    ExternalGeometryKind kind = ExternalGeometryKind::Face;
    std::vector<std::uint32_t> sourcePath;
    std::vector<std::uint32_t> hostPath;
    std::string sourceName;
    std::vector<TopoReference> elements;
    TopoDS_Shape shape;  // geometry in the coordinates of this part
    std::string stamp;
};

// A variable of the part that the assembly may drive (adaptive part, B1b): the assembly solver treats its value as an
// unknown and the part is rebuilt with the value found. The bounds keep the value in a range the part builds in.
struct AdaptiveParameter {
    std::string variable;  // name of a variable of the document (not a measure or project variable)
    std::optional<double> min;
    std::optional<double> max;
    bool operator==(const AdaptiveParameter&) const = default;
};

struct ExternalReferenceInfo {
    SavedExternalReference saved;
    ExternalLinkState state = ExternalLinkState::Current;
    std::vector<std::string> usedBy;  // ids of the features that use the link
    std::size_t edgeCount = 0;        // Edges: number of edges of the geometry
};

struct SectionInfo {
    SavedSection saved;
    bool dangling = false;  // the datum plane is gone or is not a plane
    std::string reason;
    SectionPlane plane;     // meaningful when not dangling; `flip` applied
};

// Reference mesh of a part (docs/modeling/PART_DOCUMENT.md, "Справочная сетка"): an STL or 3MF
// file embedded in the document, placed in the part coordinates and shown for reference. It is
// not part of the feature tree: no body, no mass, no boolean operations, no rebuild.
struct ReferenceMeshSpec {
    std::string id;        // empty: "Mesh<NNN>"
    std::string label;     // empty: the file name
    std::string fileName;
    kernel::MeshFileFormat format = kernel::MeshFileFormat::Stl;
    std::string data;      // file bytes, embedded in the document
    std::string unit = "mm";  // file units: mm | cm | m | in
    kernel::Point3 rotationDegrees{0.0, 0.0, 0.0};  // about X, then Y, then Z
    kernel::Point3 translation{0.0, 0.0, 0.0};      // mm
    bool visible = true;
    double opacity = 0.5;  // display, [0.05, 1]
};

struct ReferenceMeshInfo {
    std::string id;
    std::string label;
    std::string fileName;
    kernel::MeshFileFormat format = kernel::MeshFileFormat::Stl;
    std::size_t bytes = 0;
    std::string unit;
    kernel::Point3 rotationDegrees{};
    kernel::Point3 translation{};
    bool visible = true;
    double opacity = 0.5;
    kernel::MeshReadReport report;
    kernel::MeshProperties properties;  // of the placed mesh, mm
};

// Properties of the part document (docs/modeling/PART_DOCUMENT.md, "Свойства документа"):
// what the specification, the assembly, STEP and the title block of a drawing show.
struct DocumentProperties {
    std::string designation;   // обозначение (ГОСТ 2.201), «РЦ.080.00.010»
    std::string name;          // наименование, «Брусок»
    std::string material;      // id материала библиотеки ядра (kernel::builtInMaterials) или свой id ("custom")
    std::optional<double> density;  // кг/м³; пусто — не задана
    std::string developer;     // разработчик (графа 11 «Разраб.» ГОСТ 2.104, ISO 7200 «Created by»)
    std::string organization;  // организация (графа 9 ГОСТ 2.104, ISO 7200 «Legal owner»)
    std::string note;          // примечание (графа «Примечание» спецификации ГОСТ 2.106)
    bool empty() const noexcept;
    bool operator==(const DocumentProperties&) const = default;
};

// Effective properties of a configuration (DocumentProperties with the row applied).
struct ConfigurationProperties {
    std::string designation;  // полное обозначение исполнения
    std::string name;
    std::string material;     // id материала (ячейка исполнения, иначе материал документа)
    std::optional<double> density;
};

// Sheet metal parameters of the document (docs/modeling/SHEET_METAL.md, "Параметры листа"):
// expressions of the document variables SheetThickness, BendRadius, KFactor, ReliefWidth and
// ReliefDepth, which the sheet metal features read by default, so that configurations (variable
// columns of the table) and other variables drive them. The remaining fields are the defaults of
// the sheet features' options; `flatFixedFace` is the fixed face of the flat pattern (empty: the
// largest planar face that has an opposite one).
struct SheetMetalSettings {
    std::string thickness = "2";
    std::string radius = "2";
    std::string kFactor = "0.44";
    std::string kSource = "value";          // value | din6935
    std::string relief = "rectangular";     // rectangular | obround | tear
    std::string reliefWidth = "0";
    std::string reliefDepth = "0";
    std::string material = "none";          // none | steel | stainless | aluminium | copper | brass
    std::optional<TopoReference> flatFixedFace;
    bool operator==(const SheetMetalSettings& o) const {
        return thickness == o.thickness && radius == o.radius && kFactor == o.kFactor && kSource == o.kSource &&
               relief == o.relief && reliefWidth == o.reliefWidth && reliefDepth == o.reliefDepth && material == o.material &&
               flatFixedFace.has_value() == o.flatFixedFace.has_value() &&
               (!flatFixedFace || (flatFixedFace->name == o.flatFixedFace->name && flatFixedFace->kind == o.flatFixedFace->kind));
    }
};

// Element of a body recognised from its faces (B5, docs/modeling/DIRECT_EDIT.md): a hole, a fillet, a chamfer or a boss.
struct RecognizedInfo {
    std::string id;    // "<kind>:<name of the first face>", stable while the face keeps its name
    std::string kind;  // "hole" | "fillet" | "chamfer" | "boss"
    std::vector<std::string> faces;  // element names of its faces
    double diameter = 0.0;           // hole, boss (mm)
    double depth = 0.0;              // hole: cylindrical depth, boss: height (mm)
    bool through = false;            // hole
    std::string bottom;              // hole: "none" | "flat" | "cone"
    double radius = 0.0;             // fillet (mm)
    double length = 0.0;             // fillet, chamfer (mm)
    double distance1 = 0.0;          // chamfer (mm)
    double distance2 = 0.0;
    bool convex = true;
    std::string editType;            // the node that edits it: EditHole, ChangeFilletRadius, ChangeChamfer, EditBoss
};

struct DerivedEval;  // the built source part of a derived source (part_document_internal.hpp)

class PartDocument {
public:
    explicit PartDocument(std::shared_ptr<const FeatureRegistry> registry);
    PartDocument(PartDocument&&) noexcept;
    PartDocument& operator=(PartDocument&&) noexcept;
    ~PartDocument();

    const FeatureRegistry& registry() const { return *registry_; }

    // ---- variables (expressions over other variables; bendcore::formula syntax)
    Status setVariable(const std::string& name, const std::string& expression);
    Status removeVariable(const std::string& name);
    std::vector<std::pair<std::string, std::string>> variables() const;
    // Value at the last evaluation; errors carry the cause (cycle, unknown name, syntax).
    // Also for measure variables and project variables.
    Result<double> variableValue(const std::string& name) const;

    // ---- parametrization level 2 (docs/modeling/EXPRESSIONS.md); format version 10.
    // Measure variables: mass, volume, area of the part or the distance between two named
    // elements as variables of expressions. The value is measured on the result of feature
    // `after` (empty: on the final shape); a feature that is not after `after` cannot use it, and
    // an expression that does is a cyclic dependency reported with the chain. InvalidInput: name
    // that is not an identifier, a reserved word (and, or, not) or taken by a variable, a project
    // variable or another measure; unknown `after`; Distance without two references. Replaces the
    // measure variable with the same name. One undo entry; takes effect at the next rebuild().
    Status setMeasureVariable(MeasureVariable variable);
    Status removeMeasureVariable(const std::string& name);
    std::vector<MeasureVariableInfo> measureVariables() const;

    // Rules (assert): `condition` is checked at the end of every rebuild against the values of
    // all variables, measure variables included. A violated rule of severity Error makes the
    // rebuild refused: RebuildReport::rulesOk() is false and the report lists the violations
    // with the messages of the rule in Russian and English (the model stays built, so that it
    // can be inspected and the edit undone). InvalidInput: empty or repeated id, condition that
    // does not parse. setRule replaces the rule with the same id.
    Status setRule(ParameterRule rule);
    Status removeRule(const std::string& id);
    // Rules with the result of the last rebuild.
    std::vector<RuleResult> rules() const;
    // Violations of the last rebuild (errors and warnings).
    const std::vector<RuleViolation>& violations() const noexcept { return violations_; }
    bool rulesSatisfied() const noexcept;

    // Project variables: a shared set (file "bendcore-variables") connected to the document. The
    // document keeps a copy, so that it opens without the file. A local variable of the same name
    // overrides the project one. The names of the set cannot repeat measure variables.
    // `source` identifies the set (registry name or file path). InvalidInput: the set does not
    // validate (unknown name, cycle) or a name is taken by a measure variable.
    Status attachProjectVariables(ProjectVariablesFile file, std::string source);
    Status detachProjectVariables();
    const std::optional<ProjectVariablesLink>& projectVariables() const noexcept { return project_; }
    // Project variables with their values at the last rebuild; `overridden`: a local variable
    // of the same name wins.
    struct ProjectVariableState {
        ProjectVariableValue entry;
        bool overridden = false;
    };
    std::vector<ProjectVariableState> projectVariableValues() const;
    // Replaces the copy by `current` when its content differs (one undo entry); true: the copy
    // changed, call rebuild(). InvalidInput as of attachProjectVariables (the copy stays).
    Result<bool> syncProjectVariables(const ProjectVariablesFile& current);

    // ---- configuration table (docs/modeling/PART_DOCUMENT.md, "Таблица параметров").
    // The active configuration overrides the variables and suppression flags named by its
    // non-empty cells; empty cells keep the base values. variables() and feature().suppressed
    // report the effective values; setVariable/setSuppressed on a value driven by a non-empty
    // cell of the active configuration write that cell. Removing a variable or a feature removes
    // its column. Every edit is recorded for undo and takes effect at the next rebuild().
    const ConfigurationTable& configurationTable() const noexcept;
    // Replaces the table after checking it against the document. InvalidInput naming the
    // configuration and column: unknown variable, unknown feature, invalid value (expression
    // that does not parse, suppression not 1/0, unknown material id), empty or repeated
    // designation, repeated column, wrong number of cells, unknown active configuration.
    Status setConfigurationTable(ConfigurationTable table);
    Status setConfigurationCell(std::size_t row, std::size_t column, const std::string& value);
    // Adds a column; the cells of every row take the current base value (variable expression,
    // "1"/"0" of the suppression flag, empty material).
    Status addConfigurationColumn(ConfigurationColumn column);
    // Makes a configuration active ("" — the base values). InvalidInput: no such designation.
    Status activateConfiguration(const std::string& designation);
    const std::string& activeConfiguration() const noexcept;
    // Material id of the active configuration (its non-empty material cell), else empty.
    std::string configurationMaterial() const;
    // Builds every configuration in turn and reports whether it builds, with the causes
    // (cell errors, variable errors, failed features with their messages, no solid); then
    // restores the active configuration and rebuilds. Undo history is not touched.
    std::vector<ConfigurationCheck> checkConfigurations();

    // ---- sheet metal settings (docs/modeling/SHEET_METAL.md); format version 7.
    // Setting them defines the variables SheetThickness, BendRadius, KFactor, ReliefWidth and
    // ReliefDepth with the given expressions (overwriting expressions of those variables) and keeps
    // the rest; nullopt removes the settings (the variables stay). InvalidInput: an expression that
    // does not parse, an unknown kSource, relief or material value. One undo entry.
    const std::optional<SheetMetalSettings>& sheetMetal() const noexcept { return sheetMetal_; }
    Status setSheetMetal(std::optional<SheetMetalSettings> settings);

    // ---- document properties (recorded for undo; no rebuild needed).
    // InvalidInput: density not a positive finite number; a text field with a line break other
    // than in `note`.
    const DocumentProperties& properties() const noexcept;
    Status setProperties(DocumentProperties properties);
    // Full designation of configuration `row`: a suffix row («-01») completes the document
    // designation (if set), else the designation of the first row («РЦ.080.00.010-01», ГОСТ 2.113);
    // a full designation stays as written. Out of range — empty.
    std::string configurationDesignation(std::size_t row) const;
    // Properties as the active configuration shows them: its full designation, its name (empty
    // name — the document name), its material cell (empty — the document material and density;
    // a library material brings its density). Without an active configuration — the document's.
    ConfigurationProperties effectiveProperties() const;

    // ---- tree editing; every edit takes effect at the next rebuild()
    // Inserts at `position` (default: at the rollback marker if set, else at the end).
    Result<std::string> addFeature(FeatureSpec spec, std::optional<std::size_t> position = std::nullopt);
    Status removeFeature(const std::string& id);
    Status moveFeature(const std::string& id, std::size_t newIndex);
    Status setSuppressed(const std::string& id, bool suppressed);
    Status setParameter(const std::string& id, const std::string& name, const std::string& expression);
    Status setReferences(const std::string& id, const std::string& slot, std::vector<TopoReference> refs);
    Status setOption(const std::string& id, const std::string& name, const std::string& value);
    Status setLink(const std::string& id, const std::string& slot, const std::string& target);
    // Replaces table `name` of a feature (its tableSpecs()). The columns must be those of the
    // spec (empty `columns`: the spec's) or, for a free table, identifiers that are not
    // reserved twice; every row has one cell per column; a cell is empty or an expression that
    // parses; at most spec.maxRows rows. InvalidInput otherwise.
    Status setTable(const std::string& id, const std::string& name, FeatureTable table);
    Status setSketch(const std::string& id, SketchData sketch);
    // Replaces the data of a Sketch3D node (B2b). Errors: unknown feature, a feature without 3D sketch data,
    // malformed data or an expression that does not parse.
    Status setSketch3D(const std::string& id, Sketch3DData sketch);
    // Cut list of a frame node (docs/modeling/FRAMES.md): the rows of the node `id`, or of the last frame node
    // when `id` is empty. Errors: no such node, the node is not a frame node or is not built.
    Result<std::vector<CutListRow>> cutList(const std::string& id = {}) const;
    // The same as CSV (cutListCsv).
    Result<std::string> exportCutListCsv(const std::string& id = {}) const;
    // Weld seams of a frame node (stage C2b, docs/modeling/FRAMES.md section 9): type, leg, length; the last frame node when `id` is empty.
    Result<std::vector<WeldSeam>> weldList(const std::string& id = {}) const;

    // Solves 3D sketch data that is not (yet) in the document, for the editor: expressions are evaluated with the
    // variables of the document, the references (slots vertices, edges, faces) are resolved against the body
    // before node `beforeId` (empty: the final body). Conflicting constraints are reported, not an error.
    Result<Sketch3DSolved> solveSketch3DDraft(const Sketch3DData& data,
                                              const std::map<std::string, std::vector<TopoReference>>& references,
                                              const std::string& beforeId = {}) const;
    Status setLabel(const std::string& id, const std::string& label);
    // Features at index >= position are rolled back; nullopt removes the marker.
    Status setRollback(std::optional<std::size_t> position);
    std::optional<std::size_t> rollback() const noexcept { return rollback_; }

    // ---- reference meshes (not part of the tree; recorded for undo; take effect at once).
    // The file is read and checked when added (kernel::readReferenceMesh with `limits`):
    // InvalidInput / ParseError / Unsupported of the reader prefixed with the file name.
    Result<std::string> addReferenceMesh(ReferenceMeshSpec spec, const kernel::MeshReadLimits& limits = {});
    Status removeReferenceMesh(const std::string& id);
    Status setReferenceMeshPlacement(const std::string& id, const std::string& unit, const kernel::Point3& rotationDegrees,
                                     const kernel::Point3& translation);
    Status setReferenceMeshDisplay(const std::string& id, bool visible, double opacity);
    Status setReferenceMeshLabel(const std::string& id, const std::string& label);
    std::vector<std::string> referenceMeshIds() const;
    Result<ReferenceMeshInfo> referenceMesh(const std::string& id) const;
    // Mesh in part coordinates (placement applied), mm.
    Result<std::shared_ptr<const kernel::TriangleMesh>> placedReferenceMesh(const std::string& id) const;
    // Embedded file bytes.
    Result<std::string> referenceMeshData(const std::string& id) const;
    // Section of the placed mesh by the base plane `plane` ("XY" | "XZ" | "YZ") moved by `offset`
    // along its normal, added as a new sketch on that plane (options plane, parameter offset) whose
    // geometry is construction lines between fixed points: reference geometry that is never a
    // profile. Points closer than `tolerance` to the line of their neighbours are dropped.
    // InvalidInput: unknown mesh or plane, the plane misses the mesh, more than 5000 segments.
    // D2 (docs/modeling/MESH_TO_BREP.md): the part of the placed mesh on the side the normal points away from, as a
    // new reference mesh (STL, mm; `cap`: closed by a planar face, the mesh must be closed). Returns the new id.
    Result<std::string> clipReferenceMesh(const std::string& id, const kernel::SectionPlane& plane, bool cap, std::string newId = {});
    // Distance of a point to the surface of a placed mesh, and the smallest distance between two placed meshes (vertex
    // to triangle in both directions), mm.
    Result<double> referenceMeshPointDistance(const std::string& id, const kernel::Point3& p) const;
    Result<double> referenceMeshDistance(const std::string& a, const std::string& b) const;
    // Area of region `region` (mm^2) of the built node MeshFitSurfaces `nodeId`.
    Result<double> meshRegionArea(const std::string& nodeId, std::size_t region) const;
    Result<std::string> addMeshSectionSketch(const std::string& meshId, const std::string& plane, double offset,
                                             std::string sketchId = "", double tolerance = 1.0e-6);

    // ---- saved sections and measurements (not part of the tree; recorded for undo).
    // Section: plane X, Y or Z at `offset` mm, or the datum plane `datum` moved by `offset`.
    // Empty id: Section001...; empty name: the id. InvalidInput: unknown datum, offset not finite,
    // duplicate id.
    Result<std::string> addSection(SavedSection section);
    Status editSection(const std::string& id, SavedSection section);  // the id stays
    Status removeSection(const std::string& id);
    std::vector<SectionInfo> sections() const;
    // Measurement between elements of the final shape: references come from makeReference.
    // The value is measured at once (InvalidInput / Unsupported of the kernel are returned) and
    // re-measured at every call of measurements(), so it follows rebuilds and undo.
    Result<std::string> addMeasurement(MeasurementType type, TopoReference a, std::optional<TopoReference> b = {},
                                       std::string label = {});
    Status removeMeasurement(const std::string& id);
    Status setMeasurementLabel(const std::string& id, const std::string& label);
    std::vector<MeasurementInfo> measurements() const;

    // ---- mate references (A1b), format version 27. Not part of the tree: no rebuild; recorded for undo.
    // The name is trimmed; InvalidInput: empty or longer than 64 characters, already used by another
    // reference, the element is not a face, edge or vertex of the final shape or cannot give the
    // entity that `use` asks for. Several references may point to one element.
    Result<std::string> addMateReference(std::string name, TopoReference element,
                                         MateReferenceUse use = MateReferenceUse::Auto);
    // Renames and / or changes `use` (the element stays); empty name keeps the old one.
    Status editMateReference(const std::string& id, std::string name, std::optional<MateReferenceUse> use = {});
    Status removeMateReference(const std::string& id);
    // The references with their elements found again in the final shape.
    std::vector<MateReferenceInfo> mateReferences() const;

    // ---- external references (B1a), format version 28. Not part of the tree; recorded for undo. The assembly
    // (AssemblyDocument::refreshExternalReferences) supplies the geometry; features name a reference through the
    // options "limitExternal" (Extrude: the limit face), "external" (DatumPlane, method "external": the face)
    // and "externalRefs" (Sketch: ids separated by commas, whose edges the sketch projects).
    // addExternalReference: InvalidInput: no geometry, a face reference without exactly one face, an edge reference
    // without an edge. The id is ExtRef001...
    Result<std::string> addExternalReference(ExternalReferenceSpec spec);

    // ---- hole series links (B3). InvalidInput: no such feature, empty series id or unknown role.
    Status setSeriesLink(const std::string& feature, const std::string& series, const std::string& role);
    const std::vector<SavedSeriesLink>& seriesLinks() const noexcept { return seriesLinks_; }
    bool usesSeriesLinks() const noexcept { return !seriesLinks_.empty(); }
    // New geometry from the source. true: applied (the node rebuilds at the next rebuild()); false: not applied
    // because the link is frozen or broken. The reference is current afterwards (not lost). InvalidInput: no such
    // reference, no geometry.
    Result<bool> updateExternalReference(const std::string& id, TopoDS_Shape shape, std::string stamp,
                                         std::vector<TopoReference> elements = {});
    // The stamp of the source as the assembly sees it now: differs from the stored one - the link is Stale. Not recorded
    // for undo. `lostReason` non-empty: the source element is gone (state Lost).
    Status setExternalReferenceLive(const std::string& id, const std::string& liveStamp, const std::string& lostReason = {});
    // Freeze / unfreeze. InvalidInput: locked, broken or no such reference.
    Status freezeExternalReference(const std::string& id, bool frozen);
    // Lock / unlock (protection against changes).
    Status lockExternalReference(const std::string& id, bool locked);
    // Cuts the link for good: no source, the last geometry stays. InvalidInput: locked or no such reference.
    Status breakExternalReference(const std::string& id);
    // Makes a direct link a link to the publication `publication` of the source part (docs/assembly/IN_CONTEXT.md,
    // "Перепривязка"). Only `publication` changes: geometry, stamp and elements stay. The part does not know the
    // publications of the source: the caller (AssemblyDocument::rebindLink) checks that the publication exists and
    // covers the same element. One step of undo. InvalidInput: no such reference, locked, broken, empty publication.
    Status rebindToPublication(const std::string& reference, const std::string& publication);
    // InvalidInput: locked, used by a feature, or no such reference.
    Status removeExternalReference(const std::string& id);
    Status renameExternalReference(const std::string& id, std::string name);
    std::vector<ExternalReferenceInfo> externalReferences() const;
    // Adds projected curves for the edges of the external reference `id` to the sketch `sketchId`
    // (the sketch plane at the last rebuild; the references of the sketch keep their numbers): every edge becomes a
    // sketch curve pinned at its projection that follows the source at every rebuild. Returns the new sketch curve
    // numbers (1-based); edges that project to a point are skipped. InvalidInput: no such sketch or reference, the
    // reference is not of edges.
    Result<std::vector<std::size_t>> projectExternalEdges(const std::string& sketchId, const std::string& id, bool construction = true);
    // ---- published geometry (B2), format version 30. Not part of the tree; recorded for undo.
    // publishElement: a face or edge of the final shape (element index of TopologyIndex); publishFeature: a datum
    // plane, datum axis or sketch node. InvalidInput: empty or duplicate name (at most 128 characters), no such
    // element or node, a node that is not built. Returns the id "Pub001".
    Result<std::string> publishElement(std::string name, ElementKind kind, std::size_t index);
    Result<std::string> publishFeature(std::string name, const std::string& featureId);
    Status redefinePublication(const std::string& id, ElementKind kind, std::size_t index);
    Status redefinePublication(const std::string& id, const std::string& featureId);
    Status renamePublication(const std::string& id, std::string name);
    Status removePublication(const std::string& id);
    std::vector<PublicationInfo> publications() const;
    std::optional<PublicationInfo> publication(const std::string& id) const;
    // Skeleton part (B2): a tree of sketches and datum planes, axes, points and coordinate systems only. Returns
    // the reference geometry as a named shape: a planar face of 2 x halfSize per datum plane ("<id>:plane"), an
    // edge of 2 x halfSize per datum axis ("<id>:axis"; halfSize 50 mm gives 100 mm, the default) and the curves of every sketch ("<sketch>:E<entity>"), so that
    // components can be mated to it by element name. InvalidInput: not a skeleton (a feature that builds a body,
    // a node that is not built, or no plane, axis or sketch, or halfSize that is not finite and positive).
    // The names of the elements do not depend on halfSize; the planes and axes are symmetric about their
    // origin, so their anchors and directions do not move when the size changes.
    Result<NamedShape> referenceGeometry(double halfSize = 50.0) const;
    // Half size of the plane faces and axis edges of published planes and axes (publications()). Not saved: the
    // assembly sets it from Definition::skeletonSize, so that a publication stands for the element of the skeleton.
    void setReferenceHalfSize(double halfSize) noexcept { if (halfSize > 0.0) referenceHalfSize_ = halfSize; }
    double referenceHalfSize() const noexcept { return referenceHalfSize_; }
    bool isSkeleton() const;
    // true: the part publishes geometry, takes a reference through a publication or uses an external datum axis.
    bool usesPublishedGeometry() const;

    // true: some node uses the external references and the file needs format version 28.
    bool usesExternalReferences() const;

    // ---- adaptive parameters (B1b, format version 29): variables the assembly drives. Not in the feature tree, recorded for
    // undo. `adaptive` false removes the mark. InvalidInput: no such local variable, a bound that is not finite, min > max.
    Status setAdaptiveParameter(const std::string& variable, bool adaptive, std::optional<double> min = std::nullopt,
                                std::optional<double> max = std::nullopt);
    // Marked variables that still exist, in marking order.
    std::vector<AdaptiveParameter> adaptiveParameters() const;
    // true: the document marks a variable as adaptive and the file needs format version 29.
    bool usesAdaptiveParameters() const;

    // ---- saved geometry analyses (B6; docs/modeling/ANALYSIS_LEVEL2.md), format version 19. Not part
    // of the tree: they change nothing, no rebuild; recorded for undo. Empty id: Analysis001...; empty
    // name: the id. InvalidInput: unknown parameter or kind, a value that is not finite, duplicate id.
    Result<std::string> addAnalysis(SavedAnalysis analysis);
    Status editAnalysis(const std::string& id, SavedAnalysis analysis);  // the id stays
    Status removeAnalysis(const std::string& id);
    // The saved analyses with their elements found again in the target shape.
    std::vector<AnalysisInfo> analyses() const;
    // Runs an analysis (saved or not) on its target: the final shape, or a step of the tree ("before:<id>",
    // "after:<id>"). `external` replaces the reference of a comparison (an imported body). InvalidInput
    // for a dangling element, an unusable direction or a missing target; the errors of the analyses.
    Result<AnalysisRun> runAnalysis(const SavedAnalysis& analysis, const TopoDS_Shape* external = nullptr) const;

    // ---- undo / redo. Every successful editing call (variables, features, rollback) is
    // recorded; calls between beginTransaction and commitTransaction form one entry.
    // undo/redo restore the definitions and rebuild; results of restored states are reused
    // from the per-feature result pool, so volumes and names come back exactly.
    Status beginTransaction(const std::string& name);
    Status commitTransaction();
    // Restores the state at beginTransaction (without rebuilding) and drops the transaction.
    Status abortTransaction();
    bool inTransaction() const noexcept;
    bool canUndo() const noexcept;
    bool canRedo() const noexcept;
    Result<RebuildReport> undo();
    Result<RebuildReport> redo();
    std::vector<TransactionInfo> undoHistory() const;  // oldest first
    std::vector<TransactionInfo> redoHistory() const;  // next redo last
    void clearHistory();

    // ---- derived parts (A6; docs/modeling/BODIES_LEVEL2.md); format version 14.
    // Adds a source part: `source.json` must be a part document (fromJson) that builds and has at
    // least one body, `source.configuration` one of its configurations. Empty id: Source001...
    // InvalidInput: repeated id, a source that does not load, has no body or no such configuration.
    // One undo entry; the features that use it see it at the next rebuild().
    Result<std::string> addDerivedSource(DerivedSource source);
    // Takes a new version of the source part (its JSON). true: the content changed (the revision
    // grew, call rebuild()); false: it is the same. InvalidInput as of addDerivedSource.
    Result<bool> updateDerivedSource(const std::string& id, std::string json);
    Status setDerivedSourceConfiguration(const std::string& id, const std::string& configuration);
    // InvalidInput: the id is used by a feature.
    Status removeDerivedSource(const std::string& id);
    std::vector<DerivedSourceInfo> derivedSources() const;
    // A new part made of the bodies `bodyNames` of this part (empty: all of them) as a derived
    // part: it holds this part as its source (a copy of toJson() without the cache) and one
    // feature DerivedPart that inserts the bodies, so that a change of the source reaches it
    // through updateDerivedSource. `name` becomes the name of the new part's properties.
    // InvalidInput: this part has no such body or no body; the new part is built.
    Result<PartDocument> saveBodiesAsPart(const std::vector<std::string>& bodyNames, const std::string& name) const;
    // Product of the orientation of the built features: -1 for a mirror (opposite-hand) part,
    // 1 otherwise; two mirrors give 1.
    int orientationSign() const;

    // ---- recognition of the elements of a body (B5; docs/modeling/DIRECT_EDIT.md), format version 21.
    // The holes, fillets, chamfers and bosses of the shape the feature `beforeId` sees (empty: the final shape),
    // with the names of their faces. InvalidInput: no such feature or no body.
    Result<std::vector<RecognizedInfo>> recognizedElements(const std::string& beforeId = {}) const;
    // Adds the editable node of a recognised element (EditHole, ChangeFilletRadius, ChangeChamfer, EditBoss) with its
    // numbers and faces, at the end of the tree (before the rollback marker). Returns the id of the new node.
    // InvalidInput: no such element (the id comes from recognizedElements of the final shape).
    Result<std::string> convertRecognized(const std::string& elementId);

    // ---- evaluation
    RebuildReport rebuild();

    // ---- queries (state as of the last rebuild)
    std::size_t size() const noexcept;
    std::vector<std::string> featureIds() const;
    std::optional<std::size_t> indexOf(const std::string& id) const;
    Result<FeatureInfo> feature(const std::string& id) const;
    // Shape seen by feature `id` (last valid result before it); empty NamedShape if none.
    Result<NamedShape> inputOf(const std::string& id) const;
    // Last valid shape of the active part of the tree.
    NamedShape finalShape() const;
    // Bodies of the final shape (multibody part): name, volume, number of faces.
    std::vector<BodyInfo> bodies() const;
    // Surface bodies of the final shape (folder "Surfaces" of the tree): name, area, faces, free edges,
    // visibility. The solid operations do not see them (docs/modeling/SURFACES.md).
    std::vector<SurfaceInfo> surfaceBodies() const;
    // Visibility of a surface body (display only: the body stays in the model; recorded for undo).
    // InvalidInput: the final shape has no surface body of this name. Kept in the file (format 18).
    Status setSurfaceVisible(const std::string& name, bool visible);
    const std::vector<std::string>& hiddenSurfaces() const noexcept { return hiddenSurfaces_; }

    // ---- persistence (format "bendcore-part", version kFormatVersion)
    // Version 4 adds "configurations", version 5 "referenceMeshes", version 6 "sections" and
    // "measurements", version 7 the modes of fillet, chamfer and shell of level 2 (A2: variable
    // radius, section shape, face-face, full round, setbacks, vertex chamfer, flip, face
    // thickness, extended edge selection); a document is written with
    // the lowest version that holds its content (v3 without a table and meshes).
    // Version 8 adds "sheetMetal" (SheetMetalSettings) and is written for a document with those
    // settings or with sheet metal features.
    // Version 9 adds sketches of level 2 (splines through points, conics, blocks, derived
    // curves, curvature and length constraints).
    // Version 10 adds extrude, revolve and sweep of level 2 (A3: start from an offset, vertex or
    // surface, end to a vertex, body or offset from a surface, draft in both directions, revolve
    // to a vertex or surface in two directions, twist and support surface of a sweep).
    // Version 13 adds patterns of level 2 (A5): features CurvePattern, SketchPointPattern,
    // TablePattern, FillPattern, VariationalPattern, the "tables" of a feature and the skipped and
    // mirrored instances of the linear, circular and body patterns.
    // Version 11 adds holes of level 2 (features HoleWizard, SteppedHole, CosmeticThread; thread
    // attribute "thread.taper" of the element map).
    // Version 12 adds "measureVariables", "rules" and "projectVariables" (parametrization level 2,
    // C3) and is written for a document that has any of them.
    // Version 14 adds bodies of level 2 (A6: features SplitBody, MoveBody, ScaleBody, MirrorPart,
    // DerivedPart and the "derivedSources" of the document); version 13 belongs to the arrays of
    // level 2 (A5), and a reader of version 14 reads the content of 13.
    // Version 15 adds curves of level 2 (B2a: features Helix, CurveThroughPoints, ProjectedCurve,
    // IntersectionCurve, CompositeCurve, EquationCurve, SplitLine, Spring, ModeledThread; a sweep or
    // a curve pattern along a curve node); a reader of version 15 reads the content of 14.
    // Version 16 adds the loft of level 2 and the boundary operation (B3). Version 18 adds the surface
    // bodies of level 2 (B4a: the features PlanarSurface, FillSurface, OffsetSurface, ExtendSurface,
    // KnitSurface, ThickenSurface, the option "result" = "surface" of Extrude, Revolve, Sweep and Loft,
    // and the "hiddenSurfaces" of the document); a reader of version 18 reads the content of 16.
    // Version 17 adds the 3D sketch (B2b: the node Sketch3D and the curve guides or centre line of Loft).
    // Version 19 adds the saved geometry analyses (B6: "analyses"); a reader of version 19 reads every
    // earlier version. Version 21 adds the direct editing nodes (B5: ImportBody, DeleteFaceHeal, OffsetFaces,
    // MoveFace, ChangeFilletRadius, ChangeChamfer, EditHole, EditBoss, FaceDimension); version 20 adds the
    // surface operations on bodies (B4b).
    // Version 22 adds the text of a sketch and the nodes Wrap and Emboss (C1, docs/modeling/TEXT_WRAP.md).
    // Version 23 adds the frames (C2a: the nodes Frame and TrimExtendMember, docs/modeling/FRAMES.md).
    // Version 24 adds the weldments (C2b: the nodes EndCap, Gusset, Plate and Weld).
    // Version 25 adds the mould nodes MoldScale, PartingLine, PartingSurface and MoldSplit (D1, docs/modeling/MOLDS.md).
    // Version 26 adds the mesh nodes (D2: MeshToBody, MeshFitSurfaces, MeshBoolean, docs/modeling/MESH_TO_BREP.md).
    // Version 27 adds the mate references (A1b: "mateReferences").
    // Version 28 adds the external references (B1a: "externalReferences" and the options "limitExternal",
    // "external", "externalRefs" of Extrude, DatumPlane and Sketch).
    // Version 29 adds the adaptive parameters (B1b: "adaptiveParameters", docs/assembly/IN_CONTEXT.md).
    static constexpr int kFormatVersion = 31;
    Result<std::string> toJson(const SaveOptions& options = {}) const;
    // Loads, migrates older versions and rebuilds. Errors: ParseError (not JSON, missing
    // fields), Unsupported (newer version, unknown feature type).
    static Result<PartDocument> fromJson(std::string_view json, std::shared_ptr<const FeatureRegistry> registry,
                                         RebuildReport* report = nullptr);

    struct Node;
    struct State;
    struct Transactions;
    struct MeshEntry;

private:
    Status checkExpression(const std::string& expression) const;
    // The built source part `id` (cached by its content and configuration); nullptr: no source.
    std::shared_ptr<const DerivedEval> evaluateDerived(const std::string& id);
    DerivedSource* derivedEntry(const std::string& id);
    Status validateTable(const ConfigurationTable& table) const;
    Status validateSheetMetal(const SheetMetalSettings& settings) const;
    // Variables with the overrides of the active configuration.
    std::vector<std::pair<std::string, std::string>> effectiveVariables() const;
    // Effective variables with the project variables (not overridden locally) first.
    std::vector<std::pair<std::string, std::string>> effectiveAllVariables() const;
    bool isVariableName(const std::string& name) const;  // local or project
    // Removes the variable columns of the table whose variable no longer exists.
    void pruneConfigurationColumns();
    // Evaluates the rules; called at the end of rebuild().
    void evaluateRules(RebuildReport& report);
    // Suppression of a node with the override of the active configuration.
    bool effectiveSuppressed(const Node& node) const;
    // Writes the non-empty cell of the active configuration that drives (kind, target);
    // false when no such cell exists.
    bool writeDrivenCell(ConfigurationColumnKind kind, const std::string& target, const std::string& value);
    void removeColumns(ConfigurationColumnKind kind, const std::string& target);
    Node* node(const std::string& id);
    const Node* node(const std::string& id) const;
    MeshEntry* meshEntry(const std::string& id);
    const MeshEntry* meshEntry(const std::string& id) const;
    // Stores the current value of every resolved saved measurement (the last one found, kept in
    // the file while the measurement is dangling); called at the end of rebuild().
    void refreshMeasurementValues();
    State captureState() const;
    void restoreState(State state);
    // Records an undo entry with `before` (state before a successful edit).
    void recordEdit(const std::string& name, State before);

    std::shared_ptr<const FeatureRegistry> registry_;
    std::vector<std::unique_ptr<Node>> nodes_;
    std::vector<std::pair<std::string, std::string>> variables_;
    std::map<std::string, Result<double>> variableValues_;
    std::optional<std::size_t> rollback_;
    ConfigurationTable table_;
    DocumentProperties properties_;
    std::optional<SheetMetalSettings> sheetMetal_;
    std::vector<MeshEntry> meshes_;
    std::vector<DerivedSource> derived_;
    std::map<std::string, std::shared_ptr<const DerivedEval>> derivedEval_;  // by source id, keyed by its content
    std::vector<SavedSection> sections_;
    std::vector<SavedMeasurement> measurements_;
    std::vector<SavedMateReference> mateReferences_;
    std::vector<SavedExternalReference> externalReferences_;
    std::vector<SavedPublication> publications_;
    double referenceHalfSize_ = 50.0;
    std::vector<SavedSeriesLink> seriesLinks_;
    std::vector<std::string> hiddenSurfaces_;  // names of the hidden surface bodies
    std::vector<SavedAnalysis> analyses_;
    std::vector<MeasureVariable> measureVariables_;
    std::vector<ParameterRule> rules_;
    std::vector<AdaptiveParameter> adaptive_;
    std::optional<ProjectVariablesLink> project_;
    std::map<std::string, std::string> measureErrors_;    // last rebuild: measure variable -> why it has no value
    std::map<std::string, std::string> measureAfter_;     // last rebuild: measure variable -> feature measured
    std::vector<RuleResult> ruleResults_;
    std::vector<RuleViolation> violations_;
    std::unique_ptr<Transactions> transactions_;
};

}  // namespace bendcore::modeling
