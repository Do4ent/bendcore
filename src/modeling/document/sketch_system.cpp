// Solver system of document sketch data: one builder for the sketch node and the sketch editor
// (docs/modeling/SKETCH.md, "Эскиз уровня 2").

#include <bendcore/modeling/sketch_system.hpp>

#include <array>

#include <Geom2dAPI_Interpolate.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_HArray1.hxx>
#include <Standard_Failure.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>
#include <string>

namespace bendcore::modeling {

namespace {

namespace s2 = sketch2d;
constexpr double kDeg = std::numbers::pi / 180.0;

std::string num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.12g", v);
    return buf;
}

struct Fit {
    occ::handle<Geom2d_BSplineCurve> curve;
    std::vector<double> params;
};

// Geom2dAPI_Interpolate through the points with chord-length parameters; tangents (index, vector)
// are loaded unscaled.
Fit fitInterpolation(const std::vector<Point2>& pts, const std::vector<std::pair<std::size_t, Point2>>& tangents) {
    const int n = static_cast<int>(pts.size());
    Fit out;
    out.params.push_back(0.0);
    for (int i = 1; i < n; ++i) {
        const double d = std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
        if (!(d > 1e-9)) {
            throw std::invalid_argument("through points " + std::to_string(i - 1) + " and " + std::to_string(i) +
                                        " coincide");
        }
        out.params.push_back(out.params.back() + d);
    }
    occ::handle<NCollection_HArray1<gp_Pnt2d>> hp = new NCollection_HArray1<gp_Pnt2d>(1, n);
    occ::handle<NCollection_HArray1<double>> hu = new NCollection_HArray1<double>(1, n);
    for (int i = 0; i < n; ++i) {
        hp->SetValue(i + 1, gp_Pnt2d(pts[i].x, pts[i].y));
        hu->SetValue(i + 1, out.params[i]);
    }
    try {
        Geom2dAPI_Interpolate interp(hp, hu, false, 1e-9);
        if (!tangents.empty()) {
            NCollection_Array1<gp_Vec2d> tv(1, n);
            occ::handle<NCollection_HArray1<bool>> flags = new NCollection_HArray1<bool>(1, n);
            for (int i = 1; i <= n; ++i) {
                tv.SetValue(i, gp_Vec2d(1, 0));
                flags->SetValue(i, false);
            }
            for (const auto& [i, t] : tangents) {
                tv.SetValue(static_cast<int>(i) + 1, gp_Vec2d(t.x, t.y));
                flags->SetValue(static_cast<int>(i) + 1, true);
            }
            interp.Load(tv, flags, false);
        }
        interp.Perform();
        if (!interp.IsDone()) throw std::invalid_argument("Geom2dAPI_Interpolate failed");
        out.curve = interp.Curve();
    } catch (const Standard_Failure& f) {
        throw std::invalid_argument(std::string("Geom2dAPI_Interpolate: ") + f.what());
    }
    return out;
}

s2::BSplineData splineData(const Geom2d_BSplineCurve& c, std::vector<s2::Id> poles) {
    s2::BSplineData d;
    d.degree = c.Degree();
    d.poles = std::move(poles);
    for (int i = 1; i <= c.NbKnots(); ++i) {
        d.knots.push_back(c.Knot(i));
        d.multiplicities.push_back(c.Multiplicity(i));
    }
    if (c.IsRational()) {
        for (int i = 1; i <= c.NbPoles(); ++i) d.weights.push_back(c.Weight(i));
    }
    return d;
}

// Coordinate of a rigid arc end fixed against the origin: the one along the curve tangent there
// (the other follows from the arc rules, without a redundant equation).
bool fixAlongX(Point2 tangent) { return std::abs(tangent.x) >= std::abs(tangent.y); }

}  // namespace

const BoundSketch::Entity& SketchSystem::entity(int id) const {
    if (id >= kSketchGroupBase) {
        auto it = groupEntity.find(static_cast<SketchEntityId>(id));
        if (it == groupEntity.end()) throw std::out_of_range("no sketch entity " + std::to_string(id));
        return bs.entity(it->second);
    }
    if (id < 1 || static_cast<std::size_t>(id) > geometryEntity.size()) {
        throw std::out_of_range("no sketch entity " + std::to_string(id));
    }
    if (geometryEntity[static_cast<std::size_t>(id) - 1] == 0) {
        throw std::invalid_argument("entity " + std::to_string(id) +
                                    " is a group (block instance or derived curves); reference one of its curves");
    }
    return bs.entity(geometryEntity[static_cast<std::size_t>(id) - 1]);
}

sketch2d::Id SketchSystem::point(int p) const {
    if (p >= kSketchGroupBase) {
        auto it = groupPoint.find(p);
        if (it == groupPoint.end()) throw std::out_of_range("no sketch point " + std::to_string(p));
        return it->second;
    }
    if (p < 0 || static_cast<std::size_t>(p) >= pinned.size()) throw std::out_of_range("no sketch point " + std::to_string(p));
    return p;
}

