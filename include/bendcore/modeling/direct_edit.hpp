#pragma once

// Direct editing (B5, docs/modeling/DIRECT_EDIT.md): operations on the faces of a body that need no history
// of its construction, so that they work on an imported body (STEP, IGES, BRep) as well as on the result of
// a node of the tree.
//
//   - deleteFacesHeal   remove faces and heal the solid (BRepAlgoAPI_Defeaturing);
//   - offsetFaces       move faces along their normal (BRepOffset_MakeOffset, SetOffsetOnFace);
//   - moveFaces         move or rotate faces (extension of the neighbours, intersection, sewing);
//   - changeFilletRadius, changeChamfer, editHole, editBoss
//                       change a recognised element: remove it and make it again with other numbers;
//   - recognizeElements holes, fillets, chamfers and bosses of a body, with their numbers;
//   - setFaceDimension  a new distance or angle between two faces, with rules (coaxiality, parallelism,
//                       tangency) that decide which faces move along (a synchronous dimension).
//
// Every operation takes the shape of the part (`target`: solids) and returns its new state in
// FeatureResult::shape and the history of the elements of the input (Modified/Generated/IsRemoved). A face
// that moves keeps its identity: the history lists its image as Modified, so that the topological naming
// follows it and the references of later nodes stay valid.

