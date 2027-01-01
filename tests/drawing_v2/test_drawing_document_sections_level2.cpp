// Sections of level 2 on documents: the rib of a bracket is recognised in the model snapshot
// (A1-0, prototype P1) and later the manual hatching, the rules of ribs and the broken sections.
// References are closed-form values of known geometry (docs/drawing/SECTIONS_LEVEL2.md).

#include "test_drawing_document_support.hpp"

#include "../modeling/reference_parts.hpp"
#include "model_items_fixture.hpp"

#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gtest/gtest.h>

#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/sheet_items.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <filesystem>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::document;
using bendcore::drawing_v2::views::Vec3;
using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using namespace ddtest;

namespace {

FeatureSpec openSketch(const std::string& id, const std::string& plane, SketchData data, const std::string& offset) {
    FeatureSpec s;
    s.type = "Sketch";
    s.id = id;
    s.options = {{"plane", plane}, {"contour", "open"}};
    s.parameters = {{"offset", offset}};
    s.sketch = std::move(data);
    return s;
}

// L bracket: base 100 x 60 x 10, wall 10 x 60 x 80 at x = 0, rib of thickness 6 in the plane y = 30 from the
// wall (x = 10, z = 60) to the base (x = 80, z = 10) (XZ plane: sketch (u, v) -> world (u, 0, v), normal -Y).
PartDocument bracket() {
    PartDocument doc(partRegistry());
    setVar(doc, "t", 6);
    setVar(doc, "Hw", 80);
    add(doc, {"Box", "Base", "", {{"length", "100"}, {"width", "60"}, {"height", "10"}}, {}, {}, false});
    add(doc, {"Box", "Wall", "", {{"length", "10"}, {"width", "60"}, {"height", "Hw"}}, {}, {}, false});
    SketchBuilder sb;
    sb.line(sb.point("10", "60", true), sb.point("80", "10", true));
    add(doc, openSketch("RibLine", "XZ", sb.build(), "-30"));
    add(doc, {"Rib", "Rib", "", {{"thickness", "t"}}, {}, {}, false, {{"sketch", "RibLine"}}});
    return doc;
}

}  // namespace

// P1 (A1-0): the faces of the operation "Rib" are told apart in the model snapshot by their names
// ("Rib:SideA", "Rib:SideB": the side faces parallel to the rib plane), and the outline of a side face
// projected on a longitudinal section gives the polygon of the rib inside the figure of the section.
// References (closed form): rib = triangle 70 x 50 / 2 = 1750 mm2; figure of the section through the rib
// plane = base 100 x 10 + wall 10 x 70 + rib = 1000 + 700 + 1750 = 3450 mm2; the hatched part 1700 mm2.
TEST(SectionsLevel2Doc, RibSideFacesIdentifyTheRibRegionOfALongitudinalSection) {
    PartDocument doc = bracket();
    RebuildReport rep = doc.rebuild();
    ASSERT_TRUE(rep.failed.empty()) << messages(info(doc, rep.failed.front()));
    auto snap = snapshotPart(doc, ModelProperties{});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    const ModelSnapshot& m = snap.value();
    ASSERT_TRUE(m.named);
    auto idx = bendcore::kernel::TopologyIndex::build(m.shape);
    ASSERT_TRUE(idx.ok());
    std::vector<std::uint32_t> side;
    for (std::size_t i = 0; i < m.named->records(ElementKind::Face).size(); ++i) {
        const std::string& name = m.named->records(ElementKind::Face)[i].name;
        if (name == "Rib:SideA" || name == "Rib:SideB") side.push_back(std::uint32_t(i));
    }
    ASSERT_EQ(side.size(), 2u);
    const views::ViewFrame front = views::defaultFrontFrame();
    auto sec = views::sectionShape(m.shape, front, views::CuttingPlane{{0, 30, 0}, {0, 1, 0}});
    ASSERT_TRUE(sec.ok()) << sec.error().message;
    EXPECT_NEAR(sec.value().sectionArea, 3450.0, 1e-6);
    for (std::uint32_t f : side) {
        GProp_GProps props;
        BRepGProp::SurfaceProperties(idx.value().faces()[f].face, props);
        EXPECT_NEAR(props.Mass(), 1750.0, 1e-6);  // triangle 70 x 50 / 2
        // Outline of the side face in the coordinates of the view: its area is the area of the rib polygon.
        std::vector<bendcore::drawing_v2::Point2> outline;
        for (TopExp_Explorer ex(idx.value().faces()[f].face, TopAbs_VERTEX); ex.More(); ex.Next()) {
            const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
            const bendcore::drawing_v2::Point2 q = front.project({p.X(), p.Y(), p.Z()});
            if (outline.empty() || std::hypot(outline.back().x - q.x, outline.back().y - q.y) > 1e-9) outline.push_back(q);
        }
        ASSERT_GE(outline.size(), 3u);
        // Vertices come in wire order of the face; the triangle has exactly three distinct ones.
        std::vector<bendcore::drawing_v2::Point2> uniq;
        for (const bendcore::drawing_v2::Point2& q : outline) {
            bool seen = false;
            for (const bendcore::drawing_v2::Point2& u : uniq) seen = seen || std::hypot(u.x - q.x, u.y - q.y) < 1e-9;
            if (!seen) uniq.push_back(q);
        }
        ASSERT_EQ(uniq.size(), 3u);
        const double a = 0.5 * std::abs((uniq[1].x - uniq[0].x) * (uniq[2].y - uniq[0].y) - (uniq[2].x - uniq[0].x) * (uniq[1].y - uniq[0].y));
        EXPECT_NEAR(a, 1750.0, 1e-6);
    }
    EXPECT_NEAR(sec.value().sectionArea - 1750.0, 1700.0, 1e-6);
}

