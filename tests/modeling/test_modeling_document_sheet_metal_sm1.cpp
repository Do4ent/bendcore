// SM-1 of the sheet metal plan: tab (SheetTab), unfold and fold with a choice of bends, no bends
// (SheetNoBends). The references are hand formulas of sheet metal: the volume of a prism
// s*area, the length of the neutral layer pi*(R + K*s)*alpha/180, the bounding box of a folded
// profile from its straight lengths; the scenario "change a sketch size -> the rebuild keeps the
// dependent operations" is checked for every operation.

#include "modeling_document_test_util.hpp"

#include <bendcore/modeling/sheet_document.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;

namespace {

double ba(double R, double K, double s, double deg) { return kPi * (R + K * s) * deg / 180.0; }

struct Box {
    double x0, y0, z0, x1, y1, z1;
};

Box boxOf(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::AddOptimal(s, b, false, false);
    Box r{};
    b.Get(r.x0, r.y0, r.z0, r.x1, r.y1, r.z1);
    return r;
}

// Plate W x H with thickness s at z in [0, s]: the base flange of a closed contour.
struct Plate {
    PartDocument doc{partRegistry()};
    std::string base;
    double s;

    explicit Plate(double w = 100, double h = 60, double thickness = 2, double r = 3) : s(thickness) {
        SheetMetalSettings m;
        m.thickness = num(s);
        m.radius = num(r);
        m.kFactor = "0.44";
        EXPECT_TRUE(doc.setSheetMetal(m).ok());
        setVar(doc, "W", w);
        setVar(doc, "H", h);
        SketchBuilder b;
        b.fixedPolygon({{"0", "0"}, {"W", "0"}, {"W", "H"}, {"0", "H"}});
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Outline";
        sk.options = {{"plane", "XY"}};
        sk.sketch = b.build();
        const std::string sketch = add(doc, sk);
        FeatureSpec bf;
        bf.type = "SheetBaseFlange";
        bf.id = "Base";
        bf.links = {{"sketch", sketch}};
        base = add(doc, bf);
        doc.rebuild();
    }
    NamedShape shape() const { return doc.finalShape(); }
    TopoReference topFace() const { return refTo(shape(), planarFace(shape().shape(), gp::DZ(), s)); }
    TopoReference bottomFace() const { return refTo(shape(), planarFace(shape().shape(), -gp::DZ(), 0.0)); }
    std::string rectSketch(const std::string& id, const std::string& x0, const std::string& y0, const std::string& x1, const std::string& y1,
                           const char* plane = "XY") {
        SketchBuilder b;
        b.fixedPolygon({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = id;
        sk.options = {{"plane", plane}};
        sk.sketch = b.build();
        return add(doc, sk);
    }
    std::string tab(const std::string& id, const std::string& sketch, const TopoReference& face) {
        FeatureSpec t;
        t.type = "SheetTab";
        t.id = id;
        t.links = {{"sketch", sketch}};
        t.references["face"] = {face};
        return add(doc, t);
    }
};

std::size_t countFaces(const NamedShape& s) { return s.count(ElementKind::Face); }

}  // namespace

// Tab at the edge of the plate: a rectangle 20 x 20 adjoining x = W. Volume = plate + 20*20*s; the
// outline of the result has 8 vertices (L with a tab), so 8 side faces + top + bottom = 10 faces; the
// sheet parameters stay on all faces.
TEST(ModelingDocumentSheetTab, AdjoiningRectangleExtendsThePlate) {
    Plate p;
    const double v0 = volume(p.shape().shape());
    p.rectSketch("TabSketch", "W", "10", "W + 20", "30");
    const std::string id = p.tab("Tab", "TabSketch", p.topFace());
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, id).state, FeatureState::Ok) << messages(info(p.doc, id));
    const NamedShape s = p.shape();
    EXPECT_NEAR(volume(s.shape()), v0 + 20.0 * 20.0 * 2.0, 1e-6);
    EXPECT_EQ(countFaces(s), 10u);
    const Box b = boxOf(s.shape());
    EXPECT_NEAR(b.x1 - b.x0, 120.0, 1e-6);
    EXPECT_NEAR(b.z1 - b.z0, 2.0, 1e-6);
    // Still a sheet: the flat pattern is a plate with the tab (area = 100*60 + 20*20).
    auto fp = documentFlatPattern(p.doc);
    ASSERT_TRUE(fp.ok()) << fp.error().message;
    EXPECT_NEAR(fp.value().pattern.area, 100.0 * 60.0 + 20.0 * 20.0, 1e-5);
    EXPECT_TRUE(fp.value().pattern.bends.empty());
}

