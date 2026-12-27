#pragma once

// Elements of the model on the drawing (W2-5, docs/drawing/ANNOTATIONS.md, "Элементы модели",
// "Автообразмеривание", "Полнота"): the dimensions of the sketches, the parameters of the operations and
// the variables of a part document as items the drawing can place on a view, change from the drawing, and
// the check of which operations have no dimension on the sheet.

#include <bendcore/drawing_v2/dimensions.hpp>

#include <string>
#include <vector>

namespace bendcore::drawing_v2::document {

enum class ModelItemKind {
    SketchDimension,   // a driving dimension of a sketch (SketchConstraintDef::value) or a coordinate of a fixed point
    FeatureParameter,  // a numeric parameter of an operation (the depth of an extrusion, the radius of a fillet, ...)
    Variable,          // a variable of the document
};
const char* toString(ModelItemKind kind) noexcept;

// What of the model the item measures (so that the drawing can find its supports in the final body).
enum class ModelItemGeometry {
    None,    // no geometry: a variable, a parameter without a single measurable dimension
    Points,  // two points (points[0], points[1], model coordinates, mm): a distance or a coordinate
    Circle,  // a circle (points[0] = centre, axis, radius): a radius or a diameter
    Lines,   // two straight lines (points[0..1] and points[2..3]): an angle
};

struct ModelItemPoint {
    double x = 0.0, y = 0.0, z = 0.0;
};

struct ModelItem {
    // Stable identifier: "sketch:<node>:<key>", "feature:<node>:<name>", "variable:<name>".
    std::string id;
    ModelItemKind kind = ModelItemKind::Variable;
    std::string nodeId;  // the sketch or the operation (empty: a variable)
    // sketch: "c<k>" — the constraint k (0-based), "p<i>x"/"p<i>y" — the coordinate of the fixed point i;
    // feature: the name of the parameter; variable: the name.
    std::string key;
    std::string label;       // for the list: "Sketch1: distance 100"
    // The drawing dimension the item becomes: Horizontal/Vertical/Aligned for ModelItemGeometry::Points (the
    // exact one is chosen on the view), Radius, Diameter, Angle.
    annotations::DimensionType dimension = annotations::DimensionType::Aligned;
    annotations::DimensionNotation notation = annotations::DimensionNotation::None;  // Depth: the depth of an extrusion
    double value = 0.0;      // as drawn: mm or degrees (value = scale · (the value of the expression))
    double scale = 1.0;      // 2: a radius drawn as a diameter; -1: a negative coordinate drawn as a distance
    std::string expression;  // as stored in the document ("L", "L - 2*e", "100")
    // The document variable the expression is exactly (empty: a number or a formula).
    std::string variable;
    // Variables the expression names ("L - 2*e": L, e).
    std::vector<std::string> variables;
    ModelItemGeometry geometry = ModelItemGeometry::None;
    std::vector<ModelItemPoint> points;
    ModelItemPoint axis;  // Circle: the axis of the circle; Points of a sketch: the normal of the sketch plane
    // The supports are the vertices (centres of circles) whose position in the sketch plane is that of the point, at any
    // distance along `axis` (a sketch on the mid-plane of a symmetric extrusion, a cut made from another face); the nearest to
    // the plane first. The view decides: it must show the dimension at the true size.
    bool matchInPlane = false;
    double radius = 0.0;  // Circle
    // Axis of the sketch the item lies in (DistanceX / DistanceY / coordinates): its X or Y direction in the
    // model frame; the drawing puts a Horizontal or a Vertical dimension where it is parallel to the view axis.
    bool hasDirection = false;
    ModelItemPoint direction;
    std::string feature;  // Circle: the operation that made the circle edges (Hole, Fillet), empty: any
    // Why the item has no geometry (empty: it has).
    std::string note;
};

// Reasons a model item is not placed on the view (ModelTransferReport::skipped[].reason).
inline constexpr const char* kSkipNoGeometry = "no-geometry";            // a variable or a parameter that is not a dimension
inline constexpr const char* kSkipNoSupports = "no-supports";            // the points or the circle are not in the final body
inline constexpr const char* kSkipNotShown = "not-shown";                // no view of the sheet shows it at its true size
inline constexpr const char* kSkipAlreadyPlaced = "already-placed";      // the same dimension is on the view
inline constexpr const char* kSkipZeroValue = "zero-value";              // a coordinate equal to 0 has no dimension
inline constexpr const char* kSkipUnknownItem = "unknown-item";          // no such item in the model

struct ModelTransferRequest {
    std::string sheet;
    // Views to try, in order; empty: the base and projected views of the sheet in their order.
    std::vector<std::string> views;
    // The items to place (ids); empty: every item that has geometry.
    std::vector<std::string> items;
    double offset = 10.0;  // mm of the sheet from the contour to the first dimension line
};

struct ModelTransferred {
    std::string item;       // ModelItem::id
    std::string dimension;  // DimensionItem::id
    std::string view;
};

struct ModelSkipped {
    std::string item;
    std::string reason;  // one of kSkip...
    std::string text;    // the reason in words (English; the interface localizes by `reason`)
};

struct ModelTransferReport {
    std::vector<ModelTransferred> transferred;
    std::vector<ModelSkipped> skipped;
};

struct AutoDimensionRequest {
    std::string sheet;
    std::string view;
    bool overall = true;     // the two overall dimensions of the view
    bool holes = true;       // diameters of the holes of the view
    // The diameters of the holes: one note "N отв. ⌀d" per group (GOST 2.318) or a Diameter dimension of each.
    bool holeNotes = false;
    // The positions of the hole centres from the lower left corner of the view: ordinate dimensions or a table of coordinates.
    enum class Positions { None, Ordinate, Table };
    Positions positions = Positions::Ordinate;
    double offset = 10.0;
    bool arrange = true;     // arrangeDimensions of the view afterwards
};

struct AutoDimensionReport {
    std::vector<std::string> dimensions;  // ids of the created dimensions
    std::vector<std::string> items;       // ids of the created hole notes and coordinate tables
    std::vector<ModelSkipped> skipped;    // what was not dimensioned and why
};

// A part of the model with no dimension on the sheet (CompletenessReport::missing).
struct MissingDimension {
    std::string feature;  // the operation
    std::string type;     // its type: "Hole", "Fillet", ...
    std::string label;
    std::string text;
};

struct CompletenessReport {
    std::vector<MissingDimension> missing;
    // Dimensions of the sheet that no element of the model stands behind (a value typed by hand).
    std::vector<std::string> withoutModelItem;
    // Operations the sheet shows or the user marked as not needing a dimension.
    std::vector<std::string> ignored;
    // What the check does not look at (the interface shows the text next to the report).
    std::vector<std::string> notChecked;
};

}  // namespace bendcore::drawing_v2::document
