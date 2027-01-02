// Broken and cropped views in the drawing document (format v11, W2-3; docs/drawing/VIEWS.md, "Breaks" and "Cropped view").
// Reference values are construction formulas, for the break [30, 70] of a part 100 long at 1:1 with the gap 5 mm:
//  - the picture is 100 - 40 + 5 = 65 long; a dimension over the break reads 100 and its extension lines are 65 apart;
//  - a point at x = 80 is drawn at 80 - 40 + 5 = 45;
//  - the longitudinal section of a tube 30 / 20 has the hatched area 2 * 5 * (100 - 40) = 600 mm2 of the sheet, 1000 without break.

#include "test_drawing_document_support.hpp"

#include "../modeling/modeling_document_test_util.hpp"

#include <bendcore/drawing_v2/export.hpp>

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

using namespace ddtest;
using bendcore::modeling::ElementKind;
using bendcore::modeling::PartDocument;
using annotations::AnchorKind;
using annotations::DimensionType;

namespace {

std::unique_ptr<PartDocument> sketchPart(const std::string& plane, bendcore::modeling::SketchData sketch, bool revolve) {
    using namespace bendcore::modeling;
    using namespace bendcore::modeling::testutil;
    auto doc = std::make_unique<PartDocument>(partRegistry());
    FeatureSpec s;
    s.type = "Sketch";
    s.id = "P";
    s.options = {{"plane", plane}};
    s.sketch = std::move(sketch);
    add(*doc, s);
    FeatureSpec body;
    body.id = "Body";
    body.links = {{"sketch", "P"}};
    if (revolve) {
        body.type = "Revolve";
        body.options = {{"axis", "X"}};
    } else {
        body.type = "Extrude";
        body.parameters = {{"distance", "5"}};
    }
    add(*doc, body);
    const RebuildReport rep = doc->rebuild();
    EXPECT_TRUE(rep.failed.empty());
    return doc;
}

// Plate 100 x 40 x 5 in the XZ plane with holes d6 at x = 20, 50, 80.
std::unique_ptr<PartDocument> plate() {
    bendcore::modeling::SketchBuilder b;
    b.fixedPolygon({{"0", "0"}, {"100", "0"}, {"100", "40"}, {"0", "40"}});
    for (const char* x : {"20", "50", "80"}) b.fixedCircle(x, "20", "3");
    return sketchPart("XZ", b.build(), false);
}

// Tube 30 / 20 x 100 along X.
std::unique_ptr<PartDocument> tube() {
    bendcore::modeling::SketchBuilder b;
    b.fixedPolygon({{"0", "10"}, {"100", "10"}, {"100", "15"}, {"0", "15"}});
    return sketchPart("XZ", b.build(), true);
}

ViewDef view(const std::string& id, ViewKind kind) {
    ViewDef v;
    v.id = id;
    v.kind = kind;
    return v;
}

DrawingDocument front(std::vector<views::ViewBreak> breaks) {
    DrawingDocument d;
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A3, 1, Orientation::Landscape};
    s.scale = views::ScaleRatio{1, 1};
    ViewDef f = view("F", ViewKind::Base);
    f.breaks = std::move(breaks);
    s.views = {f};
    d.sheets().push_back(std::move(s));
    return d;
}

views::ViewBreak cutX(double from, double to) {
    return views::ViewBreak{views::BreakAxis::X, from, to, views::ViewBreakStyle::Wavy, std::nullopt};
}

ModelSnapshot snap(PartDocument& p) { return snapshotPart(p, {"РД.23", "Деталь", "Сталь 20", 7850}).value(); }

annotations::Anchor corner(const ModelSnapshot& m, double x) {
    return anchorOn(m, ElementKind::Vertex, vertexAt(m, {x, -5, 0}), AnchorKind::Point);
}
annotations::Anchor hole(const ModelSnapshot& m, double x) {
    return anchorOn(m, ElementKind::Edge, circleEdge(m, {x, -5, 20}, 3), AnchorKind::Center);
}