// The same tab from the bottom side (side A) and a tab that overlaps the plate: only the part outside
// the plate adds volume (a rectangle x 90..110 -> 10 x 20 outside).
TEST(ModelingDocumentSheetTab, OverlappingTabAddsOnlyTheOutsidePart) {
    Plate p;
    const double v0 = volume(p.shape().shape());
    p.rectSketch("TabSketch", "90", "10", "110", "30");
    const std::string id = p.tab("Tab", "TabSketch", p.bottomFace());
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, id).state, FeatureState::Ok) << messages(info(p.doc, id));
    EXPECT_NEAR(volume(p.shape().shape()), v0 + 10.0 * 20.0 * 2.0, 1e-6);
    const Box b = boxOf(p.shape().shape());
    EXPECT_NEAR(b.x1, 110.0, 1e-6);
    EXPECT_NEAR(b.z0, 0.0, 1e-6);
    EXPECT_NEAR(b.z1, 2.0, 1e-6);
}

// A sketch on a plane parallel to the face (offset 5 above the sheet) gives the same tab: the plane of
// the sketch does not have to coincide with the face.
TEST(ModelingDocumentSheetTab, SketchPlaneMayBeParallelToTheFace) {
    Plate p;
    const double v0 = volume(p.shape().shape());
    SketchBuilder b;
    b.fixedPolygon({{"W", "10"}, {"W + 15", "10"}, {"W + 15", "40"}, {"W", "40"}});
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "TabSketch";
    sk.options = {{"plane", "XY"}};
    sk.parameters = {{"offset", "5"}};
    sk.sketch = b.build();
    const std::string sketch = add(p.doc, sk);
    const std::string id = p.tab("Tab", sketch, p.topFace());
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, id).state, FeatureState::Ok) << messages(info(p.doc, id));
    EXPECT_NEAR(volume(p.shape().shape()), v0 + 15.0 * 30.0 * 2.0, 1e-6);
    EXPECT_NEAR(boxOf(p.shape().shape()).z1, 2.0, 1e-6);
}

// Scenario "change a size -> the rebuild keeps the dependents": the tab, a flange on its edge
// and the face references follow the sketch variable TabW and the thickness of the sheet.
TEST(ModelingDocumentSheetTab, RebuildKeepsTabAndDependentFlange) {
    Plate p;
    setVar(p.doc, "TabW", 20);
    p.rectSketch("TabSketch", "W", "10", "W + TabW", "30");
    const std::string tab = p.tab("Tab", "TabSketch", p.topFace());
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, tab).state, FeatureState::Ok) << messages(info(p.doc, tab));
    // Flange on the far edge of the tab (x = W + TabW), found by geometry and stored as a reference.
    NamedShape s = p.shape();
    FeatureSpec ef;
    ef.type = "SheetEdgeFlange";
    ef.id = "Flange";
    ef.parameters = {{"length", "15"}};
    ef.references["edges"] = {refTo(s, singleLine(s.shape(), 1, 120, 2))};
    add(p.doc, ef);
    p.doc.rebuild();
    ASSERT_NE(info(p.doc, "Flange").state, FeatureState::Error) << messages(info(p.doc, "Flange"));
    for (auto [tabW, thickness] : {std::pair{30.0, 2.0}, std::pair{12.0, 1.5}}) {
        setVar(p.doc, "TabW", tabW);
        SheetMetalSettings m = *p.doc.sheetMetal();
        m.thickness = num(thickness);
        ASSERT_TRUE(p.doc.setSheetMetal(m).ok());
        p.doc.rebuild();
        EXPECT_EQ(info(p.doc, tab).state, FeatureState::Ok) << messages(info(p.doc, tab));
        EXPECT_NE(info(p.doc, "Flange").state, FeatureState::Error) << messages(info(p.doc, "Flange"));
        const FeatureInfo fi = info(p.doc, "Flange");
        ASSERT_EQ(fi.referenceReports.size(), 1u);
        EXPECT_NE(fi.referenceReports[0].resolution.method, ResolveMethod::Broken) << messages(fi);
        // Flat pattern: plate 100 x 60 + tab TabW x 20 + the flange strip of length 15 (outer virtual sharp
        // minus the bend deduction) along the 20-wide edge of the tab is not a flat area change of the tab:
        // check the tab part through the flat area without the flange: area >= plate + tab.
        auto fp = documentFlatPattern(p.doc);
        ASSERT_TRUE(fp.ok()) << fp.error().message;
        const double BD = 2 * (3.0 + thickness) - ba(3, 0.44, thickness, 90);
        const double flangeFlat = 15.0 - BD;  // developed length of the flange beyond the tab edge
        EXPECT_NEAR(fp.value().pattern.area, 100.0 * 60.0 + tabW * 20.0 + flangeFlat * 20.0, 1e-4);
    }
}

