// Outline images of standard fasteners in an assembly drawing (GOST 2.315): the model of the assembly
// (bolt, nut, washer, pin from the fastener library) gives the snapshot data, the views draw the outline in
// place of the model lines; dimensions are compared with the table values of the products and with the
// placements, the view flag, the file format v6 and the export to DXF / SVG / PDF are checked.

#include "test_drawing_document_support.hpp"
#include "test_symbol_support.hpp"

#include <bendcore/assembly_v2/fasteners.hpp>
#include <bendcore/drawing_v2/drawing_fasteners.hpp>
#include <bendcore/drawing_v2/export.hpp>

#include <BRepPrimAPI_MakeBox.hxx>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <set>
#include <tuple>

using namespace ddtest;
using namespace bendcore::assembly_v2;
namespace an = bendcore::drawing_v2::annotations;
namespace fs = bendcore::assembly_v2::fasteners;

namespace {

struct Unit {
    std::shared_ptr<AssemblyDocument> doc;
    DefinitionId bolt = 0, nut = 0, washer = 0, pin = 0;
};

// Bolt M10 x boltLength with head up (z = 50 ... 50 + k), nut at x = 30, washer at x = -30, pin at x = 60.
Unit makeUnit(double boltLength) {
    Unit u;
    u.doc = std::make_shared<AssemblyDocument>("Крепёж");
    EXPECT_TRUE(u.doc->setProperties(u.doc->root(), {"КР.01.000", "Узел", "", std::nullopt}).ok());
    auto add = [&](fs::FastenerSpec spec, double x, double z) {
        auto f = fs::makeFastener(spec);
        EXPECT_TRUE(f.ok()) << (f.ok() ? "" : f.error().message);
        const DefinitionId id = fs::addFastenerPart(*u.doc, f.value()).value();
        u.doc->addOccurrence(id, Transform::fromTranslation(bendcore::assembly_v2::Vec3(x, 0, z)), "F" + std::to_string(id)).value();
        return id;
    };
    fs::FastenerSpec b;
    b.standard = fs::FastenerStandard::Iso4014;
    b.size = 10;
    b.length = boltLength;
    u.bolt = add(b, 0, 50);
    fs::FastenerSpec n;
    n.standard = fs::FastenerStandard::Iso4032;
    n.size = 10;
    u.nut = add(n, 30, 0);
    fs::FastenerSpec w;
    w.standard = fs::FastenerStandard::Iso7089;
    w.size = 10;
    u.washer = add(w, -30, 0);
    fs::FastenerSpec p;
    p.standard = fs::FastenerStandard::Iso2338;
    p.size = 6;
    p.length = 24;
    u.pin = add(p, 60, 0);
    return u;
}

SheetDef frontSheet(bool fasteners) {
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A2, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    f.kind = ViewKind::Base;
    f.fasteners = fasteners;
    f.centerLines = false;
    s.views.push_back(f);
    ViewDef t;
    t.id = "T";
    t.kind = ViewKind::Projected;
    t.parent = "F";
    t.side = views::SheetSide::Below;
    t.fasteners = fasteners;
    t.centerLines = false;
    s.views.push_back(t);
    return s;
}

const ComputedView& cview(const DrawingDocument& d, const std::string& id) {
    for (const ComputedView& v : d.computedSheets()[0].views)
        if (v.id == id) return v;
    throw std::runtime_error("no view " + id);
}

DrawingDocument updated(const ModelSnapshot& m, bool fasteners, UpdateReport* rep = nullptr) {
    DrawingDocument d;
    d.model().kind = ModelKind::Assembly;
    d.sheets().push_back(frontSheet(fasteners));
    views::ViewCache cache(16, 2);
    auto r = d.update(m, cache);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    if (rep && r.ok()) *rep = r.value();
    return d;
}

const an::FastenerInfo* find(const ModelSnapshot& m, an::FastenerShape shape) {
    for (const auto& f : m.fasteners)
        if (f.shape == shape) return &f;
    return nullptr;
}

}  // namespace