// Area of a hatch entity: loops by the even-odd rule.
double hatchArea(const Drawing& d) {
    double total = 0;
    for (const Entity& e : d.entities()) {
        const auto* h = std::get_if<Hatch>(&e.geometry);
        if (!h) continue;
        for (std::size_t i = 0; i < h->loops.size(); ++i) {
            const auto& l = h->loops[i];
            double a = 0;
            for (std::size_t k = 0; k < l.size(); ++k) {
                const Point2 p = l[k], q = l[(k + 1) % l.size()];
                a += p.x * q.y - q.x * p.y;
            }
            int depth = 0;
            for (std::size_t j = 0; j < h->loops.size(); ++j) {
                if (j == i) continue;
                const auto& o = h->loops[j];
                bool in = false;
                for (std::size_t m = 0, n = o.size() - 1; m < o.size(); n = m++)
                    if ((o[m].y > l[0].y) != (o[n].y > l[0].y) &&
                        l[0].x < (o[n].x - o[m].x) * (l[0].y - o[m].y) / (o[n].y - o[m].y) + o[m].x)
                        in = !in;
                depth += in;
            }
            total += (depth % 2 ? -1 : 1) * std::abs(a) / 2;
        }
    }
    return total;
}

}  // namespace

TEST(DrawingDocumentBreaks, DimensionsKeepTheModelValues) {
    auto part = plate();
    const ModelSnapshot m = snap(*part);
    DrawingDocument d = front({cutX(30, 70)});
    d.sheets()[0].dimensions = {dimension("D1", "F", DimensionType::Horizontal, {corner(m, 0), corner(m, 100)}),
                                dimension("D2", "F", DimensionType::Horizontal, {hole(m, 80), corner(m, 100)}),
                                dimension("D3", "F", DimensionType::Horizontal, {hole(m, 20), hole(m, 50)})};
    HoleNotesItem hn;
    hn.id = "HN1";
    hn.view = "F";
    d.sheets()[0].holeNotes = {hn};
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;

    const ComputedView& cv = d.computedSheets()[0].views.at(0);
    EXPECT_NEAR(cv.sheetView.sheetBounds().width(), 65, 1e-6);
    const auto* d1 = dimensionResult(d, "S1", "D1");
    ASSERT_TRUE(d1);
    EXPECT_EQ(d1->text, "100");
    EXPECT_NEAR(d1->value, 100, 1e-9);
    const Point2 a = cv.sheetView.toSheet({0, 0}), b = cv.sheetView.toSheet({100, 0});
    EXPECT_NEAR(b.x - a.x, 65, 1e-9);
    const auto* d2 = dimensionResult(d, "S1", "D2");
    ASSERT_TRUE(d2);
    EXPECT_NEAR(d2->value, 20, 1e-9);
    EXPECT_NEAR(cv.sheetView.toSheet({100, 20}).x - cv.sheetView.toSheet({80, 20}).x, 20, 1e-9);
    const auto* d3 = dimensionResult(d, "S1", "D3");
    ASSERT_TRUE(d3);
    EXPECT_EQ(d3->state, annotations::DimensionState::Dangling);
    EXPECT_NE(d3->reason.find("dimension point lies in a break"), std::string::npos) << d3->reason;

    // The note counts the holes of the model, its leader goes to a hole that is drawn.
    auto drawing = d.render(nullptr);
    ASSERT_TRUE(drawing.ok()) << drawing.error().message;
    bool note = false;
    for (const Entity& e : drawing.value()[0].entities())
        if (const auto* t = std::get_if<Text>(&e.geometry)) note = note || t->utf8.find("3 отв.") != std::string::npos;
    EXPECT_TRUE(note);

    // Holes of the drawn picture: 20 and 80 (at 45), not 50.
    std::vector<double> holes;
    for (const Entity& e : drawing.value()[0].entities())
        if (const auto* c = std::get_if<Circle>(&e.geometry))
            if (e.layer == "VISIBLE") holes.push_back(c->center.x - a.x);
    std::sort(holes.begin(), holes.end());
    ASSERT_EQ(holes.size(), 2u);
    EXPECT_NEAR(holes[0], 20, 1e-6);
    EXPECT_NEAR(holes[1], 45, 1e-6);

    // The values are the same without the break.
    d.sheets()[0].views[0].breaks.clear();
    ASSERT_TRUE(d.update(m, cache).ok());
    EXPECT_EQ(dimensionResult(d, "S1", "D3")->state, annotations::DimensionState::Ok);
    EXPECT_NEAR(dimensionResult(d, "S1", "D3")->value, 30, 1e-9);
}