// Refusals with clear messages.
TEST(ModelingDocumentSheetTab, RefusalsExplainWhy) {
    Plate p;
    // Inside the sheet: adds nothing.
    p.rectSketch("Inner", "10", "10", "30", "30");
    p.tab("TabInside", "Inner", p.topFace());
    // Far from the plate: a separate solid.
    p.rectSketch("Far", "200", "10", "220", "30");
    p.tab("TabFar", "Far", p.topFace());
    p.doc.rebuild();
    const FeatureInfo inside = info(p.doc, "TabInside");
    EXPECT_EQ(inside.state, FeatureState::Error);
    EXPECT_NE(messages(inside).find("adds no material"), std::string::npos) << messages(inside);
    const FeatureInfo far = info(p.doc, "TabFar");
    EXPECT_EQ(far.state, FeatureState::Error);
    EXPECT_NE(messages(far).find("does not touch the sheet"), std::string::npos) << messages(far);
    // An end face (thickness side) is not a sheet side.
    Plate q;
    q.rectSketch("S", "W", "10", "W + 20", "30");
    const TopoReference end = refTo(q.shape(), planarFace(q.shape().shape(), gp::DX(), 100.0));
    q.tab("TabEnd", "S", end);
    q.doc.rebuild();
    const FeatureInfo e = info(q.doc, "TabEnd");
    EXPECT_EQ(e.state, FeatureState::Error);
    EXPECT_NE(messages(e).find("not a flat side of a sheet"), std::string::npos) << messages(e);
}

namespace {

// Bracket 40 x 60 on side A (outer), depth 30: the same fixture as test_modeling_document_sheet_metal.
struct Bracket {
    PartDocument doc{partRegistry()};
    std::string sketch, base;

    explicit Bracket(double s = 2.0, double r = 3.0, double k = 0.44, double depth = 30.0) {
        SheetMetalSettings m;
        m.thickness = num(s);
        m.radius = num(r);
        m.kFactor = num(k);
        EXPECT_TRUE(doc.setSheetMetal(m).ok());
        SketchBuilder b;
        const int p0 = b.point("0", "40", true), p1 = b.point("0", "0", true), p2 = b.point("60", "0", true);
        b.line(p0, p1);
        b.line(p1, p2);
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Profile";
        sk.options = {{"plane", "XY"}, {"contour", "open"}};
        sk.sketch = b.build();
        sketch = add(doc, sk);
        FeatureSpec bf;
        bf.type = "SheetBaseFlange";
        bf.id = "Base";
        bf.parameters = {{"depth", num(depth)}};
        bf.links = {{"sketch", sketch}};
        bf.options = {{"side", "left"}};
        base = add(doc, bf);
        doc.rebuild();
    }
    NamedShape shape() const { return doc.finalShape(); }
};

}  // namespace

// The tab on the wall of a bent sheet extends the wall: the flat pattern grows by exactly the tab
// length (+20 mm along the wall), the bend stays one; a region that crosses the bend zone is refused.
TEST(ModelingDocumentSheetTab, TabOnBentSheetExtendsTheWallAndRefusesBendZone) {
    Bracket m;
    const double L0 = (40 - 5) + (60 - 5) + ba(3, 0.44, 2, 90);
    const double v0 = volume(m.shape().shape());
    // Wall along x: outer side y = 0, inner y = 2. Sketch on the XZ plane (y = 0), region x 60..80, z 5..25.
    SketchBuilder b;
    b.fixedPolygon({{"60", "5"}, {"80", "5"}, {"80", "25"}, {"60", "25"}});
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "TabSketch";
    sk.options = {{"plane", "XZ"}};
    sk.sketch = b.build();
    const std::string sketch = add(m.doc, sk);
    FeatureSpec t;
    t.type = "SheetTab";
    t.id = "Tab";
    t.links = {{"sketch", sketch}};
    t.references["face"] = {refTo(m.shape(), planarFace(m.shape().shape(), -gp::DY(), 0.0))};
    add(m.doc, t);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Tab").state, FeatureState::Ok) << messages(info(m.doc, "Tab"));
    EXPECT_NEAR(volume(m.shape().shape()), v0 + 20.0 * 20.0 * 2.0, 1e-5);
    auto fp = documentFlatPattern(m.doc);
    ASSERT_TRUE(fp.ok()) << fp.error().message;
    EXPECT_EQ(fp.value().pattern.bends.size(), 1u);
    // Flat area: the bracket strip L0 x 30 plus the tab 20 x 20.
    EXPECT_NEAR(fp.value().pattern.area, L0 * 30.0 + 20.0 * 20.0, 1e-4);

    // A region over the bend: x -4..6 (the bend zone spans x 0..5 on the wall side).
    Bracket n;
    SketchBuilder b2;
    b2.fixedPolygon({{"-1", "5"}, {"6", "5"}, {"6", "25"}, {"-1", "25"}});
    FeatureSpec sk2;
    sk2.type = "Sketch";
    sk2.id = "TabSketch";
    sk2.options = {{"plane", "XZ"}};
    sk2.sketch = b2.build();
    const std::string sketch2 = add(n.doc, sk2);
    FeatureSpec t2;
    t2.type = "SheetTab";
    t2.id = "Tab";
    t2.links = {{"sketch", sketch2}};
    t2.references["face"] = {refTo(n.shape(), planarFace(n.shape().shape(), -gp::DY(), 0.0))};
    add(n.doc, t2);
    n.doc.rebuild();
    const FeatureInfo fi = info(n.doc, "Tab");
    EXPECT_EQ(fi.state, FeatureState::Error);
    EXPECT_NE(messages(fi).find("reaches a bend zone"), std::string::npos) << messages(fi);
}

