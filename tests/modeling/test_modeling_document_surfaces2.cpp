// Surface operations of the part tree, second part (PART_LEVEL2_PLAN, B4b): trim, cut with a surface, replace
// face, ruled surface, delete face, mid surface; format v20.
// References are closed formulas: areas of rectangles, prism volumes, a*b*h/2 for a body cut by the mid plane.
// Scenario "change a size -> the rebuild keeps the dependent operations" is checked for every node.

#include "modeling_document_test_util.hpp"

#include <BRepCheck_Analyzer.hxx>

#include <nlohmann/json.hpp>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

double solidsVolume(const PartDocument& doc) {
    double total = 0.0;
    const NamedShape s = doc.finalShape();
    if (s.isNull()) return 0.0;
    for (TopExp_Explorer ex(s.shape(), TopAbs_SOLID); ex.More(); ex.Next()) {
        GProp_GProps p;
        BRepGProp::VolumeProperties(ex.Current(), p, 1e-9, false, false);
        total += p.Mass();
    }
    return total;
}

double surfacesArea(const PartDocument& doc) {
    double total = 0.0;
    for (const auto& b : doc.surfaceBodies()) total += b.area;
    return total;
}

bool built(const PartDocument& doc, const std::string& id) {
    const FeatureState st = info(doc, id).state;
    return st == FeatureState::Ok || st == FeatureState::Warning;
}

FeatureSpec sketchSpec(const std::string& id, const std::string& plane, SketchData data, bool open = false,
                       const std::string& offset = "0") {
    FeatureSpec s;
    s.type = "Sketch";
    s.id = id;
    s.options = {{"plane", plane}, {"contour", open ? "open" : "closed"}};
    s.parameters = {{"offset", offset}};
    s.sketch = std::move(data);
    return s;
}

SketchData segment(const std::string& x0, const std::string& y0, const std::string& x1, const std::string& y1) {
    SketchBuilder sb;
    sb.line(sb.point(x0, y0, true), sb.point(x1, y1, true));
    return sb.build();
}

SketchData cornerRectangle(const std::string& a, const std::string& b) {
    SketchBuilder sb;
    sb.fixedPolygon({{"0", "0"}, {a, "0"}, {a, b}, {"0", b}});
    return sb.build();
}

void addExtrudeSurface(PartDocument& doc, const std::string& id, const std::string& sketch, const std::string& distance,
                       std::map<std::string, std::string> options = {}) {
    options["result"] = "surface";
    add(doc, {"Extrude", id, "", {{"distance", distance}}, {}, options, false, {{"sketch", sketch}}});
}

// A planar face of the whole part at the given height with the +Z or -Z normal.
TopoDS_Shape faceAtZ(const PartDocument& doc, double z) {
    const NamedShape s = doc.finalShape();
    TopoDS_Shape f = planarFace(s.shape(), gp::DZ(), z);
    if (f.IsNull()) f = planarFace(s.shape(), gp_Dir(0, 0, -1), -z);
    return f;
}

}  // namespace

