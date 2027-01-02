// Реестр и модели стандартных изделий уровня 2 (standard_parts.hpp, docs/assembly/FASTENERS.md,
// разделы 10–13): каталоги data/standards/*.json (значения по памяти требуют сверки), модели OCCT с ролями граней, ссылками
// сопряжений и массой.

#include <bendcore/assembly_v2/standard_parts.hpp>

#include "families_internal.hpp"
#include "part_model.hpp"
#include "table_access.hpp"

#include <bendcore/kernel/shape.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRep_Builder.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace bendcore::assembly_v2::fasteners {

using kernel::ErrorCode;
using namespace detail;

namespace detail {

std::string numberKey(double v) {
    std::ostringstream os;
    os << std::setprecision(6) << v;
    return os.str();
}
PartMateReference faceReference(const modeling::NamedShape& map, const std::string& name, const std::string& face) {
    const auto index = map.find(modeling::ElementKind::Face, face);
    if (!index) partFail(ErrorCode::OperationFailed, "standard part face role '" + face + "' not found");
    PartMateReference r;
    r.name = name;
    r.kind = ElementKind::Face;
    r.index = static_cast<std::uint32_t>(*index);
    return r;
}

modeling::ElementAttributes partAttributes(const std::string& family, const std::string& designation, const Dims& dims) {
    modeling::ElementAttributes out{{"standard.family", family}, {"standard.designation", designation}};
    for (const auto& [k, v] : dims) out.emplace_back("standard." + k, partNum(v));
    return out;
}

void finishPart(StandardPart& p, const std::string& name, const std::string& designation, const std::string& equivalent,
                const std::string& material, double density) {
    p.properties.name = name;
    p.properties.designation = designation;
    p.properties.equivalentDesignation = equivalent;
    p.properties.material = material;
    p.properties.density = density;
    // The same integration as the assembly uses (adaptive on freeform solids: springs, splines).
    const auto measured = kernel::Shape(p.shape).volumeProperties();
    if (!measured) partFail(measured.error().code, "standard part volume: " + measured.error().message);
    p.properties.volume = std::abs(measured.value().volume);
    p.properties.mass = p.properties.volume * 1e-9 * density;
}

}  // namespace detail

