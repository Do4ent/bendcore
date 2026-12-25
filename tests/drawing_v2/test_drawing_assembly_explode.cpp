// Exploded assembly in the drawing (docs/assembly/EXPLODE.md): the snapshot places the components at the
// progress of the exploded view and carries the trajectories; the views draw them thin dash-dot (GOST 2.303).
// References are the analytic positions of two boxes, not the code's own output.

#include "test_drawing_document_support.hpp"

#include <bendcore/drawing_v2/drawing_document.hpp>

#include <BRepBndLib.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <gtest/gtest.h>

#include <cmath>

using namespace ddtest;
using namespace bendcore::assembly_v2;

namespace {

using AVec3 = bendcore::assembly_v2::Vec3;

// Two boxes 20 x 20 x 10: the base at the origin, the cover above it (assembled z 10 ... 20).
std::shared_ptr<AssemblyDocument> twoBoxes(OccurrenceId& cover) {
    auto doc = std::make_shared<AssemblyDocument>("Pair");
    doc->setProperties(doc->root(), {"ПР.01.000", "Пара", "", std::nullopt});
    const DefinitionId base =
        doc->addPart("base", {BRepPrimAPI_MakeBox(20, 20, 10).Shape(), nullptr}, {"ПР.01.001", "Основание", "Сталь 45", 7850}).value();
    const DefinitionId lid =
        doc->addPart("lid", {BRepPrimAPI_MakeBox(20, 20, 10).Shape(), nullptr}, {"ПР.01.002", "Крышка", "Сталь 45", 7850}).value();
    const OccurrenceId b = doc->addOccurrence(base, Transform::identity(), "Base").value();
    doc->setFixed(b, true);
    cover = doc->addOccurrence(lid, Transform::fromTranslation(AVec3(0, 0, 10)), "Lid").value();
    return doc;
}

double topOf(const ModelSnapshot& m) {
    Bnd_Box box;
    BRepBndLib::Add(m.shape.occt(), box);
    return box.CornerMax().Z();
}

}  // namespace

TEST(DrawingAssemblyExplode, SnapshotFollowsTheViewAndKeepsTheLines) {
    OccurrenceId cover = 0;
    auto doc = twoBoxes(cover);
    ExplodedView view;
    view.name = "Up";
    view.steps.push_back({{cover}, AVec3::UnitZ(), 40.0});
    doc->addExplodedView(view);

    auto assembled = snapshotAssembly(doc);
    ASSERT_TRUE(assembled.ok());
    EXPECT_NEAR(topOf(assembled.value()), 20.0, 1e-6);
    EXPECT_TRUE(assembled.value().explodeLines.empty());

    AssemblySnapshotOptions options;
    options.explodedView = 0;
    options.progress = 0.5;
    auto half = snapshotAssembly(doc, options);
    ASSERT_TRUE(half.ok()) << half.error().message;
    EXPECT_NEAR(topOf(half.value()), 40.0, 1e-6);  // 20 + 0.5 * 40
    ASSERT_EQ(half.value().explodeLines.size(), 1u);
    ASSERT_EQ(half.value().explodeLines[0].points.size(), 2u);
    EXPECT_NEAR(half.value().explodeLines[0].points[0].z(), 15.0, 1e-9);  // the centre of the lid, assembled
    EXPECT_NEAR(half.value().explodeLines[0].points[1].z(), 35.0, 1e-9);  // at the progress 0.5

    options.progress = -1.0;  // the full course
    auto full = snapshotAssembly(doc, options);
    ASSERT_TRUE(full.ok());
    EXPECT_NEAR(topOf(full.value()), 60.0, 1e-6);
    EXPECT_NEAR(full.value().explodeLines[0].points[1].z(), 55.0, 1e-9);

    // A view without lines draws none; a missing view is refused.
    view.showLines = false;
    ASSERT_TRUE(doc->setExplodedView(0, view).ok());
    auto hidden = snapshotAssembly(doc, options);
    ASSERT_TRUE(hidden.ok());
    EXPECT_TRUE(hidden.value().explodeLines.empty());
    options.explodedView = 3;
    EXPECT_FALSE(snapshotAssembly(doc, options).ok());
}

