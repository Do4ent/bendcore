// Text in the sketch, Wrap and Emboss in the part document (C1, docs/modeling/TEXT_WRAP.md).
// References: the area of the letter I is the rectangle of its contour in the font file (cap height scaled to the
// requested height); a text extruded by d has the volume S d; on a cylinder a wrapped relief adds S h (1 + h / 2R) and
// an engraving removes S d (1 - d / 2R) (the area of a layer at the distance t from the surface grows as (R + t) / R);
// on a plane S h and S d. Scenario: change a sketch size or the text height, the rebuild keeps the dependent nodes.

#include "modeling_document_test_util.hpp"

#include <bendcore/modeling/sketch_text.hpp>

#include <nlohmann/json.hpp>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

bool built(const PartDocument& doc, const std::string& id) {
    const FeatureState st = info(doc, id).state;
    return st == FeatureState::Ok || st == FeatureState::Warning;
}

// Area of the letter I at cap height h: bounding rectangle of the contour points in the font file.
double areaOfI(double h) {
    auto font = findTextFont("");
    EXPECT_TRUE(font.ok()) << (font.ok() ? "" : font.error().message);
    auto g = font.value()->glyphOutline(font.value()->glyphIndex(U'I'));
    EXPECT_TRUE(g.ok());
    int x0 = 1 << 30, x1 = -(1 << 30), y0 = 1 << 30, y1 = -(1 << 30);
    for (const auto& c : g.value().contours)
        for (const auto& p : c.points) {
            x0 = std::min(x0, p.x);
            x1 = std::max(x1, p.x);
            y0 = std::min(y0, p.y);
            y1 = std::max(y1, p.y);
        }
    const double k = h / font.value()->capHeight();
    return (x1 - x0) * k * (y1 - y0) * k;
}

SketchData textSketch(const std::string& text, const std::string& height) {
    SketchBuilder sb;
    const int anchor = sb.point("0", "0", true);
    sb.text(anchor, text, height);
    return sb.build();
}

FeatureSpec sketchOn(const std::string& id, const std::string& plane, SketchData data) {
    FeatureSpec s;
    s.type = "Sketch";
    s.id = id;
    s.options = {{"plane", plane}};
    s.sketch = std::move(data);
    return s;
}

FeatureSpec extrude(const std::string& id, const std::string& sketch, const std::string& distance) {
    FeatureSpec s;
    s.type = "Extrude";
    s.id = id;
    s.parameters = {{"distance", distance}};
    s.links = {{"sketch", sketch}};
    return s;
}

TopoDS_Shape lateralFace(const NamedShape& s) {
    for (TopExp_Explorer ex(s.shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        if (BRepAdaptor_Surface(TopoDS::Face(ex.Current()), false).GetType() == GeomAbs_Cylinder) return ex.Current();
    }
    return {};
}

double bodyVolume(const PartDocument& doc) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(doc.finalShape().shape(), p, 1e-9, false, false);
    return p.Mass();
}

}  // namespace

TEST(TextWrapDocument, TextExtrusionHasVolumeOfTheGlyphAreaAndFollowsTheHeight) {
    PartDocument doc(partRegistry());
    setVar(doc, "h", 12);
    setVar(doc, "d", 3);
    add(doc, sketchOn("S", "XY", textSketch("I", "h")));
    add(doc, extrude("E", "S", "d"));
    doc.rebuild();
    ASSERT_TRUE(built(doc, "S")) << messages(info(doc, "S"));
    ASSERT_TRUE(built(doc, "E")) << messages(info(doc, "E"));
    EXPECT_NEAR(bodyVolume(doc), areaOfI(12) * 3, 1e-6 * areaOfI(12) * 3);
    setVar(doc, "h", 20);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "E")) << messages(info(doc, "E"));
    EXPECT_NEAR(bodyVolume(doc), areaOfI(20) * 3, 1e-6 * areaOfI(20) * 3);
}