namespace {

using detail::Dims;
using detail::faceReference;
using detail::partAttributes;
inline std::string numKey(double v) { return detail::numberKey(v); }
inline void finish(StandardPart& p, const std::string& name, const std::string& designation, const std::string& equivalent,
                   const std::string& material, double density) {
    detail::finishPart(p, name, designation, equivalent, material, density);
}

const detail::FamilyModel* extraModel(StandardFamily family) {
    for (const auto* list : {&detail::hardwareFamilies(), &detail::springFamilies(), &detail::shaftConnectionFamilies()})
        for (const detail::FamilyModel& m : *list)
            if (m.family == family) return &m;
    return nullptr;
}

constexpr double kPi = std::numbers::pi;
constexpr double kClearance = 0.02;  // радиальный зазор тел качения, мм
constexpr double kAxialGap = 0.05;   // торец ролика — борт, мм

// ---------------------------------------------------------------- строки таблиц

// Views of the rows of data/standards/*.json used by the models.
struct BearingRow3 {
    std::string key;
    double d = 0, D = 0, B = 0, r = 0;
};
struct ThrustRow {
    std::string gost, iso;
    double d = 0, D = 0, T = 0, r = 0;
};
// DIN 471 / 472 (и по тем же размерам — ГОСТ 13942 / 13943): d1 — номинальный диаметр вала
// (отверстия), s — толщина, d3 — диаметр кольца в свободном состоянии, a — радиальный размер
// проушины, b — наибольшая ширина, d5 — диаметр отверстия проушины, d2 — диаметр канавки.
struct CirclipRow {
    double d1 = 0, s = 0, d3 = 0, a = 0, b = 0, d5 = 0, d2 = 0;
};
// ISO 3601-1: внутренний диаметр d1 и диаметр сечения d2.
struct ORingRow {
    double d1 = 0, d2 = 0;
};
// ГОСТ 8752: d (вала) × D (посадочный) × h.
struct LipRow {
    double d = 0, D = 0, h = 0;
};

BearingRow3 bearingRow3(const data::TableRow& r) {
    return {r.designation, r.number("d"), r.number("D"), r.number("B"), r.number("r")};
}
ThrustRow thrustRow(const data::TableRow& r) {
    return {r.designation, r.aliases.empty() ? r.designation : r.aliases.front(),
            r.number("d"), r.number("D"), r.number("T"), r.number("r")};
}
CirclipRow circlipView(const data::TableRow& r) {
    return {r.number("d1"), r.number("s"), r.number("d3"), r.number("a"), r.number("b"), r.number("d5"), r.number("d2")};
}
ORingRow oRingRow(const data::TableRow& r) { return {r.number("d1"), r.number("d2")}; }
LipRow lipRow(const data::TableRow& r) { return {r.number("d"), r.number("D"), r.number("h")}; }

// «20×3,55» → «20x3.55»: знак умножения и десятичная запятая принимаются наравне.
std::string normalized(std::string s) {
    for (std::size_t p; (p = s.find("\xC3\x97")) != std::string::npos;) s.replace(p, 2, "x");
    for (char& c : s)
        if (c == ',') c = '.';
    return s;
}

// ---------------------------------------------------------------- общее

std::string join(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}

TopoDS_Compound compoundOf(const std::vector<TopoDS_Shape>& parts) {
    BRep_Builder builder;
    TopoDS_Compound c;
    builder.MakeCompound(c);
    for (const auto& p : parts) builder.Add(c, p);
    return c;
}

bool nearValue(double a, double b) { return std::abs(a - b) <= 1e-6 * std::max(1.0, std::abs(b)); }

double angleOf(const gp_Pnt& p) {
    double a = std::atan2(p.Y(), p.X());
    if (a < -1e-9) a += 2 * kPi;
    return a;
}

// ---------------------------------------------------------------- подшипники

struct RollingSpec {
    std::string type;  // bearing.type
    std::string standard;
    std::string number;
    std::string iso;
    double d = 0, D = 0, B = 0, r = 0, Dw = 0, Dpw = 0;
    int Z = 0;
};

modeling::ElementAttributes rollingAttributes(const RollingSpec& s) {
    BearingAttributes a;
    a.type = s.type;
    a.standard = s.standard;
    a.designation = "Подшипник " + s.number + " " + s.standard;
    a.number = s.number;
    a.iso = s.iso;
    a.d = s.d;
    a.D = s.D;
    a.B = s.B;
    a.r = s.r;
    a.Dw = s.Dw;
    a.Dpw = s.Dpw;
    a.Z = s.Z;
    return bearingAttributes(a);
}

void finishBearing(StandardPart& p, const RollingSpec& s, const std::string& equivalent) {
    finish(p, "Подшипник", "Подшипник " + s.number + " " + s.standard, equivalent, "Сталь ШХ15 ГОСТ 801-78",
           kBearingSteelDensity);
    p.mateReferences = {faceReference(*p.elementMap, kAxisReference, "Bearing:Bore"),
                        faceReference(*p.elementMap, kSeatReference, "Bearing:InnerFace1")};
    p.dimensions = {{"d", s.d}, {"D", s.D}, {"B", s.B}, {"r", s.r}, {"Dw", s.Dw}, {"Dpw", s.Dpw}, {"Z", static_cast<double>(s.Z)}};
}

// Роли двух колец высотой [0, B]: тело 0 — наружное, 1 — внутреннее, остальные — тела качения.
std::shared_ptr<const modeling::NamedShape> nameRadialBearing(const TopoDS_Shape& shape, double d, double D, double B,
                                                              const std::string& rolling,
                                                              const std::vector<std::string>& extra,
                                                              const modeling::ElementAttributes& attributes,
                                                              double innerRacewayRadius = 0, double outerRacewayRadius = 0,
                                                              bool shapedRollers = false) {
    std::vector<std::string> required{"Bore", "Outer", "InnerFace1", "InnerFace2", "OuterFace1", "OuterFace2"};
    required.insert(required.end(), extra.begin(), extra.end());
    return namePartFaces(
        shape, bearing_roles::kFeature,
        [&](const PartFace& g) -> FaceRole {
            if (g.body >= 2) {
                // Barrel rollers: every curved face of a body is its side; the body number orders them.
                if (shapedRollers && g.type != GeomAbs_Plane) return {rolling, true, static_cast<double>(g.body)};
                if (g.type == GeomAbs_Sphere || g.type == GeomAbs_Cylinder)
                    return {rolling, true, std::floor(g.centroid.Z() * 1000 + 0.5) * 100 + angleOf(g.centroid)};
                return {};
            }
            const bool inner = g.body == 1;
            const double z = g.centroid.Z();
            switch (g.type) {
                case GeomAbs_Plane:
                    if (std::abs(g.normal.Z()) < 1 - 1e-9) return {};
                    if (nearValue(z, 0) || nearValue(z, B)) return {inner ? bearing_roles::kInnerFace : bearing_roles::kOuterFace, true, z};
                    return {inner ? bearing_roles::kInnerRibFace : bearing_roles::kOuterRibFace, true, z};
                case GeomAbs_Cylinder:
                    if (nearValue(g.radius, d / 2)) return {bearing_roles::kBore};
                    if (nearValue(g.radius, D / 2)) return {bearing_roles::kOuter};
                    if (nearValue(g.radius, inner ? innerRacewayRadius : outerRacewayRadius))
                        return {inner ? bearing_roles::kInnerRaceway : bearing_roles::kOuterRaceway, true, z};
                    return {inner ? bearing_roles::kInnerShoulder : bearing_roles::kOuterShoulder, true, z + 1e-6 * g.radius};
                case GeomAbs_Torus:
                    // Дорожки (желоба) и скругления монтажных кромок различаются радиусом образующей.
                    if (z > 0.1 * B && z < 0.9 * B)
                        return {inner ? bearing_roles::kInnerRaceway : bearing_roles::kOuterRaceway, true, z};
                    return {inner ? bearing_roles::kBoreRound : bearing_roles::kOuterRound, true, z};
                case GeomAbs_Sphere:
                    return {bearing_roles::kOuterRaceway, true, z};
                default: return {};
            }
        },
        required, attributes);
}

TopoDS_Shape ballAt(double rc, double z, double phi, double Dw) {
    BRepPrimAPI_MakeSphere sphere(gp_Pnt(rc * std::cos(phi), rc * std::sin(phi), z), Dw / 2);
    sphere.Build();
    if (!sphere.IsDone()) partFail(ErrorCode::OperationFailed, "bearing ball failed");
    return sphere.Shape();
}

TopoDS_Shape cylinderAt(double rc, double z0, double phi, double Dw, double L) {
    BRepPrimAPI_MakeCylinder c(gp_Ax2(gp_Pnt(rc * std::cos(phi), rc * std::sin(phi), z0), gp::DZ()), Dw / 2, L);
    c.Build();
    if (!c.IsDone()) partFail(ErrorCode::OperationFailed, "bearing roller failed");
    return c.Shape();
}

void requireRoom(bool ok, const std::string& what) {
    if (!ok) partFail(ErrorCode::InvalidInput, "bearing " + what + ": rings are too thin for the raceways");
}

// Двухрядный самоустанавливающийся шариковый: наружная дорожка — сфера с центром в середине
// подшипника, на внутреннем кольце два желоба.
void buildSelfAligning(StandardPart& p, const BallBearingRow& R, const std::string& number) {
    const double Dw = 0.18 * (R.D - R.d), rc = (R.d + R.D) / 4, e = 0.55 * Dw, B = R.B, r = R.r;
    const double Rs = std::hypot(rc, e) + Dw / 2 + kClearance / 2;
    const double rg = 0.52 * Dw, rb = rc - Dw / 2 - kClearance / 2, shoulder = rc - 0.25 * Dw;
    const double h = shoulder - rb, w = std::sqrt(rg * rg - (rg - h) * (rg - h));
    const double edge = std::sqrt(Rs * Rs - B * B / 4);
    requireRoom(e + w < B / 2 - r && w < e && edge < R.D / 2 - r && rb - R.d / 2 > r, number);
    ProfileVertex in0{edge, 0};
    ProfileVertex in1{edge, B};
    in1.arc = true;
    in1.viaR = Rs;
    in1.viaZ = B / 2;
    const TopoDS_Shape outer = revolveProfile({in0, {R.D / 2, 0, r}, {R.D / 2, B, r}, in1}, "bearing outer ring");
    auto groove = [&](double z, double width) {
        ProfileVertex v{shoulder, z - width};
        v.arc = true;
        v.viaR = rb;
        v.viaZ = z;
        return v;
    };
    const TopoDS_Shape inner = revolveProfile({{R.d / 2, 0, r},
                                               {shoulder, 0},
                                               groove(B / 2 - e, w),
                                               {shoulder, B / 2 - e + w},
                                               groove(B / 2 + e, w),
                                               {shoulder, B / 2 + e + w},
                                               {shoulder, B},
                                               {R.d / 2, B, r}},
                                              "bearing inner ring");
    const int Z = static_cast<int>(std::floor(kPi * 2 * rc / (1.25 * Dw)));
    std::vector<TopoDS_Shape> parts{outer, inner};
    for (int row = 0; row < 2; ++row)
        for (int k = 0; k < Z; ++k)
            parts.push_back(ballAt(rc, row == 0 ? B / 2 - e : B / 2 + e, 2 * kPi * (k + 0.5 * row) / Z, Dw));
    p.shape = compoundOf(parts);
    RollingSpec s{"ball-self-aligning", "ГОСТ 5720-75", number, number, R.d, R.D, R.B, R.r, Dw, 2 * rc, 2 * Z};
    p.elementMap = nameRadialBearing(p.shape, R.d, R.D, B, bearing_roles::kBall,
                                     {"InnerRaceway1", "InnerRaceway2", "OuterRaceway1", "Ball1"}, rollingAttributes(s));
    finishBearing(p, s, "Подшипник " + number + " ISO 15");
}

// Двухрядный с цилиндрическими роликами NN30: на внутреннем кольце три борта, наружное гладкое.
void buildDoubleRow(StandardPart& p, const BearingRow3& R) {
    const double Dw = 0.25 * (R.D - R.d), Dpw = (R.d + R.D) / 2, Lw = 0.3 * R.B, B = R.B, r = R.r;
    const double ri = (Dpw - Dw - kClearance) / 2, ro = (Dpw + Dw + kClearance) / 2, rr = Dpw / 2 - 0.25 * Dw;
    const double half = Lw / 2 + kAxialGap, c1 = B / 4, c2 = 3 * B / 4;
    requireRoom(ri - R.d / 2 > r && R.D / 2 - ro > r && c1 - half > 0.05 * B, R.key);
    const TopoDS_Shape outer = revolveProfile({{ro, 0}, {R.D / 2, 0, r}, {R.D / 2, B, r}, {ro, B}}, "bearing outer ring");
    const TopoDS_Shape inner = revolveProfile({{R.d / 2, 0, r},
                                               {rr, 0},
                                               {rr, c1 - half},
                                               {ri, c1 - half},
                                               {ri, c1 + half},
                                               {rr, c1 + half},
                                               {rr, c2 - half},
                                               {ri, c2 - half},
                                               {ri, c2 + half},
                                               {rr, c2 + half},
                                               {rr, B},
                                               {R.d / 2, B, r}},
                                              "bearing inner ring");
    const int Z = static_cast<int>(std::floor(kPi * Dpw / (1.25 * Dw)));
    std::vector<TopoDS_Shape> parts{outer, inner};
    for (double c : {c1, c2})
        for (int k = 0; k < Z; ++k) parts.push_back(cylinderAt(Dpw / 2, c - Lw / 2, 2 * kPi * k / Z, Dw, Lw));
    p.shape = compoundOf(parts);
    RollingSpec s{"cylindrical-roller-double", "ISO 15", R.key, R.key, R.d, R.D, R.B, R.r, Dw, Dpw, 2 * Z};
    p.elementMap = nameRadialBearing(p.shape, R.d, R.D, B, bearing_roles::kRoller,
                                     {"InnerRibFace1", "InnerRibFace4", "InnerShoulder3", "InnerRaceway1", "InnerRaceway2",
                                      "OuterRaceway1", "Roller1"},
                                     rollingAttributes(s), ri, ro);
    finishBearing(p, s, "");
}

// Double-row spherical roller bearing GOST 5721 (docs/assembly/FASTENERS.md, 10.1): the outer ring has a
// spherical raceway of radius Rs centred in the middle of the bearing, the inner ring two raceways (arcs of
// radius Rg in the meridian plane), two rows of barrel rollers (bodies of revolution with an arc profile of
// radius Rr). The roller axes are tilted by the contact angle alpha, the rollers of a row lie on the circle
// of diameter Dpw. The inner geometry is not set by the standard, it is conventional.
constexpr double kSphericalAlpha = 10.0 * std::numbers::pi / 180.0;

TopoDS_Shape barrelRoller(double Dw, double Lw, double Rr) {
    const double end = Dw / 2 - Rr + std::sqrt(Rr * Rr - Lw * Lw / 4);
    if (end <= 0.3 * Dw) partFail(ErrorCode::InvalidInput, "spherical roller barrel is too short");
    ProfileVertex a{0, -Lw / 2};
    ProfileVertex b{end, -Lw / 2};
    b.arc = true;
    b.viaR = Dw / 2;
    b.viaZ = 0;
    return revolveProfile({a, b, {end, Lw / 2}, {0, Lw / 2}}, "spherical roller");
}

TopoDS_Shape placedRoller(const TopoDS_Shape& roller, double radius, double z, double tilt, double phi) {
    gp_Trsf rotY, move, rotZ;
    rotY.SetRotation(gp_Ax1(gp::Origin(), gp::DY()), tilt);
    move.SetTranslation(gp_Vec(radius, 0, z));
    rotZ.SetRotation(gp_Ax1(gp::Origin(), gp::DZ()), phi);
    BRepBuilderAPI_Transform t(roller, rotZ.Multiplied(move).Multiplied(rotY), true);
    if (!t.IsDone()) partFail(ErrorCode::OperationFailed, "bearing roller failed");
    return t.Shape();
}

void buildSpherical(StandardPart& p, const data::TableRow& row) {
    BearingRow3 R = bearingRow3(row);
    const std::string gost = row.designation, iso = row.aliases.empty() ? row.designation : row.aliases.front();
    const double B = R.B, r = R.r, a = kSphericalAlpha, ca = std::cos(a), sa = std::sin(a);
    const double Dw = 0.2 * (R.D - R.d), rc = (R.d + R.D) / 4, zO = B / 2;
    const double e = rc * std::tan(a);                    // axial offset of a row from the middle
    const double Rr = rc / ca + Dw / 2;                   // roller profile radius, tangent to the raceway sphere
    const double Rs = Rr + kClearance / 2;                // outer raceway sphere
    const double Rg = Rr + kClearance / 2;                // inner raceway arc, concentric with the roller profile
    const double extra = kAxialGap;                       // groove beyond the roller end along its axis
    // The groove of a row ends 0.03 B before the middle plane.
    const double Lw = std::min(0.3 * B, 2 * ((e - 0.03 * B - (Dw / 2 + kClearance / 2) * sa) / ca - extra));
    requireRoom(Lw >= 0.5 * Dw, gost);
    const double edge = std::sqrt(Rs * Rs - B * B / 4);
    // Roller axis direction u = (sin a, cos a) and the outward normal n = (cos a, -sin a) of row 1 (z below the middle).
    const double ux = sa, uz = ca, nx = ca, nz = -sa;
    const double pcX = rc, pcZ = zO - e;
    // Groove centre and its end points at t = +-(Lw/2 + extra) along the roller axis.
    const double cx = pcX + (Rr - Dw / 2) * nx, cz = pcZ + (Rr - Dw / 2) * nz;
    const double phiEnd = std::asin((Lw / 2 + extra) / Rg);
    auto groove = [&](double phi) { return std::pair<double, double>{cx + Rg * (-std::cos(phi) * nx + std::sin(phi) * ux),
                                                                  cz + Rg * (-std::cos(phi) * nz + std::sin(phi) * uz)}; };
    const auto q1a = groove(-phiEnd), q1b = groove(phiEnd), mid = groove(0);
    requireRoom(R.D / 2 - edge > r && q1a.first - R.d / 2 > r + 0.5 && q1a.second > 0.02 * B && q1b.second < zO - 0.01 * B &&
                    zO - e - Lw / 2 * ca - Dw / 2 * sa > 0.02 * B,
                gost);
    ProfileVertex in0{edge, 0};
    ProfileVertex in1{edge, B};
    in1.arc = true;
    in1.viaR = Rs;
    in1.viaZ = zO;
    const TopoDS_Shape outer = revolveProfile({in0, {R.D / 2, 0, r}, {R.D / 2, B, r}, in1}, "bearing outer ring");
    ProfileVertex g1a{q1a.first, q1a.second};
    g1a.arc = true;
    g1a.viaR = mid.first;
    g1a.viaZ = mid.second;
    ProfileVertex g2a{q1b.first, B - q1b.second};
    g2a.arc = true;
    g2a.viaR = mid.first;
    g2a.viaZ = B - mid.second;
    const TopoDS_Shape inner = revolveProfile({{R.d / 2, 0, r},
                                               {q1a.first, 0},
                                               g1a,
                                               {q1b.first, q1b.second},
                                               g2a,
                                               {q1a.first, B - q1a.second},
                                               {q1a.first, B},
                                               {R.d / 2, B, r}},
                                              "bearing inner ring");
    const TopoDS_Shape roller = barrelRoller(Dw, Lw, Rr);
    const int Z = static_cast<int>(std::floor(kPi * 2 * rc / (1.25 * Dw)));
    std::vector<TopoDS_Shape> parts{outer, inner};
    for (int row1 = 0; row1 < 2; ++row1)
        for (int k = 0; k < Z; ++k)
            parts.push_back(placedRoller(roller, rc, row1 == 0 ? zO - e : zO + e, row1 == 0 ? a : -a, 2 * kPi * (k + 0.5 * row1) / Z));
    p.shape = compoundOf(parts);
    RollingSpec s{"spherical-roller", "ГОСТ 5721-75", gost, iso, R.d, R.D, R.B, R.r, Dw, 2 * rc, Z};
    p.elementMap = nameRadialBearing(p.shape, R.d, R.D, B, bearing_roles::kRoller,
                                     {"InnerRaceway1", "InnerRaceway2", "OuterRaceway1", "Roller1"}, rollingAttributes(s), 0, 0, true);
    finishBearing(p, s, "Подшипник " + iso + " ISO 15");
    p.dimensions.insert(p.dimensions.end(), {{"Lw", Lw}, {"alpha", 10.0}, {"Rs", Rs}, {"Rr", Rr}, {"Rg", Rg}, {"e", e}});
}

// Игольчатый NA49: наружное кольцо с двумя бортами, внутреннее гладкое.
void buildNeedle(StandardPart& p, const BearingRow3& R) {
    const double Dw = 0.14 * (R.D - R.d), Dpw = (R.d + R.D) / 2, Lw = 0.7 * R.B, B = R.B, r = R.r;
    const double ri = (Dpw - Dw - kClearance) / 2, ro = (Dpw + Dw + kClearance) / 2, rr = Dpw / 2 + 0.25 * Dw;
    const double z1 = B / 2 - Lw / 2 - kAxialGap, z2 = B / 2 + Lw / 2 + kAxialGap;
    requireRoom(ri - R.d / 2 > r && R.D / 2 - ro > r, R.key);
    const TopoDS_Shape outer = revolveProfile(
        {{rr, 0}, {R.D / 2, 0, r}, {R.D / 2, B, r}, {rr, B}, {rr, z2}, {ro, z2}, {ro, z1}, {rr, z1}}, "bearing outer ring");
    const TopoDS_Shape inner = revolveProfile({{R.d / 2, 0, r}, {ri, 0}, {ri, B}, {R.d / 2, B, r}}, "bearing inner ring");
    const int Z = static_cast<int>(std::floor(kPi * Dpw / (1.15 * Dw)));
    std::vector<TopoDS_Shape> parts{outer, inner};
    for (int k = 0; k < Z; ++k) parts.push_back(cylinderAt(Dpw / 2, B / 2 - Lw / 2, 2 * kPi * k / Z, Dw, Lw));
    p.shape = compoundOf(parts);
    RollingSpec s{"needle-roller", "ISO 1206", R.key, R.key, R.d, R.D, R.B, R.r, Dw, Dpw, Z};
    p.elementMap = nameRadialBearing(p.shape, R.d, R.D, B, bearing_roles::kRoller,
                                     {"OuterRibFace1", "OuterRibFace2", "OuterShoulder1", "InnerRaceway1", "OuterRaceway1", "Roller1"},
                                     rollingAttributes(s), ri, ro);
    finishBearing(p, s, "");
}

// Упорный одинарный: тугое кольцо (тело 0, z ∈ [0, h], отверстие d), свободное (тело 1,
// z ∈ [T − h, T], наружный D), шарики между ними. Отверстие свободного кольца d + 1 и наружный
// диаметр тугого D − 1 — условные.
void buildThrust(StandardPart& p, const ThrustRow& R) {
    const double Dw = 0.55 * R.T, rc = (R.d + R.D) / 4, h = 0.35 * R.T, r = R.r, T = R.T;
    const double rg = 0.52 * Dw, bottom = T / 2 - Dw / 2 - kClearance / 2, depth = h - bottom;
    const double w = std::sqrt(rg * rg - (rg - depth) * (rg - depth));
    const double a1 = R.d / 2, A1 = (R.D - 1) / 2, a2 = (R.d + 1) / 2, A2 = R.D / 2;
    requireRoom(bottom > r && rc - w - a2 > r && A1 - rc - w > r, R.iso);
    ProfileVertex g1{rc + w, h};
    g1.arc = true;
    g1.viaR = rc;
    g1.viaZ = bottom;
    const TopoDS_Shape shaftWasher =
        revolveProfile({{a1, 0, r}, {A1, 0, r}, {A1, h}, g1, {rc - w, h}, {a1, h}}, "bearing shaft washer");
    ProfileVertex g2{rc - w, T - h};
    g2.arc = true;
    g2.viaR = rc;
    g2.viaZ = T - bottom;
    const TopoDS_Shape housingWasher =
        revolveProfile({{a2, T - h}, g2, {rc + w, T - h}, {A2, T - h}, {A2, T, r}, {a2, T, r}}, "bearing housing washer");
    const int Z = static_cast<int>(std::floor(kPi * 2 * rc / (1.15 * Dw)));
    std::vector<TopoDS_Shape> parts{shaftWasher, housingWasher};
    for (int k = 0; k < Z; ++k) parts.push_back(ballAt(rc, T / 2, 2 * kPi * k / Z, Dw));
    p.shape = compoundOf(parts);
    RollingSpec s{"ball-thrust", "ГОСТ 7872-89", R.gost, R.iso, R.d, R.D, T, r, Dw, 2 * rc, Z};
    p.elementMap = namePartFaces(
        p.shape, bearing_roles::kFeature,
        [&](const PartFace& g) -> FaceRole {
            if (g.body >= 2) return {bearing_roles::kBall, true, angleOf(g.centroid)};
            switch (g.type) {
                case GeomAbs_Plane:
                    if (nearValue(g.centroid.Z(), 0)) return {"InnerFace1"};
                    if (nearValue(g.centroid.Z(), T)) return {"OuterFace2"};
                    return {g.body == 0 ? "InnerRibFace" : "OuterRibFace", true, g.centroid.XYZ().Modulus()};
                case GeomAbs_Cylinder:
                    if (nearValue(g.radius, a1)) return {bearing_roles::kBore};
                    if (nearValue(g.radius, A2)) return {bearing_roles::kOuter};
                    return {g.body == 0 ? "ShaftWasherOuter" : "HousingWasherBore"};
                case GeomAbs_Torus:
                    if (nearValue(g.radius, rg)) return {g.body == 0 ? bearing_roles::kInnerRaceway : bearing_roles::kOuterRaceway};
                    return {g.body == 0 ? bearing_roles::kBoreRound : bearing_roles::kOuterRound, true, g.centroid.Z()};
                default: return {};
            }
        },
        {bearing_roles::kBore, bearing_roles::kOuter, "InnerFace1", "OuterFace2", bearing_roles::kInnerRaceway,
         bearing_roles::kOuterRaceway, "ShaftWasherOuter", "HousingWasherBore", "Ball1"},
        rollingAttributes(s));
    finishBearing(p, s, "Подшипник " + std::string(R.iso) + " ISO 104");
}

// ---------------------------------------------------------------- кольца, уплотнения

TopoDS_Edge lineEdge(const gp_Pnt& a, const gp_Pnt& b) {
    BRepBuilderAPI_MakeEdge e(a, b);
    if (!e.IsDone()) partFail(ErrorCode::OperationFailed, "circlip: profile edge failed");
    return e.Edge();
}

gp_Pnt polar(double r, double a) { return gp_Pnt(r * std::cos(a), r * std::sin(a), 0); }

TopoDS_Edge arcEdge(double r, double a0, double a1) {
    GC_MakeArcOfCircle arc(polar(r, a0), polar(r, (a0 + a1) / 2), polar(r, a1));
    if (!arc.IsDone()) partFail(ErrorCode::OperationFailed, "circlip: profile arc failed");
    BRepBuilderAPI_MakeEdge e(arc.Value());
    if (!e.IsDone()) partFail(ErrorCode::OperationFailed, "circlip: profile edge failed");
    return e.Edge();
}

// Стопорное кольцо: разрезное кольцо радиальной шириной b с проушинами высотой a и отверстиями
// d5, зазор по оси +X. Наружное (на вал): посадочный радиус R = d3/2 внутренний, кольцо
// [R, R + b]; внутреннее (в отверстие): R = d3/2 наружный, кольцо [R − b, R]. Ширина кольца
// постоянная, зазор d5/R и угол проушины 2·d5/(R ± a/2) — условные.
void buildCirclip(StandardPart& p, const CirclipRow& row, bool bore, bool gost) {
    const double R = row.d3 / 2, sign = bore ? -1.0 : 1.0;
    const double Rb = R + sign * row.b, Ra = R + sign * row.a, rc = R + sign * row.a / 2;
    const double gap = row.d5 / R, lug = 2 * row.d5 / rc;
    const double a0 = gap / 2, a1 = a0 + lug, a3 = 2 * kPi - gap / 2, a2 = a3 - lug;
    requireRoom(Ra > 0 && a2 > a1, "circlip " + numKey(row.d1));
    BRepBuilderAPI_MakeWire wire;
    wire.Add(lineEdge(polar(R, a0), polar(Ra, a0)));
    wire.Add(arcEdge(Ra, a0, a1));
    wire.Add(lineEdge(polar(Ra, a1), polar(Rb, a1)));
    wire.Add(arcEdge(Rb, a1, a2));
    wire.Add(lineEdge(polar(Rb, a2), polar(Ra, a2)));
    wire.Add(arcEdge(Ra, a2, a3));
    wire.Add(lineEdge(polar(Ra, a3), polar(R, a3)));
    wire.Add(arcEdge(R, a3, a0));
    if (!wire.IsDone()) partFail(ErrorCode::OperationFailed, "circlip: profile wire failed");
    BRepBuilderAPI_MakeFace face(wire.Wire(), true);
    if (!face.IsDone()) partFail(ErrorCode::OperationFailed, "circlip: profile face failed");
    BRepPrimAPI_MakePrism prism(face.Face(), gp_Vec(0, 0, row.s));
    TopoDS_Shape solid = prism.Shape();
    for (double mid : {a0 + lug / 2, a2 + lug / 2}) {
        const gp_Pnt c = polar(rc, mid);
        BRepPrimAPI_MakeCylinder hole(gp_Ax2(gp_Pnt(c.X(), c.Y(), -1), gp::DZ()), row.d5 / 2, row.s + 2);
        BRepAlgoAPI_Cut cut(solid, hole.Shape());
        if (!cut.IsDone()) partFail(ErrorCode::OperationFailed, "circlip: profile hole failed");
        TopExp_Explorer ex(cut.Shape(), TopAbs_SOLID);
        if (!ex.More()) partFail(ErrorCode::OperationFailed, "circlip: profile hole failed");
        solid = ex.Current();
    }
    requireValid(solid, "circlip");
    p.shape = solid;
    const Dims dims{{"d1", row.d1}, {"s", row.s}, {"d3", row.d3}, {"a", row.a}, {"b", row.b}, {"d5", row.d5}, {"d2", row.d2}};
    const std::string standard = bore ? (gost ? "ГОСТ 13943-86" : "DIN 472") : (gost ? "ГОСТ 13942-86" : "DIN 471");
    const std::string designation = gost ? "Кольцо " + gostNumber(row.d1) + " " + standard
                                         : "Кольцо " + gostNumber(row.d1) + "\xC3\x97" + gostNumber(row.s) + " " + standard;
    p.elementMap = namePartFaces(
        solid, "Circlip",
        [&](const PartFace& g) -> FaceRole {
            if (g.type == GeomAbs_Plane && std::abs(g.normal.Z()) > 1 - 1e-9)
                return {"Face", true, g.centroid.Z()};
            if (g.type == GeomAbs_Cylinder) {
                if (nearValue(g.radius, R)) return {"Seat"};
                if (nearValue(g.radius, row.d5 / 2)) return {"Hole", true, angleOf(g.centroid)};
            }
            return {};
        },
        {"Seat", "Face1", "Face2", "Hole1", "Hole2"}, partAttributes(bore ? "circlip-bore" : "circlip-shaft", designation, dims));
    finish(p, "Кольцо стопорное", designation, "", "Сталь 65Г ГОСТ 14959-2016", kSpringSteelDensity);
    p.mateReferences = {faceReference(*p.elementMap, kAxisReference, "Circlip:Seat"),
                        faceReference(*p.elementMap, kSeatReference, "Circlip:Face1")};
    p.dimensions = dims;
}

// Кольцо круглого сечения: тор в плоскости XY с центром сечения на радиусе (d1 + d2)/2.
void buildORing(StandardPart& p, const ORingRow& row) {
    const double R = (row.d1 + row.d2) / 2, r = row.d2 / 2;
    BRepPrimAPI_MakeTorus torus(R, r);
    p.shape = torus.Shape();
    requireValid(p.shape, "o-ring");
    const Dims dims{{"d1", row.d1}, {"d2", row.d2}};
    const std::string designation = "Кольцо " + gostNumber(row.d1) + "\xC3\x97" + gostNumber(row.d2) + " ISO 3601-1";
    p.elementMap = namePartFaces(
        p.shape, "ORing", [](const PartFace&) -> FaceRole { return {"Surface"}; }, {"Surface"},
        partAttributes("o-ring", designation, dims));
    finish(p, "Кольцо уплотнительное", designation, "", "Резина НБК (NBR 70 Shore A)", kRubberDensity);
    // Плоских и цилиндрических граней нет: ссылка «Ось» — на шовную окружность тора.
    const auto edges = p.elementMap->records(modeling::ElementKind::Edge).size();
    for (std::size_t i = 0; i < edges; ++i) {
        const TopoDS_Shape e = p.elementMap->element(modeling::ElementKind::Edge, i);
        BRepAdaptor_Curve c(TopoDS::Edge(e));
        if (c.GetType() != GeomAbs_Circle || std::abs(c.Circle().Axis().Direction().Z()) < 1 - 1e-9) continue;
        PartMateReference ref;
        ref.name = kAxisReference;
        ref.kind = ElementKind::Edge;
        ref.index = static_cast<std::uint32_t>(i);
        ref.use = EntityUse::Axis;
        p.mateReferences.push_back(ref);
        break;
    }
    if (p.mateReferences.empty()) partFail(ErrorCode::OperationFailed, "standard part face role 'ORing:Axis' not found");
    p.dimensions = dims;
}

// Манжета: каркас с наружным посадочным цилиндром D и торцом, рабочая кромка на d. Профиль и
// толщина t = (D − d)/10 — условные.
void buildLipSeal(StandardPart& p, const LipRow& row) {
    const double a = row.d / 2, A = row.D / 2, h = row.h, t = (row.D - row.d) / 10;
    p.shape = revolveProfile({{A, 0},
                              {A, h},
                              {A - t, h},
                              {A - t, t},
                              {a + 2 * t, t},
                              {a + 2 * t, 0.7 * h},
                              {a + t, h},
                              {a, 0.8 * h},
                              {a + t, 0.45 * h},
                              {a + t, 0}},
                             "lip seal");
    const Dims dims{{"d", row.d}, {"D", row.D}, {"h", h}};
    const std::string designation = "Манжета 1.1-" + gostNumber(row.d) + "\xC3\x97" + gostNumber(row.D) + "-1 ГОСТ 8752-79";
    p.elementMap = namePartFaces(
        p.shape, "LipSeal",
        [&](const PartFace& g) -> FaceRole {
            if (g.type == GeomAbs_Cylinder && nearValue(g.radius, A)) return {"Outer"};
            if (g.type == GeomAbs_Plane && nearValue(g.centroid.Z(), 0)) return {"Face"};
            return {};
        },
        {"Outer", "Face"}, partAttributes("lip-seal", designation, dims));
    finish(p, "Манжета", designation, "", "Резина НБК с металлическим каркасом", kLipSealDensity);
    p.mateReferences = {faceReference(*p.elementMap, kAxisReference, "LipSeal:Outer"),
                        faceReference(*p.elementMap, kSeatReference, "LipSeal:Face")};
    p.dimensions = dims;
}

// ---------------------------------------------------------------- подшипники разделов 8

template <typename Part>
StandardPart wrap(StandardFamily family, const std::string& key, const Part& b) {
    StandardPart p;
    p.family = family;
    p.key = key;
    p.shape = b.shape;
    p.elementMap = b.elementMap;
    p.properties = b.properties;
    p.dimensions = b.dimensions;
    p.mateReferences = {faceReference(*b.elementMap, kAxisReference, "Bearing:Bore"),
                        faceReference(*b.elementMap, kSeatReference, "Bearing:InnerFace1")};
    return p;
}

template <typename T>
kernel::Result<T> notFound(StandardFamily family, const std::string& requested) {
    return kernel::Result<T>::failure(ErrorCode::Unsupported,
                                      "standard part " + standardFamilyInfo(family).id + " " + requested +
                                          " is not in the catalogue (" + join(standardDesignations(family)) + ")");
}

std::optional<int> ballNumber(const std::string& key) {
    for (int n : ballBearingNumbers())
        if (std::to_string(n) == key) return n;
    return std::nullopt;
}

bool isCircleGost(StandardFamily f) { return f == StandardFamily::CirclipShaftGost || f == StandardFamily::CirclipBoreGost; }
bool isCircleBore(StandardFamily f) { return f == StandardFamily::CirclipBoreDin || f == StandardFamily::CirclipBoreGost; }

}  // namespace

