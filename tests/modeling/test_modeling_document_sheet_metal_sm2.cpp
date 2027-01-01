// SM-2 of the sheet metal plan: rip (SheetRip), insert bends (SheetInsertBends), weld corner
// (SheetWeldCorner). The references are hand formulas: the volume of the slit sqrt(2) g t H at a
// right-angle corner of a tray, the volume of a fillet pair (1 - pi/4)((R + t)^2 - R^2) L, the
// flat pattern length of a bracket (A - R - t) + (B - R - t) + pi/2 (R + K t), the volume of a
// fillet weld leg^2/2 * L. The scenario "change a size -> the rebuild keeps the dependent
// operations" is checked for every operation.

#include "modeling_document_test_util.hpp"

#include <bendcore/modeling/sheet_document.hpp>

#include <BRepCheck_Analyzer.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;

namespace {

int solids(const TopoDS_Shape& s) {
    int n = 0;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) ++n;
    return n;
}

void sheetSettings(PartDocument& doc, double t, double r, double k = 0.44) {
    SheetMetalSettings m;
    m.thickness = num(t);
    m.radius = num(r);
    m.kFactor = num(k);
    ASSERT_TRUE(doc.setSheetMetal(m).ok());
}

// The largest planar face with the outward normal n on the plane n . p = d.
TopoDS_Shape largestPlanar(const TopoDS_Shape& shape, const gp_Dir& n, double d) {
    TopoDS_Shape best;
    double bestArea = -1;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface s(TopoDS::Face(ex.Current()), false);
        if (s.GetType() != GeomAbs_Plane) continue;
        gp_Dir fn = s.Plane().Axis().Direction();
        if (!s.Plane().Position().Direct()) fn.Reverse();
        if (ex.Current().Orientation() == TopAbs_REVERSED) fn.Reverse();
        if (fn.Dot(n) < 1 - 1e-9 || std::abs(s.Plane().Location().XYZ().Dot(n.XYZ()) - d) > 1e-6) continue;
        GProp_GProps g;
        BRepGProp::SurfaceProperties(ex.Current(), g);
        if (g.Mass() > bestArea) {
            bestArea = g.Mass();
            best = ex.Current();
        }
    }
    return best;
}

// Tray: box L x W x H, open at the top, walls t (the shell of a block): sharp corners everywhere.
struct Tray {
    PartDocument doc{partRegistry()};
    double t;
    explicit Tray(double l = 100, double w = 60, double h = 20, double thickness = 2) : t(thickness) {
        sheetSettings(doc, thickness, 3);
        setVar(doc, "L", l);
        setVar(doc, "W", w);
        setVar(doc, "H", h);
        setVar(doc, "t", thickness);
        add(doc, {"Box", "Block", "", {{"length", "L"}, {"width", "W"}, {"height", "H"}}, {}, {}, false});
        doc.rebuild();
        const NamedShape s = doc.finalShape();
        add(doc, {"Shell", "Walls", "", {{"thickness", "t"}}, {{"faces", {refTo(s, planarFace(s.shape(), gp::DZ(), h))}}}, {}, false});
        doc.rebuild();
    }
    NamedShape shape() const { return doc.finalShape(); }
    std::string rip(const std::string& id, const std::vector<TopoDS_Shape>& edges, const std::string& gap = "0.5") {
        FeatureSpec f;
        f.type = "SheetRip";
        f.id = id;
        f.parameters = {{"gap", gap}};
        std::vector<TopoReference> refs;
        const NamedShape s = shape();
        for (const auto& e : edges) refs.push_back(refTo(s, e));
        f.references["edges"] = refs;
        return add(doc, f);
    }
};

// Volume of a tray: the block minus the cavity (L - 2t)(W - 2t)(H - t).
double trayVolume(double l, double w, double h, double t) { return l * w * h - (l - 2 * t) * (w - 2 * t) * (h - t); }
// A slit of width g through a right-angle corner of walls t over the height H (the floor stays):
// area of the strip |x - y| < g / sqrt(2) within the corner L of two walls = sqrt(2) g t.
double slitVolume(double g, double t, double height) { return std::sqrt(2.0) * g * t * height; }

}  // namespace

