// Models of the generators: every part is a part document (sketches and features), the subassembly
// is edited as a stand-alone document and written back (ASSEMBLY_DOCUMENT.md, section 17), the parts
// are joined by mates, chain links are chain patterns.

#include "internal.hpp"
#include "ownership.hpp"

#include <bendcore/assembly_v2/fasteners.hpp>
#include <bendcore/assembly_v2/standard_parts.hpp>
#include <bendcore/assembly_v2/keys.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <bendcore/kernel/brep_io.hpp>

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepFill.hxx>
#include <Geom2d_Line.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepLib.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <NCollection_List.hxx>
#include <TopExp_Explorer.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRep_Tool.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <array>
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

std::string base64(const std::string& data) {
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        unsigned v = 0;
        const std::size_t n = std::min<std::size_t>(3, data.size() - i);
        for (std::size_t k = 0; k < 3; ++k) v = (v << 8) | (k < n ? static_cast<unsigned char>(data[i + k]) : 0u);
        for (std::size_t k = 0; k < 4; ++k) out += k <= n ? table[(v >> (18 - 6 * k)) & 63] : '=';
    }
    return out;
}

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
    // Helix about +Z from the point (radius, 0, 0): `pitch` per turn, `turns` turns.
    std::string helix(double radius, double pitch, int turns, bool right) {
        m::FeatureSpec f;
        f.type = "Helix";
        f.options = {{"definition", "pitchTurns"}, {"hand", right ? "right" : "left"}, {"axis", "Z"}};
        f.parameters = {{"radius", num(radius)}, {"pitch", num(pitch)}, {"turns", std::to_string(turns)}, {"startAngle", "0"}};
        return take(part_.addFeature(std::move(f)));
    }
    // Screw motion of the profile along a helix: the section keeps its orientation about the axis of the helix.
    void sweepAlongHelix(const std::string& profile, const std::string& helixId) {
        m::FeatureSpec f;
        f.type = "Sweep";
        f.options = {{"mode", "boss"}, {"path", "curve"}, {"orientation", "binormal"}, {"binormal", "axis"}};
        f.links = {{"sketch", profile}, {"pathCurve", helixId}};
        take(part_.addFeature(std::move(f)));
    }
    void gearTeeth(int teeth, double module, double shift, double helixDeg, bool right, double offset, double width, double angleDeg) {
        m::FeatureSpec f;
        f.type = "GearTeeth";
        f.options = {{"mode", "boss"}, {"axis", "Z"}, {"hand", right ? "right" : "left"}};
        f.parameters = {{"module", num(module)}, {"teeth", num(teeth)}, {"shift", num(shift)}, {"width", num(width)},
                        {"helix", num(helixDeg)}, {"offset", num(offset)}, {"angle", num(angleDeg)}, {"chamfer", "0"}};
        take(part_.addFeature(std::move(f)));
    }
    void importBody(const TopoDS_Shape& solid, const std::string& name) {
        m::FeatureSpec f;
        f.type = "ImportBody";
        f.options = {{"format", "brep"}, {"data", base64(take(kernel::writeBrepText(kernel::Shape(solid))))}, {"name", name}};
        take(part_.addFeature(std::move(f)));
    }
    void revolveCut(const std::string& sketchId) {
        m::FeatureSpec f;
        f.type = "Revolve";
        f.options = {{"axis", "Z"}, {"extent", "full"}, {"mode", "cut"}};
        f.links = {{"sketch", sketchId}};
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
    bool internal = false;  // Gear: the wheel turns the same way as the pinion about its own axis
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

// ---- wheels: hub and keyway

// Keyway on the +X side of the bore through the length z0..z1 (the hub depth t2 above the bore).
void cutKeyway(PartMaker& maker, const detail::Hub& hub, double bore, double z0, double z1) {
    if (!hub.keyway()) return;
    const double x = bore / 2 + hub.keyT2, w = hub.keyB / 2;
    Outline slot;
    slot.polygon({{0, -w}, {x, -w}, {x, w}, {0, w}});
    maker.extrude(maker.sketch(slot, "XY", z0 - 1), z1 - z0 + 2, true);
}

// ---- belt drive

// Pulley along +Z from z = 0 to the width, pitch diameter d, grooves every e from f.
PartData pulley(const detail::VBelt& v, double d, double angle, double bore, const detail::Hub& hub) {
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
    if (hub.length > 0) {
        p.push_back({hub.diameter / 2, width});
        p.push_back({hub.diameter / 2, width + hub.length});
        p.push_back({bore / 2, width + hub.length});
    } else {
        p.push_back({bore / 2, width});
    }
    PartMaker maker;
    Outline profile;
    profile.polygon(p);
    maker.revolve(maker.sketch(profile, "XZ"));
    cutKeyway(maker, hub, bore, 0, width + hub.length);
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

// Support washers behind the back face (-Z) of a wheel with the bore of the wheel: the wheel keeps one
// rotation about its axis (defined with the gear pairs below).
void addSupported(Plan& plan, const std::string& supportRole, double hole, const Transform& supportPose,
                  const Side& face, const Side& axis);
constexpr double kSupport = 5.0;  // thickness of a support washer

// `legacy`: the mates of the plan before format v35 (the pulleys held by a distance mate), used to
// recognize what an older record owns.
Plan vbeltPlan(const detail::VBelt& v, bool legacy) {
    Plan plan;
    const detail::BeltSection& s = *v.section;
    const std::string designation = std::string("Ремень ") + s.name + "-" + detail::formatNumber(v.length) + " ГОСТ 1284.1-89";
    auto pulleyPart = [&](const std::string& role, const std::string& key, double d, double angle, double bore,
                          const detail::Hub& hub, double x, bool fixed) {
        plan.parts.push_back({role, key, [v, d, angle, bore, hub]() { return pulley(v, d, angle, bore, hub); },
                              properties("Шкив " + detail::formatNumber(d), "Чугун СЧ20", 7100), translation(x, 0, 0), fixed});
    };
    pulleyPart("Шкив 1", "pulley1", v.d1, v.angle1, v.bore1, v.hub1, 0, legacy);
    pulleyPart("Шкив 2", "pulley2", v.d2, v.angle2, v.bore2, v.hub2, v.a, false);
    const Side axis1{"Шкив 1", cylinder(v.bore1 / 2, Vec3::Zero(), Vec3::UnitZ())};
    const Side axis2{"Шкив 2", cylinder(v.bore2 / 2, Vec3::Zero(), Vec3::UnitZ())};
    if (legacy) {
        plan.mates.push_back({MateType::Coincident, {"Шкив 1", plane(-Vec3::UnitZ(), 0)}, {"Шкив 2", plane(-Vec3::UnitZ(), 0)}});
        plan.mates.push_back({MateType::Distance, {"Шкив 1", circle(v.bore1 / 2, Vec3::Zero()), EntityUse::Point},
                              {"Шкив 2", circle(v.bore2 / 2, Vec3::Zero()), EntityUse::Point}, v.a});
    } else {
        // The supports fix the line of centres; the belt couples the rotations (open drive: same sense).
        addSupported(plan, "Опора 1", v.bore1, translation(0, 0, -kSupport), {"Шкив 1", plane(-Vec3::UnitZ(), 0)}, axis1);
        addSupported(plan, "Опора 2", v.bore2, translation(v.a, 0, -kSupport), {"Шкив 2", plane(-Vec3::UnitZ(), 0)}, axis2);
        plan.mates.push_back({MateType::Gear, axis1, axis2, v.d2 / v.d1, false, true});
    }
    const double inner = s.height - s.pitchToTop;
    for (int i = 0; i < v.belts; ++i) {
        const std::string role = "Ремень " + std::to_string(i + 1);
        const double z = s.f + i * s.e;
        plan.parts.push_back({role, "belt", [v]() { return belt(v); }, properties(designation, "Резина", 1250),
                              aboutZ(beltAngle(v), Vec3(0, 0, z)), false});
        plan.mates.push_back({MateType::Concentric, axis1, {role, cylinder(v.d1 / 2 - inner, Vec3::Zero(), Vec3::UnitZ())}});
        plan.mates.push_back({MateType::Concentric, axis2,
                              {role, cylinder(v.d2 / 2 - inner, Vec3(beltSecondCentre(v).u, beltSecondCentre(v).v, 0), Vec3::UnitZ())}});
        const double t = std::tan(std::min(v.angle1, v.angle2) * kPi / 360.0);
        const double half = s.bp / 2 - inner * t;  // half width of the inner face of the belt
        plan.mates.push_back({MateType::Distance, {"Шкив 1", plane(-Vec3::UnitZ(), 0)},
                              {role, circle(v.d1 / 2 - inner, Vec3(0, 0, -half)), EntityUse::Point}, half - z});  // along the normal -Z
    }
    return plan;
}

// ---- chain drive

// Tooth profile after GOST 591 (from memory): the space of radius r = 0.5025 d1 + 0.05 centred on the
// pitch circle, seat angle alpha = 55 - 60 / z on each side, flank arcs of radius r1 = 0.8 d1 + r over
// beta = 18 - 56 / z, then the tangent line to the outer circle (the head arc r2 of the standard is
// replaced by it).
PartData sprocket(const detail::ChainSize& c, int z, double bore, const detail::Hub& hub) {
    const double R = c.pitch / std::sin(kPi / z) / 2;           // pitch circle
    const double Ra = c.pitch * (0.5 + 1.0 / std::tan(kPi / z)) / 2;  // outer circle
    const double r = 0.5025 * c.roller + 0.05, r1 = 0.8 * c.roller + r;
    const double alpha = (55.0 - 60.0 / z) * kPi / 180, beta = (18.0 - 56.0 / z) * kPi / 180;
    const double thickness = 0.93 * c.innerWidth - 0.15;
    // Seat frame: (radial, side). `s` = +1 for the side of increasing angle, -1 for the other.
    struct Flank { Point p, centre, q, tip; bool line; };
    auto flank = [&](double s) {
        Flank f;
        f.p = {R - r * std::cos(alpha), s * r * std::sin(alpha)};
        f.centre = {R + (r1 - r) * std::cos(alpha), -s * (r1 - r) * std::sin(alpha)};
        auto on = [&](double t) { return Point{f.centre.u - r1 * std::cos(t), f.centre.v + s * r1 * std::sin(t)}; };
        f.q = on(alpha + beta);
        f.line = std::hypot(f.q.u, f.q.v) < Ra;
        if (f.line) {
            const Point d{std::sin(alpha + beta), s * std::cos(alpha + beta)};
            const double b = f.q.u * d.u + f.q.v * d.v, c2 = f.q.u * f.q.u + f.q.v * f.q.v - Ra * Ra;
            const double lambda = -b + std::sqrt(b * b - c2);
            f.tip = {f.q.u + lambda * d.u, f.q.v + lambda * d.v};
        } else {
            double lo = alpha, hi = alpha + beta;  // the flank arc itself reaches the outer circle
            for (int i = 0; i < 80; ++i) {
                const double mid = 0.5 * (lo + hi);
                (std::hypot(on(mid).u, on(mid).v) < Ra ? lo : hi) = mid;
            }
            f.q = f.tip = on(lo);
        }
        if (std::abs(std::atan2(f.tip.v, f.tip.u)) >= kPi / z - 1e-4)
            throw Failed{{ErrorCode::OperationFailed, "the sprocket teeth are pointed: the profile does not close"}};
        return f;
    };
    const Flank minus = flank(-1), plus = flank(1);
    Outline o;
    std::vector<int> first, last;
    const int origin = o.point({0, 0});
    for (int i = 0; i < z; ++i) {
        const double a = 2 * kPi * i / z, ca = std::cos(a), sa = std::sin(a);
        auto at = [&](Point p) { return o.point({p.u * ca - p.v * sa, p.u * sa + p.v * ca}); };
        const int tipM = at(minus.tip), pM = at(minus.p), pP = at(plus.p), tipP = at(plus.tip);
        const int qM = minus.line ? at(minus.q) : tipM, qP = plus.line ? at(plus.q) : tipP;
        if (minus.line) o.builder.line(tipM, qM);
        o.builder.arc(at(minus.centre), qM, pM, false);
        o.builder.arc(at({R, 0}), pM, pP, false);
        o.builder.arc(at(plus.centre), pP, qP, false);
        if (plus.line) o.builder.line(qP, tipP);
        first.push_back(tipM);
        last.push_back(tipP);
    }
    for (int i = 0; i < z; ++i)
        o.builder.arc(origin, last[static_cast<std::size_t>(i)], first[static_cast<std::size_t>((i + 1) % z)], true);
    o.circle({0, 0}, bore / 2);
    PartMaker maker;
    maker.extrude(maker.sketch(o, "XY", -thickness / 2), thickness);
    if (hub.length > 0) {
        Outline boss;
        boss.circle({0, 0}, hub.diameter / 2);
        boss.circle({0, 0}, bore / 2);
        maker.extrude(maker.sketch(boss, "XY", thickness / 2), hub.length);
    }
    cutKeyway(maker, hub, bore, -thickness / 2, thickness / 2 + hub.length);
    return maker.finish("Звёздочка");
}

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

Plan chainPlan(const detail::Chain& d, bool legacy) {
    Plan plan;
    const detail::ChainSize c = *d.size;
    const double t = c.pitch, a = d.modelA, half = t / 2;
    const double R1 = t / std::sin(kPi / d.z1) / 2, R2 = t / std::sin(kPi / d.z2) / 2;
    const Vec3 c2(a, 0, 0), z = Vec3::UnitZ();
    auto at = [](double r, double angle) { return Vec3(r * std::cos(angle), r * std::sin(angle), 0); };
    // Joints of the pitch polygon: the seats of sprocket 1, the lower span, the seats of sprocket 2,
    // the upper span. Every side is one pitch long.
    std::vector<Vec3> joints;
    for (int i = 0; i <= d.k1; ++i) joints.push_back(at(R1, d.theta1 + 2 * kPi * i / d.z1));
    const Vec3 lower1 = joints.back(), lower2 = c2 + at(R2, -d.theta2);
    for (int i = 1; i < d.span; ++i) joints.push_back(lower1 + (lower2 - lower1) * (static_cast<double>(i) / d.span));
    for (int i = 0; i <= d.k2; ++i) joints.push_back(c2 + at(R2, -d.theta2 + 2 * kPi * i / d.z2));
    const Vec3 upper2 = joints.back(), upper1 = joints.front();
    for (int i = 1; i < d.span; ++i) joints.push_back(upper2 + (upper1 - upper2) * (static_cast<double>(i) / d.span));
    std::vector<CurveSegment> curve;
    for (std::size_t i = 0; i < joints.size(); ++i) curve.push_back(CurveSegment::line(joints[i], joints[(i + 1) % joints.size()]));

    auto sprocketPart = [&](const std::string& role, const std::string& key, int teeth, double bore, const detail::Hub& hub,
                            const Transform& pose, bool fixed) {
        plan.parts.push_back({role, key, [c, teeth, bore, hub]() { return sprocket(c, teeth, bore, hub); },
                              properties("Звёздочка z=" + std::to_string(teeth), "Сталь 45"), pose, fixed});
    };
    sprocketPart("Звёздочка 1", "sprocket1", d.z1, d.bore1, d.hub1, aboutZ(d.theta1, Vec3::Zero()), legacy);
    sprocketPart("Звёздочка 2", "sprocket2", d.z2, d.bore2, d.hub2, aboutZ(-d.theta2, c2), false);
    const double face = (0.93 * c.innerWidth - 0.15) / 2;
    const Side axis1{"Звёздочка 1", cylinder(d.bore1 / 2, Vec3::Zero(), z)};
    const Side axis2{"Звёздочка 2", cylinder(d.bore2 / 2, Vec3::Zero(), z)};
    if (legacy) {
        plan.mates.push_back({MateType::Coincident, {"Звёздочка 1", plane(-z, face)}, {"Звёздочка 2", plane(-z, face)}});
        plan.mates.push_back({MateType::Distance,
                              {"Звёздочка 1", circle(d.bore1 / 2, Vec3(0, 0, -face)), EntityUse::Point},
                              {"Звёздочка 2", circle(d.bore2 / 2, Vec3(0, 0, -face)), EntityUse::Point}, a});
    } else {
        // The chain itself is not joined by mates: the drive is the transmission mate between the sprockets.
        addSupported(plan, "Опора 1", d.bore1, translation(0, 0, -face - kSupport), {"Звёздочка 1", plane(-z, face)}, axis1);
        addSupported(plan, "Опора 2", d.bore2, translation(a, 0, -face - kSupport), {"Звёздочка 2", plane(-z, face)}, axis2);
        plan.mates.push_back({MateType::Gear, axis1, axis2, static_cast<double>(d.z2) / d.z1, false, true});
    }
    // Seeds of the chain patterns: the first inner and the first outer link of the polygon.
    auto linkPose = [&](int side) {
        const Vec3 p = joints[static_cast<std::size_t>(side)], q = joints[static_cast<std::size_t>(side + 1)];
        return aboutZ(std::atan2((q - p).y(), (q - p).x()), 0.5 * (p + q));
    };
    plan.parts.push_back({"Звено внутреннее", "inner", [c]() { return chainLink(c, true); },
                          properties(std::string("Звено внутреннее ") + c.designation), linkPose(0), true});
    plan.parts.push_back({"Звено наружное", "outer", [c]() { return chainLink(c, false); },
                          properties(std::string("Звено наружное ") + c.designation), linkPose(1), true});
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
    // Geometry of the library compression spring (GOST 13765, closed ground ends) from z = 0 to L.
    const fasteners::StandardPart made =
        take(fasteners::makeCompressionSpring(s.wire, s.mean, s.coils, s.support, s.modelLength));
    plan.parts.push_back({"Пружина", "spring", [made]() { return fasteners::toPartData(made); },
                          fasteners::toPartProperties(made), Transform{Vec3::Zero(), Quat::Identity()}, true});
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

// ---- toothed gear pairs
// Every gear turns on a fixed support washer behind its back face (concentric + coincident: one rotation
// left); the pair is coupled by the gear mate, so the drive keeps one degree of freedom.

PartData supportRing(double hole) { return washerRing(hole + 12, hole, kSupport); }

// Cylindrical gear: a blank with the bore, teeth cut by the feature GearTeeth. The blank carries the tip
// diameter (GOST 16532 with the shortening coefficient), the rack profile carries everything else.
struct GearBlank {
    double module, shift, helix /*rad*/, width, tip, bore, start /*z of the start face*/, angle /*rad*/;
    int teeth;
    bool right;
};

PartData cylindricalGear(const GearBlank& g, const std::string& title) {
    PartMaker maker;
    // The rim is built directly (a swept profile needs no boolean), then bored; the tips are trimmed
    // only when the shortening coefficient makes the tip diameter smaller than that of the rack.
    maker.gearTeeth(g.teeth, g.module, g.shift, g.helix * 180 / kPi, g.right, g.start, g.width, g.angle * 180 / kPi);
    Outline bore;
    bore.circle({0, 0}, g.bore / 2);
    maker.extrude(maker.sketch(bore, "XY", g.start), g.width, true);
    const double rackTip = g.teeth * g.module / std::cos(g.helix) + 2 * (1 + g.shift) * g.module;
    if (rackTip - g.tip > 1e-6) {
        Outline ring;
        const double z0 = g.start - 1, z1 = g.start + g.width + 1;
        ring.polygon({{g.tip / 2, z0}, {rackTip / 2 + 1, z0}, {rackTip / 2 + 1, z1}, {g.tip / 2, z1}});
        maker.revolveCut(maker.sketch(ring, "XZ"));
    }
    return maker.finish(title);
}

void addSupported(Plan& plan, const std::string& supportRole, double hole, const Transform& supportPose,
                  const Side& face, const Side& axis) {
    plan.parts.push_back({supportRole, "support" + detail::formatNumber(hole), [hole]() { return supportRing(hole); },
                          properties("Опора " + detail::formatNumber(hole)), supportPose, true});
    plan.mates.push_back({MateType::Coincident, {supportRole, plane(Vec3::UnitZ(), kSupport)}, face});
    plan.mates.push_back({MateType::Concentric, {supportRole, cylinder(hole / 2, Vec3::Zero(), Vec3::UnitZ())}, axis});
}

Plan spurPlan(const detail::SpurPair& g) {
    Plan plan;
    const std::array<GearBlank, 2> blanks = {
        GearBlank{g.module, g.x1, g.helix, g.width, g.da1, g.bore1, 0.0, 0.0, g.z1, g.rightHand},
        GearBlank{g.module, g.x2, g.helix, g.width, g.da2, g.bore2, 0.0, kPi + kPi / g.z2, g.z2, !g.rightHand}};
    const std::array<std::string, 2> roles = {"Шестерня", "Колесо"};
    for (std::size_t i = 0; i < 2; ++i) {
        const GearBlank blank = blanks[i];
        const std::string role = roles[i];
        const Transform at = translation(i == 0 ? 0.0 : g.aw, 0, 0);
        plan.parts.push_back({role, i == 0 ? "pinion" : "wheel", [blank, role]() { return cylindricalGear(blank, role); },
                              properties(role + " m" + detail::formatNumber(g.module) + " z" + std::to_string(blank.teeth), "Сталь 40Х"), at, false});
        addSupported(plan, "Опора " + std::to_string(i + 1), blank.bore, translation(i == 0 ? 0.0 : g.aw, 0, -kSupport),
                     {role, plane(-Vec3::UnitZ(), 0)}, {role, cylinder(blank.bore / 2, Vec3::Zero(), Vec3::UnitZ())});
    }
    plan.mates.push_back({MateType::Gear, {"Шестерня", cylinder(g.bore1 / 2, Vec3::Zero(), Vec3::UnitZ())},
                          {"Колесо", cylinder(g.bore2 / 2, Vec3::Zero(), Vec3::UnitZ())}, static_cast<double>(g.z2) / g.z1});
    return plan;
}

// ---- bevel pair
// The apex is the origin of the part, the axis is +Z. A tooth surface of a straight bevel gear is made of
// lines through the apex, so a ruled loft between two scaled plane sections is exact. The profile is the
// Tredgold approximation: the spur gear of the back cone (virtual tooth number z / cos delta).

struct BevelBody {
    detail::BevelWheel wheel;
    double module, width, re, phase /*azimuth of tooth 1*/;
    // Tangential tooth: the tooth line is a straight line of the developed pitch cone at the distance rho
    // from the apex; `turn` is +1 or -1 (the azimuth of the tooth grows or falls with the cone distance), 0 for a straight tooth.
    double rho = 0, rm = 0, turn = 0;
    // Back face plane: a little beyond the outer root point, so that a flat hub face remains.
    double back() const { return re * std::cos(wheel.delta) + wheel.hf * std::sin(wheel.delta) + 0.3 * module; }
};

// Azimuth shift of a point of the tooth profile against the mean section. The tooth line on the developed pitch
// cone is a straight line at the distance rho from the apex, so at the cone distance R its polar angle is
// acos(rho / R). The same lateral shift R * (acos(rho / R) - acos(rho / Rm)) is applied on the sphere of the radius R
// to every point of the profile (the gears of a pair then keep fitting); on the circle of the polar angle eps
// the shift is the azimuth shift / sin(eps), which is psi / sin(delta) on the pitch cone itself.
double spiralShift(const BevelBody& g, double distance, double sinEps) {
    if (g.turn == 0) return 0.0;
    auto line = [&](double r) { return std::acos(std::min(g.rho / r, 0.9999)); };
    return g.turn * (line(distance) - line(g.rm)) / sinEps;
}

std::vector<Point> bevelSection(const BevelBody& g, double height) {
    constexpr double alpha = 20.0 * kPi / 180.0;
    const detail::BevelWheel& w = g.wheel;
    const double rv = g.re * std::tan(w.delta), rb = rv * std::cos(alpha), ra = rv + w.ha, rf = rv - w.hf;
    const double s = g.module * (kPi / 2 + 2 * w.x * std::tan(alpha));
    auto inv = [](double a) { return std::tan(a) - a; };
    auto half = [&](double rho) { return s / (2 * rv) + inv(alpha) - inv(rho > rb ? std::acos(rb / rho) : 0.0); };
    const double pitch = 2 * kPi / w.z, c = std::cos(w.delta);
    auto at = [&](double rho, double azimuth) {
        const double r = height * std::tan(w.delta + std::atan((rho - rv) / g.re));
        return Point{r * std::cos(azimuth), r * std::sin(azimuth)};
    };
    constexpr int n = 4;
    const double start = std::max(rf, rb);
    const double rootHalf = std::min(half(start) / c, 0.48 * pitch);
    std::vector<Point> p;
    for (int k = 0; k < w.z; ++k) {
        const double mid = g.phase + k * pitch;
        if (rf < rb) p.push_back(at(rf, mid - rootHalf));
        for (int i = 0; i <= n; ++i) {
            const double rho = start + (ra - start) * i / n;
            p.push_back(at(rho, mid - std::min(half(rho) / c, rootHalf)));
        }
        p.push_back(at(ra, mid));
        for (int i = n; i >= 0; --i) {
            const double rho = start + (ra - start) * i / n;
            p.push_back(at(rho, mid + std::min(half(rho) / c, rootHalf)));
        }
        if (rf < rb) p.push_back(at(rf, mid + rootHalf));
        p.push_back(at(rf, mid + pitch / 2));
    }
    if (g.turn != 0) {
        for (Point& q : p) {
            const double radius = std::hypot(q.u, q.v), distance = std::hypot(radius, height);
            const double angle = std::atan2(q.v, q.u) + spiralShift(g, distance, radius / distance);
            q = {radius * std::cos(angle), radius * std::sin(angle)};
        }
    }
    return p;
}

TopoDS_Face planarFace(const std::vector<gp_Pnt>& corners) {
    BRepBuilderAPI_MakePolygon polygon;
    for (const gp_Pnt& p : corners) polygon.Add(p);
    polygon.Close();
    BRepBuilderAPI_MakeFace face(polygon.Wire(), true);
    if (!face.IsDone()) throw Failed{{ErrorCode::OperationFailed, "the generator cannot make a tooth face"}};
    return face.Face();
}

// Ruled body between two sections that are central projections of each other: every side face is a
// plane through the apex, so the faces are built directly (booleans on planes are much faster than on
// the spline faces of a general loft).
TopoDS_Shape conicalBody(const std::vector<Point>& low, double zLow, const std::vector<Point>& high, double zHigh) {
    const std::size_t n = low.size();
    auto at = [](const Point& p, double z) { return gp_Pnt(p.u, p.v, z); };
    BRepBuilderAPI_Sewing sewing(1e-6);
    std::vector<gp_Pnt> bottom, top;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t j = (i + 1) % n;
        sewing.Add(planarFace({at(low[i], zLow), at(low[j], zLow), at(high[j], zHigh), at(high[i], zHigh)}));
        bottom.push_back(at(low[i], zLow));
        top.push_back(at(high[i], zHigh));
    }
    sewing.Add(planarFace(bottom));
    sewing.Add(planarFace(top));
    sewing.Perform();
    TopExp_Explorer shell(sewing.SewedShape(), TopAbs_SHELL);
    if (!shell.More()) throw Failed{{ErrorCode::OperationFailed, "the generator cannot close the gear body"}};
    TopoDS_Solid solid = BRepBuilderAPI_MakeSolid(TopoDS::Shell(shell.Current())).Solid();
    BRepLib::OrientClosedSolid(solid);
    return solid;
}

// Body of a tangential tooth: slices between sections that are turned against each other. A side face of a
// slice is a ruled surface between two straight segments (the chord of the tooth line), so the faces are made
// by BRepFill::Face; the sections are planes, the end faces are planar.
TopoDS_Shape ruledBody(const std::vector<std::vector<Point>>& sections, const std::vector<double>& heights) {
    const std::size_t n = sections.front().size();
    auto at = [&](std::size_t k, std::size_t i) { return gp_Pnt(sections[k][i].u, sections[k][i].v, heights[k]); };
    BRepBuilderAPI_Sewing sewing(1e-6);
    for (std::size_t k = 0; k + 1 < sections.size(); ++k)
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t j = (i + 1) % n;
            const TopoDS_Edge low = BRepBuilderAPI_MakeEdge(at(k, i), at(k, j)).Edge();
            const TopoDS_Edge high = BRepBuilderAPI_MakeEdge(at(k + 1, i), at(k + 1, j)).Edge();
            sewing.Add(BRepFill::Face(low, high));
        }
    for (const std::size_t k : {std::size_t{0}, sections.size() - 1}) {
        std::vector<gp_Pnt> ring;
        for (std::size_t i = 0; i < n; ++i) ring.push_back(at(k, i));
        sewing.Add(planarFace(ring));
    }
    sewing.Perform();
    TopExp_Explorer shell(sewing.SewedShape(), TopAbs_SHELL);
    if (!shell.More()) throw Failed{{ErrorCode::OperationFailed, "the generator cannot close the gear body"}};
    TopoDS_Solid solid = BRepBuilderAPI_MakeSolid(TopoDS::Shell(shell.Current())).Solid();
    BRepLib::OrientClosedSolid(solid);
    return solid;
}

PartData bevelGear(const BevelBody& g, const std::string& title) {
    const detail::BevelWheel& w = g.wheel;
    const double sd = std::sin(w.delta), cd = std::cos(w.delta);
    const double zHigh = g.back();
    const double zLow = (g.re - g.width) * cd - w.ha * sd - 1.0;
    if (!(zLow > 0.0)) throw detail::InputError("the bevel face width is too large for this pair");
    const double big = 2 * g.re + 10;
    TopoDS_Shape body;
    if (g.turn == 0) {
        body = conicalBody(bevelSection(g, zLow), zLow, bevelSection(g, zHigh), zHigh);
    } else {
        constexpr int slices = 3;
        std::vector<std::vector<Point>> sections;
        std::vector<double> heights;
        for (int k = 0; k <= slices; ++k) {
            heights.push_back(zLow + (zHigh - zLow) * k / slices);
            sections.push_back(bevelSection(g, heights.back()));
        }
        body = ruledBody(sections, heights);
    }
    // Trims: (r, z) profiles revolved about Z, cut in one boolean.
    NCollection_List<TopoDS_Shape> arguments, tools;
    arguments.Append(body);
    auto cut = [&](const std::vector<Point>& profile) {
        std::vector<gp_Pnt> corners;
        for (const Point& p : profile) corners.emplace_back(p.u, 0.0, p.v);
        tools.Append(BRepPrimAPI_MakeRevol(planarFace(corners), gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1))).Shape());
    };
    // Back cone: outside the cone through the outer pitch point, normal to the pitch cone.
    const double top = std::max(g.re / cd, zHigh) + 5;
    cut({{0, g.re / cd}, {big, (g.re - big * sd) / cd}, {big, top}, {0, top}});
    // Front cone at the cone distance re - b; a hub around the bore is kept in front of it.
    const double inner = g.re - g.width, bottom = std::min((inner - big * sd) / cd, 0.0) - 5;
    const double innerRoot = inner * sd - w.hf * cd * inner / g.re;
    const double hub = std::min(w.bore / 2 + 5, innerRoot - 0.5);
    cut({{hub, (inner - hub * sd) / cd}, {big, (inner - big * sd) / cd}, {big, bottom}, {hub, bottom}});
    // Tip cone with the radial clearance of the standard: through the outer tip circle at the angle delta a.
    const double rae = w.dae / 2, zae = g.re * cd - w.ha * sd, sa = std::sin(w.deltaA), ca = std::cos(w.deltaA);
    const double reach = 0.98 * rae / sa;
    cut({{rae + sa, zae + ca}, {rae - reach * sa, zae - reach * ca}, {big, zae - reach * ca}, {big, zae + ca}});
    cut({{0, 0}, {w.bore / 2, 0}, {w.bore / 2, top}, {0, top}});
    BRepAlgoAPI_Cut trim;
    trim.SetArguments(arguments);
    trim.SetTools(tools);
    trim.Build();
    if (!trim.IsDone() || !BRepCheck_Analyzer(trim.Shape()).IsValid())
        throw Failed{{ErrorCode::OperationFailed, "the generator cannot trim the bevel gear body"}};
    PartMaker maker;
    maker.importBody(trim.Shape(), title);
    return maker.finish(title);
}

