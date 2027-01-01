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
#include <set>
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
// segment only (docs/drawing/SECTIONS_LEVEL2.md, item 8.7).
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

// ---------------------------------------------------------------------------------------------------------------------
// A1d: extracted, overlaid and turned sections (sectionKind = slice, ViewDef::sectionOverlay, ViewDef::sectionRotation).
// Reference (closed form): an angle with legs a x b and thickness t = 4 cut across its length (plane y = 50): the figure is
// a*t + (b - t)*t; 40 x 40: 40*4 + 36*4 = 304 mm2, the centroid from the outer corner (160*20 + 144*2)/304 = 3488/304 = 11.4737 mm
// along each axis; 60 x 40: 60*4 + 36*4 = 384 mm2. At the scale 2:1 the figure on the sheet is 304 * 4 = 1216 mm2.
// ---------------------------------------------------------------------------------------------------------------------
namespace {

std::unique_ptr<PartDocument> angleBar(int legX, int legZ) {
    auto doc = std::make_unique<PartDocument>(partRegistry());
    add(*doc, {"Box", "LegA", "", {{"length", std::to_string(legX)}, {"width", "100"}, {"height", "4"}}, {}, {}, false});
    add(*doc, {"Box", "LegB", "", {{"length", "4"}, {"width", "100"}, {"height", std::to_string(legZ)}}, {}, {}, false});
    return doc;
}

// F (front), T (top) and the section S: the plane y = 50 seen from the front (toward -Y), marked on the top view.
DrawingDocument sliceSheet(const TrueTypeFont* font, bool overlay, double rotation, double planeX = 20.0) {
    DrawingDocument d = modelitems::frontAndTop();
    d.setFont(font);
    SheetDef& sd = d.sheets()[0];
    sd.scale = views::ScaleRatio{1, 1};
    ViewDef sec = view("S", ViewKind::Section);
    sec.parent = "T";
    sec.markView = "T";
    sec.sectionKind = views::SectionKind::Slice;
    sec.planePoint = {planeX, 50, 0};
    sec.sectionOverlay = overlay;
    sec.sectionRotation = rotation;
    sec.centerLines = false;
    if (!overlay) sec.scale = views::ScaleRatio{1, 1};
    sd.views.push_back(sec);
    return d;
}

struct Figure {
    double area = 0, cx = 0, cy = 0, minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
};

// Area, centroid and bounds of the regions of a section in view coordinates (regions without holes: the outer loop).
Figure figureOf(const views::SectionView& s) {
    Figure f;
    for (const auto& region : s.regions)
        for (const auto& loop : region) {
            double a = 0, mx = 0, my = 0;
            for (std::size_t i = 0; i < loop.size(); ++i) {
                const auto& p = loop[i];
                const auto& q = loop[(i + 1) % loop.size()];
                const double c = p.x * q.y - q.x * p.y;
                a += c;
                mx += (p.x + q.x) * c;
                my += (p.y + q.y) * c;
                f.minX = std::min(f.minX, p.x);
                f.maxX = std::max(f.maxX, p.x);
                f.minY = std::min(f.minY, p.y);
                f.maxY = std::max(f.maxY, p.y);
            }
            a *= 0.5;
            f.area += std::abs(a);
            const double sgn = a < 0 ? -1.0 : 1.0;
            f.cx += sgn * mx / 6.0;
            f.cy += sgn * my / 6.0;
        }
    f.cx /= f.area;
    f.cy /= f.area;
    return f;
}

std::size_t countLines(const Drawing& d, LineType t) {
    return std::size_t(std::count_if(d.entities().begin(), d.entities().end(), [&](const Entity& e) { return e.lineType == t; }));
}

std::size_t countSignArcs(const Drawing& d) {
    std::size_t n = 0;
    for (const Entity& e : d.entities())
        if (const auto* a = std::get_if<Arc>(&e.geometry))
            if (std::abs(a->radius - 3.5) < 1e-9 && e.layer == "SYMBOLS") ++n;
    return n;
}

}  // namespace

// The extracted section (slice) of the angle: the area and the centroid are those of the closed form, at the scale 2:1 the figure on the
// sheet is 4 times larger; the plane is marked on the top view with strokes, arrows and the letter; the label over the view is "A-A".
TEST(SectionsLevel2DocSlice, ExtractedSectionOfAnAngleMatchesTheClosedForm) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = angleBar(40, 40);
    ModelSnapshot m = plateSnapshot(*part);
    DrawingDocument d = sliceSheet(font, false, 0.0);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cv.section);
    EXPECT_NEAR(cv.section->sectionArea, 304.0, 1e-6);
    const Figure f = figureOf(*cv.section);
    EXPECT_NEAR(f.area, 304.0, 1e-6);
    EXPECT_NEAR(f.cx, 3488.0 / 304.0, 1e-6);
    EXPECT_NEAR(f.cy, 3488.0 / 304.0, 1e-6);
    EXPECT_EQ(cv.letter, "А");
    EXPECT_EQ(cv.label, "А–А");
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 304.0, 1e-2);
    int letters = 0, labels = 0;
    for (const Entity& e : sheets.value()[0].entities())
        if (const auto* t = std::get_if<Text>(&e.geometry)) {
            if (t->utf8 == "А") ++letters;
            if (t->utf8 == "А–А") ++labels;
        }
    EXPECT_EQ(letters, 2) << "the letter at both arrows of the cutting line";
    EXPECT_EQ(labels, 1);
    EXPECT_GE(countLines(sheets.value()[0], LineType::Open), 2u) << "strokes of the cutting line";
    EXPECT_EQ(countSignArcs(sheets.value()[0]), 0u) << "not turned: no rotation sign";
    // Scale 2:1: 304 * 4 = 1216 mm2 on the sheet (the label gets the scale).
    DrawingDocument twice = sliceSheet(font, false, 0.0);
    twice.sheets()[0].views[2].scale = views::ScaleRatio{2, 1};
    ASSERT_TRUE(twice.update(m, cache).ok());
    auto sheets2 = twice.render(font);
    ASSERT_TRUE(sheets2.ok());
    EXPECT_NEAR(hatchedSheetArea(sheets2.value()), 1216.0, 1e-1);
    EXPECT_EQ(twice.computedSheets().at(0).views.at(2).label, "А–А (2:1)");
    // A parameter of the model: the leg 40 -> 50 changes the figure: 50*4 + 36*4 = 344.
    auto part2 = angleBar(50, 40);
    ModelSnapshot m2 = plateSnapshot(*part2);
    ASSERT_TRUE(d.update(m2, cache).ok());
    EXPECT_NEAR(d.computedSheets().at(0).views.at(2).section->sectionArea, 344.0, 1e-6);
}

// Turned by 90 degrees: the area stays, the bounds swap (60 x 40 -> 40 x 60), the centroid turns with the figure (the picture is rolled
// round the origin of the view; the layout places it by its bounds), the label gets the rotation sign, 90 and -90 are mirror images.
TEST(SectionsLevel2DocSlice, TurnedSectionKeepsTheAreaAndSwapsTheBounds) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = angleBar(60, 40);
    ModelSnapshot m = plateSnapshot(*part);
    views::ViewCache cache;
    DrawingDocument plain = sliceSheet(font, false, 0.0);
    ASSERT_TRUE(plain.update(m, cache).ok());
    const Figure f0 = figureOf(*plain.computedSheets().at(0).views.at(2).section);
    EXPECT_NEAR(f0.area, 384.0, 1e-6);
    EXPECT_NEAR(f0.maxX - f0.minX, 60.0, 1e-6);
    EXPECT_NEAR(f0.maxY - f0.minY, 40.0, 1e-6);
    // Centroid from the outer corner: (240*30 + 144*2)/384 = 19.5 along the long leg, (240*2 + 144*22)/384 = 9.5 across it.
    const double cxRef = (240.0 * 30 + 144.0 * 2) / 384.0, czRef = (240.0 * 2 + 144.0 * 22) / 384.0;
    EXPECT_NEAR(f0.cx - f0.minX, cxRef, 1e-6);
    EXPECT_NEAR(f0.cy - f0.minY, czRef, 1e-6);
    for (const double angle : {90.0, -90.0, 180.0, 30.0}) {
        DrawingDocument d = sliceSheet(font, false, angle);
        ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
        auto upd = d.update(m, cache);
        ASSERT_TRUE(upd.ok()) << upd.error().message;
        const ComputedView& cv = d.computedSheets().at(0).views.at(2);
        const Figure f = figureOf(*cv.section);
        EXPECT_NEAR(f.area, 384.0, 1e-6) << angle;
        const double a = angle * 3.14159265358979323846 / 180.0;
        // Closed form of the bounds of the turned figure: the bounds of the turned vertices of the angle (legs 60 and 40, thickness 4).
        double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
        const double ox = f0.minX, oy = f0.minY;
        for (const auto& c : std::vector<std::pair<double, double>>{{ox, oy}, {ox + 60, oy}, {ox + 60, oy + 4}, {ox + 4, oy + 4}, {ox + 4, oy + 40}, {ox, oy + 40}}) {
            const double x = c.first * std::cos(a) - c.second * std::sin(a), y = c.first * std::sin(a) + c.second * std::cos(a);
            minX = std::min(minX, x); maxX = std::max(maxX, x); minY = std::min(minY, y); maxY = std::max(maxY, y);
        }
        EXPECT_NEAR(f.maxX - f.minX, maxX - minX, 1e-6) << angle;
        EXPECT_NEAR(f.maxY - f.minY, maxY - minY, 1e-6) << angle;
        // The centroid turned with the figure: (cx, cy) -> R(angle)(cx, cy).
        EXPECT_NEAR(f.cx, f0.cx * std::cos(a) - f0.cy * std::sin(a), 1e-6) << angle;
        EXPECT_NEAR(f.cy, f0.cx * std::sin(a) + f0.cy * std::cos(a), 1e-6) << angle;
        auto sheets = d.render(font);
        ASSERT_TRUE(sheets.ok()) << sheets.error().message;
        EXPECT_NEAR(hatchedSheetArea(sheets.value()), 384.0, 1e-2) << angle;
        EXPECT_EQ(countSignArcs(sheets.value()[0]), 1u) << "the rotation sign stands beside the label";
    }
    // The rotation at the scale 2:1: the same area factor 4.
    DrawingDocument d = sliceSheet(font, false, 90.0);
    d.sheets()[0].views[2].scale = views::ScaleRatio{2, 1};
    ASSERT_TRUE(d.update(m, cache).ok());
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok());
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 384.0 * 4.0, 1e-1);
}