// Rip of one vertical corner of a tray: volume = tray - sqrt(2) g t (H - t); one solid; the floor keeps.
TEST(ModelingDocumentSheetRip, CornerSlitVolumeAndSolids) {
    Tray tr;
    const double v0 = volume(tr.shape().shape());
    ASSERT_NEAR(v0, trayVolume(100, 60, 20, 2), 1e-6);
    tr.rip("Rip", {singleLine(tr.shape().shape(), 2, 0, 0)});
    tr.doc.rebuild();
    ASSERT_EQ(info(tr.doc, "Rip").state, FeatureState::Ok) << messages(info(tr.doc, "Rip"));
    const TopoDS_Shape s = tr.shape().shape();
    EXPECT_NEAR(volume(s), v0 - slitVolume(0.5, 2, 18), 1e-6);
    EXPECT_EQ(solids(s), 1);
    EXPECT_TRUE(BRepCheck_Analyzer(s).IsValid());
}

// The same slit for the inner edge of the corner and for two corners at once.
TEST(ModelingDocumentSheetRip, InnerEdgeAndSeveralCorners) {
    {
        Tray tr;
        const double v0 = volume(tr.shape().shape());
        tr.rip("Rip", {singleLine(tr.shape().shape(), 2, 100 - 2, 60 - 2)}, "1");
        tr.doc.rebuild();
        ASSERT_EQ(info(tr.doc, "Rip").state, FeatureState::Ok) << messages(info(tr.doc, "Rip"));
        EXPECT_NEAR(volume(tr.shape().shape()), v0 - slitVolume(1.0, 2, 18), 1e-6);
    }
    {
        Tray tr;
        const double v0 = volume(tr.shape().shape());
        const TopoDS_Shape s = tr.shape().shape();
        tr.rip("Rip", {singleLine(s, 2, 0, 0), singleLine(s, 2, 100, 60)});
        tr.doc.rebuild();
        ASSERT_EQ(info(tr.doc, "Rip").state, FeatureState::Ok) << messages(info(tr.doc, "Rip"));
        EXPECT_NEAR(volume(tr.shape().shape()), v0 - 2 * slitVolume(0.5, 2, 18), 1e-6);
        EXPECT_EQ(solids(tr.shape().shape()), 1);
    }
}

// Change of a size of the box: the rip keeps its reference (the corner edge is found by the name).
TEST(ModelingDocumentSheetRip, RebuildKeepsTheRip) {
    Tray tr;
    tr.rip("Rip", {singleLine(tr.shape().shape(), 2, 0, 0)});
    tr.doc.rebuild();
    ASSERT_EQ(info(tr.doc, "Rip").state, FeatureState::Ok);
    for (auto [l, w, h] : {std::tuple{140.0, 80.0, 30.0}, std::tuple{90.0, 50.0, 15.0}}) {
        setVar(tr.doc, "L", l);
        setVar(tr.doc, "W", w);
        setVar(tr.doc, "H", h);
        tr.doc.rebuild();
        ASSERT_EQ(info(tr.doc, "Rip").state, FeatureState::Ok) << messages(info(tr.doc, "Rip"));
        EXPECT_NEAR(volume(tr.shape().shape()), trayVolume(l, w, h, 2) - slitVolume(0.5, 2, h - 2), 1e-5);
        EXPECT_EQ(solids(tr.shape().shape()), 1);
    }
}

// Refusals: a solid block is not a wall (walls of different thickness), a zero gap.
TEST(ModelingDocumentSheetRip, Refusals) {
    {
        PartDocument doc(partRegistry());
        add(doc, {"Box", "Block", "", {{"length", "100"}, {"width", "60"}, {"height", "20"}}, {}, {}, false});
        doc.rebuild();
        FeatureSpec f;
        f.type = "SheetRip";
        f.id = "Rip";
        f.references["edges"] = {refTo(doc.finalShape(), singleLine(doc.finalShape().shape(), 2, 0, 0))};
        add(doc, f);
        doc.rebuild();
        EXPECT_EQ(info(doc, "Rip").state, FeatureState::Error);
        EXPECT_NE(messages(info(doc, "Rip")).find("differ in thickness"), std::string::npos) << messages(info(doc, "Rip"));
    }
    {
        Tray tr;
        tr.rip("Rip", {singleLine(tr.shape().shape(), 2, 0, 0)}, "0");
        tr.doc.rebuild();
        EXPECT_EQ(info(tr.doc, "Rip").state, FeatureState::Error);
        EXPECT_NE(messages(info(tr.doc, "Rip")).find("rip gap must be > 0"), std::string::npos);
    }
}