namespace {

ViewDef view(const std::string& id, ViewKind kind) {
    ViewDef v;
    v.id = id;
    v.kind = kind;
    v.hidden = false;
    return v;
}

// Section y = 30 of the bracket (plane of the rib) on a sheet 1:1: view F (front) and S (section).
DrawingDocument sectionSheet(const TrueTypeFont* font) {
    DrawingDocument d;
    d.setFont(font);
    SheetDef sd;
    sd.id = "S1";
    sd.format = {GostFormat::A3, 1, Orientation::Landscape};
    sd.scale = views::ScaleRatio{1, 1};
    ViewDef f = view("F", ViewKind::Base);
    ViewDef t = view("T", ViewKind::Projected);
    t.parent = "F";
    t.side = views::SheetSide::Below;
    ViewDef sec = view("S", ViewKind::Section);
    sec.toward = {0, -1, 0};
    sec.right = {1, 0, 0};
    sec.planePoint = {0, 30, 0};
    sec.markView = "T";
    sec.centerLines = false;
    sd.views = {f, t, sec};
    d.sheets().push_back(std::move(sd));
    return d;
}

std::vector<const Hatch*> hatchesOf(const std::vector<Drawing>& sheets) {
    std::vector<const Hatch*> out;
    for (const Entity& e : sheets[0].entities())
        if (const auto* h = std::get_if<Hatch>(&e.geometry)) out.push_back(h);
    return out;
}

}  // namespace

// Manual hatching of a section figure (A1a): whole view, region of a seed point, part; the items follow the model, go dangling with
// a reason, and the export carries them. References: figure = 3450 mm2 (P1).
TEST(SectionsLevel2Doc, ManualSectionHatchingFollowsTheModel) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    PartDocument part = bracket();
    ASSERT_TRUE(part.rebuild().failed.empty());
    ModelSnapshot m = snapshotPart(part, ModelProperties{}).value();
    DrawingDocument d = sectionSheet(font);
    SectionHatchItem all;
    all.id = "SH1";
    all.view = "S";
    all.angleDeg = 30.0;
    all.spacing = 4.0;
    all.shift = 1.0;
    d.sheets()[0].sectionHatches.push_back(all);
    views::ViewCache cache;
    auto rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cv.section);
    EXPECT_NEAR(cv.section->sectionArea, 3450.0, 1e-6);
    ASSERT_EQ(d.computedSheets().at(0).sectionHatches.size(), 1u);
    ASSERT_TRUE(d.computedSheets().at(0).sectionHatches[0]);
    EXPECT_EQ(d.computedSheets().at(0).sectionHatches[0]->regions, std::vector<std::size_t>{0});
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    auto hs = hatchesOf(sheets.value());
    ASSERT_EQ(hs.size(), 1u);
    EXPECT_DOUBLE_EQ(hs[0]->angleDeg, 30.0);
    EXPECT_DOUBLE_EQ(hs[0]->spacing, 4.0);
    EXPECT_DOUBLE_EQ(hs[0]->phase, 1.0);
    // Without the item the hatching is automatic: 45 degrees, the pitch by the area (sqrt(3450) / 10 = 5.87 -> 6.0).
    DrawingDocument plain = sectionSheet(font);
    ASSERT_TRUE(plain.update(m, cache).ok());
    auto plainSheets = plain.render(font);
    ASSERT_TRUE(plainSheets.ok());
    auto ph = hatchesOf(plainSheets.value());
    ASSERT_EQ(ph.size(), 1u);
    EXPECT_DOUBLE_EQ(ph[0]->angleDeg, 45.0);
    EXPECT_DOUBLE_EQ(ph[0]->spacing, 6.0);
    EXPECT_DOUBLE_EQ(ph[0]->phase, 0.0);

    // Export: the lines of the hatching in the DXF have the direction 30 degrees and lie on the layer HATCH.
    const std::string dir = dv2test::outPath("sections_level2_doc");
    std::filesystem::create_directories(dir);
    const std::string dxf = dir + "/manual_hatch.dxf";
    ASSERT_TRUE(saveToFile(dxf, writeDxf(sheets.value()[0]).value()).ok());
    const DxfContent content = readDxf(dxf);
    int hatchLines = 0;
    for (const auto& l : content.lines) {
        if (l.layer != "HATCH") continue;
        ++hatchLines;
        double a = std::atan2(l.y1 - l.y0, l.x1 - l.x0) * 180.0 / 3.14159265358979323846;
        a = std::fmod(std::fmod(a, 180.0) + 180.0, 180.0);
        EXPECT_NEAR(a, 30.0, 1e-3);
    }
    EXPECT_GT(hatchLines, 10);
    auto svg = writeSvg(sheets.value()[0], SvgOptions{});
    ASSERT_TRUE(svg.ok());
    auto svgPlain = writeSvg(plainSheets.value()[0], SvgOptions{});
    ASSERT_TRUE(svgPlain.ok());
    EXPECT_NE(svg.value(), svgPlain.value());
    auto pdf = writePdf(sheets.value()[0], PdfOptions{});
    ASSERT_TRUE(pdf.ok());
    EXPECT_EQ(pdf.value().rfind("%PDF-", 0), 0u);

    // A later item wins: the region is left without hatching (the outline stays).
    SectionHatchItem off;
    off.id = "SH2";
    off.view = "S";
    off.target = SectionHatchTarget::Part;
    off.part = 0;
    off.hatched = false;
    d.sheets()[0].sectionHatches.push_back(off);
    ASSERT_TRUE(d.update(m, cache).ok());
    auto noHatch = d.render(font);
    ASSERT_TRUE(noHatch.ok());
    EXPECT_TRUE(hatchesOf(noHatch.value()).empty());
    // A part that the section does not have: dangling with a reason.
    d.sheets()[0].sectionHatches[1].part = 3;
    rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok());
    EXPECT_FALSE(d.computedSheets().at(0).sectionHatches[1].has_value());
    EXPECT_FALSE(rep.value().dangling.empty());

    // Seed: a point of the model (vertex 0, 0, 0) and an offset into the figure; the item follows the model.
    d.sheets()[0].sectionHatches.pop_back();
    SectionHatchItem seeded;
    seeded.id = "SH3";
    seeded.view = "S";
    seeded.target = SectionHatchTarget::Seed;
    seeded.seed = AreaHatchSeed{anchorOn(m, bendcore::modeling::ElementKind::Vertex, vertexAt(m, {0, 0, 0}), annotations::AnchorKind::Point), {5, 3}};
    seeded.material = views::HatchMaterial::Stone;
    d.sheets()[0].sectionHatches.push_back(seeded);
    ASSERT_TRUE(d.update(m, cache).ok());
    ASSERT_TRUE(d.computedSheets().at(0).sectionHatches[1]);
    EXPECT_EQ(d.computedSheets().at(0).sectionHatches[1]->regions, std::vector<std::size_t>{0});
    // The wall grows 80 -> 90: the area of the figure follows (+10 * 10), the item stays.
    setVar(part, "Hw", 90);
    ASSERT_TRUE(part.rebuild().failed.empty());
    m = snapshotPart(part, ModelProperties{}).value();
    rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_NEAR(d.computedSheets().at(0).views.at(2).section->sectionArea, 3550.0, 1e-6);
    ASSERT_TRUE(d.computedSheets().at(0).sectionHatches[1]);
    // The seed outside the figure: dangling, the reason is reported.
    d.sheets()[0].sectionHatches[1].seed->offset = {90, 70};
    rep = d.update(m, cache);
    ASSERT_TRUE(rep.ok());
    EXPECT_FALSE(d.computedSheets().at(0).sectionHatches[1].has_value());
    EXPECT_FALSE(rep.value().dangling.empty());
}