// The overlaid section: the centre of the figure (the middle of its bounds) lies at the trace of the plane (the projection of the plane
// point onto the marking view, 1e-6 on the sheet), the scale is that of the marking view, the outline is solid thin, there is no letter,
// no label and no cutting line mark; the extracted section of the same sheet still takes the first letter.
TEST(SectionsLevel2DocSlice, OverlaidSectionLiesAtTheTraceWithAThinOutline) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = angleBar(40, 40);
    ModelSnapshot m = plateSnapshot(*part);
    views::ViewCache cache;
    // The same sheet without the section is the reference of the line types.
    DrawingDocument base = modelitems::frontAndTop();
    base.setFont(font);
    base.sheets()[0].scale = views::ScaleRatio{1, 1};
    ASSERT_TRUE(base.update(m, cache).ok());
    auto baseSheets = base.render(font);
    ASSERT_TRUE(baseSheets.ok());
    DrawingDocument d = sliceSheet(font, true, 0.0, 20.0);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedSheet& cs = d.computedSheets().at(0);
    const ComputedView& top = cs.views.at(1);
    const ComputedView& cv = cs.views.at(2);
    EXPECT_TRUE(cv.letter.empty());
    EXPECT_TRUE(cv.label.empty());
    EXPECT_DOUBLE_EQ(cv.sheetView.scale, top.sheetView.scale);
    EXPECT_EQ(cv.scale.label(), top.scale.label());
    // The centre of the bounds of the figure on the sheet = the trace point of the plane x = 20, y = 50 on the top view.
    views::Box2 b;
    for (const auto& region : cv.section->regions)
        for (const auto& loop : region)
            for (const bendcore::drawing_v2::Point2& p : loop) b.add(cv.sheetView.toSheet(p));
    const bendcore::drawing_v2::Point2 trace = top.sheetView.toSheet(top.sheetView.view.frame.project({20, 50, 0}));
    EXPECT_NEAR(0.5 * (b.minX + b.maxX), trace.x, 1e-6);
    EXPECT_NEAR(0.5 * (b.minY + b.maxY), trace.y, 1e-6);
    EXPECT_NEAR(b.maxX - b.minX, 40.0, 1e-6) << "at the scale of the top view (1:1) the figure keeps its size";
    EXPECT_TRUE(upd.value().warnings.empty()) << "an overlaid section on its view is not an overlap";
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const Drawing& with = sheets.value()[0];
    const Drawing& without = baseSheets.value()[0];
    EXPECT_EQ(countLines(with, LineType::SolidThick), countLines(without, LineType::SolidThick)) << "the outline is not thick";
    EXPECT_GE(countLines(with, LineType::SolidThin), countLines(without, LineType::SolidThin) + 6) << "the six sides of the figure";
    EXPECT_EQ(countLines(with, LineType::Open), countLines(without, LineType::Open)) << "no cutting line mark";
    const auto texts = [](const Drawing& dr) {
        return std::count_if(dr.entities().begin(), dr.entities().end(), [](const Entity& e) { return std::holds_alternative<Text>(e.geometry); });
    };
    EXPECT_EQ(texts(with), texts(without)) << "no texts are added";
    for (const Entity& e : with.entities())
        if (const auto* t = std::get_if<Text>(&e.geometry)) EXPECT_EQ(t->utf8.find("–"), std::string::npos) << "no label";
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 304.0, 1e-2);
    // Export: the outline in the DXF is thin (layer THIN) - the six sides of the angle 40, 4, 36, 36, 4, 40 - and nothing else is added
    // to the thick layer; the SVG and the PDF are written and differ from the sheet without the section.
    const std::string dir = dv2test::outPath("sections_level2_doc");
    std::filesystem::create_directories(dir);
    ASSERT_TRUE(saveToFile(dir + "/overlay.dxf", writeDxf(with).value()).ok());
    ASSERT_TRUE(saveToFile(dir + "/overlay_base.dxf", writeDxf(without).value()).ok());
    const DxfContent dxfWith = readDxf(dir + "/overlay.dxf"), dxfWithout = readDxf(dir + "/overlay_base.dxf");
    auto lengthsOn = [](const DxfContent& c, const std::string& layer) {
        std::vector<double> out;
        for (const auto& l : c.lines)
            if (l.layer == layer) out.push_back(std::hypot(l.x1 - l.x0, l.y1 - l.y0));
        return out;
    };
    EXPECT_EQ(lengthsOn(dxfWith, "VISIBLE").size(), lengthsOn(dxfWithout, "VISIBLE").size());
    std::vector<double> added = lengthsOn(dxfWith, "THIN");
    for (const double l : lengthsOn(dxfWithout, "THIN")) added.erase(std::find_if(added.begin(), added.end(), [&](double x) { return std::abs(x - l) < 1e-6; }));
    std::sort(added.begin(), added.end());
    ASSERT_EQ(added.size(), 6u);
    const double expectedSides[6] = {4, 4, 36, 36, 40, 40};
    for (int i = 0; i < 6; ++i) EXPECT_NEAR(added[std::size_t(i)], expectedSides[i], 1e-3);
    EXPECT_NE(writeSvg(with, SvgOptions{}).value(), writeSvg(without, SvgOptions{}).value());
    auto pdfWith = writePdf(with, PdfOptions{});
    ASSERT_TRUE(pdfWith.ok());
    EXPECT_EQ(pdfWith.value().rfind("%PDF-", 0), 0u);
    EXPECT_NE(pdfWith.value(), writePdf(without, PdfOptions{}).value());
    // The overlaid section takes no letter: the extracted section added afterwards is "А".
    DrawingDocument two = sliceSheet(font, true, 0.0, 20.0);
    ViewDef ext = view("E", ViewKind::Section);
    ext.parent = "T";
    ext.markView = "T";
    ext.sectionKind = views::SectionKind::Slice;
    ext.planePoint = {20, 70, 0};
    ext.centerLines = false;
    ext.scale = views::ScaleRatio{1, 1};
    ext.position = bendcore::drawing_v2::Point2{330, 120};
    two.sheets()[0].views.push_back(ext);
    ASSERT_TRUE(two.update(m, cache).ok());
    EXPECT_EQ(two.computedSheets().at(0).views.at(3).letter, "А");
    // Turned and overlaid: the centre of the bounds stays at the trace.
    DrawingDocument turned = sliceSheet(font, true, 90.0, 20.0);
    ASSERT_TRUE(turned.update(m, cache).ok());
    const ComputedView& tv = turned.computedSheets().at(0).views.at(2);
    views::Box2 tb;
    for (const auto& region : tv.section->regions)
        for (const auto& loop : region)
            for (const bendcore::drawing_v2::Point2& p : loop) tb.add(tv.sheetView.toSheet(p));
    EXPECT_NEAR(0.5 * (tb.minX + tb.maxX), trace.x, 1e-6);
    EXPECT_NEAR(0.5 * (tb.minY + tb.maxY), trace.y, 1e-6);
    // The overlay follows the parent view at the scale 2:1 (the sheet scale is set): the figure is twice as large on the sheet.
    DrawingDocument big = sliceSheet(font, true, 0.0, 20.0);
    big.sheets()[0].scale = views::ScaleRatio{2, 1};
    ASSERT_TRUE(big.update(m, cache).ok());
    const ComputedView& bv = big.computedSheets().at(0).views.at(2);
    EXPECT_NEAR(bv.sheetView.scale, 2.0, 1e-12);
    auto bigSheets = big.render(font);
    ASSERT_TRUE(bigSheets.ok());
    EXPECT_NEAR(hatchedSheetArea(bigSheets.value()), 1216.0, 1e-1);
}

