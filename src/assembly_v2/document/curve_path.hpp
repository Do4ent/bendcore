#pragma once

// Path of a component pattern along a curve (docs/assembly/ASSEMBLY_DOCUMENT.md, section 5.2):
// arc-length parametrisation of a chain of lines and circular arcs (exact) or of an OCCT edge
// (lines and circles exact, other curves sampled), and a moving frame of the curve:
// X is the tangent, Z the binormal, Y = Z × X. The frame is transported along the curve by
// minimal rotations (exact on lines and arcs).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <TopoDS_Shape.hxx>

#include <vector>

namespace bendcore::assembly_v2 {

class CurvePath {
public:
    // Segments must be connected (the end of one is the start of the next within 1e-6 mm).
    static kernel::Result<CurvePath> fromSegments(const std::vector<CurveSegment>& segments,
                                                  const std::optional<Vec3>& normalHint);
    // `edge` is a world-space edge; `toFrame` maps the world to the frame the pattern is
    // defined in (the inverse of the reference occurrence pose).
    static kernel::Result<CurvePath> fromEdge(const TopoDS_Shape& edge, const Transform& toFrame,
                                              const std::optional<Vec3>& normalHint);

    double length() const noexcept { return length_; }
    bool closed() const noexcept { return closed_; }
    // Position on the curve and the frame at arc length s (clamped to [0, length]).
    Transform frame(double s) const;

private:
    struct Piece {
        double s0 = 0.0;      // arc length at the start
        double length = 0.0;
        CurveSegment seg;     // Line or Arc
        Mat3 start = Mat3::Identity();  // frame rotation at the start of the piece
        // Sampled piece (non-analytic edge): points and unit tangents at samples, frames at samples.
        std::vector<Vec3> points;
        std::vector<Vec3> tangents;
        std::vector<Mat3> frames;
        std::vector<double> arc;  // arc length from the piece start at each sample
        bool sampled = false;
    };
    static kernel::Result<CurvePath> build(std::vector<Piece> pieces, const std::optional<Vec3>& normalHint);
    std::vector<Piece> pieces_;
    double length_ = 0.0;
    bool closed_ = false;
};

}  // namespace bendcore::assembly_v2