// The faces of the tab are named by the feature and keep their names through the rebuild with a
// different size (topological naming by the history of the fuse and the sketch).
TEST(ModelingDocumentSheetTab, TabFacesKeepNamesThroughRebuild) {
    Plate p;
    setVar(p.doc, "TabW", 20);
    p.rectSketch("TabSketch", "W", "10", "W + TabW", "30");
    p.tab("Tab", "TabSketch", p.topFace());
    p.doc.rebuild();
    auto namesOf = [&] {
        std::vector<std::string> out;
        const NamedShape s = p.shape();
        for (std::size_t i = 0; i < s.count(ElementKind::Face); ++i)
            if (s.record(ElementKind::Face, i).feature == "Tab") out.push_back(s.record(ElementKind::Face, i).name);
        std::sort(out.begin(), out.end());
        return out;
    };
    const auto before = namesOf();
    ASSERT_GE(before.size(), 3u);  // the far end and two sides of the tab carry the feature name
    setVar(p.doc, "TabW", 35);
    p.doc.rebuild();
    EXPECT_EQ(namesOf(), before);
    EXPECT_NEAR(boxOf(p.shape().shape()).x1, 135.0, 1e-6);
}

// ---------------------------------------------------------------- U channel: unfold, fold and no bends of chosen bends

namespace {

// U channel: outer contour (0,30)-(0,0)-(50,0)-(50,30) on side A, thickness inside, depth along Z.
// Two bends of 90 degrees; the outer (side A) cylinders have radius R + s, the inner (side B) radius R.
struct Channel {
    PartDocument doc{partRegistry()};
    double s, R, K, depth, leg, base;

    explicit Channel(double thickness = 2.0, double radius = 3.0, double k = 0.44, double d = 30.0)
        : s(thickness), R(radius), K(k), depth(d), leg(30.0), base(50.0) {
        SheetMetalSettings m;
        m.thickness = num(s);
        m.radius = num(R);
        m.kFactor = num(K);
        EXPECT_TRUE(doc.setSheetMetal(m).ok());
        SketchBuilder b;
        const int p0 = b.point("0", "30", true), p1 = b.point("0", "0", true), p2 = b.point("50", "0", true), p3 = b.point("50", "30", true);
        b.line(p0, p1);
        b.line(p1, p2);
        b.line(p2, p3);
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Profile";
        sk.options = {{"plane", "XY"}, {"contour", "open"}};
        sk.sketch = b.build();
        const std::string sketch = add(doc, sk);
        FeatureSpec bf;
        bf.type = "SheetBaseFlange";
        bf.id = "Base";
        bf.parameters = {{"depth", num(depth)}};
        bf.links = {{"sketch", sketch}};
        bf.options = {{"side", "left"}};
        add(doc, bf);
        doc.rebuild();
    }
    NamedShape shape() const { return doc.finalShape(); }
    double outer() const { return R + s; }
    double BA() const { return ba(R, K, s, 90); }
    // Straight parts of the channel on side A: two legs and the bottom.
    double straight() const { return (leg - outer()) * 2 + (base - 2 * outer()); }
    double sector() const { return depth * (kPi / 4) * (outer() * outer() - R * R); }
    double foldedVolume() const { return depth * s * straight() + 2 * sector(); }
    // Bend face by side and by the side of the channel: left (x = R + s) or right (x = base - R - s).
    TopoReference bend(bool left, bool sideA) const {
        const double cx = left ? outer() : base - outer();
        const double r = sideA ? outer() : R;
        TopoDS_Shape found;
        for (TopExp_Explorer ex(shape().shape(), TopAbs_FACE); ex.More(); ex.Next()) {
            BRepAdaptor_Surface su(TopoDS::Face(ex.Current()), false);
            if (su.GetType() != GeomAbs_Cylinder) continue;
            const gp_Cylinder c = su.Cylinder();
            if (std::abs(c.Radius() - r) < 1e-6 && std::abs(c.Location().X() - cx) < 1e-6) found = ex.Current();
        }
        EXPECT_FALSE(found.IsNull());
        return refTo(shape(), found);
    }
    std::string unfold(const std::string& id, const std::vector<TopoReference>& bends) {
        FeatureSpec uf;
        uf.type = "SheetUnfold";
        uf.id = id;
        if (!bends.empty()) uf.references["bends"] = bends;
        return add(doc, uf);
    }
    std::string fold(const std::string& id, const std::string& unfoldId, const std::string& bends = "") {
        FeatureSpec fo;
        fo.type = "SheetFold";
        fo.id = id;
        fo.links = {{"unfold", unfoldId}};
        if (!bends.empty()) fo.options = {{"bends", bends}};
        return add(doc, fo);
    }
};

}  // namespace