Plan bevelPlan(const detail::BevelPair& g) {
    Plan plan;
    BevelBody pinionBody{g.w1, g.module, g.width, g.re, 0.0};
    BevelBody wheelBody{g.w2, g.module, g.width, g.re, kPi + kPi / g.w2.z};
    if (g.beta > 0) {
        // The same tooth line on both cones; the wheel frame is the pinion frame turned by sigma, so its azimuth runs the other way.
        for (BevelBody* b : {&pinionBody, &wheelBody}) {
            b->rm = g.re - g.width / 2;
            b->rho = b->rm * std::sin(g.beta);
        }
        pinionBody.turn = g.rightHand ? 1.0 : -1.0;
        wheelBody.turn = -pinionBody.turn;
    }
    const std::array<BevelBody, 2> bodies = {pinionBody, wheelBody};
    const Transform turn = Transform::fromAxisAngle(Vec3::UnitY(), g.shaftAngle, Vec3::Zero());
    const std::array<std::string, 2> roles = {"Шестерня коническая", "Колесо коническое"};
    for (std::size_t i = 0; i < 2; ++i) {
        const BevelBody body = bodies[i];
        const std::string role = roles[i];
        const Transform pose = i == 0 ? Transform::identity() : turn;
        plan.parts.push_back({role, i == 0 ? "pinion" : "wheel", [body, role]() { return bevelGear(body, role); },
                              properties(role + " m" + detail::formatNumber(g.module) + " z" + std::to_string(body.wheel.z), "Сталь 40Х"), pose, false});
        // The support sits on the flat back face, farther from the apex.
        const double back = body.back();
        const std::string support = "Опора " + std::to_string(i + 1);
        const double hole = body.wheel.bore;
        plan.parts.push_back({support, "support" + detail::formatNumber(hole), [hole]() { return supportRing(hole); },
                              properties("Опора " + detail::formatNumber(hole)),
                              Transform(pose.position + pose.rotation * Vec3(0, 0, back), pose.rotation), true});
        plan.mates.push_back({MateType::Coincident, {support, plane(-Vec3::UnitZ(), 0)}, {role, plane(Vec3::UnitZ(), back)}});
        plan.mates.push_back({MateType::Concentric, {support, cylinder(hole / 2, Vec3::Zero(), Vec3::UnitZ())},
                              {role, cylinder(hole / 2, Vec3::Zero(), Vec3::UnitZ())}});
    }
    plan.mates.push_back({MateType::Gear, {roles[0], cylinder(g.w1.bore / 2, Vec3::Zero(), Vec3::UnitZ())},
                          {roles[1], cylinder(g.w2.bore / 2, Vec3::Zero(), Vec3::UnitZ())}, static_cast<double>(g.w2.z) / g.w1.z});
    return plan;
}

