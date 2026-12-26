// Rolling-element symbols of bearings in an assembly section (GOST 2.420): with bearingSymbol = rollingElement the
// section shows the circle of the ball instead of the diagonals; the size is the table value 0.3 (D - d).

#include "test_drawing_document_support.hpp"
#include "test_symbol_support.hpp"

#include <bendcore/drawing_v2/bearings.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gtest/gtest.h>

#include <cmath>

using namespace ddtest;
using namespace bendcore::assembly_v2;
namespace an = bendcore::drawing_v2::annotations;

namespace {

TopoDS_Shape ring(double d, double D, double B) {
    const gp_Ax2 ax(gp_Pnt(0, 0, 0), gp::DZ());
    BRepAlgoAPI_Cut cut(BRepPrimAPI_MakeCylinder(ax, D / 2, B).Shape(), BRepPrimAPI_MakeCylinder(ax, d / 2, B).Shape());
    cut.Build();
    return cut.Shape();
}

TopoDS_Shape ballBearing(double d, double D, double B) {
    const double t = (D - d) / 2;
    BRep_Builder bb;
    TopoDS_Compound c;
    bb.MakeCompound(c);
    bb.Add(c, ring(d, d + t / 2, B));
    bb.Add(c, ring(D - t / 2, D, B));
    const double rc = (d + D) / 4;
    for (int i = 0; i < 8; ++i) {
        const double a = 2 * 3.14159265358979323846 * i / 8;
        bb.Add(c, BRepPrimAPI_MakeSphere(gp_Pnt(rc * std::cos(a), rc * std::sin(a), B / 2), 0.24 * t).Shape());
    }
    return c;
}

}  // namespace

TEST(DrawingBearingsSymbols, BallCircleInTheSection) {
    auto doc = std::make_shared<AssemblyDocument>("Опора");
    EXPECT_TRUE(doc->setProperties(doc->root(), {"КР.01.000", "Узел", "", std::nullopt}).ok());
    const DefinitionId bearing = doc->addPart("b", {ballBearing(25, 52, 15), nullptr}, {"", "Шарикоподшипник 1", "ШХ15", 7810}).value();
    doc->addOccurrence(bearing, Transform::identity(), "П1").value();
    // A block beside the bearing: the section needs a hatched figure.
    const DefinitionId block = doc->addPart("block", {BRepPrimAPI_MakeBox(gp_Pnt(60, -5, 0), gp_Pnt(70, 5, 15)).Shape(), nullptr}, {"ОП.01.001", "Корпус", "СЧ 20", 7200}).value();
    doc->addOccurrence(block, Transform::identity(), "К1").value();
    const ModelSnapshot m = snapshotAssembly(doc).value();
    ASSERT_EQ(m.bearings.size(), 1u);
    EXPECT_EQ(m.bearings[0].rolling, an::BearingInfo::Rolling::Ball);
    DrawingDocument d;
    d.model().kind = ModelKind::Assembly;
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    f.kind = ViewKind::Base;
    f.centerLines = false;
    s.views.push_back(f);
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
    a.bearingSymbol = an::BearingSymbol::RollingElement;
    s.views.push_back(a);
    d.sheets().push_back(s);
    views::ViewCache cache(16, 2);
    ASSERT_TRUE(d.update(m, cache).ok());
    const ComputedView* cv = nullptr;
    for (const ComputedView& v : d.computedSheets()[0].views)
        if (v.id == "A") cv = &v;
    ASSERT_TRUE(cv);
    ASSERT_EQ(cv->bearings.size(), 1u);
    const double sc = cv->sheetView.scale;
    // Circles of diameter 0.3 (D - d) = 8.1 centred at (B/2, +-(d + D)/4) = (7.5, +-19.25) of the view (x across, z along).
    std::size_t circles = 0;
    std::vector<symtest::SymbolLine> v;
    for (const auto& l : an::bearingLines(cv->bearings[0], cv->sheetView, {}, an::BearingSymbol::RollingElement)) {
        v.push_back({std::visit([](const auto& c) { return std::variant<LineSeg, Arc, Circle>(c); }, l.curve), l.lineType, l.layer});
        if (const auto* c = std::get_if<Circle>(&l.curve)) {
            ++circles;
            EXPECT_NEAR(c->radius, 0.3 * 27 / 2 * sc, 1e-9);
            const double x = (c->center.x - cv->sheetView.anchor.x) / sc, z = (c->center.y - cv->sheetView.anchor.y) / sc;
            EXPECT_NEAR(z, 7.5, 1e-6);
            EXPECT_NEAR(std::abs(x), 19.25, 1e-6);
        }
    }
    EXPECT_EQ(circles, 2u);
    symtest::expectExports(v);
    // The rendered sheet carries the circles (and no diagonals of the bearing).
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    d.setFont(font);
    auto sheets = d.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    std::size_t drawn = 0;
    for (const auto& e : sheets.value()[0].entities())
        if (const auto* c = std::get_if<Circle>(&e.geometry)) drawn += std::abs(c->radius - 0.3 * 27 / 2 * sc) < 1e-9;
    EXPECT_EQ(drawn, 2u);
}