// Unfold of one chosen bend (side A face of the left bend): the left leg lies in the plane of the
// bottom, the right bend stays. Bounding box from the lengths: x from (R+s) - BA - leg_straight to base,
// y from 0 to leg, z = depth. Volume: the straight parts + the strip of the neutral length BA * s * depth
// + the sector of the bend that stays.
TEST(ModelingDocumentSheetBends, UnfoldOfOneBendByFaceOfSideA) {
    Channel c;
    const std::string id = c.unfold("Flat", {c.bend(true, true)});
    c.doc.rebuild();
    ASSERT_EQ(info(c.doc, id).state, FeatureState::Ok) << messages(info(c.doc, id));
    const TopoDS_Shape shape = info(c.doc, id).output->shape();
    const Box b = boxOf(shape);
    const double legStraight = c.leg - c.outer();
    EXPECT_NEAR(b.x0, c.outer() - c.BA() - legStraight, 1e-5);
    EXPECT_NEAR(b.x1, c.base, 1e-5);
    EXPECT_NEAR(b.y0, 0.0, 1e-5);
    EXPECT_NEAR(b.y1, c.leg, 1e-5);
    EXPECT_NEAR(b.z1 - b.z0, c.depth, 1e-5);
    EXPECT_NEAR(volume(shape), c.depth * c.s * (c.straight() + c.BA()) + c.sector(), 1e-4);
}

// The same bend chosen by the face of side B (inner radius) of the right bend: mirror result.
TEST(ModelingDocumentSheetBends, UnfoldOfOneBendByFaceOfSideB) {
    Channel c;
    const std::string id = c.unfold("Flat", {c.bend(false, false)});
    c.doc.rebuild();
    ASSERT_EQ(info(c.doc, id).state, FeatureState::Ok) << messages(info(c.doc, id));
    const Box b = boxOf(info(c.doc, id).output->shape());
    const double legStraight = c.leg - c.outer();
    EXPECT_NEAR(b.x0, 0.0, 1e-5);
    EXPECT_NEAR(b.x1, c.base - c.outer() + c.BA() + legStraight, 1e-5);
    EXPECT_NEAR(b.y1, c.leg, 1e-5);
}

// A wall face is not a bend: the unfold says so and names the face.
TEST(ModelingDocumentSheetBends, SelectionOfAWallIsRefused) {
    Channel c;
    const TopoReference bottom = refTo(c.shape(), planarFace(c.shape().shape(), -gp::DY(), 0.0));
    const std::string id = c.unfold("Flat", {bottom});
    c.doc.rebuild();
    const FeatureInfo fi = info(c.doc, id);
    EXPECT_EQ(fi.state, FeatureState::Error);
    EXPECT_NE(messages(fi).find("not a bend of the sheet"), std::string::npos) << messages(fi);
}