// ---- worm drive
// The wheel is in the plane z = 0 with its axis +Z; the worm axis is parallel to X at y = aw. A right-hand
// worm turning about its axis turns the wheel the same way about its own (gear mate with "internal").

// Axial position of a thread centre of the first start at azimuth 0 (part frame of the worm), the thread
// facing the wheel (azimuth -90 deg) being at the middle of the length.
double wormThreadStart(const detail::WormPair& g) {
    const double lead = kPi * g.module * g.z1, pitch = kPi * g.module;
    double z = g.length / 2 + (g.rightHand ? lead : -lead) / 4;
    while (z > -pitch) z -= pitch;
    while (z <= -2 * pitch) z += pitch;
    return z;
}

// Helix of radius r that starts at azimuth 0, height z: exact as a line on the cylinder.
TopoDS_Edge helixEdge(double r, double z, double lead, int turns, bool right) {
    const Handle(Geom_CylindricalSurface) cylinder = new Geom_CylindricalSurface(gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0)), r);
    const double turn = 2 * kPi, step = std::hypot(turn, lead);
    const Handle(Geom2d_Line) line = new Geom2d_Line(gp_Pnt2d(0, z), gp_Dir2d((right ? turn : -turn) / step, lead / step));
    TopoDS_Edge edge = BRepBuilderAPI_MakeEdge(line, cylinder, 0.0, turns * step).Edge();
    BRepLib::BuildCurves3d(edge);
    return edge;
}

