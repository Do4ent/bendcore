// Sketch and datum (plane, axis, point, coordinate system) nodes of the part document
// (docs/modeling/PART_DOCUMENT.md, sections "Эскиз" and "Вспомогательная геометрия").

#include "part_features_internal.hpp"

#include <bendcore/modeling/reference_geometry.hpp>
#include <bendcore/modeling/sketch_derived.hpp>
#include <bendcore/modeling/sketch_system.hpp>

#include "part_document_internal.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <map>
#include <set>
#include <sstream>

namespace bendcore::modeling {

// ---------------------------------------------------------------- sketch data

const char* toString(SketchGeometryType type) noexcept {
    switch (type) {
        case SketchGeometryType::Line: return "line";
        case SketchGeometryType::Circle: return "circle";
        case SketchGeometryType::Arc: return "arc";
        case SketchGeometryType::Ellipse: return "ellipse";
        case SketchGeometryType::EllipticalArc: return "elliptical-arc";
        case SketchGeometryType::BSpline: return "bspline";
        case SketchGeometryType::InterpolatedSpline: return "interpolated-spline";
        case SketchGeometryType::Conic: return "conic";
        case SketchGeometryType::Parabola: return "parabola";
        case SketchGeometryType::BlockInstance: return "block-instance";
        case SketchGeometryType::Derived: return "derived";
        case SketchGeometryType::Text: return "text";
    }
    return "unknown";
}

std::optional<SketchGeometryType> sketchGeometryTypeFromString(std::string_view text) noexcept {
    for (auto t : {SketchGeometryType::Line, SketchGeometryType::Circle, SketchGeometryType::Arc,
                   SketchGeometryType::Ellipse, SketchGeometryType::EllipticalArc, SketchGeometryType::BSpline,
                   SketchGeometryType::InterpolatedSpline, SketchGeometryType::Conic, SketchGeometryType::Parabola,
                   SketchGeometryType::BlockInstance, SketchGeometryType::Derived, SketchGeometryType::Text}) {
        if (text == toString(t)) return t;
    }
    return std::nullopt;
}

namespace {

constexpr SketchConstraintType kConstraintTypes[] = {
    SketchConstraintType::Coincident,    SketchConstraintType::Horizontal,  SketchConstraintType::Vertical,
    SketchConstraintType::Distance,      SketchConstraintType::Radius,      SketchConstraintType::Parallel,
    SketchConstraintType::Perpendicular, SketchConstraintType::EqualLength, SketchConstraintType::Angle,
    SketchConstraintType::PointOnLine,   SketchConstraintType::PointOnCircle, SketchConstraintType::EqualRadius,
    SketchConstraintType::Symmetric,     SketchConstraintType::Tangent,     SketchConstraintType::Equal,
    SketchConstraintType::Concentric,    SketchConstraintType::Midpoint,    SketchConstraintType::PointOn,
    SketchConstraintType::Fix,           SketchConstraintType::DistanceX,   SketchConstraintType::DistanceY,
    SketchConstraintType::PointCurveDistance, SketchConstraintType::Diameter, SketchConstraintType::ArcLength,
    SketchConstraintType::MajorRadius,   SketchConstraintType::MinorRadius, SketchConstraintType::SymmetricPoint,
    SketchConstraintType::Rotation,      SketchConstraintType::OffsetDistance, SketchConstraintType::EqualMinorRadius,
    SketchConstraintType::Collinear,     SketchConstraintType::CurveLength, SketchConstraintType::AxisAngle,
    SketchConstraintType::QuadrantDistance, SketchConstraintType::EqualCurvature,
    SketchConstraintType::CurvatureContinuous,
};

}  // namespace

const char* toString(SketchConstraintType type) noexcept {
    switch (type) {
        case SketchConstraintType::Coincident: return "coincident";
        case SketchConstraintType::Horizontal: return "horizontal";
        case SketchConstraintType::Vertical: return "vertical";
        case SketchConstraintType::Distance: return "distance";
        case SketchConstraintType::Radius: return "radius";
        case SketchConstraintType::Parallel: return "parallel";
        case SketchConstraintType::Perpendicular: return "perpendicular";
        case SketchConstraintType::EqualLength: return "equal-length";
        case SketchConstraintType::Angle: return "angle";
        case SketchConstraintType::PointOnLine: return "point-on-line";
        case SketchConstraintType::PointOnCircle: return "point-on-circle";
        case SketchConstraintType::EqualRadius: return "equal-radius";
        case SketchConstraintType::Symmetric: return "symmetric";
        case SketchConstraintType::Tangent: return "tangent";
        case SketchConstraintType::Equal: return "equal";
        case SketchConstraintType::Concentric: return "concentric";
        case SketchConstraintType::Midpoint: return "midpoint";
        case SketchConstraintType::PointOn: return "point-on";
        case SketchConstraintType::Fix: return "fix";
        case SketchConstraintType::DistanceX: return "distance-x";
        case SketchConstraintType::DistanceY: return "distance-y";
        case SketchConstraintType::PointCurveDistance: return "point-curve-distance";
        case SketchConstraintType::Diameter: return "diameter";
        case SketchConstraintType::ArcLength: return "arc-length";
        case SketchConstraintType::MajorRadius: return "major-radius";
        case SketchConstraintType::MinorRadius: return "minor-radius";
        case SketchConstraintType::SymmetricPoint: return "symmetric-point";
        case SketchConstraintType::Rotation: return "rotation";
        case SketchConstraintType::OffsetDistance: return "offset-distance";
        case SketchConstraintType::EqualMinorRadius: return "equal-minor-radius";
        case SketchConstraintType::Collinear: return "collinear";
        case SketchConstraintType::CurveLength: return "curve-length";
        case SketchConstraintType::AxisAngle: return "axis-angle";
        case SketchConstraintType::QuadrantDistance: return "quadrant-distance";
        case SketchConstraintType::EqualCurvature: return "equal-curvature";
        case SketchConstraintType::CurvatureContinuous: return "curvature-continuous";
    }
    return "unknown";
}

std::optional<SketchConstraintType> sketchConstraintTypeFromString(std::string_view text) noexcept {
    for (auto t : kConstraintTypes) {
        if (text == toString(t)) return t;
    }
    return std::nullopt;
}

namespace {

std::string decimal(double v) {
    if (std::abs(v) < 1e-12) return "0";
    std::ostringstream o;
    o.precision(17);
    o << std::fixed << v;
    std::string s = o.str();
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

// Ellipse with majorRadius >= minorRadius (the frame turns by 90° otherwise); `shift` is added to
// parameters of the input frame.
Ellipse2d normalEllipse(const Ellipse2d& e, double& shift) {
    shift = 0;
    if (e.minorRadius <= e.majorRadius) return e;
    Ellipse2d out = e;
    out.majorDirection = {-e.majorDirection.y, e.majorDirection.x};
    std::swap(out.majorRadius, out.minorRadius);
    shift = -std::numbers::pi / 2;
    return out;
}

Point2 ellipsePoint(const Ellipse2d& e, double t) {
    const double x = e.majorRadius * std::cos(t), y = e.minorRadius * std::sin(t);
    const Point2 u = e.majorDirection;
    return {e.center.x + x * u.x - y * u.y, e.center.y + x * u.y + y * u.x};
}

Point2 ellipseFocus(const Ellipse2d& e) {
    const double c = std::sqrt(std::max(e.majorRadius * e.majorRadius - e.minorRadius * e.minorRadius, 0.0));
    return {e.center.x + c * e.majorDirection.x, e.center.y + c * e.majorDirection.y};
}

}  // namespace

Result<ProjectedPins> projectedPins(const SketchGeometryDef& def, const Curve2d& c, const std::string& where) {
    ProjectedPins out;
    auto wrong = [&]() {
        return Result<ProjectedPins>::failure(ErrorCode::InvalidInput, where + ": projected edge is not a " + toString(def.type));
    };
    switch (def.type) {
        case SketchGeometryType::Line: {
            if (!std::holds_alternative<LineSegment2d>(c)) return wrong();
            LineSegment2d l = std::get<LineSegment2d>(c);
            if (l.end.x < l.start.x - 1e-9 || (std::abs(l.end.x - l.start.x) <= 1e-9 && l.end.y < l.start.y)) std::swap(l.start, l.end);
            out.points = {{def.start, l.start}, {def.end, l.end}};
            return out;
        }
        case SketchGeometryType::Circle: {
            if (!std::holds_alternative<Circle2d>(c)) return wrong();
            const Circle2d& ci = std::get<Circle2d>(c);
            out.points = {{def.center, ci.center}};
            out.radius = ci.radius;
            return out;
        }
        case SketchGeometryType::Arc: {
            if (!std::holds_alternative<CircularArc2d>(c)) return wrong();
            const CircularArc2d& a = std::get<CircularArc2d>(c);
            out.points = {{def.center, a.center},
                          {def.start, a.counterClockwise ? a.start : a.end},
                          {def.end, a.counterClockwise ? a.end : a.start}};
            return out;
        }
        case SketchGeometryType::Ellipse: {
            if (!std::holds_alternative<Ellipse2d>(c)) return wrong();
            double shift = 0;
            const Ellipse2d e = normalEllipse(std::get<Ellipse2d>(c), shift);
            out.points = {{def.center, e.center}, {def.focus, ellipseFocus(e)}};
            out.radius = e.minorRadius;
            return out;
        }
        case SketchGeometryType::EllipticalArc: {
            if (!std::holds_alternative<EllipticalArc2d>(c)) return wrong();
            const EllipticalArc2d& a = std::get<EllipticalArc2d>(c);
            double shift = 0;
            const Ellipse2d e = normalEllipse(a.ellipse, shift);
            out.points = {{def.center, e.center},
                          {def.focus, ellipseFocus(e)},
                          {def.start, ellipsePoint(e, a.startParameter + shift)},
                          {def.end, ellipsePoint(e, a.endParameter + shift)}};
            out.radius = e.minorRadius;
            return out;
        }
        case SketchGeometryType::BSpline: {
            if (!std::holds_alternative<BSpline2d>(c)) return wrong();
            const BSpline2d& sp = std::get<BSpline2d>(c);
            if (sp.poles.size() != def.poles.size()) {
                return Result<ProjectedPins>::failure(
                    ErrorCode::InvalidInput, where + ": projected spline has " + std::to_string(sp.poles.size()) +
                                                 " poles, the sketch curve " + std::to_string(def.poles.size()) +
                                                 " (project the edge again)");
            }
            for (std::size_t k = 0; k < sp.poles.size(); ++k) out.points.push_back({def.poles[k], sp.poles[k]});
            out.spline = sp;
            return out;
        }
    }
    return wrong();
}

SketchGeometryDef projectedDefinition(SketchData& data, const Curve2d& c, int referenceIndex, bool construction) {
    SketchGeometryDef g;
    g.projection = referenceIndex;
    g.construction = construction;
    auto point = [&](Point2 p) {
        data.points.push_back({decimal(p.x), decimal(p.y), false});
        return static_cast<int>(data.points.size()) - 1;
    };
    if (const auto* l = std::get_if<LineSegment2d>(&c)) {
        g.type = SketchGeometryType::Line;
        g.start = point(l->start);
        g.end = point(l->end);
    } else if (const auto* ci = std::get_if<Circle2d>(&c)) {
        g.type = SketchGeometryType::Circle;
        g.center = point(ci->center);
        g.radius = decimal(ci->radius);
    } else if (const auto* a = std::get_if<CircularArc2d>(&c)) {
        g.type = SketchGeometryType::Arc;
        g.center = point(a->center);
        g.start = point(a->counterClockwise ? a->start : a->end);
        g.end = point(a->counterClockwise ? a->end : a->start);
    } else if (const auto* e = std::get_if<Ellipse2d>(&c)) {
        double shift = 0;
        const Ellipse2d n = normalEllipse(*e, shift);
        g.type = SketchGeometryType::Ellipse;
        g.center = point(n.center);
        g.focus = point(ellipseFocus(n));
        g.radius = decimal(n.minorRadius);
    } else if (const auto* ea = std::get_if<EllipticalArc2d>(&c)) {
        double shift = 0;
        const Ellipse2d n = normalEllipse(ea->ellipse, shift);
        g.type = SketchGeometryType::EllipticalArc;
        g.center = point(n.center);
        g.focus = point(ellipseFocus(n));
        g.start = point(ellipsePoint(n, ea->startParameter + shift));
        g.end = point(ellipsePoint(n, ea->endParameter + shift));
        g.radius = decimal(n.minorRadius);
    } else {
        const BSpline2d& sp = std::get<BSpline2d>(c);
        g.type = SketchGeometryType::BSpline;
        for (const Point2& p : sp.poles) g.poles.push_back(point(p));
        g.degree = sp.degree;
        g.knots = sp.knots;
        g.multiplicities = sp.multiplicities;
        g.weights = sp.weights;
        g.periodic = sp.periodic;
    }
    return g;
}

std::vector<const std::string*> sketchExpressions(const SketchData& data) {
    std::vector<const std::string*> out;
    for (const auto& p : data.points) {
        out.push_back(&p.x);
        out.push_back(&p.y);
    }
    for (const auto& g : data.geometry) out.push_back(&g.radius);
    for (const auto& c : data.constraints) out.push_back(&c.value);
    for (const auto& g : data.geometry) {
        switch (g.type) {
            case SketchGeometryType::Conic: out.push_back(&g.rho); break;
            case SketchGeometryType::InterpolatedSpline:
                for (const auto& t : g.tangents) {
                    out.push_back(&t.angle);
                    out.push_back(&t.weight);
                }
                break;
            case SketchGeometryType::BlockInstance:
                out.push_back(&g.angle);
                out.push_back(&g.scale);
                break;
            case SketchGeometryType::Derived: out.push_back(&g.distance); break;
            case SketchGeometryType::Text:
                out.push_back(&g.height);
                out.push_back(&g.angle);
                out.push_back(&g.slant);
                out.push_back(&g.spacing);
                out.push_back(&g.offset);
                break;
            default: break;
        }
    }
    for (const auto& b : data.blocks) {
        for (const auto& p : b.points) {
            out.push_back(&p.x);
            out.push_back(&p.y);
        }
        for (const auto& g : b.geometry) out.push_back(&g.radius);
    }
    return out;
}

bool usesSketchLevel2(const SketchData& data) {
    if (!data.blocks.empty()) return true;
    for (const auto& g : data.geometry) {
        if (static_cast<int>(g.type) > static_cast<int>(SketchGeometryType::BSpline)) return true;
    }
    for (const auto& c : data.constraints) {
        if (static_cast<int>(c.type) > static_cast<int>(SketchConstraintType::EqualMinorRadius)) return true;
    }
    return false;
}

int SketchBuilder::point(std::string x, std::string y, bool fixed) {
    data_.points.push_back({std::move(x), std::move(y), fixed});
    return static_cast<int>(data_.points.size()) - 1;
}

SketchEntityId SketchBuilder::line(int start, int end, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::Line;
    g.start = start;
    g.end = end;
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::circle(int center, std::string radius, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::Circle;
    g.center = center;
    g.radius = std::move(radius);
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::arc(int center, int start, int end, bool counterClockwise, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::Arc;
    g.center = center;
    g.start = start;
    g.end = end;
    g.counterClockwise = counterClockwise;
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::ellipse(int center, int focus, std::string minorRadius, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::Ellipse;
    g.center = center;
    g.focus = focus;
    g.radius = std::move(minorRadius);
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::ellipticalArc(int center, int focus, std::string minorRadius, int start, int end,
                                            bool counterClockwise, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::EllipticalArc;
    g.center = center;
    g.focus = focus;
    g.radius = std::move(minorRadius);
    g.start = start;
    g.end = end;
    g.counterClockwise = counterClockwise;
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::bspline(std::vector<int> poles, int degree, std::vector<double> knots,
                                      std::vector<int> multiplicities, std::vector<double> weights, bool periodic,
                                      bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::BSpline;
    g.poles = std::move(poles);
    g.degree = degree;
    g.knots = std::move(knots);
    g.multiplicities = std::move(multiplicities);
    g.weights = std::move(weights);
    g.periodic = periodic;
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::projected(SketchGeometryType type, int referenceIndex, bool construction) {
    SketchGeometryDef g;
    g.type = type;
    g.projection = referenceIndex;
    g.construction = construction;
    switch (type) {
        case SketchGeometryType::Line:
            g.start = point("0", "0");
            g.end = point("1", "0");
            break;
        case SketchGeometryType::Circle: g.center = point("0", "0"); break;
        case SketchGeometryType::Arc:
            g.center = point("0", "0");
            g.start = point("1", "0");
            g.end = point("0", "1");
            break;
        case SketchGeometryType::Ellipse:
            g.center = point("0", "0");
            g.focus = point("1", "0");
            break;
        case SketchGeometryType::EllipticalArc:
            g.center = point("0", "0");
            g.focus = point("1", "0");
            g.start = point("2", "0");
            g.end = point("0", "1");
            break;
        case SketchGeometryType::BSpline: break;  // needs the poles of the projection: projectedDefinition
        default: break;  // level-2 types are not projections
    }
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::interpolated(std::vector<int> through, std::vector<SketchTangentDef> tangents,
                                          bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::InterpolatedSpline;
    g.poles = std::move(through);
    g.tangents = std::move(tangents);
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::conic(int start, int control, int end, std::string rho, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::Conic;
    g.start = start;
    g.control = control;
    g.end = end;
    g.rho = std::move(rho);
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::parabola(int start, int control, int end, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::Parabola;
    g.start = start;
    g.control = control;
    g.end = end;
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

int SketchBuilder::block(SketchBlockDef def) {
    data_.blocks.push_back(std::move(def));
    return static_cast<int>(data_.blocks.size()) - 1;
}

SketchEntityId SketchBuilder::blockInstance(int blockIndex, int origin, std::string angle, std::string scale) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::BlockInstance;
    g.block = blockIndex;
    g.center = origin;
    g.angle = std::move(angle);
    g.scale = std::move(scale);
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::derived(std::string mode, std::vector<int> sources, std::string distance, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::Derived;
    g.derive = std::move(mode);
    g.sources = std::move(sources);
    g.distance = std::move(distance);
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

SketchEntityId SketchBuilder::text(int anchor, std::string text, std::string height, bool construction) {
    SketchGeometryDef g;
    g.type = SketchGeometryType::Text;
    g.center = anchor;
    g.text = std::move(text);
    g.height = std::move(height);
    g.construction = construction;
    data_.geometry.push_back(g);
    return static_cast<SketchEntityId>(data_.geometry.size());
}

int SketchBuilder::constrain(SketchConstraintType type, int a, int b, std::string value, int c) {
    data_.constraints.push_back({type, a, b, c, std::move(value)});
    return static_cast<int>(data_.constraints.size());
}

int SketchBuilder::reference(SketchConstraintType type, int a, int b, int c) {
    data_.constraints.push_back({type, a, b, c, "0", true});
    return static_cast<int>(data_.constraints.size());
}

std::vector<SketchEntityId> SketchBuilder::rectangle(std::string x, std::string y, std::string w, std::string h) {
    // Initial guesses for the free corners: the corner plus 1 mm; the solver moves them.
    const int p0 = point(x, y, true);
    const int p1 = point("(" + x + ") + 1", y);
    const int p2 = point("(" + x + ") + 1", "(" + y + ") + 1");
    const int p3 = point(x, "(" + y + ") + 1");
    std::vector<SketchEntityId> e{line(p0, p1), line(p1, p2), line(p2, p3), line(p3, p0)};
    constrain(SketchConstraintType::Horizontal, p0, p1);
    constrain(SketchConstraintType::Vertical, p1, p2);
    constrain(SketchConstraintType::Horizontal, p2, p3);
    constrain(SketchConstraintType::Vertical, p3, p0);
    constrain(SketchConstraintType::Distance, p0, p1, std::move(w));
    constrain(SketchConstraintType::Distance, p1, p2, std::move(h));
    return e;
}

SketchEntityId SketchBuilder::fixedCircle(std::string cx, std::string cy, std::string r) {
    const int c = point(std::move(cx), std::move(cy), true);
    const SketchEntityId e = circle(c, "1");
    constrain(SketchConstraintType::Radius, static_cast<int>(e), -1, std::move(r));
    return e;
}

std::vector<SketchEntityId> SketchBuilder::fixedPolygon(const std::vector<std::pair<std::string, std::string>>& corners) {
    std::vector<int> pts;
    for (const auto& [x, y] : corners) pts.push_back(point(x, y, true));
    std::vector<SketchEntityId> out;
    for (std::size_t i = 0; i < pts.size(); ++i) out.push_back(line(pts[i], pts[(i + 1) % pts.size()]));
    return out;
}

// ---------------------------------------------------------------- sketch feature

namespace features {

namespace {

using detail::fail;
using detail::num;

gp_Pln basePlane(const std::string& name) {
    if (name == "XZ") return gp_Pln(gp_Ax3(gp::Origin(), -gp::DY(), gp::DX()));
    if (name == "YZ") return gp_Pln(gp_Ax3(gp::Origin(), gp::DX(), gp::DY()));
    return gp_Pln(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()));
}

}  // namespace

Result<gp_Pln> planeFromOption(const FeatureContext& ctx, const std::string& choice, const char* faceSlot,
                               const char* datumLink) {
    if (choice == "XY" || choice == "XZ" || choice == "YZ") return basePlane(choice);
    if (choice == "face") {
        const auto& faces = ctx.references(faceSlot);
        if (faces.size() != 1) {
            return Error{ErrorCode::InvalidInput, std::string("reference '") + faceSlot + "' must give one planar face, has " +
                                                      std::to_string(faces.size())};
        }
        return planeOfFace(TopoDS::Face(faces.front()));
    }
    if (choice == "datum") {
        const LinkedFeature* l = ctx.link(datumLink);
        if (!l || !l->datum || !l->datum->plane) {
            return Error{ErrorCode::InvalidInput, std::string("link '") + datumLink + "' must name a datum plane"};
        }
        return *l->datum->plane;
    }
    return Error{ErrorCode::InvalidInput, "unknown plane choice '" + choice + "'"};
}

Result<gp_Ax1> axisFromOption(const FeatureContext& ctx, const std::string& choice, const char* faceSlot,
                              const char* edgeSlot, const char* datumLink) {
    if (choice == "X") return gp_Ax1(gp::Origin(), gp::DX());
    if (choice == "Y") return gp_Ax1(gp::Origin(), gp::DY());
    if (choice == "Z") return gp_Ax1(gp::Origin(), gp::DZ());
    if (choice == "face") {
        const auto& faces = ctx.references(faceSlot);
        if (faces.size() != 1) return Error{ErrorCode::InvalidInput, std::string("reference '") + faceSlot + "' must give one face"};
        return axisOfFace(TopoDS::Face(faces.front()));
    }
    if (choice == "edge") {
        const auto& edges = ctx.references(edgeSlot);
        if (edges.size() != 1) return Error{ErrorCode::InvalidInput, std::string("reference '") + edgeSlot + "' must give one edge"};
        return axisOfEdge(TopoDS::Edge(edges.front()));
    }
    if (choice == "datum") {
        const LinkedFeature* l = ctx.link(datumLink);
        if (!l || !l->datum || !l->datum->axis) {
            return Error{ErrorCode::InvalidInput, std::string("link '") + datumLink + "' must name a datum axis"};
        }
        return *l->datum->axis;
    }
    return Error{ErrorCode::InvalidInput, "unknown axis choice '" + choice + "'"};
}

namespace {

class SketchFeature final : public Feature {
public:
    std::string type() const override { return "Sketch"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"offset", "0"}, {"originX", "0"}, {"originY", "0"}, {"originZ", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"face", ElementKind::Face, false, true},
                {"projected", ElementKind::Edge, true, true},
                {"derived", ElementKind::Face, true, true}};
    }
    // contour: "closed" — profile curves form regions (extrude, revolve, ...); "open" — they form
    // one chain, open or closed, for a sweep path or a rib contour (no regions).
    std::vector<OptionSpec> optionSpecs() const override {
        // externalRefs: ids of the external references (edges of other components, B1a) that the sketch projects.
        return {{"plane", {"XY", "XZ", "YZ", "face", "datum"}}, {"contour", {"closed", "open"}}, {"externalRefs", {""}, true}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"plane", {"DatumPlane", "DatumCsys"}, true}}; }
    bool hasSketchData() const override { return true; }
    bool readsInputBody() const override { return false; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const SketchData* data = ctx.sketch();
        if (!data) return fail(ErrorCode::InvalidInput, "sketch node without sketch data");
        auto placement = place(ctx);
        if (!placement) return placement.error();
        const SketchPlacement& pl = placement.value();

        const std::vector<double>& v = ctx.sketchValues();
        const std::size_t np = data->points.size(), ng = data->geometry.size();
        if (v.size() != 2 * np + ng + data->constraints.size() + sketchExtraCount(*data)) {
            return fail(ErrorCode::InvalidInput, "sketch values do not match the sketch data");
        }

        // Initial point positions; projected curves pin their points.
        std::vector<Point2> pos(np);
        std::vector<bool> fixed(np);
        for (std::size_t k = 0; k < np; ++k) {
            pos[k] = {v[2 * k], v[2 * k + 1]};
            fixed[k] = data->points[k].fixed;
        }
        std::vector<double> radii(ng);
        std::vector<std::optional<double>> projectedRadius(ng);
        std::vector<std::optional<BSpline2d>> projectedSpline(ng);
        for (std::size_t g = 0; g < ng; ++g) radii[g] = v[2 * np + g];
        const auto& projected = ctx.references("projected");
        for (std::size_t g = 0; g < ng; ++g) {
            const SketchGeometryDef& def = data->geometry[g];
            if (def.projection < 0) continue;
            const std::string where = "sketch entity " + std::to_string(g + 1);
            if (def.projection >= kExternalProjectionBase) {
                // An edge of an external reference: the number is base + reference number * 4096 + edge.
                const int rest = def.projection - kExternalProjectionBase;
                const std::string refId = [&] {
                    char buf[16];
                    std::snprintf(buf, sizeof buf, "ExtRef%03d", rest / 4096);
                    return std::string(buf);
                }();
                const auto& ids = ctx.externalIds();
                const auto at = std::find(ids.begin(), ids.end(), refId);
                if (at == ids.end()) return fail(ErrorCode::InvalidInput, where + ": the external reference '" + refId + "' is not named by the sketch option 'externalRefs'");
                int k = 0;
                TopoDS_Shape edge;
                for (TopExp_Explorer ex(ctx.externalShapes()[static_cast<std::size_t>(at - ids.begin())], TopAbs_EDGE); ex.More(); ex.Next(), ++k) {
                    if (k == rest % 4096) {
                        edge = ex.Current();
                        break;
                    }
                }
                if (edge.IsNull()) return fail(ErrorCode::InvalidInput, where + ": the external reference '" + refId + "' has no edge " + std::to_string(rest % 4096));
                auto pe = projectEdge(pl, TopoDS::Edge(edge));
                if (!pe) return fail(pe.error().code, where + ": " + pe.error().message);
                if (!pe.value().curve) return fail(ErrorCode::InvalidInput, where + ": the edge projects to a point");
                auto pins = projectedPins(def, *pe.value().curve, where);
                if (!pins) return pins.error();
                for (const auto& [pt, at2] : pins.value().points) {
                    if (pt < 0 || static_cast<std::size_t>(pt) >= np) return fail(ErrorCode::InvalidInput, where + ": point " + std::to_string(pt) + " does not exist");
                    pos[static_cast<std::size_t>(pt)] = at2;
                    fixed[static_cast<std::size_t>(pt)] = true;
                }
                if (pins.value().radius) {
                    radii[g] = *pins.value().radius;
                    projectedRadius[g] = radii[g];
                }
                projectedSpline[g] = pins.value().spline;
                continue;
            }
            if (static_cast<std::size_t>(def.projection) >= projected.size()) {
                return fail(ErrorCode::InvalidInput, where + ": projected edge #" + std::to_string(def.projection) +
                                                         " is not among the " + std::to_string(projected.size()) +
                                                         " resolved 'projected' references");
            }
            auto pe = projectEdge(pl, TopoDS::Edge(projected[static_cast<std::size_t>(def.projection)]));
            if (!pe) return fail(pe.error().code, where + ": " + pe.error().message);
            if (!pe.value().curve) return fail(ErrorCode::InvalidInput, where + ": the edge projects to a point");
            auto pins = projectedPins(def, *pe.value().curve, where);
            if (!pins) return pins.error();
            for (const auto& [p, at] : pins.value().points) {
                if (p < 0 || static_cast<std::size_t>(p) >= np) {
                    return fail(ErrorCode::InvalidInput, where + ": point " + std::to_string(p) + " does not exist");
                }
                pos[static_cast<std::size_t>(p)] = at;
                fixed[static_cast<std::size_t>(p)] = true;
            }
            if (pins.value().radius) {
                radii[g] = *pins.value().radius;
                projectedRadius[g] = radii[g];
            }
            projectedSpline[g] = pins.value().spline;
        }

        SketchSystemInput sin;
        sin.data = data;
        sin.positions = pos;
        sin.fixed = fixed;
        sin.radii = radii;
        sin.projectedRadius = projectedRadius;
        sin.projectedSpline = projectedSpline;
        const std::size_t c0 = 2 * np + ng;
        sin.constraintValues.assign(v.begin() + static_cast<std::ptrdiff_t>(c0),
                                    v.begin() + static_cast<std::ptrdiff_t>(c0 + data->constraints.size()));
        sin.extraValues.assign(v.begin() + static_cast<std::ptrdiff_t>(c0 + data->constraints.size()), v.end());
        auto derived = resolveDerived(ctx, pl, *data, sin.extraValues);
        if (!derived) return derived.error();
        sin.derived = std::move(derived).value();
        auto built = buildSketchSystem(sin);
        if (!built) return built.error();
        SketchSystem system = std::move(built).value();
        BoundSketch& bs = system.bs;
        const std::vector<int>& tags = system.tags;

        sketch2d::Report report;
        try {
            report = solveSketchSystem(system);
        } catch (const std::exception& e) {
            return fail(ErrorCode::InvalidInput, std::string("sketch cannot be solved: ") + e.what());
        }
        auto indexOfTag = [&](int tag) -> int {
            for (std::size_t k = 0; k < tags.size(); ++k) {
                if (tags[k] == tag) return static_cast<int>(k) + 1;
            }
            return 0;
        };
        auto constraintOfTag = [&](int tag) {
            const int k = indexOfTag(tag);
            if (k > 0) return "#" + std::to_string(k) + " (" + toString(data->constraints[k - 1].type) + ")";
            return std::string("#internal");
        };
        if (!report.conflicting.empty()) {
            std::string list;
            for (int t : report.conflicting) list += " " + constraintOfTag(t);
            return fail(ErrorCode::InvalidInput, "sketch constraints conflict:" + list);
        }
        double scale = 1.0;
        for (std::size_t k = 0; k < np; ++k) scale = std::max({scale, std::abs(pos[k].x), std::abs(pos[k].y)});
        for (int t : system.internal) {
            const double r = bs.sketch().residual(t);
            if (!(r <= 1e-6 * scale)) {
                return fail(ErrorCode::OperationFailed, "sketch solver did not satisfy an internal constraint (" +
                                                            std::string(sketch2d::to_string(bs.sketch().constraint(t).kind)) +
                                                            " of a spline through points, block or projection), residual " + num(r));
            }
        }
        for (std::size_t k = 0; k < data->constraints.size(); ++k) {
            const double r = bs.sketch().residual(tags[k]);
            if (!(r <= 1e-6 * scale)) {
                return fail(ErrorCode::OperationFailed, "sketch solver did not satisfy constraint #" + std::to_string(k + 1) +
                                                            " (" + toString(data->constraints[k].type) +
                                                            "), residual " + num(r));
            }
        }

        auto curves = sketchSystemCurves(system, 1e-6 * scale);
        if (!curves) return curves.error();
        auto result = std::make_shared<SketchResult>(pl);
        result->curves = curves.value();
        result->dof = report.dof;
        result->solverStatus = report.status;
        result->definition = sketch2d::to_string(report.definition);
        for (int t : report.redundant) {
            if (int k = indexOfTag(t)) result->redundant.push_back(k);
        }
        for (int t : report.partially_redundant) {
            if (int k = indexOfTag(t)) result->partiallyRedundant.push_back(k);
        }
        for (std::size_t g = 0; g < ng; ++g) {
            bool defined = true;
            for (const auto& [bid, did] : system.dataEntity) {
                const bool mine = system.geometryEntity[g] != 0 ? bid == system.geometryEntity[g]
                                                                : did / kSketchGroupBase == static_cast<SketchEntityId>(g + 1);
                if (mine) defined = defined && report.fully_defined(bs.entity(bid).geo);
            }
            result->entityDefined.push_back(defined);
        }
        for (std::size_t k = 0; k < data->constraints.size(); ++k) {
            const auto& info = bs.sketch().constraint(tags[k]);
            result->constraintValues.push_back(sketch2d::is_dimension(info.kind) ? bs.sketch().constraint_value(tags[k])
                                                                                : v[c0 + k]);
        }
        std::vector<bool> used(np, false);
        for (const auto& g : data->geometry) {
            for (int p : {g.start, g.end, g.center, g.focus, g.control}) {
                if (p >= 0) used[static_cast<std::size_t>(p)] = true;
            }
            for (int p : g.poles) {
                if (p >= 0 && static_cast<std::size_t>(p) < np) used[static_cast<std::size_t>(p)] = true;
            }
        }
        for (std::size_t k = 0; k < np; ++k) {
            const auto p = bs.sketch().point(static_cast<sketch2d::Id>(k));
            result->points.push_back({p.x, p.y});
            result->pointDefined.push_back(report.fully_defined(sketch2d::point_geo(static_cast<sketch2d::Id>(k))));
            if (!used[k]) result->standalonePoints.push_back(k);
        }

        FeatureOutput out;
        if (!report.redundant.empty()) {
            std::string list;
            for (int t : report.redundant) list += " " + constraintOfTag(t);
            out.warnings.push_back("redundant sketch constraints:" + list);
        }
        const bool hasProfile = std::any_of(result->curves.begin(), result->curves.end(),
                                            [](const SketchCurve& c) { return !c.construction; });
        if (hasProfile && ctx.option("contour") == "open") {
            if (!data->regions.empty()) return fail(ErrorCode::InvalidInput, "an open-contour sketch has no regions to select");
            auto path = buildSketchPath(pl, result->curves, ProfileOptions{1e-6 * scale});
            if (!path) return path.error();
        } else if (hasProfile) {
            auto profile = SketchProfile::build(pl, result->curves, ProfileOptions{1e-6 * scale});
            if (!profile) return profile.error();
            auto shared = std::make_shared<const SketchProfile>(std::move(profile).value());
            auto regions = selectRegions(*shared, data->regions);
            if (!regions) return regions.error();
            result->profile = shared;
            result->regions = regions.value();
            auto faces = nameFaces(ctx.featureId(), *shared, result->regions);
            if (!faces) return faces.error();
            result->faces = std::make_shared<const NamedShape>(std::move(faces).value());
        } else if (!data->regions.empty()) {
            return fail(ErrorCode::InvalidInput, "regions are selected but the sketch has no profile curves");
        }
        out.sketch = result;
        return out;
    }

private:
    // Curves of the Derived definitions from the faces of the "derived" reference slot.
    static Result<std::vector<std::vector<Curve2d>>> resolveDerived(const FeatureContext& ctx, const SketchPlacement& pl,
                                                                     const SketchData& data, const std::vector<double>& extras) {
        using R = Result<std::vector<std::vector<Curve2d>>>;
        std::vector<std::vector<Curve2d>> out(data.geometry.size());
        const auto offsets = sketchExtraOffsets(data);
        const auto& refs = ctx.references("derived");
        for (std::size_t g = 0; g < data.geometry.size(); ++g) {
            const SketchGeometryDef& def = data.geometry[g];
            if (def.type != SketchGeometryType::Derived) continue;
            const std::string where = "sketch entity " + std::to_string(g + 1) + " (derived " + def.derive + ")";
            std::vector<TopoDS_Face> faces;
            for (int i : def.sources) {
                if (i < 0 || static_cast<std::size_t>(i) >= refs.size()) {
                    return R::failure(ErrorCode::InvalidInput, where + ": face #" + std::to_string(i) + " is not among the " +
                                                                   std::to_string(refs.size()) + " resolved 'derived' references");
                }
                faces.push_back(TopoDS::Face(refs[static_cast<std::size_t>(i)]));
            }
            if (faces.empty()) return R::failure(ErrorCode::InvalidInput, where + ": no source faces");
            auto compute = [&]() -> Result<std::vector<Curve2d>> {
                if (def.derive == "silhouette") return silhouetteCurves(pl, faces);
                if (def.derive == "section") return sectionCurves(pl, faces);
                if (def.derive == "offset") {
                    if (faces.size() != 1) return Error{ErrorCode::InvalidInput, "offset takes one face"};
                    return offsetFaceCurves(pl, faces.front(), extras.at(offsets[g]));
                }
                return Error{ErrorCode::InvalidInput, "unknown mode '" + def.derive + "' (silhouette, section, offset)"};
            };
            auto curves = compute();
            if (!curves) return R::failure(curves.error().code, where + ": " + curves.error().message);
            out[g] = std::move(curves).value();
        }
        return out;
    }

    static Result<SketchPlacement> place(const FeatureContext& ctx) {
        const std::string& choice = ctx.option("plane");
        if (choice == "face") {
            const auto& faces = ctx.references("face");
            if (faces.size() != 1) {
                return Error{ErrorCode::InvalidInput, "sketch on a face needs one face reference, has " +
                                                          std::to_string(faces.size())};
            }
            const TopoDS_Face& face = TopoDS::Face(faces.front());
            auto pln = planeOfFace(face);
            if (!pln) return pln.error();
            const gp_Dir n = pln.value().Axis().Direction();
            // Deterministic frame: X = global X projected on the face (global Y when X is
            // nearly normal to it); the origin is the given point projected on the face.
            const gp_Dir x = std::abs(n.Dot(gp::DX())) < 0.99 ? gp::DX() : gp::DY();
            FacePlacementOptions opt;
            opt.origin = gp_Pnt(ctx.parameter("originX"), ctx.parameter("originY"), ctx.parameter("originZ"));
            opt.xDirection = x;
            return SketchPlacement::onFace(face, opt);
        }
        auto pln = planeFromOption(ctx, choice, "face", "plane");
        if (!pln) return pln.error();
        gp_Pln p = pln.value();
        if (choice != "datum") {
            auto moved = planeOffset(p, ctx.parameter("offset"));
            if (!moved) return moved.error();
            p = moved.value();
        }
        return SketchPlacement::fromPlane(p);
    }

    static Result<std::vector<std::size_t>> selectRegions(const SketchProfile& profile,
                                                          const std::vector<SketchEntityId>& selection) {
        using R = Result<std::vector<std::size_t>>;
        if (selection.empty()) {
            auto m = profile.materialRegions();
            if (m.empty()) return R::failure(ErrorCode::InvalidInput, "the sketch profile has no material region");
            return m;
        }
        std::vector<std::size_t> out;
        for (SketchEntityId e : selection) {
            std::optional<std::size_t> best;
            for (std::size_t r = 0; r < profile.regions().size(); ++r) {
                const ProfileRegion& reg = profile.regions()[r];
                const auto& ents = profile.loops()[reg.outerLoop].entities;
                if (std::find(ents.begin(), ents.end(), e) == ents.end()) continue;
                if (!best || reg.area < profile.regions()[*best].area) best = r;
            }
            if (!best) {
                return R::failure(ErrorCode::InvalidInput, "sketch entity " + std::to_string(e) +
                                                               " is not on the outer contour of any region");
            }
            if (std::find(out.begin(), out.end(), *best) == out.end()) out.push_back(*best);
        }
        return out;
    }

    // Faces of the selected regions with names from the sketch entities. A part of an entity
    // split by crossing curves is named "<id>.<part>" (ProfileEdge::part), an unsplit entity "<id>".
    static Result<NamedShape> nameFaces(const std::string& sketchId, const SketchProfile& profile,
                                        const std::vector<std::size_t>& regions) {
        auto groups = profile.makeFaceGroups(regions);
        if (!groups) return groups.error();
        // The same faces as SketchProfile::makeFaces (merged faces are built once).
        TopoDS_Shape s;
        if (groups.value().size() == 1) {
            s = groups.value().front().face;
        } else {
            BRep_Builder builder;
            TopoDS_Compound compound;
            builder.MakeCompound(compound);
            for (const ProfileFace& f : groups.value()) builder.Add(compound, f.face);
            s = compound;
        }
        std::map<SketchEntityId, std::uint32_t> partCount;
        for (const ProfileEdge& e : profile.edges()) partCount[e.entity] = e.partCount;
        auto label = [&](SketchEntityId id, std::uint32_t part) {
            return partCount[id] > 1 ? std::to_string(id) + "." + std::to_string(part) : std::to_string(id);
        };
        // Region: R<smallest entity> when no entity of its outer loop is split, else R<labels of
        // its parts, ascending, joined by "_">; merged regions: their names joined by "+".
        auto regionName = [&](std::size_t r) {
            const ProfileLoop& loop = profile.loops()[profile.regions()[r].outerLoop];
            bool split = false;
            for (SketchEntityId id : loop.entities) split |= partCount[id] > 1;
            if (!split) return "R" + std::to_string(*std::min_element(loop.entities.begin(), loop.entities.end()));
            std::vector<std::pair<SketchEntityId, std::uint32_t>> parts;
            for (std::size_t k = 0; k < loop.entities.size(); ++k) parts.push_back({loop.entities[k], loop.parts[k]});
            std::sort(parts.begin(), parts.end());
            parts.erase(std::unique(parts.begin(), parts.end()), parts.end());
            std::string name = "R";
            for (std::size_t k = 0; k < parts.size(); ++k) name += (k ? "_" : "") + label(parts[k].first, parts[k].second);
            return name;
        };
        std::array<std::vector<ElementRecord>, 3> records;
        auto record = [&](const TopoDS_Shape& el, std::string name) -> Result<ElementRecord> {
            auto sig = computeSignature(el);
            if (!sig) return sig.error();
            ElementRecord r;
            r.name = sketchId + ":" + name;
            r.origin = NameOrigin::Role;
            r.feature = sketchId;
            r.signature = std::move(sig).value();
            return r;
        };
        kernel::ShapeIndexMap faces, edges, vertices;
        TopExp::MapShapes(s, TopAbs_FACE, faces);
        TopExp::MapShapes(s, TopAbs_EDGE, edges);
        TopExp::MapShapes(s, TopAbs_VERTEX, vertices);
        std::vector<std::string> names[3];
        std::vector<Point2> where[3];
        for (int i = 1; i <= faces.Extent(); ++i) {
            std::string name;
            for (const ProfileFace& f : groups.value()) {
                if (!f.face.IsSame(faces.FindKey(i))) continue;
                for (std::size_t k = 0; k < f.regions.size(); ++k) name += (k ? "+" : "") + regionName(f.regions[k]);
            }
            if (name.empty()) return Error{ErrorCode::OperationFailed, "sketch region face lost while building the profile"};
            names[0].push_back(name);
            where[0].push_back(profile.placement().toLocal(BRep_Tool::Pnt(TopExp::FirstVertex(TopoDS::Edge(
                TopExp_Explorer(faces.FindKey(i), TopAbs_EDGE).Current())))));
        }
        TopTools_IndexedDataMapOfShapeListOfShape vertexEdges;
        TopExp::MapShapesAndAncestors(s, TopAbs_VERTEX, TopAbs_EDGE, vertexEdges);
        for (int i = 1; i <= edges.Extent(); ++i) {
            auto pe = profile.edgeOf(edges.FindKey(i));
            if (!pe) return Error{ErrorCode::OperationFailed, "profile edge without a sketch entity"};
            names[1].push_back("E" + label(pe->entity, pe->part));
            where[1].push_back(profile.placement().toLocal(BRep_Tool::Pnt(TopExp::FirstVertex(TopoDS::Edge(edges.FindKey(i))))));
        }
        for (int i = 1; i <= vertices.Extent(); ++i) {
            std::set<std::pair<SketchEntityId, std::uint32_t>> ids;
            bool split = false;
            const int k = vertexEdges.FindIndex(vertices.FindKey(i));
            if (k > 0) {
                for (const TopoDS_Shape& e : vertexEdges.FindFromIndex(k)) {
                    if (auto pe = profile.edgeOf(e)) {
                        ids.insert({pe->entity, pe->part});
                        split |= pe->partCount > 1;
                    }
                }
            }
            // Unsplit: V<entity ids>; at a split point: V<labels of the parts meeting there>.
            std::string name = "V";
            std::set<std::string> seen;
            for (const auto& [id, part] : ids) {
                const std::string t = split ? label(id, part) : std::to_string(id);
                if (!seen.insert(t).second) continue;
                name += (name.size() > 1 ? "_" : "") + t;
            }
            names[2].push_back(name);
            where[2].push_back(profile.placement().toLocal(BRep_Tool::Pnt(TopoDS::Vertex(vertices.FindKey(i)))));
        }
        // Equal names (a lens of two arcs has two vertices shared by the same entities) are
        // told apart by their position in the sketch plane.
        for (int kind = 0; kind < 3; ++kind) {
            std::map<std::string, std::vector<std::size_t>> groups;
            for (std::size_t i = 0; i < names[kind].size(); ++i) groups[names[kind][i]].push_back(i);
            for (auto& [name, idx] : groups) {
                if (idx.size() < 2) continue;
                std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) {
                    const Point2 &pa = where[kind][a], &pb = where[kind][b];
                    if (std::abs(pa.x - pb.x) > 1e-7) return pa.x < pb.x;
                    return pa.y < pb.y;
                });
                for (std::size_t k = 0; k < idx.size(); ++k) names[kind][idx[k]] = name + ";D" + std::to_string(k + 1);
            }
        }
        const kernel::ShapeIndexMap* maps[3] = {&faces, &edges, &vertices};
        for (int kind = 0; kind < 3; ++kind) {
            for (int i = 1; i <= maps[kind]->Extent(); ++i) {
                auto r = record(maps[kind]->FindKey(i), names[kind][static_cast<std::size_t>(i - 1)]);
                if (!r) return r.error();
                records[static_cast<std::size_t>(kind)].push_back(std::move(r).value());
            }
        }
        return NamedShape::fromRecords(s, std::move(records), {});
    }
};

// ---------------------------------------------------------------- datum plane / axis / point / csys

// One element of a single reference slot, or an error naming the slot.
Result<TopoDS_Shape> single(const FeatureContext& ctx, const char* slot, const char* what) {
    const auto& refs = ctx.references(slot);
    if (refs.size() != 1) {
        return Error{ErrorCode::InvalidInput, std::string("reference '") + slot + "' must give one " + what + ", has " +
                                                  std::to_string(refs.size())};
    }
    return refs.front();
}

// Point of a linked datum point (or coordinate system origin) when the link is set, else of the
// vertex of the reference slot.
Result<gp_Pnt> pointOf(const FeatureContext& ctx, const char* link, const char* vertexSlot) {
    if (const LinkedFeature* l = ctx.link(link)) {
        if (!l->datum || !l->datum->point) {
            return Error{ErrorCode::InvalidInput, std::string("link '") + link + "' must name a datum point"};
        }
        return *l->datum->point;
    }
    auto v = single(ctx, vertexSlot, "vertex");
    if (!v) return v.error();
    return BRep_Tool::Pnt(TopoDS::Vertex(v.value()));
}

std::shared_ptr<DatumResult> csysResult(const gp_Ax3& cs) {
    auto datum = std::make_shared<DatumResult>();
    datum->csys = cs;
    datum->plane = gp_Pln(cs);
    datum->axis = cs.Axis();
    datum->point = cs.Location();
    return datum;
}

class DatumPlaneFeature final : public Feature {
public:
    std::string type() const override { return "DatumPlane"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"offset", "0"}, {"angle", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"face", ElementKind::Face, false, true},      {"face2", ElementKind::Face, false, true},
                {"edge", ElementKind::Edge, false, true},      {"vertex1", ElementKind::Vertex, false, true},
                {"vertex2", ElementKind::Vertex, false, true}, {"vertex3", ElementKind::Vertex, false, true}};
    }
    // method: offset / angle from a base plane, midway between two faces, through three points,
    // tangent to a cylindrical face (option "tangent": through a line, parallel to a direction or
    // at an angle to the base plane; the base face of a tangent plane is 'face2').
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"method", {"offset", "angle", "midway", "threePoints", "tangent", "external"}},
                {"base", {"XY", "XZ", "YZ", "face", "datum"}},
                {"axis", {"edge", "datum", "X", "Y", "Z"}},
                {"tangent", {"line", "direction", "angle"}},
                {"flip", {"false", "true"}},
                // Method "external": id of an external reference (a planar face of another component, B1a).
                {"external", {""}, true}};
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"plane", {"DatumPlane", "DatumCsys"}, true}, {"axis", {"DatumAxis"}, true},
                {"point1", {"DatumPoint", "DatumCsys"}, true}, {"point2", {"DatumPoint", "DatumCsys"}, true},
                {"point3", {"DatumPoint", "DatumCsys"}, true}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const std::string& method = ctx.option("method");
        Result<gp_Pln> plane = Error{ErrorCode::InvalidInput, "no plane"};
        if (method == "midway") {
            const auto& a = ctx.references("face");
            const auto& b = ctx.references("face2");
            if (a.size() != 1 || b.size() != 1) return fail(ErrorCode::InvalidInput, "midway plane needs references 'face' and 'face2'");
            plane = planeMidway(TopoDS::Face(a.front()), TopoDS::Face(b.front()));
        } else if (method == "threePoints") {
            gp_Pnt p[3];
            const char* links[3] = {"point1", "point2", "point3"};
            const char* slots[3] = {"vertex1", "vertex2", "vertex3"};
            for (int i = 0; i < 3; ++i) {
                auto pi = pointOf(ctx, links[i], slots[i]);
                if (!pi) return pi.error();
                p[i] = pi.value();
            }
            plane = planeThroughPoints(p[0], p[1], p[2]);
        } else if (method == "external") {
            // The plane of a planar face of another component, moved by `offset` along its outward normal.
            const auto& ext = ctx.externalShapes();
            if (ext.size() != 1) return fail(ErrorCode::InvalidInput, "an external plane needs the option 'external': an external face reference");
            TopoDS_Face face;
            int count = 0;
            for (TopExp_Explorer ex(ext.front(), TopAbs_FACE); ex.More(); ex.Next(), ++count) face = TopoDS::Face(ex.Current());
            if (count != 1) return fail(ErrorCode::InvalidInput, "the external reference must be one face");
            BRepAdaptor_Surface surface(face, false);
            if (surface.GetType() != GeomAbs_Plane)
                return fail(ErrorCode::Unsupported, "the external face is not planar: a datum plane needs a flat face");
            gp_Pln pln = surface.Plane();
            gp_Dir normal = pln.Axis().Direction();
            if (face.Orientation() == TopAbs_REVERSED) normal.Reverse();
            if (ctx.option("flip") == "true") normal.Reverse();
            GProp_GProps props;
            BRepGProp::SurfaceProperties(face, props);
            const gp_Pnt centre = props.CentreOfMass();
            const gp_Vec toCentre(pln.Location(), centre);
            const gp_Pnt onPlane = pln.Location().Translated(toCentre - gp_Vec(pln.Axis().Direction()) * toCentre.Dot(gp_Vec(pln.Axis().Direction())));
            gp_Dir xDir = pln.XAxis().Direction();
            plane = planeOffset(gp_Pln(gp_Ax3(onPlane, normal, xDir)), ctx.parameter("offset"));
        } else if (method == "tangent") {
            auto face = single(ctx, "face", "face");
            if (!face) return face.error();
            const TopoDS_Face& cylinder = TopoDS::Face(face.value());
            const std::string& how = ctx.option("tangent");
            const bool flip = ctx.option("flip") == "true";
            if (how == "angle") {
                auto base = planeFromOption(ctx, ctx.option("base"), "face2", "plane");
                if (!base) return base.error();
                plane = planeTangentToCylinderAtAngle(cylinder, base.value(),
                                                      (flip ? -1.0 : 1.0) * ctx.parameter("angle") * M_PI / 180.0);
            } else {
                auto axis = axisFromOption(ctx, ctx.option("axis"), "face2", "edge", "axis");
                if (!axis) return axis.error();
                plane = how == "line" ? planeTangentToCylinderThroughLine(cylinder, axis.value(), flip)
                                      : planeTangentToCylinderParallelTo(cylinder, axis.value().Direction(), flip);
            }
        } else {
            auto base = planeFromOption(ctx, ctx.option("base"), "face", "plane");
            if (!base) return base.error();
            if (method == "offset") {
                plane = planeOffset(base.value(), ctx.parameter("offset"));
            } else {
                auto axis = axisFromOption(ctx, ctx.option("axis"), "face", "edge", "axis");
                if (!axis) return axis.error();
                plane = planeAtAngle(base.value(), axis.value(), ctx.parameter("angle") * M_PI / 180.0);
            }
        }
        if (!plane) return plane.error();
        FeatureOutput out;
        auto datum = std::make_shared<DatumResult>();
        datum->plane = plane.value();
        out.datum = datum;
        return out;
    }
};

class DatumAxisFeature final : public Feature {
public:
    std::string type() const override { return "DatumAxis"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"face", ElementKind::Face, false, true}, {"edge", ElementKind::Edge, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        // Method "external": id of an external reference (one straight edge of another component: an axis, B2).
        return {{"method", {"X", "Y", "Z", "face", "edge", "planes", "external"}}, {"external", {""}, true}};
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"plane", {"DatumPlane"}, true}, {"plane2", {"DatumPlane"}, true}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const std::string& method = ctx.option("method");
        Result<gp_Ax1> axis = Error{ErrorCode::InvalidInput, "no axis"};
        if (method == "external") {
            const auto& ext = ctx.externalShapes();
            if (ext.size() != 1) return fail(ErrorCode::InvalidInput, "an external axis needs the option 'external': an external edge reference");
            TopoDS_Edge edge;
            int count = 0;
            for (TopExp_Explorer ex(ext.front(), TopAbs_EDGE); ex.More(); ex.Next(), ++count) edge = TopoDS::Edge(ex.Current());
            if (count != 1) return fail(ErrorCode::InvalidInput, "the external reference must be one edge");
            BRepAdaptor_Curve curve(edge);
            if (curve.GetType() != GeomAbs_Line)
                return fail(ErrorCode::Unsupported, "the external edge is not straight: a datum axis needs a line");
            gp_Lin line = curve.Line();
            const gp_Pnt mid = curve.Value(0.5 * (curve.FirstParameter() + curve.LastParameter()));
            axis = gp_Ax1(mid, line.Direction());
        } else if (method == "planes") {
            const LinkedFeature* a = ctx.link("plane");
            const LinkedFeature* b = ctx.link("plane2");
            if (!a || !b || !a->datum || !b->datum || !a->datum->plane || !b->datum->plane) {
                return fail(ErrorCode::InvalidInput, "axis of two planes needs links 'plane' and 'plane2'");
            }
            axis = axisOfPlaneIntersection(*a->datum->plane, *b->datum->plane);
        } else {
            axis = axisFromOption(ctx, method, "face", "edge", "");
        }
        if (!axis) return axis.error();
        FeatureOutput out;
        auto datum = std::make_shared<DatumResult>();
        datum->axis = axis.value();
        out.datum = datum;
        return out;
    }
};

// Datum point: by coordinates (global, or in a linked coordinate system), at a vertex, at the
// middle of an edge, at the centre of a circle or arc, at the intersection of an edge and a plane.
class DatumPointFeature final : public Feature {
public:
    std::string type() const override { return "DatumPoint"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"x", "0"}, {"y", "0"}, {"z", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"vertex", ElementKind::Vertex, false, true},
                {"edge", ElementKind::Edge, false, true},
                {"face", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"method", {"coordinates", "vertex", "midpoint", "center", "edgePlane"}},
                {"base", {"XY", "XZ", "YZ", "face", "datum"}}};
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"plane", {"DatumPlane", "DatumCsys"}, true}, {"csys", {"DatumCsys"}, true}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const std::string& method = ctx.option("method");
        Result<gp_Pnt> point = Error{ErrorCode::InvalidInput, "no point"};
        if (method == "coordinates") {
            gp_Pnt p(ctx.parameter("x"), ctx.parameter("y"), ctx.parameter("z"));
            if (const LinkedFeature* l = ctx.link("csys")) {
                if (!l->datum || !l->datum->csys) return fail(ErrorCode::InvalidInput, "link 'csys' must name a coordinate system");
                gp_Trsf toLocal;
                toLocal.SetTransformation(*l->datum->csys);  // global -> local coordinates
                p.Transform(toLocal.Inverted());
            }
            point = p;
        } else if (method == "vertex") {
            auto v = single(ctx, "vertex", "vertex");
            if (!v) return v.error();
            point = BRep_Tool::Pnt(TopoDS::Vertex(v.value()));
        } else {
            auto e = single(ctx, "edge", "edge");
            if (!e) return e.error();
            const TopoDS_Edge& edge = TopoDS::Edge(e.value());
            if (method == "midpoint") {
                point = pointOnEdge(edge, 0.5);
            } else if (method == "center") {
                point = pointCenterOfEdge(edge);
            } else {
                auto plane = planeFromOption(ctx, ctx.option("base"), "face", "plane");
                if (!plane) return plane.error();
                point = pointEdgePlaneIntersection(edge, plane.value());
            }
        }
        if (!point) return point.error();
        FeatureOutput out;
        auto datum = std::make_shared<DatumResult>();
        datum->point = point.value();
        out.datum = datum;
        return out;
    }
};

