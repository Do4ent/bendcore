// Stage D1b standard parts (docs/assembly/FASTENERS.md, sections 14-16). Model sizes are measured
// on the geometry (bounding box, face radii, volume) and compared with values retyped here and with
// independent analytic formulas of the documented conditional geometry; the mass of a unit is
// compared with rho * V of the formula within the 2 % of the plan (the tables of unit masses of the
// standards are not entered, see docs/assembly/FASTENERS.md, 17).

#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/standard_parts.hpp>
#include <bendcore/kernel/shape.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <string>
#include <vector>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::fasteners;
using bendcore::kernel::ErrorCode;
using bendcore::modeling::ElementKind;
using F = StandardFamily;

namespace {

constexpr double kPi = std::numbers::pi;

struct Box {
    double x0, y0, z0, x1, y1, z1;
    double dx() const { return x1 - x0; }
    double dy() const { return y1 - y0; }
    double dz() const { return z1 - z0; }
};

Box boxOf(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::AddOptimal(s, b, false, false);
    Box r{};
    b.Get(r.x0, r.y0, r.z0, r.x1, r.y1, r.z1);
    return r;
}

double volume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return p.Mass();
}

StandardPart make(F family, const std::string& key, std::optional<double> length = std::nullopt) {
    auto p = makeStandardPart(family, key, length);
    EXPECT_TRUE(p.ok()) << key << ": " << (p.ok() ? "" : p.error().message);
    return p.value();
}

double value(const StandardPart& p, const std::string& k) {
    auto v = p.dimension(k);
    EXPECT_TRUE(v.has_value()) << p.key << " " << k;
    return v.value_or(0);
}

double radiusOf(const StandardPart& p, const std::string& face) {
    auto i = p.elementMap->find(ElementKind::Face, face);
    EXPECT_TRUE(i.has_value()) << p.key << " " << face;
    return BRepAdaptor_Surface(TopoDS::Face(p.elementMap->element(ElementKind::Face, *i))).Cylinder().Radius();
}

// Simpson integral with 4000 steps.
double integrate(const std::function<double(double)>& f, double a, double b) {
    const int n = 4000;
    const double h = (b - a) / n;
    double s = f(a) + f(b);
    for (int i = 1; i < n; ++i) s += f(a + i * h) * (i % 2 ? 4 : 2);
    return s * h / 3;
}

// Area of the part of a disk of radius R in the strip |y| <= h with x >= 0.
double halfStrip(double R, double h) { return h * std::sqrt(R * R - h * h) + R * R * std::asin(h / R); }

// Geometric volume against the formula (tolerance tol, relative) and the unit mass within 2 %.
void check(const StandardPart& p, double formula, double density, double tol = 1e-6) {
    EXPECT_TRUE(BRepCheck_Analyzer(p.shape).IsValid()) << p.properties.designation;
    int solids = 0;
    for (TopExp_Explorer e(p.shape, TopAbs_SOLID); e.More(); e.Next()) ++solids;
    EXPECT_EQ(solids, 1) << p.properties.designation;
    EXPECT_NEAR(bendcore::kernel::Shape(p.shape).volumeProperties().value().volume, formula, tol * formula) << p.properties.designation;
    EXPECT_NEAR(p.properties.mass, formula * 1e-9 * density, 0.02 * p.properties.mass) << p.properties.designation;
    EXPECT_NEAR(p.properties.density, density, 1e-9);
    for (const PartMateReference& r : p.mateReferences)
        EXPECT_LT(r.index, p.elementMap->records(r.kind == ElementKind::Face ? ElementKind::Face : ElementKind::Edge).size())
            << p.properties.designation;
}

}  // namespace

TEST(StandardPartsD1b, ORingsGost9833) {
    // d, D, section code: d1 and d2.
    struct Row {
        const char* key;
        double d1, d2;
    };
    for (const Row& r : {Row{"010-013-19", 9.8, 1.9}, Row{"020-025-30", 19.5, 3.0}, Row{"080-090-58", 78, 5.8}}) {
        const StandardPart p = make(F::ORingGost, r.key);
        EXPECT_NEAR(boxOf(p.shape).dx(), r.d1 + 2 * r.d2, 1e-6);
        EXPECT_NEAR(boxOf(p.shape).dz(), r.d2, 1e-6);
        check(p, 2 * kPi * kPi * (r.d1 + r.d2) / 2 * r.d2 * r.d2 / 4, kRubberDensity);
    }
    EXPECT_EQ(standardDesignations(F::ORingGost).size(), 18u);
}

