// Free geometry of the sheet (format v10, W2-2; docs/drawing/SHEET_GEOMETRY.md): a line, a circle, an arc and a contour with a line type
// and a layer; free points or points bound to the model. Reference values are construction formulas:
//  - line (20, 30)-(80, 70): length sqrt(60^2 + 40^2) = sqrt(5200) = 72.111026;
//  - circle (150, 100) through (186, 148): radius sqrt(36^2 + 48^2) = 60;
//  - arc (100, 100) from (130, 100) toward (100, 140): radius 30, angles 0 and 90 degrees, sweep 90;
//  - arc (0, 0) from (0, 30) toward (30, 0): angles 90 and 0 degrees, counter-clockwise sweep (0 - 90) mod 360 = 270;
//  - contour (100, 50), (160, 50), (100, 130): sides 60, 80, 100 (3-4-5 x 20), perimeter 240, Gauss area 2400;
//  - flange (docs/modeling/REFERENCE_PARTS.md): 6 holes d = 10 on the circle R = BC/2 = 47.5 (first on the x axis), from above; the
//    holes at 0 and 120 degrees are a chord R sqrt(3) = 82.272413 apart (R = 50: 86.602540).

#include "test_drawing_document_support.hpp"

#include <bendcore/drawing_v2/export.hpp>

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>

using namespace ddtest;
using bendcore::modeling::ElementKind;
using annotations::AnchorKind;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kPt = 72.0 / 25.4;  // PDF points per mm

ShapePoint free(double x, double y) { return ShapePoint{std::nullopt, {x, y}}; }

SheetShapeItem shape(const std::string& id, SheetShapeKind kind, std::vector<ShapePoint> pts, LineType lt = LineType::SolidThin) {
    SheetShapeItem s;
    s.id = id;
    s.kind = kind;
    s.points = std::move(pts);
    s.lineType = lt;
    return s;
}

DrawingDocument oneView(const Vec3& toward, const Vec3& right, double scaleDen = 1) {
    DrawingDocument d;
    SheetDef sd;
    sd.id = "S1";
    sd.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    f.toward = toward;
    f.right = right;
    sd.scale = views::ScaleRatio{int(scaleDen), 1};
    sd.views = {f};
    d.sheets().push_back(std::move(sd));
    return d;
}

// The five free shapes of the table of the reference values, fixed on the sheet.
std::vector<SheetShapeItem> fiveShapes() {
    return {shape("SG1", SheetShapeKind::Line, {free(20, 30), free(80, 70)}),
            shape("SG2", SheetShapeKind::Circle, {free(150, 100), free(186, 148)}, LineType::Dashed),
            shape("SG3", SheetShapeKind::Arc, {free(100, 100), free(130, 100), free(100, 140)}, LineType::DashDotThin),
            shape("SG4", SheetShapeKind::Arc, {free(0, 0), free(0, 30), free(30, 0)}, LineType::DashDotDot),
            shape("SG5", SheetShapeKind::Polyline, {free(100, 50), free(160, 50), free(100, 130)}, LineType::SolidThick)};
}

double shoelace(const std::vector<Point2>& p) {
    double s = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Point2& a = p[i];
        const Point2& b = p[(i + 1) % p.size()];
        s += a.x * b.y - b.x * a.y;
    }
    return s / 2;
}

double dist(Point2 a, Point2 b) { return std::hypot(b.x - a.x, b.y - a.y); }

annotations::Anchor holeCentre(const ModelSnapshot& m, double deg, double z = 12, double r = 5, double R = 47.5) {
    const double a = deg * kPi / 180;
    return anchorOn(m, ElementKind::Edge, circleEdge(m, {R * std::cos(a), R * std::sin(a), z}, r), AnchorKind::Center);
}

ShapePoint bound(const annotations::Anchor& a, double dx = 0, double dy = 0) { return ShapePoint{a, {dx, dy}}; }

