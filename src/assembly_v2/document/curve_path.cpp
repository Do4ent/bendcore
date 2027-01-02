#include "curve_path.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GeomAbs_CurveType.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <gp_Circ.hxx>
#include <gp_Lin.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <string>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

CurveSegment CurveSegment::line(const Vec3& a, const Vec3& b) {
    CurveSegment s;
    s.kind = Kind::Line;
    s.p0 = a;
    s.p1 = b;
    return s;
}

CurveSegment CurveSegment::arc(const Vec3& center, const Vec3& axis, const Vec3& start, double sweep) {
    CurveSegment s;
    s.kind = Kind::Arc;
    s.center = center;
    s.axis = axis.normalized();
    s.p0 = start;
    s.sweep = sweep;
    return s;
}

namespace {

constexpr double kJoin = 1e-6;  // mm
constexpr int kSamples = 4000;

Mat3 rotationAbout(const Vec3& axis, double angle) { return Eigen::AngleAxisd(angle, axis.normalized()).toRotationMatrix(); }

// Minimal rotation taking the unit vector a to the unit vector b.
Mat3 minimalRotation(const Vec3& a, const Vec3& b) {
    const double c = a.dot(b);
    if (c > 1.0 - 1e-15) return Mat3::Identity();
    Vec3 axis = a.cross(b);
    if (c < -1.0 + 1e-12 || axis.norm() < 1e-12) {
        Vec3 u, v;
        perpendicularBasis(a, u, v);
        return rotationAbout(u, M_PI);
    }
    return rotationAbout(axis, std::atan2(axis.norm(), c));
}

Vec3 pieceStart(const CurveSegment& s) { return s.p0; }

Vec3 pieceEnd(const CurveSegment& s) {
    if (s.kind == CurveSegment::Kind::Line) return s.p1;
    return s.center + rotationAbout(s.axis, s.sweep) * (s.p0 - s.center);
}

double arcRadius(const CurveSegment& s) {
    const Vec3 w = s.p0 - s.center;
    return (w - s.axis * s.axis.dot(w)).norm();
}

// Tangent at the start of a line or arc piece.
Vec3 startTangent(const CurveSegment& s) {
    if (s.kind == CurveSegment::Kind::Line) return (s.p1 - s.p0).normalized();
    const Vec3 w = s.p0 - s.center;
    const Vec3 r = w - s.axis * s.axis.dot(w);
    return (s.sweep >= 0.0 ? 1.0 : -1.0) * s.axis.cross(r).normalized();
}

}  // namespace

