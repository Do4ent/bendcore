// Stage D1b families: O-rings GOST 9833, split pins GOST 397 / ISO 1234, rivets GOST 10299 and
// 10300, tab lock washers GOST 13463, set screws GOST 1476-1479, slotted and castle nuts GOST 5918
// and Woodruff keys GOST 24071. All table values are written from memory and require checking
// (docs/qa/STANDARD_TABLES_CHECKLIST.md). docs/assembly/FASTENERS.md, section 14.

#include "families_geometry.hpp"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <GC_MakeArcOfCircle.hxx>

namespace bendcore::assembly_v2::fasteners::detail {
namespace {

using kernel::ErrorCode;

std::string times(const std::string& a, const std::string& b) { return a + "\xC3\x97" + b; }

template <typename Row>
const Row* rowByKey(const std::vector<Row>& rows, const std::string& key) {
    for (const Row& r : rows)
        if (r.key() == key) return &r;
    return nullptr;
}

template <typename Row>
std::vector<std::string> keysOf(const std::vector<Row>& rows) {
    std::vector<std::string> out;
    for (const Row& r : rows) out.push_back(r.key());
    return out;
}

// Members of a preferred length series within [lo, hi].
std::vector<double> seriesWithin(double lo, double hi) {
    static const double series[] = {4,  5,  6,  8,  10, 12, 14, 16, 18,  20,  22,  25,  28,  30,
                                    32, 35, 36, 40, 45, 50, 55, 56, 60,  63,  70,  71,  80,  90,
                                    100, 110, 112, 120, 125, 140, 160, 180, 200, 224, 250, 280};
    std::vector<double> out;
    for (double l : series)
        if (l >= lo - 1e-9 && l <= hi + 1e-9) out.push_back(l);
    return out;
}

double nearestLength(const std::vector<double>& list, double want) {
    double best = list.front();
    for (double l : list)
        if (std::abs(l - want) < std::abs(best - want)) best = l;
    return best;
}

// ---------------------------------------------------------------- O-rings GOST 9833

struct GostRingRow {
    int d, D, s;  // shaft, bore, section code (tenths of mm)
    double d1;    // inner diameter of the ring
    std::string key() const {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%03d-%03d-%02d", d, D, s);
        return buf;
    }
};

const std::vector<GostRingRow>& gostRings() {
    static const std::vector<GostRingRow> t{
        {10, 13, 19, 9.8},  {12, 15, 19, 11.8}, {14, 17, 19, 13.8}, {15, 19, 25, 14.5}, {18, 22, 25, 17.5},
        {20, 24, 25, 19.5}, {20, 25, 30, 19.5}, {25, 30, 30, 24.5}, {30, 35, 30, 29.5}, {30, 36, 36, 29.2},
        {35, 41, 36, 34.2}, {40, 46, 36, 38.5}, {45, 51, 36, 43.5}, {50, 58, 46, 49},   {55, 63, 46, 53.5},
        {60, 70, 58, 58.5}, {70, 80, 58, 68},   {80, 90, 58, 78}};
    return t;
}

double ringSection(int code) { return code / 10.0; }

std::vector<std::string> ringKeys() { return keysOf(gostRings()); }
Dims ringDims(const std::string& key) {
    const auto* r = rowByKey(gostRings(), key);
    if (!r) return {};
    return {{"d", double(r->d)}, {"D", double(r->D)}, {"d1", r->d1}, {"d2", ringSection(r->s)}};
}

void buildGostRing(StandardPart& p, const std::string& key, double) {
    const Dims dims = ringDims(key);
    const double d1 = dimOf(dims, "d1"), d2 = dimOf(dims, "d2");
    BRepPrimAPI_MakeTorus torus((d1 + d2) / 2, d2 / 2);
    p.shape = torus.Shape();
    const std::string designation = "Кольцо " + key + "-2-2 ГОСТ 18829-73 / ГОСТ 9833-73";
    p.elementMap = namePartFaces(
        p.shape, "ORing", [](const PartFace&) -> FaceRole { return {"Surface"}; }, {"Surface"},
        partAttributes("o-ring", designation, dims));
    finishPart(p, "Кольцо уплотнительное", designation, "", "Резина группы 2 ГОСТ 18829-73", kRubberDensity);
    // No planar or cylindrical face: the axis reference is the seam circle of the torus.
    const auto edges = p.elementMap->records(modeling::ElementKind::Edge).size();
    for (std::size_t i = 0; i < edges && p.mateReferences.empty(); ++i) {
        BRepAdaptor_Curve c(TopoDS::Edge(p.elementMap->element(modeling::ElementKind::Edge, i)));
        if (c.GetType() != GeomAbs_Circle || std::abs(c.Circle().Axis().Direction().Z()) < 1 - 1e-9) continue;
        PartMateReference ref;
        ref.name = kAxisReference;
        ref.kind = ElementKind::Edge;
        ref.index = static_cast<std::uint32_t>(i);
        ref.use = EntityUse::Axis;
        p.mateReferences.push_back(ref);
    }
    if (p.mateReferences.empty()) partFail(ErrorCode::OperationFailed, "standard part face role 'ORing:Axis' not found");
    p.dimensions = dims;
}

// ---------------------------------------------------------------- split pins

struct PinRow {
    double d;   // nominal (hole) diameter
    double d1;  // wire diameter (maximum)
    double c;   // width of the eye
    double a;   // extension of the long leg
    std::string key() const { return numberKey(d); }
};

const std::vector<PinRow>& splitPins() {
    static const std::vector<PinRow> t{{1, 0.9, 1.8, 1.6},  {1.2, 1.0, 2.0, 2.5}, {1.6, 1.4, 2.8, 2.5},
                                       {2, 1.8, 3.6, 2.5},  {2.5, 2.3, 4.6, 2.5}, {3.2, 2.9, 5.8, 3.2},
                                       {4, 3.7, 7.4, 4},    {5, 4.6, 9.2, 4},     {6.3, 5.9, 11.8, 4},
                                       {8, 7.5, 15, 4}};
    return t;
}

std::vector<std::string> pinKeys() { return keysOf(splitPins()); }
Dims pinDims(const std::string& key) {
    const auto* r = rowByKey(splitPins(), key);
    if (!r) return {};
    return {{"d", r->d}, {"d1", r->d1}, {"c", r->c}, {"a", r->a}};
}
std::vector<double> pinLengths(const std::string& key) {
    const auto* r = rowByKey(splitPins(), key);
    return seriesWithin(r->d * 5, r->d * 20 + 20);
}
double pinDefaultLength(const std::string& key) { return nearestLength(pinLengths(key), rowByKey(splitPins(), key)->d * 8); }

// The wire is two legs of half round section (flat sides face each other with the gap 2g) joined
// by the eye. The path (inner flat line) lies in the XZ plane, z = 0 is under the eye.
void buildSplitPin(StandardPart& p, const std::string& key, double length, bool gost) {
    const PinRow& row = *rowByKey(splitPins(), key);
    const double rw = row.d1 / 2, g = 0.01, rn = 1.5 * rw, ri = row.c / 2 - rw;
    const double zc = std::sqrt((ri + rn) * (ri + rn) - (g + rn) * (g + rn));
    const double beta = std::atan2(zc, g + rn);

    // Half disk at point P of the path: diameter along Y, bulging toward the right side n of the
    // tangent in the XZ plane.
    auto section = [&](double x, double z, double tx, double tz) {
        const gp_Pnt P(x, 0, z), A(x, rw, z), B(x, -rw, z), M(x + tz * rw, 0, z - tx * rw);
        GC_MakeArcOfCircle arc(A, M, B);
        BRepBuilderAPI_MakeEdge e1(arc.Value()), e2(B, A);
        BRepBuilderAPI_MakeWire w(e1.Edge(), e2.Edge());
        return BRepBuilderAPI_MakeFace(w.Wire(), true).Face();
    };
    auto line = [&](double x, double z0, double z1) {
        return BRepPrimAPI_MakePrism(section(x, z0, 0, z1 > z0 ? 1 : -1), gp_Vec(0, 0, z1 - z0)).Shape();
    };
    // Right turn: rotation about +Y; left turn: about -Y.
    auto arc = [&](double x, double z, double tx, double tz, double cx, double cz, double angle, bool right) {
        BRepPrimAPI_MakeRevol rev(section(x, z, tx, tz), gp_Ax1(gp_Pnt(cx, 0, cz), right ? gp::DY() : -gp::DY()), angle);
        return rev.Shape();
    };
    const double ux = (g + rn) / (ri + rn), uz = zc / (ri + rn);  // eye centre -> first tangent point
    const double tx = ri * ux, tz = zc - ri * uz;
    TopoDS_Shape s = line(g, -(length + row.a), 0);
    s = fuseShapes(s, arc(g, 0, 0, 1, g + rn, 0, beta, true), "split pin");
    s = fuseShapes(s, arc(tx, tz, std::sin(beta), std::cos(beta), 0, zc, kPiD + 2 * beta, false), "split pin");
    s = fuseShapes(s, arc(-tx, tz, std::sin(beta), -std::cos(beta), -(g + rn), 0, beta, true), "split pin");
    s = fuseShapes(s, line(-g, 0, -length), "split pin");
    p.shape = singleSolid(s, "split pin");

    Dims dims = pinDims(key);
    dims.emplace_back("l", length);
    const std::string size = times(gostNumber(row.d), gostNumber(length));
    const std::string designation = gost ? "Шплинт " + size + " ГОСТ 397-79" : "Шплинт ISO 1234 - " + size;
    p.elementMap = namePartFaces(
        p.shape, "SplitPin",
        [&](const PartFace& f) -> FaceRole {
            if (f.type == GeomAbs_Cylinder && nearly(f.radius, rw) && f.centroid.X() > 0 && f.centroid.Z() < 0) return {"Leg"};
            return {};
        },
        {"Leg"}, partAttributes("split-pin", designation, dims));
    finishPart(p, "Шплинт", designation, "", "Сталь низкоуглеродистая", kSteelDensity);
    setReferences(p, "SplitPin", "Leg", "");
    p.dimensions = dims;
}
void buildSplitPinGost(StandardPart& p, const std::string& key, double length) { buildSplitPin(p, key, length, true); }
void buildSplitPinIso(StandardPart& p, const std::string& key, double length) { buildSplitPin(p, key, length, false); }

// ---------------------------------------------------------------- rivets

struct RivetRow {
    double d, D, H;  // shank, head diameter, head height
    std::string key() const { return numberKey(d); }
};

const std::vector<RivetRow>& roundRivets() {
    static const std::vector<RivetRow> t{{2, 3.5, 1.2}, {2.5, 4.4, 1.5}, {3, 5.3, 1.8}, {4, 7.1, 2.4},
                                         {5, 8.8, 3},   {6, 11, 3.6},    {8, 14, 4.8},  {10, 16, 6}};
    return t;
}
const std::vector<RivetRow>& countersunkRivets() {
    static const std::vector<RivetRow> t{{2, 3.9, 1},   {2.5, 4.5, 1.2}, {3, 5.2, 1.4}, {4, 7, 2},
                                         {5, 8.8, 2.5}, {6, 10.3, 3},    {8, 13.9, 4},  {10, 17, 4.8}};
    return t;
}

Dims rivetDimsFrom(const std::vector<RivetRow>& rows, const std::string& key) {
    const auto* r = rowByKey(rows, key);
    if (!r) return {};
    return {{"d", r->d}, {"D", r->D}, {"H", r->H}};
}
std::vector<double> rivetLengthsFor(const std::string& key) {
    const double d = std::stod(key);
    return seriesWithin(std::max(4.0, 1.5 * d), 12 * d);
}
double rivetDefaultFor(const std::string& key) { return nearestLength(rivetLengthsFor(key), 4 * std::stod(key)); }

std::vector<std::string> roundKeys() { return keysOf(roundRivets()); }
std::vector<std::string> countersunkKeys() { return keysOf(countersunkRivets()); }
Dims roundDims(const std::string& key) { return rivetDimsFrom(roundRivets(), key); }
Dims countersunkDims(const std::string& key) { return rivetDimsFrom(countersunkRivets(), key); }

void finishRivet(StandardPart& p, const std::string& designation, const Dims& dims, double r, double seatZ) {
    p.elementMap = namePartFaces(
        p.shape, "Rivet",
        [&](const PartFace& f) -> FaceRole {
            if (f.type == GeomAbs_Cylinder && nearly(f.radius, r)) return {"Shank"};
            if (f.type == GeomAbs_Plane && std::abs(f.centroid.Z() - seatZ) < 1e-7) return {"Seat"};
            return {};
        },
        {"Shank", "Seat"}, partAttributes("rivet", designation, dims));
    finishPart(p, "Заклёпка", designation, "", "Сталь Ст2 ГОСТ 10299-80", kSteelDensity);
    setReferences(p, "Rivet", "Shank", "Seat");
    p.dimensions = dims;
}

// Semi-round head: a spherical segment above z = 0, the shank below; l does not include the head.
void buildRoundRivet(StandardPart& p, const std::string& key, double length) {
    const RivetRow& row = *rowByKey(roundRivets(), key);
    const double r = row.d / 2, A = row.D / 2, H = row.H, R = (A * A + H * H) / (2 * H), c = H - R;
    const double mid = (std::atan2(-c, A) + kPiD / 2) / 2;  // angle of the arc middle from the sphere centre
    std::vector<ProfileVertex> v{{0, -length}, {r, -length}, {r, 0}, {A, 0}, {0, H}};
    v[3].arc = true;
    v[3].viaR = R * std::cos(mid);
    v[3].viaZ = c + R * std::sin(mid);
    p.shape = revolveProfile(v, "rivet");
    Dims dims = roundDims(key);
    dims.emplace_back("l", length);
    finishRivet(p, "Заклёпка " + times(gostNumber(row.d), gostNumber(length)) + " ГОСТ 10299-80", dims, r, 0);
}

// Countersunk head: the flat face at z = 0, the shank below; l includes the head.
void buildCountersunkRivet(StandardPart& p, const std::string& key, double length) {
    const RivetRow& row = *rowByKey(countersunkRivets(), key);
    const double r = row.d / 2, A = row.D / 2;
    p.shape = revolveProfile({{0, 0}, {A, 0}, {r, -row.H}, {r, -length}, {0, -length}}, "countersunk rivet");
    Dims dims = countersunkDims(key);
    dims.emplace_back("l", length);
    finishRivet(p, "Заклёпка " + times(gostNumber(row.d), gostNumber(length)) + " ГОСТ 10300-80", dims, r, 0);
}

// ---------------------------------------------------------------- tab lock washers

struct LockRow {
    int size;
    double d1, D, B, L, s;  // hole, outer diameter, tab width, tab end from the axis, thickness
    std::string key() const { return std::to_string(size); }
};

const std::vector<LockRow>& lockWashers() {
    static const std::vector<LockRow> t{{5, 5.3, 17, 6, 16, 0.5},   {6, 6.4, 19, 7, 18, 0.5},  {8, 8.4, 22, 8, 20, 0.8},
                                        {10, 10.5, 26, 10, 22, 0.8}, {12, 13, 32, 12, 28, 1},   {16, 17, 40, 15, 32, 1},
                                        {20, 21, 45, 18, 36, 1},     {24, 25, 50, 20, 42, 1}};
    return t;
}

std::vector<std::string> lockKeys() { return keysOf(lockWashers()); }
Dims lockDims(const std::string& key) {
    const auto* r = rowByKey(lockWashers(), key);
    if (!r) return {};
    return {{"d1", r->d1}, {"D", r->D}, {"B", r->B}, {"L", r->L}, {"s", r->s}};
}

void buildLockWasher(StandardPart& p, const std::string& key, double) {
    const LockRow& row = *rowByKey(lockWashers(), key);
    TopoDS_Shape s = fuseShapes(cylinderShape(row.D / 2, 0, row.s), boxShape(0, -row.B / 2, 0, row.L, row.B / 2, row.s), "lock washer");
    s = cutShape(s, cylinderShape(row.d1 / 2, -1, row.s + 2), "lock washer");
    p.shape = singleSolid(s, "lock washer");
    const Dims dims = lockDims(key);
    const std::string designation = "Шайба стопорная с лапкой " + key + " ГОСТ 13463-77";
    p.elementMap = namePartFaces(
        p.shape, "LockWasher",
        [&](const PartFace& f) -> FaceRole {
            if (f.type == GeomAbs_Cylinder && nearly(f.radius, row.d1 / 2)) return {"Hole"};
            if (f.type == GeomAbs_Plane && nearly(f.centroid.Z(), 0)) return {"Seat"};
            if (f.type == GeomAbs_Plane && nearly(f.centroid.X(), row.L)) return {"TabEnd"};
            return {};
        },
        {"Hole", "Seat", "TabEnd"}, partAttributes("lock-washer-tab", designation, dims));
    finishPart(p, "Шайба стопорная", designation, "", "Сталь 08кп", kSteelDensity);
    setReferences(p, "LockWasher", "Hole", "Seat");
    p.dimensions = dims;
}

// ---------------------------------------------------------------- set screws

struct ScrewRow {
    int d;
    double n, t;   // slot width and depth
    double dp;     // diameter of the flat / dog point
    double dc;     // diameter of the cup point
    double z;      // length of the dog point
    std::string key() const { return std::to_string(d); }
};

const std::vector<ScrewRow>& setScrews() {
    static const std::vector<ScrewRow> t{{3, 0.4, 1.05, 2, 1.4, 1.75},  {4, 0.6, 1.42, 2.5, 2, 2.25},
                                         {5, 0.8, 1.63, 3.5, 2.5, 2.75}, {6, 1, 2, 4, 3, 3.25},
                                         {8, 1.2, 2.5, 5.5, 5, 4.3},     {10, 1.6, 3, 7, 6, 5.3},
                                         {12, 2, 3.6, 8.5, 8, 6.3}};
    return t;
}

enum class Point { Cone, Flat, Dog, Cup };

std::vector<std::string> screwKeys() { return keysOf(setScrews()); }

Dims screwDimsFor(const std::string& key, Point point) {
    const auto* r = rowByKey(setScrews(), key);
    if (!r) return {};
    Dims out{{"d", double(r->d)}, {"P", coarsePitch(r->d).value()}, {"n", r->n}, {"t", r->t}};
    if (point == Point::Flat || point == Point::Dog) out.emplace_back("dp", r->dp);
    if (point == Point::Dog) out.emplace_back("z", r->z);
    if (point == Point::Cup) out.emplace_back("dz", r->dc);
    if (point == Point::Cone) out.emplace_back("dt", 0.1 * r->d);
    return out;
}
Dims coneDims(const std::string& k) { return screwDimsFor(k, Point::Cone); }
Dims flatDims(const std::string& k) { return screwDimsFor(k, Point::Flat); }
Dims dogDims(const std::string& k) { return screwDimsFor(k, Point::Dog); }
Dims cupDims(const std::string& k) { return screwDimsFor(k, Point::Cup); }

std::vector<double> screwLengthsFor(const std::string& key) {
    const ScrewRow& r = *rowByKey(setScrews(), key);
    return seriesWithin(r.t + r.z + 0.5 * r.d, 8.0 * r.d);
}
double screwDefaultFor(const std::string& key) { return nearestLength(screwLengthsFor(key), 2.5 * std::stod(key)); }

void buildSetScrew(StandardPart& p, const std::string& key, double length, Point point) {
    const ScrewRow& row = *rowByKey(setScrews(), key);
    const double R = row.d / 2.0, pitch = coarsePitch(row.d).value(), c = 0.6 * pitch, L = length;
    std::vector<ProfileVertex> v{{0, 0}, {R - c, 0}, {R, c}};
    const char* standard = "";
    switch (point) {
        case Point::Cone: {
            const double rt = 0.05 * row.d;
            v.insert(v.end(), {{R, L - (R - rt)}, {rt, L}, {0, L}});
            standard = "1476-93";
            break;
        }
        case Point::Flat: {
            const double rp = row.dp / 2;
            v.insert(v.end(), {{R, L - (R - rp)}, {rp, L}, {0, L}});
            standard = "1477-93";
            break;
        }
        case Point::Dog: {
            const double rp = row.dp / 2;
            v.insert(v.end(), {{R, L - row.z - (R - rp)}, {rp, L - row.z}, {rp, L}, {0, L}});
            standard = "1478-93";
            break;
        }
        case Point::Cup: {
            const double rc = row.dc / 2;
            v.insert(v.end(), {{R, L - (R - rc)}, {rc, L}, {0, L - rc / std::sqrt(3.0)}});
            standard = "1479-93";
            break;
        }
    }
    const TopoDS_Shape body = revolveProfile(v, "set screw");
    p.shape = singleSolid(cutShape(body, boxShape(-row.n / 2, -row.d, -1, row.n / 2, row.d, row.t), "set screw"), "set screw");
    Dims dims = screwDimsFor(key, point);
    dims.emplace_back("l", length);
    const std::string designation =
        "Винт установочный " + times("М" + key, gostNumber(length)) + " ГОСТ " + standard;
    p.elementMap = namePartFaces(
        p.shape, "SetScrew",
        [&](const PartFace& f) -> FaceRole {
            if (f.type == GeomAbs_Cylinder && nearly(f.radius, R)) return {"Thread", true, f.centroid.X()};
            if (f.type == GeomAbs_Plane && nearly(f.centroid.Z(), 0)) return {"Seat", true, f.centroid.X()};
            return {};
        },
        {"Thread1", "Seat1"}, partAttributes("set-screw", designation, dims));
    finishPart(p, "Винт", designation, "", "Сталь, класс прочности 14H ГОСТ 25556-82", kSteelDensity);
    setReferences(p, "SetScrew", "Thread1", "Seat1");
    p.dimensions = dims;
}
void buildCone(StandardPart& p, const std::string& k, double l) { buildSetScrew(p, k, l, Point::Cone); }
void buildFlat(StandardPart& p, const std::string& k, double l) { buildSetScrew(p, k, l, Point::Flat); }
void buildDog(StandardPart& p, const std::string& k, double l) { buildSetScrew(p, k, l, Point::Dog); }
void buildCup(StandardPart& p, const std::string& k, double l) { buildSetScrew(p, k, l, Point::Cup); }

// ---------------------------------------------------------------- slotted and castle nuts

struct NutRow {
    int d;
    double s, m, h, n, d1;  // wrench size, height, height under the slots, slot width, crown (0 — none)
    std::string key() const { return std::to_string(d); }
};

const std::vector<NutRow>& castleNuts() {
    static const std::vector<NutRow> t{{6, 10, 7.5, 5, 2, 0},       {8, 13, 9.5, 6.5, 2.5, 0},  {10, 16, 12, 8, 2.8, 0},
                                       {12, 18, 15, 10, 3.5, 17},   {16, 24, 19, 13, 4.5, 22},  {20, 30, 22, 16, 4.5, 28},
                                       {24, 36, 27, 19, 5.5, 34}};
    return t;
}

std::vector<std::string> nutKeys() { return keysOf(castleNuts()); }
Dims nutDims(const std::string& key) {
    const auto* r = rowByKey(castleNuts(), key);
    if (!r) return {};
    const double P = coarsePitch(r->d).value();
    Dims out{{"d", double(r->d)}, {"P", P}, {"D1", r->d - 1.082532 * P}, {"s", r->s}, {"m", r->m}, {"m1", r->h}, {"n", r->n}};
    if (r->d1 > 0) out.emplace_back("d1", r->d1);
    return out;
}

void buildCastleNut(StandardPart& p, const std::string& key, double) {
    const NutRow& row = *rowByKey(castleNuts(), key);
    const Dims dims = nutDims(key);
    const double rh = dimOf(dims, "D1") / 2;
    // Hexagon with flats normal to 0, 60, ... degrees.
    const double top = row.d1 > 0 ? row.h : row.m;
    BRepBuilderAPI_MakeWire wire;
    const double Rv = row.s / std::sqrt(3.0);
    auto corner = [&](int i) {
        const double a = kPiD / 6 + i * kPiD / 3;
        return gp_Pnt(Rv * std::cos(a), Rv * std::sin(a), 0);
    };
    for (int i = 0; i < 6; ++i) wire.Add(BRepBuilderAPI_MakeEdge(corner(i), corner(i + 1)).Edge());
    TopoDS_Shape body = BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(wire.Wire(), true).Face(), gp_Vec(0, 0, top)).Shape();
    if (row.d1 > 0) body = fuseShapes(body, cylinderShape(row.d1 / 2, row.h, row.m - row.h), "castle nut");
    body = cutShape(body, cylinderShape(rh, -1, row.m + 2), "castle nut");
    for (int i = 0; i < 3; ++i)
        body = cutShape(body, rotatedZ(boxShape(-row.s, -row.n / 2, row.h, row.s, row.n / 2, row.m + 1), i * kPiD / 3),
                        "castle nut");
    p.shape = singleSolid(body, "castle nut");
    const std::string designation = "Гайка М" + key + " ГОСТ 5918-73";
    p.elementMap = namePartFaces(
        p.shape, "CastleNut",
        [&](const PartFace& f) -> FaceRole {
            if (f.type == GeomAbs_Cylinder && nearly(f.radius, rh)) return {"Hole", true, f.centroid.X()};
            if (f.type == GeomAbs_Plane && nearly(f.centroid.Z(), 0)) return {"Seat"};
            return {};
        },
        {"Hole1", "Seat"}, partAttributes("castle-nut", designation, dims));
    finishPart(p, "Гайка", designation, "", "Сталь, класс прочности 5 ГОСТ 1759.5-87", kSteelDensity);
    setReferences(p, "CastleNut", "Hole1", "Seat");
    p.dimensions = dims;
}

// ---------------------------------------------------------------- Woodruff keys

struct SegmentRow {
    double b, h, D;
    std::string key() const { return numberKey(b) + "x" + numberKey(h) + "x" + numberKey(D); }
};

const std::vector<SegmentRow>& segmentKeys() {
    static const std::vector<SegmentRow> t{{1, 1.4, 4},   {1.5, 2.6, 7}, {2, 2.6, 7},   {2, 3.7, 10},  {2.5, 3.7, 10},
                                           {3, 5, 13},    {3, 6.5, 16},  {4, 6.5, 16},  {4, 7.5, 19},  {5, 6.5, 16},
                                           {5, 7.5, 19},  {5, 9, 22},    {6, 9, 22},    {6, 10, 25},   {8, 11, 28},
                                           {10, 13, 32}};
    return t;
}

std::vector<std::string> segmentKeyNames() { return keysOf(segmentKeys()); }
Dims segmentDims(const std::string& key) {
    const auto* r = rowByKey(segmentKeys(), key);
    if (!r) return {};
    return {{"b", r->b}, {"h", r->h}, {"D", r->D}, {"l", 2 * std::sqrt(r->h * (r->D - r->h))}};
}

// The arc of diameter D is below, the flat top at z = h; the width b is centred on Y = 0.
void buildSegmentKey(StandardPart& p, const std::string& key, double) {
    const SegmentRow& row = *rowByKey(segmentKeys(), key);
    const double R = row.D / 2, half = std::sqrt(row.h * (row.D - row.h)), y = -row.b / 2;
    GC_MakeArcOfCircle arc(gp_Pnt(-half, y, row.h), gp_Pnt(0, y, 0), gp_Pnt(half, y, row.h));
    BRepBuilderAPI_MakeWire wire(BRepBuilderAPI_MakeEdge(arc.Value()).Edge(),
                                 BRepBuilderAPI_MakeEdge(gp_Pnt(half, y, row.h), gp_Pnt(-half, y, row.h)).Edge());
    p.shape = BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(wire.Wire(), true).Face(), gp_Vec(0, row.b, 0)).Shape();
    const Dims dims = segmentDims(key);
    const std::string designation = "Шпонка сегментная " + times(gostNumber(row.b), gostNumber(row.h)) + " ГОСТ 24071-97";
    p.elementMap = namePartFaces(
        p.shape, "SegmentKey",
        [&](const PartFace& f) -> FaceRole {
            if (f.type == GeomAbs_Cylinder && nearly(f.radius, R)) return {"Arc"};
            if (f.type == GeomAbs_Plane && nearly(f.centroid.Z(), row.h)) return {"Top"};
            if (f.type == GeomAbs_Plane) return {"Side", true, f.centroid.Y()};
            return {};
        },
        {"Arc", "Top", "Side1", "Side2"}, partAttributes("woodruff-key", designation, dims));
    finishPart(p, "Шпонка", designation, "", "Сталь 45 ГОСТ 1050-2013", kSteelDensity);
    setReferences(p, "SegmentKey", "Arc", "Side1");
    p.dimensions = dims;
}

}  // namespace