ModelSnapshot flangeSnapshot(bendcore::modeling::PartDocument& part) {
    return snapshotPart(part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
}

// The entities of the layer GEOMETRY of the rendered sheet.
std::vector<Entity> geometryOf(const Drawing& d) {
    std::vector<Entity> out;
    for (const Entity& e : d.entities())
        if (e.layer == "GEOMETRY") out.push_back(e);
    return out;
}

std::string num4(double v) {  // the PDF number format: four decimals, trailing zeros removed
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.4f", v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

}  // namespace

// The reference values of the free shapes are found in the computed sheet, on the drawing, and after a round trip of the file.
TEST(DrawingDocumentSheetShapes, FreeShapesMatchTheConstructionFormulas) {
    auto part = makeBracket();
    const ModelSnapshot m = snapshotPart(*part, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
    for (const SheetShapeItem& s : fiveShapes()) d.sheets()[0].sheetShapes.push_back(s);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_TRUE(rep.value().dangling.empty());
    const auto& res = d.computedSheets().at(0).sheetShapes;
    ASSERT_EQ(res.size(), 5u);
    for (const auto& r : res) ASSERT_TRUE(r.has_value());
    EXPECT_NEAR(dist((*res[0])[0], (*res[0])[1]), std::sqrt(5200.0), 1e-9);
    EXPECT_NEAR(std::sqrt(5200.0), 72.111026, 1e-6);
    EXPECT_NEAR(dist((*res[1])[0], (*res[1])[1]), 60.0, 1e-9);
    const auto& poly = *res[4];
    EXPECT_NEAR(dist(poly[0], poly[1]), 60.0, 1e-9);
    EXPECT_NEAR(dist(poly[1], poly[2]), 100.0, 1e-9);
    EXPECT_NEAR(dist(poly[2], poly[0]), 80.0, 1e-9);

    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    d.setFont(font);
    d.sheets()[0].sheetShapes[4].closed = true;
    ASSERT_TRUE(d.update(m, cache).ok());
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const std::vector<Entity> ge = geometryOf(sheets.value()[0]);
    ASSERT_EQ(ge.size(), 5u);
    const auto* line = std::get_if<LineSeg>(&ge[0].geometry);
    ASSERT_NE(line, nullptr);
    EXPECT_NEAR(line->a.x, 20, 1e-9);
    EXPECT_NEAR(line->b.y, 70, 1e-9);
    EXPECT_EQ(ge[0].lineType, LineType::SolidThin);
    const auto* circle = std::get_if<Circle>(&ge[1].geometry);
    ASSERT_NE(circle, nullptr);
    EXPECT_NEAR(circle->center.x, 150, 1e-9);
    EXPECT_NEAR(circle->radius, 60.0, 1e-9);
    EXPECT_EQ(ge[1].lineType, LineType::Dashed);
    const auto* arc = std::get_if<Arc>(&ge[2].geometry);
    ASSERT_NE(arc, nullptr);
    EXPECT_NEAR(arc->radius, 30.0, 1e-9);  // the distance 40 to the end direction does not change the radius
    EXPECT_NEAR(arc->startDeg, 0.0, 1e-9);
    EXPECT_NEAR(arc->endDeg, 90.0, 1e-9);
    const auto* wrap = std::get_if<Arc>(&ge[3].geometry);
    ASSERT_NE(wrap, nullptr);
    EXPECT_NEAR(wrap->startDeg, 90.0, 1e-9);
    EXPECT_NEAR(wrap->endDeg, 0.0, 1e-9);
    double sweep = std::fmod(wrap->endDeg - wrap->startDeg, 360.0);
    if (sweep < 0) sweep += 360;
    EXPECT_NEAR(sweep, 270.0, 1e-9);
    const auto* contour = std::get_if<Polyline>(&ge[4].geometry);
    ASSERT_NE(contour, nullptr);
    EXPECT_TRUE(contour->closed);
    EXPECT_NEAR(std::abs(shoelace(contour->points)), 2400.0, 1e-9);
    EXPECT_EQ(ge[4].lineType, LineType::SolidThick);
    // The layer is created by the output with the colour ACI 5.
    const Layer* layer = sheets.value()[0].findLayer("GEOMETRY");
    ASSERT_NE(layer, nullptr);
    EXPECT_EQ(layer->aciColor, 5);
}

TEST(DrawingDocumentSheetShapes, ValidateRejectsEachBrokenShape) {
    auto base = [&]() {
        DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
        for (const SheetShapeItem& s : fiveShapes()) d.sheets()[0].sheetShapes.push_back(s);
        return d;
    };
    ASSERT_TRUE(base().validate().ok());
    struct Case {
        const char* what;
        const char* expect;
        std::function<void(SheetDef&)> mutate;
    };
    const std::vector<Case> cases = {
        {"empty id", "duplicate annotation id", [](SheetDef& s) { s.sheetShapes[0].id = ""; }},
        {"duplicate id", "duplicate annotation id 'SG1'", [](SheetDef& s) { s.sheetShapes[1].id = "SG1"; }},
        {"unknown view", "unknown view 'X'", [](SheetDef& s) { s.sheetShapes[0].view = "X"; }},
        {"line with three points", "wrong number of points", [](SheetDef& s) { s.sheetShapes[0].points.push_back(free(1, 1)); }},
        {"circle with one point", "wrong number of points", [](SheetDef& s) { s.sheetShapes[1].points.pop_back(); }},
        {"arc with two points", "wrong number of points", [](SheetDef& s) { s.sheetShapes[2].points.pop_back(); }},
        {"polyline with one point", "wrong number of points", [](SheetDef& s) { s.sheetShapes[4].points.resize(1); }},
        {"closed polyline with two points", "wrong number of points", [](SheetDef& s) { s.sheetShapes[4].points.resize(2); s.sheetShapes[4].closed = true; }},
        {"closed line", "only a polyline can be closed", [](SheetDef& s) { s.sheetShapes[0].closed = true; }},
        {"zero length", "zero length", [](SheetDef& s) { s.sheetShapes[0].points[1] = s.sheetShapes[0].points[0]; }},
        {"zero radius circle", "zero radius", [](SheetDef& s) { s.sheetShapes[1].points[1] = s.sheetShapes[1].points[0]; }},
        {"zero radius arc", "zero radius", [](SheetDef& s) { s.sheetShapes[2].points[1] = s.sheetShapes[2].points[0]; }},
        {"arc end at the centre", "coincides with the centre", [](SheetDef& s) { s.sheetShapes[2].points[2] = s.sheetShapes[2].points[0]; }},
        {"arc of zero sweep", "zero sweep", [](SheetDef& s) { s.sheetShapes[2].points[2] = free(200, 100); }},
        {"not finite", "is not finite", [](SheetDef& s) { s.sheetShapes[0].points[0].at.x = std::nan(""); }},
        {"infinite", "is not finite", [](SheetDef& s) { s.sheetShapes[4].points[1].at.y = INFINITY; }},
        {"open line type", "line type", [](SheetDef& s) { s.sheetShapes[0].lineType = LineType::Open; }},
        {"wavy line type", "line type", [](SheetDef& s) { s.sheetShapes[0].lineType = LineType::SolidWavy; }},
        {"zigzag line type", "line type", [](SheetDef& s) { s.sheetShapes[0].lineType = LineType::SolidThinZigzag; }},
        {"layer with a space", "layer name", [](SheetDef& s) { s.sheetShapes[0].layer = "MY LAYER"; }},
        {"layer too long", "layer name", [](SheetDef& s) { s.sheetShapes[0].layer = std::string(32, 'A'); }},
        {"bound point without a view", "needs a view",
         [](SheetDef& s) {
             annotations::Anchor a;
             a.kind = AnchorKind::Center;
             a.ref.kind = annotations::RefKind::Edge;
             a.ref.persistent.name = "E1";
             a.ref.persistent.kind = ElementKind::Edge;
             s.sheetShapes[0].points[0].anchor = a;
         }},
        {"section anchor", "vertex, an end of an edge or a centre",
         [](SheetDef& s) {
             annotations::Anchor a;
             a.kind = AnchorKind::Section;
             a.ref.kind = annotations::RefKind::Face;
             a.ref.persistent.name = "F1";
             a.ref.persistent.kind = ElementKind::Face;
             s.sheetShapes[0].view = "F";
             s.sheetShapes[0].points[0].anchor = a;
         }},
    };
    for (const Case& c : cases) {
        DrawingDocument d = base();
        c.mutate(d.sheets()[0]);
        auto st = d.validate();
        ASSERT_FALSE(st.ok()) << c.what;
        EXPECT_NE(st.error().message.find(c.expect), std::string::npos) << c.what << ": " << st.error().message;
    }
    // The line types that are a stamp on a path and the layer names are accepted.
    for (LineType t : {LineType::SolidThick, LineType::SolidThin, LineType::Dashed, LineType::DashDotThin, LineType::DashDotThick,
                       LineType::DashDotDot}) {
        DrawingDocument d = base();
        d.sheets()[0].sheetShapes[0].lineType = t;
        d.sheets()[0].sheetShapes[0].layer = "My_layer-1";
        EXPECT_TRUE(d.validate().ok()) << d.validate().error().message;
    }
}

TEST(DrawingDocumentSheetShapes, FormatRoundTripAndOlderFilesRefuseTheKey) {
    EXPECT_GE(DrawingDocument::kFormatVersion, DrawingDocument::kFmtSheetShapes);
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
    const std::string plain = d.toJson().value();
    EXPECT_EQ(plain.find("sheetShapes"), std::string::npos);  // no shapes, no key
    for (SheetShapeItem s : fiveShapes()) {
        if (s.id == "SG1") s.layer = "MY_GEOM";
        d.sheets()[0].sheetShapes.push_back(s);
    }
    d.sheets()[0].sheetShapes[4].closed = true;
    SheetShapeItem onView = shape("SG6", SheetShapeKind::Line, {free(1, 2), free(5, 7)});
    onView.view = "F";
    d.sheets()[0].sheetShapes.push_back(onView);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    const std::string text = d.toJson().value();
    auto j = nlohmann::json::parse(text);
    EXPECT_EQ(j["version"], DrawingDocument::kFormatVersion);
    const auto& items = j["sheets"][0]["sheetShapes"];
    ASSERT_EQ(items.size(), 6u);
    EXPECT_EQ(items[0]["layer"], "MY_GEOM");
    EXPECT_FALSE(items[1].contains("layer"));     // written only when set
    EXPECT_FALSE(items[0].contains("closed"));    // only a polyline has it
    EXPECT_TRUE(items[4]["closed"].get<bool>());
    EXPECT_EQ(items[1]["lineType"], "dashed");    // always written, by name
    EXPECT_EQ(items[0]["lineType"], "solidThin");
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().toJson().value(), text);
    const auto& s = back.value().sheets()[0].sheetShapes;
    ASSERT_EQ(s.size(), 6u);
    EXPECT_EQ(s[2].kind, SheetShapeKind::Arc);
    EXPECT_EQ(s[4].lineType, LineType::SolidThick);
    EXPECT_EQ(s[5].view, "F");
    // The file of the previous version refuses the key and names the version.
    j["version"] = DrawingDocument::kFmtSheetShapes - 1;
    auto refused = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("format version " + std::to_string(DrawingDocument::kFmtSheetShapes)), std::string::npos)
        << refused.error().message;
    // A file from the future is refused.
    auto future = nlohmann::json::parse(text);
    future["version"] = DrawingDocument::kFormatVersion + 1;
    EXPECT_FALSE(DrawingDocument::fromJson(future.dump()).ok());
    // A broken file: an unknown kind, a missing line type, points that are not an array.
    for (const char* key : {"kind", "lineType", "points"}) {
        auto broken = nlohmann::json::parse(text);
        if (std::string(key) == "kind") broken["sheets"][0]["sheetShapes"][0]["kind"] = "spline";
        else if (std::string(key) == "points") broken["sheets"][0]["sheetShapes"][0]["points"] = 3;
        else broken["sheets"][0]["sheetShapes"][0].erase(key);
        EXPECT_FALSE(DrawingDocument::fromJson(broken.dump()).ok()) << key;
    }
    // Undo brings the erased shapes back, redo erases them again.
    DrawingHistory history;
    history.record(captureEditState(d), "erase shapes");
    d.sheets()[0].sheetShapes.clear();
    ASSERT_EQ(d.toJson().value(), plain);
    ASSERT_TRUE(history.undo(d).ok());
    EXPECT_EQ(d.toJson().value(), text);
    ASSERT_TRUE(history.redo(d).ok());
    EXPECT_EQ(d.toJson().value(), plain);
}

