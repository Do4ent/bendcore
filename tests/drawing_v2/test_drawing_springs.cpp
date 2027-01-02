// Compression spring in an assembly drawing (GOST 2.401): the parameters are read from the model of the
// library spring (attributes of its end faces), the view draws wire sections and tangents in place of the
// model lines, an axial section does not hatch the spring; positions are analytic.

#include "test_drawing_document_support.hpp"
#include "test_symbol_support.hpp"

#include <bendcore/assembly_v2/standard_parts.hpp>
#include <bendcore/drawing_v2/drawing_springs.hpp>

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <bendcore/modeling/naming.hpp>
#include <gtest/gtest.h>

#include <BRepAdaptor_Surface.hxx>
#include <BRep_Tool.hxx>
#include <cmath>

using namespace ddtest;
using namespace bendcore::assembly_v2;
namespace an = bendcore::drawing_v2::annotations;
namespace fs = bendcore::assembly_v2::fasteners;

namespace {

std::shared_ptr<AssemblyDocument> springAssembly(double wire, double meanD, double coils, double endCoils, double length) {
    auto doc = std::make_shared<AssemblyDocument>("Пружина");
    EXPECT_TRUE(doc->setProperties(doc->root(), {"КР.01.000", "Узел", "", std::nullopt}).ok());
    auto part = fs::makeCompressionSpring(wire, meanD, coils, endCoils, length);
    EXPECT_TRUE(part.ok()) << (part.ok() ? "" : part.error().message);
    const DefinitionId id = fs::addStandardPart(*doc, part.value()).value();
    doc->addOccurrence(id, Transform::identity(), "Пружина").value();
    // A block beside the spring: the section engine needs a cut face (the helix alone gives none).
    const DefinitionId housing =
        doc->addPart("housing", {BRepPrimAPI_MakeBox(gp_Pnt(40, -5, 0), gp_Pnt(50, 5, 20)).Shape(), nullptr}, {"КР.01.001", "Корпус", "СЧ 20", 7200}).value();
    doc->addOccurrence(housing, Transform::identity(), "Корпус").value();
    return doc;
}

SheetDef sheet(bool springs, bool withSection = true) {
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A2, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    f.kind = ViewKind::Base;
    f.springs = springs;
    f.centerLines = false;
    s.views.push_back(f);
    if (!withSection) return s;
    ViewDef t;
    t.id = "T";
    t.kind = ViewKind::Projected;
    t.parent = "F";
    t.side = views::SheetSide::Below;
    t.centerLines = false;
    s.views.push_back(t);
    ViewDef a;
    a.id = "A";
    a.kind = ViewKind::Section;
    a.toward = {0, -1, 0};
    a.right = {1, 0, 0};
    a.planePoint = {0, 0, 0};
    a.markView = "T";
    a.centerLines = false;
    a.springs = springs;
    s.views.push_back(a);
    return s;
}

DrawingDocument updated(const ModelSnapshot& m, bool springs, bool withSection = true) {
    DrawingDocument d;
    d.model().kind = ModelKind::Assembly;
    d.sheets().push_back(sheet(springs, withSection));
    views::ViewCache cache(16, 2);
    auto r = d.update(m, cache);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return d;
}

const ComputedView& cview(const DrawingDocument& d, const std::string& id) {
    for (const ComputedView& v : d.computedSheets()[0].views)
        if (v.id == id) return v;
    throw std::runtime_error("no view " + id);
}

}  // namespace

TEST(DrawingSpringsDocument, ParametersAreReadFromTheModel) {
    const auto doc = springAssembly(2, 16, 2, 2, 20);
    auto snap = snapshotAssembly(doc);
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    ASSERT_EQ(snap.value().springs.size(), 1u);
    EXPECT_TRUE(snap.value().fastenerWarnings.empty());
    const an::SpringInfo& s = snap.value().springs[0];
    EXPECT_NEAR(s.wire, 2, 1e-9);
    EXPECT_NEAR(s.meanDiameter, 16, 1e-9);
    EXPECT_NEAR(s.freeLength, 20, 1e-9);
    EXPECT_NEAR(s.activeCoils, 2, 1e-9);
    EXPECT_NEAR(s.endCoils, 2, 1e-9);
    EXPECT_NEAR(s.axis.z, 1.0, 1e-9);
    EXPECT_NEAR(an::springPitch(s), 8.5, 1e-9);  // (20 - 1.5 * 2) / 2
}