// Blackened narrow section (A1a): a plate 100 x 60 x 1.5 cut through the middle at 1:1 is 1.5 mm wide, below the threshold 2 mm: filled
// (fills add up to 150 mm2), no hatching; the threshold is off by default; a view without a section cannot have a threshold.
TEST(SectionsLevel2Doc, NarrowPlateIsFilledAndTheThresholdIsValidated) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    PartDocument plate(partRegistry());
    add(plate, {"Box", "Plate", "", {{"length", "100"}, {"width", "60"}, {"height", "1.5"}}, {}, {}, false});
    ASSERT_TRUE(plate.rebuild().failed.empty());
    const ModelSnapshot m = snapshotPart(plate, ModelProperties{}).value();
    views::ViewCache cache;
    for (bool blacken : {false, true}) {
        DrawingDocument d = sectionSheet(font);
        if (blacken) d.sheets()[0].views[2].blackenBelow = 2.0;
        auto rep = d.update(m, cache);
        ASSERT_TRUE(rep.ok()) << rep.error().message;
        EXPECT_NEAR(d.computedSheets().at(0).views.at(2).section->sectionArea, 150.0, 1e-6);
        auto sheets = d.render(font);
        ASSERT_TRUE(sheets.ok()) << sheets.error().message;
        double fills = 0;
        for (const Entity& e : sheets.value()[0].entities())
            if (const auto* f = std::get_if<SolidFill>(&e.geometry); f && e.layer == "HATCH") {
                double a = 0;
                for (std::size_t i = 0; i < f->points.size(); ++i) {
                    const auto& p = f->points[i];
                    const auto& q = f->points[(i + 1) % f->points.size()];
                    a += p.x * q.y - q.x * p.y;
                }
                fills += std::abs(a) / 2;
            }
        EXPECT_EQ(hatchesOf(sheets.value()).empty(), blacken);
        if (blacken) EXPECT_NEAR(fills, 150.0, 1e-6);
        else EXPECT_EQ(fills, 0.0);
    }
    // At 2:1 the width on the sheet is 3 mm: hatched.
    DrawingDocument big = sectionSheet(font);
    big.sheets()[0].scale = views::ScaleRatio{2, 1};
    big.sheets()[0].views[2].scale = views::ScaleRatio{2, 1};  // a section without a side has its own scale
    big.sheets()[0].views[2].blackenBelow = 2.0;
    ASSERT_TRUE(big.update(m, cache).ok());
    auto bigSheets = big.render(font);
    ASSERT_TRUE(bigSheets.ok());
    EXPECT_FALSE(hatchesOf(bigSheets.value()).empty());
    EXPECT_DOUBLE_EQ(big.computedSheets().at(0).views.at(2).sheetView.scale, 2.0);
    // A threshold outside 0.5...10, or on a view that is not a section.
    DrawingDocument bad = sectionSheet(font);
    bad.sheets()[0].views[2].blackenBelow = 20.0;
    EXPECT_FALSE(bad.validate().ok());
    bad.sheets()[0].views[2].blackenBelow = 2.0;
    bad.sheets()[0].views[0].blackenBelow = 2.0;
    EXPECT_FALSE(bad.validate().ok());
}

