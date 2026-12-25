// Stage D1b springs (GOST 13765-86): compression springs with closed ground ends and extension
// springs with German loops. The wire is a circle swept along a helix (the extension spring takes
// the exact helix of stage B2 of the part plan, modeling::helixEdge; the compression spring has a
// varying pitch and builds its own curve on the cylinder). The d x D1 sizes come from the preferred series; the
// positions of the parameter tables GOST 13766-13776 are not entered, the force values are
// computed by the formulas below. Everything requires checking (docs/assembly/FASTENERS.md, 15).

#include "families_geometry.hpp"
#include "table_access.hpp"

#include <cmath>

#include <bendcore/modeling/curves.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepLib.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <Geom2dConvert_CompCurveToBSplineCurve.hxx>
#include <Geom2d_BezierCurve.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom_BezierCurve.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <TColgp_Array1OfPnt.hxx>
#include <TColgp_Array1OfPnt2d.hxx>

namespace bendcore::assembly_v2::fasteners::detail {
namespace {

using kernel::ErrorCode;

// Shear modulus of spring steel (MPa) and the stress at the largest force used to size the pitch.
constexpr double kShearModulus = data::kSpringShearModulus;
constexpr double kMaxStress = 560.0;
// Pitch of the closed end coils over the wire diameter (a hair of clearance so that the sweep does
// not touch itself).
constexpr double kClosedPitch = 1.002;

struct SpringRow {
    double d, D1;
    int n;  // working coils
};

// Row of data/standards/spring-compression.json or spring-extension.json.
std::optional<SpringRow> springRow(StandardFamily family, const std::string& key) {
    const auto r = tableRow(family, key);
    if (!r) return std::nullopt;
    return SpringRow{r->number("d"), r->number("D1"), static_cast<int>(r->number("n"))};
}

// Common values of GOST 13765: mean diameter D, stiffness of one coil c1 (N/mm), the largest force
// F3 (N, with the Wahl factor) and the deflection of one coil at F3.
Dims springBase(const SpringRow& r) {
    const double D = r.D1 - r.d, C = D / r.d;
    const double k = (4 * C - 1) / (4 * C - 4) + 0.615 / C;
    const double c1 = kShearModulus * std::pow(r.d, 4) / (8 * D * D * D);
    const double F3 = kPiD * r.d * r.d * r.d * kMaxStress / (8 * D * k);
    return {{"d", r.d}, {"D1", r.D1}, {"D", D}, {"n", double(r.n)}, {"c1", c1}, {"F3", F3}, {"s31", F3 / c1}};
}

Dims compressionDims(const std::string& key) {
    const auto r = springRow(StandardFamily::CompressionSpring, key);
    if (!r) return {};
    Dims out = springBase(*r);
    const double t = r->d + dimOf(out, "s31");
    out.emplace_back("n1", r->n + 2);
    out.emplace_back("t", t);
    out.emplace_back("l0", r->n * t + 1.5 * r->d);
    out.emplace_back("l3", (r->n + 1.5) * r->d);
    return out;
}

// Loop: the transition from the coil to the loop plane spans dz = d along the axis.
double extensionLength(const SpringRow& r) {
    const double R = (r.D1 - r.d) / 2;
    return r.n * r.d * kClosedPitch + 2 * r.d + 4 * R - r.d;
}

Dims extensionDims(const std::string& key) {
    const auto r = springRow(StandardFamily::ExtensionSpring, key);
    if (!r) return {};
    Dims out = springBase(*r);
    out.emplace_back("n1", r->n);
    out.emplace_back("t", r->d * kClosedPitch);
    out.emplace_back("l0", extensionLength(*r));
    return out;
}

TopoDS_Wire wireSection(const gp_Pnt& at, const gp_Vec& tangent, double radius) {
    return BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(at, gp_Dir(tangent)), radius)).Edge()).Wire();
}

// Circle of the wire swept along the centre line (corrected Frenet frame).
TopoDS_Shape sweepWire(const TopoDS_Wire& spine, const TopoDS_Wire& section) {
    BRepOffsetAPI_MakePipeShell pipe(spine);
    pipe.SetMode(false);
    pipe.Add(section);
    pipe.Build();
    if (!pipe.IsDone() || !pipe.MakeSolid()) partFail(ErrorCode::OperationFailed, "spring sweep failed");
    TopoDS_Shape out = pipe.Shape();
    if (shapeVolume(out) < 0) out.Reverse();
    return out;
}

