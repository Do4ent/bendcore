// Stage D1b families: O-rings GOST 9833, split pins GOST 397 / ISO 1234, rivets GOST 10299 and
// 10300, tab lock washers GOST 13463, set screws GOST 1476-1479, slotted and castle nuts GOST 5918
// and Woodruff keys GOST 24071. The table values are data/standards/*.json and require checking
// (docs/qa/STANDARD_TABLES_CHECKLIST.md). docs/assembly/FASTENERS.md, section 14.

#include "families_geometry.hpp"
#include "table_access.hpp"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <GC_MakeArcOfCircle.hxx>

namespace bendcore::assembly_v2::fasteners::detail {
namespace {

using kernel::ErrorCode;

std::string times(const std::string& a, const std::string& b) { return a + "\xC3\x97" + b; }

// Row of a family that exists (the registry checks the designation before a model is built).
std::shared_ptr<const data::TableRow> rowOf(StandardFamily family, const std::string& key) {
    auto r = tableRow(family, key);
    if (!r) partFail(ErrorCode::OperationFailed, "standard part table has no row " + key);
    return r;
}

double nearestLength(const std::vector<double>& list, double want) {
    double best = list.front();
    for (double l : list)
        if (std::abs(l - want) < std::abs(best - want)) best = l;
    return best;
}

// ---------------------------------------------------------------- O-rings GOST 9833

Dims ringDims(const std::string& key) {
    const auto r = tableRow(StandardFamily::ORingGost, key);
    return r ? r->values : Dims{};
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

template <StandardFamily F>
Dims pinDims(const std::string& key) {
    const auto r = tableRow(F, key);
    return r ? r->values : Dims{};
}
template <StandardFamily F>
std::vector<double> rowLengths(const std::string& key) {
    const auto r = tableRow(F, key);
    return r ? r->lengths : std::vector<double>{};
}
template <StandardFamily F>
double pinDefaultLength(const std::string& key) {
    return nearestLength(rowLengths<F>(key), rowOf(F, key)->number("d") * 8);
}

// The wire is two legs of half round section (flat sides face each other with the gap 2g) joined
// by the eye. The path (inner flat line) lies in the XZ plane, z = 0 is under the eye.
void buildSplitPin(StandardPart& p, const std::string& key, double length, bool gost) {
    const StandardFamily family = gost ? StandardFamily::SplitPinGost : StandardFamily::SplitPinIso;
    const auto found = rowOf(family, key);
    const struct { double d, d1, c, a; } row{found->number("d"), found->number("d1"), found->number("c"), found->number("a")};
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

    Dims dims = found->values;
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

template <StandardFamily F>
Dims rivetDims(const std::string& key) {
    const auto r = tableRow(F, key);
    return r ? r->values : Dims{};
}
template <StandardFamily F>
double rivetDefault(const std::string& key) {
    return nearestLength(rowLengths<F>(key), 4 * rowOf(F, key)->number("d"));
}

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
    const auto row = rowOf(StandardFamily::RivetRoundHead, key);
    const double r = row->number("d") / 2, A = row->number("D") / 2, H = row->number("H"), R = (A * A + H * H) / (2 * H), c = H - R;
    const double mid = (std::atan2(-c, A) + kPiD / 2) / 2;  // angle of the arc middle from the sphere centre
    std::vector<ProfileVertex> v{{0, -length}, {r, -length}, {r, 0}, {A, 0}, {0, H}};
    v[3].arc = true;
    v[3].viaR = R * std::cos(mid);
    v[3].viaZ = c + R * std::sin(mid);
    p.shape = revolveProfile(v, "rivet");
    Dims dims = row->values;
    dims.emplace_back("l", length);
    finishRivet(p, "Заклёпка " + times(gostNumber(row->number("d")), gostNumber(length)) + " ГОСТ 10299-80", dims, r, 0);
}

// Countersunk head: the flat face at z = 0, the shank below; l includes the head.
void buildCountersunkRivet(StandardPart& p, const std::string& key, double length) {
    const auto row = rowOf(StandardFamily::RivetCountersunk, key);
    const double r = row->number("d") / 2, A = row->number("D") / 2;
    p.shape = revolveProfile({{0, 0}, {A, 0}, {r, -row->number("H")}, {r, -length}, {0, -length}}, "countersunk rivet");
    Dims dims = row->values;
    dims.emplace_back("l", length);
    finishRivet(p, "Заклёпка " + times(gostNumber(row->number("d")), gostNumber(length)) + " ГОСТ 10300-80", dims, r, 0);
}

// ---------------------------------------------------------------- tab lock washers

Dims lockDims(const std::string& key) {
    const auto r = tableRow(StandardFamily::LockWasherTab, key);
    return r ? r->values : Dims{};
}

void buildLockWasher(StandardPart& p, const std::string& key, double) {
    const auto found = rowOf(StandardFamily::LockWasherTab, key);
    const struct { double d1, D, B, L, s; } row{found->number("d1"), found->number("D"), found->number("B"), found->number("L"),
                                                 found->number("s")};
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

enum class Point { Cone, Flat, Dog, Cup };

StandardFamily screwFamily(Point point) {
    switch (point) {
        case Point::Cone: return StandardFamily::SetScrewCone;
        case Point::Flat: return StandardFamily::SetScrewFlat;
        case Point::Dog: return StandardFamily::SetScrewDog;
        default: return StandardFamily::SetScrewCup;
    }
}

// Table values; the cone point adds the conditional diameter of the truncated tip.
Dims screwDimsFor(const std::string& key, Point point) {
    const auto r = tableRow(screwFamily(point), key);
    if (!r) return {};
    Dims out = r->values;
    if (point == Point::Cone) out.emplace_back("dt", 0.1 * r->number("d"));
    return out;
}
Dims coneDims(const std::string& k) { return screwDimsFor(k, Point::Cone); }
Dims flatDims(const std::string& k) { return screwDimsFor(k, Point::Flat); }
Dims dogDims(const std::string& k) { return screwDimsFor(k, Point::Dog); }
Dims cupDims(const std::string& k) { return screwDimsFor(k, Point::Cup); }

template <StandardFamily F>
double screwDefault(const std::string& key) {
    return nearestLength(rowLengths<F>(key), 2.5 * rowOf(F, key)->number("d"));
}

void buildSetScrew(StandardPart& p, const std::string& key, double length, Point point) {
    const auto found = rowOf(screwFamily(point), key);
    const struct { double d, n, t, dp, dz, z; } row{found->number("d"), found->number("n"), found->number("t"),
                                                     found->number("dp"), found->number("dz"), found->number("z")};
    const double R = row.d / 2.0, pitch = found->number("P"), c = 0.6 * pitch, L = length;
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
            const double rc = row.dz / 2;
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

// Table values with the minor diameter of the thread D1 = d - 1.082532 P (ISO 68-1).
Dims nutDims(const std::string& key) {
    const auto r = tableRow(StandardFamily::CastleNut, key);
    if (!r) return {};
    Dims out;
    for (const auto& [name, value] : r->values) {
        out.emplace_back(name, value);
        if (name == "P") out.emplace_back("D1", r->number("d") - 1.082532 * value);
    }
    return out;
}

void buildCastleNut(StandardPart& p, const std::string& key, double) {
    const auto found = rowOf(StandardFamily::CastleNut, key);
    const struct { double s, m, h, n, d1; } row{found->number("s"), found->number("m"), found->number("m1"), found->number("n"),
                                                 found->number("d1")};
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

Dims segmentDims(const std::string& key) {
    const auto r = tableRow(StandardFamily::WoodruffKey, key);
    if (!r) return {};
    Dims out = r->values;
    out.emplace_back("l", 2 * std::sqrt(r->number("h") * (r->number("D") - r->number("h"))));
    return out;
}

// The arc of diameter D is below, the flat top at z = h; the width b is centred on Y = 0.
void buildSegmentKey(StandardPart& p, const std::string& key, double) {
    const auto found = rowOf(StandardFamily::WoodruffKey, key);
    const struct { double b, h, D; } row{found->number("b"), found->number("h"), found->number("D")};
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
        {F::ORingGost, keysOf<F::ORingGost>, ringDims, nullptr, nullptr, buildGostRing},
        {F::SplitPinGost, keysOf<F::SplitPinGost>, pinDims<F::SplitPinGost>, rowLengths<F::SplitPinGost>,
         pinDefaultLength<F::SplitPinGost>, buildSplitPinGost},
        {F::SplitPinIso, keysOf<F::SplitPinIso>, pinDims<F::SplitPinIso>, rowLengths<F::SplitPinIso>,
         pinDefaultLength<F::SplitPinIso>, buildSplitPinIso},
        {F::RivetRoundHead, keysOf<F::RivetRoundHead>, rivetDims<F::RivetRoundHead>, rowLengths<F::RivetRoundHead>,
         rivetDefault<F::RivetRoundHead>, buildRoundRivet},
        {F::RivetCountersunk, keysOf<F::RivetCountersunk>, rivetDims<F::RivetCountersunk>, rowLengths<F::RivetCountersunk>,
         rivetDefault<F::RivetCountersunk>, buildCountersunkRivet},
        {F::LockWasherTab, keysOf<F::LockWasherTab>, lockDims, nullptr, nullptr, buildLockWasher},
        {F::SetScrewCone, keysOf<F::SetScrewCone>, coneDims, rowLengths<F::SetScrewCone>, screwDefault<F::SetScrewCone>, buildCone},
        {F::SetScrewFlat, keysOf<F::SetScrewFlat>, flatDims, rowLengths<F::SetScrewFlat>, screwDefault<F::SetScrewFlat>, buildFlat},
        {F::SetScrewDog, keysOf<F::SetScrewDog>, dogDims, rowLengths<F::SetScrewDog>, screwDefault<F::SetScrewDog>, buildDog},
        {F::SetScrewCup, keysOf<F::SetScrewCup>, cupDims, rowLengths<F::SetScrewCup>, screwDefault<F::SetScrewCup>, buildCup},
        {F::CastleNut, keysOf<F::CastleNut>, nutDims, nullptr, nullptr, buildCastleNut},
        {F::WoodruffKey, keysOf<F::WoodruffKey>, segmentDims, nullptr, nullptr, buildSegmentKey},
    };
    return t;
}

}  // namespace bendcore::assembly_v2::fasteners::detail
