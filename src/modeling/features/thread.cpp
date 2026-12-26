// Резьбовое отверстие: метрическая резьба ISO 261 / ГОСТ 8724, отверстие под резьбу и условная
// резьба как атрибут грани (docs/modeling/FEATURES.md, раздел «Резьбовое отверстие»).

#include "feature_common.hpp"
#include "hole_internal.hpp"

#include <bendcore/modeling/thread_standards.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepGProp.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>

namespace bendcore::modeling {

using namespace detail;

namespace {

// ISO 261:1998, таблица 1 (= ГОСТ 8724-2002, ряды 1 и 2), номиналы 1–48 мм:
// крупный шаг и мелкие шаги по убыванию. Источник и статус сверки —
// docs/STANDARDS_VERIFICATION.md («Метрическая резьба»).
struct PitchRow {
    double nominal;
    double coarse;
    std::vector<double> fine;
};

const std::vector<PitchRow>& pitchTable() {
    static const std::vector<PitchRow> table = {
        {1.0, 0.25, {0.2}},          {1.2, 0.25, {0.2}},          {1.4, 0.3, {0.2}},
        {1.6, 0.35, {0.2}},          {1.8, 0.35, {0.2}},          {2.0, 0.4, {0.25}},
        {2.5, 0.45, {0.35}},         {3.0, 0.5, {0.35}},          {3.5, 0.6, {0.35}},
        {4.0, 0.7, {0.5}},           {5.0, 0.8, {0.5}},           {6.0, 1.0, {0.75}},
        {8.0, 1.25, {1.0, 0.75}},    {10.0, 1.5, {1.25, 1.0, 0.75}}, {12.0, 1.75, {1.5, 1.25, 1.0}},
        {14.0, 2.0, {1.5, 1.25, 1.0}}, {16.0, 2.0, {1.5, 1.0}},   {18.0, 2.5, {2.0, 1.5, 1.0}},
        {20.0, 2.5, {2.0, 1.5, 1.0}}, {22.0, 2.5, {2.0, 1.5, 1.0}}, {24.0, 3.0, {2.0, 1.5, 1.0}},
        {27.0, 3.0, {2.0, 1.5, 1.0}}, {30.0, 3.5, {3.0, 2.0, 1.5, 1.0}}, {33.0, 3.5, {3.0, 2.0, 1.5}},
        {36.0, 4.0, {3.0, 2.0, 1.5}}, {39.0, 4.0, {3.0, 2.0, 1.5}}, {42.0, 4.5, {4.0, 3.0, 2.0, 1.5}},
        {45.0, 4.5, {4.0, 3.0, 2.0, 1.5}}, {48.0, 5.0, {4.0, 3.0, 2.0, 1.5}},
    };
    return table;
}

bool near(double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(b)); }

const PitchRow* rowOf(double nominal) {
    for (const auto& r : pitchTable())
        if (near(r.nominal, nominal)) return &r;
    return nullptr;
}

std::string number(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.15g", v);
    return buf;
}

std::string vec3(double x, double y, double z) { return number(x) + " " + number(y) + " " + number(z); }

bool parseNumber(const std::string& text, double& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return end != nullptr && *end == '\0' && std::isfinite(out);
}

bool parseVec3(const std::string& text, double v[3]) {
    std::istringstream in(text);
    std::string a, b, c, extra;
    if (!(in >> a >> b >> c) || (in >> extra)) return false;
    return parseNumber(a, v[0]) && parseNumber(b, v[1]) && parseNumber(c, v[2]);
}

}  // namespace

std::vector<double> metricNominals() {
    std::vector<double> out;
    for (const auto& r : pitchTable()) out.push_back(r.nominal);
    return out;
}

Result<MetricThread> metricCoarse(double nominal) {
    const PitchRow* r = rowOf(nominal);
    if (!r) return Error{ErrorCode::InvalidInput, "no metric thread M" + number(nominal) + " in the ISO 261 table"};
    return MetricThread{r->nominal, r->coarse, ThreadSeries::Coarse};
}