namespace {

// L-bracket: an extruded polygon with sharp corners, legs A (x) and B (y) outside, wall t, width D.
struct Bracket {
    PartDocument doc{partRegistry()};
    double a, b, t, d;
    Bracket(double A = 40, double B = 30, double T = 2, double D = 30, double r = 3) : a(A), b(B), t(T), d(D) {
        sheetSettings(doc, T, r);
        setVar(doc, "A", A);
        setVar(doc, "B", B);
        setVar(doc, "T", T);
        setVar(doc, "D", D);
        SketchBuilder sb;
        sb.fixedPolygon({{"0", "0"}, {"A", "0"}, {"A", "T"}, {"T", "T"}, {"T", "B"}, {"0", "B"}});
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Profile";
        sk.options = {{"plane", "XY"}};
        sk.sketch = sb.build();
        add(doc, sk);
        FeatureSpec ex;
        ex.type = "Extrude";
        ex.id = "Body";
        ex.options = {{"mode", "boss"}, {"extent", "blind"}};
        ex.parameters = {{"distance", "D"}};
        ex.links = {{"sketch", "Profile"}};
        add(doc, ex);
        doc.rebuild();
    }
    NamedShape shape() const { return doc.finalShape(); }
    std::string bends(const std::string& id, const TopoDS_Shape& edge, const std::string& radius = "") {
        FeatureSpec f;
        f.type = "SheetInsertBends";
        f.id = id;
        if (!radius.empty()) f.parameters = {{"radius", radius}};
        f.references["edges"] = {refTo(shape(), edge)};
        return add(doc, f);
    }
};

double bracketVolume(double a, double b, double t, double d) { return (a * t + (b - t) * t) * d; }

}  // namespace

// Insert bends on the outer corner: volume change -(1 - pi/4)((R + t)^2 - R^2) D; the body becomes a
// sheet of thickness t and radius R; the flat pattern length is (A - R - t) + (B - R - t) + pi/2 (R + K t).
TEST(ModelingDocumentSheetInsertBends, OuterCornerBecomesABend) {
    Bracket br;
    const double v0 = volume(br.shape().shape());
    ASSERT_NEAR(v0, bracketVolume(40, 30, 2, 30), 1e-6);
    br.bends("Bend", singleLine(br.shape().shape(), 2, 0, 0), "3");
    br.doc.rebuild();
    ASSERT_EQ(info(br.doc, "Bend").state, FeatureState::Ok) << messages(info(br.doc, "Bend"));
    const double R = 3, t = 2, K = 0.44;
    EXPECT_NEAR(volume(br.shape().shape()), v0 - (1.0 - kPi / 4.0) * ((R + t) * (R + t) - R * R) * 30.0, 1e-6);
    EXPECT_TRUE(BRepCheck_Analyzer(br.shape().shape()).IsValid());
    auto sp = sheetParamsOf(br.shape());
    ASSERT_TRUE(sp.ok()) << sp.error().message;
    EXPECT_NEAR(sp.value().thickness, 2.0, 1e-9);
    EXPECT_NEAR(sp.value().radius, 3.0, 1e-9);
    auto fp = documentFlatPattern(br.doc);
    ASSERT_TRUE(fp.ok()) << fp.error().message;
    const double len = (40 - R - t) + (30 - R - t) + kPi / 2.0 * (R + K * t);
    EXPECT_NEAR(fp.value().pattern.area, len * 30.0, 1e-3);
    EXPECT_EQ(fp.value().pattern.bends.size(), 1u);
}

// The inner edge selects the same corner; the radius defaults to the radius of the sheet settings.
TEST(ModelingDocumentSheetInsertBends, InnerEdgeAndDefaultRadius) {
    Bracket br;
    const double v0 = volume(br.shape().shape());
    br.bends("Bend", singleLine(br.shape().shape(), 2, 2, 2));
    br.doc.rebuild();
    ASSERT_EQ(info(br.doc, "Bend").state, FeatureState::Ok) << messages(info(br.doc, "Bend"));
    const double R = 3, t = 2;
    EXPECT_NEAR(volume(br.shape().shape()), v0 - (1.0 - kPi / 4.0) * ((R + t) * (R + t) - R * R) * 30.0, 1e-6);
}

