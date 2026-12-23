// Models of the generators: every part is a part document (sketches and features), the subassembly
// is edited as a stand-alone document and written back (ASSEMBLY_DOCUMENT.md, section 17), the parts
// are joined by mates, chain links are chain patterns.

#include "internal.hpp"

#include <bendcore/assembly_v2/fasteners.hpp>
#include <bendcore/assembly_v2/keys.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRep_Tool.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <set>

namespace bendcore::assembly_v2::generators {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

using detail::kPi;
namespace m = modeling;

// Errors of the model building, caught at the public boundary.
struct Failed {
    Error error;
};

template <class T>
T take(Result<T> r) {
    if (!r) throw Failed{r.error()};
    return std::move(r).value();
}
void check(const Status& s) {
    if (!s) throw Failed{s.error()};
}

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.17g", std::abs(v) < 1e-12 ? 0.0 : v);
    return buf;
}

// ---------------------------------------------------------------- part documents

struct Point { double u, v; };

class Outline {
public:
    int point(Point p) { return builder.point(num(p.u), num(p.v), true); }
    // Closed polyline; consecutive equal points are merged.
    void polygon(std::vector<Point> points) {
        std::vector<Point> p;
        for (const Point& q : points)
            if (p.empty() || std::hypot(q.u - p.back().u, q.v - p.back().v) > 1e-9) p.push_back(q);
        std::vector<int> ids;
        for (const Point& q : p) ids.push_back(point(q));
        for (std::size_t i = 0; i < ids.size(); ++i) builder.line(ids[i], ids[(i + 1) % ids.size()]);
    }
    void circle(Point c, double r) { builder.circle(point(c), num(r)); }
    // Stadium along u or v: two half circles of radius r around c1 and c2 joined by tangents.
    void stadium(Point c1, Point c2, double r) {
        const double l = std::hypot(c2.u - c1.u, c2.v - c1.v);
        const Point d{(c2.u - c1.u) / l, (c2.v - c1.v) / l}, n{-d.v, d.u};
        const int a = point({c1.u - n.u * r, c1.v - n.v * r}), b = point({c2.u - n.u * r, c2.v - n.v * r});
        const int c = point({c2.u + n.u * r, c2.v + n.v * r}), e = point({c1.u + n.u * r, c1.v + n.v * r});
        builder.line(a, b);
        builder.arc(point(c2), b, c, true);
        builder.line(c, e);
        builder.arc(point(c1), e, a, true);
    }
    m::SketchBuilder builder;
};

class PartMaker {
public:
    PartMaker() : part_(m::partRegistry()) {}

    // Sketch on a base plane ("XY", "XZ", "YZ") moved by `offset` along its normal.
    std::string sketch(const Outline& outline, const std::string& plane, double offset = 0.0, bool open = false) {
        m::FeatureSpec s;
        s.type = "Sketch";
        s.options = {{"plane", plane}};
        if (open) s.options["contour"] = "open";
        s.parameters = {{"offset", num(offset)}};
        s.sketch = outline.builder.build();
        return take(part_.addFeature(std::move(s)));
    }
    void revolve(const std::string& sketchId) {
        m::FeatureSpec f;
        f.type = "Revolve";
        f.options = {{"axis", "Z"}, {"extent", "full"}, {"mode", "boss"}};
        f.links = {{"sketch", sketchId}};
        take(part_.addFeature(std::move(f)));
    }
    void extrude(const std::string& sketchId, double distance, bool cut = false) {
        m::FeatureSpec f;
        f.type = "Extrude";
        f.options = {{"mode", cut ? "cut" : "boss"}, {"extent", "blind"}};
        f.parameters = {{"distance", num(distance)}};
        f.links = {{"sketch", sketchId}};
        take(part_.addFeature(std::move(f)));
    }
    void sweep(const std::string& profile, const std::string& path) {
        m::FeatureSpec f;
        f.type = "Sweep";
        f.options = {{"mode", "newBody"}, {"path", "sketch"}, {"orientation", "binormal"}, {"binormal", "Z"}};
        f.links = {{"sketch", profile}, {"pathSketch", path}};
        take(part_.addFeature(std::move(f)));
    }
    void spring(double wire, double mean, double pitch, double turns) {
        m::FeatureSpec f;
        f.type = "Spring";
        f.options = {{"mode", "newBody"}, {"definition", "pitchTurns"}, {"axis", "Z"}};
        f.parameters = {{"wireDiameter", num(wire)}, {"meanDiameter", num(mean)}, {"pitch", num(pitch)}, {"turns", num(turns)}};
        take(part_.addFeature(std::move(f)));
    }

    PartData finish(const std::string& what) {
        const m::RebuildReport report = part_.rebuild();
        if (!report.failed.empty()) {
            std::string why;
            const auto info = part_.feature(report.failed.front());
            if (info)
                for (const std::string& s : info.value().messages) why += why.empty() ? s : "; " + s;
            throw Failed{{ErrorCode::OperationFailed, "the generator part '" + what + "' does not build: " + why}};
        }
        PartData data = take(partDataFromDocument(static_cast<const m::PartDocument&>(part_)));
        data.document = std::make_shared<const std::string>(take(part_.toJson()));
        return data;
    }

private:
    m::PartDocument part_;
};