void nameSpring(StandardPart& p, const std::string& designation, const Dims& dims, double seatZ, bool ground) {
    p.elementMap = namePartFaces(
        p.shape, "Spring",
        [&](const PartFace& f) -> FaceRole {
            if (ground && f.type == GeomAbs_Plane && std::abs(f.normal.Z()) > 1 - 1e-9)
                return {std::abs(f.centroid.Z() - seatZ) < 1e-6 ? "End1" : "End2"};
            return {"Surface", true, f.centroid.Z()};
        },
        ground ? std::vector<std::string>{"End1", "End2"} : std::vector<std::string>{"Surface1"},
        partAttributes("spring", designation, dims));
}

// Helix with closed ground ends from z = 0 to z = l0 = n t + (support - 0.5) d: `support` end coils
// in total (half at each end), n working coils of pitch t.
TopoDS_Shape compressionShape(double d, double R, double n, double support, double t) {
    const double rw = d / 2, l0 = n * t + (support - 0.5) * d;
    const double closed = d * kClosedPitch;

    // The centre line is a curve on the cylinder of the mean radius: z is the integral of the pitch
    // over the turns; the pitch ramps linearly from the closed to the working value over half a
    // turn centred on the end of the first turn (and mirrored at the other end).
    struct Node {
        double turn, pitch;
    };
    const double N = n + support, end = support / 2;
    const std::vector<Node> nodes{{0, closed},        {end - 0.25, closed},     {end + 0.25, t},
                                  {N - end - 0.25, t}, {N - end + 0.25, closed}, {N, closed}};
    Geom2dConvert_CompCurveToBSplineCurve join;
    double z = 0;
    for (std::size_t i = 0; i + 1 < nodes.size(); ++i) {
        const Node &a = nodes[i], &b = nodes[i + 1];
        const double turns = b.turn - a.turn, z1 = z + (a.pitch + b.pitch) / 2 * turns;
        // u = angle, v = height: a quadratic Bezier reproduces the integral of a linear pitch.
        TColgp_Array1OfPnt2d poles(1, 3);
        poles.SetValue(1, gp_Pnt2d(2 * kPiD * a.turn, z));
        poles.SetValue(2, gp_Pnt2d(kPiD * (a.turn + b.turn), z + a.pitch * turns / 2));
        poles.SetValue(3, gp_Pnt2d(2 * kPiD * b.turn, z1));
        if (!join.Add(Handle(Geom2d_BezierCurve)(new Geom2d_BezierCurve(poles)), 1e-9))
            partFail(ErrorCode::OperationFailed, "spring centre line is not continuous");
        z = z1;
    }
    Handle(Geom_CylindricalSurface) surface = new Geom_CylindricalSurface(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), R);
    BRepBuilderAPI_MakeEdge edge(join.BSplineCurve(), surface);
    if (!edge.IsDone() || !BRepLib::BuildCurves3d(edge.Edge()))
        partFail(ErrorCode::OperationFailed, "spring centre line failed");
    BRepAdaptor_Curve curve(edge.Edge());
    gp_Pnt start;
    gp_Vec tangent;
    curve.D1(curve.FirstParameter(), start, tangent);
    // The pitch varies, so the section follows the curve (a fixed binormal, as in the constant pitch
    // spring of stage B2, would squash it on the working turns).
    const TopoDS_Shape wound = sweepWire(BRepBuilderAPI_MakeWire(edge.Edge()).Wire(), wireSection(start, tangent, rw));

    // Grinding: flat ends a quarter wire above the first coil centre, the free length l0 apart.
    const double z0 = d / 4;
    BRepAlgoAPI_Common common(wound, cylinderShape(R + d, z0, l0));
    if (!common.IsDone()) partFail(ErrorCode::OperationFailed, "spring end grinding failed");
    TopoDS_Shape ground = singleSolid(common.Shape(), "spring");
    gp_Trsf down;
    down.SetTranslation(gp_Vec(0, 0, -z0));
    ground = BRepBuilderAPI_Transform(ground, down, true).Shape();
    return ground;

}

void buildCompression(StandardPart& p, const std::string& key, double) {
    const SpringRow row = *springRow(StandardFamily::CompressionSpring, key);
    const Dims dims = compressionDims(key);
    p.shape = compressionShape(row.d, dimOf(dims, "D") / 2, row.n, 2.0, dimOf(dims, "t"));

    const std::string designation = "Пружина сжатия " + gostNumber(row.d) + "\xC3\x97" + gostNumber(row.D1) + "\xC3\x97" +
                                    std::to_string(row.n) + " ГОСТ 13765-86";
    nameSpring(p, designation, dims, 0, true);
    finishPart(p, "Пружина", designation, "", "Сталь 65Г ГОСТ 14959-2016", kSpringSteelDensity);
    p.mateReferences = {faceReference(*p.elementMap, kSeatReference, "Spring:End1")};
    p.dimensions = dims;
}