// One thread of an Archimedean worm: the trapezoid of the axial section carried along the helix; the
// flanks are ruled surfaces between two helices.
TopoDS_Shape threadSolid(const std::array<Point, 4>& section /*(r, z)*/, double lead, int turns, bool right) {
    BRepBuilderAPI_Sewing sewing(1e-5);
    std::array<TopoDS_Edge, 4> edges;
    for (std::size_t i = 0; i < 4; ++i) edges[i] = helixEdge(section[i].u, section[i].v, lead, turns, right);
    for (std::size_t i = 0; i < 4; ++i) sewing.Add(BRepFill::Face(edges[i], edges[(i + 1) % 4]));
    for (const double shift : {0.0, turns * lead}) {
        std::vector<gp_Pnt> corners;
        for (const Point& p : section) corners.emplace_back(p.u, 0.0, p.v + shift);
        sewing.Add(planarFace(corners));
    }
    sewing.Perform();
    TopExp_Explorer shell(sewing.SewedShape(), TopAbs_SHELL);
    if (!shell.More()) throw Failed{{ErrorCode::OperationFailed, "the generator cannot close the worm thread"}};
    TopoDS_Solid solid = BRepBuilderAPI_MakeSolid(TopoDS::Shell(shell.Current())).Solid();
    BRepLib::OrientClosedSolid(solid);
    return solid;
}