TEST(DrawingFastenersDocument, SnapshotReadsTheModelOfTheProducts) {
    const Unit u = makeUnit(40);
    auto snap = snapshotAssembly(u.doc);
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    const ModelSnapshot& m = snap.value();
    ASSERT_EQ(m.fasteners.size(), 4u);
    EXPECT_TRUE(m.fastenerWarnings.empty());
    const auto row = fs::hexBoltRow(fs::FastenerStandard::Iso4014, 10).value();
    const auto* b = find(m, an::FastenerShape::HexBolt);
    ASSERT_TRUE(b);
    EXPECT_NEAR(b->d, 10, 1e-9);
    EXPECT_NEAR(b->length, 40, 1e-9);
    EXPECT_NEAR(b->acrossFlats, row.s, 1e-6);
    EXPECT_NEAR(b->headHeight, row.k, 1e-6);
    // The outer face of the head at z = 50 + k, the axis from the head to the free end.
    EXPECT_NEAR(b->origin.z, 50 + row.k, 1e-6);
    EXPECT_NEAR(b->axis.z, -1.0, 1e-9);
    EXPECT_NEAR(b->minorDiameter, fs::externalMinorDiameter(10, *fs::coarsePitch(10)), 1e-3);
    EXPECT_GT(b->threadLength, 0.0);
    const auto nrow = fs::hexNutRow(fs::FastenerStandard::Iso4032, 10).value();
    const auto* n = find(m, an::FastenerShape::HexNut);
    ASSERT_TRUE(n);
    EXPECT_NEAR(n->acrossFlats, nrow.s, 1e-6);
    EXPECT_NEAR(n->headHeight, nrow.m, 1e-6);
    EXPECT_NEAR(n->origin.x, 30, 1e-9);
    const auto wrow = fs::washerRow(fs::FastenerStandard::Iso7089, 10).value();
    const auto* w = find(m, an::FastenerShape::PlainWasher);
    ASSERT_TRUE(w);
    EXPECT_NEAR(w->outerDiameter, wrow.d2, 1e-6);
    EXPECT_NEAR(w->innerDiameter, wrow.d1, 1e-6);
    EXPECT_NEAR(w->headHeight, wrow.h, 1e-6);
    const auto* p = find(m, an::FastenerShape::ParallelPin);
    ASSERT_TRUE(p);
    EXPECT_NEAR(p->d, 6, 1e-9);
    EXPECT_NEAR(p->length, 24, 1e-9);
    EXPECT_NEAR(p->origin.x, 60, 1e-9);
    EXPECT_NEAR(p->axis.z, 1.0, 1e-9);
}