Result<std::vector<double>> metricFinePitches(double nominal) {
    const PitchRow* r = rowOf(nominal);
    if (!r) return Error{ErrorCode::InvalidInput, "no metric thread M" + number(nominal) + " in the ISO 261 table"};
    return r->fine;
}

Result<MetricThread> metricThread(double nominal, double pitch) {
    const PitchRow* r = rowOf(nominal);
    if (!r) return Error{ErrorCode::InvalidInput, "no metric thread M" + number(nominal) + " in the ISO 261 table"};
    if (near(r->coarse, pitch)) return MetricThread{r->nominal, r->coarse, ThreadSeries::Coarse};
    for (double f : r->fine)
        if (near(f, pitch)) return MetricThread{r->nominal, f, ThreadSeries::Fine};
    return Error{ErrorCode::InvalidInput, "pitch " + number(pitch) + " is not an ISO 261 pitch of M" + number(nominal)};
}

double tapDrillDiameter(const MetricThread& t) { return t.nominal - t.pitch; }

double minorDiameter(const MetricThread& t) { return t.nominal - 5.0 * std::sqrt(3.0) / 8.0 * t.pitch; }

std::string threadDesignation(const MetricThread& t, ThreadHand hand) {
    std::string s = "M" + number(t.nominal);
    if (t.series == ThreadSeries::Fine) s += "x" + number(t.pitch);
    if (hand == ThreadHand::Left) s += "LH";
    return s;
}

std::vector<std::pair<std::string, std::string>> threadAttributes(const ThreadSpec& t) {
    std::vector<std::pair<std::string, std::string>> out = {
        {"thread.standard", t.standard},
        {"thread.designation", t.designation},
        {"thread.nominal", number(t.nominal)},
        {"thread.pitch", number(t.pitch)},
        {"thread.minor", number(t.minor)},
        {"thread.drill", number(t.drill)},
        {"thread.length", number(t.length)},
        {"thread.hand", t.hand == ThreadHand::Left ? "left" : "right"},
        {"thread.kind", t.internal ? "internal" : "external"},
        {"thread.entry", vec3(t.entry.X(), t.entry.Y(), t.entry.Z())},
        {"thread.direction", vec3(t.direction.X(), t.direction.Y(), t.direction.Z())},
    };
    if (t.taper != 0.0) out.emplace_back("thread.taper", number(t.taper));
    return out;
}

Result<ThreadSpec> threadFromAttributes(const std::vector<std::pair<std::string, std::string>>& attributes) {
    std::map<std::string, std::string> a(attributes.begin(), attributes.end());
    auto get = [&](const char* key) -> Result<std::string> {
        auto it = a.find(key);
        if (it == a.end()) return Error{ErrorCode::InvalidInput, std::string("thread attribute '") + key + "' is missing"};
        return it->second;
    };
    ThreadSpec t;
    for (const char* key : {"thread.standard", "thread.designation", "thread.hand", "thread.kind"}) {
        auto v = get(key);
        if (!v) return v.error();
    }
    t.standard = a["thread.standard"];
    t.designation = a["thread.designation"];
    const std::string hand = a["thread.hand"], kind = a["thread.kind"];
    if (hand != "right" && hand != "left") return Error{ErrorCode::InvalidInput, "thread.hand must be right or left"};
    if (kind != "internal" && kind != "external")
        return Error{ErrorCode::InvalidInput, "thread.kind must be internal or external"};
    t.hand = hand == "left" ? ThreadHand::Left : ThreadHand::Right;
    t.internal = kind == "internal";
    struct NumKey {
        const char* key;
        double* value;
    };
    for (NumKey k : {NumKey{"thread.nominal", &t.nominal}, NumKey{"thread.pitch", &t.pitch},
                     NumKey{"thread.minor", &t.minor}, NumKey{"thread.drill", &t.drill},
                     NumKey{"thread.length", &t.length}}) {
        auto v = get(k.key);
        if (!v) return v.error();
        if (!parseNumber(v.value(), *k.value))
            return Error{ErrorCode::InvalidInput, std::string(k.key) + " is not a number: '" + v.value() + "'"};
    }
    double e[3], d[3];
    auto ev = get("thread.entry");
    if (!ev) return ev.error();
    auto dv = get("thread.direction");
    if (!dv) return dv.error();
    if (!parseVec3(ev.value(), e)) return Error{ErrorCode::InvalidInput, "thread.entry must be three numbers"};
    if (!parseVec3(dv.value(), d) || std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) < 1e-12)
        return Error{ErrorCode::InvalidInput, "thread.direction must be a non-zero vector"};
    t.entry = gp_Pnt(e[0], e[1], e[2]);
    t.direction = gp_Dir(d[0], d[1], d[2]);
    if (auto it = a.find("thread.taper"); it != a.end() && !parseNumber(it->second, t.taper))
        return Error{ErrorCode::InvalidInput, "thread.taper is not a number: '" + it->second + "'"};
    return t;
}