// The worm of the files before the tree model (format v35 and older): one imported body. Rebuilt only
// to learn which features such a record owns (ownedByPlan).
PartData wormBrep(const detail::WormPair& g) {
    constexpr double alpha = 20.0 * kPi / 180.0;
    const double m = g.module, pitch = kPi * m, lead = pitch * g.z1;
    const double root = g.df1 / 2, tip = g.da1 / 2, base = root - 0.1 * m;
    const int turns = static_cast<int>(std::ceil((g.length + 3 * pitch) / lead)) + 1;
    auto half = [&](double r) { return pitch / 4 - (r - g.d1 / 2) * std::tan(alpha); };
    auto ring = [](double inner, double outer, double z0, double z1) {
        const std::vector<gp_Pnt> corners{{inner, 0, z0}, {outer, 0, z0}, {outer, 0, z1}, {inner, 0, z1}};
        return BRepPrimAPI_MakeRevol(planarFace(corners), gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1))).Shape();
    };
    NCollection_List<TopoDS_Shape> arguments, tools;
    arguments.Append(ring(0, root, -4 * pitch, (turns + 2) * lead));
    for (int i = 0; i < g.z1; ++i) {
        const double z = wormThreadStart(g) + i * pitch;
        tools.Append(threadSolid({{{base, z - half(base)}, {tip, z - half(tip)}, {tip, z + half(tip)}, {base, z + half(base)}}},
                                 lead, turns, g.rightHand));
    }
    BRepAlgoAPI_Fuse fuse;
    fuse.SetArguments(arguments);
    fuse.SetTools(tools);
    fuse.Build();
    if (!fuse.IsDone()) throw Failed{{ErrorCode::OperationFailed, "the generator cannot join the worm thread and core"}};
    // The thread length and the bore.
    BRepAlgoAPI_Common clip(fuse.Shape(), ring(g.bore1 / 2, tip + 1, 0, g.length));
    if (!clip.IsDone() || !BRepCheck_Analyzer(clip.Shape()).IsValid())
        throw Failed{{ErrorCode::OperationFailed, "the generator cannot trim the worm"}};
    PartMaker maker;
    maker.importBody(clip.Shape(), "Червяк");
    return maker.finish("Червяк");
}