TEST(DrawingDocumentSheetShapes, BoundShapesFollowTheModelAndGoDanglingWithAReason) {
    auto part = makeFlange();
    ModelSnapshot m = flangeSnapshot(*part);
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
    SheetDef& s = d.sheets()[0];
    SheetShapeItem chord = shape("SG1", SheetShapeKind::Line, {bound(holeCentre(m, 0)), bound(holeCentre(m, 120))});
    chord.view = "F";
    SheetShapeItem ring = shape("SG2", SheetShapeKind::Circle, {bound(holeCentre(m, 0)), bound(holeCentre(m, 0), 8, 0)});
    ring.view = "F";
    SheetShapeItem arc = shape("SG3", SheetShapeKind::Arc, {bound(holeCentre(m, 0)), bound(holeCentre(m, 0), 5, 0), bound(holeCentre(m, 0), 0, 5)});
    arc.view = "F";
    SheetShapeItem freeOne = shape("SG4", SheetShapeKind::Line, {free(10, 10), free(30, 10)});
    // A free shape between two bound ones: the indices of the result stay the indices of the definition.
    s.sheetShapes = {chord, freeOne, ring, arc};
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    ASSERT_TRUE(rep.value().dangling.empty()) << rep.value().dangling.front();
    const double scale = d.computedSheets().at(0).views.at(0).sheetView.scale;
    const auto& res = d.computedSheets().at(0).sheetShapes;
    ASSERT_EQ(res.size(), 4u);
    for (const auto& r : res) ASSERT_TRUE(r.has_value());
    const double R = 47.5;
    EXPECT_NEAR(dist((*res[0])[0], (*res[0])[1]), R * std::sqrt(3.0) * scale, 1e-6);
    EXPECT_NEAR(R * std::sqrt(3.0), 82.272413, 1e-6);
    EXPECT_NEAR(dist((*res[2])[0], (*res[2])[1]), 8.0 * scale, 1e-6);  // concentric with the hole d = 10: radius 8 mm of the model
    EXPECT_NEAR(dist((*res[3])[0], (*res[3])[1]), 5.0 * scale, 1e-6);  // the radius of the hole itself
    // The chord of the model: the view scale divides out.
    EXPECT_NEAR(dist((*res[0])[0], (*res[0])[1]) / scale, 82.272413, 1e-6);
    // BC 95 -> 100: R = 50, the chord 86.602540, the radius of the circle stays 8.
    setVariable(*part, "BC", 100);
    ASSERT_TRUE(part->rebuild().failed.empty());
    m = flangeSnapshot(*part);
    rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_TRUE(rep.value().dangling.empty());
    const double scale2 = d.computedSheets().at(0).views.at(0).sheetView.scale;
    const auto& res2 = d.computedSheets().at(0).sheetShapes;
    ASSERT_TRUE(res2[0] && res2[2]);
    EXPECT_NEAR(dist((*res2[0])[0], (*res2[0])[1]) / scale2, 86.602540, 1e-6);
    EXPECT_NEAR(dist((*res2[2])[0], (*res2[2])[1]) / scale2, 8.0, 1e-6);
    // The end of the chord: the centre of the hole at 0 degrees is (50, 0) in the view, (-25, 43.301270) at 120 degrees.
    const Point2 p0 = (*res2[0])[0], p1 = (*res2[0])[1];
    EXPECT_NEAR((p1.x - p0.x) / scale2, -75.0, 1e-6);
    EXPECT_NEAR((p1.y - p0.y) / scale2, 43.301270, 1e-6);
    // The model without the holes: the bound shapes go dangling with a reason, the free one stays.
    auto bracket = makeBracket();
    const ModelSnapshot other = snapshotPart(*bracket, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    rep = d.update(other, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const auto& res3 = d.computedSheets().at(0).sheetShapes;
    ASSERT_EQ(res3.size(), 4u);
    EXPECT_FALSE(res3[0].has_value());
    EXPECT_TRUE(res3[1].has_value());
    EXPECT_FALSE(res3[2].has_value());
    EXPECT_FALSE(res3[3].has_value());
    EXPECT_EQ(rep.value().dangling.size(), 3u);
    for (const std::string& line : rep.value().dangling) {
        EXPECT_EQ(line.rfind("S1/SG", 0), 0u) << line;
        EXPECT_GT(line.size(), std::string("S1/SG1: ").size()) << line;  // a reason follows the tag
    }
}

TEST(DrawingDocumentSheetShapes, ShapeOfAViewFollowsTheScaleOfTheSheet) {
    auto part = makeFlange();
    const ModelSnapshot m = flangeSnapshot(*part);
    SheetShapeItem ring = shape("SG1", SheetShapeKind::Circle, {bound(holeCentre(m, 0)), bound(holeCentre(m, 0), 8, 0)});
    ring.view = "F";
    SheetShapeItem freeRing = shape("SG2", SheetShapeKind::Circle, {free(0, 0), free(8, 0)});
    freeRing.view = "F";  // mm of the model in the view plane
    for (int den : {1, 2}) {
        DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0}, den);  // den = 2 is the scale 2:1
        d.sheets()[0].sheetShapes = {ring, freeRing};
        views::ViewCache cache;
        auto rep = d.update(m, cache);
        ASSERT_TRUE(rep.ok()) << rep.error().message;
        const double scale = d.computedSheets().at(0).views.at(0).sheetView.scale;
        EXPECT_NEAR(scale, den, 1e-9);
        const auto& res = d.computedSheets().at(0).sheetShapes;
        ASSERT_TRUE(res[0] && res[1]);
        EXPECT_NEAR(dist((*res[0])[0], (*res[0])[1]), 8.0 * den, 1e-6);  // on the sheet 8 mm at 1:1 and 16 mm at 2:1
        EXPECT_NEAR(dist((*res[1])[0], (*res[1])[1]), 8.0 * den, 1e-6);
    }
}

