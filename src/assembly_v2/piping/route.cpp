// Geometry of a pipeline route (docs/assembly/PIPING.md): parameters, the trace, elbows, tees, reducers,
// ends, bent tube with its LRA table (through the tube module, bend_output.hpp).

#include <bendcore/assembly_v2/piping.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <numbers>

namespace bendcore::assembly_v2::piping {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using json = nlohmann::json;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kLen = 1e-6;  // mm

double supportWidth(double D) { return std::max(20.0, 0.3 * D); }

// Thrown inside the module and returned at its public functions.
Error bad(const std::string& message) { return Error{ErrorCode::InvalidInput, message}; }
Error unsupported(const std::string& message) { return Error{ErrorCode::Unsupported, message}; }

// Number for names: at most one decimal, decimal comma.
std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", v);
    std::string s = buf;
    if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0) s.resize(s.size() - 2);
    for (char& c : s)
        if (c == '.') c = ',';
    return s;
}
std::string sizeName(const PipeSize& p, PipeStandard st) {
    return (st == PipeStandard::Gost3262 ? "Ду" + std::to_string(p.dn) : num(p.D)) + "×" + num(p.s);
}

// ---- JSON

double number(const json& j, const char* what) {
    if (!j.is_number() || !std::isfinite(j.get<double>())) throw bad(std::string(what) + " must be a finite number");
    return j.get<double>();
}
Vec3 vector(const json& j, const char* what) {
    if (!j.is_array() || j.size() != 3) throw bad(std::string(what) + " must be an array of 3 numbers");
    return {number(j[0], what), number(j[1], what), number(j[2], what)};
}
json vec(const Vec3& v) { return json::array({v.x(), v.y(), v.z()}); }
std::string str(const json& j, const char* what) {
    if (!j.is_string()) throw bad(std::string(what) + " must be a string");
    return j.get<std::string>();
}
OccurrencePath path(const json& j, const char* what) {
    OccurrencePath out;
    if (!j.is_array() || j.empty()) throw bad(std::string(what) + " must be a non-empty array of component ids");
    for (const json& x : j) {
        if (!x.is_number_unsigned()) throw bad(std::string(what) + " must hold component ids");
        out.push_back(x.get<OccurrenceId>());
    }
    return out;
}
void onlyKeys(const json& j, const char* what, std::initializer_list<const char*> keys) {
    if (!j.is_object()) throw bad(std::string(what) + " must be an object");
    for (const auto& [key, value] : j.items())
        if (std::none_of(keys.begin(), keys.end(), [&](const char* k) { return key == k; }))
            throw bad("unknown key '" + key + "' in " + what);
}
constexpr const char* kEnds[] = {"none", "flange", "cap"};
EndKind endFrom(const json& j) {
    const std::string s = str(j, "end");
    for (int i = 0; i < 3; ++i)
        if (s == kEnds[i]) return static_cast<EndKind>(i);
    throw bad("an end must be none, flange or cap");
}
PortSpec portFrom(const json& j, const char* what) {
    onlyKeys(j, what, {"point", "direction", "component", "face"});
    PortSpec p;
    if (j.contains("component")) {
        p.component = path(j.at("component"), "port component");
        if (!j.contains("face")) throw bad("a port on a component needs a face");
        if (j.at("face").is_number_unsigned()) p.face = j.at("face").get<std::uint32_t>();
        else p.faceName = str(j.at("face"), "port face");
    } else {
        if (!j.contains("point") || !j.contains("direction")) throw bad("a port needs a point and a direction or a component face");
        p.point = vector(j.at("point"), "port point");
        p.direction = vector(j.at("direction"), "port direction");
    }
    return p;
}
json portJson(const PortSpec& p) {
    if (p.component.empty()) return {{"point", vec(*p.point)}, {"direction", vec(*p.direction)}};
    json j = {{"component", p.component}};
    if (p.face) j["face"] = *p.face;
    else j["face"] = p.faceName;
    return j;
}

std::vector<Vec3> pointList(const json& j, const char* what) {
    if (!j.is_array()) throw bad(std::string(what) + " must be an array of points");
    std::vector<Vec3> out;
    for (const json& p : j) out.push_back(vector(p, "trace point"));
    return out;
}