std::size_t sketchExtraCount(const SketchData& data) {
    std::size_t base = 2 * data.points.size() + data.geometry.size() + data.constraints.size();
    return sketchExpressions(data).size() - base;
}

std::vector<std::size_t> sketchExtraOffsets(const SketchData& data) {
    std::vector<std::size_t> out;
    std::size_t ix = 0;
    for (const auto& g : data.geometry) {
        out.push_back(ix);
        switch (g.type) {
            case SketchGeometryType::Conic: ix += 1; break;
            case SketchGeometryType::InterpolatedSpline: ix += 2 * g.tangents.size(); break;
            case SketchGeometryType::BlockInstance: ix += 2; break;
            case SketchGeometryType::Derived: ix += 1; break;
            case SketchGeometryType::Text: ix += 5; break;
            default: break;
        }
    }
    return out;
}

PinnedCurve addPinnedCurve(BoundSketch& bs, const Curve2d& curve, bool construction, std::set<int>& internal) {
    s2::Sketch& s = bs.sketch();
    PinnedCurve out;
    auto pin = [&](Point2 p) {
        const s2::Id id = s.add_point(p.x, p.y);
        s.fix_point(id);
        out.points.push_back(id);
        return id;
    };
    std::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, LineSegment2d>) {
                const s2::Id a = pin(c.start), b = pin(c.end);
                out.entity = bs.addLine(a, b, construction);
            } else if constexpr (std::is_same_v<T, Circle2d>) {
                const s2::Id o = pin(c.center);
                out.entity = bs.addCircle(o, c.radius, construction);
                internal.insert(s.constrain_radius(bs.entity(out.entity).circle, c.radius));
            } else if constexpr (std::is_same_v<T, CircularArc2d>) {
                const s2::Id o = pin(c.center), a = pin(c.start), b = pin(c.end);
                out.entity = bs.addArc(o, a, b, c.counterClockwise, construction);
            } else if constexpr (std::is_same_v<T, Ellipse2d> || std::is_same_v<T, EllipticalArc2d>) {
                const Ellipse2d& e = [&]() -> const Ellipse2d& {
                    if constexpr (std::is_same_v<T, Ellipse2d>) return c;
                    else return c.ellipse;
                }();
                double a = e.majorRadius, b = e.minorRadius;
                const double l0 = std::hypot(e.majorDirection.x, e.majorDirection.y);
                Point2 u{e.majorDirection.x / l0, e.majorDirection.y / l0};
                const Point2 u0 = u;
                if (b > a) {
                    std::swap(a, b);
                    u = {-u.y, u.x};
                }
                const double ang = std::atan2(u.y, u.x);
                const double f = std::sqrt(std::max(0.0, a * a - b * b));
                const s2::Id o = pin(e.center);
                const s2::Id fo = pin({e.center.x + f * std::cos(ang), e.center.y + f * std::sin(ang)});
                if constexpr (std::is_same_v<T, Ellipse2d>) {
                    out.entity = bs.addEllipse(o, fo, b, construction);
                } else {
                    auto at = [&](double t) {
                        const double x = e.majorRadius * std::cos(t), y = e.minorRadius * std::sin(t);
                        return Point2{e.center.x + u0.x * x - u0.y * y, e.center.y + u0.y * x + u0.x * y};
                    };
                    const s2::Id st = pin(at(c.startParameter)), en = pin(at(c.endParameter));
                    out.entity = bs.addEllipticalArc(o, fo, b, st, en, true, construction);
                }
                internal.insert(s.constrain_minor_radius(bs.entity(out.entity).geo, b));
            } else {
                s2::BSplineData d;
                for (const Point2& p : c.poles) d.poles.push_back(pin(p));
                d.degree = c.degree;
                d.knots = c.knots;
                d.multiplicities = c.multiplicities;
                d.weights = c.weights;
                d.periodic = c.periodic;
                out.entity = bs.addBSpline(d, construction);
            }
        },
        curve);
    return out;
}

Result<SketchSystemInput> sketchSystemInput(const SketchData& data, const std::vector<double>& v) {
    using R = Result<SketchSystemInput>;
    const std::size_t np = data.points.size(), ng = data.geometry.size(), nc = data.constraints.size();
    if (v.size() != sketchExpressions(data).size()) {
        return R::failure(ErrorCode::InvalidInput, "sketch values do not match the sketch data");
    }
    SketchSystemInput in;
    in.data = &data;
    for (std::size_t k = 0; k < np; ++k) {
        in.positions.push_back({v[2 * k], v[2 * k + 1]});
        in.fixed.push_back(data.points[k].fixed);
    }
    in.radii.assign(v.begin() + static_cast<std::ptrdiff_t>(2 * np), v.begin() + static_cast<std::ptrdiff_t>(2 * np + ng));
    in.projectedRadius.assign(ng, std::nullopt);
    in.projectedSpline.assign(ng, std::nullopt);
    in.constraintValues.assign(v.begin() + static_cast<std::ptrdiff_t>(2 * np + ng),
                               v.begin() + static_cast<std::ptrdiff_t>(2 * np + ng + nc));
    in.extraValues.assign(v.begin() + static_cast<std::ptrdiff_t>(2 * np + ng + nc), v.end());
    in.derived.assign(ng, {});
    return in;
}