Result<CurvePath> CurvePath::build(std::vector<Piece> pieces, const std::optional<Vec3>& normalHint) {
    if (pieces.empty()) return Error{ErrorCode::InvalidInput, "pattern curve has no segments"};
    CurvePath path;
    path.pieces_ = std::move(pieces);
    // Initial frame: tangent of the first piece; binormal from the hint, else from the first arc
    // (its axis oriented by the sweep), else from the first two non-parallel line directions.
    const Piece& first = path.pieces_.front();
    const Vec3 t0 = first.sampled ? first.tangents.front() : startTangent(first.seg);
    Vec3 b0 = Vec3::Zero();
    if (normalHint && normalHint->norm() > 0.0) b0 = *normalHint;
    else {
        for (const Piece& p : path.pieces_) {
            if (!p.sampled && p.seg.kind == CurveSegment::Kind::Arc) {
                b0 = p.seg.axis * (p.seg.sweep >= 0.0 ? 1.0 : -1.0);
                break;
            }
        }
        if (b0.norm() == 0.0) {
            for (const Piece& p : path.pieces_) {
                const Vec3 t = p.sampled ? p.tangents.front() : startTangent(p.seg);
                if (t0.cross(t).norm() > 1e-9) {
                    b0 = t0.cross(t);
                    break;
                }
            }
        }
    }
    b0 = b0 - t0 * t0.dot(b0);
    if (b0.norm() < 1e-9) {
        if (normalHint && normalHint->norm() > 0.0)
            return Error{ErrorCode::InvalidInput, "the curve normal hint is parallel to the curve tangent"};
        Vec3 u, v;
        perpendicularBasis(t0, u, v);
        b0 = v;
    }
    b0.normalize();
    Mat3 frame;
    frame.col(0) = t0;
    frame.col(2) = b0;
    frame.col(1) = b0.cross(t0);
    double s = 0.0;
    Vec3 previousEnd = Vec3::Zero();
    Vec3 previousTangent = t0;
    for (std::size_t i = 0; i < path.pieces_.size(); ++i) {
        Piece& p = path.pieces_[i];
        const Vec3 start = p.sampled ? p.points.front() : pieceStart(p.seg);
        const Vec3 tStart = p.sampled ? p.tangents.front() : startTangent(p.seg);
        if (i > 0) {
            if ((start - previousEnd).norm() > kJoin)
                return Error{ErrorCode::InvalidInput, "pattern curve segment " + std::to_string(i + 1) +
                                                          " does not start where the previous one ends"};
            frame = minimalRotation(previousTangent, tStart) * frame;
        }
        p.s0 = s;
        p.start = frame;
        if (p.sampled) {
            p.frames.assign(p.points.size(), Mat3::Identity());
            p.frames[0] = frame;
            for (std::size_t k = 1; k < p.points.size(); ++k)
                p.frames[k] = minimalRotation(p.tangents[k - 1], p.tangents[k]) * p.frames[k - 1];
            frame = p.frames.back();
            previousTangent = p.tangents.back();
            previousEnd = p.points.back();
        } else if (p.seg.kind == CurveSegment::Kind::Line) {
            p.length = (p.seg.p1 - p.seg.p0).norm();
            if (p.length < kJoin) return Error{ErrorCode::InvalidInput, "pattern curve has a zero-length line"};
            previousTangent = tStart;
            previousEnd = p.seg.p1;
        } else {
            const double r = arcRadius(p.seg);
            if (r < kJoin || std::abs(p.seg.sweep) < 1e-12)
                return Error{ErrorCode::InvalidInput, "pattern curve has a degenerate arc"};
            p.length = r * std::abs(p.seg.sweep);
            frame = rotationAbout(p.seg.axis, p.seg.sweep) * frame;
            previousEnd = pieceEnd(p.seg);
            previousTangent = frame.col(0);
        }
        s += p.length;
    }
    path.length_ = s;
    const Piece& last = path.pieces_.back();
    const Vec3 end = last.sampled ? last.points.back() : pieceEnd(last.seg);
    const Vec3 begin = first.sampled ? first.points.front() : pieceStart(first.seg);
    path.closed_ = (end - begin).norm() <= kJoin;
    return path;
}

Result<CurvePath> CurvePath::fromSegments(const std::vector<CurveSegment>& segments, const std::optional<Vec3>& normalHint) {
    std::vector<Piece> pieces;
    for (const CurveSegment& s : segments) {
        if (!s.p0.allFinite() || !s.p1.allFinite() || !s.center.allFinite() || !s.axis.allFinite() || !std::isfinite(s.sweep))
            return Error{ErrorCode::InvalidInput, "pattern curve segment is not finite"};
        if (s.kind == CurveSegment::Kind::Arc && s.axis.norm() == 0.0)
            return Error{ErrorCode::InvalidInput, "pattern curve arc needs a non-zero axis"};
        Piece p;
        p.seg = s;
        if (s.kind == CurveSegment::Kind::Arc) p.seg.axis = s.axis.normalized();
        pieces.push_back(std::move(p));
    }
    return build(std::move(pieces), normalHint);
}