// The format (A1a): one number for the stage; the keys are written only when set and refused in an older file.
TEST(SectionsLevel2Doc, FormatKeysAreWrittenOnlyWhenSetAndRefusedInOlderFiles) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    EXPECT_GE(DrawingDocument::kFormatVersion, DrawingDocument::kFmtSectionsStage);
    DrawingDocument d = sectionSheet(font);
    const std::string plainText = d.toJson().value();
    for (const char* key : {"sectionHatches", "blackenBelow", "shift", "ribsUnhatched", "ribFaces"}) EXPECT_EQ(plainText.find(key), std::string::npos) << key;
    auto plain = nlohmann::json::parse(plainText);
    EXPECT_EQ(plain["version"], DrawingDocument::kFormatVersion);
    // Every key of the stage, set.
    d.sheets()[0].views[2].blackenBelow = 2.0;
    d.sheets()[0].views[2].hatchMaterial = views::HatchMaterial::Soil;
    SectionHatchItem h;
    h.id = "SH1";
    h.view = "S";
    h.target = SectionHatchTarget::Part;
    h.part = 0;
    h.angleDeg = 30;
    h.spacing = 3;
    h.shift = 0.5;
    h.material = views::HatchMaterial::Ceramic;
    h.hatched = false;
    h.layer = "MY_HATCH";
    d.sheets()[0].sectionHatches.push_back(h);
    AreaHatchItem a;
    a.id = "AH1";
    a.view = "F";
    a.loop = {{0, 0}, {20, 0}, {20, 10}};
    a.shift = 1.5;
    a.material = views::HatchMaterial::Stone;
    d.sheets()[0].areaHatches.push_back(a);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    const std::string text = d.toJson().value();
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().toJson().value(), text);
    const SheetDef& s = back.value().sheets()[0];
    ASSERT_EQ(s.sectionHatches.size(), 1u);
    EXPECT_EQ(s.sectionHatches[0].target, SectionHatchTarget::Part);
    EXPECT_EQ(s.sectionHatches[0].material, views::HatchMaterial::Ceramic);
    EXPECT_FALSE(s.sectionHatches[0].hatched);
    EXPECT_EQ(s.sectionHatches[0].layer, "MY_HATCH");
    EXPECT_EQ(s.areaHatches[0].shift, 1.5);
    EXPECT_EQ(s.views[2].blackenBelow, 2.0);
    // A file of the previous version refuses each key and names the version of the stage.
    const std::string need = std::to_string(DrawingDocument::kFmtSectionsStage);
    auto old = nlohmann::json::parse(text);
    old["version"] = DrawingDocument::kFmtSectionsStage - 1;
    auto refused = DrawingDocument::fromJson(old.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("format version " + need), std::string::npos) << refused.error().message;
    // Each key alone: the file of the previous version is refused, the file of the stage is read.
    const std::vector<std::pair<const char*, std::function<void(DrawingDocument&)>>> cases = {
        {"sectionHatches", [&](DrawingDocument& x) { x.sheets()[0].sectionHatches.push_back(h); }},
        {"blackenBelow", [](DrawingDocument& x) { x.sheets()[0].views[2].blackenBelow = 2.0; }},
        {"ribsUnhatched", [](DrawingDocument& x) { x.sheets()[0].views[2].ribsUnhatched = true; }},
        {"view material", [](DrawingDocument& x) { x.sheets()[0].views[2].hatchMaterial = views::HatchMaterial::Soil; }},
        {"area shift", [&](DrawingDocument& x) { AreaHatchItem y = a; y.material.reset(); x.sheets()[0].areaHatches.push_back(y); }},
        {"area material", [&](DrawingDocument& x) { AreaHatchItem y = a; y.shift.reset(); x.sheets()[0].areaHatches.push_back(y); }},
    };
    for (const auto& [what, set] : cases) {
        DrawingDocument one = sectionSheet(font);
        set(one);
        ASSERT_TRUE(one.validate().ok()) << what << ": " << one.validate().error().message;
        auto j = nlohmann::json::parse(one.toJson().value());
        ASSERT_TRUE(DrawingDocument::fromJson(j.dump()).ok()) << what;
        j["version"] = DrawingDocument::kFmtSectionsStage - 1;
        auto r = DrawingDocument::fromJson(j.dump());
        ASSERT_FALSE(r.ok()) << what;
        EXPECT_NE(r.error().message.find("format version " + need), std::string::npos) << what << ": " << r.error().message;
    }
    // A file from the future is refused.
    auto future = nlohmann::json::parse(text);
    future["version"] = DrawingDocument::kFormatVersion + 1;
    EXPECT_FALSE(DrawingDocument::fromJson(future.dump()).ok());
}