std::vector<StandardFamilyInfo> standardFamilies() {
    using F = StandardFamily;
    const std::string memory = "по памяти, без доступа к тексту стандарта";
    const std::string check = "требует сверки с официальным изданием (docs/qa/STANDARD_TABLES_CHECKLIST.md)";
    std::vector<StandardFamilyInfo> families{
        {F::BallRadial, "ball-radial", "ГОСТ 8338-75 / ISO 15", memory, check},
        {F::RollerCylindrical, "roller-cylindrical", "ГОСТ 8328-75 / ISO 15", memory, check},
        {F::RollerTapered, "roller-tapered", "ГОСТ 27365-87 / ISO 355", memory, check},
        {F::BallSelfAligning, "ball-self-aligning", "ГОСТ 5720-75 / ISO 15", memory + "; d, D, B, r — как у серий 02 и 03", check},
        {F::RollerDoubleRow, "roller-double", "ISO 15 (серия 30, NN30)", memory, check},
        {F::NeedleRoller, "needle", "ГОСТ 4657-82 / ISO 1206", memory + "; серия размеров 49", check},
        {F::ThrustBall, "thrust-ball", "ГОСТ 7872-89 / ISO 104", memory, check},
        {F::CirclipShaftDin, "circlip-shaft-din", "DIN 471", memory, check},
        {F::CirclipShaftGost, "circlip-shaft-gost", "ГОСТ 13942-86", memory + "; размеры приняты по DIN 471", check},
        {F::CirclipBoreDin, "circlip-bore-din", "DIN 472", memory, check},
        {F::CirclipBoreGost, "circlip-bore-gost", "ГОСТ 13943-86", memory + "; размеры приняты по DIN 472", check},
        {F::ORing, "o-ring", "ISO 3601-1", memory + "; ряд ГОСТ 9833 — отдельное семейство", check},
        {F::LipSeal, "lip-seal", "ГОСТ 8752-79", memory, check},
        {F::ORingGost, "o-ring-gost", "ГОСТ 9833-73", memory + "; выборка ряда d×D, диаметры сечения по обозначениям 19…58", check},
        {F::SplitPinGost, "split-pin-gost", "ГОСТ 397-79", memory + "; размеры приняты по ISO 1234", check},
        {F::SplitPinIso, "split-pin-iso", "ISO 1234", memory, check},
        {F::RivetRoundHead, "rivet-round", "ГОСТ 10299-80", memory, check},
        {F::RivetCountersunk, "rivet-countersunk", "ГОСТ 10300-80", memory, check},
        {F::LockWasherTab, "lock-washer-tab", "ГОСТ 13463-77", memory, check},
        {F::SetScrewCone, "set-screw-cone", "ГОСТ 1476-93", memory, check},
        {F::SetScrewFlat, "set-screw-flat", "ГОСТ 1477-93", memory, check},
        {F::SetScrewDog, "set-screw-dog", "ГОСТ 1478-93", memory, check},
        {F::SetScrewCup, "set-screw-cup", "ГОСТ 1479-93", memory, check},
        {F::CastleNut, "castle-nut", "ГОСТ 5918-73", memory, check},
        {F::CompressionSpring, "spring-compression", "ГОСТ 13765-86",
         memory + "; d и D1 из предпочтительных рядов, позиции таблиц ГОСТ 13766–13776 не внесены", check},
        {F::ExtensionSpring, "spring-extension", "ГОСТ 13765-86",
         memory + "; d и D1 из предпочтительных рядов, позиции таблиц ГОСТ 13766–13776 не внесены", check},
        {F::SplineShaftStraight, "spline-straight-shaft", "ГОСТ 1139-80", memory, check},
        {F::SplineHubStraight, "spline-straight-hub", "ГОСТ 1139-80", memory, check},
        {F::SplineShaftInvolute, "spline-involute-shaft", "ГОСТ 6033-80", memory + "; выборка D×m", check},
        {F::SplineHubInvolute, "spline-involute-hub", "ГОСТ 6033-80", memory + "; выборка D×m", check},
        {F::WoodruffKey, "woodruff-key", "ГОСТ 24071-97", memory, check},
        {F::SphericalRoller, "spherical-roller", "ГОСТ 5721-75 / ISO 15",
         memory + "; серии 22 и 23, обозначения ГОСТ 3505…3512 и 3605…3612", check},
    };
    for (StandardFamilyInfo& f : families) f.verification = verificationText(data::table(f.id)->verification, check);
    return families;
}