// The worm as operations of the tree: a revolved core, a helix, the trapezoid of the axial section swept
// along it (one region per start), the ends cut off and the bore.
PartData worm(const detail::WormPair& g) {
    constexpr double alpha = 20.0 * kPi / 180.0;
    const double m = g.module, pitch = kPi * m, lead = pitch * g.z1;
    const double root = g.df1 / 2, tip = g.da1 / 2, base = root - 0.1 * m;
    auto half = [&](double r) { return pitch / 4 - (r - g.d1 / 2) * std::tan(alpha); };
    // Axial positions of the starts at azimuth 0. A start is the same thread when moved by a lead; the thread exists
    // only above its first section, so every start begins with the whole first section below the end face z = 0.
    std::vector<double> starts;
    for (int i = 0; i < g.z1; ++i) {
        double z = wormThreadStart(g) + i * pitch;
        while (z + half(base) > 0) z -= lead;
        while (z + lead + half(base) <= 0) z += lead;
        starts.push_back(z);
    }
    const double first = *std::min_element(starts.begin(), starts.end());
    // The last section of every start lies above the other end face z = length.
    const int turns = static_cast<int>(std::floor((g.length + half(base) - first) / lead)) + 1;
    const double low = first - half(base) - 1, high = *std::max_element(starts.begin(), starts.end()) + turns * lead + half(base) + 1;
    PartMaker maker;
    Outline core;
    core.polygon({{0, low}, {root, low}, {root, high}, {0, high}});
    maker.revolve(maker.sketch(core, "XZ"));
    const std::string helix = maker.helix(0.5 * (base + tip), lead, turns, g.rightHand);
    Outline section;
    for (const double z : starts)
        section.polygon({{base, z - half(base)}, {tip, z - half(tip)}, {tip, z + half(tip)}, {base, z + half(base)}});
    maker.sweepAlongHelix(maker.sketch(section, "XZ"), helix);
    // The thread length: both ends beyond [0, length] are cut off.
    Outline ends;
    ends.polygon({{0, low - 1}, {tip + 1, low - 1}, {tip + 1, 0}, {0, 0}});
    ends.polygon({{0, g.length}, {tip + 1, g.length}, {tip + 1, high + 1}, {0, high + 1}});
    maker.revolveCut(maker.sketch(ends, "XZ"));
    if (g.bore1 > 0) {
        Outline bore;
        bore.circle({0, 0}, g.bore1 / 2);
        maker.extrude(maker.sketch(bore, "XY", 0.0), g.length, true);
    }
    return maker.finish("Червяк");
}

