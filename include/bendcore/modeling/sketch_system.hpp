#pragma once

// Solver system of the sketch data of a part document (docs/modeling/SKETCH.md, "Эскиз уровня
// 2"). One builder for the sketch node (rebuild) and the sketch editor (WASM): sketch points,
// curves of every geometry type (including splines through points, conics, block instances and
// derived curves), PlaneGCS constraints with the same operands and positivity rules.
//
// Numbering: data point k is sketch2d point k; other sketch2d points (hidden poles of splines
// through points, points of block instances and derived curves) follow. Data entity g + 1 maps to
// one BoundSketch entity, except block instances and derived curves, which map to several
// (numbered (g + 1)·kSketchGroupBase + k + 1, see part_sketch.hpp).

#include <bendcore/modeling/part_sketch.hpp>
#include <bendcore/modeling/sketch_text.hpp>

#include <map>
#include <optional>
#include <set>
#include <vector>

namespace bendcore::modeling {

struct SketchSystemInput {
    const SketchData* data = nullptr;
    std::vector<Point2> positions;  // initial position of every data point
    std::vector<bool> fixed;        // pinned data points (fixed points, points of projections)
    std::vector<double> radii;      // per geometry: value of its radius expression
    std::vector<std::optional<double>> projectedRadius;    // radius pinned by a projection
    std::vector<std::optional<BSpline2d>> projectedSpline; // knots/weights/degree of a projection
    std::vector<double> constraintValues;                  // per constraint
    std::vector<double> extraValues;  // level-2 extras in sketchExpressions order
    // Per geometry: curves of a Derived definition (resolved from the model by the caller).
    std::vector<std::vector<Curve2d>> derived;
};

// Input from the values of sketchExpressions(data) (evaluated by the caller): positions, radii,
// constraint values and extras; no projections (the caller fills `projected*` and `derived`).
Result<SketchSystemInput> sketchSystemInput(const SketchData& data, const std::vector<double>& values);

struct SketchSystem {
    BoundSketch bs;
    std::vector<int> tags;      // sketch2d tag of data constraint k
    std::set<int> internal;     // tags added by the build (projections, splines, blocks)
    std::vector<bool> pinned;   // per data point
    std::vector<SketchEntityId> geometryEntity;  // BoundSketch id of geometry g (0 for groups)
    std::map<SketchEntityId, SketchEntityId> dataEntity;  // BoundSketch id -> data entity id
    std::map<SketchEntityId, SketchEntityId> groupEntity; // data group entity id -> BoundSketch id
    std::map<int, sketch2d::Id> groupPoint;               // data group point id -> sketch2d point
    std::set<sketch2d::Id> hiddenPoints;                  // poles of splines through points
    std::map<sketch2d::Id, int> pointData;                // sketch2d point -> data point (group ids too)
    double scale = 1.0;

    struct Interpolation {
        std::size_t geometry = 0;
        SketchEntityId entity = 0;
        std::vector<sketch2d::Id> through;
        std::vector<std::pair<std::size_t, std::pair<double, double>>> tangents;  // index, (deg, weight)
        std::vector<int> throughTags;
        std::vector<int> tangentTags;
    };
    std::vector<Interpolation> interpolations;

    // Texts (SketchGeometryType::Text): evaluated at the build, laid out after the solve
    // (sketchSystemCurves) at the solved anchor point or along the solved base curve.
    struct Text {
        std::size_t geometry = 0;
        TextSpec spec;                 // anchor and curve are taken from the solution
        std::string font;
        sketch2d::Id anchor = -1;      // sketch2d point, -1: text along a curve
        SketchEntityId baseEntity = 0; // BoundSketch entity of the base curve, 0: none
        bool construction = false;
    };
    std::vector<Text> texts;

    // BoundSketch entity of a data entity id (plain or group); throws std::out_of_range.
    const BoundSketch::Entity& entity(int dataId) const;
    // sketch2d point of a data point operand (plain or group); throws std::out_of_range.
    sketch2d::Id point(int dataPoint) const;
};

// Errors (InvalidInput) name the entity or constraint ("sketch entity 3 (conic): ...").
Result<SketchSystem> buildSketchSystem(const SketchSystemInput& input);

// Solves; splines through points are re-parametrised by the chord lengths of the solved through
// points (Geom2dAPI_Interpolate) and the sketch is solved again until the parameters settle.
// Throws what sketch2d::Sketch::solve throws.
sketch2d::Report solveSketchSystem(SketchSystem& system);

// Curves of the live entities with data entity ids (group curves with group ids), then the glyph
// curves of the texts (group ids of the text). Errors (InvalidInput): no font, a character that the
// font lacks, a text that does not fit its curve; the message starts with the entity ("sketch entity 3 (text): ...").
Result<std::vector<SketchCurve>> sketchSystemCurves(const SketchSystem& system, double tolerance);
// Only the glyph curves of the texts of the system (ids (g + 1)·kSketchGroupBase + k + 1), laid out at the solved
// anchor points or along the solved base curves. The sketch editor shows them after every solve.
Result<std::vector<SketchCurve>> sketchTextCurves(const SketchSystem& system, double tolerance);

// Number of extra values of the data (the tail of sketchExpressions after the constraints).
std::size_t sketchExtraCount(const SketchData& data);
// Offset of the first extra value of each geometry within the extras.
std::vector<std::size_t> sketchExtraOffsets(const SketchData& data);

// Curve of a Derived definition with pinned points: the points it creates (in order) and its kind.
struct PinnedCurve {
    SketchEntityId entity = 0;
    std::vector<sketch2d::Id> points;
};
PinnedCurve addPinnedCurve(BoundSketch& bs, const Curve2d& curve, bool construction, std::set<int>& internal);

}  // namespace bendcore::modeling