TEST(DrawingFastenersDocument, OutlineReplacesModelLinesWhenTheFlagIsOn) {
    const Unit u = makeUnit(40);
    const ModelSnapshot m = snapshotAssembly(u.doc).value();
    // Off by default: no images, the lines of the model stay.
    DrawingDocument off = updated(m, false);
    EXPECT_TRUE(cview(off, "F").fasteners.empty());
    const std::size_t modelEdges = cview(off, "F").sheetView.view.edges.size();
    EXPECT_GT(modelEdges, 0u);

    DrawingDocument on = updated(m, true);
    const ComputedView& f = cview(on, "F");
    ASSERT_EQ(f.fasteners.size(), 4u);
    for (const an::FastenerImage& i : f.fasteners) EXPECT_EQ(i.view, an::FastenerView::Side);
    EXPECT_LT(f.sheetView.view.edges.size(), modelEdges);
    // Top view: the bolt and the nut are seen from the head side (axis points away from the viewer: -z, toward = +z).
    const ComputedView& t = cview(on, "T");
    std::size_t endHead = 0, side = 0;
    for (const an::FastenerImage& i : t.fasteners) (i.view == an::FastenerView::Side ? side : endHead) += 1;
    EXPECT_EQ(side, 0u);
    EXPECT_GE(t.fasteners.size(), 3u);
    EXPECT_GE(endHead, 3u);  // bolt, nut, washer from the head side; the pin is seen from its free end

    // The bolt lines on the sheet: head width e = 2s/sqrt(3) and height k at the placed z, shank d x l.
    const auto row = fs::hexBoltRow(fs::FastenerStandard::Iso4014, 10).value();
    const double e = row.s * 2.0 / std::sqrt(3.0), sc = f.sheetView.scale;
    auto S = [&](double x, double z) { return Point2{f.sheetView.anchor.x + sc * x, f.sheetView.anchor.y + sc * z}; };
    const an::FastenerImage* bi = nullptr;
    for (const an::FastenerImage& i : f.fasteners)
        if (i.info.shape == an::FastenerShape::HexBolt) bi = &i;
    ASSERT_TRUE(bi);
    const auto lines = an::fastenerLines(*bi, f.sheetView, {}, {an::FastenerStyle::Simplified});
    const auto thick = symtest::segments(lines, LineType::SolidThick);
    const double zTop = 50 + row.k;
    EXPECT_TRUE(symtest::hasSegment(thick, S(-e / 2, zTop), S(e / 2, zTop), 1e-6));
    EXPECT_TRUE(symtest::hasSegment(thick, S(-e / 2, 50), S(e / 2, 50), 1e-6));
    EXPECT_TRUE(symtest::hasSegment(thick, S(-5, 50), S(-5, 10), 1e-6));
    EXPECT_TRUE(symtest::hasSegment(thick, S(-5, 10), S(5, 10), 1e-6));

    // Associativity: a longer bolt of the same part moves the end of the shank by the difference.
    const Unit u2 = makeUnit(60);
    DrawingDocument longer = updated(snapshotAssembly(u2.doc).value(), true);
    const ComputedView& f2 = cview(longer, "F");
    double lowest = 1e18, lowest2 = 1e18;
    for (const an::FastenerImage& i : f.fasteners)
        if (i.info.shape == an::FastenerShape::HexBolt) lowest = std::min(lowest, i.info.origin.z - an::fastenerTotalLength(i.info));
    for (const an::FastenerImage& i : f2.fasteners)
        if (i.info.shape == an::FastenerShape::HexBolt) lowest2 = std::min(lowest2, i.info.origin.z - an::fastenerTotalLength(i.info));
    EXPECT_NEAR(lowest - lowest2, 20.0, 1e-6);
}

TEST(DrawingFastenersDocument, ExportsToDxfSvgAndPdf) {
    const Unit u = makeUnit(40);
    DrawingDocument d = updated(snapshotAssembly(u.doc).value(), true);
    auto sheets = d.render(nullptr);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const Drawing& dr = sheets.value()[0];
    // All the segments of the images are among the exported entities, in each format.
    const ComputedView& f = cview(d, "F");
    std::vector<symtest::SymbolLine> all;
    for (const an::FastenerImage& i : f.fasteners) {
        const auto l = an::fastenerLines(i, f.sheetView, {}, {});
        all.insert(all.end(), l.begin(), l.end());
    }
    auto dxf = writeDxf(dr);
    ASSERT_TRUE(dxf.ok());
    const dv2test::DxfFile file = dv2test::parseDxf(dxf.value());
    std::size_t found = 0;
    std::vector<LineSeg> dxfLines;
    for (const auto& o : *file.section("ENTITIES"))
        if (o.type == "LINE") dxfLines.push_back({{o.real(10), o.real(20)}, {o.real(11), o.real(21)}});
    for (const auto& l : all)
        if (const auto* s = std::get_if<LineSeg>(&l.curve)) {
            EXPECT_TRUE(symtest::hasSegment(dxfLines, s->a, s->b, 1e-6));
            ++found;
        }
    EXPECT_GT(found, 20u);
    auto svg = writeSvg(dr);
    ASSERT_TRUE(svg.ok());
    EXPECT_NE(svg.value().find("<line"), std::string::npos);
    auto pdf = writePdf(dr);
    ASSERT_TRUE(pdf.ok());
    EXPECT_NO_THROW(dv2test::parsePdf(pdf.value()));
    // Segment of the bolt shank end in the PDF content stream (points).
    const dv2test::PdfFile pf = dv2test::parsePdf(pdf.value());
    std::string content;
    for (const auto& o : pf.objects) content += o.stream;
    const double pt = 72.0 / 25.4;
    const auto* first = std::get_if<LineSeg>(&all.front().curve);
    ASSERT_TRUE(first);
    char buf[128];
    std::snprintf(buf, sizeof buf, "%.4f %.4f m", first->a.x * pt, first->a.y * pt);
    EXPECT_NE(content.find(buf), std::string::npos) << buf;
}

