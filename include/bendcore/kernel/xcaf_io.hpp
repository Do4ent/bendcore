#pragma once

// STEP with assembly structure, names, colours and layers (XCAF), through memory buffers
// only (docs/kernel/XCAF_IO.md).
//
// readStepAssembly() reads STEP text with STEPCAFControl_Reader into a temporary XCAF
// document and converts it into AssemblyDocument, a plain value structure that does not
// depend on OCAF: part and assembly definitions (prototypes), components (occurrences)
// with TopLoc_Location, names, colours of definitions, components and faces, layers and
// the length units of the file, PRODUCT id and description of the definitions, NAUO id,
// description and reference designator of the components. writeStepAssembly() builds an XCAF document from such a
// structure and writes it with STEPCAFControl_Writer as AP214 or AP242.
//
// Lengths are millimetres inside bendcore; colours are sRGB components in [0, 1], the
// space of STEP COLOUR_RGB.

#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/step_io.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <TopLoc_Location.hxx>

namespace bendcore::kernel {

struct AssemblyColor {
    double r = 0.0;  // sRGB, 0..1
    double g = 0.0;
    double b = 0.0;
    double alpha = 1.0;  // 1 = opaque; STEP SURFACE_STYLE_TRANSPARENT stores 1 - alpha
};

// Surface colour of one face of a part; faceIndex is the TopologyIndex of the part shape.
struct FaceColor {
    std::uint32_t faceIndex = 0;
    AssemblyColor color;
};

// ------------------------------------------------------------------------------- PMI
// Product and manufacturing information of a part (STEP AP242 semantic PMI: dimensions with
// tolerances, geometric tolerances with datums; docs/modeling/EXCHANGE_LEVEL2.md). Elements are
// faces, edges or vertices of the part shape, named by their TopologyIndex index. Values are
// millimetres for lengths and degrees for angles; the writer converts them to the units of the
// file (STEP length unit option, plane angle unit radian or degree as OCCT writes them).

enum class PmiElementKind { Face, Edge, Vertex };

struct PmiElement {
    PmiElementKind kind = PmiElementKind::Face;
    std::uint32_t index = 0;  // TopologyIndex::faces()/edges()/vertices()
};

enum class PmiDimensionType {
    LinearDistance,  // two elements, distance between them (DIMENSIONAL_LOCATION)
    Angle,           // two elements, angle between them (ANGULAR_LOCATION), degrees
    Diameter,        // one element: cylindrical face, cone, circular edge (DIMENSIONAL_SIZE)
    Radius,          // one element
    Length,          // one edge: curve length
};

// Deviations from the nominal value in the units of the value: upper >= 0 >= lower is the
// usual case, but ISO 286 gives both of one sign for interference fits (k6: +0.002 / +0.015),
// so only upper >= lower is required.
struct PmiTolerance {
    double upper = 0.0;
    double lower = 0.0;
};

struct PmiDimension {
    PmiDimensionType type = PmiDimensionType::LinearDistance;
    std::vector<PmiElement> elements;  // 2 for LinearDistance and Angle, else 1
    double value = 0.0;                // nominal: mm, degrees for Angle; > 0
    std::optional<PmiTolerance> tolerance;  // written as PLUS_MINUS_TOLERANCE (TOLERANCE_VALUE)
    // Tolerance class that the deviations come from ("H7", "js6"). Informational: OCCT writes
    // LIMITS_AND_FITS with a grade shifted by two (IT7 as '9'), so the class itself is not
    // written; the deviations carry the meaning. Kept for the caller's report.
    std::string toleranceClass;
};

enum class PmiGeometricToleranceType {
    Straightness,
    Flatness,
    Circularity,
    Cylindricity,
    Parallelism,
    Perpendicularity,
    Angularity,
    Position,
    Concentricity,
    Symmetry,
    Coaxiality,
    ProfileOfLine,
    ProfileOfSurface,
    CircularRunout,
    TotalRunout,
};

// A datum feature: a letter label ("A") on a face, edge or vertex of the part.
struct PmiDatum {
    std::string label;
    PmiElement element;
};

struct PmiGeometricTolerance {
    PmiGeometricToleranceType type = PmiGeometricToleranceType::Flatness;
    PmiElement element;       // the toleranced feature
    double value = 0.0;       // tolerance zone width or diameter, mm, > 0
    bool diameterZone = false;  // the zone is a cylinder of this diameter (position of an axis)
    // Datum labels (primary, secondary, tertiary), each one defined in PmiData::datums. Form
    // tolerances (straightness, flatness, circularity, cylindricity) take none; orientation,
    // location and runout tolerances take 1 to 3.
    std::vector<std::string> datums;
};

struct PmiData {
    std::vector<PmiDimension> dimensions;
    std::vector<PmiDatum> datums;
    std::vector<PmiGeometricTolerance> geometricTolerances;
    bool empty() const noexcept { return dimensions.empty() && datums.empty() && geometricTolerances.empty(); }
};

// Name of a tolerance type for messages ("flatness", "position").
const char* toString(PmiGeometricToleranceType type) noexcept;

// Occurrence of a definition inside an assembly definition.
struct AssemblyComponent {
    std::string name;            // NEXT_ASSEMBLY_USAGE_OCCURRENCE name
    std::size_t definition = 0;  // index into AssemblyDocument::definitions
    TopLoc_Location location;    // placement relative to the parent assembly
    std::optional<AssemblyColor> color;  // overrides the colour of the definition
    // Read only: STEPCAFControl_Writer cannot write layers of an occurrence, so
    // writeStepAssembly() rejects a non-empty list with Unsupported.
    std::vector<std::string> layers;
    // NAUO id. On write an empty id lets OCCT number the occurrences ('1', '2', ...);
    // readStepAssembly() always fills it from the file.
    std::string instanceId;
    std::string description;  // NAUO description
    // NAUO reference_designator (optional attribute; '$' in the file when absent).
    std::optional<std::string> referenceDesignator;
};

enum class DefinitionKind { Part, Assembly };

// Prototype: a part (shape in its own coordinates) or an assembly (list of components).
struct AssemblyDefinition {
    DefinitionKind kind = DefinitionKind::Part;
    std::string name;  // PRODUCT name
    Shape shape;                                // Part only
    std::vector<AssemblyComponent> components;  // Assembly only
    std::optional<AssemblyColor> color;         // surface colour of the whole definition
    std::vector<FaceColor> faceColors;          // Part only; ascending faceIndex, unique
    std::vector<std::string> layers;            // written for parts only (see writeStepAssembly)
    // PRODUCT id (designation, part number). On write nullopt gives id = name (the OCCT
    // default); readStepAssembly() always fills it from the file.
    std::optional<std::string> productId;
    std::string description;  // PRODUCT description
    // Part only: semantic PMI of the part. Written by writeStepAssembly() with
    // StepSchema::AP242 (other schemas cannot carry it: InvalidInput); read back only by
    // readStepAssemblySet() with StepSetReadOptions::pmi. IGES does not carry PMI: writeIgesAssembly() returns Unsupported.
    PmiData pmi;
};

struct AssemblyDocument {
    std::vector<AssemblyDefinition> definitions;
    // Top-level (free) definitions in file order. Every definition is either a root or
    // used by at least one component, never both.
    std::vector<std::size_t> roots;
    // Filled by readStepAssembly(): length unit names of the file as OCCT reports them
    // (e.g. "millimetre", "metre", "INCH"), and millimetres per file unit when all
    // representations use one unit that is known (nullopt otherwise). Ignored on write.
    std::vector<std::string> fileLengthUnits;
    std::optional<double> fileUnitMm;
    // Information that was present in the file but has no place in this structure
    // (path-specific SHUO styles); empty when nothing was dropped.
    std::vector<std::string> warnings;
};

enum class StepSchema { AP214, AP242 };

struct AssemblyWriteOptions {
    StepSchema schema = StepSchema::AP214;
    StepLengthUnit fileUnit = StepLengthUnit::Millimetre;
};

// Errors: empty input, unparsable text, no transferable roots -> ParseError; transfer that
// yields no shape -> OperationFailed.
Result<AssemblyDocument> readStepAssembly(std::string_view data);
// The same from a ByteSource, read in pieces without a copy of the whole text (step_io.hpp).
Result<AssemblyDocument> readStepAssembly(const ByteSource& data);

// Errors: inconsistent structure (index out of range, cycle, a definition that is neither a
// root nor used, null part shape, empty assembly, colour outside [0, 1], face index out of
// range or repeated) -> InvalidInput; layers on an assembly or a component (STEP cannot
// carry them through STEPCAFControl_Writer) -> Unsupported; OCCT transfer failure ->
// OperationFailed; stream write failure -> IoError.
Result<std::string> writeStepAssembly(const AssemblyDocument& document,
                                      const AssemblyWriteOptions& options = {});

// ------------------------------------------------------------------------------- STEP file sets
// An assembly as a set of STEP files (docs/kernel/XCAF_IO.md, "STEP with external references"):
// the main file holds the product structure and refers to one file per part through
// DOCUMENT_FILE entities (STEPCAFControl_Writer multi-file mode).

struct StepFile {
    std::string name;  // file name without directories
    std::string data;  // STEP text
};

// The first file of the result is the main file `<stem>.stp`; the others are the external part
// files `<stem>_<product name>.stp`. Names, colours, layers, PRODUCT id and description are written.
// The multi-file writer has no GD&T pass, so the file of a part with PMI is written again by
// writeStepAssembly() (AP242 only) under the same name. Errors as writeStepAssembly(); a stem
// that is not a plain file name -> InvalidInput.
Result<std::vector<StepFile>> writeStepAssemblySet(const AssemblyDocument& document, const std::string& stem,
                                                   const AssemblyWriteOptions& options = {});

struct StepSetReadOptions {
    // Read the dimensions of the GD&T table into AssemblyDefinition::pmi of the parts they refer
    // to (nominal value, type, tolerances; datums and geometric tolerances are not read).
    bool pmi = false;
};

// Reads the file `mainName` of the set with every file it refers to. Errors: InvalidInput (no
// such file, a name with directories or a repeated name), ParseError, and a part whose external
// file is not in the set -> IoError naming the file.
Result<AssemblyDocument> readStepAssemblySet(const std::vector<StepFile>& files, const std::string& mainName,
                                             const StepSetReadOptions& options = {});

// ------------------------------------------------------------------------------- IGES
// IGES 5.3 through IGESCAFControl (docs/kernel/XCAF_IO.md, "IGES"). Names and colours are
// carried; IGES has no product structure comparable to STEP, so the reader returns what
// IGESCAFControl_Reader puts into XCAF (usually one part per top-level entity) and the
// writer turns occurrences into located copies.

enum class IgesWriteMode {
    BRep,   // manifold solid B-rep objects (entity 186): a solid reads back as a solid
    Faces,  // trimmed surfaces (entity 144) only, as most CAD systems write IGES
};

struct IgesWriteOptions {
    IgesWriteMode mode = IgesWriteMode::BRep;
    StepLengthUnit fileUnit = StepLengthUnit::Millimetre;
};

struct IgesReadOptions {
    // A part that arrives as faces without a solid (trimmed-surface IGES) is sewn
    // (BRepBuilderAPI_Sewing with this tolerance, mm) and, when the sewn shell is closed,
    // turned into a solid; `warnings` reports every part treated so. 0 disables sewing.
    double sewingTolerance = 1.0e-3;
    // A top-level part of several solids becomes an assembly with one part per solid (names
    // from the XCAF sub-shape labels, colours from the faces). IGES writers put the bodies of
    // an assembly under one root, so this recovers the parts; false keeps one multi-body part.
    bool splitSolids = true;
    std::size_t maxInputBytes = kStepDefaultMaxInputBytes;
};

// The IGES reader of OCCT reads only from a file by its name (C stdio, IGESFile_Read): there
// is no stream reader (IGESSelect_WorkLibrary has no ReadStream; docs/kernel/XCAF_IO.md,
// «IGES без копии файла»). The text is written to a temporary file
// (std::filesystem::temp_directory_path(); MEMFS /tmp in WebAssembly) that is removed after
// reading. Errors: empty or oversized input -> ParseError / InvalidInput; text OCCT cannot
// load, no transferable entities -> ParseError; temporary file not writable -> IoError;
// transfer without shapes -> OperationFailed. File unit: converted to mm, `fileLengthUnits`
// holds the unit name of the global section.
Result<AssemblyDocument> readIgesAssembly(std::string_view data, const IgesReadOptions& options = {});
// The same from a ByteSource: the temporary file is written in pieces of 1 MiB, so no copy of
// the whole text is made in this process's memory (in WebAssembly the file lives in MEMFS,
// outside the module's linear memory).
Result<AssemblyDocument> readIgesAssembly(const ByteSource& data, const IgesReadOptions& options = {});
// The same from an existing file, read in place (no temporary copy). The same checks and errors;
// a file that cannot be opened -> IoError. The WebAssembly bindings put the bytes of a JS buffer
// into MEMFS without a copy and read them with this (src/wasm/js_byte_source.hpp).
Result<AssemblyDocument> readIgesAssemblyFile(const std::string& path, const IgesReadOptions& options = {});

// Same structural checks and errors as writeStepAssembly(); layers are not written.
Result<std::string> writeIgesAssembly(const AssemblyDocument& document, const IgesWriteOptions& options = {});

// One part occurrence in world coordinates, found by walking the tree from a root.
struct PlacedPart {
    std::size_t root = 0;                  // index into AssemblyDocument::roots
    std::vector<std::size_t> componentPath;  // component index at each assembly level
    std::size_t definition = 0;            // the part definition
    std::string path;                      // names joined by '/', root name first
    TopLoc_Location location;              // world placement (product of the path)
    Shape shape;                           // part shape moved by location
    // Effective surface colour, resolved like XCAFPrs_DocumentExplorer: inherited from the
    // parent, replaced by the colour of the definition, replaced by that of the component.
    std::optional<AssemblyColor> color;
    std::vector<FaceColor> faceColors;  // face colours of the part (override `color`)
};

// Errors: the same structural checks as writeStepAssembly() -> InvalidInput.
Result<std::vector<PlacedPart>> flattenAssembly(const AssemblyDocument& document);

}  // namespace bendcore::kernel