Result<FeatureResult> tappedHole(const TopoDS_Shape& target, const TopoDS_Face& face, const gp_Pnt& point,
                                 const TappedHoleParams& p, const std::optional<gp_Dir>& direction) {
    const ThreadSize& th = p.size;
    if (!(std::isfinite(th.nominal) && th.nominal > 0.0)) return Error{ErrorCode::InvalidInput, "thread nominal diameter must be > 0"};
    if (!(std::isfinite(th.pitch) && th.pitch > 0.0 && th.pitch < th.nominal / 2))
        return Error{ErrorCode::InvalidInput, "thread pitch must be in (0, D/2)"};
    if (!(std::isfinite(th.taper) && th.taper >= 0.0 && th.taper < 1.0))
        return Error{ErrorCode::InvalidInput, "thread taper must be in [0, 1)"};
    const double drill = p.drillDiameter ? *p.drillDiameter : th.drill;
    if (!(std::isfinite(drill) && drill > 0.0 && drill < th.nominal))
        return Error{ErrorCode::InvalidInput, "tap drill diameter must be in (0, D)"};
    const bool blind = p.end == ThreadEnd::Blind;
    double threadLength = p.threadLength;
    double depth = 0.0;
    if (blind) {
        if (!(std::isfinite(threadLength) && threadLength > 0.0)) return Error{ErrorCode::InvalidInput, "thread length must be > 0"};
        depth = p.drillDepth > 0.0 ? p.drillDepth : threadLength + 3.0 * th.pitch;
        if (!std::isfinite(depth)) return Error{ErrorCode::InvalidInput, "drill depth must be finite"};
        if (threadLength > depth + 1e-9) return Error{ErrorCode::InvalidInput, "thread length exceeds the drill depth"};
    } else if (!(std::isfinite(threadLength) && threadLength >= 0.0)) {
        return Error{ErrorCode::InvalidInput, "thread length must be >= 0 (0: through the whole hole)"};
    }
    constexpr double kTipAngle = 2.0594885173533086;  // 118 градусов
    const bool tip = blind && p.drillPoint;
    auto builder = [&](double throughDepth) -> Result<std::vector<HoleProfilePoint>> {
        const double z = blind ? depth : throughDepth;
        const double r0 = drill / 2;
        const double r1 = r0 - th.taper / 2 * z;
        if (!(r1 > 1e-6))
            return Error{ErrorCode::InvalidInput, "tapered hole closes before depth " + number(z) +
                                                      " mm: reduce the depth or the thread taper"};
        std::vector<HoleProfilePoint> rz = {{0.0, 0.0, ""}, {r0, 0.0, "Top"}, {r1, z, "Wall"}};
        if (tip) rz.push_back({0.0, z + r1 / std::tan(kTipAngle / 2), "Tip"});
        else rz.push_back({0.0, z, "Bottom"});
        return rz;
    };
    auto made = profiledHole(target, face, point, builder, direction);
    if (!made) return made.error();
    FeatureResult out = std::move(made).value();
    try {
        // Стенка отверстия: грань инструмента с ролью Wall и её образы в результате.
        std::vector<TopoDS_Face> walls;
        TopoDS_Shape toolWall;
        for (const auto& [toolFace, role] : out.roles) {
            if (role != "Wall") continue;
            toolWall = toolFace;
            for (const TopoDS_Face& w : detail::toolFaceImages(out, toolFace)) walls.push_back(w);
        }
        if (walls.empty()) return Error{ErrorCode::OperationFailed, "threaded hole: the hole wall was not found"};
        // Ось сверления - ось стенки; направление резьбы - от входа в материал.
        BRepAdaptor_Surface ws(TopoDS::Face(toolWall), false);
        gp_Dir dir = ws.GetType() == GeomAbs_Cone ? ws.Cone().Axis().Direction() : ws.Cylinder().Axis().Direction();
        if (direction) dir = *direction;
        else {
            GProp_GProps g;
            BRepGProp::SurfaceProperties(walls.front(), g);
            if (gp_Vec(point, g.CentreOfMass()).Dot(gp_Vec(dir)) < 0) dir.Reverse();
        }
        // Длина стенки вдоль оси - по вершинам её граничных окружностей (точно, без габарита).
        double wallLength = 0.0;
        for (const auto& w : walls)
            for (TopExp_Explorer vx(w, TopAbs_VERTEX); vx.More(); vx.Next())
                wallLength = std::max(wallLength, gp_Vec(point, BRep_Tool::Pnt(TopoDS::Vertex(vx.Current()))).Dot(gp_Vec(dir)));
        if (!blind) {
            if (threadLength == 0.0) threadLength = wallLength;
            if (threadLength > wallLength + 1e-6)
                return Error{ErrorCode::InvalidInput, "thread length exceeds the hole length " + number(wallLength)};
        }
        ThreadSpec spec;
        spec.standard = th.standard;
        spec.designation = threadSizeDesignation(th, p.hand, true);
        spec.nominal = th.nominal;
        spec.pitch = th.pitch;
        spec.minor = th.minor;
        spec.drill = drill;
        spec.length = threadLength;
        spec.hand = p.hand;
        spec.internal = true;
        spec.entry = point;
        spec.direction = dir;
        spec.taper = th.taper;
        for (const auto& w : walls) out.threads.push_back(ThreadedFace{w, spec});
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("threadedHole", e.what())};
    }
}