void buildExtension(StandardPart& p, const std::string& key, double) {
    const SpringRow row = *springRow(StandardFamily::ExtensionSpring, key);
    const Dims dims = extensionDims(key);
    const double d = row.d, R = dimOf(dims, "D") / 2, t = dimOf(dims, "t"), H = row.n * t, dz = d;

    modeling::HelixParams h;
    h.definition = modeling::HelixDefinition::PitchTurns;
    h.radius = R;
    h.pitch = t;
    h.turns = row.n;
    h.startAngle = -kPiD / 2;
    auto helix = modeling::helixEdge(h);
    if (!helix) partFail(helix.error().code, "spring: " + helix.error().message);
    const gp_Vec along = gp_Vec(2 * kPiD * R, 0, t).Normalized();  // tangent at both ends of the helix
    const gp_Pnt first(0, -R, 0), last(0, -R, H);

    auto bezier = [](const gp_Pnt& a, const gp_Pnt& b, const gp_Pnt& c, const gp_Pnt& e) {
        TColgp_Array1OfPnt poles(1, 4);
        poles.SetValue(1, a);
        poles.SetValue(2, b);
        poles.SetValue(3, c);
        poles.SetValue(4, e);
        return BRepBuilderAPI_MakeEdge(Handle(Geom_BezierCurve)(new Geom_BezierCurve(poles))).Edge();
    };
    // Loops in the XZ plane (through the axis), 300 degrees each.
    auto loop = [&](double cz, double from, double mid, double to) {
        auto at = [&](double deg) { return gp_Pnt(R * std::cos(deg * kPiD / 180), 0, cz + R * std::sin(deg * kPiD / 180)); };
        GC_MakeArcOfCircle arc(at(from), at(mid), at(to));
        if (!arc.IsDone()) partFail(ErrorCode::OperationFailed, "spring loop failed");
        return BRepBuilderAPI_MakeEdge(arc.Value()).Edge();
    };
    BRepBuilderAPI_MakeWire spine;
    spine.Add(loop(-dz - R, 30, -120, 90));
    spine.Add(bezier(gp_Pnt(0, 0, -dz), gp_Pnt(R, 0, -dz), first.Translated(-R * along), first));
    spine.Add(helix.value());
    spine.Add(bezier(last, last.Translated(R * along), gp_Pnt(-R, 0, H + dz), gp_Pnt(0, 0, H + dz)));
    spine.Add(loop(H + dz + R, -90, 60, 210));
    if (!spine.IsDone()) partFail(ErrorCode::OperationFailed, "spring centre line failed");

    BRepAdaptor_Curve c(loop(-dz - R, 30, -120, 90));
    gp_Pnt start;
    gp_Vec tangent;
    c.D1(c.FirstParameter(), start, tangent);
    p.shape = sweepWire(spine.Wire(), wireSection(start, tangent, d / 2));

    const std::string designation = "Пружина растяжения " + gostNumber(row.d) + "\xC3\x97" + gostNumber(row.D1) +
                                    "\xC3\x97" + std::to_string(row.n) + " ГОСТ 13765-86";
    nameSpring(p, designation, dims, 0, false);
    finishPart(p, "Пружина", designation, "", "Сталь 65Г ГОСТ 14959-2016", kSpringSteelDensity);
    p.mateReferences.clear();  // the body has no planar or cylindrical face to mate by
    p.dimensions = dims;
}

}  // namespace

const std::vector<FamilyModel>& springFamilies() {
    using F = StandardFamily;
    static const std::vector<FamilyModel> t{
        {F::CompressionSpring, keysOf<F::CompressionSpring>, compressionDims, nullptr, nullptr, buildCompression},
        {F::ExtensionSpring, keysOf<F::ExtensionSpring>, extensionDims, nullptr, nullptr, buildExtension},
    };
    return t;
}

}  // namespace bendcore::assembly_v2::fasteners::detail