TEST(StandardPartsD1b, SplitPins) {
    struct Row {
        double d, d1, c, a;
    };
    for (const Row& r : {Row{1, 0.9, 1.8, 1.6}, Row{3.2, 2.9, 5.8, 3.2}, Row{8, 7.5, 15, 4}}) {
        const std::string key = r.d == 3.2 ? "3.2" : std::to_string(static_cast<int>(r.d));
        for (F family : {F::SplitPinGost, F::SplitPinIso}) {
            const double l = standardLengths(family, key).front();
            const StandardPart p = make(family, key, l);
            const Box b = boxOf(p.shape);
            EXPECT_NEAR(b.dx(), r.c, 1e-5) << key;
            EXPECT_NEAR(b.dy(), r.d1, 1e-5);
            EXPECT_NEAR(b.z0, -(l + r.a), 1e-6);
            const double rw = r.d1 / 2, g = 0.01, rn = 1.5 * rw, ri = r.c / 2 - rw, e = 4 * rw / (3 * kPi);
            const double zc = std::sqrt((ri + rn) * (ri + rn) - (g + rn) * (g + rn)), beta = std::atan2(zc, g + rn);
            const double path = l + (l + r.a) + 2 * beta * (rn - e) + (kPi + 2 * beta) * (ri + e);
            check(p, kPi * rw * rw / 2 * path, kSteelDensity);
            EXPECT_NEAR(radiusOf(p, "SplitPin:Leg"), rw, 1e-9);
        }
    }
    EXPECT_EQ(make(F::SplitPinIso, "3,2", 32).properties.designation, "Шплинт ISO 1234 - 3,2\xC3\x97""32");
}

TEST(StandardPartsD1b, Rivets) {
    struct Row {
        const char* key;
        double D, H, Ds, Hs;
    };
    for (const Row& r : {Row{"2", 3.5, 1.2, 3.9, 1}, Row{"5", 8.8, 3, 8.8, 2.5}, Row{"10", 16, 6, 17, 4.8}}) {
        const double d = std::stod(r.key);
        for (double l : {standardLengths(F::RivetRoundHead, r.key).front(), standardLengths(F::RivetRoundHead, r.key).back()}) {
            const StandardPart p = make(F::RivetRoundHead, r.key, l);
            const Box b = boxOf(p.shape);
            EXPECT_NEAR(b.dx(), r.D, 1e-6);
            EXPECT_NEAR(b.z1, r.H, 1e-6);
            EXPECT_NEAR(b.z0, -l, 1e-6);
            const double A = r.D / 2, R = (A * A + r.H * r.H) / (2 * r.H);
            check(p, kPi * d * d / 4 * l + kPi * r.H * r.H * (3 * R - r.H) / 3, kSteelDensity);
            EXPECT_NEAR(radiusOf(p, "Rivet:Shank"), d / 2, 1e-9);

            const StandardPart s = make(F::RivetCountersunk, r.key, l);
            const Box sb = boxOf(s.shape);
            EXPECT_NEAR(sb.dx(), r.Ds, 1e-6);
            EXPECT_NEAR(sb.z1, 0, 1e-6);
            EXPECT_NEAR(sb.z0, -l, 1e-6);
            const double As = r.Ds / 2, rr = d / 2;
            check(s, kPi * r.Hs * (As * As + As * rr + rr * rr) / 3 + kPi * rr * rr * (l - r.Hs), kSteelDensity);
        }
    }
}