TEST(DrawingSpringsDocument, SectionsOfTheWireInPlaceOfTheModelLines) {
    const auto doc = springAssembly(2, 16, 2, 2, 20);
    const ModelSnapshot m = snapshotAssembly(doc).value();
    DrawingDocument off = updated(m, false, false);
    EXPECT_TRUE(cview(off, "F").springs.empty());
    const std::size_t modelEdges = cview(off, "F").sheetView.view.edges.size();
    DrawingDocument on = updated(m, true);
    const ComputedView& f = cview(on, "F");
    ASSERT_EQ(f.springs.size(), 1u);
    EXPECT_EQ(f.springs[0].view, an::SpringView::Axial);
    EXPECT_LT(f.sheetView.view.edges.size(), modelEdges);
    // Exterior style is the default of the view: the images are drawn by renderSprings with SpringStyle::Section
    // in the section; here the axial image gives circles at (+-D/2, z) with the analytic centres.
    const double z[9] = {-0.5, 0.5, 1.5, 5.75, 10.0, 14.25, 18.5, 19.5, 20.5};
    const auto lines = an::springLines(f.springs[0], f.sheetView, {});
    const double sc = f.sheetView.scale;
    for (int j = 2; j <= 6; ++j) {  // the sections that lie inside the end faces are whole circles
        const double t = j % 2 == 0 ? 8.0 : -8.0;
        // Axis up: +w points to -x on the sheet.
        const Point2 c{f.sheetView.anchor.x - sc * t, f.sheetView.anchor.y + sc * z[j]};
        bool found = false;
        for (const auto& l : lines)
            if (const auto* k = std::get_if<Circle>(&l.curve)) found = found || (symtest::samePoint(k->center, c, 1e-6) && std::abs(k->radius - sc) < 1e-9);
        EXPECT_TRUE(found) << j;
    }
    // Axial section: the spring is not hatched, its model lines are replaced.
    const ComputedView& a = cview(on, "A");
    ASSERT_TRUE(a.section);
    ASSERT_EQ(a.springs.size(), 1u);
    for (std::size_t i = 0; i < a.section->regions.size(); ++i) {
        const int owner = a.section->regionOwner[i];
        EXPECT_NE(owner, int(m.springs[0].child)) << "the spring is hatched";
    }
    // The model lines of the spring are replaced too: no edge of the spring child is left on the section view.
    const auto childOfSpring = [&](const views::ViewEdge& e) {
        if (e.edgeIndex && *e.edgeIndex < m.edgeChild.size()) return m.edgeChild[*e.edgeIndex] == m.springs[0].child;
        return false;
    };
    for (const views::ViewEdge& e : a.sheetView.view.edges) EXPECT_FALSE(childOfSpring(e));
}

TEST(DrawingSpringsDocument, ChangedParameterMovesTheImage) {
    const ModelSnapshot a = snapshotAssembly(springAssembly(2, 16, 2, 2, 20)).value();
    const ModelSnapshot b = snapshotAssembly(springAssembly(2, 24, 2, 2, 20)).value();
    DrawingDocument da = updated(a, true, false), db = updated(b, true, false);
    const ComputedView& fa = cview(da, "F");
    const ComputedView& fb = cview(db, "F");
    ASSERT_EQ(fa.springs.size(), 1u);
    ASSERT_EQ(fb.springs.size(), 1u);
    // The circles of the sections of a wider spring are 4 mm of the model further from the axis on each side.
    auto maxX = [](const ComputedView& v) {
        double mx = -1e18;
        for (const auto& l : an::springLines(v.springs[0], v.sheetView, {}))
            if (const auto* c = std::get_if<Circle>(&l.curve)) mx = std::max(mx, c->center.x);
        return mx - v.sheetView.anchor.x;
    };
    EXPECT_NEAR(maxX(fb) / fb.sheetView.scale - maxX(fa) / fa.sheetView.scale, 4.0, 1e-6);
}