// Local coordinate system: origin (vertex, datum point or coordinates), X axis and XY plane from
// two directions (edges, datum axes, global axes) or from a planar face (Z = outward normal, origin
// projected on it) and an edge (X = edge direction projected on the face).
class DatumCsysFeature final : public Feature {
public:
    std::string type() const override { return "DatumCsys"; }
    bool readsInputBody() const override { return false; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"x", "0"}, {"y", "0"}, {"z", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"vertex", ElementKind::Vertex, false, true},
                {"edge", ElementKind::Edge, false, true},
                {"edge2", ElementKind::Edge, false, true},
                {"face", ElementKind::Face, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"method", {"directions", "faceEdge"}},
                {"origin", {"vertex", "datum", "coordinates"}},
                {"xDirection", {"edge", "datum", "X", "Y", "Z"}},
                {"xyDirection", {"edge", "datum", "Y", "X", "Z"}}};
    }
    std::vector<LinkSlot> linkSlots() const override {
        return {{"point", {"DatumPoint", "DatumCsys"}, true}, {"axis", {"DatumAxis"}, true}, {"axis2", {"DatumAxis"}, true}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const std::string& from = ctx.option("origin");
        Result<gp_Pnt> origin = Error{ErrorCode::InvalidInput, "no origin"};
        if (from == "coordinates") {
            origin = gp_Pnt(ctx.parameter("x"), ctx.parameter("y"), ctx.parameter("z"));
        } else if (from == "datum") {
            if (!ctx.link("point")) return fail(ErrorCode::InvalidInput, "link 'point' must name a datum point");
            origin = pointOf(ctx, "point", "vertex");
        } else {
            auto v = single(ctx, "vertex", "vertex");
            if (!v) return v.error();
            origin = BRep_Tool::Pnt(TopoDS::Vertex(v.value()));
        }
        if (!origin) return origin.error();
        Result<gp_Ax3> cs = Error{ErrorCode::InvalidInput, "no coordinate system"};
        if (ctx.option("method") == "faceEdge") {
            auto face = single(ctx, "face", "face");
            if (!face) return face.error();
            auto edge = single(ctx, "edge", "edge");
            if (!edge) return edge.error();
            auto plane = planeOfFace(TopoDS::Face(face.value()));
            if (!plane) return plane.error();
            cs = coordinateSystemFromFaceEdge(pointProjectedOnPlane(origin.value(), plane.value()),
                                              TopoDS::Face(face.value()), TopoDS::Edge(edge.value()));
        } else {
            auto x = axisFromOption(ctx, ctx.option("xDirection"), "face", "edge", "axis");
            if (!x) return x.error();
            auto xy = axisFromOption(ctx, ctx.option("xyDirection"), "face", "edge2", "axis2");
            if (!xy) return xy.error();
            cs = coordinateSystemFromDirections(origin.value(), x.value().Direction(), xy.value().Direction());
        }
        if (!cs) return cs.error();
        FeatureOutput out;
        out.datum = csysResult(cs.value());
        return out;
    }
};

}  // namespace

void addSketchFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("Sketch", [] { return std::make_unique<SketchFeature>(); });
    all.emplace_back("DatumPlane", [] { return std::make_unique<DatumPlaneFeature>(); });
    all.emplace_back("DatumAxis", [] { return std::make_unique<DatumAxisFeature>(); });
    all.emplace_back("DatumPoint", [] { return std::make_unique<DatumPointFeature>(); });
    all.emplace_back("DatumCsys", [] { return std::make_unique<DatumCsysFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