RouteSpec parse(const json& j) {
    onlyKeys(j, "route", {"mode", "pipe", "bendRadius", "material", "pressure", "source", "start", "end", "branches", "reducers",
                          "slope", "supports", "autoUpdate", "built"});
    RouteSpec r;
    if (j.contains("mode")) {
        const std::string mode = str(j.at("mode"), "mode");
        if (mode != "fittings" && mode != "bent") throw bad("mode must be fittings or bent");
        r.mode = mode == "bent" ? RouteMode::Bent : RouteMode::Fittings;
    }
    if (!j.contains("pipe")) throw bad("the route needs a pipe");
    onlyKeys(j.at("pipe"), "pipe", {"standard", "size"});
    const auto standard = pipeStandardFromString(str(j.at("pipe").value("standard", json()), "pipe standard"));
    if (!standard) throw bad("unknown pipe standard");
    r.pipe = {*standard, str(j.at("pipe").value("size", json()), "pipe size")};
    if (j.contains("bendRadius")) r.bendRadius = number(j.at("bendRadius"), "bendRadius");
    if (j.contains("material")) r.material = str(j.at("material"), "material");
    if (j.contains("pressure")) r.pressure = static_cast<int>(number(j.at("pressure"), "pressure"));
    if (!j.contains("source")) throw bad("the route needs a source");
    const json& s = j.at("source");
    const std::string type = str(s.is_object() ? s.value("type", json()) : json(), "source type");
    auto points = [&](const char* key) {
        for (const json& p : s.at(key)) r.points.push_back(vector(p, "trace point"));
    };
    if (type == "points") {
        onlyKeys(s, "source", {"type", "points"});
        r.source = SourceKind::Points;
        if (!s.contains("points") || !s.at("points").is_array()) throw bad("the trace needs points");
        points("points");
    } else if (type == "ports") {
        onlyKeys(s, "source", {"type", "from", "to", "lead", "via", "avoid"});
        r.source = SourceKind::Ports;
        if (!s.contains("from") || !s.contains("to")) throw bad("a route by ports needs from and to");
        r.from = portFrom(s.at("from"), "from");
        r.to = portFrom(s.at("to"), "to");
        if (s.contains("lead")) r.lead = number(s.at("lead"), "lead");
        if (r.lead <= 0) throw bad("the straight length at a port must be positive");
        if (s.contains("via")) points("via");
        if (s.contains("avoid")) {
            const json& a = s.at("avoid");
            onlyKeys(a, "avoid", {"clearance", "step"});
            AvoidSpec x;
            x.clearance = number(a.value("clearance", json()), "clearance");
            if (a.contains("step")) x.step = number(a.at("step"), "grid step");
            if (x.clearance < 0) throw bad("the clearance must not be negative");
            if (!(x.step >= 1)) throw bad("the grid step must be at least 1 mm");
            if (!r.points.empty()) throw bad("obstacle avoidance does not take intermediate points");
            r.avoid = x;
        }
    } else if (type == "sketch3d") {
        onlyKeys(s, "source", {"type", "component", "feature"});
        r.source = SourceKind::Sketch3D;
        r.sketchComponent = path(s.value("component", json()), "sketch component");
        r.sketchFeature = str(s.value("feature", json()), "sketch feature");
    } else {
        throw bad("source type must be points, ports or sketch3d");
    }
    if (j.contains("start")) r.start = endFrom(j.at("start"));
    if (j.contains("end")) r.end = endFrom(j.at("end"));
    if (j.contains("branches"))
        for (const json& b : j.at("branches")) {
            onlyKeys(b, "branch", {"segment", "at", "direction", "length", "size", "end"});
            BranchSpec x;
            x.segment = static_cast<int>(number(b.value("segment", json()), "branch segment"));
            x.at = number(b.value("at", json()), "branch position");
            x.direction = vector(b.value("direction", json()), "branch direction");
            x.length = number(b.value("length", json()), "branch length");
            if (b.contains("size")) x.size = str(b.at("size"), "branch size");
            if (b.contains("end")) x.end = endFrom(b.at("end"));
            r.branches.push_back(std::move(x));
        }
    if (j.contains("reducers"))
        for (const json& b : j.at("reducers")) {
            onlyKeys(b, "reducer", {"segment", "at", "size"});
            r.reducers.push_back({static_cast<int>(number(b.value("segment", json()), "reducer segment")),
                                  number(b.value("at", json()), "reducer position"), str(b.value("size", json()), "reducer size")});
        }
    if (j.contains("slope")) r.slope = number(j.at("slope"), "slope");
    if (r.slope < 0 || r.slope > 100) throw bad("the slope must be from 0 to 100 mm per metre");
    if (j.contains("supports")) {
        const json& s2 = j.at("supports");
        onlyKeys(s2, "supports", {"spacing", "endOffset"});
        SupportSpec x;
        x.spacing = number(s2.value("spacing", json()), "support spacing");
        x.endOffset = number(s2.value("endOffset", json()), "support end offset");
        if (!(x.spacing > 0)) throw bad("the support spacing must be positive");
        if (x.endOffset < 0) throw bad("the support end offset must not be negative");
        r.supports = x;
    }
    if (j.contains("autoUpdate")) {
        if (!j.at("autoUpdate").is_boolean()) throw bad("autoUpdate must be true or false");
        r.autoUpdate = j.at("autoUpdate").get<bool>();
    }
    if (j.contains("built")) {
        const json& b = j.at("built");
        onlyKeys(b, "built", {"ends", "path", "error"});
        BuiltState x;
        x.ends = pointList(b.value("ends", json()), "built ends");
        if (b.contains("path")) x.path = pointList(b.at("path"), "built path");
        if (b.contains("error")) x.error = str(b.at("error"), "built error");
        r.built = std::move(x);
    }
    return r;
}

// ---- plan