// Fold of the chosen bends after the unfold of all: exactly the chosen bends come back. The ids B1 and
// B2 belong to the bend table of the unfold (the order of the regions), so the test accepts both
// assignments: the set of the two bounding boxes is fixed by the lengths.
TEST(ModelingDocumentSheetBends, FoldOfChosenBendsAndFullFold) {
    struct Result {
        Box box;
        double vol;
        FeatureInfo info;
    };
    auto foldWith = [](const std::string& bends) {
        Channel c;
        const std::string flat = c.unfold("Flat", {});
        const std::string fo = c.fold("Fold", flat, bends);
        c.doc.rebuild();
        const FeatureInfo fi = info(c.doc, fo);
        Result r{{}, 0.0, fi};
        if (fi.state == FeatureState::Ok) {
            r.box = boxOf(fi.output->shape());
            r.vol = volume(fi.output->shape());
        }
        return r;
    };
    Channel c;
    const double legStraight = c.leg - c.outer();
    const Box leftFolded{0.0, 0, 0, c.base - c.outer() + c.BA() + legStraight, c.leg, c.depth};
    const Box rightFolded{c.outer() - c.BA() - legStraight, 0, 0, c.base, c.leg, c.depth};
    const Result one = foldWith("B1"), two = foldWith("B2");
    ASSERT_EQ(one.info.state, FeatureState::Ok) << messages(one.info);
    ASSERT_EQ(two.info.state, FeatureState::Ok) << messages(two.info);
    auto same = [](const Box& a, const Box& b) { return std::abs(a.x0 - b.x0) < 1e-5 && std::abs(a.x1 - b.x1) < 1e-5; };
    EXPECT_TRUE((same(one.box, leftFolded) && same(two.box, rightFolded)) || (same(one.box, rightFolded) && same(two.box, leftFolded)))
        << one.box.x0 << ".." << one.box.x1 << " and " << two.box.x0 << ".." << two.box.x1;
    for (const Result* r : {&one, &two}) {
        EXPECT_NEAR(r->box.y1, c.leg, 1e-5);
        EXPECT_NEAR(r->vol, c.depth * c.s * (c.straight() + c.BA()) + c.sector(), 1e-4);
    }
    // Both bends (by the list, and by the empty list): back to the original body.
    for (const char* list : {"B1, B2", "B2;B1", ""}) {
        const Result all = foldWith(list);
        ASSERT_EQ(all.info.state, FeatureState::Ok) << messages(all.info);
        EXPECT_NEAR(all.vol, c.foldedVolume(), 1e-4) << list;
        EXPECT_NEAR(all.box.x1 - all.box.x0, c.base, 1e-5);
    }
    // Unknown id: the error lists the bends of the unfold.
    const Result bad = foldWith("B7");
    EXPECT_EQ(bad.info.state, FeatureState::Error);
    EXPECT_NE(messages(bad.info).find("B7"), std::string::npos) << messages(bad.info);
    EXPECT_NE(messages(bad.info).find("B1, B2"), std::string::npos) << messages(bad.info);
}

// Fold of the bend unfolded by a partial unfold: the body becomes the original one again, and the
// fold of a partial unfold does not touch the bend that stayed.
TEST(ModelingDocumentSheetBends, PartialUnfoldFoldRestoresTheBody) {
    Channel c;
    const std::size_t faces0 = c.shape().count(ElementKind::Face);
    const std::string flat = c.unfold("Flat", {c.bend(true, true)});
    const std::string back = c.fold("Bent", flat);
    c.doc.rebuild();
    ASSERT_EQ(info(c.doc, back).state, FeatureState::Ok) << messages(info(c.doc, back));
    EXPECT_NEAR(volume(c.shape().shape()), c.foldedVolume(), 1e-4);
    EXPECT_EQ(c.shape().count(ElementKind::Face), faces0);
    const Box b = boxOf(c.shape().shape());
    EXPECT_NEAR(b.x1 - b.x0, c.base, 1e-5);
    EXPECT_NEAR(b.y1 - b.y0, c.leg, 1e-5);
}

// Scenario "change sizes -> the rebuild keeps the dependents": the bend reference and the partial unfold
// follow the radius, the thickness and the K factor of the sheet.
TEST(ModelingDocumentSheetBends, RebuildKeepsTheChosenBends) {
    Channel c;
    const std::string flat = c.unfold("Flat", {c.bend(true, true)});
    const std::string back = c.fold("Bent", flat);
    c.doc.rebuild();
    ASSERT_EQ(info(c.doc, back).state, FeatureState::Ok);
    for (auto [R, s, K] : {std::tuple{4.0, 2.0, 0.40}, std::tuple{2.0, 1.5, 0.5}}) {
        SheetMetalSettings m = *c.doc.sheetMetal();
        m.thickness = num(s);
        m.radius = num(R);
        m.kFactor = num(K);
        ASSERT_TRUE(c.doc.setSheetMetal(m).ok());
        c.doc.rebuild();
        c.s = s;
        c.R = R;
        c.K = K;
        ASSERT_EQ(info(c.doc, flat).state, FeatureState::Ok) << messages(info(c.doc, flat));
        ASSERT_EQ(info(c.doc, back).state, FeatureState::Ok) << messages(info(c.doc, back));
        const FeatureInfo fi = info(c.doc, flat);
        ASSERT_EQ(fi.referenceReports.size(), 1u);
        EXPECT_NE(fi.referenceReports[0].resolution.method, ResolveMethod::Broken);
        const Box b = boxOf(fi.output->shape());
        const double legStraight = c.leg - c.outer();
        EXPECT_NEAR(b.x0, c.outer() - c.BA() - legStraight, 1e-5) << "R=" << R;
        EXPECT_NEAR(volume(c.shape().shape()), c.foldedVolume(), 1e-4);
    }
}