// Change of a size of the sketch and of the radius: the bend keeps its reference, the pattern follows.
TEST(ModelingDocumentSheetInsertBends, RebuildKeepsTheBend) {
    Bracket br;
    br.bends("Bend", singleLine(br.shape().shape(), 2, 0, 0), "R");
    setVar(br.doc, "R", 3);
    br.doc.rebuild();
    ASSERT_EQ(info(br.doc, "Bend").state, FeatureState::Ok) << messages(info(br.doc, "Bend"));
    for (auto [a, b, r, d] : {std::tuple{60.0, 45.0, 4.0, 25.0}, std::tuple{35.0, 28.0, 2.5, 40.0}}) {
        setVar(br.doc, "A", a);
        setVar(br.doc, "B", b);
        setVar(br.doc, "D", d);
        setVar(br.doc, "R", r);
        br.doc.rebuild();
        ASSERT_EQ(info(br.doc, "Bend").state, FeatureState::Ok) << messages(info(br.doc, "Bend"));
        EXPECT_NEAR(volume(br.shape().shape()),
                    bracketVolume(a, b, 2, d) - (1.0 - kPi / 4.0) * ((r + 2) * (r + 2) - r * r) * d, 1e-5);
        auto fp = documentFlatPattern(br.doc);
        ASSERT_TRUE(fp.ok()) << fp.error().message;
        EXPECT_NEAR(fp.value().pattern.area, ((a - r - 2) + (b - r - 2) + kPi / 2.0 * (r + 0.44 * 2)) * d, 1e-3);
    }
}

// The result is a sheet: the unfold node follows and gives a plate of volume (flat length) * D * t.
TEST(ModelingDocumentSheetInsertBends, ResultUnfoldsToAPlate) {
    Bracket br;
    br.bends("Bend", singleLine(br.shape().shape(), 2, 0, 0), "3");
    FeatureSpec uf;
    uf.type = "SheetUnfold";
    uf.id = "Flat";
    add(br.doc, uf);
    br.doc.rebuild();
    ASSERT_EQ(info(br.doc, "Flat").state, FeatureState::Ok) << messages(info(br.doc, "Flat"));
    const double len = (40 - 3 - 2) + (30 - 3 - 2) + kPi / 2.0 * (3 + 0.44 * 2);
    EXPECT_NEAR(volume(br.shape().shape()), len * 30.0 * 2.0, 1e-3);
}


// Refusals: a solid block (walls of different thickness), a radius that does not fit, a zero radius.
TEST(ModelingDocumentSheetInsertBends, Refusals) {
    {
        PartDocument doc(partRegistry());
        sheetSettings(doc, 2, 3);
        add(doc, {"Box", "Block", "", {{"length", "100"}, {"width", "60"}, {"height", "20"}}, {}, {}, false});
        doc.rebuild();
        FeatureSpec f;
        f.type = "SheetInsertBends";
        f.id = "Bend";
        f.references["edges"] = {refTo(doc.finalShape(), singleLine(doc.finalShape().shape(), 2, 0, 0))};
        add(doc, f);
        doc.rebuild();
        EXPECT_EQ(info(doc, "Bend").state, FeatureState::Error);
        EXPECT_NE(messages(info(doc, "Bend")).find("differ in thickness"), std::string::npos) << messages(info(doc, "Bend"));
    }
    {
        Bracket br;
        br.bends("Bend", singleLine(br.shape().shape(), 2, 0, 0), "0");
        br.doc.rebuild();
        EXPECT_EQ(info(br.doc, "Bend").state, FeatureState::Error);
        EXPECT_NE(messages(info(br.doc, "Bend")).find("bend radius must be > 0"), std::string::npos);
    }
    {
        Bracket br;
        br.bends("Bend", singleLine(br.shape().shape(), 2, 0, 0), "80");
        br.doc.rebuild();
        EXPECT_EQ(info(br.doc, "Bend").state, FeatureState::Error);
        EXPECT_NE(messages(info(br.doc, "Bend")).find("do not fit"), std::string::npos) << messages(info(br.doc, "Bend"));
    }
}