Plan wormPlan(const detail::WormPair& g, bool legacy) {
    Plan plan;
    const double mn = g.module * std::cos(g.gamma);
    // Twist of the wheel profile over the width (about the reference cylinder).
    const double twist = (g.rightHand ? 1.0 : -1.0) * 2 * g.width * std::tan(g.gamma) / g.d2;
    const GearBlank blank{mn, (g.x + 1) * g.module / mn - 1, g.gamma, g.width, g.da2, g.bore2, -g.width / 2,
                          kPi / 2 + kPi / g.z2 - twist / 2, g.z2, g.rightHand};
    const std::string wheel = "Колесо червячное", screw = "Червяк";
    plan.parts.push_back({wheel, "wheel", [blank, wheel]() { return cylindricalGear(blank, wheel); },
                          properties(wheel + " m" + detail::formatNumber(g.module) + " z" + std::to_string(g.z2), "Бронза БрО10Ф1", 8800),
                          Transform::identity(), false});
    const Quat along(Eigen::AngleAxisd(kPi / 2, Vec3::UnitY()));  // part +Z -> world +X
    const Transform pose(Vec3(-g.length / 2, g.aw, 0), along);
    plan.parts.push_back({screw, "worm", [g, legacy]() { return legacy ? wormBrep(g) : worm(g); },
                          properties(screw + " m" + detail::formatNumber(g.module) + " q" + detail::formatNumber(g.q), "Сталь 40Х"), pose, false});
    addSupported(plan, "Опора колеса", g.bore2, translation(0, 0, -g.width / 2 - kSupport), {wheel, plane(-Vec3::UnitZ(), g.width / 2)},
                 {wheel, cylinder(g.bore2 / 2, Vec3::Zero(), Vec3::UnitZ())});
    const double hole = g.bore1 > 0 ? g.bore1 : g.df1 / 2;
    addSupported(plan, "Опора червяка", hole, Transform(pose.position + along * Vec3(0, 0, -kSupport), along),
                 {screw, plane(-Vec3::UnitZ(), 0)}, {screw, cylinder(g.df1 / 2, Vec3::Zero(), Vec3::UnitZ())});
    plan.mates.push_back({MateType::Gear, {screw, cylinder(g.df1 / 2, Vec3::Zero(), Vec3::UnitZ())},
                          {wheel, cylinder(g.bore2 / 2, Vec3::Zero(), Vec3::UnitZ())}, static_cast<double>(g.z2) / g.z1, false,
                          g.rightHand});
    return plan;
}

Plan planFor(GeneratorKind kind, const detail::Params& p, bool legacy = false) {
    switch (kind) {
        case GeneratorKind::Shaft: return shaftPlan(detail::calculateShaft(p).shaft);
        case GeneratorKind::VBelt: return vbeltPlan(detail::calculateVBelt(p).drive, legacy);
        case GeneratorKind::Chain: return chainPlan(detail::calculateChain(p).drive, legacy);
        case GeneratorKind::Spring: return springPlan(detail::calculateSpring(p).spring, p.positive("washer"));
        case GeneratorKind::BoltedJoint: return boltPlan(detail::calculateBolt(p).joint);
        case GeneratorKind::SpurGear: return spurPlan(detail::calculateSpur(p).pair);
        case GeneratorKind::BevelGear: return bevelPlan(detail::calculateBevel(p).pair);
        case GeneratorKind::WormGear: return wormPlan(detail::calculateWorm(p).pair, legacy);
    }
    throw detail::InputError("unknown generator");
}

// ---------------------------------------------------------------- applying a plan

// Mates of a plan are identified by type, roles and order, so that a rebuild finds "the same" mate.
std::vector<std::string> mateKeys(const Plan& plan) {
    std::vector<std::string> keys;
    std::map<std::string, int> seen;
    for (const MatePlan& mate : plan.mates) {
        const std::string base = std::to_string(static_cast<int>(mate.type)) + "|" + mate.a.role + "|" + mate.b.role;
        keys.push_back(base + "|" + std::to_string(seen[base]++));
    }
    return keys;
}

// What a record written before format v35 owns: the components, mates and patterns that the plan of
// its stored parameters names (matched by role), and the features a fresh build of that plan has.
detail::Owned ownedByPlan(const AssemblyDocument& document, DefinitionId subassembly, Plan& plan) {
    const AssemblyDocument sub = take(document.subassemblyDocument(subassembly));
    detail::Owned owned;
    std::map<std::string, std::vector<std::string>> features;
    for (const PartPlan& p : plan.parts) {
        for (const Occurrence& o : sub.definition(sub.root()).occurrences) {
            if (o.name != p.role || o.pattern) continue;
            const Definition& d = sub.definition(o.definition);
            if (d.partDocument && !features.count(p.definition)) {
                const PartData built = p.build();
                features[p.definition] = built.document ? take(detail::featureIdsOf(*built.document)) : std::vector<std::string>{};
            }
            owned.parts[p.role] = {o.id, features[p.definition], p.properties, p.fixed};
            break;
        }
    }
    auto idOf = [&](const std::string& role) { return owned.parts.count(role) ? owned.parts.at(role).occurrence : OccurrenceId{0}; };
    const std::vector<std::string> keys = mateKeys(plan);
    std::set<MateId> taken;
    for (std::size_t i = 0; i < plan.mates.size(); ++i) {
        const OccurrenceId a = idOf(plan.mates[i].a.role), b = idOf(plan.mates[i].b.role);
        for (const DocumentMate& mate : sub.mates()) {
            if (mate.spec.type != plan.mates[i].type || taken.count(mate.id) || mate.spec.a.path.empty() || mate.spec.b.path.empty() ||
                mate.spec.a.path[0] != a || mate.spec.b.path[0] != b)
                continue;
            owned.mates[keys[i]] = mate.id;
            taken.insert(mate.id);
            break;
        }
    }
    for (const PatternPlan& p : plan.patterns)
        for (const ComponentPattern& c : sub.patterns())
            if (c.seed == idOf(p.seed)) owned.patterns[p.seed] = c.id;
    return owned;
}