TEST(StandardPartsD1b, LockWashers) {
    struct Row {
        const char* key;
        double d1, D, B, L, s;
    };
    for (const Row& r : {Row{"5", 5.3, 17, 6, 16, 0.5}, Row{"10", 10.5, 26, 10, 22, 0.8}, Row{"24", 25, 50, 20, 42, 1}}) {
        const StandardPart p = make(F::LockWasherTab, r.key);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.x1, r.L, 1e-6);
        EXPECT_NEAR(b.x0, -r.D / 2, 1e-6);
        EXPECT_NEAR(b.dz(), r.s, 1e-6);
        EXPECT_NEAR(radiusOf(p, "LockWasher:Hole"), r.d1 / 2, 1e-9);
        const double R = r.D / 2, area = kPi * R * R + r.B * r.L - halfStrip(R, r.B / 2) - kPi * r.d1 * r.d1 / 4;
        check(p, area * r.s, kSteelDensity);
    }
}

TEST(StandardPartsD1b, SetScrews) {
    // d, P, n, t, dp, dc, z (dog length)
    struct Row {
        int d;
        double P, n, t, dp, dc, z;
    };
    for (const Row& r : {Row{3, 0.5, 0.4, 1.05, 2, 1.4, 1.75}, Row{8, 1.25, 1.2, 2.5, 5.5, 5, 4.3}, Row{12, 1.75, 2, 3.6, 8.5, 8, 6.3}}) {
        const std::string key = std::to_string(r.d);
        for (F family : {F::SetScrewCone, F::SetScrewFlat, F::SetScrewDog, F::SetScrewCup}) {
            const double l = standardLengths(family, key).back();
            const StandardPart p = make(family, key, l);
            const Box b = boxOf(p.shape);
            EXPECT_NEAR(b.dx(), r.d, 1e-6);
            EXPECT_NEAR(b.dz(), l, 1e-6);
            EXPECT_NEAR(radiusOf(p, "SetScrew:Thread1"), r.d / 2.0, 1e-9);
            const double R = r.d / 2.0, c = 0.6 * r.P;
            auto frustum = [](double a, double b2, double h) { return kPi * h * (a * a + a * b2 + b2 * b2) / 3; };
            double body = frustum(R - c, R, c);
            auto cylinder = [&](double radius, double len) { return kPi * radius * radius * len; };
            double end = 0;
            if (family == F::SetScrewCone) {
                const double rt = 0.05 * r.d;
                end = frustum(R, rt, R - rt);
                body += cylinder(R, l - c - (R - rt)) + end;
            } else if (family == F::SetScrewFlat) {
                body += cylinder(R, l - c - (R - r.dp / 2)) + frustum(R, r.dp / 2, R - r.dp / 2);
            } else if (family == F::SetScrewDog) {
                body += cylinder(R, l - c - r.z - (R - r.dp / 2)) + frustum(R, r.dp / 2, R - r.dp / 2) + cylinder(r.dp / 2, r.z);
            } else {
                const double rc = r.dc / 2;
                body += cylinder(R, l - c - (R - rc)) + frustum(R, rc, R - rc) - kPi * rc * rc * (rc / std::sqrt(3.0)) / 3;
            }
            // The slot: width n through the whole diameter, depth t from the chamfered end.
            const double slot = integrate([&](double z) { return 2 * halfStrip(z < c ? R - c + z : R, r.n / 2); }, 0, r.t);
            check(p, body - slot, kSteelDensity, 1e-5);
        }
    }
}

TEST(StandardPartsD1b, CastleNuts) {
    struct Row {
        const char* key;
        double P, s, m, h, n, d1;
    };
    for (const Row& r : {Row{"6", 1, 10, 7.5, 5, 2, 0}, Row{"12", 1.75, 18, 15, 10, 3.5, 17}, Row{"24", 3, 36, 27, 19, 5.5, 34}}) {
        const StandardPart p = make(F::CastleNut, r.key);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.dx(), r.s, 1e-6) << r.key;
        EXPECT_NEAR(b.dz(), r.m, 1e-6);
        const double d = std::stod(r.key), rh = (d - 1.082532 * r.P) / 2, hex = std::sqrt(3.0) / 2 * r.s * r.s;
        EXPECT_NEAR(radiusOf(p, "CastleNut:Hole1"), rh, 1e-9);
        double v = r.d1 > 0 ? hex * r.h + kPi * r.d1 * r.d1 / 4 * (r.m - r.h) : hex * r.m;
        v -= kPi * rh * rh * r.m;
        const double outer = r.d1 > 0 ? halfStrip(r.d1 / 2, r.n / 2) : r.s / 2 * r.n;
        v -= 6 * (outer - halfStrip(rh, r.n / 2)) * (r.m - r.h);
        check(p, v, kSteelDensity);
    }
}