struct Planner {
    const RouteSpec& spec;
    RoutePlan plan;
    std::map<ItemKind, int> counters;
    // Holes of set-on branches of the current segment, by the distance of the crossing from the segment start.
    struct PendingHole {
        double at = 0.0, from = 0.0, to = 0.0;  // footprint along the run
        Vec3 side = Vec3::UnitX();
        double radius = 0.0;
        bool placed = false;
    };
    std::vector<PendingHole> holes;
    bool shortPipe = false, supportOnHole = false;

    RouteItem& add(RouteItem item) {
        static constexpr const char* kRoles[] = {"Труба", "Труба", "Отвод", "Тройник", "Переход", "Заглушка", "Фланец", "Опора"};
        const ItemKind counted = item.kind == ItemKind::BentPipe ? ItemKind::Pipe : item.kind;
        item.role = std::string(kRoles[static_cast<int>(item.kind)]) + " " + std::to_string(++counters[counted]);
        plan.items.push_back(std::move(item));
        return plan.items.back();
    }

    PipeSize size(const std::string& key) const {
        const auto s = findPipeSize(spec.pipe.standard, key);
        if (!s) throw bad("no size '" + key + "' in " + standardName(spec.pipe.standard));
        return *s;
    }

    static Vec3 perpendicular(const Vec3& z) {
        const Vec3 ref = std::abs(z.z()) < 0.9 ? Vec3::UnitZ() : Vec3::UnitX();
        return ref.cross(z).normalized();
    }

    // Supports on a straight piece of pipe from `from` along `dir`.
    void supports(const PipeSize& p, const Vec3& from, const Vec3& dir, double length,
                  const std::vector<std::pair<double, double>>& setOns = {}) {
        if (!spec.supports) return;
        const double e = spec.supports->endOffset, width = supportWidth(p.D);
        if (e < width / 2 - kLen) throw bad("the support end offset must be at least " + num(width / 2) + " mm (half of the support width)");
        const double span = length - 2 * e;
        if (span < -kLen) {
            shortPipe = true;
            return;
        }
        const int n = span <= kLen ? 1 : static_cast<int>(std::ceil(span / spec.supports->spacing - 1e-9)) + 1;
        // The foot points down; on a vertical pipe it takes any normal of the axis.
        Vec3 down = -Vec3::UnitZ() + dir * dir.z();
        down = down.norm() > 1e-3 ? Vec3(down.normalized()) : perpendicular(dir);
        for (int i = 0; i < n; ++i) {
            const double at = n == 1 ? length / 2 : e + span * i / (n - 1);
            for (const auto& [lo, hi] : setOns)
                if (at + width / 2 > lo && at - width / 2 < hi) supportOnHole = true;
            RouteItem item;
            item.kind = ItemKind::Support;
            item.name = "Опора трубы " + num(p.D);
            item.D = p.D;
            item.s = p.s;
            item.length = width;
            item.origin = from + dir * at;
            item.z = dir;
            item.x = down;
            add(std::move(item));
            ++plan.supports;
        }
    }

    // `start`: the distance of `from` from the start of the current segment (holes of set-on branches); NaN: a branch.
    void straight(const PipeSize& p, const Vec3& from, const Vec3& dir, double length,
                  double start = std::numeric_limits<double>::quiet_NaN()) {
        if (length < -kLen) throw bad("the fittings do not fit into the segment: " + num(-length) + " mm short");
        if (length <= kLen) return;  // fittings welded to each other
        RouteItem item;
        item.kind = ItemKind::Pipe;
        item.name = "Труба " + sizeName(p, spec.pipe.standard) + " " + standardName(spec.pipe.standard) + ", L = " + num(length);
        item.D = p.D;
        item.s = p.s;
        item.length = length;
        item.origin = from;
        item.z = dir;
        item.x = perpendicular(dir);
        std::vector<std::pair<double, double>> setOns;
        for (PendingHole& h : holes) {
            if (std::isnan(start) || h.from < start - kLen || h.to > start + length + kLen) continue;
            const Vec3 y = item.z.cross(item.x);
            item.holes.push_back({h.at - start, Vec3(h.side.dot(item.x), h.side.dot(y), h.side.dot(item.z)), h.radius});
            setOns.emplace_back(h.from - start, h.to - start);
            h.placed = true;
        }
        if (!item.holes.empty()) item.name += ", с отверстием под врезку";
        add(std::move(item));
        supports(p, from, dir, length, setOns);
    }

    void flange(const PipeSize& p, const Vec3& end, const Vec3& outward) {
        const auto row = flangeFor(p.dn, spec.pressure);
        if (!row) throw unsupported("GOST 33259 table has no flange DN " + std::to_string(p.dn) + " PN " + std::to_string(spec.pressure));
        RouteItem item;
        item.kind = ItemKind::Flange;
        item.name = "Фланец " + std::to_string(row->dn) + "-" + std::to_string(row->pn) + "-01-1 ГОСТ 33259-2015";
        item.D = p.D;
        item.s = p.s;
        item.flange = *row;
        item.length = row->b;
        item.origin = end - outward * row->b;  // the outer face of the flange is the end of the route
        item.z = outward;
        item.x = perpendicular(outward);
        add(std::move(item));
    }