// ---------------------------------------------------------------- element selection

using Selector = std::function<std::optional<ElementRef>(const Definition&)>;

bool sameAxis(const gp_Ax1& a, const Vec3& point, const Vec3& dir) {
    const Vec3 d(a.Direction().X(), a.Direction().Y(), a.Direction().Z());
    const Vec3 w = Vec3(a.Location().X(), a.Location().Y(), a.Location().Z()) - point;
    return d.cross(dir).norm() < 1e-7 && w.cross(dir).norm() < 1e-6;
}

Selector cylinder(double radius, Vec3 point, Vec3 dir) {
    return [=](const Definition& def) -> std::optional<ElementRef> {
        const auto& faces = def.topology->faces();
        for (std::uint32_t i = 0; i < faces.size(); ++i) {
            const BRepAdaptor_Surface s(faces[i].face);
            if (s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - radius) < 1e-6 &&
                sameAxis(s.Cylinder().Axis(), point, dir))
                return ElementRef::face(i);
        }
        return std::nullopt;
    };
}

// Planar face with the outward normal n on the plane n·x = offset.
Selector plane(Vec3 n, double offset) {
    return [=](const Definition& def) -> std::optional<ElementRef> {
        const auto& faces = def.topology->faces();
        for (std::uint32_t i = 0; i < faces.size(); ++i) {
            const TopoDS_Face& f = faces[i].face;
            const BRepAdaptor_Surface s(f);
            if (s.GetType() != GeomAbs_Plane) continue;
            gp_Dir d = s.Plane().Axis().Direction();
            if (!s.Plane().Position().Direct()) d.Reverse();
            if (f.Orientation() == TopAbs_REVERSED) d.Reverse();
            const gp_Pnt o = s.Plane().Location();
            if (n.dot(Vec3(d.X(), d.Y(), d.Z())) > 1 - 1e-7 && std::abs(n.dot(Vec3(o.X(), o.Y(), o.Z())) - offset) < 1e-6)
                return ElementRef::face(i);
        }
        return std::nullopt;
    };
}

Selector circle(double radius, Vec3 center) {
    return [=](const Definition& def) -> std::optional<ElementRef> {
        const auto& edges = def.topology->edges();
        for (std::uint32_t i = 0; i < edges.size(); ++i) {
            if (BRep_Tool::Degenerated(edges[i].edge)) continue;
            const BRepAdaptor_Curve c(edges[i].edge);
            if (c.GetType() != GeomAbs_Circle || std::abs(c.Circle().Radius() - radius) > 1e-6) continue;
            const gp_Pnt p = c.Circle().Location();
            if ((Vec3(p.X(), p.Y(), p.Z()) - center).norm() < 1e-6) return ElementRef::edge(i);
        }
        return std::nullopt;
    };
}

Selector named(std::string name) {
    return [name](const Definition&) -> std::optional<ElementRef> { return ElementRef::named(ElementKind::Face, name); };
}

// ---------------------------------------------------------------- plan

struct PartPlan {
    std::string role;        // name of the component in the subassembly
    std::string definition;  // parts with the same key share a definition
    std::function<PartData()> build;
    PartProperties properties;
    Transform placement;
    bool fixed = false;
};

struct Side {
    std::string role;
    Selector element;
    EntityUse use = EntityUse::Auto;
};

struct MatePlan {
    MateType type;
    Side a, b;
    double value = 0.0;
    bool lockRotation = false;
};

struct PatternPlan {
    std::string seed;
    std::vector<CurveSegment> curve;
    int count = 0;
    double offset = 0.0;
};

struct Plan {
    std::vector<PartPlan> parts;
    std::vector<MatePlan> mates;
    std::vector<PatternPlan> patterns;
};

PartProperties properties(const std::string& name, const std::string& material = "Сталь", double density = 7850) {
    PartProperties p;
    p.name = name;
    p.material = material;
    p.density = density;
    return p;
}

Transform translation(double x, double y, double z) { return Transform::fromTranslation(Vec3(x, y, z)); }
Transform aboutZ(double angle, const Vec3& t) { return Transform::fromAxisAngle(Vec3::UnitZ(), angle, t); }

// ---- shaft

