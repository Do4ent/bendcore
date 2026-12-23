// Stage D1b shaft connections: straight-sided splines GOST 1139-80 and involute splines
// GOST 6033-80 (shaft and hub). Table values are written from memory and require checking; the
// fillets, chamfers and the hub outer diameter are not defined by these standards here and are
// conditional. docs/assembly/FASTENERS.md, section 16.

#include "families_geometry.hpp"

#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <Geom_BSplineCurve.hxx>
#include <TColgp_HArray1OfPnt.hxx>

namespace bendcore::assembly_v2::fasteners::detail {
namespace {

using kernel::ErrorCode;

constexpr double kHubFactor = 1.4;  // conditional outer diameter of the hub over D

std::vector<double> splineLengthSeries(double D) {
    static const double series[] = {10, 12, 16, 20, 25, 32, 40, 50, 63, 80, 100, 125, 160, 200, 250};
    std::vector<double> out;
    for (double l : series)
        if (l >= 0.4 * D && l <= 5 * D) out.push_back(l);
    return out;
}
double splineDefaultFor(double D) {
    const std::vector<double> list = splineLengthSeries(D);
    double best = list.front();
    for (double l : list)
        if (std::abs(l - 1.25 * D) < std::abs(best - 1.25 * D)) best = l;
    return best;
}

gp_Pnt at(double r, double a) { return gp_Pnt(r * std::cos(a), r * std::sin(a), 0); }

void addArc(BRepBuilderAPI_MakeWire& w, double r, double a0, double a1) {
    GC_MakeArcOfCircle arc(at(r, a0), at(r, (a0 + a1) / 2), at(r, a1));
    if (!arc.IsDone()) partFail(ErrorCode::OperationFailed, "spline profile arc failed");
    w.Add(BRepBuilderAPI_MakeEdge(arc.Value()).Edge());
}
void addLine(BRepBuilderAPI_MakeWire& w, const gp_Pnt& a, const gp_Pnt& b) {
    w.Add(BRepBuilderAPI_MakeEdge(a, b).Edge());
}

TopoDS_Shape extrudeProfile(const BRepBuilderAPI_MakeWire& w, double length) {
    BRepBuilderAPI_MakeWire copy = w;
    if (!copy.IsDone()) partFail(ErrorCode::OperationFailed, "spline profile is not closed");
    return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(copy.Wire(), true).Face(), gp_Vec(0, 0, length)).Shape();
}

// ---------------------------------------------------------------- straight-sided, GOST 1139

struct StraightRow {
    const char* series;  // «л» light, «с» medium, «т» heavy
    int z;
    double d, D, b;
    std::string key() const {
        return std::to_string(z) + "x" + numberKey(d) + "x" + numberKey(D) + "x" + numberKey(b);
    }
};

const std::vector<StraightRow>& straightRows() {
    static const std::vector<StraightRow> t{
        // light
        {"л", 6, 23, 26, 6},  {"л", 6, 26, 30, 6},  {"л", 6, 28, 32, 7},  {"л", 8, 32, 36, 6},  {"л", 8, 36, 40, 7},
        {"л", 8, 42, 46, 8},  {"л", 8, 46, 50, 9},  {"л", 8, 52, 58, 10}, {"л", 8, 56, 62, 10}, {"л", 8, 62, 68, 12},
        {"л", 10, 72, 78, 12}, {"л", 10, 82, 88, 12},
        // medium
        {"с", 6, 11, 14, 3},  {"с", 6, 13, 16, 3.5}, {"с", 6, 16, 20, 4}, {"с", 6, 18, 22, 5},  {"с", 6, 21, 25, 5},
        {"с", 6, 23, 28, 6},  {"с", 6, 26, 32, 6},  {"с", 6, 28, 34, 7},  {"с", 8, 32, 38, 6},  {"с", 8, 36, 42, 7},
        {"с", 8, 42, 48, 8},  {"с", 8, 46, 54, 9},  {"с", 8, 52, 60, 10}, {"с", 8, 56, 65, 10}, {"с", 8, 62, 72, 12},
        // heavy
        {"т", 10, 16, 20, 2.5}, {"т", 10, 18, 23, 3}, {"т", 10, 21, 26, 3}, {"т", 10, 23, 29, 4},
        {"т", 10, 26, 32, 4},  {"т", 10, 28, 35, 4}, {"т", 10, 32, 40, 5}, {"т", 10, 36, 45, 5},
        {"т", 10, 42, 52, 6},  {"т", 10, 46, 56, 7}};
    return t;
}

const StraightRow* straightRow(const std::string& key) {
    for (const StraightRow& r : straightRows())
        if (r.key() == key) return &r;
    return nullptr;
}
std::vector<std::string> straightKeys() {
    std::vector<std::string> out;
    for (const StraightRow& r : straightRows()) out.push_back(r.key());
    return out;
}
Dims straightDims(const std::string& key) {
    const StraightRow* r = straightRow(key);
    if (!r) return {};
    return {{"z", double(r->z)}, {"d", r->d}, {"D", r->D}, {"b", r->b}};
}
std::vector<double> straightLengths(const std::string& key) { return splineLengthSeries(straightRow(key)->D); }
double straightDefault(const std::string& key) { return splineDefaultFor(straightRow(key)->D); }

// Teeth of width b centred on the angles 2 pi i / z, flanks parallel to the tooth axis.
TopoDS_Shape straightProfile(const StraightRow& row, double length) {
    const double r = row.d / 2, R = row.D / 2, h = row.b / 2;
    const double aR = std::asin(h / R), ar = std::asin(h / r), step = 2 * kPiD / row.z;
    BRepBuilderAPI_MakeWire w;
    for (int i = 0; i < row.z; ++i) {
        const double c = i * step;
        const gp_Pnt lowStart = at(r, c - ar), highStart = at(R, c - aR), highEnd = at(R, c + aR), lowEnd = at(r, c + ar);
        addLine(w, lowStart, highStart);
        addArc(w, R, c - aR, c + aR);
        addLine(w, highEnd, lowEnd);
        addArc(w, r, c + ar, c + step - ar);
    }
    return extrudeProfile(w, length);
}

void nameSpline(StandardPart& p, const std::string& designation, const Dims& dims, double outerRadius) {
    p.elementMap = namePartFaces(
        p.shape, "Spline",
        [&](const PartFace& f) -> FaceRole {
            if (f.type == GeomAbs_Plane && std::abs(f.normal.Z()) > 1 - 1e-9)
                return {std::abs(f.centroid.Z()) < 1e-6 ? "End1" : "End2"};
            if (outerRadius > 0 && f.type == GeomAbs_Cylinder && nearly(f.radius, outerRadius)) return {"Outer"};
            if (f.type == GeomAbs_Cylinder)
                return {"Cylinder", true, f.radius * 1e6 + std::atan2(f.centroid.Y(), f.centroid.X())};
            return {};
        },
        {"End1", "End2", "Cylinder1"}, partAttributes("spline", designation, dims));
}

void finishSpline(StandardPart& p, const std::string& name, const std::string& designation, const Dims& dims, bool hub,
                  double outerRadius) {
    nameSpline(p, designation, dims, hub ? outerRadius : 0);
    finishPart(p, name, designation, "", "Сталь 45 ГОСТ 1050-2013", kSteelDensity);
    setReferences(p, "Spline", hub ? "Outer" : "Cylinder1", "End1");
    p.dimensions = dims;
}

void buildStraight(StandardPart& p, const std::string& key, double length, bool hub) {
    const StraightRow& row = *straightRow(key);
    const double outer = kHubFactor * row.D / 2;
    TopoDS_Shape profile = straightProfile(row, length);
    p.shape = hub ? singleSolid(cutShape(cylinderShape(outer, 0, length), profile, "spline hub"), "spline hub") : profile;
    Dims dims = straightDims(key);
    dims.emplace_back("L", length);
    if (hub) dims.emplace_back("Do", 2 * outer);
    const std::string designation = std::string(hub ? "Втулка шлицевая " : "Вал шлицевый ") + std::to_string(row.z) + "\xC3\x97" +
                                    gostNumber(row.d) + "\xC3\x97" + gostNumber(row.D) + "\xC3\x97" + gostNumber(row.b) +
                                    ", L " + gostNumber(length) + " ГОСТ 1139-80";
    finishSpline(p, hub ? "Втулка шлицевая" : "Вал шлицевый", designation, dims, hub, outer);
}
void buildStraightShaft(StandardPart& p, const std::string& k, double l) { buildStraight(p, k, l, false); }
void buildStraightHub(StandardPart& p, const std::string& k, double l) { buildStraight(p, k, l, true); }

// ---------------------------------------------------------------- involute, GOST 6033

struct InvoluteRow {
    double D, m;
    int z;
    std::string key() const { return numberKey(D) + "x" + numberKey(m); }
};

const std::vector<InvoluteRow>& involuteRows() {
    static const std::vector<InvoluteRow> t{{20, 1, 18},    {25, 1.25, 18}, {30, 1.25, 22}, {35, 2, 16}, {40, 2, 18},
                                            {45, 2, 21},    {50, 2, 23},    {55, 3, 17},    {60, 3, 18}, {70, 3, 22},
                                            {80, 3, 25}};
    return t;
}

const InvoluteRow* involuteRow(const std::string& key) {
    for (const InvoluteRow& r : involuteRows())
        if (r.key() == key) return &r;
    return nullptr;
}
std::vector<std::string> involuteKeys() {
    std::vector<std::string> out;
    for (const InvoluteRow& r : involuteRows()) out.push_back(r.key());
    return out;
}

// Basic profile: pressure angle 30 degrees, pitch diameter m z, tooth thickness on the pitch circle
// s = pi m / 2 + 2 x m tan 30 with the shift x m = (D - m z - 1.1 m) / 2.
Dims involuteDims(const std::string& key) {
    const InvoluteRow* r = involuteRow(key);
    if (!r) return {};
    const double xm = (r->D - r->m * r->z - 1.1 * r->m) / 2;
    const double s = kPiD * r->m / 2 + 2 * xm * std::tan(kPiD / 6);
    return {{"D", r->D}, {"m", r->m}, {"z", double(r->z)}, {"dp", r->m * r->z}, {"db", r->m * r->z * std::cos(kPiD / 6)},
            {"s", s}, {"da", r->D - 0.2 * r->m}, {"df", r->D - 2.2 * r->m}, {"Da", r->D - 2 * r->m}};
}
std::vector<double> involuteLengths(const std::string& key) { return splineLengthSeries(involuteRow(key)->D); }
double involuteDefault(const std::string& key) { return splineDefaultFor(involuteRow(key)->D); }

// External involute profile with tooth thickness s on the pitch circle rp, tips on ra, roots on rf.
TopoDS_Shape involuteProfile(const Dims& dims, int z, double ra, double rf, double length) {
    const double rp = dimOf(dims, "dp") / 2, rb = dimOf(dims, "db") / 2, s = dimOf(dims, "s");
    const double alpha = kPiD / 6, inv0 = std::tan(alpha) - alpha, step = 2 * kPiD / z;
    auto halfAngle = [&](double r) {
        const double a = std::acos(std::min(1.0, rb / std::max(r, rb)));
        return s / (2 * rp) + inv0 - (std::tan(a) - a);
    };
    const double start = std::max(rf, rb);
    const double atRoot = halfAngle(start), atTip = halfAngle(ra);
    if (!(atTip > 0) || !(atRoot < step / 2) || !(start < ra))
        partFail(ErrorCode::InvalidInput, "spline profile does not fit: pointed teeth or no root space");
    BRepBuilderAPI_MakeWire w;
    // Flank points from r0 to r1 (angle = centre + side * halfAngle(r)).
    auto flank = [&](double centre, double side, bool outward) {
        const int n = 12;
        Handle(TColgp_HArray1OfPnt) pts = new TColgp_HArray1OfPnt(1, n + 1);
        for (int i = 0; i <= n; ++i) {
            const double f = static_cast<double>(outward ? i : n - i) / n;
            const double r = start + (ra - start) * f;
            pts->SetValue(i + 1, at(r, centre + side * halfAngle(r)));
        }
        GeomAPI_Interpolate interp(pts, false, 1e-9);
        interp.Perform();
        if (!interp.IsDone()) partFail(ErrorCode::OperationFailed, "spline flank failed");
        w.Add(BRepBuilderAPI_MakeEdge(interp.Curve()).Edge());
    };
    for (int i = 0; i < z; ++i) {
        const double c = i * step;
        // Below the base circle the flank is radial.
        if (rf < start - 1e-9) addLine(w, at(rf, c - atRoot), at(start, c - atRoot));
        flank(c, -1, true);
        addArc(w, ra, c - atTip, c + atTip);
        flank(c, 1, false);
        if (rf < start - 1e-9) addLine(w, at(start, c + atRoot), at(rf, c + atRoot));
        addArc(w, rf, c + atRoot, c + step - atRoot);
    }
    return extrudeProfile(w, length);
}

void buildInvolute(StandardPart& p, const std::string& key, double length, bool hub) {
    const InvoluteRow& row = *involuteRow(key);
    Dims dims = involuteDims(key);
    const double outer = kHubFactor * row.D / 2;
    const double ra = hub ? row.D / 2 : dimOf(dims, "da") / 2;
    const double rf = hub ? dimOf(dims, "Da") / 2 : dimOf(dims, "df") / 2;
    TopoDS_Shape profile = involuteProfile(dims, row.z, ra, rf, length);
    p.shape = hub ? singleSolid(cutShape(cylinderShape(outer, 0, length), profile, "spline hub"), "spline hub") : profile;
    dims.emplace_back("L", length);
    if (hub) dims.emplace_back("Do", 2 * outer);
    const std::string designation = std::string(hub ? "Втулка шлицевая эвольвентная " : "Вал шлицевый эвольвентный ") + gostNumber(row.D) +
                                    "\xC3\x97" + gostNumber(row.m) + ", L " + gostNumber(length) + " ГОСТ 6033-80";
    finishSpline(p, hub ? "Втулка шлицевая" : "Вал шлицевый", designation, dims, hub, outer);
}
void buildInvoluteShaft(StandardPart& p, const std::string& k, double l) { buildInvolute(p, k, l, false); }
void buildInvoluteHub(StandardPart& p, const std::string& k, double l) { buildInvolute(p, k, l, true); }

}  // namespace

const std::vector<FamilyModel>& shaftConnectionFamilies() {
    using F = StandardFamily;
    static const std::vector<FamilyModel> t{
        {F::SplineShaftStraight, straightKeys, straightDims, straightLengths, straightDefault, buildStraightShaft},
        {F::SplineHubStraight, straightKeys, straightDims, straightLengths, straightDefault, buildStraightHub},
        {F::SplineShaftInvolute, involuteKeys, involuteDims, involuteLengths, involuteDefault, buildInvoluteShaft},
        {F::SplineHubInvolute, involuteKeys, involuteDims, involuteLengths, involuteDefault, buildInvoluteHub},
    };
    return t;
}

}  // namespace bendcore::assembly_v2::fasteners::detail