TEST(DrawingAssemblyExplode, ViewsDrawTheLinesDashDotThin) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    OccurrenceId cover = 0;
    auto doc = twoBoxes(cover);
    ExplodedView view;
    view.name = "Up";
    view.steps.push_back({{cover}, AVec3::UnitZ(), 40.0});
    doc->addExplodedView(view);
    AssemblySnapshotOptions options;
    options.explodedView = 0;
    auto snap = snapshotAssembly(doc, options);
    ASSERT_TRUE(snap.ok());

    DrawingDocument d;
    d.model().kind = ModelKind::Assembly;
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef front;
    front.id = "F";
    front.kind = ViewKind::Base;
    s.views.push_back(front);
    d.sheets().push_back(s);
    d.setFont(font);
    bendcore::drawing_v2::views::ViewCache cache(16, 2);
    auto rep = d.update(snap.value(), cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const ComputedView& f = d.computedSheets()[0].views[0];
    ASSERT_EQ(f.explodeLines.size(), 1u);
    ASSERT_EQ(f.explodeLines[0].size(), 2u);
    // The front view looks along +Y: the view's second coordinate is Z, the first is X; the lid centre is at x = 10.
    EXPECT_NEAR(std::abs(f.explodeLines[0][1].y - f.explodeLines[0][0].y), 40.0, 1e-6);
    EXPECT_NEAR(f.explodeLines[0][0].x, f.explodeLines[0][1].x, 1e-9);

    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    std::size_t dashDot = 0;
    for (const bendcore::drawing_v2::Entity& e : sheets.value()[0].entities()) {
        if (e.lineType != LineType::DashDotThin) continue;
        const auto* seg = std::get_if<LineSeg>(&e.geometry);
        if (!seg) continue;
        // Only the trajectory is this long and runs along the sheet's vertical axis.
        if (std::abs(seg->a.x - seg->b.x) < 1e-6 && std::abs(std::abs(seg->a.y - seg->b.y) - 40.0 * f.sheetView.scale) < 1e-6) ++dashDot;
    }
    EXPECT_EQ(dashDot, 1u);
}

// Format v3: the drawing file keeps the exploded view; older files load without it.
TEST(DrawingAssemblyExplode, FileKeepsTheViewByNameThenIndex) {
    OccurrenceId cover = 0;
    auto doc = twoBoxes(cover);
    ExplodedView view;
    view.name = "Up";
    view.steps.push_back({{cover}, AVec3::UnitZ(), 40.0});
    ExplodedView other = view;
    other.name = "Far";
    other.steps[0].distance = 100.0;
    doc->addExplodedView(other);
    doc->addExplodedView(view);

    DrawingDocument d;
    d.model().kind = ModelKind::Assembly;
    d.model().path = "a.bcasm.json";
    SheetDef sheet;
    sheet.id = "S1";
    d.sheets().push_back(sheet);
    d.settings().assemblyExplode = AssemblyExplodeSetting{"Up", 0, std::nullopt};
    EXPECT_GE(DrawingDocument::kFormatVersion, 3);
    const std::string text = d.toJson().value();
    auto loaded = DrawingDocument::fromJson(text);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const auto setting = loaded.value().settings().assemblyExplode;
    ASSERT_TRUE(setting.has_value());

    // Found by name although the stored index points at another view: the lid rises by 40 mm.
    std::vector<std::string> warnings;
    const AssemblySnapshotOptions options = assemblyExplodeOptions(*doc, setting, warnings);
    EXPECT_TRUE(warnings.empty()) << warnings.front();
    auto snap = snapshotAssembly(doc, options);
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    EXPECT_NEAR(topOf(snap.value()), 60.0, 1e-6);

    // Renamed view: the index is used. No such name and index: assembled, with a warning.
    auto renamed = assemblyExplodeOptions(*doc, AssemblyExplodeSetting{"Gone", 1, 0.5}, warnings);
    EXPECT_EQ(renamed.explodedView, std::optional<std::uint32_t>(1));
    EXPECT_NEAR(renamed.progress, 0.5, 0);
    EXPECT_TRUE(warnings.empty());
    auto missing = assemblyExplodeOptions(*doc, AssemblyExplodeSetting{"Gone", 7, std::nullopt}, warnings);
    EXPECT_FALSE(missing.explodedView.has_value());
    EXPECT_EQ(warnings.size(), 1u);

    // A v2 file has no such key and loads assembled.
    d.settings().assemblyExplode.reset();
    std::string v2 = d.toJson().value();
    const std::string current = "\"version\": " + std::to_string(DrawingDocument::kFormatVersion);
    ASSERT_NE(v2.find(current), std::string::npos);
    v2.replace(v2.find(current), current.size(), "\"version\": 2");
    auto old = DrawingDocument::fromJson(v2);
    ASSERT_TRUE(old.ok()) << old.error().message;
    EXPECT_FALSE(old.value().settings().assemblyExplode.has_value());
}