const StandardFamilyInfo& standardFamilyInfo(StandardFamily family) {
    const auto& all = cachedRows([] { return standardFamilies(); });
    return all[static_cast<std::size_t>(family)];
}

std::optional<StandardFamily> standardFamilyFromId(const std::string& id) {
    for (const StandardFamilyInfo& f : standardFamilies())
        if (f.id == id) return f.family;
    return std::nullopt;
}

std::vector<std::string> standardDesignations(StandardFamily family) {
    using F = StandardFamily;
    // The bearings of the first two families keep the order of their catalogues.
    if (family == F::BallRadial) {
        std::vector<std::string> out;
        for (int n : ballBearingNumbers()) out.push_back(std::to_string(n));
        return out;
    }
    return detail::tableKeys(family);
}

kernel::Result<std::vector<std::pair<std::string, double>>> standardDimensions(StandardFamily family,
                                                                               const std::string& designation) {
    using F = StandardFamily;
    const std::string key = normalized(designation);
    switch (family) {
        case F::BallRadial: {
            const auto n = ballNumber(key);
            if (!n) break;
            const BallBearingRow r = ballBearingRow(*n).value();
            return Dims{{"d", r.d}, {"D", r.D}, {"B", r.B}, {"r", r.r}};
        }
        case F::RollerCylindrical:
        case F::RollerTapered: {
            auto r = rollerBearingRow(designation);
            if (!r || (r.value().type == RollerBearingType::Tapered) != (family == F::RollerTapered)) break;
            const RollerBearingRow& v = r.value();
            if (family == F::RollerTapered) return Dims{{"d", v.d}, {"D", v.D}, {"T", v.T}, {"B", v.B}, {"C", v.C}, {"r", v.r}};
            return Dims{{"d", v.d}, {"D", v.D}, {"B", v.B}, {"r", v.r}};
        }
        case F::BallSelfAligning:
        case F::RollerDoubleRow:
        case F::SphericalRoller:
        case F::NeedleRoller: {
            const auto r = detail::tableRow(family, key);
            if (!r) break;
            return Dims{{"d", r->number("d")}, {"D", r->number("D")}, {"B", r->number("B")}, {"r", r->number("r")}};
        }
        case F::ThrustBall:
        case F::CirclipShaftDin:
        case F::CirclipShaftGost:
        case F::CirclipBoreDin:
        case F::CirclipBoreGost:
        case F::ORing:
        case F::LipSeal: {
            const auto r = detail::tableRow(family, key);
            if (!r) break;
            return r->values;
        }
        default:
            if (const detail::FamilyModel* m = extraModel(family)) {
                Dims dims = m->dimensions(key);
                if (!dims.empty()) return dims;
            }
            break;
    }
    return notFound<std::vector<std::pair<std::string, double>>>(family, designation);
}