TEST(DrawingSpringsDocument, ManyTurnsAreAbbreviatedAndExported) {
    const ModelSnapshot m = snapshotAssembly(springAssembly(2, 16, 6, 2, 40)).value();
    DrawingDocument d = updated(m, true, false);
    const ComputedView& f = cview(d, "F");
    ASSERT_EQ(f.springs.size(), 1u);
    const auto lines = an::springLines(f.springs[0], f.sheetView, {});
    EXPECT_EQ(symtest::count(lines, LineType::DashDotThin), 2u);
    auto sheets = d.render(nullptr);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    auto dxf = writeDxf(sheets.value()[0]);
    ASSERT_TRUE(dxf.ok());
    const dv2test::DxfFile file = dv2test::parseDxf(dxf.value());
    std::size_t circles = 0, centerLines = 0;
    for (const auto& o : *file.section("ENTITIES")) {
        circles += o.type == "CIRCLE";
        centerLines += o.type == "LINE" && o.first(6).value_or("") == "GOST_DASHDOT_THIN";
    }
    EXPECT_GE(circles, 4u);
    EXPECT_GE(centerLines, 2u);
    ASSERT_TRUE(writeSvg(sheets.value()[0]).ok());
    ASSERT_TRUE(writePdf(sheets.value()[0]).ok());
}

namespace {

// A body with the end faces named like the faces of a library spring, and the given attributes on the first one.
std::shared_ptr<const bendcore::modeling::NamedShape> endFacesWith(const bendcore::modeling::ElementAttributes& attrs, TopoDS_Shape* shapeOut) {
    namespace m = bendcore::modeling;
    const TopoDS_Shape body = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp::DZ()), 8, 20).Shape();
    m::NamingRequest req;
    req.featureId = "Spring";
    req.result = body;
    for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face f = TopoDS::Face(ex.Current());
        BRepAdaptor_Surface sf(f);
        if (sf.GetType() != GeomAbs_Plane) continue;
        const bool bottom = BRep_Tool::Surface(f) && sf.Plane().Location().Z() < 1;
        req.roles.push_back({f, bottom ? "End1" : "End2", bottom ? attrs : m::ElementAttributes{}});
    }
    auto named = m::buildNamedShape(req);
    EXPECT_TRUE(named.ok());
    *shapeOut = body;
    return std::make_shared<const m::NamedShape>(named.value());
}

}  // namespace

// The model has the end faces of a spring but no parameters: a warning, the lines of the model stay.
TEST(DrawingSpringsDocument, EndFacesWithoutParametersGiveAWarning) {
    TopoDS_Shape body;
    const auto bare = endFacesWith({{"standard.family", "spring"}}, &body);
    std::string why;
    EXPECT_FALSE(an::recognizeSpring(*bare, &why));
    EXPECT_NE(why.find("no parameters"), std::string::npos) << why;

    auto doc = std::make_shared<AssemblyDocument>("Пружина");
    EXPECT_TRUE(doc->setProperties(doc->root(), {"КР.01.000", "Узел", "", std::nullopt}).ok());
    const DefinitionId id = doc->addPart("coil", {body, bare}, {"КР.01.003", "Пружина", "Сталь 65Г", 7850}).value();
    doc->addOccurrence(id, Transform::identity(), "Пружина").value();
    ModelSnapshot m = snapshotAssembly(doc).value();
    EXPECT_TRUE(m.springs.empty());
    ASSERT_FALSE(m.fastenerWarnings.empty());
    EXPECT_NE(m.fastenerWarnings.front().find("spring"), std::string::npos);
    DrawingDocument d;
    d.model().kind = ModelKind::Assembly;
    d.sheets().push_back(sheet(true, false));
    views::ViewCache cache(16, 2);
    auto r = d.update(m, cache);
    ASSERT_TRUE(r.ok()) << r.error().message;  // not an error: a warning only
    bool warned = false;
    for (const std::string& w : r.value().warnings) warned = warned || w.find("spring") != std::string::npos;
    EXPECT_TRUE(warned);
    EXPECT_TRUE(cview(d, "F").springs.empty());
}

// The hand of the coil is read from the model when it records it; the springs of the library are right-hand.
TEST(DrawingSpringsDocument, HandOfTheCoilComesFromTheModel) {
    auto part = fs::makeCompressionSpring(2, 14, 5, 2, 40);
    ASSERT_TRUE(part.ok());
    const auto right = an::recognizeSpring(*part.value().elementMap);
    ASSERT_TRUE(right);
    EXPECT_TRUE(right->rightHand);
    TopoDS_Shape body;
    const auto left = endFacesWith({{"standard.family", "spring"}, {"standard.d", "2"}, {"standard.D", "14"}, {"standard.n", "5"},
                                    {"standard.n1", "7"}, {"standard.l0", "40"}, {"standard.hand", "left"}},
                                   &body);
    const auto info = an::recognizeSpring(*left);
    ASSERT_TRUE(info);
    EXPECT_FALSE(info->rightHand);
}