Result<CurvePath> CurvePath::fromEdge(const TopoDS_Shape& shape, const Transform& toFrame, const std::optional<Vec3>& normalHint) {
    if (shape.IsNull() || shape.ShapeType() != TopAbs_EDGE)
        return Error{ErrorCode::InvalidInput, "the pattern curve reference is not an edge"};
    const TopoDS_Edge edge = TopoDS::Edge(shape);
    if (BRep_Tool::Degenerated(edge)) return Error{ErrorCode::InvalidInput, "the pattern curve edge is degenerate"};
    const BRepAdaptor_Curve curve(edge);
    const double f = curve.FirstParameter(), l = curve.LastParameter();
    const auto toVec = [&](const gp_Pnt& p) { return toFrame.applyToPoint(Vec3(p.X(), p.Y(), p.Z())); };
    const auto toDir = [&](const gp_Dir& d) { return toFrame.applyToDirection(Vec3(d.X(), d.Y(), d.Z())); };
    std::vector<Piece> pieces;
    Piece piece;
    switch (curve.GetType()) {
        case GeomAbs_Line:
            piece.seg = CurveSegment::line(toVec(curve.Value(f)), toVec(curve.Value(l)));
            break;
        case GeomAbs_Circle: {
            const gp_Circ c = curve.Circle();
            piece.seg = CurveSegment::arc(toVec(c.Location()), toDir(c.Axis().Direction()), toVec(curve.Value(f)), l - f);
            break;
        }
        default: {
            piece.sampled = true;
            for (int i = 0; i <= kSamples; ++i) {
                const double u = f + (l - f) * i / kSamples;
                gp_Pnt p;
                gp_Vec d;
                curve.D1(u, p, d);
                if (d.Magnitude() < 1e-14) return Error{ErrorCode::InvalidInput, "the pattern curve edge has a singular point"};
                piece.points.push_back(toVec(p));
                piece.tangents.push_back(toFrame.applyToDirection(Vec3(d.X(), d.Y(), d.Z()).normalized()));
            }
            piece.arc.push_back(0.0);
            for (std::size_t i = 1; i < piece.points.size(); ++i)
                piece.arc.push_back(piece.arc.back() + (piece.points[i] - piece.points[i - 1]).norm());
            piece.length = piece.arc.back();
            if (piece.length < kJoin) return Error{ErrorCode::InvalidInput, "the pattern curve edge has zero length"};
            break;
        }
    }
    pieces.push_back(std::move(piece));
    return build(std::move(pieces), normalHint);
}

Transform CurvePath::frame(double s) const {
    s = std::clamp(s, 0.0, length_);
    std::size_t k = 0;
    while (k + 1 < pieces_.size() && s > pieces_[k].s0 + pieces_[k].length) ++k;
    const Piece& p = pieces_[k];
    const double u = std::clamp(s - p.s0, 0.0, p.length);
    Transform t;
    Mat3 R;
    if (p.sampled) {
        std::size_t j = static_cast<std::size_t>(std::upper_bound(p.arc.begin(), p.arc.end(), u) - p.arc.begin());
        j = j == 0 ? 0 : std::min(j - 1, p.arc.size() - 2);
        const double span = p.arc[j + 1] - p.arc[j];
        const double a = span > 0.0 ? (u - p.arc[j]) / span : 0.0;
        t.position = p.points[j] + (p.points[j + 1] - p.points[j]) * a;
        const Vec3 tan = (p.tangents[j] * (1.0 - a) + p.tangents[j + 1] * a).normalized();
        R = minimalRotation(p.tangents[j], tan) * p.frames[j];
    } else if (p.seg.kind == CurveSegment::Kind::Line) {
        t.position = p.seg.p0 + (p.seg.p1 - p.seg.p0) * (u / p.length);
        R = p.start;
    } else {
        const double angle = (p.seg.sweep >= 0.0 ? 1.0 : -1.0) * u / arcRadius(p.seg);
        const Mat3 rot = rotationAbout(p.seg.axis, angle);
        t.position = p.seg.center + rot * (p.seg.p0 - p.seg.center);
        R = rot * p.start;
    }
    t.rotation = Quat(R);
    t.rotation.normalize();
    return t;
}

}  // namespace bendcore::assembly_v2