TEST(StandardPartsD1b, WoodruffKeys) {
    struct Row {
        const char* key;
        double b, h, D;
    };
    for (const Row& r : {Row{"1x1.4x4", 1, 1.4, 4}, Row{"5x7.5x19", 5, 7.5, 19}, Row{"10x13x32", 10, 13, 32}}) {
        const StandardPart p = make(F::WoodruffKey, r.key);
        const Box b = boxOf(p.shape);
        const double chord = 2 * std::sqrt(r.h * (r.D - r.h)), R = r.D / 2;
        EXPECT_NEAR(b.dx(), chord, 1e-6);
        EXPECT_NEAR(b.dy(), r.b, 1e-6);
        EXPECT_NEAR(b.dz(), r.h, 1e-6);
        EXPECT_NEAR(radiusOf(p, "SegmentKey:Arc"), R, 1e-9);
        check(p, r.b * (R * R * std::acos((R - r.h) / R) - (R - r.h) * std::sqrt(2 * R * r.h - r.h * r.h)), kSteelDensity);
    }
}

TEST(StandardPartsD1b, CompressionSprings) {
    for (const char* key : {"0.5x5x4", "2x20x6", "6x55x10"}) {
        const StandardPart p = make(F::CompressionSpring, key);
        const double d = value(p, "d"), D1 = value(p, "D1"), n = value(p, "n"), t = value(p, "t"), l0 = value(p, "l0");
        const double D = D1 - d, R = D / 2, rw = d / 2;
        // Force and pitch from GOST 13765: c1 = G d^4 / (8 D^3), t = d + F3 / c1.
        const double C = D / d, k = (4 * C - 1) / (4 * C - 4) + 0.615 / C;
        EXPECT_NEAR(value(p, "c1"), 78500 * std::pow(d, 4) / (8 * D * D * D), 1e-9);
        EXPECT_NEAR(value(p, "F3"), kPi * d * d * d * 560 / (8 * D * k), 1e-9);
        EXPECT_NEAR(t, d + value(p, "F3") / value(p, "c1"), 1e-9);
        EXPECT_NEAR(l0, n * t + 1.5 * d, 1e-9);
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.dz(), l0, 1e-3 * d) << key;
        EXPECT_NEAR(b.z0, 0, 1e-3 * d);
        EXPECT_NEAR(std::max({-b.x0, b.x1, -b.y0, b.y1}), D1 / 2, 2e-3 * d) << key;
        // Centre line: pitch 1.002 d on the end turns, ramp over half a turn to t; ends ground.
        const double closed = 1.002 * d, N = n + 2;
        auto pitch = [&](double u) {
            const double v = std::min(u, N - u);
            return v <= 0.75 ? closed : v >= 1.25 ? t : closed + (t - closed) * (v - 0.75) / 0.5;
        };
        auto ds = [&](double u) { return std::hypot(2 * kPi * R, pitch(u)); };
        const double length = integrate(ds, 0, 0.75) + integrate(ds, 0.75, 1.25) + integrate(ds, 1.25, N - 1.25) +
                              integrate(ds, N - 1.25, N - 0.75) + integrate(ds, N - 0.75, N);
        const double total = n * t + 2 * closed;
        auto removed = [&](double planeAboveEnd) {
            return integrate(
                [&](double u) {
                    const double z = closed * u;  // end turn: constant pitch up to 0.75 of a turn
                    const double cosA = 2 * kPi * R / std::hypot(2 * kPi * R, closed);
                    const double h = std::clamp((planeAboveEnd - z) / cosA, -rw, rw);
                    return (rw * rw * std::acos(-h / rw) + h * std::sqrt(rw * rw - h * h)) * std::hypot(2 * kPi * R, closed);
                },
                0, 0.75);
        };
        const double v = kPi * rw * rw * length - removed(d / 4) - removed(total - (d / 4 + l0));
        check(p, v, kSpringSteelDensity, 0.005);
        ASSERT_EQ(p.mateReferences.size(), 1u);
        EXPECT_EQ(p.mateReferences.front().name, kSeatReference);
    }
}