Plan shaftPlan(const detail::Shaft& s) {
    Plan plan;
    auto build = [s]() {
        std::vector<Point> p{{0, 0}};
        const double c = s.chamfer;
        double z = 0.0;
        for (std::size_t i = 0; i < s.steps.size(); ++i) {
            const double r = s.steps[i].d / 2, end = z + s.steps[i].length;
            if (i == 0) {
                p.push_back({r - c, 0});
                p.push_back({r, c});
            } else {
                p.push_back({r, z});
            }
            for (const detail::ShaftGroove& g : s.grooves) {
                if (g.x < z || g.x >= end) continue;
                p.push_back({r, g.x});
                p.push_back({r - g.depth, g.x});
                p.push_back({r - g.depth, g.x + g.width});
                p.push_back({r, g.x + g.width});
            }
            if (i + 1 == s.steps.size()) {
                p.push_back({r, end - c});
                p.push_back({r - c, end});
            } else {
                p.push_back({r, end});
            }
            z = end;
        }
        p.push_back({0, z});
        PartMaker maker;
        Outline profile;
        profile.polygon(p);
        maker.revolve(maker.sketch(profile, "XZ"));
        for (const detail::ShaftKeyway& k : s.keyways) {
            // Keyway on the +X side: sketch on the plane of its floor, cut outwards. YZ: u = y, v = z.
            Outline slot;
            slot.stadium({0, k.x + k.b / 2}, {0, k.x + k.length - k.b / 2}, k.b / 2);
            maker.extrude(maker.sketch(slot, "YZ", s.diameterAt(k.x + k.length / 2) / 2 - k.t1), k.t1 + 1.0, true);
        }
        return maker.finish("Вал");
    };
    plan.parts.push_back({"Вал", "shaft", build, properties("Вал", "Сталь 45"), Transform::identity(), true});
    for (std::size_t i = 0; i < s.keyways.size(); ++i) {
        const detail::ShaftKeyway k = s.keyways[i];
        const double radius = s.diameterAt(k.x + k.length / 2) / 2, floor = radius - k.t1;
        fasteners::KeySpec spec;
        spec.b = k.b;
        spec.h = k.h;
        spec.l = k.length;
        const fasteners::Key key = take(fasteners::makeKey(spec));
        // Key frame: length X, width Y, height Z; in the shaft: length +Z, height +X.
        Mat3 r;
        r.col(0) = Vec3(0, 0, 1);
        r.col(1) = Vec3(0, -1, 0);
        r.col(2) = Vec3(1, 0, 0);
        const std::string role = "Шпонка " + std::to_string(i + 1);
        plan.parts.push_back({role, "key" + std::to_string(i + 1), [key]() { return fasteners::toPartData(key); },
                              fasteners::toPartProperties(key), {Vec3(floor, 0, k.x + k.length / 2), Quat(r)}, false});
        plan.mates.push_back({MateType::Coincident, {"Вал", plane(Vec3::UnitX(), floor)}, {role, named("Key:Bottom")}});
        plan.mates.push_back({MateType::Concentric,
                              {"Вал", cylinder(k.b / 2, Vec3(0, 0, k.x + k.b / 2), Vec3::UnitX())},
                              {role, named("Key:End1")}, 0.0, true});
    }
    return plan;
}

// ---- belt drive

// Pulley along +Z from z = 0 to the width, pitch diameter d, grooves every e from f.
PartData pulley(const detail::VBelt& v, double d, double angle, double bore) {
    const detail::BeltSection& s = *v.section;
    const double t = std::tan(angle * kPi / 360.0), outer = d / 2 + s.grooveB, bottom = d / 2 - s.grooveH, width = v.width();
    std::vector<Point> p{{bore / 2, 0}, {outer, 0}};
    for (int i = 0; i < v.belts; ++i) {
        const double z = s.f + i * s.e;
        p.push_back({outer, z - (s.bp / 2 + s.grooveB * t)});
        p.push_back({bottom, z - (s.bp / 2 - s.grooveH * t)});
        p.push_back({bottom, z + (s.bp / 2 - s.grooveH * t)});
        p.push_back({outer, z + (s.bp / 2 + s.grooveB * t)});
    }
    p.push_back({outer, width});
    p.push_back({bore / 2, width});
    PartMaker maker;
    Outline profile;
    profile.polygon(p);
    maker.revolve(maker.sketch(profile, "XZ"));
    return maker.finish("Шкив");
}

// Open belt loop around pulleys of pitch radii r1 (at the origin) and r2, in the plane z = 0. The
// part frame is turned by -g about Z (sin g = (r2 - r1) / a), so that the upper span is parallel to X
// and the profile stands on the plane x = 0 at the start of the path.
double beltAngle(const detail::VBelt& v) { return std::asin((v.d2 - v.d1) / 2 / v.a); }

Point beltSecondCentre(const detail::VBelt& v) {
    const double g = beltAngle(v);
    return {v.a * std::cos(g), -v.a * std::sin(g)};
}

