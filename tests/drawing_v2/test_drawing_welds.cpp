// Weld marks on a drawing view (GOST 2.312, docs/modeling/FRAMES.md section 12): a rectangular frame 1000x600 with
// two end caps welded by fillet seams of leg 4 -> every view of the part carries one leader per seam, the leg is in the
// text, the toggle of the view switches them off, the marks are saved and go to PDF, DXF and SVG.

#include "test_drawing_document_support.hpp"

#include <bendcore/drawing_v2/weld_marks.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <gtest/gtest.h>

#include <algorithm>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::document;
using namespace bendcore::drawing_v2::views;
namespace m = bendcore::modeling;
using m::FeatureSpec;
using m::PartDocument;
using m::Sketch3DConstraintDef;
using m::Sketch3DData;
using m::Sketch3DGeometryDef;
using m::Sketch3DPointDef;

namespace {

Sketch3DConstraintDef con(const std::string& type, int a, int b = -1, const std::string& value = "0", const std::string& name = {}) {
    Sketch3DConstraintDef c;
    c.type = type;
    c.a = a;
    c.b = b;
    c.value = value;
    c.name = name;
    return c;
}

Sketch3DPointDef pt(const std::string& x, const std::string& y, const std::string& z) {
    Sketch3DPointDef p;
    p.x = x;
    p.y = y;
    p.z = z;
    return p;
}

Sketch3DGeometryDef line(int a, int b) {
    Sketch3DGeometryDef g;
    g.type = "line";
    g.points = {a, b};
    return g;
}

FeatureSpec sketch3dSpec(const std::string& id, Sketch3DData data) {
    FeatureSpec s;
    s.type = "Sketch3D";
    s.id = id;
    s.sketch3d = std::move(data);
    return s;
}

// Rectangle a x b in the XY plane.
Sketch3DData rectangleData() {
    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("a*0.9", "0.1", "0"), pt("a*0.9", "b*0.9", "0"), pt("0.1", "b*0.9", "0")};
    for (int i = 0; i < 4; ++i) d.geometry.push_back(line(i, (i + 1) % 4));
    const int axis[4] = {0, 1, 0, 1};
    d.constraints.push_back(con("fix", 0, -1, "0", "origin"));
    for (int i = 0; i < 4; ++i) d.constraints.push_back(con("parallelAxis", i, axis[i], "0", "axis " + std::to_string(i)));
    d.constraints.push_back(con("length", 0, -1, "a", "length a"));
    d.constraints.push_back(con("length", 1, -1, "b", "length b"));
    return d;
}

FeatureSpec frameSpec(const std::string& id, const std::string& path, std::map<std::string, std::string> options = {},
                      std::map<std::string, std::string> params = {}) {
    FeatureSpec s;
    s.type = "Frame";
    s.id = id;
    s.links = {{"path", path}};
    s.options = std::move(options);
    s.parameters = std::move(params);
    return s;
}

FeatureSpec node(const std::string& type, const std::string& id, const std::string& frame, std::map<std::string, std::string> options,
                 std::map<std::string, std::string> params = {}) {
    FeatureSpec s;
    s.type = type;
    s.id = id;
    s.links = {{"frame", frame}};
    s.options = std::move(options);
    s.parameters = std::move(params);
    return s;
}


struct WeldFrame {
    PartDocument doc{m::partRegistry()};
    void add(FeatureSpec s) {
        if (!doc.addFeature(std::move(s))) throw std::runtime_error("addFeature " + s.id);
    }
    WeldFrame() {
        if (!doc.setVariable("a", "1000").ok() || !doc.setVariable("b", "600").ok()) throw std::runtime_error("vars");
        add(sketch3dSpec("S3", rectangleData()));
        add(frameSpec("F", "S3", {{"joint", "butt"}}));
        add(node("EndCap", "C", "F", {{"members", "Pos1.1"}, {"end", "both"}}, {{"thickness", "5"}}));
        add(node("Weld", "W1", "C", {{"bodyA", "Pos1.1"}, {"bodyB", "Cap1"}, {"kind", "fillet"}, {"designation", "T1"}}, {{"leg", "4"}}));
        add(node("Weld", "W2", "W1", {{"bodyA", "Pos1.1"}, {"bodyB", "Cap2"}, {"kind", "fillet"}, {"designation", "T1"}}, {{"leg", "4"}}));
        doc.rebuild();
        for (const char* id : {"C", "W1", "W2"}) {
            auto n = doc.feature(id);
            if (!n || (n.value().state != m::FeatureState::Ok && n.value().state != m::FeatureState::Warning))
                throw std::runtime_error(std::string("feature failed: ") + id);
        }
    }
};