// Format: the keys are written only when set and are refused in older files; validation.
TEST(SectionsLevel2DocSlice, KeysAreWrittenWhenSetRefusedInOlderFilesAndValidated) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    const std::string plainText = sliceSheet(font, false, 0.0).toJson().value();
    EXPECT_EQ(plainText.find("sectionOverlay"), std::string::npos) << "the default is not written";
    EXPECT_EQ(plainText.find("sectionRotation"), std::string::npos);
    EXPECT_NE(plainText.find("\"slice\""), std::string::npos);
    DrawingDocument d = sliceSheet(font, true, 90.0);
    const std::string text = d.toJson().value();
    EXPECT_NE(text.find("sectionOverlay"), std::string::npos);
    EXPECT_NE(text.find("sectionRotation"), std::string::npos);
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    const ViewDef& v = back.value().sheets()[0].views[2];
    EXPECT_TRUE(v.sectionOverlay);
    EXPECT_DOUBLE_EQ(v.sectionRotation, 90.0);
    EXPECT_EQ(back.value().toJson().value(), text);
    for (const char* key : {"sectionOverlay", "sectionRotation"}) {
        auto old = nlohmann::json::parse(text);
        old["version"] = DrawingDocument::kFmtSectionsStage - 1;
        // Only one of the keys stays in the older file: the other one is removed.
        for (auto& sheet : old["sheets"])
            for (auto& jv : sheet["views"]) {
                if (std::string(key) == "sectionOverlay") jv.erase("sectionRotation");
                else jv.erase("sectionOverlay");
            }
        auto refused = DrawingDocument::fromJson(old.dump());
        ASSERT_FALSE(refused.ok()) << key;
        EXPECT_NE(refused.error().message.find("format version " + std::to_string(DrawingDocument::kFmtSectionsStage)), std::string::npos) << key;
    }
    // Validation: an overlaid or turned section is a slice; not by a path, not in the projection relation; an overlay has no own position
    // or scale; the angle is within 360 degrees; the keys belong to a section view.
    DrawingDocument cut = sliceSheet(font, true, 0.0);
    cut.sheets()[0].views[2].sectionKind = views::SectionKind::Cut;
    EXPECT_FALSE(cut.validate().ok());
    DrawingDocument path = sliceSheet(font, false, 90.0);
    path.sheets()[0].views[2].sectionPath = kPlatePath;
    EXPECT_FALSE(path.validate().ok());
    DrawingDocument side = sliceSheet(font, false, 90.0);
    side.sheets()[0].views[2].side = views::SheetSide::Below;
    EXPECT_FALSE(side.validate().ok());
    DrawingDocument placed = sliceSheet(font, true, 0.0);
    placed.sheets()[0].views[2].position = bendcore::drawing_v2::Point2{100, 100};
    EXPECT_FALSE(placed.validate().ok());
    DrawingDocument scaled = sliceSheet(font, true, 0.0);
    scaled.sheets()[0].views[2].scale = views::ScaleRatio{2, 1};
    EXPECT_FALSE(scaled.validate().ok());
    DrawingDocument huge = sliceSheet(font, false, 400.0);
    EXPECT_FALSE(huge.validate().ok());
    DrawingDocument notSection = sliceSheet(font, false, 0.0);
    notSection.sheets()[0].views[1].sectionOverlay = true;
    EXPECT_FALSE(notSection.validate().ok());
    DrawingDocument onOverlay = sliceSheet(font, true, 0.0);
    ViewDef second = view("S2", ViewKind::Section);
    second.parent = "S";
    second.markView = "S";
    second.sectionKind = views::SectionKind::Slice;
    second.sectionOverlay = true;
    second.centerLines = false;
    onOverlay.sheets()[0].views.push_back(second);
    EXPECT_FALSE(onOverlay.validate().ok());
}

// A1d (the finding of A1c): an anchor that holds a point of the model is projected through the segment of a broken section whose strip
// contains the point, not through the frame of the first segment. Plate 100 x 60 x 10, holes 8 at (15, 15), (85, 15), (15, 45), (85, 45);
// path (-5, 30) -> (85, 30) -> (85, 65). Segment 1: plane y = 30 (strip x + y - 115 <= 0, figure 85 x 10 = 850); segment 2: plane x = 85
// through the axes of the holes x = 85, strip y >= 30 in the figure: 30 x 10 - 8 x 10 = 220, the picture starts at x = 85 and the
// axis of the hole (85, 45) stands at 45 + 55 = 100 (shift 55 = -5 + 90 - 30). A seed 8 mm left of the axis of that hole lies in the piece
// x 85...96 (11 x 10 = 110 mm2); the wrong projection (frame of segment 1) would put it to x = 77 of the first figure.
TEST(SectionsLevel2DocBroken, AnAnchorOnTheSecondSegmentIsProjectedThroughItsOwnFrame) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = modelitems::plate();
    ModelSnapshot m = plateSnapshot(*part);
    DrawingDocument d = brokenSheet(font, {{-5, 30}, {85, 30}, {85, 65}});
    SectionHatchItem none;
    none.id = "SH1";
    none.view = "S";
    none.target = SectionHatchTarget::Seed;
    const auto hole = cylinderFace(m, 4.0, {85, 45, 0}, {0, 0, 1});
    ASSERT_TRUE(hole.has_value());
    none.seed = AreaHatchSeed{anchorOn(m, bendcore::modeling::ElementKind::Face, hole, annotations::AnchorKind::Center), {-8, 0}};
    none.hatched = false;
    d.sheets()[0].sectionHatches.push_back(none);
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    EXPECT_TRUE(upd.value().dangling.empty()) << (upd.value().dangling.empty() ? "" : upd.value().dangling.front());
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    EXPECT_NEAR(cv.section->sectionArea, 850.0 + 220.0, 1e-6);
    EXPECT_EQ(cv.section->view.alternatives.size(), 2u);
    EXPECT_NEAR(cv.hatchedAreaMm2(), 1070.0 - 110.0, 1e-6);
    // The first segment is unchanged: path (-5, 15) -> (50, 15) -> (50, 45) cuts the hole (15, 15) through its axis (figure 0...11 and
    // 19...50 of 10 mm, 870 mm2 with the second plane); the seed 8 mm left of the axis is in the piece 11 x 10 = 110 mm2.
    DrawingDocument first = brokenSheet(font, kPlatePath);
    SectionHatchItem other = none;
    other.seed = AreaHatchSeed{anchorOn(m, bendcore::modeling::ElementKind::Face, cylinderFace(m, 4.0, {15, 15, 0}, {0, 0, 1}), annotations::AnchorKind::Center), {-8, 0}};
    first.sheets()[0].sectionHatches.push_back(other);
    auto upd1 = first.update(m, cache);
    ASSERT_TRUE(upd1.ok()) << upd1.error().message;
    EXPECT_TRUE(upd1.value().dangling.empty()) << (upd1.value().dangling.empty() ? "" : upd1.value().dangling.front());
    EXPECT_NEAR(first.computedSheets().at(0).views.at(2).hatchedAreaMm2(), 870.0 - 110.0, 1e-6);
}

// ---------------------------------------------------------------------------------------------------------------------
// A1e: half view and half section (ViewDef::halfSection). Reference (closed form): a bushing with outer radius Ro = 20, bore radius
// Ri = 10, length 30 (axis Z, the front view looks along +Y: x to the right, z up): the figure of the half section is
// (Ro - Ri) * 30 = 300 mm2 (the full section is 600); at Ri = 12 it is 8 * 30 = 240; the outline lies at x = +-20, the bore line of the
// section half at x = +10 (on the sheet at the axis + 10 mm at 1:1), x = -10 is not drawn.
// ---------------------------------------------------------------------------------------------------------------------
namespace {

std::unique_ptr<PartDocument> bushingPart(double inner = 10.0) {
    auto doc = std::make_unique<PartDocument>(partRegistry());
    setVar(*doc, "Ro", 20);
    setVar(*doc, "Ri", inner);
    SketchBuilder ring;
    ring.fixedCircle("0", "0", "Ro");
    ring.fixedCircle("0", "0", "Ri");
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Ring";
    sk.options = {{"plane", "XY"}};
    sk.sketch = ring.build();
    add(*doc, sk);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "30"}};
    ex.links = {{"sketch", "Ring"}};
    add(*doc, ex);
    RebuildReport rep = doc->rebuild();
    EXPECT_TRUE(rep.failed.empty()) << (rep.failed.empty() ? "" : rep.failed.front());
    return doc;
}

// One sheet 1:1 with the front view of the part alone (hidden lines switched on, as by default).
DrawingDocument halfSheet(const TrueTypeFont* font, std::optional<views::HalfSection> half) {
    DrawingDocument d = modelitems::frontAndTop();
    d.setFont(font);
    SheetDef& sd = d.sheets()[0];
    sd.scale = views::ScaleRatio{1, 1};
    sd.views.resize(1);
    sd.views[0].halfSection = half;
    return d;
}

}  // namespace

TEST(SectionsLevel2DocHalf, TheBushingIsHalfViewHalfSectionAtTheScaleOfTheSheet) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = bushingPart();
    ModelSnapshot m = plateSnapshot(*part);
    views::ViewCache cache;
    DrawingDocument whole = halfSheet(font, std::nullopt);
    ASSERT_TRUE(whole.update(m, cache).ok());
    auto wholeSheets = whole.render(font);
    ASSERT_TRUE(wholeSheets.ok());
    EXPECT_GT(countLines(wholeSheets.value()[0], LineType::Dashed), 0u) << "the whole view shows the bore with hidden lines";

    DrawingDocument d = halfSheet(font, views::HalfSection{{0, 0, 0}, false, false});
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(0);
    ASSERT_TRUE(cv.section);
    EXPECT_NEAR(cv.section->sectionArea, 300.0, 1e-6);
    EXPECT_NEAR(cv.hatchedAreaMm2(), 300.0, 1e-6);
    ASSERT_TRUE(cv.halfSectionAxis.has_value());
    const bendcore::drawing_v2::Point2 axisAt = cv.sheetView.toSheet({0, 0});
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const Drawing& sheet = sheets.value()[0];
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 300.0, 1e-2);
    EXPECT_EQ(countLines(sheet, LineType::Dashed), 0u) << "no hidden lines on either half";
    // The boundary of the halves: one chain line (two halves drawn from the middle) on the axis, the automatic axis of the cylinder is
    // not drawn over it.
    int chainOnAxis = 0;
    for (const Entity& e : sheet.entities())
        if (const auto* l = std::get_if<LineSeg>(&e.geometry))
            if (e.lineType == LineType::DashDotThin && std::abs(l->a.x - axisAt.x) < 1e-6 && std::abs(l->b.x - axisAt.x) < 1e-6) ++chainOnAxis;
    EXPECT_EQ(chainOnAxis, 2);
    // Export: the vertical outline in the DXF at the axis +-20 mm (1:1), the bore line at +10 only.
    const std::string dir = dv2test::outPath("sections_level2_doc");
    std::filesystem::create_directories(dir);
    ASSERT_TRUE(saveToFile(dir + "/half_section.dxf", writeDxf(sheet).value()).ok());
    const DxfContent dxf = readDxf(dir + "/half_section.dxf");
    auto verticalAt = [&](double dx) {
        int n = 0;
        for (const auto& l : dxf.lines)
            if (l.layer == "VISIBLE" && std::abs(l.x0 - (axisAt.x + dx)) < 1e-3 && std::abs(l.x1 - (axisAt.x + dx)) < 1e-3 && std::abs(l.y1 - l.y0) > 1.0) ++n;
        return n;
    };
    EXPECT_GE(verticalAt(20.0), 1);
    EXPECT_GE(verticalAt(-20.0), 1);
    EXPECT_GE(verticalAt(10.0), 1);
    EXPECT_EQ(verticalAt(-10.0), 0);
    auto pdf = writePdf(sheet, PdfOptions{});
    ASSERT_TRUE(pdf.ok());
    EXPECT_EQ(pdf.value().rfind("%PDF-", 0), 0u);
    EXPECT_NE(writeSvg(sheet, SvgOptions{}).value(), writeSvg(wholeSheets.value()[0], SvgOptions{}).value());
    // The cache of the sections: the same document is not computed twice.
    ASSERT_TRUE(d.update(m, cache).ok());
    EXPECT_TRUE(d.computedSheets().at(0).views.at(0).fromCache);
    // The view follows the model: the bore 10 -> 12 gives (20 - 12) * 30 = 240.
    auto bigger = bushingPart(12.0);
    ModelSnapshot m2 = plateSnapshot(*bigger);
    ASSERT_TRUE(d.update(m2, cache).ok());
    EXPECT_NEAR(d.computedSheets().at(0).views.at(0).section->sectionArea, 240.0, 1e-6);
    // The other side and a horizontal axis change the figure, not its area.
    DrawingDocument left = halfSheet(font, views::HalfSection{{0, 0, 0}, false, true});
    ASSERT_TRUE(left.update(m, cache).ok());
    const Figure lf = figureOf(*left.computedSheets().at(0).views.at(0).section);
    EXPECT_NEAR(lf.minX, -20.0, 1e-6);
    EXPECT_NEAR(lf.maxX, -10.0, 1e-6);
    EXPECT_NEAR(lf.area, 300.0, 1e-6);
}