TEST(TextWrapDocument, MissingGlyphAndFontAreDiagnosed) {
    PartDocument doc(partRegistry());
    add(doc, sketchOn("S", "XY", textSketch("\xF4\x8F\xBF\xBD", "10")));
    doc.rebuild();
    EXPECT_EQ(info(doc, "S").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "S")).find("U+10FFFD"), std::string::npos) << messages(info(doc, "S"));
    SketchBuilder sb;
    const int a = sb.point("0", "0", true);
    const SketchEntityId t = sb.text(a, "I", "10");
    SketchData data = sb.build();
    data.geometry[t - 1].font = "No such font";
    PartDocument doc2(partRegistry());
    add(doc2, sketchOn("S", "XY", data));
    doc2.rebuild();
    EXPECT_EQ(info(doc2, "S").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc2, "S")).find("No such font"), std::string::npos) << messages(info(doc2, "S"));
}

// The strings of a text (text, font, alignment) are not numbers: an edit of them must invalidate the node.
TEST(TextWrapDocument, EditingTheTextStringOrTheFontRebuildsTheSketch) {
    PartDocument doc(partRegistry());
    add(doc, sketchOn("S", "XY", textSketch("\xF4\x8F\xBF\xBD", "10")));
    doc.rebuild();
    ASSERT_EQ(info(doc, "S").state, FeatureState::Error);
    ASSERT_TRUE(doc.setSketch("S", textSketch("I", "10")));
    doc.rebuild();
    EXPECT_TRUE(built(doc, "S")) << messages(info(doc, "S"));
    SketchData data = textSketch("I", "10");
    data.geometry.back().font = "No such font";
    ASSERT_TRUE(doc.setSketch("S", data));
    doc.rebuild();
    EXPECT_EQ(info(doc, "S").state, FeatureState::Error);
    data.geometry.back().font.clear();
    data.geometry.back().alignH = "center";
    ASSERT_TRUE(doc.setSketch("S", data));
    doc.rebuild();
    EXPECT_TRUE(built(doc, "S")) << messages(info(doc, "S"));
}

TEST(TextWrapDocument, WrappedReliefAndEngravingOnACylinderFollowTheRadius) {
    PartDocument doc(partRegistry());
    setVar(doc, "R", 10);
    setVar(doc, "h", 1);
    add(doc, sketchOn("Base", "XY", centredCircle("R")));
    add(doc, extrude("Cyl", "Base", "40"));
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Cyl")) << messages(info(doc, "Cyl"));
    const NamedShape body = doc.finalShape();
    const TopoDS_Shape side = lateralFace(body);
    ASSERT_FALSE(side.IsNull());
    add(doc, sketchOn("Label", "XY", textSketch("I", "8")));
    FeatureSpec wrap;
    wrap.type = "Wrap";
    wrap.id = "W";
    wrap.references["face"] = {refTo(body, side)};
    wrap.links = {{"sketch", "Label"}};
    add(doc, wrap);
    FeatureSpec em;
    em.type = "Emboss";
    em.id = "Em";
    em.parameters = {{"depth", "h"}};
    em.links = {{"source", "W"}};
    add(doc, em);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "W")) << messages(info(doc, "W"));
    ASSERT_TRUE(built(doc, "Em")) << messages(info(doc, "Em"));
    const double S = areaOfI(8);
    auto cylinder = [](double R) { return kPi * R * R * 40; };
    auto relief = [&](double R, double hh) { return S * hh * (1.0 + hh / (2.0 * R)); };
    EXPECT_NEAR(bodyVolume(doc), cylinder(10) + relief(10, 1), 1e-4 * relief(10, 1) + 1e-6 * cylinder(10));
    ASSERT_NE(info(doc, "W").state, FeatureState::Error);
    // Change the radius and the depth: the nodes after the sketch are rebuilt.
    setVar(doc, "R", 15);
    setVar(doc, "h", 2);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "W")) << messages(info(doc, "W"));
    ASSERT_TRUE(built(doc, "Em")) << messages(info(doc, "Em"));
    EXPECT_NEAR(bodyVolume(doc), cylinder(15) + relief(15, 2), 1e-4 * relief(15, 2) + 1e-6 * cylinder(15));
    // Engraving instead of relief.
    ASSERT_TRUE(doc.setOption("Em", "kind", "engrave").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Em")) << messages(info(doc, "Em"));
    EXPECT_NEAR(bodyVolume(doc), cylinder(15) - S * 2 * (1.0 - 2.0 / 30.0), 1e-4 * S * 2 + 1e-6 * cylinder(15));
}