Result<FeatureResult> threadedHole(const TopoDS_Shape& target, const TopoDS_Face& face, const gp_Pnt& point,
                                   const ThreadedHoleParams& p, const std::optional<gp_Dir>& direction) {
    const MetricThread& th = p.thread;
    TappedHoleParams tp;
    tp.size.family = ThreadFamily::Metric;
    tp.size.standard = "ISO 261";
    tp.size.label = number(th.nominal);
    tp.size.nominal = th.nominal;
    tp.size.pitch = th.pitch;
    tp.size.minor = minorDiameter(th);
    tp.size.drill = tapDrillDiameter(th);
    tp.hand = p.hand;
    tp.end = p.end;
    tp.threadLength = p.threadLength;
    tp.drillDepth = p.drillDepth;
    tp.drillDiameter = p.drillDiameter;
    tp.drillPoint = p.drillPoint;
    return tappedHole(target, face, point, tp, direction);
}

Result<std::vector<ThreadedFace>> cosmeticThreads(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces,
                                                  const CosmeticThreadParams& p) {
    using R = Result<std::vector<ThreadedFace>>;
    const ThreadSize& th = p.size;
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return R::failure(ErrorCode::InvalidInput, e);
    if (faces.empty()) return R::failure(ErrorCode::InvalidInput, "cosmetic thread needs at least one face");
    if (!(std::isfinite(p.length) && p.length >= 0.0)) return R::failure(ErrorCode::InvalidInput, "thread length must be >= 0");
    const bool taperFamily = th.taper > 0.0;
    std::vector<ThreadedFace> out;
    try {
        for (const TopoDS_Face& face : faces) {
            TopoDS_Face placed;
            for (TopExp_Explorer ex(target, TopAbs_FACE); ex.More(); ex.Next())
                if (ex.Current().IsSame(face)) { placed = TopoDS::Face(ex.Current()); break; }
            if (placed.IsNull()) return R::failure(ErrorCode::InvalidInput, "thread face does not belong to the target body");
            BRepAdaptor_Surface s(placed, false);
            gp_Ax1 axis;
            if (s.GetType() == GeomAbs_Cylinder) {
                if (taperFamily)
                    return R::failure(ErrorCode::Unsupported, "thread " + th.standard + " is tapered: it needs a conical face, not a cylinder");
                axis = s.Cylinder().Axis();
            } else if (s.GetType() == GeomAbs_Cone) {
                if (!taperFamily)
                    return R::failure(ErrorCode::Unsupported, "thread " + th.standard + " is cylindrical: it needs a cylindrical face, not a cone");
                const double faceTaper = 2.0 * std::tan(std::abs(s.Cone().SemiAngle()));
                if (std::abs(faceTaper - th.taper) > 0.02 * th.taper)
                    return R::failure(ErrorCode::InvalidInput, "conical face taper " + number(faceTaper) + " does not match thread taper " + number(th.taper));
                axis = s.Cone().Axis();
            } else {
                return R::failure(ErrorCode::InvalidInput, "cosmetic thread needs a cylindrical or conical face");
            }
            // Протяжённость грани вдоль оси по вершинам границы и диаметры на концах.
            double lo = 1e300, hi = -1e300;
            for (TopExp_Explorer vx(placed, TopAbs_VERTEX); vx.More(); vx.Next()) {
                const double a = gp_Vec(axis.Location(), BRep_Tool::Pnt(TopoDS::Vertex(vx.Current()))).Dot(gp_Vec(axis.Direction()));
                lo = std::min(lo, a);
                hi = std::max(hi, a);
            }
            if (!(hi - lo > 1e-9)) return R::failure(ErrorCode::InvalidInput, "thread face has no extent along its axis");
            // Радиус конуса на расстоянии a от Location (она же начало оси) вдоль оси.
            auto coneRadius = [&](double a) {
                const gp_Cone c = s.Cone();
                return c.RefRadius() + a * std::tan(c.SemiAngle());
            };
            const bool cone = s.GetType() == GeomAbs_Cone;
            // Внутренняя резьба - нормаль грани (из материала) направлена к оси.
            double u0, u1, v0, v1;
            BRepTools::UVBounds(placed, u0, u1, v0, v1);
            BRepLProp_SLProps props(s, 0.5 * (u0 + u1), 0.5 * (v0 + v1), 1, 1e-9);
            if (!props.IsNormalDefined()) return R::failure(ErrorCode::InvalidInput, "thread face normal is undefined");
            gp_Dir normal = props.Normal();
            if (placed.Orientation() == TopAbs_REVERSED) normal.Reverse();
            const gp_Pnt mid = props.Value();
            const gp_Vec radial = gp_Vec(mid.XYZ() - axis.Location().XYZ()) -
                                  gp_Vec(axis.Direction()) * gp_Vec(axis.Location(), mid).Dot(gp_Vec(axis.Direction()));
            const bool internal = gp_Vec(normal).Dot(radial) < 0.0;

            // Вход и направление: цилиндр - у меньшей координаты вдоль оси; конус - у большего диаметра
            // (диаметр убывает по направлению резьбы); reversed - противоположно.
            bool fromLow = true;
            if (cone) fromLow = coneRadius(lo) >= coneRadius(hi);
            if (p.reversed) fromLow = !fromLow;
            const double entryA = fromLow ? lo : hi;
            gp_Dir dir = fromLow ? axis.Direction() : axis.Direction().Reversed();
            const double faceLength = hi - lo;
            const double length = p.length > 0.0 ? p.length : faceLength;
            if (length > faceLength + 1e-6)
                return R::failure(ErrorCode::InvalidInput, "thread length " + number(length) + " exceeds the face length " + number(faceLength));
            const double entryDiameter = 2.0 * (cone ? coneRadius(entryA) : s.Cylinder().Radius());
            const double tol = 1e-6 * std::max(1.0, th.nominal);
            const double dMin = cone ? 0.8 * th.minor : th.minor - tol;
            const double dMax = cone ? 1.05 * th.nominal : th.nominal + tol;
            if (entryDiameter < dMin || entryDiameter > dMax)
                return R::failure(ErrorCode::InvalidInput, "face diameter " + number(entryDiameter) + " does not fit thread " +
                                                               threadSizeDesignation(th, p.hand, internal) + " (d1 " + number(th.minor) +
                                                               ", d " + number(th.nominal) + ")");
            ThreadSpec spec;
            spec.standard = th.standard;
            spec.designation = threadSizeDesignation(th, p.hand, internal);
            spec.nominal = th.nominal;
            spec.pitch = th.pitch;
            spec.minor = th.minor;
            spec.drill = entryDiameter;
            spec.length = length;
            spec.hand = p.hand;
            spec.internal = internal;
            spec.entry = axis.Location().Translated(gp_Vec(axis.Direction()) * entryA);
            spec.direction = dir;
            spec.taper = cone ? (p.reversed ? -th.taper : th.taper) : 0.0;
            out.push_back(ThreadedFace{placed, spec});
        }
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("cosmeticThreads", e.what()));
    }
    return out;
}