PartData belt(const detail::VBelt& v) {
    const detail::BeltSection& s = *v.section;
    const double r1 = v.d1 / 2, r2 = v.d2 / 2, g = beltAngle(v);
    const double t = std::tan(std::min(v.angle1, v.angle2) * kPi / 360.0);
    const double up = s.pitchToTop, down = s.height - s.pitchToTop;
    PartMaker maker;
    // Profile on YZ (u = y, v = z): outward is +u.
    Outline profile;
    profile.polygon({{r1 + up, -(s.bp / 2 + up * t)},
                     {r1 + up, s.bp / 2 + up * t},
                     {r1 - down, s.bp / 2 - down * t},
                     {r1 - down, -(s.bp / 2 - down * t)}});
    const std::string section = maker.sketch(profile, "YZ");
    Outline path;
    const Point c = beltSecondCentre(v);
    auto on = [](Point centre, double r, double angle) { return Point{centre.u + r * std::cos(angle), centre.v + r * std::sin(angle)}; };
    const double low = 3 * kPi / 2 - 2 * g;  // lower tangent points of both pulleys
    const int top1 = path.point({0, r1}), c1 = path.point({0, 0}), c2 = path.point(c);
    const int low1 = path.point(on({0, 0}, r1, low)), low2 = path.point(on(c, r2, low));
    const int top2 = path.point(on(c, r2, kPi / 2));
    path.builder.arc(c1, top1, low1, true);
    path.builder.line(low1, low2);
    path.builder.arc(c2, low2, top2, true);
    path.builder.line(top2, top1);
    const std::string loop = maker.sketch(path, "XY", 0.0, true);
    maker.sweep(section, loop);
    return maker.finish("Ремень");
}

Plan vbeltPlan(const detail::VBelt& v) {
    Plan plan;
    const detail::BeltSection& s = *v.section;
    const std::string designation = std::string("Ремень ") + s.name + "-" + detail::formatNumber(v.length) + " ГОСТ 1284.1-89";
    auto pulleyPart = [&](const std::string& role, const std::string& key, double d, double angle, double bore, double x, bool fixed) {
        plan.parts.push_back({role, key, [v, d, angle, bore]() { return pulley(v, d, angle, bore); },
                              properties("Шкив " + detail::formatNumber(d), "Чугун СЧ20", 7100), translation(x, 0, 0), fixed});
    };
    pulleyPart("Шкив 1", "pulley1", v.d1, v.angle1, v.bore1, 0, true);
    pulleyPart("Шкив 2", "pulley2", v.d2, v.angle2, v.bore2, v.a, false);
    plan.mates.push_back({MateType::Coincident, {"Шкив 1", plane(-Vec3::UnitZ(), 0)}, {"Шкив 2", plane(-Vec3::UnitZ(), 0)}});
    plan.mates.push_back({MateType::Distance, {"Шкив 1", circle(v.bore1 / 2, Vec3::Zero()), EntityUse::Point},
                          {"Шкив 2", circle(v.bore2 / 2, Vec3::Zero()), EntityUse::Point}, v.a});
    const double inner = s.height - s.pitchToTop;
    for (int i = 0; i < v.belts; ++i) {
        const std::string role = "Ремень " + std::to_string(i + 1);
        const double z = s.f + i * s.e;
        plan.parts.push_back({role, "belt", [v]() { return belt(v); }, properties(designation, "Резина", 1250),
                              aboutZ(beltAngle(v), Vec3(0, 0, z)), false});
        plan.mates.push_back({MateType::Concentric, {"Шкив 1", cylinder(v.bore1 / 2, Vec3::Zero(), Vec3::UnitZ())},
                              {role, cylinder(v.d1 / 2 - inner, Vec3::Zero(), Vec3::UnitZ())}});
        plan.mates.push_back({MateType::Concentric, {"Шкив 2", cylinder(v.bore2 / 2, Vec3::Zero(), Vec3::UnitZ())},
                              {role, cylinder(v.d2 / 2 - inner, Vec3(beltSecondCentre(v).u, beltSecondCentre(v).v, 0), Vec3::UnitZ())}});
        const double t = std::tan(std::min(v.angle1, v.angle2) * kPi / 360.0);
        const double half = s.bp / 2 - inner * t;  // half width of the inner face of the belt
        plan.mates.push_back({MateType::Distance, {"Шкив 1", plane(-Vec3::UnitZ(), 0)},
                              {role, circle(v.d1 / 2 - inner, Vec3(0, 0, -half)), EntityUse::Point}, half - z});  // along the normal -Z
    }
    return plan;
}

// ---- chain drive

PartData sprocket(const detail::ChainSize& c, int z, double seatRadius, double bore) {
    const double outer = c.pitch * (0.5 + 1.0 / std::tan(kPi / z)) / 2;
    const double r = 0.5025 * c.roller + 0.05;
    const double opening = std::min(std::asin(std::min(1.35 * r / outer, 1.0)), 0.8 * kPi / z);
    const double thickness = 0.93 * c.innerWidth - 0.15;
    Outline o;
    std::vector<int> first, last;
    for (int i = 0; i < z; ++i) {
        const double a = 2 * kPi * i / z;
        const Point radial{std::cos(a), std::sin(a)}, side{-std::sin(a), std::cos(a)};
        auto at = [&](double x, double y) { return Point{x * radial.u + y * side.u, x * radial.v + y * side.v}; };
        const int tip1 = o.point(at(outer * std::cos(opening), -outer * std::sin(opening)));
        const int seat1 = o.point(at(seatRadius, -r)), seat2 = o.point(at(seatRadius, r));
        const int centre = o.point(at(seatRadius, 0));
        const int tip2 = o.point(at(outer * std::cos(opening), outer * std::sin(opening)));
        o.builder.line(tip1, seat1);
        o.builder.arc(centre, seat1, seat2, false);
        o.builder.line(seat2, tip2);
        first.push_back(tip1);
        last.push_back(tip2);
    }
    for (int i = 0; i < z; ++i) o.builder.line(last[static_cast<std::size_t>(i)], first[static_cast<std::size_t>((i + 1) % z)]);
    o.circle({0, 0}, bore / 2);
    PartMaker maker;
    maker.extrude(maker.sketch(o, "XY", -thickness / 2), thickness);
    return maker.finish("Звёздочка");
}