TEST(DrawingFastenersDocument, FlagIsSavedAndNeedsFormatSix) {
    const Unit u = makeUnit(40);
    DrawingDocument d = updated(snapshotAssembly(u.doc).value(), true);
    d.sheets()[0].views[0].springs = true;
    const std::string text = d.toJson().value();
    EXPECT_GE(DrawingDocument::kFormatVersion, 6);
    auto j = nlohmann::json::parse(text);
    EXPECT_EQ(j.at("sheets").at(0).at("views").at(0).at("fasteners"), true);
    EXPECT_EQ(j.at("sheets").at(0).at("views").at(0).at("springs"), true);
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_TRUE(back.value().sheets()[0].views[0].fasteners);
    EXPECT_TRUE(back.value().sheets()[0].views[0].springs);
    EXPECT_EQ(back.value().toJson().value(), text);
    // A file without the flags: off (older drawings do not change).
    DrawingDocument plain = updated(snapshotAssembly(u.doc).value(), false);
    const std::string t2 = plain.toJson().value();
    EXPECT_EQ(t2.find("\"fasteners\""), std::string::npos);
    EXPECT_FALSE(DrawingDocument::fromJson(t2).value().sheets()[0].views[0].fasteners);
    // The flag in a file of an older version is a diagnostic, a newer version is an error.
    j["version"] = 5;
    auto old = DrawingDocument::fromJson(j.dump());
    ASSERT_FALSE(old.ok());
    EXPECT_NE(old.error().message.find("version 6"), std::string::npos);
    j["version"] = DrawingDocument::kFormatVersion + 1;
    EXPECT_FALSE(DrawingDocument::fromJson(j.dump()).ok());
}

TEST(DrawingFastenersDocument, WarningsOfTheModelAreReportedOnTheViewsThatAsk) {
    const Unit u = makeUnit(40);
    ModelSnapshot m = snapshotAssembly(u.doc).value();
    m.fastenerWarnings = {"fastener 'X': its model has no dimensions the outline image needs"};
    UpdateReport rep;
    updated(m, true, &rep);
    std::size_t n = 0;
    for (const std::string& w : rep.warnings) n += w.find("fastener 'X'") != std::string::npos;
    EXPECT_EQ(n, 2u);  // views F and T
    UpdateReport rep2;
    updated(m, false, &rep2);
    for (const std::string& w : rep2.warnings) EXPECT_EQ(w.find("fastener 'X'"), std::string::npos);
}