TEST(TextWrapDocument, EngravingAFlatTextOnATopFace) {
    PartDocument doc(partRegistry());
    setVar(doc, "d", 1.5);
    add(doc, {"Box", "Block", "", {{"length", "60"}, {"width", "40"}, {"height", "10"}}, {}, {}, false});
    doc.rebuild();
    const NamedShape body = doc.finalShape();
    const TopoDS_Shape top = planarFace(body.shape(), gp_Dir(0, 0, 1), 10.0);
    ASSERT_FALSE(top.IsNull());
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Label";
    sk.options = {{"plane", "face"}};
    sk.parameters = {{"originX", "30"}, {"originY", "20"}, {"originZ", "10"}};
    sk.references["face"] = {refTo(body, top)};
    sk.sketch = textSketch("I", "12");
    add(doc, sk);
    FeatureSpec em;
    em.type = "Emboss";
    em.id = "Em";
    em.parameters = {{"depth", "d"}};
    em.options = {{"kind", "engrave"}};
    em.references["face"] = {refTo(body, top)};
    em.links = {{"source", "Label"}};
    add(doc, em);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Em")) << messages(info(doc, "Em"));
    EXPECT_NEAR(bodyVolume(doc), 60.0 * 40 * 10 - areaOfI(12) * 1.5, 1e-6 * 24000);
    setVar(doc, "d", 3);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Em")) << messages(info(doc, "Em"));
    EXPECT_NEAR(bodyVolume(doc), 60.0 * 40 * 10 - areaOfI(12) * 3, 1e-6 * 24000);
}

TEST(TextWrapDocument, TorusGetsAProjectionWithAWarning) {
    PartDocument doc(partRegistry());
    SketchBuilder ring;
    ring.fixedCircle("30", "0", "8");
    add(doc, sketchOn("Ring", "XY", ring.build()));
    add(doc, {"Revolve", "Ball", "", {}, {}, {{"axis", "Y"}}, false, {{"sketch", "Ring"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Ball")) << messages(info(doc, "Ball"));
    const NamedShape body = doc.finalShape();
    TopoDS_Shape face;
    for (TopExp_Explorer ex(body.shape(), TopAbs_FACE); ex.More(); ex.Next()) face = ex.Current();
    ASSERT_FALSE(face.IsNull());
    FeatureSpec sk = sketchOn("Label", "XY", textSketch("I", "6"));
    sk.parameters = {{"offset", "40"}};
    add(doc, sk);
    FeatureSpec wrap;
    wrap.type = "Wrap";
    wrap.id = "W";
    wrap.references["face"] = {refTo(body, face)};
    wrap.links = {{"sketch", "Label"}};
    add(doc, wrap);
    doc.rebuild();
    EXPECT_EQ(info(doc, "W").state, FeatureState::Warning) << messages(info(doc, "W"));
    EXPECT_NE(messages(info(doc, "W")).find("cannot be developed"), std::string::npos) << messages(info(doc, "W"));
}

TEST(TextWrapDocument, SaveOpenAndFormatVersion) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Block", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    auto plain = doc.toJson();
    ASSERT_TRUE(plain.ok());
    EXPECT_LT(json::parse(plain.value()).at("version").get<int>(), 22) << "a part without text keeps the old version";
    add(doc, sketchOn("S", "XY", textSketch("Ab 1", "5")));
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 22);
    EXPECT_GE(PartDocument::kFormatVersion, 22);
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    auto again = loaded.value().toJson();
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(json::parse(again.value()).at("features"), j.at("features"));
    json n = j;
    n["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(n.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
}