DrawingDocument makeDrawing(const ModelSnapshot& snap, bool welds) {
    DrawingDocument doc;
    doc.model().path = "frame.json";
    SheetDef s;
    s.id = "S1";
    s.scale = ScaleRatio{1, 10};
    ViewDef f;
    f.id = "F";
    f.welds = welds;
    ViewDef t;
    t.id = "T";
    t.kind = ViewKind::Projected;
    t.parent = "F";
    t.side = views::SheetSide::Below;
    t.welds = welds;
    s.views = {f, t};
    doc.sheets().push_back(s);
    (void)snap;
    return doc;
}

}  // namespace

TEST(DrawingWelds, ViewsCarryOneLeaderPerSeamWithTheLegAndExport) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    WeldFrame part;
    auto snap = snapshotPart(part.doc, {"РД.30.001", "Рама", "Сталь 20", 7850.0});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    ASSERT_EQ(snap.value().welds.size(), 2u);

    DrawingDocument doc = makeDrawing(snap.value(), true);
    doc.setFont(font);
    ViewCache cache(8, 1);
    auto rep = doc.update(snap.value(), cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const ComputedSheet& cs = doc.computedSheets()[0];
    ASSERT_EQ(cs.views.size(), 2u);
    for (const ComputedView& cv : cs.views) EXPECT_EQ(cv.welds.size(), 2u) << cv.id;

    auto sheets = doc.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const Drawing& d = sheets.value()[0];
    auto dxf = writeDxf(d);
    ASSERT_TRUE(dxf.ok()) << dxf.error().message;
    const auto file = dv2test::parseDxf(dxf.value());
    const auto* ents = file.section("ENTITIES");
    ASSERT_NE(ents, nullptr);
    int standardTexts = 0, legTexts = 0;
    for (const auto& e : *ents) {
        if (e.type != "TEXT") continue;
        const std::string t = dv2test::decodeDxfUnicode(e.first(1).value_or(""));
        if (t.find("5264") != std::string::npos) ++standardTexts;
        if (t.find('4') != std::string::npos && t.find("5264") == std::string::npos) ++legTexts;
    }
    EXPECT_EQ(standardTexts, 4);  // 2 seams x 2 views
    EXPECT_GE(legTexts, 4);       // the leg 4 stands beside the fillet sign

    PdfOptions po;
    po.font = font;
    auto pdf = writePdf(d, po);
    ASSERT_TRUE(pdf.ok()) << pdf.error().message;
    auto svg = writeSvg(d);
    ASSERT_TRUE(svg.ok()) << svg.error().message;
    EXPECT_NE(svg.value().find("5264"), std::string::npos);

    // Saving keeps the toggle and the marks come back after loading and updating.
    auto json = doc.toJson();
    ASSERT_TRUE(json.ok());
    auto loaded = DrawingDocument::fromJson(json.value());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_TRUE(loaded.value().sheets()[0].views[0].welds);
    EXPECT_EQ(loaded.value().toJson().value(), json.value());
    loaded.value().setFont(font);
    ASSERT_TRUE(loaded.value().update(snap.value(), cache).ok());
    EXPECT_EQ(loaded.value().computedSheets()[0].views[0].welds.size(), 2u);
}

TEST(DrawingWelds, ToggleOffDrawsNoMarks) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    WeldFrame part;
    auto snap = snapshotPart(part.doc, {"РД.30.001", "Рама", "Сталь 20", 7850.0});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    DrawingDocument doc = makeDrawing(snap.value(), false);
    doc.setFont(font);
    ViewCache cache(8, 1);
    ASSERT_TRUE(doc.update(snap.value(), cache).ok());
    for (const ComputedView& cv : doc.computedSheets()[0].views) EXPECT_TRUE(cv.welds.empty()) << cv.id;
    auto sheets = doc.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    auto svg = writeSvg(sheets.value()[0]);
    ASSERT_TRUE(svg.ok());
    EXPECT_EQ(svg.value().find("5264"), std::string::npos);
}