#include <bendcore/modeling/features.hpp>

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling {

// Elements an operation names in a failure (the node turns them into names of the tree): faces that could
// not be removed, faces whose topology the move would change.
struct DirectEditReport {
    std::vector<TopoDS_Shape> faces;
};

// Removes `faces` and heals the solid: the faces around them are extended and cut until they close (the
// way a fillet, a hole, a pocket or a boss disappears). Errors: InvalidInput (a face of another body, no
// faces), OperationFailed (the faces cannot be removed: the report lists them).
Result<FeatureResult> deleteFacesHeal(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces,
                                      DirectEditReport* report = nullptr);

// Moves `faces` by `distance` along their outward normal (positive: out of the material). The faces
// around them follow (join type "intersection"). Errors: InvalidInput, OperationFailed.
Result<FeatureResult> offsetFaces(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double distance,
                                  DirectEditReport* report = nullptr);

// Moves `faces` by the rigid motion `motion` (a translation, a rotation or both).
//   - Planar faces of one plane: the neighbours are extended (BRepLib::ExtendFace), the region between the
//     old and the new face is bounded by them (BOPAlgo_MakerVolume) and added to the body or cut from it.
//   - Other faces (a hole, a pocket, a boss, a group of faces): the faces are removed by defeaturing, the
//     removed volume is moved with them and added or cut again.
// A move that would change the topology (a face disappears, splits or a new face appears) is refused:
// ErrorCode::Unsupported, the message "topology change is not supported for this face" and the faces in the
// report. Errors: InvalidInput (a face of another body, a motion that is not finite or does nothing).
Result<FeatureResult> moveFaces(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, const gp_Trsf& motion,
                                DirectEditReport* report = nullptr);

// ---------------------------------------------------------------- recognition of elements

enum class RecognizedKind { Hole, Fillet, Chamfer, Boss };
const char* toString(RecognizedKind kind) noexcept;

enum class HoleBottom { None, Flat, Cone };  // None: a through hole

// An element of an imported body: the faces that make it and its numbers.
struct RecognizedElement {
    RecognizedKind kind = RecognizedKind::Hole;
    // Faces of the element: a hole - the wall(s) and the bottom, a boss - the wall(s) and the cap, a fillet or
    // a chamfer - the blend faces.
    std::vector<TopoDS_Face> faces;
    // Hole, boss: the axis (origin at the entry of a hole, at the base of a boss; direction into the
    // material of a hole, away from the base of a boss).
    gp_Pnt origin;
    gp_Dir direction = gp_Dir(0, 0, 1);
    double diameter = 0.0;  // hole, boss (mm)
    double depth = 0.0;     // hole: the cylindrical wall from the entry; boss: its height (mm)
    bool through = false;   // hole
    HoleBottom bottom = HoleBottom::None;
    double radius = 0.0;    // fillet (mm)
    bool convex = true;     // fillet, chamfer: material removed from a convex edge
    double length = 0.0;    // fillet, chamfer: length of the blend along the edge (mm)
    double distance1 = 0.0;  // chamfer: distances from the virtual edge on the two faces (mm)
    double distance2 = 0.0;
    TopoDS_Face side1;  // fillet, chamfer: the two faces the blend joins (the first of each side)
    TopoDS_Face side2;
};

// Recognises the holes (cylindrical, blind and through), fillets (cylinder, torus, sphere between two
// faces), chamfers and bosses of the solids of `body`, in a stable order (by kind, then by the position of
// the element). A fillet that is not a constant-radius blend, a chamfer on curved faces and elements that
// touch each other in a way the rules cannot tell apart are not listed.
std::vector<RecognizedElement> recognizeElements(const TopoDS_Shape& body);

// The element made of the given blend/wall faces: the faces of `faces` are matched with the elements of
// recognizeElements(target) (an element is chosen when it holds any of the faces); nullopt - none.
std::optional<RecognizedElement> recognizedElementOf(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces,
                                                     RecognizedKind kind);

// ---------------------------------------------------------------- editing of recognised elements

// Fillet on an imported body: removes the blend faces (defeaturing), then rounds the restored sharp edges
// again with `radius`. Errors: InvalidInput (radius, faces that are not a fillet), OperationFailed.
Result<FeatureResult> changeFilletRadius(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double radius,
                                         DirectEditReport* report = nullptr);

// Chamfer on an imported body: the same with a chamfer of distances distance1 on the first face and
// distance2 on the second (distance2 = 0: equal distances).
Result<FeatureResult> changeChamfer(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double distance1,
                                    double distance2, DirectEditReport* report = nullptr);

// Hole on an imported body: removes the faces of the hole and cuts it again at the same axis with
// `diameter` and `depth` (the cylindrical part from the entry; through: a through hole). The bottom keeps
// its kind (flat, 118 degree drill point).
Result<FeatureResult> editHole(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double diameter,
                               double depth, bool through, DirectEditReport* report = nullptr);

// Boss on an imported body: removes the faces of the boss and adds a cylinder at the same axis.
Result<FeatureResult> editBoss(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double diameter,
                               double height, DirectEditReport* report = nullptr);

// ---------------------------------------------------------------- dimension between faces

enum class DimensionKind { Distance, Angle };
const char* toString(DimensionKind kind) noexcept;

struct FaceDimensionParams {
    DimensionKind kind = DimensionKind::Distance;
    double value = 0.0;  // the new distance (mm) or interior angle (rad)
    // Rules: faces that move with the second face. Coaxial: faces of revolution on the same axis as the
    // second face (a counterbore stays concentric). Parallel: faces in the plane of the second face (a split
    // face stays one plane). Tangent: faces joined to the second face by tangency (fillets slide along).
    bool keepCoaxial = true;
    bool keepParallel = true;
    bool keepTangent = false;
};

// Current value: the distance between two parallel planes, a plane and an axis (a cylinder, a cone), two
// parallel axes, a plane and the centre of a sphere; or the interior angle between two planes (the angle
// inside the material: 90 degrees at the corner of a box, [0, pi]). Errors: Unsupported (a pair of surfaces
// with no such measure), InvalidInput.
Result<double> measureFaces(const TopoDS_Face& a, const TopoDS_Face& b, DimensionKind kind);

// Gives the pair (fixed, moved) the new value: the moved face (with the faces the rules add) is translated
// along the normal of the measure or rotated about the line where the planes meet. Errors: as moveFaces.
Result<FeatureResult> setFaceDimension(const TopoDS_Shape& target, const TopoDS_Face& fixed, const TopoDS_Face& moved,
                                       const FaceDimensionParams& params, DirectEditReport* report = nullptr);

}  // namespace bendcore::modeling