Result<SketchSystem> buildSketchSystem(const SketchSystemInput& in) {
    using R = Result<SketchSystem>;
    const SketchData& data = *in.data;
    const std::size_t np = data.points.size(), ng = data.geometry.size();
    if (in.positions.size() != np || in.fixed.size() != np || in.radii.size() != ng ||
        in.constraintValues.size() != data.constraints.size() || in.extraValues.size() != sketchExtraCount(data)) {
        return R::failure(ErrorCode::InvalidInput, "sketch values do not match the sketch data");
    }
    SketchSystem out;
    out.pinned = in.fixed;
    out.geometryEntity.assign(ng, 0);
    for (const Point2& p : in.positions) out.scale = std::max({out.scale, std::abs(p.x), std::abs(p.y)});

    BoundSketch& bs = out.bs;
    s2::Sketch& s = bs.sketch();
    for (std::size_t k = 0; k < np; ++k) {
        s.add_point(in.positions[k].x, in.positions[k].y);
        if (in.fixed[k]) s.fix_point(static_cast<s2::Id>(k));
        out.pointData[static_cast<s2::Id>(k)] = static_cast<int>(k);
    }

    // Extras: per geometry, then per block.
    std::size_t ix = 0;
    auto extra = [&]() { return in.extraValues.at(ix++); };
    std::vector<double> rho(ng, 0.5), angle(ng, 0.0), scaleOf(ng, 1.0), distance(ng, 0.0);
    std::vector<std::vector<std::pair<double, double>>> tangentValues(ng);
    std::vector<std::array<double, 5>> textValues(ng);  // height, angle, slant, spacing, offset
    for (std::size_t g = 0; g < ng; ++g) {
        const SketchGeometryDef& def = data.geometry[g];
        switch (def.type) {
            case SketchGeometryType::Text:
                for (double& v : textValues[g]) v = extra();
                break;
            case SketchGeometryType::Conic: rho[g] = extra(); break;
            case SketchGeometryType::InterpolatedSpline:
                for (std::size_t t = 0; t < def.tangents.size(); ++t) {
                    const double a = extra();
                    tangentValues[g].push_back({a, extra()});
                }
                break;
            case SketchGeometryType::BlockInstance:
                angle[g] = extra();
                scaleOf[g] = extra();
                break;
            case SketchGeometryType::Derived: distance[g] = extra(); break;
            default: break;
        }
    }
    struct BlockValues {
        std::vector<Point2> points;
        std::vector<double> radii;
    };
    std::vector<BlockValues> blockValues(data.blocks.size());
    for (std::size_t b = 0; b < data.blocks.size(); ++b) {
        for (std::size_t k = 0; k < data.blocks[b].points.size(); ++k) {
            const double x = extra();
            blockValues[b].points.push_back({x, extra()});
        }
        for (std::size_t k = 0; k < data.blocks[b].geometry.size(); ++k) blockValues[b].radii.push_back(extra());
    }
    (void)distance;

    auto checkPoint = [&](int p, const char* what) {
        if (p < 0 || static_cast<std::size_t>(p) >= np) {
            throw std::invalid_argument(std::string(what) + " point " + std::to_string(p) + " does not exist");
        }
        return static_cast<s2::Id>(p);
    };
    auto pos = [&](s2::Id p) { const auto q = s.point(p); return Point2{q.x, q.y}; };

    for (std::size_t g = 0; g < ng; ++g) {
        const SketchGeometryDef& def = data.geometry[g];
        const std::string where = "sketch entity " + std::to_string(g + 1) + " (" + toString(def.type) + ")";
        const bool group = def.type == SketchGeometryType::BlockInstance || def.type == SketchGeometryType::Derived ||
                           def.type == SketchGeometryType::Text;
        if (group && g + 1 >= 2000) return R::failure(ErrorCode::InvalidInput, where + ": groups are limited to the first 1999 entities");
        const int groupBase = static_cast<int>(g + 1) * kSketchGroupBase;
        try {
            SketchEntityId id = 0;
            switch (def.type) {
                case SketchGeometryType::Line: id = bs.addLine(def.start, def.end, def.construction); break;
                case SketchGeometryType::Circle:
                    if (!(in.radii[g] > 0)) return R::failure(ErrorCode::InvalidInput, where + ": radius must be positive, is " + num(in.radii[g]));
                    id = bs.addCircle(def.center, in.radii[g], def.construction);
                    break;
                case SketchGeometryType::Arc:
                    id = bs.addArc(def.center, def.start, def.end, def.projection >= 0 || def.counterClockwise, def.construction);
                    break;
                case SketchGeometryType::Ellipse:
                case SketchGeometryType::EllipticalArc:
                    if (!(in.radii[g] > 0)) return R::failure(ErrorCode::InvalidInput, where + ": minor radius must be positive, is " + num(in.radii[g]));
                    if (def.type == SketchGeometryType::Ellipse) {
                        id = bs.addEllipse(def.center, def.focus, in.radii[g], def.construction);
                    } else {
                        id = bs.addEllipticalArc(def.center, def.focus, in.radii[g], def.start, def.end,
                                                 def.projection >= 0 || def.counterClockwise, def.construction);
                    }
                    break;
                case SketchGeometryType::BSpline: {
                    s2::BSplineData sd;
                    sd.poles = def.poles;
                    sd.degree = def.degree;
                    sd.knots = def.knots;
                    sd.multiplicities = def.multiplicities;
                    sd.weights = def.weights;
                    sd.periodic = def.periodic;
                    if (g < in.projectedSpline.size()) {
                        if (const auto& ps = in.projectedSpline[g]) {
                            sd.degree = ps->degree;
                            sd.knots = ps->knots;
                            sd.multiplicities = ps->multiplicities;
                            sd.weights = ps->weights;
                            sd.periodic = ps->periodic;
                        }
                    }
                    id = bs.addBSpline(sd, def.construction);
                    break;
                }
                case SketchGeometryType::InterpolatedSpline: {
                    if (def.periodic) throw std::invalid_argument("a closed (periodic) spline through points is not supported");
                    if (def.poles.size() < 2) throw std::invalid_argument("needs at least 2 through points");
                    SketchSystem::Interpolation ip;
                    ip.geometry = g;
                    std::vector<Point2> pts;
                    for (int p : def.poles) {
                        ip.through.push_back(checkPoint(p, "through"));
                        pts.push_back(pos(ip.through.back()));
                    }
                    std::vector<std::pair<std::size_t, Point2>> tv;
                    for (std::size_t t = 0; t < def.tangents.size(); ++t) {
                        const SketchTangentDef& td = def.tangents[t];
                        if (td.index < 0 || static_cast<std::size_t>(td.index) >= def.poles.size()) {
                            throw std::invalid_argument("tangent " + std::to_string(t) + ": through point index " +
                                                        std::to_string(td.index) + " does not exist");
                        }
                        const auto [deg, w] = tangentValues[g][t];
                        if (!(w > 0)) throw std::invalid_argument("tangent weight must be positive, is " + num(w));
                        ip.tangents.push_back({static_cast<std::size_t>(td.index), {deg, w}});
                        tv.push_back({static_cast<std::size_t>(td.index), {w * std::cos(deg * kDeg), w * std::sin(deg * kDeg)}});
                    }
                    const Fit fit = fitInterpolation(pts, tv);
                    std::vector<s2::Id> poles;
                    for (int i = 1; i <= fit.curve->NbPoles(); ++i) {
                        const s2::Id q = s.add_point(fit.curve->Pole(i).X(), fit.curve->Pole(i).Y());
                        out.hiddenPoints.insert(q);
                        poles.push_back(q);
                    }
                    id = bs.addBSpline(splineData(*fit.curve, poles), def.construction);
                    ip.entity = id;
                    const s2::Id sid = bs.entity(id).geo.id;
                    for (std::size_t k = 0; k < ip.through.size(); ++k) {
                        ip.throughTags.push_back(s.constrain_spline_through(ip.through[k], sid, fit.params[k]));
                        out.internal.insert(ip.throughTags.back());
                    }
                    for (const auto& [k, dw] : ip.tangents) {
                        ip.tangentTags.push_back(s.constrain_spline_derivative(sid, fit.params[k], dw.first, dw.second));
                        out.internal.insert(ip.tangentTags.back());
                    }
                    out.interpolations.push_back(std::move(ip));
                    break;
                }
                case SketchGeometryType::Conic:
                case SketchGeometryType::Parabola: {
                    const s2::Id a = checkPoint(def.start, "start"), c = checkPoint(def.control, "control"),
                                 b = checkPoint(def.end, "end");
                    s2::BSplineData sd;
                    sd.degree = 2;
                    sd.poles = {a, c, b};
                    sd.knots = {0.0, 1.0};
                    sd.multiplicities = {3, 3};
                    if (def.type == SketchGeometryType::Conic) {
                        if (!(rho[g] > 0 && rho[g] < 1)) throw std::invalid_argument("rho must be in (0, 1), is " + num(rho[g]));
                        sd.weights = {1.0, rho[g] / (1.0 - rho[g]), 1.0};
                    }
                    id = bs.addBSpline(sd, def.construction);
                    break;
                }
                case SketchGeometryType::BlockInstance: {
                    if (def.block < 0 || static_cast<std::size_t>(def.block) >= data.blocks.size()) {
                        throw std::invalid_argument("block " + std::to_string(def.block) + " does not exist");
                    }
                    const s2::Id origin = checkPoint(def.center, "origin");
                    const double sc = scaleOf[g], th = angle[g] * kDeg;
                    if (!(sc > 0)) throw std::invalid_argument("scale must be positive, is " + num(sc));
                    const SketchBlockDef& blk = data.blocks[static_cast<std::size_t>(def.block)];
                    const BlockValues& bv = blockValues[static_cast<std::size_t>(def.block)];
                    const Point2 o = pos(origin);
                    std::vector<s2::Id> pts;
                    std::vector<Point2> off;
                    for (std::size_t j = 0; j < bv.points.size(); ++j) {
                        const Point2 l = bv.points[j];
                        const Point2 d{sc * (std::cos(th) * l.x - std::sin(th) * l.y), sc * (std::sin(th) * l.x + std::cos(th) * l.y)};
                        const s2::Id q = s.add_point(o.x + d.x, o.y + d.y);
                        pts.push_back(q);
                        off.push_back(d);
                        out.groupPoint[groupBase + static_cast<int>(j)] = q;
                        out.pointData[q] = groupBase + static_cast<int>(j);
                    }
                    auto lp = [&](int k, const char* what) {
                        if (k < 0 || static_cast<std::size_t>(k) >= pts.size()) {
                            throw std::invalid_argument("block '" + blk.name + "': " + what + " point " + std::to_string(k) +
                                                        " does not exist");
                        }
                        return static_cast<std::size_t>(k);
                    };
                    // Rigid points: both offsets from the origin, except arc ends (one, see fixAlongX).
                    std::vector<int> rigid(pts.size(), 3);  // bit 1: x, bit 2: y
                    for (const auto& bg : blk.geometry) {
                        if (bg.type == SketchGeometryType::Arc || bg.type == SketchGeometryType::EllipticalArc) {
                            for (int e : {bg.start, bg.end}) {
                                const std::size_t k = lp(e, "arc end");
                                const std::size_t c = lp(bg.center, "centre");
                                Point2 t{-(off[k].y - off[c].y), off[k].x - off[c].x};
                                if (bg.type == SketchGeometryType::EllipticalArc) {
                                    // Tangent of the ellipse at the end: normal of x²/a² + y²/b² in its frame.
                                    const std::size_t f = lp(bg.focus, "focus");
                                    const double ux = off[f].x - off[c].x, uy = off[f].y - off[c].y, fl = std::hypot(ux, uy);
                                    const double b2 = std::pow(sc * blockValues[static_cast<std::size_t>(def.block)].radii[&bg - blk.geometry.data()], 2);
                                    const double a2 = fl * fl + b2;
                                    const Point2 u = fl > 0 ? Point2{ux / fl, uy / fl} : Point2{1, 0};
                                    const double px = off[k].x - off[c].x, py = off[k].y - off[c].y;
                                    const double lu = px * u.x + py * u.y, lv = -px * u.y + py * u.x;
                                    const Point2 n{lu / a2 * u.x - lv / b2 * u.y, lu / a2 * u.y + lv / b2 * u.x};
                                    t = {-n.y, n.x};
                                }
                                rigid[k] = fixAlongX(t) ? 1 : 2;
                            }
                        }
                    }
                    for (std::size_t j = 0; j < pts.size(); ++j) {
                        if (rigid[j] & 1) out.internal.insert(s.constrain_distance_x(origin, pts[j], off[j].x));
                        if (rigid[j] & 2) out.internal.insert(s.constrain_distance_y(origin, pts[j], off[j].y));
                    }
                    for (std::size_t k = 0; k < blk.geometry.size(); ++k) {
                        const SketchGeometryDef& bg = blk.geometry[k];
                        const double r = sc * bv.radii[k];
                        SketchEntityId e = 0;
                        auto P = [&](int i, const char* what) { return pts[lp(i, what)]; };
                        switch (bg.type) {
                            case SketchGeometryType::Line: e = bs.addLine(P(bg.start, "start"), P(bg.end, "end"), bg.construction); break;
                            case SketchGeometryType::Circle:
                                if (!(r > 0)) throw std::invalid_argument("block circle radius must be positive");
                                e = bs.addCircle(P(bg.center, "centre"), r, bg.construction);
                                out.internal.insert(s.constrain_radius(bs.entity(e).circle, r));
                                break;
                            case SketchGeometryType::Arc:
                                e = bs.addArc(P(bg.center, "centre"), P(bg.start, "start"), P(bg.end, "end"), bg.counterClockwise,
                                              bg.construction);
                                break;
                            case SketchGeometryType::Ellipse:
                            case SketchGeometryType::EllipticalArc:
                                if (!(r > 0)) throw std::invalid_argument("block ellipse minor radius must be positive");
                                if (bg.type == SketchGeometryType::Ellipse) {
                                    e = bs.addEllipse(P(bg.center, "centre"), P(bg.focus, "focus"), r, bg.construction);
                                } else {
                                    e = bs.addEllipticalArc(P(bg.center, "centre"), P(bg.focus, "focus"), r, P(bg.start, "start"),
                                                            P(bg.end, "end"), bg.counterClockwise, bg.construction);
                                }
                                out.internal.insert(s.constrain_minor_radius(bs.entity(e).geo, r));
                                break;
                            case SketchGeometryType::BSpline: {
                                s2::BSplineData sd;
                                for (int q : bg.poles) sd.poles.push_back(P(q, "pole"));
                                sd.degree = bg.degree;
                                sd.knots = bg.knots;
                                sd.multiplicities = bg.multiplicities;
                                sd.weights = bg.weights;
                                sd.periodic = bg.periodic;
                                e = bs.addBSpline(sd, bg.construction);
                                break;
                            }
                            default:
                                throw std::invalid_argument("block '" + blk.name + "' curve " + std::to_string(k + 1) + ": type " +
                                                            toString(bg.type) + " is not supported in a block");
                        }
                        const auto gid = static_cast<SketchEntityId>(groupBase + static_cast<int>(k) + 1);
                        out.groupEntity[gid] = e;
                        out.dataEntity[e] = gid;
                    }
                    break;
                }
                case SketchGeometryType::Text: {
                    SketchSystem::Text t;
                    t.geometry = g;
                    const auto& te = textValues[g];
                    t.spec.text = def.text;
                    t.spec.height = te[0];
                    t.spec.angleDegrees = te[1];
                    t.spec.slantDegrees = te[2];
                    t.spec.spacing = te[3];
                    t.spec.curveOffset = te[4];
                    const auto ah = textAlignHFromString(def.alignH);
                    const auto av = textAlignVFromString(def.alignV);
                    if (!ah) throw std::invalid_argument("unknown horizontal alignment '" + def.alignH + "' (left, center, right)");
                    if (!av) throw std::invalid_argument("unknown vertical alignment '" + def.alignV + "' (bottom, middle, top)");
                    t.spec.alignH = *ah;
                    t.spec.alignV = *av;
                    if (def.text.empty()) throw std::invalid_argument("the text is empty");
                    if (!(t.spec.height > 0.0)) throw std::invalid_argument("the height must be positive, is " + num(t.spec.height));
                    if (!(t.spec.spacing > 0.0)) throw std::invalid_argument("the character spacing factor must be positive, is " + num(t.spec.spacing));
                    t.font = def.font;
                    t.construction = def.construction;
                    if (def.base >= 1) {
                        if (static_cast<std::size_t>(def.base) > g || out.geometryEntity[static_cast<std::size_t>(def.base) - 1] == 0) {
                            throw std::invalid_argument("the base curve (entity " + std::to_string(def.base) +
                                                        ") must be a plain curve defined before the text");
                        }
                        t.baseEntity = out.geometryEntity[static_cast<std::size_t>(def.base) - 1];
                    } else {
                        t.anchor = checkPoint(def.center, "anchor");
                    }
                    out.texts.push_back(std::move(t));
                    break;
                }
                case SketchGeometryType::Derived: {
                    if (g >= in.derived.size()) throw std::invalid_argument("derived curves were not resolved");
                    int pointNo = 0;
                    const auto& curves = in.derived[g];
                    for (std::size_t k = 0; k < curves.size(); ++k) {
                        const PinnedCurve pc = addPinnedCurve(bs, curves[k], def.construction, out.internal);
                        for (s2::Id q : pc.points) {
                            out.groupPoint[groupBase + pointNo] = q;
                            out.pointData[q] = groupBase + pointNo;
                            ++pointNo;
                        }
                        const auto gid = static_cast<SketchEntityId>(groupBase + static_cast<int>(k) + 1);
                        out.groupEntity[gid] = pc.entity;
                        out.dataEntity[pc.entity] = gid;
                    }
                    break;
                }
            }
            if (id != 0) {
                out.geometryEntity[g] = id;
                out.dataEntity[id] = static_cast<SketchEntityId>(g + 1);
            }
        } catch (const std::exception& e) {
            return R::failure(ErrorCode::InvalidInput, where + ": " + e.what());
        }
    }
    for (std::size_t g = 0; g < ng && g < in.projectedRadius.size(); ++g) {
        if (!in.projectedRadius[g] || out.geometryEntity[g] == 0) continue;
        const auto& e = bs.entity(out.geometryEntity[g]);
        out.internal.insert(e.kind == BoundSketch::EntityKind::Circle ? s.constrain_radius(e.circle, *in.projectedRadius[g])
                                                                      : s.constrain_minor_radius(e.geo, *in.projectedRadius[g]));
    }

    using SC = SketchConstraintType;
    using K = BoundSketch::EntityKind;
    for (std::size_t k = 0; k < data.constraints.size(); ++k) {
        const SketchConstraintDef& c = data.constraints[k];
        const double v = in.constraintValues[k];
        const std::string where = "sketch constraint " + std::to_string(k + 1) + " (" + toString(c.type) + ")";
        auto ent = [&](int e) -> const BoundSketch::Entity& { return out.entity(e); };
        auto geo = [&](int e) { return ent(e).geo; };
        auto pt = [&](int p) { return out.point(p); };
        auto lineOf = [&](int e) {
            if (ent(e).kind != K::Line) throw std::invalid_argument("entity " + std::to_string(e) + " is not a line");
            return ent(e).line;
        };
        auto circular = [&](int e) {
            if (ent(e).kind != K::Circle && ent(e).kind != K::Arc) {
                throw std::invalid_argument("entity " + std::to_string(e) + " is not a circle or an arc");
            }
            return ent(e).geo;
        };
        auto positive = [&](const char* what, bool allowZero = false) {
            if (c.driven) return;
            if (!(v > 0) && !(allowZero && v == 0)) throw std::invalid_argument(std::string(what) + " must be positive, is " + num(v));
        };
        int tag = 0;
        try {
            switch (c.type) {
                case SC::Coincident: tag = s.constrain_coincident(pt(c.a), pt(c.b)); break;
                case SC::Horizontal: tag = s.constrain_horizontal(pt(c.a), pt(c.b)); break;
                case SC::Vertical: tag = s.constrain_vertical(pt(c.a), pt(c.b)); break;
                case SC::Distance:
                    positive("distance");
                    tag = s.constrain_distance(pt(c.a), pt(c.b), v);
                    break;
                case SC::DistanceX: tag = s.constrain_distance_x(pt(c.a), pt(c.b), v); break;
                case SC::DistanceY: tag = s.constrain_distance_y(pt(c.a), pt(c.b), v); break;
                case SC::PointCurveDistance:
                    positive("distance", true);
                    tag = s.constrain_point_curve_distance(pt(c.a), geo(c.b), v);
                    break;
                case SC::Radius:
                    positive("radius");
                    tag = s.constrain_radius_of(circular(c.a), v);
                    break;
                case SC::Diameter:
                    positive("diameter");
                    tag = s.constrain_diameter(circular(c.a), v);
                    break;
                case SC::ArcLength:
                    positive("arc length");
                    if (ent(c.a).kind != K::Arc) throw std::invalid_argument("entity " + std::to_string(c.a) + " is not an arc");
                    tag = s.constrain_arc_length(ent(c.a).arc, v);
                    break;
                case SC::MajorRadius:
                    positive("major radius");
                    tag = s.constrain_major_radius(geo(c.a), v);
                    break;
                case SC::MinorRadius:
                    positive("minor radius");
                    tag = s.constrain_minor_radius(geo(c.a), v);
                    break;
                case SC::Parallel: tag = s.constrain_parallel(lineOf(c.a), lineOf(c.b)); break;
                case SC::Perpendicular: tag = s.constrain_perpendicular(lineOf(c.a), lineOf(c.b)); break;
                case SC::EqualLength: tag = s.constrain_equal_length(lineOf(c.a), lineOf(c.b)); break;
                case SC::Angle: tag = s.constrain_angle(lineOf(c.a), lineOf(c.b), v); break;
                case SC::PointOnLine: tag = s.constrain_point_on_line(pt(c.a), lineOf(c.b)); break;
                case SC::PointOnCircle: tag = s.constrain_point_on(pt(c.a), circular(c.b)); break;
                case SC::EqualRadius: tag = s.constrain_equal(circular(c.a), circular(c.b)); break;
                case SC::Symmetric: tag = s.constrain_symmetric(pt(c.a), pt(c.b), lineOf(c.c)); break;
                case SC::Tangent: tag = s.constrain_tangent(geo(c.a), geo(c.b)); break;
                case SC::Equal: tag = s.constrain_equal(geo(c.a), geo(c.b)); break;
                case SC::Concentric: tag = s.constrain_concentric(geo(c.a), geo(c.b)); break;
                case SC::Midpoint: tag = s.constrain_midpoint(pt(c.a), geo(c.b)); break;
                case SC::PointOn: tag = s.constrain_point_on(pt(c.a), geo(c.b)); break;
                case SC::Fix: tag = s.constrain_fix(pt(c.a)); break;
                case SC::SymmetricPoint: tag = s.constrain_symmetric_point(pt(c.a), pt(c.b), pt(c.c)); break;
                case SC::Rotation: tag = s.constrain_rotation(pt(c.a), pt(c.b), pt(c.c), v); break;
                case SC::OffsetDistance: {
                    int master = 0;
                    if (c.c >= 1) {
                        if (static_cast<std::size_t>(c.c) > out.tags.size()) {
                            throw std::invalid_argument("offset dimension " + std::to_string(c.c) + " is not an earlier constraint");
                        }
                        master = out.tags[static_cast<std::size_t>(c.c) - 1];
                    } else {
                        positive("offset distance");
                    }
                    tag = s.constrain_offset_distance(geo(c.a), geo(c.b), v, master);
                    break;
                }
                case SC::EqualMinorRadius: tag = s.constrain_equal_minor_radius(geo(c.a), geo(c.b)); break;
                case SC::Collinear: tag = s.constrain_collinear(lineOf(c.a), lineOf(c.b)); break;
                case SC::CurveLength:
                    positive("curve length");
                    tag = s.constrain_curve_length(geo(c.a), v);
                    break;
                case SC::AxisAngle:
                    if (c.b != -1 && c.b != 0 && c.b != 1) throw std::invalid_argument("axis must be 0 (X) or 1 (Y), is " + std::to_string(c.b));
                    tag = s.constrain_axis_angle(lineOf(c.a), c.b == 1 ? 1 : 0, v);
                    break;
                case SC::QuadrantDistance:
                    tag = s.constrain_quadrant_distance(pt(c.a), circular(c.b), c.c < 0 ? 0 : c.c, v);
                    break;
                case SC::EqualCurvature: tag = s.constrain_equal_curvature(geo(c.a), geo(c.b)); break;
                case SC::CurvatureContinuous: tag = s.constrain_curvature_continuous(geo(c.a), geo(c.b)); break;
            }
            if (c.driven) {
                if (!s2::is_dimension(s.constraint(tag).kind)) {
                    throw std::invalid_argument("only a dimension can be a reference (driven) constraint");
                }
                s.set_driving(tag, false);
            }
        } catch (const std::exception& e) {
            return R::failure(ErrorCode::InvalidInput, where + ": " + e.what());
        }
        out.tags.push_back(tag);
    }
    return out;
}