TEST(DrawingDocumentBreaks, SectionHatchingAndTheCentreLine) {
    auto part = tube();
    const ModelSnapshot m = snap(*part);
    auto make = [&](bool broken) {
        DrawingDocument d;
        SheetDef s;
        s.id = "S1";
        s.format = {GostFormat::A3, 1, Orientation::Landscape};
        s.scale = views::ScaleRatio{1, 1};
        s.views.push_back(view("F", ViewKind::Base));
        ViewDef t = view("T", ViewKind::Projected);
        t.parent = "F";
        t.side = views::SheetSide::Below;
        s.views.push_back(t);
        ViewDef a = view("A", ViewKind::Section);
        a.planePoint = {0, 0, 0};
        a.markView = "T";
        if (broken) a.breaks = {cutX(30, 70)};
        s.views.push_back(a);
        d.sheets().push_back(std::move(s));
        return d;
    };
    for (const bool broken : {false, true}) {
        DrawingDocument d = make(broken);
        views::ViewCache cache;
        auto rep = d.update(m, cache);
        ASSERT_TRUE(rep.ok()) << rep.error().message;
        auto drawing = d.render(nullptr);
        ASSERT_TRUE(drawing.ok()) << drawing.error().message;
        EXPECT_NEAR(hatchArea(drawing.value()[0]), broken ? 600 : 1000, 1e-6) << broken;
        // The axis of the section: its parts have the total length 60 (or 100) and the same overshoot at the two ends.
        const ComputedView& cv = d.computedSheets()[0].views.at(2);
        const double y = cv.sheetView.toSheet({0, 0}).y, x0 = cv.sheetView.toSheet({0, 0}).x;
        double total = 0, lo = 1e9, hi = -1e9;
        for (const Entity& e : drawing.value()[0].entities())
            if (const auto* l = std::get_if<LineSeg>(&e.geometry))
                if (e.layer == "CENTER" && std::abs(l->a.y - y) < 1e-6 && std::abs(l->b.y - y) < 1e-6) {
                    total += std::abs(l->b.x - l->a.x);
                    lo = std::min({lo, l->a.x, l->b.x});
                    hi = std::max({hi, l->a.x, l->b.x});
                }
        const double length = broken ? 65 : 100, overshoot = x0 - lo;
        EXPECT_GE(overshoot, 2 - 1e-9);
        EXPECT_LE(overshoot, 5 + 1e-9);
        EXPECT_NEAR(hi - (x0 + length), overshoot, 1e-6);
        EXPECT_NEAR(total, (broken ? 60 : 100) + 2 * overshoot, 1e-6);
    }
}

TEST(DrawingDocumentBreaks, CropCutsTheDimensionPoints) {
    auto part = plate();
    const ModelSnapshot m = snap(*part);
    DrawingDocument d = front({});
    d.sheets()[0].views[0].crop = {{10, 10}, {60, 10}, {60, 30}, {10, 30}};
    d.sheets()[0].dimensions = {dimension("D1", "F", DimensionType::Horizontal, {hole(m, 20), hole(m, 50)}),
                                dimension("D2", "F", DimensionType::Horizontal, {corner(m, 0), corner(m, 100)})};
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_NEAR(dimensionResult(d, "S1", "D1")->value, 30, 1e-9);
    EXPECT_EQ(dimensionResult(d, "S1", "D2")->state, annotations::DimensionState::Dangling);
    EXPECT_NE(dimensionResult(d, "S1", "D2")->reason.find("outside the crop"), std::string::npos);
    EXPECT_NEAR(d.computedSheets()[0].views[0].sheetView.sheetBounds().width(), 50, 1e-9);
    d.sheets()[0].views[0].crop = {{200, 10}, {260, 10}, {260, 30}};
    auto bad = d.update(m, cache);
    ASSERT_FALSE(bad.ok());
    EXPECT_NE(bad.error().message.find("holds nothing of the view"), std::string::npos) << bad.error().message;
}

TEST(DrawingDocumentBreaks, ValidationOfTheKindOfView) {
    DrawingDocument d = front({cutX(70, 30)});
    EXPECT_FALSE(d.validate().ok());
    d = front({cutX(30, 70)});
    d.sheets()[0].views[0].halfSection = views::HalfSection{};
    ASSERT_FALSE(d.validate().ok());
    EXPECT_NE(d.validate().error().message.find("breaks exclude"), std::string::npos);
    d = front({});
    ViewDef iso = view("I", ViewKind::Axonometric);
    iso.breaks = {cutX(30, 70)};
    d.sheets()[0].views.push_back(iso);
    EXPECT_FALSE(d.validate().ok());
}