// Chain link centred at the origin, joints at x = ±t/2, width along Z.
PartData chainLink(const detail::ChainSize& c, bool inner) {
    const double t = c.pitch, b = c.innerWidth / 2, s = c.plate;
    PartMaker maker;
    auto plate = [&](double z0) {
        Outline o;
        o.stadium({-t / 2, 0}, {t / 2, 0}, c.plateHeight / 2);
        if (inner) {
            o.circle({-t / 2, 0}, c.pin / 2);
            o.circle({t / 2, 0}, c.pin / 2);
        }
        maker.extrude(maker.sketch(o, "XY", z0), s);
    };
    if (inner) {
        plate(-b - s);
        for (const double x : {-t / 2, t / 2}) {
            Outline o;
            o.circle({x, 0}, c.roller / 2);
            o.circle({x, 0}, c.pin / 2);
            maker.extrude(maker.sketch(o, "XY", -b), 2 * b);
        }
        plate(b);
    } else {
        plate(-b - 2 * s);
        for (const double x : {-t / 2, t / 2}) {
            Outline o;
            o.circle({x, 0}, c.pin / 2);
            maker.extrude(maker.sketch(o, "XY", -b - 2 * s), 2 * b + 4 * s);
        }
        plate(b + s);
    }
    return maker.finish(inner ? "Внутреннее звено" : "Наружное звено");
}

Plan chainPlan(const detail::Chain& d) {
    Plan plan;
    const detail::ChainSize c = *d.size;
    const double t = c.pitch, r1 = d.z1 * t / (2 * kPi), r2 = d.z2 * t / (2 * kPi);
    // Center distance of the model: the loop around circles of circumference z·t is exactly X·t long.
    auto length = [&](double a) {
        const double g = std::asin((r2 - r1) / a);
        return 2 * a * std::cos(g) + kPi * (r1 + r2) + 2 * g * (r2 - r1);
    };
    double lo = std::abs(r2 - r1) + 1e-6, hi = d.links * t;
    for (int i = 0; i < 100; ++i) {
        const double mid = 0.5 * (lo + hi);
        (length(mid) > d.links * t ? hi : lo) = mid;
    }
    const double a = lo, g = std::asin((r2 - r1) / a), half = t / 2;

    const Vec3 c2(a, 0, 0);
    auto at = [](double r, double angle) { return Vec3(r * std::cos(angle), r * std::sin(angle), 0); };
    const double start1 = kPi / 2 + g, sweep1 = kPi - 2 * g, start2 = -kPi / 2 - g, sweep2 = kPi + 2 * g;
    const Vec3 z = Vec3::UnitZ();
    std::vector<CurveSegment> curve = {
        CurveSegment::arc(Vec3::Zero(), z, at(r1, start1), sweep1),
        CurveSegment::line(at(r1, start1 + sweep1), c2 + at(r2, start2)),
        CurveSegment::arc(c2, z, c2 + at(r2, start2), sweep2),
        CurveSegment::line(c2 + at(r2, start2 + sweep2), at(r1, start1)),
    };
    // Radius of the joints of a link whose centre runs on the circle r (tangent direction).
    auto joint = [&](double r) { return r * std::cos(half / r) + half * std::sin(half / r); };
    const double arc2Start = r1 * sweep1 + a * std::cos(g);
    const double firstJoint2 = std::ceil(arc2Start / t - 1e-9) * t;
    const double angle2 = start2 + (firstJoint2 - arc2Start) / r2;

    auto sprocketPart = [&](const std::string& role, const std::string& key, int teeth, double seat, double bore,
                            const Transform& pose, bool fixed) {
        plan.parts.push_back({role, key, [c, teeth, seat, bore]() { return sprocket(c, teeth, seat, bore); },
                              properties("Звёздочка z=" + std::to_string(teeth), "Сталь 45"), pose, fixed});
    };
    sprocketPart("Звёздочка 1", "sprocket1", d.z1, joint(r1), d.bore1, aboutZ(start1, Vec3::Zero()), true);
    sprocketPart("Звёздочка 2", "sprocket2", d.z2, joint(r2), d.bore2, aboutZ(angle2, c2), false);
    const double face = (0.93 * c.innerWidth - 0.15) / 2;
    plan.mates.push_back({MateType::Coincident, {"Звёздочка 1", plane(-z, face)}, {"Звёздочка 2", plane(-z, face)}});
    plan.mates.push_back({MateType::Distance,
                          {"Звёздочка 1", circle(d.bore1 / 2, Vec3(0, 0, -face)), EntityUse::Point},
                          {"Звёздочка 2", circle(d.bore2 / 2, Vec3(0, 0, -face)), EntityUse::Point}, a});
    // Seeds of the chain patterns: the first inner and the first outer link on the arc of sprocket 1.
    auto linkPose = [&](double s) {
        const double angle = start1 + s / r1;
        return aboutZ(angle + kPi / 2, at(r1, angle));
    };
    plan.parts.push_back({"Звено внутреннее", "inner", [c]() { return chainLink(c, true); },
                          properties(std::string("Звено внутреннее ") + c.designation), linkPose(half), true});
    plan.parts.push_back({"Звено наружное", "outer", [c]() { return chainLink(c, false); },
                          properties(std::string("Звено наружное ") + c.designation), linkPose(3 * half), true});
    plan.patterns.push_back({"Звено внутреннее", curve, d.links / 2, half});
    plan.patterns.push_back({"Звено наружное", curve, d.links / 2, 3 * half});
    return plan;
}