    // Places the cap so that its crown is at `end`; returns the length it takes from the pipe.
    double cap(const PipeSize& p, const Vec3& end, const Vec3& outward) {
        const auto row = capFor(p.D);
        if (!row) throw unsupported("GOST 17379 has no cap for the diameter " + num(p.D));
        RouteItem item;
        item.kind = ItemKind::Cap;
        item.name = "Заглушка " + sizeName(p, spec.pipe.standard) + " ГОСТ 17379-2001";
        item.D = p.D;
        item.s = p.s;
        item.length = row->H;
        item.origin = end - outward * row->H;
        item.z = outward;
        item.x = perpendicular(outward);
        add(std::move(item));
        return row->H;
    }

    double endFitting(EndKind kind, const PipeSize& p, const Vec3& end, const Vec3& outward) {
        if (kind == EndKind::Flange) flange(p, end, outward);
        return kind == EndKind::Cap ? cap(p, end, outward) : 0.0;
    }
};

std::vector<Vec3> simplify(const std::vector<Vec3>& points) {
    std::vector<Vec3> out;
    for (const Vec3& p : points) {
        if (!out.empty() && (p - out.back()).norm() < kLen) continue;
        if (out.size() >= 2) {
            const Vec3 a = (out.back() - out[out.size() - 2]).normalized(), b = (p - out.back()).normalized();
            if (a.cross(b).norm() < 1e-9) {
                if (a.dot(b) < 0) throw bad("the trace turns back on itself");
                out.back() = p;
                continue;
            }
        }
        out.push_back(p);
    }
    if (out.size() < 2) throw bad("the trace needs at least two different points");
    return out;
}

// Fall of the trace: z is lowered by slope x the horizontal length passed. With fixed ends (ports) the
// points after the first vertical segment keep the height of the far end, and that segment takes the fall.
std::vector<Vec3> sloped(const std::vector<Vec3>& points, double slope, bool fixedEnds) {
    if (slope == 0 || points.size() < 2) return points;
    const double i = slope / 1000.0;
    auto horizontal = [](const Vec3& a, const Vec3& b) { return std::hypot(b.x() - a.x(), b.y() - a.y()); };
    std::vector<double> run(points.size(), 0.0);
    for (std::size_t k = 1; k < points.size(); ++k) run[k] = run[k - 1] + horizontal(points[k - 1], points[k]);
    std::size_t vertical = 0;  // the end index of the segment that takes the fall
    if (fixedEnds && run.back() > kLen) {
        for (std::size_t k = 1; k < points.size() && !vertical; ++k)
            if (horizontal(points[k - 1], points[k]) < kLen && std::abs(points[k].z() - points[k - 1].z()) > kLen) vertical = k;
        if (!vertical) throw bad("a slope between ports needs a vertical segment of the trace to take the fall");
    }
    std::vector<Vec3> out = points;
    for (std::size_t k = 0; k < points.size(); ++k)
        out[k].z() += vertical && k >= vertical ? i * (run.back() - run[k]) : -i * run[k];
    if (vertical && (out[vertical].z() - out[vertical - 1].z()) * (points[vertical].z() - points[vertical - 1].z()) <= 0)
        throw bad("the vertical segment is shorter than the fall of the slope");
    return out;
}

// The difference from a right or standard angle that the slope itself makes, degrees.
double slopeTolerance(double slope) { return std::atan(slope / 1000.0) * 180 / kPi + 1e-6; }

struct Corner {
    double angle = 0.0;  // radians
    double tangent = 0.0;
};

std::vector<Corner> corners(const std::vector<Vec3>& t, double radius) {
    std::vector<Corner> out(t.size());
    for (std::size_t i = 1; i + 1 < t.size(); ++i) {
        const Vec3 a = (t[i] - t[i - 1]).normalized(), b = (t[i + 1] - t[i]).normalized();
        out[i].angle = std::atan2(a.cross(b).norm(), a.dot(b));
        out[i].tangent = radius * std::tan(out[i].angle / 2);
    }
    return out;
}

// Turn direction at a corner: the component of the outgoing direction normal to the incoming one.
Vec3 turnNormal(const Vec3& a, const Vec3& b) { return (b - a * a.dot(b)).normalized(); }