TEST(StandardPartsD1b, ExtensionSprings) {
    for (const char* key : {"0.5x5x4", "2x20x6", "6x55x10"}) {
        const StandardPart p = make(F::ExtensionSpring, key);
        const double d = value(p, "d"), D1 = value(p, "D1"), n = value(p, "n"), t = value(p, "t"), l0 = value(p, "l0");
        const double R = (D1 - d) / 2;
        const Box b = boxOf(p.shape);
        EXPECT_NEAR(b.dz(), l0 + 2 * d, 2e-3 * d) << key;  // outside of the two loops
        EXPECT_NEAR(std::max({-b.x0, b.x1, -b.y0, b.y1}), D1 / 2, 2e-3 * d) << key;
        // Bezier transition of the loop: (0,0,-d), (R,0,-d), end of the helix - R T, end of the helix.
        const double norm = std::hypot(2 * kPi * R, t), tx = 2 * kPi * R / norm, tz = t / norm;
        const double P[4][3] = {{0, 0, -d}, {R, 0, -d}, {-R * tx, -R, -R * tz}, {0, -R, 0}};
        const double bez = integrate(
            [&](double s) {
                double len = 0;
                for (int k = 0; k < 3; ++k) {
                    const double a = P[1][k] - P[0][k], bb = P[2][k] - P[1][k], c = P[3][k] - P[2][k];
                    const double v = 3 * ((1 - s) * (1 - s) * a + 2 * (1 - s) * s * bb + s * s * c);
                    len += v * v;
                }
                return std::sqrt(len);
            },
            0, 1);
        const double path = n * norm + 2 * bez + 2 * R * (kPi * 5 / 3);
        check(p, kPi * d * d / 4 * path, kSpringSteelDensity, 0.005);
    }
}

TEST(StandardPartsD1b, StraightSplines) {
    struct Row {
        const char* key;
        int z;
        double d, D, b;
    };
    for (const Row& r : {Row{"6x23x26x6", 6, 23, 26, 6}, Row{"8x36x42x7", 8, 36, 42, 7}, Row{"10x16x20x2.5", 10, 16, 20, 2.5}}) {
        const double L = standardDefaultLength(F::SplineShaftStraight, r.key);
        const double ri = r.d / 2, Ro = r.D / 2;
        const double area = kPi * ri * ri + r.z * (halfStrip(Ro, r.b / 2) - halfStrip(ri, r.b / 2));
        const StandardPart shaft = make(F::SplineShaftStraight, r.key);
        EXPECT_NEAR(boxOf(shaft.shape).dz(), L, 1e-6);
        EXPECT_NEAR(boxOf(shaft.shape).x1, Ro, 1e-6);  // a tooth is centred on +X
        check(shaft, area * L, kSteelDensity);
        const StandardPart hub = make(F::SplineHubStraight, r.key);
        EXPECT_NEAR(boxOf(hub.shape).dx(), 1.4 * r.D, 1e-6);
        check(hub, (kPi * std::pow(0.7 * r.D, 2) - area) * L, kSteelDensity);
    }
}