// ---- spring

PartData washerRing(double outer, double inner, double thickness) {
    PartMaker maker;
    Outline o;
    o.circle({0, 0}, outer / 2);
    if (inner > 0) o.circle({0, 0}, inner / 2);
    maker.extrude(maker.sketch(o, "XY"), thickness);
    return maker.finish("Шайба опорная");
}

Plan springPlan(const detail::Spring& s, double thickness) {
    Plan plan;
    const double pitch = (s.modelLength - s.wire) / s.coils;
    plan.parts.push_back({"Пружина", "spring",
                          [s, pitch]() {
                              PartMaker maker;
                              maker.spring(s.wire, s.mean, pitch, s.coils);
                              return maker.finish("Пружина");
                          },
                          properties("Пружина " + detail::formatNumber(s.wire) + "×" + detail::formatNumber(s.mean), "Сталь 65Г"),
                          translation(0, 0, s.wire / 2), true});
    const double outer = s.mean + s.wire + 2, inner = std::max(0.0, s.mean - s.wire - 2);
    auto ring = [outer, inner, thickness]() { return washerRing(outer, inner, thickness); };
    plan.parts.push_back({"Шайба нижняя", "washer", ring, properties("Шайба опорная"), translation(0, 0, -thickness), true});
    plan.parts.push_back({"Шайба верхняя", "washer", ring, properties("Шайба опорная"), translation(0, 0, s.modelLength), false});
    plan.mates.push_back({MateType::Distance, {"Шайба нижняя", plane(Vec3::UnitZ(), thickness)},
                          {"Шайба верхняя", plane(-Vec3::UnitZ(), 0)}, s.modelLength});
    plan.mates.push_back({MateType::Concentric, {"Шайба нижняя", cylinder(outer / 2, Vec3::Zero(), Vec3::UnitZ())},
                          {"Шайба верхняя", cylinder(outer / 2, Vec3::Zero(), Vec3::UnitZ())}, 0.0, true});
    return plan;
}

// ---- bolted joint

PartData clampedPlate(double width, double hole, double thickness) {
    PartMaker maker;
    Outline o;
    const double h = width / 2;
    o.polygon({{-h, -h}, {h, -h}, {h, h}, {-h, h}});
    o.circle({0, 0}, hole / 2);
    maker.extrude(maker.sketch(o, "XY"), thickness);
    return maker.finish("Деталь соединения");
}