const std::vector<FamilyModel>& hardwareFamilies() {
    using F = StandardFamily;
    static const std::vector<FamilyModel> t{
        {F::ORingGost, ringKeys, ringDims, nullptr, nullptr, buildGostRing},
        {F::SplitPinGost, pinKeys, pinDims, pinLengths, pinDefaultLength, buildSplitPinGost},
        {F::SplitPinIso, pinKeys, pinDims, pinLengths, pinDefaultLength, buildSplitPinIso},
        {F::RivetRoundHead, roundKeys, roundDims, rivetLengthsFor, rivetDefaultFor, buildRoundRivet},
        {F::RivetCountersunk, countersunkKeys, countersunkDims, rivetLengthsFor, rivetDefaultFor, buildCountersunkRivet},
        {F::LockWasherTab, lockKeys, lockDims, nullptr, nullptr, buildLockWasher},
        {F::SetScrewCone, screwKeys, coneDims, screwLengthsFor, screwDefaultFor, buildCone},
        {F::SetScrewFlat, screwKeys, flatDims, screwLengthsFor, screwDefaultFor, buildFlat},
        {F::SetScrewDog, screwKeys, dogDims, screwLengthsFor, screwDefaultFor, buildDog},
        {F::SetScrewCup, screwKeys, cupDims, screwLengthsFor, screwDefaultFor, buildCup},
        {F::CastleNut, nutKeys, nutDims, nullptr, nullptr, buildCastleNut},
        {F::WoodruffKey, segmentKeyNames, segmentDims, nullptr, nullptr, buildSegmentKey},
    };
    return t;
}

}  // namespace bendcore::assembly_v2::fasteners::detail