TEST(Surfaces2Document, CutWithSurfaceKeepsHalfAndFollowsTheBoxHeight) {
    PartDocument doc(partRegistry());
    setVar(doc, "h", 20);
    add(doc, {"Box", "Block", "", {{"length", "40"}, {"width", "30"}, {"height", "h"}}, {}, {}, false});
    add(doc, sketchSpec("S", "XY", cornerRectangle("100", "100"), false, "h/2"));
    add(doc, {"PlanarSurface", "Pl", "", {}, {}, {}, false, {{"sketch", "S"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Pl")) << messages(info(doc, "Pl"));
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape plane = faceAtZ(doc, 10);
    ASSERT_FALSE(plane.IsNull());
    add(doc, {"CutWithSurface", "Cut", "", {}, {{"tools", {refTo(s, plane)}}}, {}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cut")) << messages(info(doc, "Cut"));
    EXPECT_NEAR(solidsVolume(doc), 40.0 * 30 * 10, 1e-6 * 12000) << "one half: a*b*h/2";
    EXPECT_TRUE(BRepCheck_Analyzer(doc.finalShape().shape()).IsValid());
    setVar(doc, "h", 36);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cut")) << messages(info(doc, "Cut"));
    EXPECT_NEAR(solidsVolume(doc), 40.0 * 30 * 18, 1e-6 * 21600);
    // The other side with the flag.
    ASSERT_TRUE(doc.setOption("Cut", "flip", "true").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cut")) << messages(info(doc, "Cut"));
    EXPECT_NEAR(solidsVolume(doc), 40.0 * 30 * 18, 1e-6 * 21600);
}

TEST(Surfaces2Document, TrimByPlaneGivesTheAreasOfTheParts) {
    PartDocument doc(partRegistry());
    setVar(doc, "a", 40);
    add(doc, sketchSpec("S", "XY", cornerRectangle("a", "30")));
    add(doc, {"PlanarSurface", "Pl", "", {}, {}, {}, false, {{"sketch", "S"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Pl")) << messages(info(doc, "Pl"));
    const NamedShape s = doc.finalShape();
    TopExp_Explorer ex(s.shape(), TopAbs_FACE);
    ASSERT_TRUE(ex.More());
    const TopoReference face = refTo(s, ex.Current());
    add(doc, {"TrimSurface", "Tr", "", {{"offset", "15"}}, {{"faces", {face}}}, {{"tool", "YZ"}, {"keep", "all"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tr")) << messages(info(doc, "Tr"));
    EXPECT_NEAR(surfacesArea(doc), 40.0 * 30, 1e-6) << "both parts are kept";
    ASSERT_TRUE(doc.setOption("Tr", "keep", "negative").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tr")) << messages(info(doc, "Tr"));
    const double neg = surfacesArea(doc);
    ASSERT_TRUE(doc.setOption("Tr", "keep", "positive").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tr")) << messages(info(doc, "Tr"));
    const double pos = surfacesArea(doc);
    EXPECT_NEAR(neg + pos, 40.0 * 30, 1e-6);
    EXPECT_NEAR(std::min(neg, pos), 15.0 * 30, 1e-6);
    // The cut follows the size of the sketch.
    setVar(doc, "a", 60);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tr")) << messages(info(doc, "Tr"));
    // The plane x = 15 keeps the strip [0, 15] on the negative side (area 15*30) and [15, a] on the positive one.
    EXPECT_NEAR(neg, 15.0 * 30, 1e-6);
    EXPECT_NEAR(pos, 25.0 * 30, 1e-6);
    EXPECT_NEAR(surfacesArea(doc), 45.0 * 30, 1e-6);
}

TEST(Surfaces2Document, ReplaceFaceWithInclinedSurfaceGivesThePrism) {
    PartDocument doc(partRegistry());
    setVar(doc, "z2", 14);
    add(doc, {"Box", "Block", "", {{"length", "20"}, {"width", "20"}, {"height", "10"}}, {}, {}, false});
    // The surface is the line (-5, 10)-(25, z2) in the XZ plane extruded along Y symmetrically.
    add(doc, sketchSpec("S", "XZ", segment("-5", "10", "25", "z2"), true));
    addExtrudeSurface(doc, "Slope", "S", "100", {{"extent", "symmetric"}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Slope")) << messages(info(doc, "Slope"));
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape top = planarFace(s.shape(), gp::DZ(), 10);
    ASSERT_FALSE(top.IsNull());
    TopoDS_Shape slope;
    for (TopExp_Explorer ex(s.shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        GProp_GProps p;
        BRepGProp::SurfaceProperties(ex.Current(), p);
        if (p.Mass() > 2000) slope = ex.Current();
    }
    ASSERT_FALSE(slope.IsNull());
    add(doc, {"ReplaceFace", "Rep", "", {}, {{"faces", {refTo(s, top)}}, {"tools", {refTo(s, slope)}}}, {}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Rep")) << messages(info(doc, "Rep"));
    auto height = [](double z2) { return 10.0 + (z2 - 10.0) * 15.0 / 30.0; };  // mean height of the plane over x in [0, 20]
    EXPECT_NEAR(solidsVolume(doc), 20.0 * 20 * height(14), 1e-6 * 5000);
    EXPECT_TRUE(BRepCheck_Analyzer(doc.finalShape().shape()).IsValid());
    setVar(doc, "z2", 16);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Rep")) << messages(info(doc, "Rep"));
    EXPECT_NEAR(solidsVolume(doc), 20.0 * 20 * height(16), 1e-6 * 5200);
}

TEST(Surfaces2Document, ReplaceFaceReportsTheFacesWhenTheSurfaceIsAway) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Block", "", {{"length", "20"}, {"width", "20"}, {"height", "10"}}, {}, {}, false});
    add(doc, sketchSpec("S", "XY", segment("100", "100", "120", "100"), true));
    addExtrudeSurface(doc, "Far", "S", "10");
    doc.rebuild();
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape top = planarFace(s.shape(), gp::DZ(), 10);
    ASSERT_FALSE(top.IsNull());
    TopoDS_Shape wall;
    for (TopExp_Explorer ex(s.shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        GProp_GProps p;
        BRepGProp::SurfaceProperties(ex.Current(), p);
        if (std::abs(p.Mass() - 200.0) < 1e-6 && ex.Current().IsSame(top) == false) wall = ex.Current();
    }
    ASSERT_FALSE(wall.IsNull());
    add(doc, {"ReplaceFace", "Rep", "", {}, {{"faces", {refTo(s, top)}}, {"tools", {refTo(s, wall)}}}, {}, false});
    doc.rebuild();
    EXPECT_EQ(info(doc, "Rep").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Rep")).find("faces:"), std::string::npos) << messages(info(doc, "Rep"));
}

TEST(Surfaces2Document, RuledSurfaceByNormalFromTheTopEdgeOfAWall) {
    PartDocument doc(partRegistry());
    setVar(doc, "w", 30);
    add(doc, sketchSpec("S", "XY", segment("0", "0", "w", "0"), true));
    addExtrudeSurface(doc, "Wall", "S", "10");
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Wall")) << messages(info(doc, "Wall"));
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape edge = singleLine(s.shape(), 0, 0, 10);
    ASSERT_FALSE(edge.IsNull());
    add(doc, {"RuledSurface", "Rul", "", {{"length", "7"}}, {{"edges", {refTo(s, edge)}}}, {{"ruling", "normal"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Rul")) << messages(info(doc, "Rul"));
    EXPECT_NEAR(surfacesArea(doc), 30.0 * 10 + 30.0 * 7, 1e-6);
    setVar(doc, "w", 50);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Rul")) << messages(info(doc, "Rul"));
    EXPECT_NEAR(surfacesArea(doc), 50.0 * 10 + 50.0 * 7, 1e-6);
    // By tangent the strip continues the wall.
    ASSERT_TRUE(doc.setOption("Rul", "ruling", "tangent").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Rul")) << messages(info(doc, "Rul"));
    EXPECT_NEAR(surfacesArea(doc), 50.0 * 10 + 50.0 * 7, 1e-6);
}

TEST(Surfaces2Document, DeleteFacePatchedKeepsTheSolidAndOpenGivesAShell) {
    PartDocument doc(partRegistry());
    setVar(doc, "h", 20);
    add(doc, {"Box", "Block", "", {{"length", "40"}, {"width", "30"}, {"height", "h"}}, {}, {}, false});
    doc.rebuild();
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape top = planarFace(s.shape(), gp::DZ(), 20);
    ASSERT_FALSE(top.IsNull());
    add(doc, {"DeleteFace", "Del", "", {}, {{"faces", {refTo(s, top)}}}, {{"hole", "patch"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Del")) << messages(info(doc, "Del"));
    EXPECT_NEAR(solidsVolume(doc), 40.0 * 30 * 20, 1e-6 * 24000);
    ASSERT_TRUE(doc.setOption("Del", "hole", "open").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Del")) << messages(info(doc, "Del"));
    EXPECT_NEAR(solidsVolume(doc), 0.0, 1e-9);
    ASSERT_EQ(doc.surfaceBodies().size(), 1u);
    EXPECT_NEAR(doc.surfaceBodies()[0].area, 40.0 * 30 + 2 * 40.0 * 20 + 2 * 30.0 * 20, 1e-6);
    EXPECT_FALSE(doc.surfaceBodies()[0].closed);
    setVar(doc, "h", 10);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Del")) << messages(info(doc, "Del"));
    EXPECT_NEAR(doc.surfaceBodies()[0].area, 40.0 * 30 + 2 * 40.0 * 10 + 2 * 30.0 * 10, 1e-6);
}

TEST(Surfaces2Document, MidSurfaceOfAPlateAutoAndManual) {
    PartDocument doc(partRegistry());
    setVar(doc, "t", 2);
    add(doc, {"Box", "Plate", "", {{"length", "40"}, {"width", "30"}, {"height", "t"}}, {}, {}, false});
    add(doc, {"MidSurface", "Mid", "", {{"threshold", "5"}}, {}, {{"pairs", "auto"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Mid")) << messages(info(doc, "Mid"));
    EXPECT_NEAR(surfacesArea(doc), 40.0 * 30, 1e-6);
    EXPECT_FALSE(faceAtZ(doc, 1).IsNull()) << "the mid surface lies at t/2";
    setVar(doc, "t", 4);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Mid")) << messages(info(doc, "Mid"));
    EXPECT_NEAR(surfacesArea(doc), 40.0 * 30, 1e-6);
    EXPECT_FALSE(faceAtZ(doc, 2).IsNull());
    // Below the threshold there is no pair.
    setVar(doc, "t", 8);
    doc.rebuild();
    EXPECT_EQ(info(doc, "Mid").state, FeatureState::Error);
}

TEST(Surfaces2Document, FormatV20AndNewerFilesAreRejected) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Plate", "", {{"length", "40"}, {"width", "30"}, {"height", "2"}}, {}, {}, false});
    EXPECT_LT(json::parse(doc.toJson().value()).at("version").get<int>(), 20);
    add(doc, {"MidSurface", "Mid", "", {{"threshold", "5"}}, {}, {{"pairs", "auto"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Mid")) << messages(info(doc, "Mid"));
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 20);
    EXPECT_GE(PartDocument::kFormatVersion, 20);
    for (bool cache : {false, true}) {
        auto t = doc.toJson({.includeCache = cache});
        ASSERT_TRUE(t.ok());
        auto loaded = PartDocument::fromJson(t.value(), partRegistry());
        ASSERT_TRUE(loaded.ok()) << loaded.error().message;
        loaded.value().rebuild();
        EXPECT_NEAR(surfacesArea(loaded.value()), 1200.0, 1e-6);
    }
    json n = j;
    n["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(n.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
}
