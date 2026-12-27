// Manual centre lines and the hatching of an area (format v8, GOST 2.303 table 1, GOST 2.305 item 4.3, GOST 2.306):
// the items are bound to the model, follow its parameters, go dangling with a reason, and the export carries them.
// Reference values are construction formulas of docs/modeling/REFERENCE_PARTS.md:
//  - flange: N = 6 holes d = 10 on the circle BC/2 = 47.5 (first on the x axis), viewed from above (view = model xy);
//  - bracket: the wall x = 0...T (T = 8) and the base z = 0...T, width Wd = 30, the hole d = 8 at x = hx = 40, viewed
//    from the front (toward -y: view x = model x, view y = model z) or from above.

#include "test_drawing_document_support.hpp"

#include <bendcore/drawing_v2/export.hpp>

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace ddtest;
using bendcore::modeling::ElementKind;
using annotations::AnchorKind;

namespace {

constexpr double kPi = 3.14159265358979323846;

DrawingDocument oneView(const Vec3& toward, const Vec3& right) {
    DrawingDocument d;
    SheetDef sd;
    sd.id = "S1";
    sd.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    f.toward = toward;
    f.right = right;
    sd.scale = views::ScaleRatio{1, 1};
    sd.views = {f};
    d.sheets().push_back(std::move(sd));
    return d;
}

annotations::Anchor holeCentre(const ModelSnapshot& m, double deg, double z = 12, double r = 5, double R = 47.5) {
    const double a = deg * kPi / 180;
    return anchorOn(m, ElementKind::Edge, circleEdge(m, {R * std::cos(a), R * std::sin(a), z}, r), AnchorKind::Center);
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

}  // namespace

TEST(DrawingDocumentManualCenters, MarkFreeAxisAndPitchCircleOnTheFlange) {
    auto part = makeFlange();
    ModelSnapshot m = snapshotPart(*part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
    SheetDef& s = d.sheets()[0];
    CenterItem mark;
    mark.id = "C1";
    mark.view = "F";
    mark.kind = CenterKind::Mark;
    mark.refs = {holeCentre(m, 0)};
    s.centerItems.push_back(mark);
    CenterItem axis;
    axis.id = "C2";
    axis.view = "F";
    axis.kind = CenterKind::Free;
    axis.free = {{0, 0}, {20, 0}};
    s.centerItems.push_back(axis);
    CenterItem pitch;
    pitch.id = "C3";
    pitch.view = "F";
    pitch.kind = CenterKind::PitchCircle;
    pitch.refs = {holeCentre(m, 0), holeCentre(m, 120), holeCentre(m, 240)};
    s.centerItems.push_back(pitch);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    ASSERT_TRUE(rep.value().dangling.empty()) << rep.value().dangling.front();
    const auto& cs = d.computedSheets().at(0);
    ASSERT_EQ(cs.centerItems.size(), 3u);
    // The mark of the hole at 0 degrees: centre (R, 0), radius d/2 = 5.
    ASSERT_TRUE(cs.centerItems[0]);
    ASSERT_EQ(cs.centerItems[0]->marks.size(), 1u);
    EXPECT_NEAR(cs.centerItems[0]->marks[0].center.x, 47.5, 1e-6);
    EXPECT_NEAR(cs.centerItems[0]->marks[0].center.y, 0.0, 1e-6);
    EXPECT_NEAR(cs.centerItems[0]->marks[0].radius, 5.0, 1e-6);
    // The free axis keeps its points; the half width is half of the length, 10.
    ASSERT_TRUE(cs.centerItems[1]);
    ASSERT_EQ(cs.centerItems[1]->axes.size(), 1u);
    EXPECT_NEAR(cs.centerItems[1]->axes[0].b.x - cs.centerItems[1]->axes[0].a.x, 20.0, 1e-9);
    EXPECT_NEAR(cs.centerItems[1]->axes[0].radius, 10.0, 1e-9);
    // The circle through the holes at 0, 120 and 240 degrees is the bolt circle that the automatic lines already
    // draw (centre 0, R = BC/2 = 47.5): it is not drawn twice, and the item is not dangling.
    ASSERT_TRUE(cs.centerItems[2]);
    EXPECT_TRUE(cs.centerItems[2]->circles.empty());
    // BC 95 -> 100: the mark follows its hole.
    setVariable(*part, "BC", 100);
    ASSERT_TRUE(part->rebuild().failed.empty());
    m = snapshotPart(*part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
    rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_TRUE(rep.value().dangling.empty());
    const auto& cs2 = d.computedSheets().at(0);
    ASSERT_TRUE(cs2.centerItems[0]);
    ASSERT_EQ(cs2.centerItems[0]->marks.size(), 1u);
    EXPECT_NEAR(cs2.centerItems[0]->marks[0].center.x, 50.0, 1e-6);
    // The model without the holes: the mark and the circle go dangling with a reason, the free axis stays.
    auto bracket = makeBracket();
    const ModelSnapshot other = snapshotPart(*bracket, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    rep = d.update(other, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const auto& cs3 = d.computedSheets().at(0);
    EXPECT_FALSE(cs3.centerItems[0].has_value());
    EXPECT_FALSE(cs3.centerItems[2].has_value());
    EXPECT_TRUE(cs3.centerItems[1].has_value());
    EXPECT_GE(rep.value().dangling.size(), 2u);
    for (const std::string& line : rep.value().dangling) EXPECT_NE(line.find("S1/"), std::string::npos) << line;
}

TEST(DrawingDocumentManualCenters, AxisBetweenTheTwoEdgesOfTheBracketWall) {
    auto part = makeBracket();
    ModelSnapshot m = snapshotPart(*part, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    DrawingDocument d = oneView({0, -1, 0}, {1, 0, 0});  // from the front: view x = model x, view y = model z
    // The outer edge of the wall x = 0 (z 0...50) and the inner one x = 8 (from the fillet r = 4 up to z = 50).
    const auto outer = lineEdge(m, {0, -15, 0}, {0, -15, 50});
    const auto inner = lineEdge(m, {8, -15, 12}, {8, -15, 50});
    ASSERT_TRUE(outer && inner);
    CenterItem axis;
    axis.id = "C1";
    axis.view = "F";
    axis.kind = CenterKind::AxisEdges;
    axis.refs = {anchorOn(m, ElementKind::Edge, outer, AnchorKind::Start), anchorOn(m, ElementKind::Edge, inner, AnchorKind::Start)};
    d.sheets()[0].centerItems.push_back(axis);
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    ASSERT_TRUE(rep.value().dangling.empty()) << rep.value().dangling.front();
    const auto& g = d.computedSheets().at(0).centerItems.at(0);
    ASSERT_TRUE(g && g->axes.size() == 1u);
    const views::AxisLine& a = g->axes[0];
    // The midline x = T/2 = 4: 4.000 from each edge, over the common extent z 12...50; the half width is T/2.
    EXPECT_NEAR(a.a.x, 4.0, 1e-6);
    EXPECT_NEAR(a.b.x, 4.0, 1e-6);
    EXPECT_NEAR(std::min(a.a.y, a.b.y), 12.0, 1e-6);
    EXPECT_NEAR(std::max(a.a.y, a.b.y), 50.0, 1e-6);
    EXPECT_NEAR(a.radius, 4.0, 1e-6);
    // T 8 -> 10: the axis follows the wall (x = 5).
    setVariable(*part, "T", 10);
    ASSERT_TRUE(part->rebuild().failed.empty());
    m = snapshotPart(*part, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const auto& g2 = d.computedSheets().at(0).centerItems.at(0);
    ASSERT_TRUE(g2 && g2->axes.size() == 1u);
    EXPECT_NEAR(g2->axes[0].a.x, 5.0, 1e-6);
}

TEST(DrawingDocumentManualCenters, AreaHatchBySeedFollowsTheModelAndFreeContour) {
    auto part = makeBracket();
    ModelSnapshot m = snapshotPart(*part, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});  // from above: view = model xy
    SheetDef& s = d.sheets()[0];
    AreaHatchItem seeded;
    seeded.id = "A1";
    seeded.view = "F";
    // The seed (30, 10) lies in the base x 8...60 x y -15...15 outside the hole d = 8 at (40, 0): offset from its centre.
    AreaHatchSeed seed;
    seed.anchor = anchorOn(m, ElementKind::Edge, circleEdge(m, {40, 0, 8}, 4), AnchorKind::Center);
    seed.offset = {-10, 10};
    seeded.seed = seed;
    s.areaHatches.push_back(seeded);
    AreaHatchItem rect;
    rect.id = "A2";
    rect.view = "F";
    rect.loop = {{100, 100}, {140, 100}, {140, 130}, {100, 130}};
    rect.angleDeg = 30;
    rect.spacing = 2.0;
    s.areaHatches.push_back(rect);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    ASSERT_TRUE(rep.value().dangling.empty()) << rep.value().dangling.front();
    // The hatching outside a section is allowed with a hint (GOST 2.306).
    const bool warned = std::any_of(rep.value().warnings.begin(), rep.value().warnings.end(), [](const std::string& w) {
        return w.find("hatching outside a section") != std::string::npos;
    });
    EXPECT_TRUE(warned);
    const auto& res = d.computedSheets().at(0).areaHatches;
    ASSERT_EQ(res.size(), 2u);
    ASSERT_TRUE(res[0] && res[1]);
    // The area of the base without the hole: 52 * 30 - pi * 4^2. The hole is a polygon with the sagitta s = 0.01 mm at
    // scale 1:1, so its area is smaller than the circle by at most (4 pi / 3) r s = 0.168 mm2: the tolerance is that bound.
    const double exact = 52.0 * 30.0 - kPi * 16.0;
    const double bound = 4.0 * kPi / 3.0 * 4.0 * 0.01;
    EXPECT_NEAR(res[0]->areaMm2, exact, bound + 1e-6);
    EXPECT_GE(res[0]->areaMm2, exact);  // the inscribed polygon of the hole leaves more of the area
    // The free rectangle 40 x 30.
    EXPECT_NEAR(res[1]->areaMm2, 1200.0, 1e-6);
    EXPECT_NEAR(res[1]->spacingMm, 2.0, 1e-12);
    // The hole moves 40 -> 45: the area of the base stays.
    setVariable(*part, "hx", 45);
    ASSERT_TRUE(part->rebuild().failed.empty());
    m = snapshotPart(*part, {"РД.01", "Кронштейн", "Сталь 45", 7850}).value();
    rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const auto& res2 = d.computedSheets().at(0).areaHatches;
    ASSERT_TRUE(res2[0]);
    EXPECT_NEAR(res2[0]->areaMm2, exact, bound + 1e-6);
    // The render: a thin hatch of the free rectangle on the layer HATCH, angle 30, pitch 2, area 1200 on the sheet.
    auto sheets = d.render(dv2test::systemFont());
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    int found = 0;
    for (const Entity& e : sheets.value()[0].entities()) {
        const auto* h = std::get_if<Hatch>(&e.geometry);
        if (!h || h->loops.empty()) continue;
        EXPECT_EQ(e.layer, "HATCH");
        EXPECT_EQ(e.lineType, LineType::SolidThin);
        if (std::abs(std::abs(shoelace(h->loops[0])) - 1200.0) < 1e-6) {
            ++found;
            EXPECT_NEAR(h->angleDeg, 30.0, 1e-9);
            EXPECT_NEAR(h->spacing, 2.0, 1e-9);
        }
    }
    EXPECT_EQ(found, 1);
    // DXF through ezdxf: the entities of the layer HATCH exist and the audit has no errors.
    const std::string dir = dv2test::outPath("manual_centers_doc");
    std::filesystem::create_directories(dir);
    const std::string path = dir + "/hatch.dxf";
    ASSERT_TRUE(saveToFile(path, writeDxf(sheets.value()[0]).value()).ok());
    const char* py = std::getenv("BENDCORE_PYTHON_EZDXF");
    ASSERT_TRUE(py && *py) << "BENDCORE_PYTHON_EZDXF is not set";
    const std::string script = dir + "/check.py";
    ASSERT_TRUE(saveToFile(script,
                           "import sys, ezdxf\n"
                           "doc = ezdxf.readfile(sys.argv[1])\n"
                           "n = len(doc.audit().errors)\n"
                           "h = [e for e in doc.modelspace() if e.dxf.layer == 'HATCH']\n"
                           "print(n, len(h) > 0, 'HATCH' in doc.layers)\n")
                    .ok());
    int code = 0;
    const std::string out = dv2test::runCommand(std::string(py) + " " + script + " '" + path + "'", &code);
    EXPECT_EQ(code, 0) << out;
    EXPECT_EQ(out, "0 True True\n");
    // SVG and PDF exist and are not empty.
    auto svg = writeSvg(sheets.value()[0], SvgOptions{});
    ASSERT_TRUE(svg.ok()) << svg.error().message;
    EXPECT_FALSE(svg.value().empty());
    auto pdf = writePdf(sheets.value()[0], PdfOptions{});
    ASSERT_TRUE(pdf.ok()) << pdf.error().message;
    EXPECT_EQ(pdf.value().rfind("%PDF-", 0), 0u);
    // The model without the hole: the seed item goes dangling with a reason, the free contour stays.
    auto flange = makeFlange();
    const ModelSnapshot other = snapshotPart(*flange, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
    rep = d.update(other, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_FALSE(d.computedSheets().at(0).areaHatches[0].has_value());
    EXPECT_TRUE(d.computedSheets().at(0).areaHatches[1].has_value());
    EXPECT_FALSE(rep.value().dangling.empty());
}

TEST(DrawingDocumentManualCenters, HiddenAutomaticCentresAndTheFormat) {
    auto part = makeFlange();
    const ModelSnapshot m = snapshotPart(*part, {"РД.03", "Фланец", "Сталь 20", 7850}).value();
    DrawingDocument d = oneView({0, 0, 1}, {1, 0, 0});
    views::ViewCache cache;
    ASSERT_TRUE(d.update(m, cache).ok());
    const std::size_t before = d.computedSheets().at(0).views.at(0).centers.marks.size();
    ASSERT_GE(before, 7u);  // six holes and the bore
    // Hide the mark of the hole at 0 degrees: one mark less; the other holes stay.
    const auto& marks = d.computedSheets().at(0).views.at(0).centers.marks;
    const auto it = std::find_if(marks.begin(), marks.end(), [](const views::CenterMark& k) {
        return std::abs(k.center.x - 47.5) < 1e-6 && std::abs(k.center.y) < 1e-6;
    });
    ASSERT_NE(it, marks.end());
    // The mark of a hole comes from its cylindrical face (or from the circular edge): hide it by that element.
    if (it->edgeIndex)
        d.sheets()[0].views[0].centerSuppressed.push_back(elementReference(m, ElementKind::Edge, *it->edgeIndex).value());
    else
        d.sheets()[0].views[0].centerSuppressed.push_back(elementReference(m, ElementKind::Face, it->faceIndex).value());
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_TRUE(rep.value().dangling.empty());
    EXPECT_EQ(d.computedSheets().at(0).views.at(0).centers.marks.size(), before - 1);
    // Save and load keep the list; the writer writes the current format.
    const std::string text = d.toJson().value();
    auto j = nlohmann::json::parse(text);
    EXPECT_EQ(j["version"], DrawingDocument::kFormatVersion);
    EXPECT_GE(DrawingDocument::kFormatVersion, 7);
    EXPECT_EQ(j["sheets"][0]["views"][0]["centerSuppressed"].size(), 1u);
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().toJson().value(), text);
    // The keys of v8 in an older file are refused with the version in the message.
    j["version"] = 7;
    auto old = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(old.ok());
    EXPECT_NE(old.error().message.find("format version 8"), std::string::npos) << old.error().message;
    // A file from the future is refused.
    j["version"] = DrawingDocument::kFormatVersion + 1;
    EXPECT_FALSE(DrawingDocument::fromJson(j.dump()).ok());
    // The items of v8 are refused in a v7 file as well.
    DrawingDocument items = oneView({0, 0, 1}, {1, 0, 0});
    CenterItem axis;
    axis.id = "C1";
    axis.view = "F";
    axis.kind = CenterKind::Free;
    axis.free = {{0, 0}, {20, 0}};
    items.sheets()[0].centerItems.push_back(axis);
    auto ij = nlohmann::json::parse(items.toJson().value());
    ij["version"] = 7;
    auto oldItems = DrawingDocument::fromJson(ij.dump());
    ASSERT_FALSE(oldItems.ok());
    EXPECT_NE(oldItems.error().message.find("format version 8"), std::string::npos) << oldItems.error().message;
}