// The registry kind "sectionHatches" (A1a): two elements of one view get different ids (freshItemId sees the ids of the kind),
// sheetItemIds lists both, eraseSheetItem removes one and keeps the other, the view takes both with it, a duplicate id is refused.
TEST(SectionsLevel2Doc, TwoSectionHatchesOfOneViewGetDifferentIds) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    DrawingDocument d = sectionSheet(font);
    SheetDef& s = d.sheets()[0];
    SectionHatchItem first;
    first.view = "S";
    first.id = document::freshItemId(d, "SH");
    s.sectionHatches.push_back(first);
    SectionHatchItem second = first;
    second.id = document::freshItemId(d, "SH");
    EXPECT_NE(first.id, second.id);
    s.sectionHatches.push_back(second);
    auto ids = document::sheetItemIds(s);
    std::sort(ids.begin(), ids.end());
    EXPECT_EQ(ids, (std::vector<std::string>{first.id, second.id}));
    EXPECT_TRUE(d.validate().ok()) << d.validate().error().message;
    // A duplicate id is refused, also against an element of another kind.
    s.sectionHatches[1].id = first.id;
    auto dup = d.validate();
    ASSERT_FALSE(dup.ok());
    EXPECT_NE(dup.error().message.find("duplicate annotation id"), std::string::npos) << dup.error().message;
    s.sectionHatches[1].id = second.id;
    // One goes by its id, the other stays; the view takes the rest with it.
    EXPECT_EQ(document::eraseSheetItem(s, first.id), 1u);
    ASSERT_EQ(s.sectionHatches.size(), 1u);
    EXPECT_EQ(s.sectionHatches[0].id, second.id);
    EXPECT_EQ(document::eraseSheetItemsOfViews(s, {"S"}), 1u);
    EXPECT_TRUE(s.sectionHatches.empty());
    // An element of a view that is not a section is refused.
    SectionHatchItem wrong = first;
    wrong.view = "F";
    s.sectionHatches.push_back(wrong);
    EXPECT_FALSE(d.validate().ok());
}

// ---------------------------------------------------------------------------------------------------------------------
// A1b: ribs and thin walls in a longitudinal section (ViewDef::ribsUnhatched, ViewDef::ribFaces). The model is the bracket
// of P1: the rib (operation "Rib", thickness 6) is the triangle of 1750 mm2 in the plane y = 30; the figure of the section y = 30
// is 3450 mm2 (base 1000 + wall 700 + rib 1750), of which 1700 are hatched.
// ---------------------------------------------------------------------------------------------------------------------
namespace {

// Area enclosed by the contours of the Hatch entities of a rendered sheet (the even-odd rule: the outer contour minus its holes), mm2.
double hatchedSheetArea(const std::vector<Drawing>& sheets) {
    double total = 0;
    for (const Entity& e : sheets[0].entities()) {
        const auto* h = std::get_if<Hatch>(&e.geometry);
        if (!h) continue;
        std::vector<double> areas;
        for (const auto& loop : h->loops) {
            double a = 0;
            for (std::size_t i = 0; i < loop.size(); ++i) a += loop[i].x * loop[(i + 1) % loop.size()].y - loop[(i + 1) % loop.size()].x * loop[i].y;
            areas.push_back(std::abs(0.5 * a));
        }
        std::sort(areas.rbegin(), areas.rend());
        for (std::size_t i = 0; i < areas.size(); ++i) total += i == 0 ? areas[i] : -areas[i];
    }
    return total;
}

// The section S of sectionSheet() (plane y = 30, through the rib) with the flag set or not.
DrawingDocument lengthwiseSheet(const TrueTypeFont* font, bool ribsUnhatched) {
    DrawingDocument d = sectionSheet(font);
    d.sheets()[0].views[2].ribsUnhatched = ribsUnhatched;
    return d;
}

}  // namespace

TEST(SectionsLevel2DocRibs, TheRibOfAnOperationIsUnhatchedInALengthwiseSection) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    PartDocument part = bracket();
    RebuildReport rep = part.rebuild();
    ASSERT_TRUE(rep.failed.empty()) << messages(info(part, rep.failed.front()));
    ModelSnapshot m = snapshotPart(part, ModelProperties{}).value();
    const auto faces = ribSideFaces(m);
    ASSERT_EQ(faces.size(), 2u) << "SideA and SideB of the rib";

    views::ViewCache cache;
    DrawingDocument off = lengthwiseSheet(font, false);
    ASSERT_TRUE(off.update(m, cache).ok());
    const ComputedView& cvOff = off.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cvOff.section);
    EXPECT_NEAR(cvOff.section->sectionArea, 3450.0, 1e-6);
    EXPECT_TRUE(cvOff.section->splits.empty());
    EXPECT_NEAR(cvOff.hatchedAreaMm2(), 3450.0, 1e-6);
    auto sheetsOff = off.render(font);
    ASSERT_TRUE(sheetsOff.ok());
    EXPECT_NEAR(hatchedSheetArea(sheetsOff.value()), 3450.0, 1e-2);

    DrawingDocument on = lengthwiseSheet(font, true);
    ASSERT_TRUE(on.update(m, cache).ok());
    const ComputedView& cvOn = on.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cvOn.section);
    EXPECT_NEAR(cvOn.section->sectionArea, 3450.0, 1e-6) << "the whole figure does not change";
    ASSERT_EQ(cvOn.section->splits.size(), 1u);
    EXPECT_NEAR(cvOn.section->unhatchedAreaMm2, 1750.0, 1e-6);
    EXPECT_NEAR(cvOn.hatchedAreaMm2(), 1700.0, 1e-6);
    auto sheetsOn = on.render(font);
    ASSERT_TRUE(sheetsOn.ok());
    EXPECT_NEAR(hatchedSheetArea(sheetsOn.value()), 1700.0, 1e-2) << "the base and the wall are hatched, the rib is not";
    // The line where the rib meets the hatched part joins the edges of the view: the side of the rib triangle along the wall
    // (x = 10, z 10...60) is 50 mm, along the base (z = 10, x 10...80) 70 mm: the edges are 120 mm longer than without the flag.
    double extra = 0;
    auto length = [](const ComputedView& cv) {
        double l = 0;
        for (const views::ViewEdge& e : cv.sheetView.view.edges)
            if (const auto* s = std::get_if<LineSeg>(&e.curve)) l += std::hypot(s->b.x - s->a.x, s->b.y - s->a.y);
        return l;
    };
    extra = length(cvOn) - length(cvOff);
    EXPECT_NEAR(extra, 120.0, 1e-6);
}