// Builds the subassembly from the plan. Only what `previous` says the generator owns is changed; the
// geometry of parts that stay is replaced in the edited document and in this one (the edited
// subassembly document writes back the composition and the mates only).
detail::Owned apply(AssemblyDocument& document, DefinitionId subassembly, Plan& plan, const detail::Owned& previous,
                    std::vector<std::string>* notes = nullptr) {
    AssemblyDocument sub = take(document.subassemblyDocument(subassembly));
    detail::Owned owned;
    std::vector<DefinitionId> dropped;  // definitions that may be left without components

    std::map<std::string, OccurrenceId> ids;
    for (const PartPlan& p : plan.parts) {
        const auto old = previous.parts.find(p.role);
        if (old != previous.parts.end() && sub.findOccurrence(old->second.occurrence)) ids[p.role] = old->second.occurrence;
    }
    std::set<std::string> wanted;
    for (const PartPlan& p : plan.parts) wanted.insert(p.role);
    for (const auto& [role, part] : previous.parts) {
        if (wanted.count(role)) continue;
        const Occurrence* o = sub.findOccurrence(part.occurrence);
        if (!o) continue;
        dropped.push_back(document.findOccurrence(part.occurrence)->definition);
        check(sub.removeOccurrence(part.occurrence));
    }

    // New geometry of the parts that stay, with the features and properties of the user.
    std::map<std::string, DefinitionId> definitions;  // plan key -> definition of the edited document
    std::map<DefinitionId, std::vector<std::string>> features;
    for (const PartPlan& p : plan.parts) {
        if (!ids.count(p.role)) continue;
        const DefinitionId def = sub.findOccurrence(ids.at(p.role))->definition;
        const DefinitionId outer = document.findOccurrence(ids.at(p.role))->definition;
        if (features.count(def)) {
            definitions.emplace(p.definition, def);
            continue;
        }
        const detail::OwnedPart& was = previous.parts.at(p.role);
        const Definition& current = document.definition(outer);
        if (!current.source.empty()) {  // the user put a part of a file in place of the generator part
            features[def] = was.features;
            continue;
        }
        definitions.emplace(p.definition, def);
        PartData data = p.build();
        std::vector<std::string> made = data.document ? take(detail::featureIdsOf(*data.document)) : std::vector<std::string>{};
        if (current.partDocument && data.document) {
            auto merged = take(detail::mergeDocument(*current.partDocument, *data.document, was.features));
            if (merged) {
                if (notes) {
                    std::vector<std::string>& warnings = *notes;
                    for (const auto& [id, why] : merged->broken)
                        warnings.push_back("the generator part '" + p.role + "' keeps the feature '" + id +
                                           "' of the user, which no longer builds after the rebuild: " + why);
                }
                data = std::move(merged->data);
                made = std::move(merged->features);
            }
        }
        features[def] = std::move(made);
        const PartProperties properties = detail::mergeProperties(current.properties, was.properties, p.properties);
        take(sub.replacePartGeometry(def, data));
        check(sub.setProperties(def, properties));
        take(document.replacePartGeometry(outer, std::move(data)));
        check(document.setProperties(outer, properties));
    }

    std::set<std::string> created;
    for (PartPlan& p : plan.parts) {
        const auto old = ids.find(p.role);
        if (old != ids.end()) {
            const OccurrenceId occurrence = old->second;
            const bool userFixed = sub.findOccurrence(occurrence)->fixed;
            const detail::OwnedPart& was = previous.parts.at(p.role);
            check(sub.setFixed(occurrence, false));
            check(sub.setPlacement(occurrence, p.placement));
            if (userFixed != was.fixed ? userFixed : p.fixed) check(sub.setFixed(occurrence, true));
        } else {
            if (!definitions.count(p.definition)) {
                PartData data = p.build();
                std::vector<std::string> made = data.document ? take(detail::featureIdsOf(*data.document)) : std::vector<std::string>{};
                const DefinitionId def = take(sub.addPart(p.definition, std::move(data), p.properties));
                definitions[p.definition] = def;
                features[def] = std::move(made);
            }
            const OccurrenceId occurrence = take(sub.addOccurrence(definitions.at(p.definition), p.placement, p.role));
            if (p.fixed) check(sub.setFixed(occurrence, true));
            ids[p.role] = occurrence;
            created.insert(p.role);
        }
        const DefinitionId def = sub.findOccurrence(ids.at(p.role))->definition;
        owned.parts[p.role] = {ids.at(p.role), features[def], p.properties, p.fixed};
    }

    const std::vector<std::string> keys = mateKeys(plan);
    for (const auto& [key, id] : previous.mates)
        if (std::find(keys.begin(), keys.end(), key) == keys.end() && sub.findMate(id)) check(sub.removeMate(id));
    for (std::size_t i = 0; i < plan.mates.size(); ++i) {
        const MatePlan& planned = plan.mates[i];
        const auto old = previous.mates.find(keys[i]);
        const DocumentMate* existing = old == previous.mates.end() ? nullptr : sub.findMate(old->second);
        if (!existing && old != previous.mates.end() && !created.count(planned.a.role) && !created.count(planned.b.role)) {
            owned.mates[keys[i]] = old->second;  // deleted by the user: it stays deleted
            continue;
        }
        std::string missing;  // role of the part whose element is gone
        auto reference = [&](const Side& side) {
            const Occurrence* o = sub.findOccurrence(ids.at(side.role));
            const auto element = side.element(sub.definition(o->definition));
            GeometryRef r;
            r.path = {o->id};
            r.use = side.use;
            if (element) r.element = *element;
            else missing = side.role;
            return r;
        };
        MateSpec spec;
        spec.type = planned.type;
        spec.a = reference(planned.a);
        spec.b = reference(planned.b);
        spec.value = planned.value;
        spec.lockRotation = planned.lockRotation;
        spec.internalTangency = planned.internal;
        if (!missing.empty()) {
            // The user's features removed the element: the old mate stays and is reported as broken.
            if (existing) owned.mates[keys[i]] = existing->id;
            else if (previous.parts.empty())
                throw Failed{{ErrorCode::OperationFailed, "the generator part '" + missing + "' has no element for its mate"}};
            continue;
        }
        if (existing) {
            spec.name = existing->spec.name;
            const MateId id = existing->id;
            check(sub.editMate(id, std::move(spec)));
            owned.mates[keys[i]] = id;
        } else {
            owned.mates[keys[i]] = take(sub.addMate(std::move(spec)));
        }
    }

    std::set<std::string> patterned;
    for (const PatternPlan& p : plan.patterns) patterned.insert(p.seed);
    for (const auto& [role, id] : previous.patterns) {
        const auto& list = sub.patterns();
        if (!patterned.count(role) && std::any_of(list.begin(), list.end(), [&](const ComponentPattern& c) { return c.id == id; }))
            check(sub.removePattern(id));
    }
    for (const PatternPlan& p : plan.patterns) {
        ChainPatternSpec spec;
        spec.seed = ids.at(p.seed);
        spec.curve.segments = p.curve;
        spec.curve.normal = Vec3::UnitZ();
        spec.count = p.count;
        spec.offset = p.offset;
        const auto old = previous.patterns.find(p.seed);
        const ComponentPattern* existing = nullptr;
        for (const ComponentPattern& c : sub.patterns())
            if (old != previous.patterns.end() && c.id == old->second) existing = &c;
        if (existing) {
            if (const auto* was = std::get_if<ChainPatternSpec>(&existing->spec)) spec.skip = was->skip;
            const PatternId id = existing->id;
            check(sub.editPattern(id, spec));
            owned.patterns[p.seed] = id;
        } else if (old != previous.patterns.end() && !created.count(p.seed)) {
            owned.patterns[p.seed] = old->second;  // deleted by the user
        } else {
            owned.patterns[p.seed] = take(sub.addChainPattern(spec));
        }
    }
    take(document.commitSubassembly(subassembly, sub));
    document.removeUnusedDefinitions(std::move(dropped));
    return owned;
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
        const detail::Owned owned = apply(document, def, plan, {});
        return take(document.setGenerator({0, toString(kind), title, occurrence, params.canonical(), owned.dump()}));
    });
}

Status updateGenerator(AssemblyDocument& document, GeneratorId id, const std::string& paramsJson,
                       std::vector<std::string>* notes) {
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
        detail::Owned previous = detail::Owned::parse(record->owned);
        if (previous.parts.empty()) {
            Plan stored = planFor(*kind, detail::Params(*kind, record->params), true);
            previous = ownedByPlan(document, o->definition, stored);
        }
        std::vector<std::string> found;
        record->owned = apply(document, o->definition, plan, previous, &found).dump();
        record->params = params.canonical();
        take(document.setGenerator(*record));
        if (notes) *notes = std::move(found);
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