sketch2d::Report solveSketchSystem(SketchSystem& sys) {
    s2::Sketch& s = sys.bs.sketch();
    s2::Report report = s.solve();
    for (int pass = 0; pass < 4 && report.converged && !sys.interpolations.empty(); ++pass) {
        bool changed = false;
        for (auto& ip : sys.interpolations) {
            std::vector<Point2> pts;
            for (s2::Id p : ip.through) pts.push_back({s.point(p).x, s.point(p).y});
            std::vector<double> params{0.0};
            for (std::size_t i = 1; i < pts.size(); ++i) params.push_back(params.back() + std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y));
            double drift = 0.0;
            for (std::size_t i = 0; i < params.size(); ++i) {
                drift = std::max(drift, std::abs(params[i] - s.constraint(ip.throughTags[i]).value));
            }
            if (drift <= 1e-10 * std::max(1.0, params.back())) continue;
            changed = true;
            std::vector<std::pair<std::size_t, Point2>> tv;
            for (const auto& [k, dw] : ip.tangents) {
                tv.push_back({k, {dw.second * std::cos(dw.first * kDeg), dw.second * std::sin(dw.first * kDeg)}});
            }
            const Fit fit = fitInterpolation(pts, tv);
            const auto& ent = sys.bs.entity(ip.entity);
            std::vector<s2::Id> poles = s.bspline(ent.geo.id).poles;
            if (static_cast<int>(poles.size()) != fit.curve->NbPoles()) throw std::logic_error("interpolation changed its number of poles");
            for (int i = 1; i <= fit.curve->NbPoles(); ++i) s.set_point(poles[i - 1], fit.curve->Pole(i).X(), fit.curve->Pole(i).Y());
            sys.bs.setBSpline(ip.entity, splineData(*fit.curve, poles));
            for (std::size_t i = 0; i < ip.throughTags.size(); ++i) s.set_constraint_value(ip.throughTags[i], fit.params[i]);
            for (std::size_t t = 0; t < ip.tangentTags.size(); ++t) s.set_constraint_value(ip.tangentTags[t], fit.params[ip.tangents[t].first]);
        }
        if (!changed) break;
        report = s.solve();
    }
    return report;
}