TEST(SectionsLevel2DocHalf, TheKeyIsWrittenWhenSetRefusedInOlderFilesAndValidated) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    EXPECT_EQ(halfSheet(font, std::nullopt).toJson().value().find("halfSection"), std::string::npos) << "the default is not written";
    DrawingDocument d = halfSheet(font, views::HalfSection{{1, 2, 3}, true, true});
    const std::string text = d.toJson().value();
    EXPECT_NE(text.find("halfSection"), std::string::npos);
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    const auto& h = back.value().sheets()[0].views[0].halfSection;
    ASSERT_TRUE(h.has_value());
    EXPECT_DOUBLE_EQ(h->point.x, 1.0);
    EXPECT_DOUBLE_EQ(h->point.y, 2.0);
    EXPECT_DOUBLE_EQ(h->point.z, 3.0);
    EXPECT_TRUE(h->horizontal);
    EXPECT_TRUE(h->flip);
    EXPECT_EQ(back.value().toJson().value(), text);
    // Defaults of the two flags are not written.
    const std::string plain = halfSheet(font, views::HalfSection{{0, 0, 0}, false, false}).toJson().value();
    EXPECT_EQ(plain.find("horizontal"), std::string::npos);
    EXPECT_EQ(plain.find("flip"), std::string::npos);
    auto old = nlohmann::json::parse(text);
    old["version"] = DrawingDocument::kFmtSectionsStage - 1;
    auto refused = DrawingDocument::fromJson(old.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("format version " + std::to_string(DrawingDocument::kFmtSectionsStage)), std::string::npos);
    // Validation: a base or a projected view, a finite point, no local sections on the same view.
    DrawingDocument onSection = sliceSheet(font, false, 0.0);
    onSection.sheets()[0].views[2].halfSection = views::HalfSection{{0, 0, 0}, false, false};
    EXPECT_FALSE(onSection.validate().ok());
    DrawingDocument nan = halfSheet(font, views::HalfSection{{std::nan(""), 0, 0}, false, false});
    EXPECT_FALSE(nan.validate().ok());
    DrawingDocument local = halfSheet(font, views::HalfSection{{0, 0, 0}, false, false});
    views::LocalSection ls;
    ls.boundary.points = {{0, 0}, {10, 0}, {10, 10}};
    ls.depth = 5;
    local.sheets()[0].views[0].localSections.push_back(ls);
    EXPECT_FALSE(local.validate().ok());
    DrawingDocument projected = modelitems::frontAndTop();
    projected.sheets()[0].views[1].halfSection = views::HalfSection{{0, 0, 0}, true, false};
    EXPECT_TRUE(projected.validate().ok()) << projected.validate().error().message;
}

// ---------------------------------------------------------------------------------------------------------------------
// A1f: local sections on a section and on an axonometric view, the line of the boundary with breaks, the cutaway of a quarter.
// References (closed form): a plate 100 x 100 x H, the section by the plane y = 50 (the front half is removed, the figure is 100 * H =
// 4000 at H = 40, 6000 at H = 60); a pocket 40 x 20 (view x in [20, 60], z in [10, 30]) 10 mm behind the plane keeps the total
// figure (4000: the plane figure with the hole 3200 and the floor 800). A cube 100 in the isometric view, a square pocket 10 x 10
// at the nearest corner, depth 30: the floor is parallel to the view, the figure is 100 (not 100 / sqrt(3) = 57.735). A cylinder
// R = 20, H = 30 cut by the wedge x >= 0, y <= 0: each face is 600 (1200), on the isometry 600 / sqrt(3) = 346.41 each.
// ---------------------------------------------------------------------------------------------------------------------
namespace {

std::unique_ptr<PartDocument> plateBox(int height) {
    auto doc = std::make_unique<PartDocument>(partRegistry());
    add(*doc, {"Box", "Plate", "", {{"length", "100"}, {"width", "100"}, {"height", std::to_string(height)}}, {}, {}, false});
    return doc;
}

std::unique_ptr<PartDocument> cylinderPart() {
    auto doc = std::make_unique<PartDocument>(partRegistry());
    setVar(*doc, "Ro", 20);
    SketchBuilder disc;
    disc.fixedCircle("0", "0", "Ro");
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Disc";
    sk.options = {{"plane", "XY"}};
    sk.sketch = disc.build();
    add(*doc, sk);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "30"}};
    ex.links = {{"sketch", "Disc"}};
    add(*doc, ex);
    RebuildReport rep = doc->rebuild();
    EXPECT_TRUE(rep.failed.empty()) << (rep.failed.empty() ? "" : rep.failed.front());
    return doc;
}

// F, T and the section S (a cut by the plane y = 50 seen from the front) with one pocket; 1:1.
DrawingDocument pocketSheet(const TrueTypeFont* font, views::BreakStyle style) {
    DrawingDocument d = modelitems::frontAndTop();
    d.setFont(font);
    SheetDef& sd = d.sheets()[0];
    sd.scale = views::ScaleRatio{1, 1};
    ViewDef sec = view("S", ViewKind::Section);
    sec.parent = "T";
    sec.markView = "T";
    sec.planePoint = {0, 50, 0};
    sec.centerLines = false;
    sec.scale = views::ScaleRatio{1, 1};
    views::LocalSection c;
    c.boundary.points = {{20, 10}, {60, 10}, {60, 30}, {20, 30}};
    c.depth = 10.0;
    c.breakStyle = style;
    sec.localSections.push_back(c);
    sd.views.push_back(sec);
    return d;
}

// F, T and the axonometric view A (isometric, 1:1) with the wedge x >= 0, y <= 0 cut out.
DrawingDocument cutawaySheet(const TrueTypeFont* font) {
    DrawingDocument d = modelitems::frontAndTop();
    d.setFont(font);
    SheetDef& sd = d.sheets()[0];
    sd.scale = views::ScaleRatio{1, 1};
    ViewDef ax = view("A", ViewKind::Axonometric);
    ax.parent = "F";
    ax.scale = views::ScaleRatio{1, 1};
    ax.cutaway = views::Cutaway{{0, 0, 0}, {1, 0, 0}, {0, -1, 0}};
    sd.views.push_back(ax);
    return d;
}

double lengthOfPolyline(const Polyline& p) {
    double s = 0;
    for (std::size_t i = 0; i + 1 < p.points.size(); ++i)
        s += std::hypot(p.points[i + 1].x - p.points[i].x, p.points[i + 1].y - p.points[i].y);
    return s;
}

}  // namespace

