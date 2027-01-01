// SM-1 of the sheet metal plan: tab (SheetTab), unfold and fold with a choice of bends, no bends
// (SheetNoBends). The references are hand formulas of sheet metal: the volume of a prism
// s*area, the length of the neutral layer pi*(R + K*s)*alpha/180, the bounding box of a folded
// profile from its straight lengths; the scenario "change a sketch size -> the rebuild keeps the
// dependent operations" is checked for every operation.

#include "modeling_document_test_util.hpp"

#include <bendcore/modeling/sheet_document.hpp>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>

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