Result<std::vector<SketchCurve>> sketchTextCurves(const SketchSystem& sys, double tolerance) {
    std::vector<SketchCurve> out;
    for (const SketchSystem::Text& t : sys.texts) {
        const std::string where = "sketch entity " + std::to_string(t.geometry + 1) + " (text)";
        auto font = findTextFont(t.font);
        if (!font) return Result<std::vector<SketchCurve>>::failure(font.error().code, where + ": " + font.error().message);
        TextSpec spec = t.spec;
        const auto& sk = sys.bs.sketch();
        if (t.baseEntity != 0) {
            auto base = sys.bs.curve(t.baseEntity, tolerance);
            if (!base) return Result<std::vector<SketchCurve>>::failure(base.error().code, where + ": " + base.error().message);
            spec.curve = base.value().geometry;
        } else {
            const auto p = sk.point(t.anchor);
            spec.anchor = {p.x, p.y};
        }
        auto shape = buildText(*font.value(), spec);
        if (!shape) return Result<std::vector<SketchCurve>>::failure(shape.error().code, where + ": " + shape.error().message);
        const int groupBase = static_cast<int>(t.geometry + 1) * kSketchGroupBase;
        for (std::size_t k = 0; k < shape.value().curves.size(); ++k) {
            SketchCurve c;
            c.id = static_cast<SketchEntityId>(groupBase + static_cast<int>(k) + 1);
            c.geometry = shape.value().curves[k];
            c.construction = t.construction;
            out.push_back(std::move(c));
        }
    }
    return out;
}

Result<std::vector<SketchCurve>> sketchSystemCurves(const SketchSystem& sys, double tolerance) {
    auto curves = sys.bs.curves(tolerance);
    if (!curves) return curves.error();
    std::vector<SketchCurve> out;
    for (SketchCurve c : curves.value()) {
        auto it = sys.dataEntity.find(c.id);
        if (it == sys.dataEntity.end()) continue;  // entity created by an editing tool, not in the data
        c.id = it->second;
        out.push_back(std::move(c));
    }
    auto text = sketchTextCurves(sys, tolerance);
    if (!text) return text.error();
    for (SketchCurve& c : text.value()) out.push_back(std::move(c));
    return out;
}

}  // namespace bendcore::modeling