// Axial section through the bolt (y = 0): the bolt is drawn in outline and not hatched, a plate beside it is hatched.
TEST(DrawingFastenersDocument, AxialSectionDrawsTheBoltInOutline) {
    Unit u = makeUnit(40);
    const DefinitionId plate = u.doc->addPart("plate", {BRepPrimAPI_MakeBox(gp_Pnt(-60, -10, 20), gp_Pnt(-45, 10, 30)).Shape(), nullptr},
                                              {"КР.01.002", "Плита", "Сталь 45", 7850}).value();
    u.doc->addOccurrence(plate, Transform::identity(), "Плита").value();
    const ModelSnapshot m = snapshotAssembly(u.doc).value();
    SheetDef s = frontSheet(true);
    ViewDef a;
    a.id = "A";
    a.kind = ViewKind::Section;
    a.toward = {0, -1, 0};
    a.right = {1, 0, 0};
    a.planePoint = {0, 0, 0};
    a.markView = "T";
    a.centerLines = false;
    a.fasteners = true;
    s.views.push_back(a);
    DrawingDocument d;
    d.model().kind = ModelKind::Assembly;
    d.sheets().push_back(s);
    views::ViewCache cache(16, 2);
    auto r = d.update(m, cache);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const ComputedView& cv = cview(d, "A");
    ASSERT_TRUE(cv.section);
    // Fasteners whose axis lies in the plane y = 0: the bolt, the nut, the washer and the pin (all at y = 0).
    EXPECT_EQ(cv.fasteners.size(), 4u);
    std::set<std::size_t> fastenerChildren;
    for (const auto& i : cv.fasteners) fastenerChildren.insert(i.info.child);
    for (std::size_t i = 0; i < cv.section->regions.size(); ++i)
        EXPECT_FALSE(fastenerChildren.count(std::size_t(cv.section->regionOwner[i]))) << "a fastener is hatched";
    EXPECT_GE(cv.section->regions.size(), 1u);  // the plate
    for (const views::ViewEdge& e : cv.sheetView.view.edges) {
        const std::size_t* c = nullptr;
        std::size_t idx = 0;
        if (e.edgeIndex && *e.edgeIndex < m.edgeChild.size() && m.edgeChild[*e.edgeIndex] != UINT32_MAX) {
            idx = m.edgeChild[*e.edgeIndex];
            c = &idx;
        }
        EXPECT_FALSE(c && fastenerChildren.count(*c)) << "a model line of a fastener is left";
    }
    // A bolt moved off the plane (y = 5) is not an axial section image.
    ModelSnapshot m2 = m;
    for (auto& f : m2.fasteners) f.origin.y += 5;
    DrawingDocument d2;
    d2.model().kind = ModelKind::Assembly;
    d2.sheets().push_back(s);
    ASSERT_TRUE(d2.update(m2, cache).ok());
    EXPECT_TRUE(cview(d2, "A").fasteners.empty());
}

// The snapshot takes the thread of a bolt from its table row and builds no solid for it (the flag may be off in
// every view); the values equal those of the built fastener.
TEST(DrawingFastenersDocument, SnapshotBuildsNoSolidForTheThread) {
    const Unit u = makeUnit(40);
    const std::size_t before = fs::makeFastenerCalls();
    auto snap = snapshotAssembly(u.doc);
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    EXPECT_EQ(fs::makeFastenerCalls(), before) << "snapshotAssembly built a fastener solid";
    const auto* b = find(snap.value(), an::FastenerShape::HexBolt);
    ASSERT_TRUE(b);
    EXPECT_GT(b->minorDiameter, 0.0);
    for (const auto& [standard, size, length] : {std::tuple{fs::FastenerStandard::Iso4014, 10, 40.0},
                                                 std::tuple{fs::FastenerStandard::Gost7798, 12, 60.0},
                                                 std::tuple{fs::FastenerStandard::Iso4017, 8, 30.0},
                                                 std::tuple{fs::FastenerStandard::Iso4762, 10, 35.0},
                                                 std::tuple{fs::FastenerStandard::Gost11738, 8, 25.0}}) {
        fs::FastenerSpec spec;
        spec.standard = standard;
        spec.size = size;
        spec.length = length;
        const auto fast = fs::fastenerThreadOf(spec);
        const auto built = fs::makeFastener(spec);
        ASSERT_TRUE(fast && built.ok()) << int(standard);
        EXPECT_DOUBLE_EQ(fast->minorDiameter, built.value().thread.minorDiameter);
        EXPECT_DOUBLE_EQ(fast->length, built.value().thread.length);
        EXPECT_DOUBLE_EQ(fast->pitch, built.value().thread.pitch);
        EXPECT_EQ(fast->designation, built.value().thread.designation);
    }
    fs::FastenerSpec nut;
    nut.standard = fs::FastenerStandard::Iso4032;
    nut.size = 10;
    EXPECT_FALSE(fs::fastenerThreadOf(nut));
}