// A cross section through the rib hatches everything, even when the flag is set. References: base 100 x 10 = 1000 is cut by x = 50
// as 60 x 10 = 600; the rib (thickness 6) at x = 50 stands from the base (z = 10) to the line z = 60 - (x - 10) * 50 / 70 = 31.4286,
// 6 x 21.4286 = 128.5714; the figure is 728.5714 mm2.
TEST(SectionsLevel2DocRibs, ACrossSectionHatchesTheRib) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    PartDocument part = bracket();
    RebuildReport rep = part.rebuild();
    ASSERT_TRUE(rep.failed.empty()) << messages(info(part, rep.failed.front()));
    ModelSnapshot m = snapshotPart(part, ModelProperties{}).value();
    DrawingDocument d = lengthwiseSheet(font, true);
    ViewDef& sec = d.sheets()[0].views[2];
    sec.toward = {-1, 0, 0};
    sec.right = {0, -1, 0};
    sec.planePoint = {50, 0, 0};
    sec.markView = "F";
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cv.section);
    EXPECT_NEAR(cv.section->sectionArea, 600.0 + 6.0 * (60.0 - 40.0 * 50.0 / 70.0 - 10.0), 1e-6);
    EXPECT_TRUE(cv.section->splits.empty());
    EXPECT_NEAR(cv.hatchedAreaMm2(), cv.section->sectionArea, 1e-9);
}

// The flag is refused on views that are not sections; the file keeps it and reads it back.
TEST(SectionsLevel2DocRibs, TheFlagBelongsToASectionViewAndIsValidated) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    DrawingDocument d = lengthwiseSheet(font, false);
    d.sheets()[0].views[0].ribsUnhatched = true;  // the front view
    auto bad = d.validate();
    ASSERT_FALSE(bad.ok());
    EXPECT_NE(bad.error().message.find("ribs left unhatched belong to a section view"), std::string::npos) << bad.error().message;
    d.sheets()[0].views[0].ribsUnhatched = false;
    d.sheets()[0].views[2].ribsUnhatched = true;
    ASSERT_TRUE(d.validate().ok());
    auto j = nlohmann::json::parse(d.toJson().value());
    EXPECT_TRUE(j["sheets"][0]["views"][2].contains("ribsUnhatched"));
    EXPECT_FALSE(j["sheets"][0]["views"][0].contains("ribsUnhatched"));
    auto back = DrawingDocument::fromJson(j.dump());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_TRUE(back.value().sheets()[0].views[2].ribsUnhatched);
}

// A thin wall chosen by hand (ViewDef::ribFaces): one side face is enough, the other side is the nearest parallel face that faces it.
// The flag ribsUnhatched is off: the manual list works alone.
TEST(SectionsLevel2DocRibs, ASideFaceChosenByHandLeavesTheWallUnhatched) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    PartDocument part = bracket();
    RebuildReport rep = part.rebuild();
    ASSERT_TRUE(rep.failed.empty()) << messages(info(part, rep.failed.front()));
    ModelSnapshot m = snapshotPart(part, ModelProperties{}).value();
    const auto faces = ribSideFaces(m);
    ASSERT_EQ(faces.size(), 2u);
    DrawingDocument d = lengthwiseSheet(font, false);
    auto ref = elementReference(m, ElementKind::Face, faces[0]);
    ASSERT_TRUE(ref.ok()) << ref.error().message;
    d.sheets()[0].views[2].ribFaces.push_back(ref.value());
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    EXPECT_TRUE(upd.value().dangling.empty());
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    ASSERT_EQ(cv.section->splits.size(), 1u);
    EXPECT_NEAR(cv.hatchedAreaMm2(), 1700.0, 1e-6);
    EXPECT_NEAR(cv.section->unhatchedAreaMm2, 1750.0, 1e-6);
    // The file keeps the reference and reads it back; an older file refuses it.
    const std::string text = d.toJson().value();
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().sheets()[0].views[2].ribFaces.size(), 1u);
    EXPECT_EQ(back.value().toJson().value(), text);
    auto old = nlohmann::json::parse(text);
    old["version"] = DrawingDocument::kFmtSectionsStage - 1;
    auto refused = DrawingDocument::fromJson(old.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("format version " + std::to_string(DrawingDocument::kFmtSectionsStage)), std::string::npos);
    // A reference to a vertex is refused by validation.
    DrawingDocument bad = lengthwiseSheet(font, false);
    auto vref = elementReference(m, ElementKind::Vertex, 0);
    ASSERT_TRUE(vref.ok());
    bad.sheets()[0].views[2].ribFaces.push_back(vref.value());
    EXPECT_FALSE(bad.validate().ok());
}