void bentPlan(Planner& g, const std::vector<Vec3>& t) {
    const RouteSpec& spec = g.spec;
    if (!spec.branches.empty() || !spec.reducers.empty())
        throw unsupported("tees and reducers are not possible on a bent tube: use the fittings mode");
    const PipeSize p = g.size(spec.pipe.size);
    const double R = spec.bendRadius;
    if (!(R > p.D / 2)) throw bad("the bend radius must be larger than half of the outer diameter " + num(p.D));
    if (t.size() > 2 && R < 1.5 * p.D)
        g.plan.notes.push_back({"Радиус гиба меньше 1,5·D: проверьте возможности трубогиба",
                                "The bend radius is below 1.5 D: check the bender"});
    const std::vector<Corner> c = corners(t, R);
    for (std::size_t i = 0; i + 1 < t.size(); ++i) {
        const double straight = (t[i + 1] - t[i]).norm() - c[i].tangent - c[i + 1].tangent;
        if (straight < -kLen) throw bad("bend radius " + num(R) + " does not fit into segment " + std::to_string(i + 1));
    }
    std::vector<Vec3> trace = t;
    const Vec3 first = (t[1] - t[0]).normalized(), last = (t.back() - t[t.size() - 2]).normalized();
    const double cutA = g.endFitting(spec.start, p, t.front(), -first);
    const double cutB = g.endFitting(spec.end, p, t.back(), last);
    const std::size_t n = t.size();
    const double headFree = (t[1] - t[0]).norm() - c[1].tangent - cutA - (n == 2 ? cutB : 0.0);
    const double tailFree = (t[n - 1] - t[n - 2]).norm() - c[n - 2].tangent - cutB - (n == 2 ? cutA : 0.0);
    if (headFree <= kLen || tailFree <= kLen) throw bad("an end fitting does not fit into the end segment");
    trace.front() += first * cutA;
    trace.back() -= last * cutB;

    output::SharpPolyline poly;
    for (const Vec3& q : trace) poly.points.push_back({q.x(), q.y(), q.z()});
    for (std::size_t i = 1; i + 1 < trace.size(); ++i) {
        poly.radius.push_back(R);
        poly.bend_no.push_back(static_cast<int>(i));
    }
    LraTable table;
    try {
        table.rows = output::lra_from_polyline(poly);
    } catch (const output::OutputError& e) {
        throw bad(e.what());
    }
    double length = 0.0;
    for (const output::LraRow& row : table.rows) length += row.L + row.radius * row.angle * kPi / 180.0;
    table.length = length;

    RouteItem item;
    item.kind = trace.size() > 2 ? ItemKind::BentPipe : ItemKind::Pipe;
    item.name = "Труба " + sizeName(p, spec.pipe.standard) + " " + standardName(spec.pipe.standard) + ", L = " + num(length) +
                (trace.size() > 2 ? ", гнутая R" + num(R) : "");
    item.D = p.D;
    item.s = p.s;
    item.R = R;
    item.length = length;
    if (trace.size() > 2) {
        item.trace = trace;
    } else {
        item.origin = trace.front();
        item.z = first;
        item.x = Planner::perpendicular(first);
    }
    table.pipe = g.add(std::move(item)).role;
    for (std::size_t i = 0; i + 1 < trace.size(); ++i) {
        const double a = i == 0 ? 0.0 : c[i].tangent, b = i + 2 == trace.size() ? 0.0 : c[i + 1].tangent;
        const Vec3 d = (trace[i + 1] - trace[i]).normalized();
        g.supports(p, trace[i] + d * a, d, (trace[i + 1] - trace[i]).norm() - a - b);
    }
    g.plan.lra = std::move(table);
    g.plan.axisLength = length;
}