// What a binding to the model gives on an axonometric view: a point that cannot be found is dangling with a reason, never a wrong point.
TEST(DrawingDocumentSheetShapes, BindingOnAnAxonometricView) {
    auto part = makeFlange();
    const ModelSnapshot m = flangeSnapshot(*part);
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
    ViewDef axo;
    axo.id = "A";
    axo.kind = ViewKind::Axonometric;
    axo.parent = "F";
    axo.scale = views::ScaleRatio{1, 1};
    d.sheets()[0].views.push_back(axo);
    SheetShapeItem onBase = shape("SG1", SheetShapeKind::Line, {bound(holeCentre(m, 0)), bound(holeCentre(m, 120))});
    onBase.view = "F";
    SheetShapeItem onAxo = onBase;
    onAxo.id = "SG2";
    onAxo.view = "A";
    d.sheets()[0].sheetShapes = {onBase, onAxo};
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const auto& res = d.computedSheets().at(0).sheetShapes;
    ASSERT_EQ(res.size(), 2u);
    ASSERT_TRUE(res[0].has_value());
    // The centre of a circle is not a point of an axonometric picture (the circle is an ellipse there): the shape is dangling with the
    // reason of the binding, never a wrong point; the same shape on the plane view is drawn (step 0 of W2-2).
    EXPECT_FALSE(res[1].has_value());
    ASSERT_EQ(rep.value().dangling.size(), 1u);
    EXPECT_EQ(rep.value().dangling[0].rfind("S1/SG2: ", 0), 0u) << rep.value().dangling[0];
    EXPECT_NE(rep.value().dangling[0].find("not seen in true shape"), std::string::npos) << rep.value().dangling[0];
    // A free shape on the axonometric view is a shape in the plane of that view: it is drawn.
    SheetShapeItem freeOnAxo = shape("SG3", SheetShapeKind::Line, {free(0, 0), free(10, 0)});
    freeOnAxo.view = "A";
    d.sheets()[0].sheetShapes.push_back(freeOnAxo);
    ASSERT_TRUE(d.update(m, cache).ok());
    const auto& res2 = d.computedSheets().at(0).sheetShapes;
    ASSERT_EQ(res2.size(), 3u);
    ASSERT_TRUE(res2[2].has_value());
    EXPECT_NEAR(dist((*res2[2])[0], (*res2[2])[1]), 10.0 * d.computedSheets().at(0).views.at(1).sheetView.scale, 1e-9);
}