std::optional<double> StandardPart::dimension(const std::string& k) const { return findDimension(dimensions, k); }

std::vector<double> standardLengths(StandardFamily family, const std::string& designation) {
    const detail::FamilyModel* m = extraModel(family);
    const std::string key = normalized(designation);
    if (!m || !m->lengths || m->dimensions(key).empty()) return {};
    return m->lengths(key);
}

double standardDefaultLength(StandardFamily family, const std::string& designation) {
    const std::string key = normalized(designation);
    if (standardLengths(family, key).empty()) return 0.0;
    return extraModel(family)->defaultLength(key);
}

kernel::Result<StandardPart> makeStandardPart(StandardFamily family, const std::string& designation,
                                              std::optional<double> length) {
    using F = StandardFamily;
    auto known = standardDimensions(family, designation);
    if (!known) return known.error();
    const std::string key = normalized(designation);
    const std::vector<double> lengths = standardLengths(family, key);
    if (length && lengths.empty())
        return kernel::Result<StandardPart>::failure(ErrorCode::InvalidInput, "standard part " + standardFamilyInfo(family).id +
                                                                                  " has no length parameter");
    const double chosen = lengths.empty() ? 0.0 : length.value_or(standardDefaultLength(family, key));
    if (!lengths.empty() && std::none_of(lengths.begin(), lengths.end(), [&](double l) { return nearValue(chosen, l); })) {
        std::vector<std::string> list;
        for (double l : lengths) list.push_back(numKey(l));
        return kernel::Result<StandardPart>::failure(ErrorCode::Unsupported, "standard part length " + numKey(chosen) +
                                                                                 " is not in the series (" + join(list) + ")");
    }
    try {
        if (family == F::BallRadial) {
            auto b = makeBallBearing(*ballNumber(key));
            if (!b) return b.error();
            StandardPart out = wrap(family, key, b.value());
            out.standard = standardSource(standardFamilyInfo(family).id, key, 0.0);
            return out;
        }
        if (family == F::RollerCylindrical || family == F::RollerTapered) {
            auto b = makeRollerBearing(designation);
            if (!b) return b.error();
            StandardPart out = wrap(family, b.value().row.number, b.value());
            out.standard = standardSource(standardFamilyInfo(family).id, out.key, 0.0);
            return out;
        }
        StandardPart p;
        p.family = family;
        p.key = key;
        switch (family) {
            case F::BallSelfAligning: {
                const auto t = detail::tableRow(family, key);
                BallBearingRow r;
                r.d = t->number("d");
                r.D = t->number("D");
                r.B = t->number("B");
                r.r = t->number("r");
                buildSelfAligning(p, r, key);
                break;
            }
            case F::RollerDoubleRow: buildDoubleRow(p, bearingRow3(*detail::tableRow(family, key))); break;
            case F::NeedleRoller: buildNeedle(p, bearingRow3(*detail::tableRow(family, key))); break;
            case F::SphericalRoller: {
                const auto t = detail::tableRow(family, key);
                p.key = t->designation;
                buildSpherical(p, *t);
                break;
            }
            case F::ThrustBall: {
                const ThrustRow r = thrustRow(*detail::tableRow(family, key));
                p.key = r.gost;
                buildThrust(p, r);
                break;
            }
            case F::CirclipShaftDin:
            case F::CirclipShaftGost:
            case F::CirclipBoreDin:
            case F::CirclipBoreGost:
                buildCirclip(p, circlipView(*detail::tableRow(family, key)), isCircleBore(family), isCircleGost(family));
                break;
            case F::ORing:
                buildORing(p, oRingRow(*detail::tableRow(family, key)));
                break;
            case F::LipSeal:
                buildLipSeal(p, lipRow(*detail::tableRow(family, key)));
                break;
            default: extraModel(family)->build(p, key, chosen); break;
        }
        requireValid(p.shape, p.key);
        p.standard = standardSource(standardFamilyInfo(family).id, p.key, chosen);
        return p;
    } catch (const PartFailure& e) {
        return kernel::Result<StandardPart>::failure(e.code, e.message);
    } catch (const Standard_Failure& e) {
        return kernel::Result<StandardPart>::failure(ErrorCode::OperationFailed, std::string("OCCT failure while building standard part: ") +
                                                                                     (e.GetMessageString() ? e.GetMessageString() : ""));
    }
}

PartData toPartData(const StandardPart& part) {
    PartData d;
    d.shape = part.shape;
    d.elementMap = part.elementMap;
    d.mateReferences = part.mateReferences;
    d.standard = part.standard;
    return d;
}

PartProperties toPartProperties(const StandardPart& part) {
    PartProperties p;
    p.name = part.properties.designation;
    p.material = part.properties.material;
    p.density = part.properties.density;
    if (part.properties.name == "Подшипник") p.sectionCut = true;
    return p;
}

kernel::Result<DefinitionId> addStandardPart(AssemblyDocument& document, const StandardPart& part) {
    return document.addPart(part.properties.designation, toPartData(part), toPartProperties(part));
}

}  // namespace bendcore::assembly_v2::fasteners