TEST(StandardPartsD1b, InvoluteSplines) {
    struct Row {
        const char* key;
        double D, m;
        int z;
    };
    for (const Row& r : {Row{"20x1", 20, 1, 18}, Row{"50x2", 50, 2, 23}, Row{"80x3", 80, 3, 25}}) {
        const double L = standardDefaultLength(F::SplineShaftInvolute, r.key);
        const double a0 = kPi / 6, rp = r.m * r.z / 2, rb = rp * std::cos(a0);
        const double xm = (r.D - r.m * r.z - 1.1 * r.m) / 2, s = kPi * r.m / 2 + 2 * xm * std::tan(a0);
        auto area = [&](double ra, double rf) {
            auto half = [&](double rr) {
                const double a = std::acos(rb / std::max(rr, rb));
                return s / (2 * rp) + (std::tan(a0) - a0) - (std::tan(a) - a);
            };
            const double start = std::max(rf, rb);
            double v = kPi * rf * rf + r.z * integrate([&](double x) { return 2 * half(x) * x; }, start, ra);
            if (start > rf) v += r.z * half(start) * (start * start - rf * rf);
            return v;
        };
        const StandardPart shaft = make(F::SplineShaftInvolute, r.key);
        check(shaft, area((r.D - 0.2 * r.m) / 2, (r.D - 2.2 * r.m) / 2) * L, kSteelDensity, 1e-5);
        EXPECT_NEAR(boxOf(shaft.shape).x1, (r.D - 0.2 * r.m) / 2, 1e-4);
        const StandardPart hub = make(F::SplineHubInvolute, r.key);
        check(hub, (kPi * std::pow(0.7 * r.D, 2) - area(r.D / 2, (r.D - 2 * r.m) / 2)) * L, kSteelDensity, 1e-5);
    }
}

TEST(StandardPartsD1b, EveryDesignationBuildsOneValidBody) {
    for (const StandardFamilyInfo& info : standardFamilies()) {
        if (info.family < F::ORingGost) continue;
        EXPECT_FALSE(info.verified) << info.id;
        for (const std::string& key : standardDesignations(info.family)) {
            const StandardPart p = make(info.family, key);
            EXPECT_TRUE(BRepCheck_Analyzer(p.shape).IsValid()) << info.id << " " << key;
            EXPECT_GT(p.properties.mass, 0) << info.id << " " << key;
            EXPECT_FALSE(standardDimensions(info.family, key).value().empty());
        }
    }
}

TEST(StandardPartsD1b, LengthsAreValidatedAndDesignationsDistinct) {
    EXPECT_TRUE(standardLengths(F::ORingGost, "010-013-19").empty());
    EXPECT_EQ(standardDefaultLength(F::CastleNut, "6"), 0);
    auto wrong = makeStandardPart(F::RivetRoundHead, "5", 17.5);
    ASSERT_FALSE(wrong.ok());
    EXPECT_EQ(wrong.error().code, ErrorCode::Unsupported);
    auto noLength = makeStandardPart(F::CastleNut, "6", 10);
    ASSERT_FALSE(noLength.ok());
    EXPECT_EQ(noLength.error().code, ErrorCode::InvalidInput);
    auto unknown = makeStandardPart(F::WoodruffKey, "9x9x9");
    ASSERT_FALSE(unknown.ok());
    EXPECT_EQ(unknown.error().code, ErrorCode::Unsupported);
    EXPECT_NE(make(F::RivetRoundHead, "5", 10).properties.designation, make(F::RivetRoundHead, "5", 12).properties.designation);
}

TEST(StandardPartsD1b, DocumentBomAndReload) {
    AssemblyDocument doc("D1b");
    const StandardPart screw = make(F::SetScrewCup, "6", 12);
    const StandardPart spring = make(F::CompressionSpring, "2x20x6");
    for (const StandardPart* p : {&screw, &spring}) {
        auto def = addStandardPart(doc, *p);
        ASSERT_TRUE(def.ok()) << def.error().message;
        ASSERT_TRUE(doc.addOccurrence(def.value(), Transform{}).ok());
    }
    auto bom = flatBom(doc);
    ASSERT_TRUE(bom.ok()) << bom.error().message;
    EXPECT_EQ(bom.value().rows.size(), 2u);
    ASSERT_TRUE(bom.value().totalMass.has_value());
    EXPECT_NEAR(*bom.value().totalMass, screw.properties.mass + spring.properties.mass, 1e-9);
    auto loaded = AssemblyDocument::fromJson(doc.toJson().value(), LoadOptions{});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    auto again = flatBom(loaded.value().document);
    EXPECT_NEAR(*again.value().totalMass, *bom.value().totalMass, 1e-9);
}