// ---------------------------------------------------------------- no bends

// Without bends: the chosen bend is replaced by flat material for good: the same geometry as the partial
// unfold, but the body is an ordinary sheet (one bend left), and the developed area of the flat
// pattern does not change: L * depth with L = straight parts + 2 * BA.
TEST(ModelingDocumentSheetNoBends, ReplacesTheBendByFlatMaterialAndKeepsTheFlatPattern) {
    Channel c;
    auto before = documentFlatPattern(c.doc);
    ASSERT_TRUE(before.ok()) << before.error().message;
    ASSERT_EQ(before.value().pattern.bends.size(), 2u);
    const double area0 = before.value().pattern.area;
    EXPECT_NEAR(area0, (c.straight() + 2 * c.BA()) * c.depth, 1e-4);
    FeatureSpec nb;
    nb.type = "SheetNoBends";
    nb.id = "NoBend";
    nb.references["bends"] = {c.bend(true, false)};
    add(c.doc, nb);
    c.doc.rebuild();
    ASSERT_EQ(info(c.doc, "NoBend").state, FeatureState::Ok) << messages(info(c.doc, "NoBend"));
    const Box b = boxOf(c.shape().shape());
    const double legStraight = c.leg - c.outer();
    EXPECT_NEAR(b.x0, c.outer() - c.BA() - legStraight, 1e-5);
    EXPECT_NEAR(b.x1, c.base, 1e-5);
    EXPECT_NEAR(volume(c.shape().shape()), c.depth * c.s * (c.straight() + c.BA()) + c.sector(), 1e-4);
    auto after = documentFlatPattern(c.doc);
    ASSERT_TRUE(after.ok()) << after.error().message;
    EXPECT_EQ(after.value().pattern.bends.size(), 1u);
    EXPECT_NEAR(after.value().pattern.area, area0, 1e-4);
}

// No bends of every bend gives a plate with the developed length; refusals: no selection, a wall face.
TEST(ModelingDocumentSheetNoBends, AllBendsGiveAPlateAndRefusalsExplainWhy) {
    Channel c;
    FeatureSpec nb;
    nb.type = "SheetNoBends";
    nb.id = "NoBends";
    nb.references["bends"] = {c.bend(true, true), c.bend(false, true)};
    add(c.doc, nb);
    c.doc.rebuild();
    ASSERT_EQ(info(c.doc, "NoBends").state, FeatureState::Ok) << messages(info(c.doc, "NoBends"));
    const Box b = boxOf(c.shape().shape());
    EXPECT_NEAR(b.x1 - b.x0, c.straight() + 2 * c.BA(), 1e-5);
    EXPECT_NEAR(b.y1 - b.y0, c.s, 1e-5);
    EXPECT_NEAR(volume(c.shape().shape()), c.depth * c.s * (c.straight() + 2 * c.BA()), 1e-4);

    Channel d;
    FeatureSpec none;
    none.type = "SheetNoBends";
    none.id = "Empty";
    add(d.doc, none);
    FeatureSpec wall;
    wall.type = "SheetNoBends";
    wall.id = "Wall";
    wall.references["bends"] = {refTo(d.shape(), planarFace(d.shape().shape(), -gp::DY(), 0.0))};
    add(d.doc, wall);
    d.doc.rebuild();
    EXPECT_EQ(info(d.doc, "Empty").state, FeatureState::Error);
    EXPECT_NE(messages(info(d.doc, "Empty")).find("needs at least one face"), std::string::npos) << messages(info(d.doc, "Empty"));
    EXPECT_EQ(info(d.doc, "Wall").state, FeatureState::Error);
    EXPECT_NE(messages(info(d.doc, "Wall")).find("not a bend of the sheet"), std::string::npos) << messages(info(d.doc, "Wall"));
}

