#pragma once

// Feature types of the part document (docs/modeling/PART_DOCUMENT.md, section "Операции").
// Each type wraps an operation of src/modeling/features/ (features.hpp) or of the sketch and
// reference geometry modules (sketch_profile.hpp, reference_geometry.hpp):
//   Sketch, DatumPlane, DatumAxis, DatumPoint, DatumCsys — nodes without a body
//   Extrude, Revolve, Hole, Fillet, Chamfer, LinearPattern, CircularPattern, Mirror,
//   Shell, Draft                                        — body operations
//   Sweep, Loft, Rib, ThreadedHole                      — phase 2 body operations
//   HoleWizard, SteppedHole, CosmeticThread           — holes of level 2 (hole_standards.hpp)
//   GearTeeth                                           — involute gear rim (gear.hpp)
//   SheetBaseFlange, SheetEdgeFlange, SheetContourFlange, SheetHem, SheetSketchedBend, SheetJog,
//   SheetNormalCut, SheetCornerRelief, SheetCloseCorner, SheetForm, SheetConvert, SheetUnfold,
//   SheetFold                                           — sheet metal (sheet_document.hpp)
//   BodyBoolean, DeleteBody, BodyLinearPattern, BodyCircularPattern, BodyMirror
//                                                       — nodes of a multibody part
//   Box, Cylinder                                       — primitives (rectangle / circle
//                                                         profile extruded by extrude())

#include <bendcore/modeling/part_document.hpp>

#include <memory>

namespace bendcore::modeling {

// Registers every type listed above. Fails if a type is already registered.
Status registerPartFeatures(FeatureRegistry& registry);

// A registry with the part features.
std::shared_ptr<const FeatureRegistry> partRegistry();

}  // namespace bendcore::modeling