TEST(SectionsLevel2DocLocal, PocketOnASectionIsHatchedWithItsFloorAndFollowsTheModel) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = plateBox(40);
    ModelSnapshot m = plateSnapshot(*part);
    views::ViewCache cache;
    DrawingDocument wavy = pocketSheet(font, views::BreakStyle::Wavy);
    ASSERT_TRUE(wavy.validate().ok()) << wavy.validate().error().message;
    auto upd = wavy.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = wavy.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cv.section);
    EXPECT_NEAR(cv.section->sectionArea, 4000.0, 1e-6);
    EXPECT_EQ(cv.section->regions.size(), 2u);
    auto sheets = wavy.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 4000.0, 1e-2) << "the plane figure with the hole 3200 and the floor 800";
    EXPECT_GE(countLines(sheets.value()[0], LineType::SolidWavy), 1u);
    EXPECT_EQ(countLines(sheets.value()[0], LineType::SolidThinZigzag), 0u);
    // The zigzag boundary: lines with breaks instead of the wavy ones; a closed run of 120 mm has 4 breaks, 6.84 mm longer each.
    DrawingDocument zig = pocketSheet(font, views::BreakStyle::Zigzag);
    ASSERT_TRUE(zig.update(m, cache).ok());
    auto zigSheets = zig.render(font);
    ASSERT_TRUE(zigSheets.ok()) << zigSheets.error().message;
    const Drawing& zs = zigSheets.value()[0];
    EXPECT_EQ(countLines(zs, LineType::SolidWavy), 0u);
    EXPECT_GE(countLines(zs, LineType::SolidThinZigzag), 1u);
    EXPECT_NEAR(hatchedSheetArea(zigSheets.value()), 4000.0, 1e-2) << "the hatching does not depend on the line of the boundary";
    double zigLength = 0;
    for (const Entity& e : zs.entities())
        if (e.lineType == LineType::SolidThinZigzag)
            if (const auto* p = std::get_if<Polyline>(&e.geometry)) zigLength += lengthOfPolyline(*p);
    EXPECT_GT(zigLength, 120.0 + 3.0 * 6.8);
    EXPECT_LT(zigLength, 120.0 + 4.0 * 6.9);
    // Export: the polylines reach the DXF, PDF and SVG.
    const std::string dir = dv2test::outPath("sections_level2_doc");
    std::filesystem::create_directories(dir);
    ASSERT_TRUE(saveToFile(dir + "/local_section_zigzag.dxf", writeDxf(zs).value()).ok());
    std::size_t polys = 0;
    for (const Entity& e : zs.entities()) polys += std::holds_alternative<Polyline>(e.geometry) ? 1u : 0u;
    const std::string dxfText = writeDxf(zs).value();
    std::size_t at = 0, inDxf = 0;
    while ((at = dxfText.find("LWPOLYLINE", at)) != std::string::npos) {
        ++inDxf;
        at += 10;
    }
    EXPECT_GE(inDxf, polys);
    auto pdf = writePdf(zs, PdfOptions{});
    ASSERT_TRUE(pdf.ok());
    EXPECT_EQ(pdf.value().rfind("%PDF-", 0), 0u);
    EXPECT_NE(writeSvg(zs, SvgOptions{}).value(), writeSvg(sheets.value()[0], SvgOptions{}).value());
    // The cache: the same document is not computed twice.
    ASSERT_TRUE(zig.update(m, cache).ok());
    EXPECT_TRUE(zig.computedSheets().at(0).views.at(2).fromCache);
    // The section follows the model: the height 40 -> 60 gives 100 * 60 = 6000 (the pocket stays inside).
    auto taller = plateBox(60);
    ModelSnapshot m2 = plateSnapshot(*taller);
    ASSERT_TRUE(wavy.update(m2, cache).ok());
    EXPECT_NEAR(wavy.computedSheets().at(0).views.at(2).section->sectionArea, 6000.0, 1e-6);
}

TEST(SectionsLevel2DocLocal, TheKeysAreWrittenWhenSetRefusedInOlderFilesAndValidated) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    const std::string wavyText = pocketSheet(font, views::BreakStyle::Wavy).toJson().value();
    EXPECT_EQ(wavyText.find("breakStyle"), std::string::npos) << "the default is not written";
    const std::string text = pocketSheet(font, views::BreakStyle::Zigzag).toJson().value();
    EXPECT_EQ(nlohmann::json::parse(text)["sheets"][0]["views"][2]["localSections"][0]["breakStyle"], "zigzag");
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    ASSERT_EQ(back.value().sheets()[0].views[2].localSections.size(), 1u);
    EXPECT_EQ(back.value().sheets()[0].views[2].localSections[0].breakStyle, views::BreakStyle::Zigzag);
    EXPECT_EQ(back.value().toJson().value(), text);
    auto old = nlohmann::json::parse(text);
    old["version"] = DrawingDocument::kFmtSectionsStage - 1;
    auto refused = DrawingDocument::fromJson(old.dump());
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("format version " + std::to_string(DrawingDocument::kFmtSectionsStage)), std::string::npos);
    // A wavy local section on a section is refused in a file of an older version too (before v9 only base and projected views had it).
    auto oldWavy = nlohmann::json::parse(wavyText);
    oldWavy["version"] = DrawingDocument::kFmtSectionsStage - 1;
    auto refusedWavy = DrawingDocument::fromJson(oldWavy.dump());
    ASSERT_FALSE(refusedWavy.ok());
    EXPECT_NE(refusedWavy.error().message.find("format version " + std::to_string(DrawingDocument::kFmtSectionsStage)), std::string::npos);
    auto bad = nlohmann::json::parse(text);
    bad["sheets"][0]["views"][2]["localSections"][0]["breakStyle"] = "curly";
    EXPECT_FALSE(DrawingDocument::fromJson(bad.dump()).ok());
    // Validation: a slice, a stepped section and a detail do not take local sections; a cutaway excludes them.
    DrawingDocument slice = pocketSheet(font, views::BreakStyle::Wavy);
    slice.sheets()[0].views[2].sectionKind = views::SectionKind::Slice;
    EXPECT_FALSE(slice.validate().ok());
    DrawingDocument stepped = pocketSheet(font, views::BreakStyle::Wavy);
    stepped.sheets()[0].views[2].stepPoints = {{0, 50, 0}, {0, 60, 0}};
    EXPECT_FALSE(stepped.validate().ok());
    DrawingDocument detail = pocketSheet(font, views::BreakStyle::Wavy);
    detail.sheets()[0].views[2].kind = ViewKind::Detail;
    EXPECT_FALSE(detail.validate().ok());
    DrawingDocument both = pocketSheet(font, views::BreakStyle::Wavy);
    both.sheets()[0].views[2].cutaway = views::Cutaway{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    EXPECT_FALSE(both.validate().ok());
}

TEST(SectionsLevel2DocLocal, PocketOnAnAxonometricViewKeepsAFloorParallelToTheView) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = plateBox(100);
    ModelSnapshot m = plateSnapshot(*part);
    views::ViewCache cache;
    DrawingDocument d = modelitems::frontAndTop();
    d.setFont(font);
    SheetDef& sd = d.sheets()[0];
    sd.scale = views::ScaleRatio{1, 1};
    ViewDef ax = view("A", ViewKind::Axonometric);
    ax.parent = "F";
    ax.scale = views::ScaleRatio{1, 1};
    sd.views.push_back(ax);
    ASSERT_TRUE(d.update(m, cache).ok());
    const views::ViewFrame frame = d.computedSheets().at(0).views.at(2).sheetView.view.frame;
    const bendcore::drawing_v2::Point2 corner = frame.project({100, 0, 100});  // the corner nearest to the viewer
    views::LocalSection c;
    c.boundary.points = {{corner.x - 5, corner.y - 5}, {corner.x + 5, corner.y - 5}, {corner.x + 5, corner.y + 5}, {corner.x - 5, corner.y + 5}};
    c.depth = 30.0;
    c.breakStyle = views::BreakStyle::Zigzag;
    d.sheets()[0].views[2].localSections.push_back(c);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cv.section);
    EXPECT_NEAR(cv.section->sectionArea, 100.0, 1e-6) << "the floor is parallel to the view: not 100 / sqrt(3) = 57.735";
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 100.0 * cv.sheetView.scale * cv.sheetView.scale, 1e-2);
    EXPECT_GE(countLines(sheets.value()[0], LineType::SolidThinZigzag), 1u);
    // The second update of the same document comes from the cache.
    ASSERT_TRUE(d.update(m, cache).ok());
    EXPECT_TRUE(d.computedSheets().at(0).views.at(2).fromCache);
}

TEST(SectionsLevel2DocCutaway, QuarterOfACylinderOnTheIsometryIsHatchedAlongTheDiagonals) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = cylinderPart();
    ModelSnapshot m = plateSnapshot(*part);
    views::ViewCache cache;
    DrawingDocument d = cutawaySheet(font);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(2);
    ASSERT_TRUE(cv.section);
    EXPECT_NEAR(cv.section->sectionArea, 1200.0, 1e-6);
    ASSERT_EQ(cv.section->regions.size(), 2u);
    const double s = cv.sheetView.scale;
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 2.0 * 600.0 / std::sqrt(3.0) * s * s, 1e-1);
    // The hatching lines of the two faces run at 30 and 60 degrees (the diagonals x + z and y + z of the isometry).
    std::set<int> angles;
    for (const Entity& e : sheets.value()[0].entities())
        if (const auto* h = std::get_if<Hatch>(&e.geometry)) angles.insert(int(std::lround(h->angleDeg)));
    EXPECT_TRUE(angles.count(30)) << "the face of the plane y = 0";
    EXPECT_TRUE(angles.count(60)) << "the face of the plane x = 0";
    // The file: written when set, read back, refused in an older version, validated.
    const std::string text = d.toJson().value();
    EXPECT_NE(text.find("cutaway"), std::string::npos);
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    ASSERT_TRUE(back.value().sheets()[0].views[2].cutaway.has_value());
    EXPECT_DOUBLE_EQ(back.value().sheets()[0].views[2].cutaway->b.y, -1.0);
    EXPECT_EQ(back.value().toJson().value(), text);
    auto old = nlohmann::json::parse(text);
    old["version"] = DrawingDocument::kFmtSectionsStage - 1;
    EXPECT_FALSE(DrawingDocument::fromJson(old.dump()).ok());
    DrawingDocument skew = cutawaySheet(font);
    skew.sheets()[0].views[2].cutaway->b = {1, 1, 0};
    EXPECT_FALSE(skew.validate().ok());
    DrawingDocument onDetail = cutawaySheet(font);
    onDetail.sheets()[0].views[2].kind = ViewKind::Detail;
    EXPECT_FALSE(onDetail.validate().ok());
    // A wedge turned away from the viewer is refused by the update; cached the second time; the radius follows the model.
    ASSERT_TRUE(d.update(m, cache).ok());
    EXPECT_TRUE(d.computedSheets().at(0).views.at(2).fromCache);
    DrawingDocument away = cutawaySheet(font);
    away.sheets()[0].views[2].cutaway = views::Cutaway{{0, 0, 0}, {-1, 0, 0}, {0, -1, 0}};
    EXPECT_FALSE(away.update(m, cache).ok());
    const std::string dir = dv2test::outPath("sections_level2_doc");
    std::filesystem::create_directories(dir);
    ASSERT_TRUE(saveToFile(dir + "/cutaway_quarter.dxf", writeDxf(sheets.value()[0]).value()).ok());
}