// The area of the hatched figure also leaves out the regions that a manual item keeps unhatched (path (b) of the plan: the region
// chosen by a point); ribs already taken off are not taken twice. References: figure 3450, rib 1750.
TEST(SectionsLevel2DocRibs, TheHatchedAreaLeavesOutRegionsOfManualItems) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    PartDocument part = bracket();
    ASSERT_TRUE(part.rebuild().failed.empty());
    ModelSnapshot m = snapshotPart(part, ModelProperties{}).value();
    for (bool ribs : {false, true}) {
        DrawingDocument d = lengthwiseSheet(font, ribs);
        SectionHatchItem none;
        none.id = "SH1";
        none.view = "S";
        none.hatched = false;
        d.sheets()[0].sectionHatches.push_back(none);
        views::ViewCache cache;
        ASSERT_TRUE(d.update(m, cache).ok());
        const ComputedView& cv = d.computedSheets().at(0).views.at(2);
        EXPECT_NEAR(cv.hatchedAreaMm2(), 0.0, 1e-6) << "ribs " << ribs;
        EXPECT_NEAR(cv.section->sectionArea, 3450.0, 1e-6);
    }
}


// ---------------------------------------------------------------------------------------------------------------------
// A1c: broken section and section by a plane at an angle on documents (ViewDef::sectionPath, format v9).
// The plate 100 x 60 x 10 with four holes dh = 8 at (15, 15), (85, 15), (15, 45), (85, 45) (model_items_fixture.hpp); the marking
// view T is the top view (x right, y up). Path (-5, 15) -> (50, 15) -> (50, 45): the plane y = 15 from x = 0 to the bend (bisector
// x + y = 65, the strip x <= 50): 50 x 10 less the hole 8 x 10 = 420; the plane x = 50 from y = 15 up to the edge y = 60: 45 x 10 = 450
// (no hole on x = 50); the figure 870 mm2 (closed form), the image 50 + 45 = 95 wide. With dh = 10: 400 + 450 = 850.
namespace {

const std::vector<bendcore::drawing_v2::Point2> kPlatePath{{-5, 15}, {50, 15}, {50, 45}};

DrawingDocument brokenSheet(const TrueTypeFont* font, std::vector<bendcore::drawing_v2::Point2> path, bool flip = false) {
    DrawingDocument d = modelitems::frontAndTop();
    d.setFont(font);
    SheetDef& sd = d.sheets()[0];
    sd.scale = views::ScaleRatio{1, 1};
    ViewDef sec = view("S", ViewKind::Section);
    sec.parent = "T";
    sec.markView = "T";
    sec.sectionPath = std::move(path);
    sec.sectionFlip = flip;
    sec.centerLines = false;
    sec.scale = views::ScaleRatio{1, 1};
    sd.views.push_back(sec);
    return d;
}

ModelSnapshot plateSnapshot(PartDocument& part) {
    RebuildReport rep = part.rebuild();
    EXPECT_TRUE(rep.failed.empty());
    return snapshotPart(part, ModelProperties{}).value();
}

}  // namespace

TEST(SectionsLevel2DocBroken, TheFigureIsTheSumOfTheStripsAndFollowsAParameterOfTheModel) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = modelitems::plate();
    ModelSnapshot m = plateSnapshot(*part);
    DrawingDocument d = brokenSheet(font, kPlatePath);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cv.section);
    EXPECT_NEAR(cv.section->sectionArea, 870.0, 1e-6);
    // The hole (15, 15) cuts the figure of the first plane into two pieces (x 0...11 and 19...50): 2 + 1 regions.
    ASSERT_EQ(cv.section->regions.size(), 3u);
    EXPECT_EQ(cv.section->segments.size(), 2u);
    double minX = 1e9, maxX = -1e9;
    for (const auto& region : cv.section->regions)
        for (const auto& loop : region)
            for (const bendcore::drawing_v2::Point2& p : loop) {
                minX = std::min(minX, p.x);
                maxX = std::max(maxX, p.x);
            }
    EXPECT_NEAR(maxX - minX, 95.0, 1e-6);
    // Hatched on the sheet 1:1: the whole figure; the marks of the cutting line (two ends with the letter) are on the sheet.
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 870.0, 1e-2);
    int letters = 0, strokes = 0;
    for (const Entity& e : sheets.value()[0].entities()) {
        if (const auto* t = std::get_if<Text>(&e.geometry))
            if (t->utf8 == cv.letter) ++letters;
        if (e.lineType == LineType::Open) ++strokes;
    }
    EXPECT_EQ(letters, 2);
    EXPECT_EQ(strokes, 4) << "two ends and a stroke on each side of the bend";
    // The same section again comes from the cache; a new diameter of the holes rebuilds it: 400 + 450.
    ASSERT_TRUE(d.update(m, cache).ok());
    EXPECT_TRUE(d.computedSheets().at(0).views.at(2).fromCache);
    ASSERT_TRUE(part->setVariable("dh", "10").ok());
    ModelSnapshot m2 = plateSnapshot(*part);
    ASSERT_TRUE(d.update(m2, cache).ok());
    const ComputedView& cv2 = d.computedSheets().at(0).views.at(2);
    EXPECT_FALSE(cv2.fromCache);
    EXPECT_NEAR(cv2.section->sectionArea, 850.0, 1e-6);
    // The flip walks the path the other way: the same figure, the other sight.
    DrawingDocument f = brokenSheet(font, kPlatePath, true);
    ASSERT_TRUE(f.update(m, cache).ok());
    EXPECT_NEAR(f.computedSheets().at(0).views.at(2).section->sectionArea, 870.0, 1e-6);
}