void fittingsPlan(Planner& g, const std::vector<Vec3>& t) {
    const RouteSpec& spec = g.spec;
    const std::size_t segments = t.size() - 1;
    auto check = [&](int segment) {
        if (segment < 0 || static_cast<std::size_t>(segment) >= segments)
            throw bad("there is no segment " + std::to_string(segment) + " in the trace");
    };
    for (const BranchSpec& b : spec.branches) check(b.segment);
    for (const ReducerSpec& r : spec.reducers) check(r.segment);

    PipeSize p = g.size(spec.pipe.size);
    PipeSize start = p;
    double cutIn = 0.0;  // taken from the start of the current segment, mm
    const Vec3 first = (t[1] - t[0]).normalized();
    cutIn = g.endFitting(spec.start, start, t.front(), -first);

    for (std::size_t i = 0; i < segments; ++i) {
        const Vec3 dir = (t[i + 1] - t[i]).normalized();
        const double length = (t[i + 1] - t[i]).norm();
        // Features of the segment in the order of their positions.
        struct Feature { double at; const BranchSpec* branch; const ReducerSpec* reducer; };
        std::vector<Feature> features;
        for (const BranchSpec& b : spec.branches)
            if (static_cast<std::size_t>(b.segment) == i) features.push_back({b.at, &b, nullptr});
        for (const ReducerSpec& r : spec.reducers)
            if (static_cast<std::size_t>(r.segment) == i) features.push_back({r.at, nullptr, &r});
        std::sort(features.begin(), features.end(), [](const Feature& a, const Feature& b) { return a.at < b.at; });

        double pos = cutIn;  // end of the last fitting along the segment
        g.holes.clear();
        // Set-on branches do not cut the run: their holes go into the pipe that covers them.
        double runD = p.D, runS = p.s;
        for (const Feature& f : features) {
            if (f.reducer) {
                const PipeSize q = g.size(f.reducer->size);
                runD = q.D;
                runS = q.s;
                continue;
            }
            const BranchSpec& b = *f.branch;
            if (!(b.direction.norm() > kLen)) throw bad("the branch direction is zero");
            const Vec3 side = b.direction.normalized();
            const double cosine = side.dot(dir);
            const double degrees = std::acos(std::min(1.0, std::abs(cosine))) * 180 / kPi;
            if (std::abs(degrees - 90) <= slopeTolerance(spec.slope)) continue;  // a tee
            if (degrees < 30 - 1e-6) throw bad("a branch must be at least 30 degrees to the run");
            const PipeSize q = b.size.empty() ? g.size(spec.pipe.size) : g.size(b.size);
            const double sine = std::sqrt(1 - cosine * cosine);
            const double shift = runD / 2 * cosine / sine, half = q.D / 2 / sine;
            g.holes.push_back({b.at, b.at + shift - half, b.at + shift + half, side, std::min(q.D / 2 - q.s, runD / 2 - runS)});
        }
        for (const Feature& f : features) {
            if (f.branch) {
                const BranchSpec& b = *f.branch;
                if (!(b.direction.norm() > kLen)) throw bad("the branch direction is zero");
                Vec3 side = b.direction.normalized();
                const double cosine = side.dot(dir);
                const double phi = std::acos(std::min(1.0, std::abs(cosine))) * 180 / kPi;
                const PipeSize q = b.size.empty() ? p : g.size(b.size);
                if (q.D > p.D + kLen) throw bad("the branch of a tee cannot be larger than the run");
                const Vec3 centre = t[i] + dir * b.at;
                if (std::abs(phi - 90) > slopeTolerance(spec.slope)) {
                    // Set-on branch: it starts where its axis leaves the surface of the run.
                    const double sine = std::sqrt(1 - cosine * cosine);
                    const double exit = p.D / 2 / sine;
                    const Vec3 end = centre + side * b.length;
                    const double cut = g.endFitting(b.end, q, end, side);
                    const double length = b.length - exit - cut;
                    if (length <= q.D / 2 * std::abs(cosine) / sine + kLen) throw bad("the branch is shorter than its fittings");
                    const std::string angle = num(phi);
                    RouteItem item;
                    item.kind = ItemKind::Pipe;
                    item.name = "Труба " + sizeName(q, spec.pipe.standard) + " " + standardName(spec.pipe.standard) +
                                ", L = " + num(length) + ", врезка " + angle + "°";
                    item.D = q.D;
                    item.s = q.s;
                    item.length = length;
                    item.origin = centre + side * exit;
                    item.z = side;
                    // x lies in the plane of the branch and the run, so that equal saddles share one model.
                    item.x = ((cosine < 0 ? Vec3(-dir) : dir) - side * std::abs(cosine)).normalized();
                    item.runD = p.D;
                    item.branchAngle = phi;
                    g.add(std::move(item));
                    const std::string name = "Врезка " + sizeName(q, spec.pipe.standard) + " в " + sizeName(p, spec.pipe.standard) +
                                             " под " + angle + "°";
                    auto found = std::find_if(g.plan.setOns.begin(), g.plan.setOns.end(), [&](const auto& x) { return x.first == name; });
                    if (found == g.plan.setOns.end()) g.plan.setOns.emplace_back(name, 1);
                    else ++found->second;
                    g.plan.notes.push_back({"Ответвление под " + angle + "° выполняется врезкой: седловой торец и отверстие в магистрали",
                                            "The branch at " + angle + " degrees is a set-on branch: saddle cut end and a hole in the run"});
                    g.plan.axisLength += b.length - exit;
                    continue;
                }
                const auto row = teeFor(p.D);
                if (!row) throw unsupported("GOST 17376 has no tee for the diameter " + num(p.D));
                side = (side - dir * cosine).normalized();  // on a sloped run the branch stays normal to it
                g.straight(p, t[i] + dir * pos, dir, b.at - row->C - pos, pos);
                RouteItem tee;
                tee.kind = ItemKind::Tee;
                tee.name = "Тройник " + sizeName(p, spec.pipe.standard) +
                           (q.D < p.D - kLen ? "-" + sizeName(q, spec.pipe.standard) : "") + " ГОСТ 17376-2001";
                tee.D = p.D;
                tee.s = p.s;
                tee.D2 = q.D;
                tee.s2 = q.s;
                tee.C = row->C;
                tee.M = row->M;
                tee.length = 2 * row->C;
                tee.origin = centre;
                tee.z = dir;
                tee.x = side;
                g.add(std::move(tee));
                pos = b.at + row->C;
                // Branch: straight pipe from the tee to the branch end.
                const Vec3 end = centre + side * b.length;
                const double cut = g.endFitting(b.end, q, end, side);
                if (b.length <= row->M + cut + kLen) throw bad("the branch is shorter than its fittings");
                g.straight(q, centre + side * row->M, side, b.length - row->M - cut);
                g.plan.axisLength += b.length;
            } else {
                const ReducerSpec& r = *f.reducer;
                const PipeSize q = g.size(r.size);
                const PipeSize& large = q.D > p.D ? q : p;
                const PipeSize& small = q.D > p.D ? p : q;
                if (large.D - small.D < kLen) throw bad("a reducer needs a different diameter");
                if (small.D < 0.45 * large.D) throw unsupported("GOST 17378 has no reducer " + num(large.D) + " - " + num(small.D));
                const auto row = reducerFor(large.D);
                if (!row) throw unsupported("GOST 17378 has no reducer for the diameter " + num(large.D));
                g.straight(p, t[i] + dir * pos, dir, r.at - pos, pos);
                RouteItem item;
                item.kind = ItemKind::Reducer;
                item.name = "Переход К-" + sizeName(large, spec.pipe.standard) + "-" + sizeName(small, spec.pipe.standard) +
                            " ГОСТ 17378-2001";
                item.D = large.D;
                item.s = large.s;
                item.D2 = small.D;
                item.s2 = small.s;
                item.length = row->H;
                const bool shrinking = q.D < p.D;  // the large end of the model is at its origin
                item.origin = t[i] + dir * (shrinking ? r.at : r.at + row->H);
                item.z = shrinking ? dir : -dir;
                item.x = Planner::perpendicular(dir);
                g.add(std::move(item));
                pos = r.at + row->H;
                p = q;
            }
        }

        if (i + 1 < segments) {
            const Vec3 next = (t[i + 2] - t[i + 1]).normalized();
            const double angle = std::atan2(dir.cross(next).norm(), dir.dot(next));
            const double degrees = angle * 180 / kPi;
            const double tolerance = slopeTolerance(spec.slope);
            const auto row = elbowFor(p.D);
            if (!row) throw unsupported("GOST 17375 has no elbow for the diameter " + num(p.D) + ": use the bent mode");
            const double tangent = row->R * std::tan(angle / 2);
            const bool chain = degrees > 90 + tolerance;  // a 90 degree elbow and the rest, in one plane
            if (chain && (tangent > length - pos + kLen || tangent > (t[i + 2] - t[i + 1]).norm() + kLen))
                throw bad("the elbows of a turn of " + num(degrees) + " degrees need " + num(tangent) +
                          " mm of each segment next to the corner");
            g.straight(p, t[i] + dir * pos, dir, length - tangent - pos, pos);
            const Vec3 normal = turnNormal(dir, next);
            Vec3 origin = t[i + 1] - dir * tangent, heading = dir, inward = normal;
            const std::vector<double> parts = chain ? std::vector<double>{90.0, degrees - 90.0} : std::vector<double>{degrees};
            for (const double turn : parts) {
                double standard = 0.0;
                for (const double a : {30.0, 45.0, 60.0, 90.0})
                    if (std::abs(turn - a) <= tolerance) standard = a;
                const double nominal = standard != 0.0 ? standard : turn;
                RouteItem elbow;
                elbow.kind = ItemKind::Elbow;
                elbow.name = "Отвод " + num(nominal) + "°-" + sizeName(p, spec.pipe.standard) + " ГОСТ 17375-2001";
                if (standard == 0.0) {
                    const double blank = turn < 45 ? 45 : turn < 60 ? 60 : 90;
                    elbow.name += " (обрезать из " + num(blank) + "°)";
                    g.plan.notes.push_back({"Отвод на " + num(turn) + "° не стандартный: обрезается из отвода " + num(blank) + "°",
                                            "A " + num(turn) + " degree elbow is not standard: cut it from a " + num(blank) + " degree one"});
                }
                elbow.D = p.D;
                elbow.s = p.s;
                elbow.R = row->R;
                elbow.angle = turn;
                elbow.nominalAngle = nominal;
                const double rad = turn * kPi / 180;
                elbow.length = row->R * rad;
                elbow.origin = origin;
                elbow.z = heading;
                elbow.x = inward;
                g.plan.axisLength += elbow.length;
                g.add(std::move(elbow));
                // The next elbow of the chain starts where this one ends, along its tangent.
                origin += heading * (row->R * std::sin(rad)) + inward * (row->R * (1 - std::cos(rad)));
                const Vec3 h = heading * std::cos(rad) + inward * std::sin(rad);
                inward = inward * std::cos(rad) - heading * std::sin(rad);
                heading = h;
            }
            g.plan.axisLength -= 2 * tangent;
            cutIn = tangent;
        } else {
            const double cut = g.endFitting(spec.end, p, t.back(), dir);
            g.straight(p, t[i] + dir * pos, dir, length - cut - pos, pos);
        }
        for (const Planner::PendingHole& h : g.holes)
            if (!h.placed) throw bad("a set-on branch does not fit between the fittings of segment " + std::to_string(i + 1));
        g.plan.axisLength += length;
    }
}

}  // namespace