// Scenario "change sizes -> the rebuild keeps the dependents": the operation after no-bends (a normal cut
// is not needed: the flat pattern of the result) follows the radius and the thickness.
TEST(ModelingDocumentSheetNoBends, RebuildKeepsTheOperation) {
    Channel c;
    FeatureSpec nb;
    nb.type = "SheetNoBends";
    nb.id = "NoBend";
    nb.references["bends"] = {c.bend(true, true)};
    add(c.doc, nb);
    c.doc.rebuild();
    ASSERT_EQ(info(c.doc, "NoBend").state, FeatureState::Ok) << messages(info(c.doc, "NoBend"));
    for (auto [R, s] : {std::pair{4.0, 2.0}, std::pair{2.0, 1.0}}) {
        SheetMetalSettings m = *c.doc.sheetMetal();
        m.thickness = num(s);
        m.radius = num(R);
        ASSERT_TRUE(c.doc.setSheetMetal(m).ok());
        c.doc.rebuild();
        c.s = s;
        c.R = R;
        ASSERT_EQ(info(c.doc, "NoBend").state, FeatureState::Ok) << messages(info(c.doc, "NoBend"));
        const FeatureInfo fi = info(c.doc, "NoBend");
        ASSERT_EQ(fi.referenceReports.size(), 1u);
        EXPECT_NE(fi.referenceReports[0].resolution.method, ResolveMethod::Broken);
        EXPECT_NEAR(volume(c.shape().shape()), c.depth * c.s * (c.straight() + c.BA()) + c.sector(), 1e-4);
    }
}

// Hat profile (0,20)-(0,0)-(30,0)-(30,20)-(60,20): three bends in a chain. Every subset of the bends can be
// folded back; the parts behind a bend that stays flat follow the parent wall, so the body stays one solid
// and its volume is the straight parts + the sectors of the folded bends + the strips of the flat ones.
TEST(ModelingDocumentSheetBends, EverySubsetOfThreeChainedBendsFoldsToOneSolid) {
    auto run = [](const std::string& list) {
        PartDocument doc{partRegistry()};
        SheetMetalSettings m;
        m.thickness = "2";
        m.radius = "3";
        m.kFactor = "0.44";
        EXPECT_TRUE(doc.setSheetMetal(m).ok());
        SketchBuilder b;
        const int p0 = b.point("0", "20", true), p1 = b.point("0", "0", true), p2 = b.point("30", "0", true), p3 = b.point("30", "20", true),
                  p4 = b.point("60", "20", true);
        b.line(p0, p1);
        b.line(p1, p2);
        b.line(p2, p3);
        b.line(p3, p4);
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Profile";
        sk.options = {{"plane", "XY"}, {"contour", "open"}};
        sk.sketch = b.build();
        const std::string sketch = add(doc, sk);
        FeatureSpec bf;
        bf.type = "SheetBaseFlange";
        bf.id = "Base";
        bf.parameters = {{"depth", "10"}};
        bf.links = {{"sketch", sketch}};
        bf.options = {{"side", "left"}};
        add(doc, bf);
        FeatureSpec uf;
        uf.type = "SheetUnfold";
        uf.id = "Flat";
        add(doc, uf);
        FeatureSpec fo;
        fo.type = "SheetFold";
        fo.id = "Fold";
        fo.links = {{"unfold", "Flat"}};
        if (!list.empty()) fo.options = {{"bends", list}};
        add(doc, fo);
        doc.rebuild();
        return std::make_pair(info(doc, "Fold"), doc.finalShape());
    };
    const double outer = 5.0, BA = ba(3, 0.44, 2, 90), depth = 10.0, s = 2.0;
    const double sector = depth * (kPi / 4) * (outer * outer - 3.0 * 3.0);
    const auto all = run("");
    ASSERT_EQ(all.first.state, FeatureState::Ok) << messages(all.first);
    const double vAll = volume(all.second.shape());
    for (const char* list : {"B1", "B2", "B3", "B1, B2", "B1, B3", "B2, B3", "B1, B2, B3"}) {
        const auto r = run(list);
        ASSERT_EQ(r.first.state, FeatureState::Ok) << list << ": " << messages(r.first);
        int folded = 1;
        for (const char* c = list; *c; ++c) folded += *c == ',' ? 1 : 0;
        const double v = volume(r.second.shape());
        // Volume from the parts: folded bends give the sector, the flat ones the neutral strip.
        EXPECT_NEAR(v - vAll, (3 - folded) * depth * s * BA - (3 - folded) * sector, 1e-3) << list;
        int solids = 0;
        for (TopExp_Explorer ex(r.second.shape(), TopAbs_SOLID); ex.More(); ex.Next()) ++solids;
        EXPECT_EQ(solids, 1) << list;
    }
}