// Two points: one plane at an angle to the axes of the marking view: the plane through (0, 0) and (100, 60) cuts the plate along its
// diagonal, the chord is sqrt(100^2 + 60^2) = 116.619 mm and the figure 116.619 * 10 mm2 (closed form). None of the holes lies on
// the plane: the distances of the centres from the line 0.6 x - y = 0 are 6 / sqrt(1.36) = 5.145 and 36 / sqrt(1.36) = 30.9, more
// than the radius 4, so the figure is whole.
TEST(SectionsLevel2DocBroken, TwoPointsCutTheDiagonalOfThePlate) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = modelitems::plate();
    ModelSnapshot m = plateSnapshot(*part);
    DrawingDocument d = brokenSheet(font, {{-10, -6}, {110, 66}});
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    const double chord = std::hypot(100.0, 60.0);
    EXPECT_NEAR(cv.section->sectionArea, chord * 10.0, 1e-4);
    EXPECT_EQ(cv.section->regions.size(), 1u);
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok());
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), chord * 10.0, 1e-1);
}

// The combinations: ribs left unhatched are not done for a path (a warning, ordinary hatching); a manual item that keeps the region
// of a seed point unhatched takes the right region (the regions of a broken section are never compressed, so their indices hold).
// The seed is anchored to a vertex of the model, whose projection is that of the first segment: a vertex anchor is right on the first
// segment only (docs/drawing/SECTIONS_LEVEL2.md, item 8.6).
TEST(SectionsLevel2DocBroken, RibsGiveAWarningAndManualHatchingKeepsItsRegion) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = modelitems::plate();
    ModelSnapshot m = plateSnapshot(*part);
    DrawingDocument d = brokenSheet(font, kPlatePath);
    d.sheets()[0].views[2].ribsUnhatched = true;
    SectionHatchItem none;
    none.id = "SH1";
    none.view = "S";
    none.target = SectionHatchTarget::Seed;
    // A vertex of the plate at the origin lies in the picture of the first segment; the seed (5, 5) from it is not inside the
    // figure there (the figure of the first plane is at the height of the plate z 0...10 of the picture: y in 0...10): (5, 5).
    none.seed = AreaHatchSeed{anchorOn(m, bendcore::modeling::ElementKind::Vertex, vertexAt(m, {0, 0, 0}), annotations::AnchorKind::Point), {5, 5}};
    none.hatched = false;
    d.sheets()[0].sectionHatches.push_back(none);
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    bool warned = false;
    for (const std::string& w : upd.value().warnings)
        if (w.find("broken section") != std::string::npos && w.find("ribs") != std::string::npos) warned = true;
    EXPECT_TRUE(warned);
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    EXPECT_TRUE(cv.section->splits.empty());
    EXPECT_NEAR(cv.section->unhatchedAreaMm2, 0.0, 1e-12);
    // The vertex (0, 0, 0) of the plate projects in the frame of the first segment to (0, 0), the seed (5, 5) falls in the piece of
    // the first plane left of the hole (x 0...11, 11 x 10 = 110 mm2): 870 - 110 = 760 stay hatched.
    EXPECT_TRUE(upd.value().dangling.empty()) << (upd.value().dangling.empty() ? "" : upd.value().dangling.front());
    EXPECT_NEAR(cv.hatchedAreaMm2(), 760.0, 1e-6);
}

TEST(SectionsLevel2DocBroken, TheFileKeepsThePathAndOlderFilesRefuseIt) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    DrawingDocument plain = modelitems::frontAndTop();
    const std::string plainText = plain.toJson().value();
    EXPECT_EQ(plainText.find("sectionPath"), std::string::npos) << "the default is not written";
    EXPECT_EQ(plainText.find("sectionFlip"), std::string::npos);
    DrawingDocument d = brokenSheet(font, kPlatePath, true);
    const std::string text = d.toJson().value();
    EXPECT_NE(text.find("sectionPath"), std::string::npos);
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    const ViewDef& v = back.value().sheets()[0].views[2];
    ASSERT_EQ(v.sectionPath.size(), 3u);
    EXPECT_DOUBLE_EQ(v.sectionPath[1].x, 50.0);
    EXPECT_TRUE(v.sectionFlip);
    EXPECT_EQ(back.value().toJson().value(), text);
    auto old = nlohmann::json::parse(text);
    old["version"] = DrawingDocument::kFmtSectionsStage - 1;
    auto refused = DrawingDocument::fromJson(old.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("format version " + std::to_string(DrawingDocument::kFmtSectionsStage)), std::string::npos);
    // Validation: one point, a path with steps, a side, a path on a view that is not a section, coincident points.
    DrawingDocument one = brokenSheet(font, {{0, 0}});
    EXPECT_FALSE(one.validate().ok());
    DrawingDocument steps = brokenSheet(font, kPlatePath);
    steps.sheets()[0].views[2].stepPoints.push_back({1, 1, 0});
    EXPECT_FALSE(steps.validate().ok());
    DrawingDocument side = brokenSheet(font, kPlatePath);
    side.sheets()[0].views[2].side = views::SheetSide::Below;
    EXPECT_FALSE(side.validate().ok());
    DrawingDocument notSection = brokenSheet(font, kPlatePath);
    notSection.sheets()[0].views[1].sectionPath = kPlatePath;
    EXPECT_FALSE(notSection.validate().ok());
    DrawingDocument same = brokenSheet(font, {{0, 0}, {0, 0}, {5, 5}});
    EXPECT_FALSE(same.validate().ok());
}