Result<RouteSpec> parseRoute(const std::string& text) {
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded()) return Error{ErrorCode::InvalidInput, "route parameters must be a JSON object"};
    try {
        return parse(j);
    } catch (const Error& e) {
        return e;
    } catch (const json::exception& e) {
        return Error{ErrorCode::InvalidInput, std::string("route parameters: ") + e.what()};
    }
}

std::string routeToJson(const RouteSpec& r) {
    json j;
    j["mode"] = r.mode == RouteMode::Bent ? "bent" : "fittings";
    j["pipe"] = {{"standard", toString(r.pipe.standard)}, {"size", r.pipe.size}};
    j["bendRadius"] = r.bendRadius;
    j["material"] = r.material;
    j["pressure"] = r.pressure;
    json points = json::array();
    for (const Vec3& p : r.points) points.push_back(vec(p));
    if (r.source == SourceKind::Points) j["source"] = {{"type", "points"}, {"points", points}};
    else if (r.source == SourceKind::Ports) {
        j["source"] = {{"type", "ports"}, {"from", portJson(r.from)}, {"to", portJson(r.to)}, {"lead", r.lead}, {"via", points}};
        if (r.avoid) j["source"]["avoid"] = {{"clearance", r.avoid->clearance}, {"step", r.avoid->step}};
    } else
        j["source"] = {{"type", "sketch3d"}, {"component", r.sketchComponent}, {"feature", r.sketchFeature}};
    j["start"] = kEnds[static_cast<int>(r.start)];
    j["end"] = kEnds[static_cast<int>(r.end)];
    json branches = json::array(), reducers = json::array();
    for (const BranchSpec& b : r.branches) {
        json x = {{"segment", b.segment}, {"at", b.at}, {"direction", vec(b.direction)}, {"length", b.length},
                  {"end", kEnds[static_cast<int>(b.end)]}};
        if (!b.size.empty()) x["size"] = b.size;
        branches.push_back(std::move(x));
    }
    for (const ReducerSpec& s : r.reducers) reducers.push_back({{"segment", s.segment}, {"at", s.at}, {"size", s.size}});
    j["branches"] = branches;
    j["reducers"] = reducers;
    if (r.slope != 0) j["slope"] = r.slope;
    if (r.supports) j["supports"] = {{"spacing", r.supports->spacing}, {"endOffset", r.supports->endOffset}};
    if (r.autoUpdate) j["autoUpdate"] = *r.autoUpdate;
    if (r.built) {
        auto list = [](const std::vector<Vec3>& v) {
            json a = json::array();
            for (const Vec3& p : v) a.push_back(vec(p));
            return a;
        };
        j["built"] = {{"ends", list(r.built->ends)}};
        if (!r.built->path.empty()) j["built"]["path"] = list(r.built->path);
        if (!r.built->error.empty()) j["built"]["error"] = r.built->error;
    }
    return j.dump();
}

