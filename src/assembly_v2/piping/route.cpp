// Geometry of a pipeline route (docs/assembly/PIPING.md): parameters, the trace, elbows, tees, reducers,
// ends, bent tube with its LRA table (through the tube module, bend_output.hpp).

#include <bendcore/assembly_v2/piping.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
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

RouteSpec parse(const json& j) {
    onlyKeys(j, "route", {"mode", "pipe", "bendRadius", "material", "pressure", "source", "start", "end", "branches", "reducers"});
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
        onlyKeys(s, "source", {"type", "from", "to", "lead", "via"});
        r.source = SourceKind::Ports;
        if (!s.contains("from") || !s.contains("to")) throw bad("a route by ports needs from and to");
        r.from = portFrom(s.at("from"), "from");
        r.to = portFrom(s.at("to"), "to");
        if (s.contains("lead")) r.lead = number(s.at("lead"), "lead");
        if (r.lead <= 0) throw bad("the straight length at a port must be positive");
        if (s.contains("via")) points("via");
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
    return r;
}

// ---- plan

struct Planner {
    const RouteSpec& spec;
    RoutePlan plan;
    std::map<ItemKind, int> counters;

    RouteItem& add(RouteItem item) {
        static constexpr const char* kRoles[] = {"Труба", "Труба", "Отвод", "Тройник", "Переход", "Заглушка", "Фланец"};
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

    void straight(const PipeSize& p, const Vec3& from, const Vec3& dir, double length) {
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
        add(std::move(item));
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
        for (const Feature& f : features) {
            if (f.branch) {
                const BranchSpec& b = *f.branch;
                const auto row = teeFor(p.D);
                if (!row) throw unsupported("GOST 17376 has no tee for the diameter " + num(p.D));
                if (!(b.direction.norm() > kLen)) throw bad("the branch direction is zero");
                const Vec3 side = b.direction.normalized();
                if (std::abs(side.dot(dir)) > 1e-6) throw bad("a tee branch must be perpendicular to the run");
                const PipeSize q = b.size.empty() ? p : g.size(b.size);
                if (q.D > p.D + kLen) throw bad("the branch of a tee cannot be larger than the run");
                const Vec3 centre = t[i] + dir * b.at;
                g.straight(p, t[i] + dir * pos, dir, b.at - row->C - pos);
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
                g.straight(p, t[i] + dir * pos, dir, r.at - pos);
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
            if (degrees > 90 + 1e-6) throw unsupported("a turn of " + num(degrees) + " degrees needs more than one elbow: add a trace point");
            const auto row = elbowFor(p.D);
            if (!row) throw unsupported("GOST 17375 has no elbow for the diameter " + num(p.D) + ": use the bent mode");
            const double tangent = row->R * std::tan(angle / 2);
            g.straight(p, t[i] + dir * pos, dir, length - tangent - pos);
            double standard = 0.0;
            for (const double a : {30.0, 45.0, 60.0, 90.0})
                if (std::abs(degrees - a) < 1e-6) standard = a;
            RouteItem elbow;
            elbow.kind = ItemKind::Elbow;
            elbow.name = "Отвод " + num(degrees) + "°-" + sizeName(p, spec.pipe.standard) + " ГОСТ 17375-2001";
            if (standard == 0.0) {
                const double blank = degrees < 45 ? 45 : degrees < 60 ? 60 : 90;
                elbow.name += " (обрезать из " + num(blank) + "°)";
                g.plan.notes.push_back({"Отвод на " + num(degrees) + "° не стандартный: обрезается из отвода " + num(blank) + "°",
                                        "A " + num(degrees) + " degree elbow is not standard: cut it from a " + num(blank) + " degree one"});
            }
            elbow.D = p.D;
            elbow.s = p.s;
            elbow.R = row->R;
            elbow.angle = degrees;
            elbow.length = row->R * angle;
            elbow.origin = t[i + 1] - dir * tangent;
            elbow.z = dir;
            elbow.x = turnNormal(dir, next);
            g.plan.axisLength += elbow.length - 2 * tangent;
            g.add(std::move(elbow));
            cutIn = tangent;
        } else {
            const double cut = g.endFitting(spec.end, p, t.back(), dir);
            g.straight(p, t[i] + dir * pos, dir, length - cut - pos);
        }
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
    else if (r.source == SourceKind::Ports)
        j["source"] = {{"type", "ports"}, {"from", portJson(r.from)}, {"to", portJson(r.to)}, {"lead", r.lead}, {"via", points}};
    else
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
        const std::vector<Vec3> t = simplify(trace);
        g.plan.mode = spec.mode;
        g.plan.trace = t;
        if (spec.mode == RouteMode::Bent) bentPlan(g, t);
        else fittingsPlan(g, t);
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