// A break line through a hole (x = 18 cuts the circle at x = 20) is refused by the update, not later by a writer.
TEST(DrawingDocumentBreaks, ArcAcrossTheBreakIsRefusedByUpdate) {
    auto part = plate();
    const ModelSnapshot m = snap(*part);
    DrawingDocument d = front({cutX(18, 70)});
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_FALSE(rep.ok());
    EXPECT_NE(rep.error().message.find("an arc or circle crosses the break"), std::string::npos) << rep.error().message;
}

TEST(DrawingDocumentBreaks, FileKeysAndVersion) {
    EXPECT_GE(DrawingDocument::kFormatVersion, DrawingDocument::kFmtBrokenViews);
    DrawingDocument d = front({});
    const std::string plain = d.toJson().value();
    EXPECT_EQ(plain.find("\"breaks\""), std::string::npos);
    EXPECT_EQ(plain.find("\"crop\""), std::string::npos);

    auto b = cutX(30, 70);
    b.style = views::ViewBreakStyle::Zigzag;
    b.gap = 4.0;
    d.sheets()[0].views[0].breaks = {b, views::ViewBreak{views::BreakAxis::Y, 10, 20, views::ViewBreakStyle::Straight, std::nullopt}};
    d.sheets()[0].views[0].crop = {{1, 2}, {90, 2}, {40, 35}};
    const std::string text = d.toJson().value();
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().toJson().value(), text);
    const ViewDef& v = back.value().sheets()[0].views[0];
    ASSERT_EQ(v.breaks.size(), 2u);
    EXPECT_EQ(v.breaks[0].style, views::ViewBreakStyle::Zigzag);
    EXPECT_EQ(v.breaks[0].gap, 4.0);
    EXPECT_FALSE(v.breaks[1].gap);
    EXPECT_EQ(v.crop.size(), 3u);

    auto j = nlohmann::json::parse(text);
    j["version"] = DrawingDocument::kFmtBrokenViews - 1;
    auto refused = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("broken views need format version " + std::to_string(DrawingDocument::kFmtBrokenViews)),
              std::string::npos)
        << refused.error().message;
    // Removing a view removes its breaks with it: nothing else refers to them.
    back.value().sheets()[0].views.clear();
    EXPECT_EQ(back.value().toJson().value().find("\"breaks\""), std::string::npos);
}

TEST(DrawingDocumentBreaks, PdfDxfSvgCarryTheBrokenPicture) {
    auto part = plate();
    const ModelSnapshot m = snap(*part);
    DrawingDocument d = front({cutX(30, 70)});
    d.sheets()[0].dimensions = {dimension("D1", "F", DimensionType::Horizontal, {corner(m, 0), corner(m, 100)})};
    views::ViewCache cache;
    ASSERT_TRUE(d.update(m, cache).ok());
    auto drawing = d.render(nullptr);
    ASSERT_TRUE(drawing.ok()) << drawing.error().message;
    const std::string dir = std::string(BENDCORE_DRAWING_V2_OUT) + "/breaks";
    std::filesystem::create_directories(dir);
    auto dxf = writeDxf(drawing.value()[0]);
    ASSERT_TRUE(dxf.ok()) << dxf.error().message;
    std::ofstream(dir + "/broken.dxf", std::ios::binary) << dxf.value();
    ASSERT_TRUE(writePdf(drawing.value()[0], PdfOptions{}).ok());
    ASSERT_TRUE(writeSvg(drawing.value()[0]).ok());
    // The outline y = 0 of the DXF: two segments, 30 mm and 30 mm, 5 mm apart; the dimension line is 65 long.
    const DxfContent content = readDxf(dir + "/broken.dxf");
    const ComputedView& cv = d.computedSheets()[0].views.at(0);
    const Point2 o = cv.sheetView.toSheet({0, 0});
    std::vector<std::pair<double, double>> parts;
    for (const auto& l : content.lines)
        if (l.layer == "VISIBLE" && std::abs(l.y0 - o.y) < 1e-4 && std::abs(l.y1 - o.y) < 1e-4)
            parts.emplace_back(std::min(l.x0, l.x1) - o.x, std::max(l.x0, l.x1) - o.x);
    std::sort(parts.begin(), parts.end());
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_NEAR(parts[0].first, 0, 1e-4);
    EXPECT_NEAR(parts[0].second, 30, 1e-4);
    EXPECT_NEAR(parts[1].first, 35, 1e-4);
    EXPECT_NEAR(parts[1].second, 65, 1e-4);
    EXPECT_TRUE(hasText(content, "100"));
    EXPECT_EQ(ezdxfCheck(dir + "/broken.dxf", "100"), "");
}