// Output: the free shapes in DXF (an independent parser of the group codes and ezdxf), PDF (the operators of the path) and SVG.
TEST(DrawingDocumentSheetShapes, ExportToDxfPdfAndSvgCarriesTheShapes) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = makeBracket();
    const ModelSnapshot m = snapshotPart(*part, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
    d.setFont(font);
    for (SheetShapeItem s : fiveShapes()) {
        if (s.id == "SG5") s.closed = true;
        d.sheets()[0].sheetShapes.push_back(s);
    }
    views::ViewCache cache;
    ASSERT_TRUE(d.update(m, cache).ok());
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const Drawing& drawing = sheets.value()[0];

    // --- DXF ---
    auto dxf = writeDxf(drawing);
    ASSERT_TRUE(dxf.ok()) << dxf.error().message;
    const std::string dxfPath = dv2test::outPath("sheet_shapes.dxf");
    ASSERT_TRUE(saveToFile(dxfPath, dxf.value()).ok());
    const dv2test::DxfFile file = dv2test::parseDxf(dxf.value());
    const auto* ents = file.section("ENTITIES");
    ASSERT_NE(ents, nullptr);
    std::vector<const dv2test::DxfObject*> mine;
    for (const auto& o : *ents)
        if (o.first(8) && *o.first(8) == "GEOMETRY") mine.push_back(&o);
    ASSERT_EQ(mine.size(), 5u);
    EXPECT_EQ(mine[0]->type, "LINE");
    EXPECT_NEAR(mine[0]->real(10), 20, 1e-6);
    EXPECT_NEAR(mine[0]->real(20), 30, 1e-6);
    EXPECT_NEAR(mine[0]->real(11), 80, 1e-6);
    EXPECT_NEAR(mine[0]->real(21), 70, 1e-6);
    EXPECT_EQ(mine[0]->type == "LINE" ? *mine[0]->first(6) : "", "Continuous");
    EXPECT_EQ(mine[1]->type, "CIRCLE");
    EXPECT_NEAR(mine[1]->real(40), 60.0, 1e-6);
    EXPECT_EQ(*mine[1]->first(6), "GOST_DASHED");
    EXPECT_EQ(mine[2]->type, "ARC");
    EXPECT_NEAR(mine[2]->real(40), 30.0, 1e-6);
    EXPECT_NEAR(mine[2]->real(50), 0.0, 1e-6);
    EXPECT_NEAR(mine[2]->real(51), 90.0, 1e-6);
    EXPECT_EQ(*mine[2]->first(6), "GOST_DASHDOT_THIN");
    EXPECT_EQ(mine[3]->type, "ARC");
    EXPECT_NEAR(mine[3]->real(50), 90.0, 1e-6);
    EXPECT_NEAR(mine[3]->real(51), 0.0, 1e-6);
    EXPECT_EQ(*mine[3]->first(6), "GOST_DASHDOTDOT");
    EXPECT_EQ(mine[4]->type, "LWPOLYLINE");
    EXPECT_EQ(*mine[4]->first(90), "3");
    EXPECT_EQ(std::stoi(*mine[4]->first(70)) & 1, 1);  // closed
    std::vector<Point2> verts;
    const auto xs = mine[4]->all(10), ys = mine[4]->all(20);
    ASSERT_EQ(xs.size(), 3u);
    for (std::size_t i = 0; i < 3; ++i) verts.push_back({std::stod(xs[i]), std::stod(ys[i])});
    EXPECT_NEAR(std::abs(shoelace(verts)), 2400.0, 1e-6);
    // The thickness of an entity is the width of its line type, not a literal.
    EXPECT_NEAR(std::stod(*mine[4]->first(370)), drawing.lineWidth(LineType::SolidThick) * 100.0, 1e-6);
    EXPECT_NEAR(std::stod(*mine[0]->first(370)), drawing.lineWidth(LineType::SolidThin) * 100.0, 1e-6);
    // The layer GEOMETRY of the table of layers.
    bool layerFound = false;
    for (const auto& o : *file.section("TABLES"))
        if (o.type == "LAYER" && o.first(2) && *o.first(2) == "GEOMETRY") {
            layerFound = true;
            EXPECT_EQ(*o.first(62), "5");
        }
    EXPECT_TRUE(layerFound);
    if (const char* py = std::getenv("BENDCORE_PYTHON_EZDXF")) {
        const std::string script =
            "import sys, ezdxf\n"
            "doc = ezdxf.readfile(sys.argv[1])\n"
            "print('errors', len(doc.audit().errors))\n"
            "for e in doc.modelspace():\n"
            "    if e.dxf.layer != 'GEOMETRY': continue\n"
            "    t = e.dxftype()\n"
            "    if t == 'LINE': print('LINE', e.dxf.start.x, e.dxf.start.y, e.dxf.end.x, e.dxf.end.y, e.dxf.linetype)\n"
            "    elif t == 'CIRCLE': print('CIRCLE', e.dxf.center.x, e.dxf.center.y, e.dxf.radius, e.dxf.linetype)\n"
            "    elif t == 'ARC': print('ARC', e.dxf.center.x, e.dxf.center.y, e.dxf.radius, e.dxf.start_angle, e.dxf.end_angle, e.dxf.linetype)\n"
            "    elif t == 'LWPOLYLINE': print('LWPOLYLINE', len(e), int(e.closed), abs(sum(a[0]*b[1]-b[0]*a[1] for a, b in zip(e.get_points('xy'), list(e.get_points('xy'))[1:] + list(e.get_points('xy'))[:1])))/2)\n";
        ASSERT_TRUE(saveToFile(dv2test::outPath("sheet_shapes_ezdxf.py"), script).ok());
        int code = 0;
        const std::string out =
            dv2test::runCommand(std::string(py) + " " + dv2test::outPath("sheet_shapes_ezdxf.py") + " " + dxfPath, &code);
        ASSERT_EQ(code, 0) << out;
        EXPECT_NE(out.find("errors 0"), std::string::npos) << out;
        EXPECT_NE(out.find("LINE 20.0 30.0 80.0 70.0 Continuous"), std::string::npos) << out;
        EXPECT_NE(out.find("CIRCLE 150.0 100.0 60.0 GOST_DASHED"), std::string::npos) << out;
        EXPECT_NE(out.find("ARC 100.0 100.0 30.0 0.0 90.0 GOST_DASHDOT_THIN"), std::string::npos) << out;
        EXPECT_NE(out.find("ARC 0.0 0.0 30.0 90.0 0.0 GOST_DASHDOTDOT"), std::string::npos) << out;
        EXPECT_NE(out.find("LWPOLYLINE 3 1 2400.0"), std::string::npos) << out;
    }

    // --- PDF: the operators of the path, 72/25.4 points per mm, the y axis up ---
    auto pdf = writePdf(drawing, PdfOptions{});
    ASSERT_TRUE(pdf.ok()) << pdf.error().message;
    ASSERT_TRUE(saveToFile(dv2test::outPath("sheet_shapes.pdf"), pdf.value()).ok());
    const dv2test::PdfFile pf = dv2test::parsePdf(pdf.value());
    std::string content;
    for (const auto& o : pf.objects)
        if (o.stream.find(" m ") != std::string::npos) content += o.stream;
    const std::string lineOps = num4(20 * kPt) + " " + num4(30 * kPt) + " m " + num4(80 * kPt) + " " + num4(70 * kPt) + " l S";
    EXPECT_NE(content.find(lineOps), std::string::npos) << lineOps;
    EXPECT_NEAR(20 * kPt, 56.692913, 1e-6);
    EXPECT_NEAR(70 * kPt, 198.425197, 1e-6);
    // The circle of radius 60 mm around (150, 100): starts at (210, 100), four Bezier segments that end there.
    EXPECT_NE(content.find(num4(210 * kPt) + " " + num4(100 * kPt) + " m"), std::string::npos);
    // The closed contour: the three vertices and the close operator h.
    const std::string contourOps = num4(100 * kPt) + " " + num4(50 * kPt) + " m\n" + num4(160 * kPt) + " " + num4(50 * kPt) + " l\n" +
                                   num4(100 * kPt) + " " + num4(130 * kPt) + " l\nh S";
    EXPECT_NE(content.find(contourOps), std::string::npos) << contourOps;

    // --- SVG: the y axis down (H - y), the layer group, the line type name ---
    auto svg = writeSvg(drawing, SvgOptions{});
    ASSERT_TRUE(svg.ok()) << svg.error().message;
    ASSERT_TRUE(saveToFile(dv2test::outPath("sheet_shapes.svg"), svg.value()).ok());
    const double H = 297.0;
    auto n = [](double v) {  // the writer's number format: up to six decimals, trailing zeros removed
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.6f", v);
        std::string s = buf;
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
        return s;
    };
    EXPECT_NE(svg.value().find("<g id=\"layer-GEOMETRY\">"), std::string::npos);
    EXPECT_NE(svg.value().find("<line x1=\"20\" y1=\"" + n(H - 30) + "\" x2=\"80\" y2=\"" + n(H - 70) + "\""), std::string::npos);
    EXPECT_NE(svg.value().find("<circle cx=\"150\" cy=\"" + n(H - 100) + "\" r=\"60\""), std::string::npos);
    EXPECT_NE(svg.value().find("data-linetype=\"GOST_DASHED\""), std::string::npos);
    EXPECT_NE(svg.value().find("<polygon points=\"100," + n(H - 50) + " 160," + n(H - 50) + " 100," + n(H - 130) + "\""), std::string::npos);

    // --- A layer that is off or not printable: no shape in PDF and SVG, the layer is frozen in DXF ---
    Drawing off = drawing;
    Layer layer = *off.findLayer("GEOMETRY");
    layer.visible = false;
    ASSERT_TRUE(off.setLayer(layer).ok());
    auto svgOff = writeSvg(off, SvgOptions{});
    ASSERT_TRUE(svgOff.ok());
    EXPECT_EQ(svgOff.value().find("layer-GEOMETRY"), std::string::npos);
    auto pdfOff = writePdf(off, PdfOptions{});
    ASSERT_TRUE(pdfOff.ok());
    std::string contentOff;
    for (const auto& o : dv2test::parsePdf(pdfOff.value()).objects)
        if (o.stream.find(" m ") != std::string::npos) contentOff += o.stream;
    EXPECT_EQ(contentOff.find(lineOps), std::string::npos);
    EXPECT_EQ(contentOff.find(contourOps), std::string::npos);
    auto dxfOff = writeDxf(off);
    ASSERT_TRUE(dxfOff.ok());
    const dv2test::DxfFile fileOff = dv2test::parseDxf(dxfOff.value());
    for (const auto& o : *fileOff.section("TABLES"))
        if (o.type == "LAYER" && o.first(2) && *o.first(2) == "GEOMETRY") EXPECT_EQ(std::stoi(*o.first(70)) & 1, 1);  // frozen
}

TEST(DrawingDocumentSheetShapes, LayerOfTheShapeIsUsedAndCreated) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = makeBracket();
    const ModelSnapshot m = snapshotPart(*part, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
    d.setFont(font);
    SheetShapeItem a = shape("SG1", SheetShapeKind::Line, {free(10, 10), free(50, 10)});
    a.layer = "NOTES";
    SheetShapeItem b = shape("SG2", SheetShapeKind::Line, {free(10, 20), free(50, 20)});
    d.sheets()[0].sheetShapes = {a, b};
    views::ViewCache cache;
    ASSERT_TRUE(d.update(m, cache).ok());
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const Drawing& drawing = sheets.value()[0];
    ASSERT_NE(drawing.findLayer("NOTES"), nullptr);
    ASSERT_NE(drawing.findLayer("GEOMETRY"), nullptr);
    int onNotes = 0, onGeometry = 0;
    for (const Entity& e : drawing.entities()) {
        onNotes += e.layer == "NOTES";
        onGeometry += e.layer == "GEOMETRY";
    }
    EXPECT_EQ(onNotes, 1);
    EXPECT_EQ(onGeometry, 1);
}