// ---------------------------------------------------------------------------------------------------------------------
// W2-4 (docs/drawing/SECTIONS_LEVEL2.md, section 13): manual hatching of the figures of a half section, of a local section and of a
// cutaway; the diameter with one arrow on a half section; export files read back; projection relation and automatic dimensioning of a
// broken section; overlaid section on a section, an axonometric and a detail view. References are closed-form values: bushing
// Ro = 20, Ri = 10, H = 30 (figure of the half section 300 mm2), cylinder R = 20, H = 30 (face 20 x 30 = 600, on the isometry
// 600 / sqrt(3)), disc D = 100, H = 10 with two holes D = 10 (broken section 800 mm2, width 100, axes 55 apart), angle 40 x 40 x 4
// (304 mm2).
// ---------------------------------------------------------------------------------------------------------------------
namespace {

SectionHatchItem hatchItem(const std::string& id, const std::string& view, SectionHatchTarget target) {
    SectionHatchItem h;
    h.id = id;
    h.view = view;
    h.target = target;
    return h;
}

std::vector<double> hatchAnglesOf(const Drawing& d) {
    std::set<int> a;
    for (const Entity& e : d.entities())
        if (const auto* h = std::get_if<Hatch>(&e.geometry)) a.insert(int(std::lround(h->angleDeg)));
    return {a.begin(), a.end()};
}

// Disc D = 100 x 10 with holes D = 10 at radius 20 (0 degrees) and radius 35 (120 degrees).
std::unique_ptr<PartDocument> discPart() {
    auto doc = std::make_unique<PartDocument>(partRegistry());
    SketchBuilder disc;
    disc.fixedCircle("0", "0", "50");
    disc.fixedCircle("20", "0", "5");
    disc.fixedCircle(std::to_string(35.0 * std::cos(2.0 * M_PI / 3.0)), std::to_string(35.0 * std::sin(2.0 * M_PI / 3.0)), "5");
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Disc";
    sk.options = {{"plane", "XY"}};
    sk.sketch = disc.build();
    add(*doc, sk);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "10"}};
    ex.links = {{"sketch", "Disc"}};
    add(*doc, ex);
    RebuildReport rep = doc->rebuild();
    EXPECT_TRUE(rep.failed.empty()) << (rep.failed.empty() ? "" : rep.failed.front());
    return doc;
}

std::vector<bendcore::drawing_v2::Point2> discPathPoints() {
    return {{50, 0}, {0, 0}, {50.0 * std::cos(2.0 * M_PI / 3.0), 50.0 * std::sin(2.0 * M_PI / 3.0)}};
}

// Independent reading of the exported files by third-party libraries (ezdxf, pypdf, the XML parser of Python), when
// BENDCORE_PYTHON_EZDXF is set. Returns the report of the script (JSON) or a null value when the check is skipped.
nlohmann::json pythonRead(const std::string& stem) {
    const char* py = std::getenv("BENDCORE_PYTHON_EZDXF");
    if (!py || !*py) return nullptr;
    const std::string script = R"PY(
import sys, json, math, xml.etree.ElementTree as ET
import ezdxf, pypdf
stem = sys.argv[1]
doc = ezdxf.readfile(stem + '.dxf')
lines = {}
for e in doc.modelspace().query('LINE'):
    a, b = e.dxf.start, e.dxf.end
    ang = int(round(math.degrees(math.atan2(b.y - a.y, b.x - a.x)))) % 180
    lay = lines.setdefault(e.dxf.layer, {})
    lay[str(ang)] = lay.get(str(ang), 0) + 1
pdf = pypdf.PdfReader(stem + '.pdf')
box = pdf.pages[0].mediabox
svg = ET.parse(stem + '.svg').getroot()
ns = '{http://www.w3.org/2000/svg}'
vb = [float(v) for v in svg.get('viewBox').split()]
sl = {}
for g in svg.iter(ns + 'g'):
    if g.get('class') != 'hatch':
        continue
    for l in g.iter(ns + 'line'):
        x1, y1, x2, y2 = (float(l.get(k)) for k in ('x1', 'y1', 'x2', 'y2'))
        ang = int(round(math.degrees(math.atan2(y1 - y2, x2 - x1)))) % 180
        sl[str(ang)] = sl.get(str(ang), 0) + 1
print(json.dumps({'errors': len(doc.audit().errors), 'dxf': lines, 'pages': len(pdf.pages),
                  'mm': [float(box.width) * 25.4 / 72, float(box.height) * 25.4 / 72], 'text': pdf.pages[0].extract_text(),
                  'viewBox': vb[2:], 'svg': sl}))
)PY";
    const std::string sp = dv2test::outPath("drawing_sections_w24_read.py");
    EXPECT_TRUE(saveToFile(sp, script).ok());
    int code = 0;
    const std::string out = dv2test::runCommand(std::string(py) + " " + sp + " '" + stem + "'", &code);
    EXPECT_EQ(code, 0) << out;
    if (code != 0) return nullptr;
    return nlohmann::json::parse(out);
}

// Writes PDF, DXF and SVG of the sheet; reads them back with the parsers of the tests and (optionally) with ezdxf and pypdf.
struct Exported {
    DxfContent dxf;
    std::string svg;
    nlohmann::json third;
};
Exported exportSheet(const Drawing& sheet, const std::string& name, const TrueTypeFont* font) {
    const std::string dir = dv2test::outPath("sections_w24_doc");
    std::filesystem::create_directories(dir);
    const std::string stem = dir + "/" + name;
    PdfOptions po;
    po.font = font;
    SvgOptions so;
    so.font = font;
    auto pdf = writePdf(sheet, po);
    auto dxf = writeDxf(sheet);
    auto svg = writeSvg(sheet, so);
    EXPECT_TRUE(pdf.ok() && dxf.ok() && svg.ok());
    EXPECT_TRUE(saveToFile(stem + ".pdf", pdf.value()).ok());
    EXPECT_TRUE(saveToFile(stem + ".dxf", dxf.value()).ok());
    EXPECT_TRUE(saveToFile(stem + ".svg", svg.value()).ok());
    EXPECT_NO_THROW(dv2test::parsePdf(pdf.value()));
    Exported x{readDxf(stem + ".dxf"), svg.value(), pythonRead(stem)};
    if (!x.third.is_null()) {
        EXPECT_EQ(x.third["errors"], 0) << name;
        EXPECT_EQ(x.third["pages"], 1) << name;
        EXPECT_NEAR(x.third["mm"][0].get<double>(), sheet.sheet().widthMm, 0.1) << name;
        EXPECT_NEAR(x.third["mm"][1].get<double>(), sheet.sheet().heightMm, 0.1) << name;
        EXPECT_NEAR(x.third["viewBox"][0].get<double>(), sheet.sheet().widthMm, 1e-6) << name;
    }
    return x;
}

// Number of DXF lines of a layer that run at `angle` degrees (modulo 180).
int linesAt(const DxfContent& d, const std::string& layer, double angle) {
    int n = 0;
    for (const auto& l : d.lines) {
        if (l.layer != layer) continue;
        const double a = std::fmod(std::atan2(l.y1 - l.y0, l.x1 - l.x0) * 180.0 / M_PI + 360.0, 180.0);
        if (std::fabs(a - angle) < 0.01) ++n;
    }
    return n;
}

std::string hatchLayerOf(const Drawing& d) {
    for (const Entity& e : d.entities())
        if (std::holds_alternative<Hatch>(e.geometry)) return e.layer;
    return {};
}

}  // namespace