Plan boltPlan(const detail::BoltJoint& j) {
    namespace f = fasteners;
    Plan plan;
    for (int i = 1; i <= 2; ++i) {
        const double thickness = i == 1 ? j.t1 : j.t2, z = i == 1 ? 0.0 : j.t1;
        plan.parts.push_back({"Деталь " + std::to_string(i), "plate" + std::to_string(i),
                              [j, thickness]() { return clampedPlate(j.plateSize, j.hole, thickness); },
                              properties("Деталь соединения " + std::to_string(i)), translation(0, 0, z), i == 1});
    }
    f::FastenerSpec bolt;
    bolt.standard = j.gost ? f::FastenerStandard::Gost7798 : f::FastenerStandard::Iso4014;
    if (!j.gost && j.length <= 2 * j.d + 6) bolt.standard = f::FastenerStandard::Iso4017;
    bolt.size = j.d;
    bolt.length = j.length;
    bolt.strengthClass = j.strengthClass;
    f::FastenerSpec nut;
    nut.standard = j.gost ? f::FastenerStandard::Gost5915 : f::FastenerStandard::Iso4032;
    nut.size = j.d;
    f::FastenerSpec washer;
    washer.standard = j.gost ? f::FastenerStandard::Gost11371 : f::FastenerStandard::Iso7089;
    washer.size = j.d;
    auto fastener = [&](const std::string& role, const std::string& key, const f::FastenerSpec& spec, const Transform& pose) {
        const f::Fastener made = take(f::makeFastener(spec));
        plan.parts.push_back({role, key, [made]() { return f::toPartData(made); }, f::toPartProperties(made), pose, false});
    };
    const double top = j.t1 + j.t2;
    const Quat flip(Eigen::AngleAxisd(kPi, Vec3::UnitX()));
    fastener("Болт", "bolt", bolt, translation(0, 0, top + j.washer));
    fastener("Шайба под головкой", "washer", washer, translation(0, 0, top));
    fastener("Шайба под гайкой", "washer", washer, {Vec3::Zero(), flip});
    fastener("Гайка", "nut", nut, {Vec3(0, 0, -j.washer), flip});

    const Selector hole1 = cylinder(j.hole / 2, Vec3::Zero(), Vec3::UnitZ());
    const Side plate1{"Деталь 1", hole1};
    plan.mates.push_back({MateType::Coincident, {"Деталь 1", plane(Vec3::UnitZ(), j.t1)}, {"Деталь 2", plane(-Vec3::UnitZ(), 0)}});
    plan.mates.push_back({MateType::Concentric, plate1, {"Деталь 2", hole1}, 0.0, true});
    plan.mates.push_back({MateType::Coincident, {"Деталь 2", plane(Vec3::UnitZ(), j.t2)}, {"Шайба под головкой", named("Fastener:Bearing")}});
    plan.mates.push_back({MateType::Coincident, {"Шайба под головкой", named("Fastener:Top")}, {"Болт", named("Fastener:Bearing")}});
    plan.mates.push_back({MateType::Coincident, {"Деталь 1", plane(-Vec3::UnitZ(), 0)}, {"Шайба под гайкой", named("Fastener:Bearing")}});
    plan.mates.push_back({MateType::Coincident, {"Шайба под гайкой", named("Fastener:Top")}, {"Гайка", named("Fastener:Bearing")}});
    plan.mates.push_back({MateType::Concentric, plate1, {"Шайба под головкой", named("Fastener:Bore")}, 0.0, true});
    plan.mates.push_back({MateType::Concentric, plate1, {"Болт", named("Fastener:Shank")}, 0.0, true});
    plan.mates.push_back({MateType::Concentric, plate1, {"Шайба под гайкой", named("Fastener:Bore")}, 0.0, true});
    plan.mates.push_back({MateType::Concentric, plate1, {"Гайка", named("Fastener:Bore")}, 0.0, true});
    return plan;
}

Plan planFor(GeneratorKind kind, const detail::Params& p) {
    switch (kind) {
        case GeneratorKind::Shaft: return shaftPlan(detail::calculateShaft(p).shaft);
        case GeneratorKind::VBelt: return vbeltPlan(detail::calculateVBelt(p).drive);
        case GeneratorKind::Chain: return chainPlan(detail::calculateChain(p).drive);
        case GeneratorKind::Spring: return springPlan(detail::calculateSpring(p).spring, p.positive("washer"));
        case GeneratorKind::BoltedJoint: return boltPlan(detail::calculateBolt(p).joint);
    }
    throw detail::InputError("unknown generator");
}

// ---------------------------------------------------------------- applying a plan

// Parts that already exist get their new geometry in this document (the edited subassembly document
// writes back the composition only), then the composition is edited as a stand-alone document.
void rebuildParts(AssemblyDocument& document, DefinitionId subassembly, Plan& plan) {
    std::map<std::string, DefinitionId> existing;
    for (const Occurrence& o : document.definition(subassembly).occurrences) existing.emplace(o.name, o.definition);
    std::set<std::string> done;
    for (PartPlan& p : plan.parts) {
        const auto old = existing.find(p.role);
        if (old == existing.end() || !done.insert(p.definition).second) continue;
        take(document.replacePartGeometry(old->second, p.build()));
        check(document.setProperties(old->second, p.properties));
    }
}