ThreadSpec transformedThread(const ThreadSpec& spec, const gp_Trsf& transform) {
    ThreadSpec t = spec;
    t.entry = spec.entry.Transformed(transform);
    t.direction = spec.direction.Transformed(transform);
    return t;
}

std::vector<std::pair<TopoDS_Shape, std::vector<std::pair<std::string, std::string>>>> threadCopies(
    const std::vector<ThreadSpec>& seeds, const std::vector<gp_Trsf>& transforms, const TopoDS_Shape& result) {
    std::vector<std::pair<TopoDS_Shape, std::vector<std::pair<std::string, std::string>>>> out;
    if (result.IsNull()) return out;
    struct Wall {
        TopoDS_Face face;
        gp_Ax1 axis;
        bool cone = false;
        gp_Cylinder cylinder;
        gp_Cone coneSurface;
    };
    std::vector<Wall> walls;
    for (TopExp_Explorer ex(result, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face& f = TopoDS::Face(ex.Current());
        BRepAdaptor_Surface s(f, false);
        if (s.GetType() == GeomAbs_Cylinder) {
            Wall w{f, s.Cylinder().Axis(), false, s.Cylinder(), gp_Cone()};
            walls.push_back(w);
        } else if (s.GetType() == GeomAbs_Cone) {
            Wall w{f, s.Cone().Axis(), true, gp_Cylinder(), s.Cone()};
            walls.push_back(w);
        }
    }
    for (const ThreadSpec& seed : seeds) {
        const double radius = seed.drill / 2.0;
        const double tol = 1e-6 * std::max(1.0, seed.nominal);
        for (const gp_Trsf& t : transforms) {
            const ThreadSpec copy = transformedThread(seed, t);
            const gp_Vec axis(copy.direction);
            for (const Wall& w : walls) {
                if (w.cone != (seed.taper != 0.0)) continue;
                if (!w.axis.Direction().IsParallel(copy.direction, 1e-9)) continue;
                // Distance from the copied entry to the surface axis.
                const gp_Vec toEntry(w.axis.Location(), copy.entry);
                if (toEntry.Crossed(gp_Vec(w.axis.Direction())).Magnitude() > tol) continue;
                // Radius of the wall at the entry plane (a cone: along its axis from the Location).
                const double wallRadius = w.cone ? std::abs(w.coneSurface.RefRadius() + toEntry.Dot(gp_Vec(w.axis.Direction())) *
                                                                                            std::tan(w.coneSurface.SemiAngle()))
                                                 : w.cylinder.Radius();
                if (std::abs(wallRadius - radius) > 1e-6 * std::max(1.0, radius)) continue;
                // The wall must overlap the threaded length [0, length] along the axis.
                double lo = 1e300, hi = -1e300;
                for (TopExp_Explorer vx(w.face, TopAbs_VERTEX); vx.More(); vx.Next()) {
                    const double a = gp_Vec(copy.entry, BRep_Tool::Pnt(TopoDS::Vertex(vx.Current()))).Dot(axis);
                    lo = std::min(lo, a);
                    hi = std::max(hi, a);
                }
                if (hi < lo || hi <= tol || lo >= copy.length - tol) continue;
                const bool seen = std::any_of(out.begin(), out.end(), [&](const auto& e) { return e.first.IsSame(w.face); });
                if (!seen) out.emplace_back(w.face, threadAttributes(copy));
            }
        }
    }
    return out;
}

}  // namespace bendcore::modeling