// Case 3: a half section takes manual hatching; the item follows the model; a hatching that is off leaves no figure.
TEST(SectionsLevel2DocW24, ManualHatchingOfAHalfSectionFollowsTheModel) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = bushingPart();
    ModelSnapshot m = plateSnapshot(*part);
    DrawingDocument d = halfSheet(font, views::HalfSection{{0, 0, 0}, false, false});
    SectionHatchItem item = hatchItem("SH1", "F", SectionHatchTarget::View);
    item.angleDeg = 30.0;
    item.spacing = 3.0;
    d.sheets()[0].sectionHatches.push_back(item);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    ASSERT_TRUE(d.update(m, cache).ok());
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    EXPECT_EQ(hatchAnglesOf(sheets.value()[0]), std::vector<double>{30.0});
    EXPECT_NEAR(hatchedSheetArea(sheets.value()), 300.0, 1e-2);
    const std::string layer = hatchLayerOf(sheets.value()[0]);
    const Exported x = exportSheet(sheets.value()[0], "half_hatch", font);
    EXPECT_GT(linesAt(x.dxf, layer, 30.0), 0);
    EXPECT_EQ(linesAt(x.dxf, layer, 45.0), 0);
    // The file keeps the item; the model changes: 8 x 30 = 240, the angle stays.
    auto back = DrawingDocument::fromJson(d.toJson().value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    ASSERT_EQ(back.value().sheets()[0].sectionHatches.size(), 1u);
    auto bigger = bushingPart(12.0);
    ModelSnapshot m2 = plateSnapshot(*bigger);
    ASSERT_TRUE(d.update(m2, cache).ok());
    auto changed = d.render(font);
    ASSERT_TRUE(changed.ok());
    EXPECT_NEAR(hatchedSheetArea(changed.value()), 240.0, 1e-2);
    EXPECT_EQ(hatchAnglesOf(changed.value()[0]), std::vector<double>{30.0});
    // A seed on a face of the model: the figure x 10...20, z 0...30 holds the point 6 mm above the centre of the outer face.
    SectionHatchItem off = hatchItem("SH2", "F", SectionHatchTarget::Seed);
    const auto outer = cylinderFace(m, 20.0, {0, 0, 0}, {0, 0, 1});
    ASSERT_TRUE(outer.has_value());
    const ComputedView& cv = d.computedSheets().at(0).views.at(0);
    ASSERT_TRUE(cv.section);
    const annotations::Anchor centre = anchorOn(m, ElementKind::Face, outer, annotations::AnchorKind::Center);
    auto binding = annotations::ModelBinding::fromNamedShape(*m.named);
    ASSERT_TRUE(binding.ok());
    auto at = annotations::anchorPoint(centre, binding.value(), cv.sheetView.view);
    ASSERT_TRUE(at.ok()) << at.error().message;
    off.seed = AreaHatchSeed{centre, {15.0 - at.value().x, 15.0 - at.value().y}};
    off.hatched = false;
    DrawingDocument seeded = halfSheet(font, views::HalfSection{{0, 0, 0}, false, false});
    seeded.sheets()[0].sectionHatches.push_back(off);
    auto upd = seeded.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    EXPECT_TRUE(upd.value().dangling.empty()) << (upd.value().dangling.empty() ? "" : upd.value().dangling.front());
    EXPECT_NEAR(seeded.computedSheets().at(0).views.at(0).hatchedAreaMm2(), 0.0, 1e-6);
    auto none = seeded.render(font);
    ASSERT_TRUE(none.ok());
    EXPECT_NEAR(hatchedSheetArea(none.value()), 0.0, 1e-9);
    // Switching the half section off leaves the item without a figure: it is refused, the cleanup removes it.
    DrawingDocument gone = halfSheet(font, std::nullopt);
    gone.sheets()[0].sectionHatches = {hatchItem("SH1", "F", SectionHatchTarget::View), hatchItem("SH2", "F", SectionHatchTarget::View)};
    EXPECT_FALSE(gone.validate().ok());
    EXPECT_EQ(eraseSectionHatchesWithoutFigure(gone.sheets()[0]), 2u);
    EXPECT_TRUE(gone.validate().ok()) << gone.validate().error().message;
    // Two items of one half section have different ids.
    DrawingDocument two = halfSheet(font, views::HalfSection{{0, 0, 0}, false, false});
    SheetDef& s = two.sheets()[0];
    s.sectionHatches.push_back(hatchItem(freshItemId(two, "SH"), "F", SectionHatchTarget::View));
    s.sectionHatches.push_back(hatchItem(freshItemId(two, "SH"), "F", SectionHatchTarget::View));
    EXPECT_NE(s.sectionHatches[0].id, s.sectionHatches[1].id);
    EXPECT_TRUE(two.validate().ok()) << two.validate().error().message;
}

// Case 3: local section (axonometric view) and cutaway.
TEST(SectionsLevel2DocW24, ManualHatchingOfALocalSectionAndOfACutaway) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = cylinderPart();
    ModelSnapshot m = plateSnapshot(*part);
    views::ViewCache cache;
    DrawingDocument d = cutawaySheet(font);
    SectionHatchItem item = hatchItem("SH1", "A", SectionHatchTarget::View);
    item.angleDeg = 75.0;
    d.sheets()[0].sectionHatches.push_back(item);
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    ASSERT_TRUE(d.update(m, cache).ok());
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok());
    EXPECT_EQ(hatchAnglesOf(sheets.value()[0]), std::vector<double>{75.0}) << "the manual angle wins over the diagonals";
    d.sheets()[0].sectionHatches[0].hatched = false;
    ASSERT_TRUE(d.update(m, cache).ok());
    EXPECT_NEAR(d.computedSheets().at(0).views.at(2).hatchedAreaMm2(), 0.0, 1e-6);

    // A pocket 40 x 20 on the section y = 50 of the plate 100 x 100 x 40: the figure stays 4000.
    auto plate = plateBox(40);
    ModelSnapshot pm = plateSnapshot(*plate);
    DrawingDocument p = pocketSheet(font, views::BreakStyle::Wavy);
    p.sheets()[0].views[2].kind = ViewKind::Section;
    SectionHatchItem pocket = hatchItem("SH1", "S", SectionHatchTarget::View);
    pocket.angleDeg = 60.0;
    p.sheets()[0].sectionHatches.push_back(pocket);
    ASSERT_TRUE(p.update(pm, cache).ok());
    auto ps = p.render(font);
    ASSERT_TRUE(ps.ok());
    EXPECT_EQ(hatchAnglesOf(ps.value()[0]), std::vector<double>{60.0});
    EXPECT_NEAR(p.computedSheets().at(0).views.at(2).hatchedAreaMm2(), 4000.0, 1e-6);
}

// Case 2: the diameter with one arrow on the half section (GOST 2.307; not verified): from the axis to the contour, value 2 x 20.
TEST(SectionsLevel2DocW24, HalfDiameterDimensionOnAHalfSection) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto make = [&](double inner) {
        auto part = bushingPart(inner);
        return plateSnapshot(*part);
    };
    ModelSnapshot m = make(10.0);
    DrawingDocument d = halfSheet(font, views::HalfSection{{0, 0, 0}, false, false});
    auto diameter = [&](const std::string& id, double r, double offset) {
        // The axis point: the centre of the cylinder face seen from the side (its circles are seen edge-on).
        const auto axis = cylinderFace(m, r, {0, 0, 0}, {0, 0, 1});
        const auto rim = vertexAt(m, {r, 0, 0});
        EXPECT_TRUE(axis && rim);
        DimensionItem it = dimension(id, "F", annotations::DimensionType::Horizontal,
                                     {anchorOn(m, ElementKind::Face, axis, annotations::AnchorKind::Center),
                                      anchorOn(m, ElementKind::Vertex, rim, annotations::AnchorKind::Point)},
                                     offset);
        it.def.half = true;
        it.def.prefix = "⌀";
        return it;
    };
    d.sheets()[0].dimensions = {diameter("D1", 20.0, -12.0), diameter("D2", 10.0, -24.0)};
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    const ComputedView& cv = d.computedSheets().at(0).views.at(0);
    const double axisX = cv.sheetView.toSheet({0, 0}).x;
    const auto* outer = dimensionResult(d, "S1", "D1");
    const auto* bore = dimensionResult(d, "S1", "D2");
    ASSERT_TRUE(outer && bore);
    EXPECT_EQ(outer->state, annotations::DimensionState::Ok) << outer->reason;
    EXPECT_EQ(bore->state, annotations::DimensionState::Ok) << bore->reason;
    EXPECT_NEAR(outer->value, 40.0, 1e-6);
    EXPECT_EQ(outer->text, "⌀40");
    EXPECT_NEAR(bore->value, 20.0, 1e-6);
    EXPECT_EQ(bore->text, "⌀20");
    ASSERT_EQ(outer->geometry.arrows.size(), 1u);
    ASSERT_EQ(outer->geometry.extensionLines.size(), 1u);
    EXPECT_NEAR(outer->geometry.extensionLines[0].a.x, axisX + 20.0, 1e-6);
    EXPECT_NEAR(outer->geometry.extensionLines[0].b.x, axisX + 20.0, 1e-6);
    // The dimension line runs from the contour past the axis (one arrow at the contour).
    ASSERT_EQ(outer->geometry.dimensionLines.size(), 1u);
    const auto& line = outer->geometry.dimensionLines[0];
    EXPECT_NEAR(std::max(line.a.x, line.b.x), axisX + 20.0, 1e-6);
    EXPECT_LT(std::min(line.a.x, line.b.x), axisX);
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok());
    const Exported x = exportSheet(sheets.value()[0], "half_diameter", font);
    EXPECT_TRUE(hasText(x.dxf, "⌀40"));
    EXPECT_TRUE(hasText(x.dxf, "⌀20"));
    // The model changes: bore 24.
    ModelSnapshot m2 = make(12.0);
    ASSERT_TRUE(d.update(m2, cache).ok());
    EXPECT_NEAR(dimensionResult(d, "S1", "D2")->value, 24.0, 1e-6);
    EXPECT_NEAR(dimensionResult(d, "S1", "D1")->value, 40.0, 1e-6);
}