void apply(AssemblyDocument& document, DefinitionId subassembly, Plan& plan) {
    rebuildParts(document, subassembly, plan);
    AssemblyDocument sub = take(document.subassemblyDocument(subassembly));
    std::vector<MateId> mates;
    for (const DocumentMate& mate : sub.mates()) mates.push_back(mate.id);
    for (const MateId id : mates) check(sub.removeMate(id));
    std::vector<PatternId> patterns;
    for (const ComponentPattern& p : sub.patterns()) patterns.push_back(p.id);
    for (const PatternId id : patterns) check(sub.removePattern(id));

    std::set<std::string> wanted;
    for (const PartPlan& p : plan.parts) wanted.insert(p.role);
    std::map<std::string, OccurrenceId> existing;
    std::vector<OccurrenceId> obsolete;
    for (const Occurrence& o : sub.definition(sub.root()).occurrences) {
        if (wanted.count(o.name) && !existing.count(o.name)) existing[o.name] = o.id;
        else obsolete.push_back(o.id);
    }
    for (const OccurrenceId id : obsolete) check(sub.removeOccurrence(id));

    std::map<std::string, DefinitionId> definitions;
    std::map<std::string, OccurrenceId> ids;
    for (const PartPlan& p : plan.parts) {
        const auto old = existing.find(p.role);
        if (old != existing.end()) definitions.emplace(p.definition, sub.findOccurrence(old->second)->definition);
    }
    for (PartPlan& p : plan.parts) {
        if (!definitions.count(p.definition)) definitions[p.definition] = take(sub.addPart(p.definition, p.build(), p.properties));
        const DefinitionId def = definitions[p.definition];
        OccurrenceId occurrence = 0;
        const auto old = existing.find(p.role);
        if (old != existing.end()) {
            occurrence = old->second;
            if (sub.findOccurrence(occurrence)->definition != def) take(sub.replaceOccurrenceDefinition(occurrence, def));
            check(sub.setFixed(occurrence, false));
            check(sub.setPlacement(occurrence, p.placement));
        } else {
            occurrence = take(sub.addOccurrence(def, p.placement, p.role));
        }
        if (p.fixed) check(sub.setFixed(occurrence, true));
        ids[p.role] = occurrence;
    }
    auto reference = [&](const Side& side) {
        const Occurrence* o = sub.findOccurrence(ids.at(side.role));
        const auto element = side.element(sub.definition(o->definition));
        if (!element) throw Failed{{ErrorCode::OperationFailed, "the generator part '" + side.role + "' has no element for its mate"}};
        GeometryRef r;
        r.path = {o->id};
        r.element = *element;
        r.use = side.use;
        return r;
    };
    for (const MatePlan& plan2 : plan.mates) {
        MateSpec spec;
        spec.type = plan2.type;
        spec.a = reference(plan2.a);
        spec.b = reference(plan2.b);
        spec.value = plan2.value;
        spec.lockRotation = plan2.lockRotation;
        take(sub.addMate(std::move(spec)));
    }
    for (const PatternPlan& p : plan.patterns) {
        ChainPatternSpec spec;
        spec.seed = ids.at(p.seed);
        spec.curve.segments = p.curve;
        spec.curve.normal = Vec3::UnitZ();
        spec.count = p.count;
        spec.offset = p.offset;
        take(sub.addChainPattern(spec));
    }
    take(document.commitSubassembly(subassembly, sub));
}

template <class F>
auto guarded(AssemblyDocument& document, F&& body) -> Result<decltype(body())> {
    AssemblyDocument backup = document;
    try {
        return body();
    } catch (const detail::InputError& e) {
        document = std::move(backup);
        return Error{ErrorCode::InvalidInput, e.message};
    } catch (const Failed& e) {
        document = std::move(backup);
        return e.error;
    }
}

std::optional<GeneratorRecord> recordOf(const AssemblyDocument& document, GeneratorId id) {
    for (const GeneratorRecord& g : document.generators())
        if (g.id == id) return g;
    return std::nullopt;
}

}  // namespace

Result<GeneratorId> createGenerator(AssemblyDocument& document, GeneratorKind kind, const std::string& paramsJson,
                                    const std::string& name) {
    return guarded(document, [&]() -> GeneratorId {
        const detail::Params params(kind, paramsJson);
        Plan plan = planFor(kind, params);
        std::string title = name;
        if (title.empty()) {
            std::size_t n = 1;
            for (const GeneratorRecord& g : document.generators())
                if (g.kind == toString(kind)) ++n;
            title = kindTitle(kind, true) + " " + std::to_string(n);
        }
        const DefinitionId def = take(document.addSubassembly(title));
        const OccurrenceId occurrence = take(document.addOccurrence(def, Transform::identity(), title));
        check(document.setFixed(occurrence, true));
        apply(document, def, plan);
        return take(document.setGenerator({0, toString(kind), title, occurrence, params.canonical()}));
    });
}

Status updateGenerator(AssemblyDocument& document, GeneratorId id, const std::string& paramsJson) {
    auto done = guarded(document, [&]() -> bool {
        std::optional<GeneratorRecord> record = recordOf(document, id);
        if (!record) throw detail::InputError("unknown generator " + std::to_string(id));
        const auto kind = kindFromString(record->kind);
        if (!kind) throw detail::InputError("unknown generator kind '" + record->kind + "'");
        const detail::Params params(*kind, paramsJson);
        Plan plan = planFor(*kind, params);
        const Occurrence* o = document.findOccurrence(record->occurrence);
        if (document.definition(o->definition).kind != DefinitionKind::Assembly)
            throw detail::InputError("the generator component is not a subassembly any more");
        apply(document, o->definition, plan);
        record->params = params.canonical();
        take(document.setGenerator(*record));
        return true;
    });
    if (!done) return done.error();
    return std::monostate{};
}

Result<Report> generatorReport(const AssemblyDocument& document, GeneratorId id) {
    const auto record = recordOf(document, id);
    if (!record) return Error{ErrorCode::InvalidInput, "unknown generator " + std::to_string(id)};
    const auto kind = kindFromString(record->kind);
    if (!kind) return Error{ErrorCode::InvalidInput, "unknown generator kind '" + record->kind + "'"};
    return calculate(*kind, record->params);
}

}  // namespace bendcore::assembly_v2::generators
