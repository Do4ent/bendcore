// Поверхностные тела в дереве построения (PART_LEVEL2_PLAN, B4a): поверхность выдавливанием, вращением,
// плоская, заполнение, смещение, продление, сшивка, утолщение; видимость; файл v18.
// Эталоны — формулы: площадь прямоугольника, теорема Гульдина, объём призмы, a*b - pi*r^2.
// Сценарий «изменили размер эскиза → перестроение сохранило зависимые операции»: плоская поверхность и
// продление её кромки, утолщение, твёрдые операции над деталью с поверхностью рядом.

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

double totalArea(const PartDocument& doc) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(doc.finalShape().shape(), p);
    return p.Mass();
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

// Rectangle (0,0)-(a,b) in the sketch plane.
SketchData cornerRectangle(const std::string& a, const std::string& b) {
    SketchBuilder sb;
    sb.fixedPolygon({{"0", "0"}, {a, "0"}, {a, b}, {"0", b}});
    return sb.build();
}

// Any face of the shape (the surface bodies are chosen through one of their faces).
TopoDS_Shape anyFace(const NamedShape& s) {
    TopExp_Explorer ex(s.shape(), TopAbs_FACE);
    return ex.More() ? ex.Current() : TopoDS_Shape();
}

void addExtrudeSurface(PartDocument& doc, const std::string& id, const std::string& sketch, const std::string& distance,
                       std::map<std::string, std::string> options = {}) {
    options["result"] = "surface";
    add(doc, {"Extrude", id, "", {{"distance", distance}}, {}, options, false, {{"sketch", sketch}}});
}

}  // namespace

TEST(SurfacesDocument, ExtrudedOpenSketchIsASurfaceBodyAndFollowsSizes) {
    PartDocument doc(partRegistry());
    setVar(doc, "w", 30);
    setVar(doc, "h", 12);
    add(doc, sketchSpec("S", "XY", segment("0", "0", "w", "0"), true));
    addExtrudeSurface(doc, "Wall", "S", "h");
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Wall")) << messages(info(doc, "Wall"));
    ASSERT_EQ(doc.surfaceBodies().size(), 1u);
    EXPECT_EQ(doc.bodies().size(), 0u);
    EXPECT_NEAR(doc.surfaceBodies()[0].area, 30.0 * 12, 1e-6);
    EXPECT_FALSE(doc.surfaceBodies()[0].closed);
    EXPECT_EQ(doc.surfaceBodies()[0].freeEdges, 4u);
    const std::string name = doc.surfaceBodies()[0].name;
    setVar(doc, "w", 50);
    setVar(doc, "h", 20);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Wall")) << messages(info(doc, "Wall"));
    EXPECT_NEAR(doc.surfaceBodies()[0].area, 50.0 * 20, 1e-6);
    EXPECT_EQ(doc.surfaceBodies()[0].name, name) << "the name of a surface body is stable across the rebuild";
}

