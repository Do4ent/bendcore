// Stage D1b shaft connections: straight-sided splines GOST 1139-80 and involute splines
// GOST 6033-80 (shaft and hub). Table values are data/standards/spline-*.json and require checking; the
// fillets, chamfers and the hub outer diameter are not defined by these standards here and are
// conditional. docs/assembly/FASTENERS.md, section 16.

#include "families_geometry.hpp"
#include "table_access.hpp"

#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <Geom_BSplineCurve.hxx>
#include <TColgp_HArray1OfPnt.hxx>

namespace bendcore::assembly_v2::fasteners::detail {
namespace {

using kernel::ErrorCode;

constexpr double kHubFactor = 1.4;  // conditional outer diameter of the hub over D

// Default length: the member of the row's series nearest to 1.25 D.
double splineDefaultFor(const std::vector<double>& list, double D) {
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
    std::string series;  // «л» light, «с» medium, «т» heavy
    int z;
    double d, D, b;
};

// Row of data/standards/spline-straight-shaft.json or spline-straight-hub.json.
std::optional<StraightRow> straightRow(StandardFamily family, const std::string& key) {
    const auto r = tableRow(family, key);
    if (!r) return std::nullopt;
    return StraightRow{r->series, static_cast<int>(r->number("z")), r->number("d"), r->number("D"), r->number("b")};
}
template <StandardFamily F>
Dims straightDims(const std::string& key) {
    const auto r = straightRow(F, key);
    if (!r) return {};
    return {{"z", double(r->z)}, {"d", r->d}, {"D", r->D}, {"b", r->b}};
}
template <StandardFamily F>
std::vector<double> splineLengths(const std::string& key) {
    const auto r = tableRow(F, key);
    return r ? r->lengths : std::vector<double>{};
}
template <StandardFamily F>
double splineDefault(const std::string& key) {
    return splineDefaultFor(splineLengths<F>(key), tableRow(F, key)->number("D"));
}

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
    const StandardFamily family = hub ? StandardFamily::SplineHubStraight : StandardFamily::SplineShaftStraight;
    const StraightRow row = *straightRow(family, key);
    const double outer = kHubFactor * row.D / 2;
    TopoDS_Shape profile = straightProfile(row, length);
    p.shape = hub ? singleSolid(cutShape(cylinderShape(outer, 0, length), profile, "spline hub"), "spline hub") : profile;
    Dims dims{{"z", double(row.z)}, {"d", row.d}, {"D", row.D}, {"b", row.b}};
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
};

// Row of data/standards/spline-involute-shaft.json or spline-involute-hub.json.
std::optional<InvoluteRow> involuteRow(StandardFamily family, const std::string& key) {
    const auto r = tableRow(family, key);
    if (!r) return std::nullopt;
    return InvoluteRow{r->number("D"), r->number("m"), static_cast<int>(r->number("z"))};
}

// Basic profile: pressure angle 30 degrees, pitch diameter m z, tooth thickness on the pitch circle
// s = pi m / 2 + 2 x m tan 30 with the shift x m = (D - m z - 1.1 m) / 2.
template <StandardFamily F>
Dims involuteDims(const std::string& key) {
    const auto r = involuteRow(F, key);
    if (!r) return {};
    const double xm = (r->D - r->m * r->z - 1.1 * r->m) / 2;
    const double s = kPiD * r->m / 2 + 2 * xm * std::tan(kPiD / 6);
    return {{"D", r->D}, {"m", r->m}, {"z", double(r->z)}, {"dp", r->m * r->z}, {"db", r->m * r->z * std::cos(kPiD / 6)},
            {"s", s}, {"da", r->D - 0.2 * r->m}, {"df", r->D - 2.2 * r->m}, {"Da", r->D - 2 * r->m}};
}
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
    const StandardFamily family = hub ? StandardFamily::SplineHubInvolute : StandardFamily::SplineShaftInvolute;
    const InvoluteRow row = *involuteRow(family, key);
    Dims dims = hub ? involuteDims<StandardFamily::SplineHubInvolute>(key) : involuteDims<StandardFamily::SplineShaftInvolute>(key);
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
        {F::SplineShaftStraight, keysOf<F::SplineShaftStraight>, straightDims<F::SplineShaftStraight>,
         splineLengths<F::SplineShaftStraight>, splineDefault<F::SplineShaftStraight>, buildStraightShaft},
        {F::SplineHubStraight, keysOf<F::SplineHubStraight>, straightDims<F::SplineHubStraight>,
         splineLengths<F::SplineHubStraight>, splineDefault<F::SplineHubStraight>, buildStraightHub},
        {F::SplineShaftInvolute, keysOf<F::SplineShaftInvolute>, involuteDims<F::SplineShaftInvolute>,
         splineLengths<F::SplineShaftInvolute>, splineDefault<F::SplineShaftInvolute>, buildInvoluteShaft},
        {F::SplineHubInvolute, keysOf<F::SplineHubInvolute>, involuteDims<F::SplineHubInvolute>,
         splineLengths<F::SplineHubInvolute>, splineDefault<F::SplineHubInvolute>, buildInvoluteHub},
    };
    return t;
}

}  // namespace bendcore::assembly_v2::fasteners::detail