// Case 4: files of the broken section of the disc, of the overlaid section of the angle and of the quarter cutaway.
TEST(SectionsLevel2DocW24, ExportedFilesOfBrokenOverlaidAndCutawayViewsAreReadBack) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    views::ViewCache cache;
    {
        auto part = discPart();
        ModelSnapshot m = plateSnapshot(*part);
        DrawingDocument d = brokenSheet(font, discPathPoints());
        auto upd = d.update(m, cache);
        ASSERT_TRUE(upd.ok()) << upd.error().message;
        const ComputedView& cv = d.computedSheets().at(0).views.at(2);
        EXPECT_NEAR(cv.hatchedAreaMm2(), 800.0, 1e-6);
        const Figure f = figureOf(*cv.section);
        EXPECT_NEAR(f.maxX - f.minX, 100.0, 1e-6);
        auto sheets = d.render(font);
        ASSERT_TRUE(sheets.ok()) << sheets.error().message;
        const Drawing& sheet = sheets.value()[0];
        EXPECT_NEAR(hatchedSheetArea(sheets.value()), 800.0, 1e-2);
        const std::string layer = hatchLayerOf(sheet);
        const Exported x = exportSheet(sheet, "broken_disc", font);
        // All hatching lines run at 45 degrees and there are as many as the writer of the SVG drew.
        const int n45 = linesAt(x.dxf, layer, 45.0);
        EXPECT_GT(n45, 20);
        // The visible outline of the unrolled figure spans 100 mm on the sheet.
        double lo = 1e9, hi = -1e9;
        const double y = cv.sheetView.toSheet({0, f.minY}).y;
        for (const auto& l : x.dxf.lines)
            if (l.layer == "VISIBLE" && std::fabs(l.y0 - y) < 1e-3 && std::fabs(l.y1 - y) < 1e-3) {
                lo = std::min({lo, l.x0, l.x1});
                hi = std::max({hi, l.x0, l.x1});
            }
        EXPECT_NEAR(hi - lo, 100.0, 1e-3);
        if (!x.third.is_null()) {
            EXPECT_EQ(x.third["dxf"][layer]["45"].get<int>(), n45);
            EXPECT_EQ(x.third["svg"]["45"].get<int>(), n45);
            EXPECT_NE(x.third["text"].get<std::string>().find("А–А"), std::string::npos);
        }
    }
    {
        auto part = angleBar(40, 40);
        ModelSnapshot m = plateSnapshot(*part);
        DrawingDocument d = sliceSheet(font, true, 0.0);
        ASSERT_TRUE(d.update(m, cache).ok());
        const ComputedView& cv = d.computedSheets().at(0).views.at(2);
        const ComputedView& mark = d.computedSheets().at(0).views.at(1);
        // The middle of the bounds of the figure lies at the projection of the point of the plane on the marking view.
        const Figure f = figureOf(*cv.section);
        const auto at = cv.sheetView.toSheet({0.5 * (f.minX + f.maxX), 0.5 * (f.minY + f.maxY)});
        const auto trace = mark.sheetView.toSheet(mark.sheetView.view.frame.project({20, 50, 0}));
        EXPECT_NEAR(at.x, trace.x, 1e-6);
        EXPECT_NEAR(at.y, trace.y, 1e-6);
        auto sheets = d.render(font);
        ASSERT_TRUE(sheets.ok());
        const Drawing& sheet = sheets.value()[0];
        EXPECT_NEAR(hatchedSheetArea(sheets.value()), 304.0, 1e-2);
        const std::string layer = hatchLayerOf(sheet);
        const Exported x = exportSheet(sheet, "overlay_angle", font);
        const int n45 = linesAt(x.dxf, layer, 45.0);
        EXPECT_GT(n45, 10);
        if (!x.third.is_null()) EXPECT_EQ(x.third["svg"]["45"].get<int>(), n45);
    }
    {
        auto part = cylinderPart();
        ModelSnapshot m = plateSnapshot(*part);
        DrawingDocument d = cutawaySheet(font);
        ASSERT_TRUE(d.update(m, cache).ok());
        const ComputedView& cv = d.computedSheets().at(0).views.at(2);
        const double s = cv.sheetView.scale;
        auto sheets = d.render(font);
        ASSERT_TRUE(sheets.ok());
        const Drawing& sheet = sheets.value()[0];
        EXPECT_NEAR(hatchedSheetArea(sheets.value()), 2.0 * 600.0 / std::sqrt(3.0) * s * s, 1e-1);
        const std::string layer = hatchLayerOf(sheet);
        const Exported x = exportSheet(sheet, "cutaway_cylinder", font);
        const int n30 = linesAt(x.dxf, layer, 30.0), n60 = linesAt(x.dxf, layer, 60.0);
        EXPECT_GT(n30, 5);
        EXPECT_GT(n60, 5);
        EXPECT_EQ(linesAt(x.dxf, layer, 45.0), 0);
        if (!x.third.is_null()) {
            EXPECT_EQ(x.third["svg"]["30"].get<int>(), n30);
            EXPECT_EQ(x.third["svg"]["60"].get<int>(), n60);
        }
    }
}

// Case 5: dimensions on a broken section are measured on the unrolled picture; the view is not in the projection relation; the
// automatic dimensioning does not work on section views.
TEST(SectionsLevel2DocW24, DimensionsAndProjectionRelationOfABrokenSection) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = discPart();
    ModelSnapshot m = plateSnapshot(*part);
    DrawingDocument d = brokenSheet(font, discPathPoints());
    const double a2 = 2.0 * M_PI / 3.0;
    const auto h1 = cylinderFace(m, 5.0, {20, 0, 0}, {0, 0, 1});
    const auto h2 = cylinderFace(m, 5.0, {35 * std::cos(a2), 35 * std::sin(a2), 0}, {0, 0, 1});
    ASSERT_TRUE(h1 && h2);
    d.sheets()[0].dimensions = {dimension("D1", "S", annotations::DimensionType::Horizontal,
                                          {anchorOn(m, ElementKind::Face, h1, annotations::AnchorKind::Center),
                                           anchorOn(m, ElementKind::Face, h2, annotations::AnchorKind::Center)},
                                          -12.0)};
    views::ViewCache cache;
    auto upd = d.update(m, cache);
    ASSERT_TRUE(upd.ok()) << upd.error().message;
    ASSERT_TRUE(upd.value().dangling.empty()) << upd.value().dangling.front();
    const auto* r = dimensionResult(d, "S1", "D1");
    ASSERT_TRUE(r);
    EXPECT_NEAR(r->value, 55.0, 1e-6) << "20 + 35 on the unrolled picture (48.218 between the axes in the model)";
    // The marking view moves: the broken section (no projection relation, own scale and place) keeps its place.
    const auto before = d.computedSheets().at(0).views.at(2).sheetView.anchor;
    d.sheets()[0].views[0].position = bendcore::drawing_v2::Point2{150, 220};
    ASSERT_TRUE(d.update(m, cache).ok());
    DrawingDocument fixed = brokenSheet(font, discPathPoints());
    fixed.sheets()[0].views[2].position = bendcore::drawing_v2::Point2{300, 120};
    ASSERT_TRUE(fixed.update(m, cache).ok());
    const auto a = fixed.computedSheets().at(0).views.at(2).sheetView.anchor;
    fixed.sheets()[0].views[0].position = bendcore::drawing_v2::Point2{150, 220};
    ASSERT_TRUE(fixed.update(m, cache).ok());
    const auto b = fixed.computedSheets().at(0).views.at(2).sheetView.anchor;
    EXPECT_NEAR(a.x, b.x, 1e-9);
    EXPECT_NEAR(a.y, b.y, 1e-9);
    (void)before;
    AutoDimensionRequest rq;
    rq.sheet = "S1";
    rq.view = "S";
    auto refused = d.autoDimension(m, rq);
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::Unsupported);
}

// Case 6: an overlaid section marked on a section view; a detail view and an axonometric view are refused as marking views.
TEST(SectionsLevel2DocW24, OverlaidSectionOnASectionDetailAndAxonometricView) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = angleBar(40, 40);
    ModelSnapshot m = plateSnapshot(*part);
    views::ViewCache cache;
    auto check = [&](DrawingDocument d, const std::string& markId) {
        ASSERT_TRUE(d.validate().ok()) << markId << ": " << d.validate().error().message;
        auto upd = d.update(m, cache);
        ASSERT_TRUE(upd.ok()) << markId << ": " << upd.error().message;
        const ComputedSheet& cs = d.computedSheets().at(0);
        const ComputedView* cv = nullptr;
        const ComputedView* mark = nullptr;
        for (const ComputedView& v : cs.views) {
            if (v.id == "S") cv = &v;
            if (v.id == markId) mark = &v;
        }
        ASSERT_TRUE(cv && mark && cv->section) << markId;
        const Figure f = figureOf(*cv->section);
        EXPECT_NEAR(f.area, 304.0, 1e-6);
        const auto at = cv->sheetView.toSheet({0.5 * (f.minX + f.maxX), 0.5 * (f.minY + f.maxY)});
        const auto trace = mark->sheetView.toSheet(mark->sheetView.view.frame.project({20, 50, 0}));
        EXPECT_NEAR(at.x, trace.x, 1e-6) << markId;
        EXPECT_NEAR(at.y, trace.y, 1e-6) << markId;
        EXPECT_NEAR(cv->sheetView.scale, mark->sheetView.scale, 1e-9) << markId;
        auto sheets = d.render(font);
        ASSERT_TRUE(sheets.ok()) << sheets.error().message;
        EXPECT_NEAR(hatchedSheetArea(sheets.value()) - (markId == "S0" ? mark->hatchedAreaMm2() * mark->sheetView.scale * mark->sheetView.scale : 0.0),
                    304.0 * cv->sheetView.scale * cv->sheetView.scale, 1e-1)
            << markId;
    };
    // On a section view (the plane x = 20 seen from the side).
    DrawingDocument onSection = sliceSheet(font, true, 0.0);
    ViewDef s0 = view("S0", ViewKind::Section);
    s0.parent = "T";
    s0.markView = "T";
    s0.planePoint = {20, 0, 0};
    s0.toward = {1, 0, 0};
    s0.right = {0, 1, 0};
    s0.centerLines = false;
    s0.scale = views::ScaleRatio{1, 1};
    onSection.sheets()[0].views.insert(onSection.sheets()[0].views.begin() + 2, s0);
    onSection.sheets()[0].views[3].markView = "S0";
    check(onSection, "S0");
    // On a detail view and on an axonometric view the plane cannot be marked: the validation refuses both (the text of
    // section 9.7 that called them "technically allowed" was wrong).
    DrawingDocument onDetail = sliceSheet(font, true, 0.0);
    ViewDef det = view("K", ViewKind::Detail);
    det.parent = "T";
    det.detailCenter = {20, 50};
    det.detailRadius = 30.0;
    det.scale = views::ScaleRatio{2, 1};
    onDetail.sheets()[0].views.insert(onDetail.sheets()[0].views.begin() + 2, det);
    onDetail.sheets()[0].views[3].markView = "K";
    auto noDetail = onDetail.validate();
    ASSERT_FALSE(noDetail.ok());
    EXPECT_NE(noDetail.error().message.find("orthogonal view"), std::string::npos) << noDetail.error().message;
    DrawingDocument onAxo = sliceSheet(font, true, 0.0);
    ViewDef ax = view("A", ViewKind::Axonometric);
    ax.parent = "F";
    ax.scale = views::ScaleRatio{1, 1};
    onAxo.sheets()[0].views.insert(onAxo.sheets()[0].views.begin() + 2, ax);
    onAxo.sheets()[0].views[3].markView = "A";
    auto noAxo = onAxo.validate();
    ASSERT_FALSE(noAxo.ok());
    EXPECT_NE(noAxo.error().message.find("orthogonal view"), std::string::npos) << noAxo.error().message;
}