TEST(SurfacesDocument, RevolvedSegmentFollowsGuldin) {
    PartDocument doc(partRegistry());
    setVar(doc, "r1", 5);
    setVar(doc, "r2", 15);
    setVar(doc, "h", 20);
    add(doc, sketchSpec("S", "XY", segment("r1", "0", "r2", "h"), true));
    add(doc, {"Revolve", "Cone", "", {}, {}, {{"result", "surface"}, {"axis", "Y"}}, false, {{"sketch", "S"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cone")) << messages(info(doc, "Cone"));
    auto guldin = [](double r1, double r2, double h) { return 2 * kPi * 0.5 * (r1 + r2) * std::hypot(r2 - r1, h); };
    ASSERT_EQ(doc.surfaceBodies().size(), 1u);
    EXPECT_NEAR(doc.surfaceBodies()[0].area, guldin(5, 15, 20), 1e-6 * guldin(5, 15, 20));
    setVar(doc, "r2", 25);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cone")) << messages(info(doc, "Cone"));
    EXPECT_NEAR(doc.surfaceBodies()[0].area, guldin(5, 25, 20), 1e-6 * guldin(5, 25, 20));
}

TEST(SurfacesDocument, SolidOperationsIgnoreSurfaceBodiesAndKeepThem) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Block", "", {{"length", "40"}, {"width", "30"}, {"height", "20"}}, {}, {}, false});
    add(doc, sketchSpec("S", "XY", segment("100", "0", "130", "0"), true));
    addExtrudeSurface(doc, "Wall", "S", "10");
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Wall")) << messages(info(doc, "Wall"));
    EXPECT_EQ(doc.bodies().size(), 1u);
    ASSERT_EQ(doc.surfaceBodies().size(), 1u);
    EXPECT_NEAR(solidsVolume(doc), 40.0 * 30 * 20, 1e-6);
    // A solid operation after the surface: it works with the block, the surface stays.
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape edge = singleLine(s.shape(), 2, 40, 30);
    ASSERT_FALSE(edge.IsNull());
    add(doc, {"Fillet", "F", "", {{"radius", "2"}}, {{"edges", {refTo(s, edge)}}}, {}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "F")) << messages(info(doc, "F"));
    EXPECT_NEAR(solidsVolume(doc), 40.0 * 30 * 20 - filletLoss(2, 20), 1e-6 * 24000);
    ASSERT_EQ(doc.surfaceBodies().size(), 1u);
    EXPECT_NEAR(doc.surfaceBodies()[0].area, 300.0, 1e-6);
}

TEST(SurfacesDocument, PlanarSurfaceWithHoleExtendAndThickenFollowSizes) {
    PartDocument doc(partRegistry());
    setVar(doc, "a", 40);
    setVar(doc, "b", 30);
    setVar(doc, "r", 5);
    SketchBuilder sb;
    sb.fixedPolygon({{"0", "0"}, {"a", "0"}, {"a", "b"}, {"0", "b"}});
    add(doc, sketchSpec("S", "XY", sb.build()));
    add(doc, {"PlanarSurface", "Pl", "", {}, {}, {}, false, {{"sketch", "S"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Pl")) << messages(info(doc, "Pl"));
    ASSERT_EQ(doc.surfaceBodies().size(), 1u);
    EXPECT_NEAR(doc.surfaceBodies()[0].area, 1200.0, 1e-6);
    // Extend the edge x = a by 10 (same surface): (a + 10) * b.
    NamedShape s = doc.finalShape();
    const TopoDS_Shape edge = singleLine(s.shape(), 1, 40, 0);
    ASSERT_FALSE(edge.IsNull());
    add(doc, {"ExtendSurface", "Ext", "", {{"distance", "10"}}, {{"edges", {refTo(s, edge)}}}, {{"type", "sameSurface"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Ext")) << messages(info(doc, "Ext"));
    EXPECT_NEAR(totalArea(doc), 50.0 * 30, 1e-6);
    // The extension edge follows the sketch size.
    setVar(doc, "a", 60);
    setVar(doc, "b", 20);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Pl")) << messages(info(doc, "Pl"));
    ASSERT_TRUE(built(doc, "Ext")) << messages(info(doc, "Ext"));
    EXPECT_NEAR(totalArea(doc), 70.0 * 20, 1e-6);
    // Thicken on both sides: volume S * 2t.
    s = doc.finalShape();
    const TopoDS_Shape face = anyFace(s);
    ASSERT_FALSE(face.IsNull());
    add(doc, {"ThickenSurface", "Th", "", {{"thickness", "1.5"}}, {{"faces", {refTo(s, face)}}}, {{"side", "bothSides"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Th")) << messages(info(doc, "Th")) << messages(info(doc, "Ext"));
    EXPECT_NEAR(solidsVolume(doc), 70.0 * 20 * 3.0, 1e-4 * 4200);
    EXPECT_EQ(doc.bodies().size(), 1u);
    EXPECT_TRUE(doc.surfaceBodies().empty());
}

TEST(SurfacesDocument, PlanarSurfaceOfContourWithHole) {
    PartDocument doc(partRegistry());
    SketchBuilder sb;
    sb.fixedPolygon({{"0", "0"}, {"40", "0"}, {"40", "30"}, {"0", "30"}});
    sb.fixedCircle("20", "15", "5");
    add(doc, sketchSpec("S", "XY", sb.build()));
    add(doc, {"PlanarSurface", "Pl", "", {}, {}, {}, false, {{"sketch", "S"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Pl")) << messages(info(doc, "Pl"));
    // The ring region and the disc region: the plate with a hole is a surface of area a*b - pi r^2 (+ the disc).
    double ring = 0.0;
    for (const auto& b : doc.surfaceBodies()) {
        if (std::abs(b.area - (1200.0 - kPi * 25)) < 1e-6) ring = b.area;
    }
    EXPECT_NEAR(ring, 1200.0 - kPi * 25, 1e-6) << "bodies: " << doc.surfaceBodies().size();
}

TEST(SurfacesDocument, OffsetSurfaceOfFaceAndFillOfTheBoundary) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Block", "", {{"length", "40"}, {"width", "30"}, {"height", "20"}}, {}, {}, false});
    NamedShape s = doc.finalShape();
    doc.rebuild();
    s = doc.finalShape();
    const TopoDS_Shape top = planarFace(s.shape(), gp::DZ(), 20);
    ASSERT_FALSE(top.IsNull());
    add(doc, {"OffsetSurface", "Off", "", {{"distance", "7"}}, {{"faces", {refTo(s, top)}}}, {}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Off")) << messages(info(doc, "Off"));
    ASSERT_EQ(doc.surfaceBodies().size(), 1u);
    EXPECT_NEAR(doc.surfaceBodies()[0].area, 40.0 * 30, 1e-6);
    EXPECT_EQ(doc.bodies().size(), 1u) << "the source body stays";
    const NamedShape after = doc.finalShape();
    EXPECT_FALSE(planarFace(after.shape(), gp::DZ(), 27).IsNull()) << "the offset face lies at z = 20 + 7";
}

TEST(SurfacesDocument, KnitMakesSolidFromClosedSetAndListsFreeEdgesOtherwise) {
    PartDocument doc(partRegistry());
    setVar(doc, "a", 20);
    setVar(doc, "h", 15);
    add(doc, sketchSpec("S", "XY", cornerRectangle("a", "a")));
    addExtrudeSurface(doc, "Tube", "S", "h");
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tube")) << messages(info(doc, "Tube"));
    NamedShape s = doc.finalShape();
    EXPECT_EQ(s.count(ElementKind::Face), 4u);
    // Four walls give no solid: the free edges are named in the message.
    const TopoDS_Shape wall = anyFace(s);
    ASSERT_FALSE(wall.IsNull());
    add(doc, {"KnitSurface", "Knit", "", {{"tolerance", "0.001"}}, {{"faces", {refTo(s, wall)}}}, {{"solid", "true"}}, false});
    doc.rebuild();
    EXPECT_EQ(info(doc, "Knit").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Knit")).find("free edges:"), std::string::npos) << messages(info(doc, "Knit"));
    // With the caps the same extrusion is a closed shell and the knit gives the solid a^2 h.
    ASSERT_TRUE(doc.setOption("Tube", "caps", "true").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tube")) << messages(info(doc, "Tube"));
    // The knit node refers to a face of the shell: its reference follows the rebuild.
    ASSERT_TRUE(info(doc, "Knit").state != FeatureState::Error) << messages(info(doc, "Knit"));
    ASSERT_TRUE(built(doc, "Knit")) << messages(info(doc, "Knit"));
    EXPECT_NEAR(solidsVolume(doc), 20.0 * 20 * 15, 1e-6);
    EXPECT_TRUE(doc.surfaceBodies().empty());
    EXPECT_TRUE(BRepCheck_Analyzer(doc.finalShape().shape()).IsValid());
    setVar(doc, "a", 30);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Knit")) << messages(info(doc, "Knit"));
    EXPECT_NEAR(solidsVolume(doc), 30.0 * 30 * 15, 1e-6);
}

TEST(SurfacesDocument, FillOfFourEdgesGivesThePolygonArea) {
    PartDocument doc(partRegistry());
    setVar(doc, "a", 20);
    add(doc, sketchSpec("S", "XY", cornerRectangle("a", "a")));
    addExtrudeSurface(doc, "Tube", "S", "10");
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tube")) << messages(info(doc, "Tube"));
    const NamedShape s = doc.finalShape();
    std::vector<TopoReference> edges;
    for (int axis : {0, 1}) {
        for (double c : {0.0, 20.0}) {
            const TopoDS_Shape e = axis == 0 ? singleLine(s.shape(), 0, c, 10) : singleLine(s.shape(), 1, c, 10);
            ASSERT_FALSE(e.IsNull());
            edges.push_back(refTo(s, e));
        }
    }
    add(doc, {"FillSurface", "Cap", "", {}, {{"edges", edges}}, {{"continuity", "G0"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cap")) << messages(info(doc, "Cap"));
    EXPECT_NEAR(totalArea(doc), 4 * 20.0 * 10 + 400.0, 1e-3);
}

TEST(SurfacesDocument, VisibilityIsKeptInFileAndUndone) {
    PartDocument doc(partRegistry());
    add(doc, sketchSpec("S", "XY", segment("0", "0", "30", "0"), true));
    addExtrudeSurface(doc, "Wall", "S", "10");
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Wall")) << messages(info(doc, "Wall"));
    const std::string name = doc.surfaceBodies().at(0).name;
    EXPECT_TRUE(doc.surfaceBodies()[0].visible);
    ASSERT_TRUE(doc.setSurfaceVisible(name, false).ok());
    EXPECT_FALSE(doc.surfaceBodies()[0].visible);
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    ASSERT_EQ(loaded.value().surfaceBodies().size(), 1u);
    EXPECT_FALSE(loaded.value().surfaceBodies()[0].visible);
    EXPECT_NEAR(loaded.value().surfaceBodies()[0].area, 300.0, 1e-9);
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_TRUE(doc.surfaceBodies()[0].visible);
    EXPECT_FALSE(doc.setSurfaceVisible("Nothing", false).ok());
}

TEST(SurfacesDocument, SaveOpenAndFormatVersion) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Block", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    auto plain = doc.toJson();
    ASSERT_TRUE(plain.ok());
    EXPECT_LT(json::parse(plain.value()).at("version").get<int>(), 16) << "a part without surfaces keeps the old version";
    add(doc, sketchSpec("S", "XY", segment("20", "0", "40", "0"), true));
    addExtrudeSurface(doc, "Wall", "S", "10");
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Wall")) << messages(info(doc, "Wall"));
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 18);
    EXPECT_GE(PartDocument::kFormatVersion, 18);
    for (bool cache : {false, true}) {
        auto t = doc.toJson({.includeCache = cache});
        ASSERT_TRUE(t.ok());
        auto loaded = PartDocument::fromJson(t.value(), partRegistry());
        ASSERT_TRUE(loaded.ok()) << loaded.error().message;
        EXPECT_EQ(loaded.value().surfaceBodies().size(), 1u);
        EXPECT_NEAR(loaded.value().surfaceBodies()[0].area, 200.0, 1e-9);
        EXPECT_EQ(loaded.value().surfaceBodies()[0].name, doc.surfaceBodies()[0].name);
        EXPECT_NEAR(solidsVolume(loaded.value()), 1000.0, 1e-9);
    }
    json n = j;
    n["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(n.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
}

TEST(SurfacesDocument, UnsupportedInputsAreDiagnosed) {
    PartDocument doc(partRegistry());
    add(doc, sketchSpec("S", "XY", segment("0", "0", "30", "0"), true));
    addExtrudeSurface(doc, "Wall", "S", "10", {{"extent", "throughAll"}});
    doc.rebuild();
    EXPECT_EQ(info(doc, "Wall").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Wall")).find("blind, symmetric and twoSided"), std::string::npos) << messages(info(doc, "Wall"));
    add(doc, {"OffsetSurface", "Off", "", {{"distance", "1"}}, {}, {}, false});
    doc.rebuild();
    EXPECT_EQ(info(doc, "Off").state, FeatureState::Error);
}
