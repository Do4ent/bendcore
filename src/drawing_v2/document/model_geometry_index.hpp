// Vertices and circular edges of a model snapshot found by position, for the supports of model items and for
// automatic dimensioning (internal to the document unit). docs/drawing/ANNOTATIONS.md, "Элементы модели".
#pragma once

#include <bendcore/drawing_v2/drawing_document.hpp>

#include <gp_Pnt.hxx>

namespace bendcore::drawing_v2::document {

struct CircleEdge {
    std::uint32_t edge = 0;
    gp_Pnt centre;
    gp_Pnt start;      // the first point of the edge
    double radius = 0.0;
    double ax = 0.0, ay = 0.0, az = 0.0;  // the unit axis
    std::string feature;  // the operation whose result first carried the name of the edge (empty: no history names)
    bool full = false;  // a closed circle, not an arc
};

struct LineEdge {
    std::uint32_t edge = 0;
    gp_Pnt a, b;  // the ends
};

class ModelGeometryIndex {
public:
    // The tolerance of the matching of points, mm of the model.
    static constexpr double kTolerance = 1e-6;

    ModelGeometryIndex(const annotations::ModelBinding& binding, const ModelSnapshot& model);

    // Indices of the vertices at the point (any number: a corner of a plate is one vertex).
    std::vector<std::uint32_t> verticesAt(const ModelItemPoint& p) const;
    // Vertices whose position in the plane with the normal `normal` through p is p's, nearest to the plane first.
    std::vector<std::uint32_t> verticesInPlaneAt(const ModelItemPoint& p, const ModelItemPoint& normal) const;
    // Circular edges whose centre is p in the plane with the normal `axis` (the axis of the circle parallel to it), nearest first.
    std::vector<const CircleEdge*> circlesInPlaneAt(const ModelItemPoint& p, const ModelItemPoint& axis) const;
    // Circular edges whose centre is the point (axis parallel to `axis` when given).
    std::vector<const CircleEdge*> circlesAt(const ModelItemPoint& centre, const ModelItemPoint* axis) const;
    // Circular edges of the radius (to kTolerance), made by the operation (empty: any).
    std::vector<const CircleEdge*> circlesOfRadius(double radius, const std::string& feature) const;
    // Straight edges lying on the line through p and q (both ends of the edge on the line), longest first.
    std::vector<std::uint32_t> lineEdgesOn(const ModelItemPoint& p, const ModelItemPoint& q) const;
    const std::vector<CircleEdge>& circles() const { return circles_; }
    const std::vector<gp_Pnt>& vertices() const { return vertices_; }
    // The operation that made the element (NamedShape records); empty without history names.
    std::string featureOf(annotations::RefKind kind, std::uint32_t index) const;
    const ModelSnapshot& model() const { return model_; }

private:
    const ModelSnapshot& model_;
    std::vector<gp_Pnt> vertices_;
    std::vector<CircleEdge> circles_;
    std::vector<LineEdge> lines_;
};

}  // namespace bendcore::drawing_v2::document
