#pragma once

// Shared helpers of the part document features (sketch_features.cpp, part_features.cpp).

#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <TopoDS_Edge.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Pln.hxx>

#include <bendcore/modeling/surfaces.hpp>

#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace bendcore::modeling::features {

namespace detail {

inline Result<FeatureOutput> fail(ErrorCode code, std::string message) {
    return Result<FeatureOutput>::failure(code, std::move(message));
}

inline std::string num(double v) {
    std::ostringstream os;
    os << v;
    return os.str();
}

}  // namespace detail

// Plane chosen by an option value: "XY" (normal +Z, X = +X), "XZ" (normal -Y, X = +X),
// "YZ" (normal +X, X = +Y), "face" (planar face of reference slot faceSlot, outward
// normal), "datum" (datum plane of link datumLink).
Result<gp_Pln> planeFromOption(const FeatureContext& ctx, const std::string& choice, const char* faceSlot,
                               const char* datumLink);
// Axis chosen by an option value: "X", "Y", "Z" (through the origin), "face" (axis of a
// cylindrical/conical face), "edge" (straight edge), "datum" (datum axis of link datumLink).
Result<gp_Ax1> axisFromOption(const FeatureContext& ctx, const std::string& choice, const char* faceSlot,
                              const char* edgeSlot, const char* datumLink);

// ---- shared by the patterns (pattern_features.cpp)
// Source feature of a pattern (link "feature"): its tool body and mode. Failure: link not set, no tool.
Result<const LinkedFeature*> patternSource(const FeatureContext& ctx);
// Output of a pattern from the result of the kernel (threads of the copies, copies for assemblies).
FeatureOutput patternOutput(FeatureResult result, const LinkedFeature* source, std::optional<FeatureMode> mode,
                            const NamedShape& input);
// Bodies designated by the face references of `slot` (any face of a body).
Result<std::vector<TopoDS_Shape>> selectedBodies(const FeatureContext& ctx, const char* slot);
// Copies of the bodies of reference slot "bodies" by `transforms` (option "merge").
Result<FeatureOutput> copySelectedBodies(const FeatureContext& ctx, const std::vector<gp_Trsf>& transforms);
// Edges of a path in the order of the traversal and oriented along it: the sketch of link `link`
// (choice "sketch") or the chain of the model edges of slot `edgesSlot` (choice "edges").
Result<std::vector<TopoDS_Edge>> pathEdgesOf(const FeatureContext& ctx, const std::string& choice, const char* link,
                                             const char* edgesSlot);

// Skipped and mirrored instances of every pattern: tables "skip" and "mirrorList" (column index),
// options "mirror" (none | listed | all) and "mirrorAxis" (X | Y | Z).
std::vector<TableSpec> instanceTableSpecs();
std::vector<OptionSpec> instanceOptionSpecs();
Result<InstanceSelection> instanceSelectionOf(const FeatureContext& ctx);
// Bodies designated by face references of slot `slot` (any face of a body), without repeats.
// InvalidInput: a face that belongs to no body.
Result<std::vector<TopoDS_Shape>> bodiesOf(const FeatureContext& ctx, const char* slot);

// Curve of a link slot: a curve node (Helix, CurveThroughPoints, ProjectedCurve, IntersectionCurve,
// CompositeCurve, EquationCurve) or a sketch (one chain of its profile curves); curve_features.cpp.
Result<TopoDS_Shape> linkedCurveShape(const FeatureContext& ctx, const char* slot);
// Types of the curve nodes (the accepted types of a curve link).
std::vector<std::string> curveLinkTypes();
// Helix, CurveThroughPoints, ProjectedCurve, IntersectionCurve, CompositeCurve, EquationCurve,
// SplitLine, Spring, ModeledThread (curve_features.cpp, docs/modeling/CURVES_LEVEL2.md).
void addCurveFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);

// Surface nodes: PlanarSurface, FillSurface, OffsetSurface, ExtendSurface, KnitSurface, ThickenSurface
// (surface_features.cpp, docs/modeling/SURFACES.md).
void addSurfaceFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// MoldScale, PartingLine, PartingSurface, MoldSplit (mold_features.cpp, docs/modeling/MOLDS.md).
void addMoldFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// Wrap, Emboss (wrap_features.cpp, docs/modeling/TEXT_WRAP.md).
void addWrapFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// Output of an operation that returns the whole new state of the part with surface bodies.
FeatureOutput surfaceOutput(FeatureResult r);
// Contours of a sketch for a surface: the closed regions (with holes) or the open path.
Result<std::vector<SurfaceContour>> surfaceContoursOf(const FeatureContext& ctx, const char* slot,
                                                      std::vector<std::shared_ptr<const NamedShape>>& names);
// `op` applied to every contour of the sketch in `slot` in turn (extrude/revolve/sweep in the surface mode).
Result<FeatureOutput> surfaceThroughContours(
    const FeatureContext& ctx, const char* slot, const char* what,
    const std::function<Result<FeatureResult>(const SurfaceContour&, const TopoDS_Shape&)>& op);
// Direct editing: ImportBody, DeleteFaceHeal, OffsetFaces, MoveFace, ChangeFilletRadius, ChangeChamfer, EditHole,
// EditBoss, FaceDimension (direct_edit_features.cpp, docs/modeling/DIRECT_EDIT.md).
void addDirectEditFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);

// Frames: Frame, TrimExtendMember (frame_features.cpp, docs/modeling/FRAMES.md).
void addFrameFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// Mesh nodes: MeshToBody, MeshFitSurfaces, MeshBoolean (mesh_features.cpp, docs/modeling/MESH_TO_BREP.md).
void addMeshFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// Members of a frame chosen by body names ("Pos2.1"), position prefixes ("Pos2") or "all" (frame_features.cpp).
Result<std::vector<std::size_t>> selectMembers(const FrameResult& frame, const std::string& text);
// EndCap, Gusset, Plate, Weld (weldment_features.cpp, docs/modeling/FRAMES.md sections 8 and 9).
void addWeldmentFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// Sketch3D (sketch3d_features.cpp, docs/modeling/SKETCH3D.md).
void addSketch3DFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);

void addSketchFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
void addBodyFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// Sweep, Loft, Rib, ThreadedHole, BodyBoolean, DeleteBody, BodyLinearPattern,
// BodyCircularPattern, BodyMirror (advanced_features.cpp).
void addAdvancedFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// CurvePattern, SketchPointPattern, TablePattern, FillPattern, VariationalPattern
// (pattern_features.cpp, docs/modeling/PATTERNS_LEVEL2.md).
void addPatternFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// SplitBody, MoveBody, ScaleBody, MirrorPart, DerivedPart (body_features.cpp, docs/modeling/BODIES_LEVEL2.md).
void addBodyLevel2Features(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// HoleWizard, SteppedHole, CosmeticThread (hole_features.cpp, docs/modeling/HOLES.md).
void addHoleFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
// Sheet metal: SheetBaseFlange, SheetEdgeFlange, SheetContourFlange, SheetHem, SheetSketchedBend,
// SheetJog, SheetNormalCut, SheetCornerRelief, SheetCloseCorner, SheetForm, SheetConvert,
// SheetUnfold, SheetFold, SheetNoBends (sheet_metal_features.cpp); SheetTab (sheet_metal_tab.cpp).
void addSheetMetalFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);
void addSheetTabFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);  // sheet_metal_tab.cpp
void addSheetCornerFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all);  // sheet_metal_corners.cpp

}  // namespace bendcore::modeling::features