std::vector<Vec3> routeBetweenPorts(const Vec3& a, const Vec3& dirA, const Vec3& b, const Vec3& dirB, double lead,
                                    const std::vector<Vec3>& via) {
    const Vec3 p = a + dirA.normalized() * lead, q = b + dirB.normalized() * lead;
    std::vector<Vec3> out{a, p};
    if (via.empty()) {
        Vec3 c = p;
        for (int axis = 0; axis < 3; ++axis) {
            c[axis] = q[axis];
            out.push_back(c);
        }
    } else {
        out.insert(out.end(), via.begin(), via.end());
        out.push_back(q);
    }
    out.push_back(b);
    return out;
}

Result<RoutePlan> planRoute(const RouteSpec& spec, const std::vector<Vec3>& trace) {
    try {
        Planner g{spec, {}, {}};
        const std::vector<Vec3> t = simplify(sloped(trace, spec.slope, spec.source == SourceKind::Ports));
        g.plan.mode = spec.mode;
        g.plan.trace = t;
        if (spec.mode == RouteMode::Bent) bentPlan(g, t);
        else fittingsPlan(g, t);
        if (g.shortPipe)
            g.plan.notes.push_back({"Трубы короче двух отступов опор остались без опор",
                                    "Pipes shorter than two support end offsets have no supports"});
        if (g.supportOnHole)
            g.plan.notes.push_back({"Опора попадает на врезку: измените шаг или отступ опор",
                                    "A support falls on a set-on branch: change the support spacing or end offset"});
        return std::move(g.plan);
    } catch (const Error& e) {
        return e;
    }
}

std::string specificationCsv(const PipelineSpec& spec, bool russian) {
    std::string out = russian ? "Наименование;Кол.;Длина, мм;Масса, кг\n" : "Name;Qty;Length, mm;Mass, kg\n";
    auto f = [](double v) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.3f", v);
        return std::string(buf);
    };
    for (const SpecRow& r : spec.rows)
        out += r.name + ";" + std::to_string(r.quantity) + ";" + (r.length > 0 ? f(r.length) : "") + ";" + f(r.mass) + "\n";
    out += std::string(russian ? "Итого" : "Total") + ";;" + f(spec.pipeLength) + ";" + f(spec.mass) + "\n";
    return out;
}

std::string lraCsv(const LraTable& table, bool russian) {
    return (russian ? "# Таблица гибки: " : "# Bending table: ") + table.pipe + "\n" + output::lra_csv(table.rows);
}

}  // namespace bendcore::assembly_v2::piping