namespace bendcore::assembly_v2::fasteners {

kernel::Result<StandardPart> makeCompressionSpring(double wire, double meanDiameter, double coils, double endCoils,
                                                   double length) {
    using R = kernel::Result<StandardPart>;
    if (!(wire > 0 && meanDiameter > wire && coils >= 1))
        return R::failure(kernel::ErrorCode::InvalidInput, "spring wire, diameter or coils are out of range");
    if (!(endCoils >= 1 && endCoils <= 4))
        return R::failure(kernel::ErrorCode::InvalidInput, "the number of end coils must be from 1 to 4");
    const double pitch = (length - (endCoils - 0.5) * wire) / coils;
    if (!(pitch > wire * detail::kClosedPitch))
        return R::failure(kernel::ErrorCode::InvalidInput, "the coils of the model would touch: choose a smaller deflection");
    try {
        StandardPart p;
        p.family = StandardFamily::CompressionSpring;
        const std::string size = detail::gostNumber(wire) + "\xC3\x97" + detail::gostNumber(meanDiameter + wire) + "\xC3\x97" +
                                 detail::gostNumber(coils);
        p.key = size;
        p.shape = detail::compressionShape(wire, meanDiameter / 2, coils, endCoils, pitch);
        const detail::Dims dims{{"d", wire}, {"D", meanDiameter}, {"n", coils}, {"n1", coils + endCoils}, {"t", pitch}, {"l0", length}};
        const std::string designation = "Пружина сжатия " + size;
        detail::nameSpring(p, designation, dims, 0, true);
        detail::finishPart(p, "Пружина", designation, "", "Сталь 65Г ГОСТ 14959-2016", kSpringSteelDensity);
        p.mateReferences = {detail::faceReference(*p.elementMap, kSeatReference, "Spring:End1")};
        p.dimensions = dims;
        return p;
    } catch (const detail::PartFailure& e) {
        return R::failure(e.code, e.message);
    } catch (const Standard_Failure& e) {
        return R::failure(kernel::ErrorCode::OperationFailed, std::string("OCCT failure while building standard part: ") + (e.GetMessageString() ? e.GetMessageString() : ""));
    }
}

}  // namespace bendcore::assembly_v2::fasteners

namespace bendcore::assembly_v2::fasteners {

namespace {

SpringPosition positionOf(const data::TableRow& r) {
    return {r.designation, r.series, r.number("F3"), r.number("d"), r.number("D1"), r.number("c1"), r.number("s3"),
            r.verification.verified};
}

}  // namespace

std::vector<SpringPosition> springPositions() {
    std::vector<SpringPosition> out;
    if (const auto table = data::table("spring-position"))
        for (const data::TableRow& r : table->rows) out.push_back(positionOf(r));
    return out;
}

std::optional<SpringPosition> springPosition(const std::string& designation) {
    const auto table = data::table("spring-position");
    const data::TableRow* row = table ? table->find(designation) : nullptr;
    if (!row) return std::nullopt;
    return positionOf(*row);
}

SpringPositionCheck checkSpringPosition(const SpringPosition& position) {
    SpringPositionCheck out;
    data::TableRow row;
    row.values = {{"F3", position.F3}, {"d", position.d}, {"D1", position.D1}, {"c1", position.c1}, {"s3", position.s3}};
    out.issues = data::springPositionIssues(row);
    if (position.D1 > position.d && position.d > 0 && position.c1 > 0) {
        const double D = position.D1 - position.d;
        out.c1Formula = data::kSpringShearModulus * std::pow(position.d, 4) / (8 * D * D * D);
        out.s3Formula = position.F3 / position.c1;
        out.c1Deviation = (position.c1 - out.c1Formula) / out.c1Formula;
        out.s3Deviation = (position.s3 - out.s3Formula) / out.s3Formula;
    }
    return out;
}

std::string springPositionKey(const SpringPosition& position, int coils) {
    return detail::numberKey(position.d) + "x" + detail::numberKey(position.D1) + "x" + std::to_string(coils);
}

kernel::Result<StandardPart> makeSpringAtPosition(StandardFamily family, const std::string& position, int coils) {
    if (family != StandardFamily::CompressionSpring && family != StandardFamily::ExtensionSpring)
        return kernel::Result<StandardPart>::failure(kernel::ErrorCode::InvalidInput, "the family is not a spring");
    const auto found = springPosition(position);
    if (!found)
        return kernel::Result<StandardPart>::failure(kernel::ErrorCode::Unsupported,
                                                     "spring position " + position + " is not in the table spring-position");
    return makeStandardPart(family, springPositionKey(*found, coils));
}

}  // namespace bendcore::assembly_v2::fasteners
