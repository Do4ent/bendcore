// Обозначение шва ГОСТ 2.312 (выноска с полкой, знак углового шва, замкнутый контур, монтажный шов) и строки
// спецификации списка отрезков (docs/modeling/FRAMES.md, C2b).

#include <bendcore/drawing_v2/weld_marks.hpp>

#include <gtest/gtest.h>

#include <cmath>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::annotations;
namespace bm = bendcore::modeling;

namespace {

WeldSymbolSpec spec() {
    WeldSymbolSpec s;
    s.standardText = "ГОСТ 5264-80-Т1";
    s.sizeText = "4";
    return s;
}

}  // namespace

TEST(AnnotationsWeld, LeaderShelfAndSignOfAVisibleFilletSeam) {
    auto g = weldSymbol({100, 50}, {115, 60}, spec());
    ASSERT_TRUE(g.ok()) << g.error().message;
    const auto& s = g.value();
    ASSERT_EQ(s.lines.size(), 2u);
    // The leader goes from the seam to the knee, the shelf is horizontal and goes away from the seam.
    EXPECT_NEAR(s.lines[0].a.x, 100, 1e-9);
    EXPECT_NEAR(s.lines[0].b.y, 60, 1e-9);
    EXPECT_NEAR(s.lines[1].a.y, 60, 1e-9);
    EXPECT_NEAR(s.lines[1].b.y, 60, 1e-9);
    EXPECT_GT(s.lines[1].b.x, 115);
    EXPECT_EQ(s.fills.size(), 1u);      // the arrow
    ASSERT_EQ(s.polylines.size(), 1u);  // the fillet sign: a closed triangle
    EXPECT_EQ(s.polylines[0].points.size(), 3u);
    EXPECT_TRUE(s.polylines[0].closed);
    ASSERT_EQ(s.labels.size(), 2u);
    EXPECT_GT(s.labels[0].position.y, 60);  // a visible seam: above the shelf
    EXPECT_EQ(s.labels[1].text, "4");
    EXPECT_TRUE(s.circles.empty());
}

TEST(AnnotationsWeld, InvisibleContourAndFieldFlags) {
    WeldSymbolSpec sp = spec();
    sp.visible = false;
    sp.contour = true;
    sp.field = true;
    auto g = weldSymbol({100, 50}, {85, 60}, sp);  // the knee is on the left of the seam: the shelf goes left
    ASSERT_TRUE(g.ok()) << g.error().message;
    const auto& s = g.value();
    EXPECT_LT(s.lines[1].b.x, 85);
    EXPECT_LT(s.labels[0].position.y, 60);  // below the shelf
    ASSERT_EQ(s.circles.size(), 1u);
    EXPECT_NEAR(s.circles[0].radius, 1.75, 1e-9);
    EXPECT_NEAR(s.circles[0].center.x, 85, 1e-9);
    EXPECT_EQ(s.lines.size(), 3u);  // leader, shelf, the pole of the flag
    EXPECT_EQ(s.fills.size(), 2u);  // arrow and pennant
}

TEST(AnnotationsWeld, ErrorsAndTheMarksOfAList) {
    WeldSymbolSpec bad;
    EXPECT_FALSE(weldSymbol({0, 0}, {5, 5}, bad).ok());
    EXPECT_FALSE(weldSymbol({1, 1}, {1, 1}, spec()).ok());
    bm::WeldSeam a, b;
    a.name = "W1";
    a.standard = "GOST 5264";
    a.designation = "\xD0\xA2" "1";
    a.leg = 4;
    a.anchor = gp_Pnt(10, 20, 0);
    b = a;
    b.name = "W2";
    b.dashLength = 50;
    b.pitch = 100;
    auto marks = weldMarks({a, b}, [](const gp_Pnt& p) { return Point2{p.X(), p.Y()}; });
    ASSERT_TRUE(marks.ok()) << marks.error().message;
    ASSERT_EQ(marks.value().size(), 2u);
    EXPECT_EQ(marks.value()[1].labels[1].text, "4-50Z100");
    EXPECT_NEAR(marks.value()[1].lines[0].b.y - marks.value()[0].lines[0].b.y, 8.0, 1e-9);  // staggered
    EXPECT_FALSE(weldMarks({a}, nullptr).ok());
}

TEST(AnnotationsWeld, SpecificationRowsOfACutList) {
    bm::CutListRow member;
    member.kind = "member";
    member.standard = "GOST 30245";
    member.designation = "40x40x3";
    member.length = 1040;
    member.angle[0] = member.angle[1] = 45;
    member.quantity = 2;
    member.massEach = 3.4;
    bm::CutListRow cap;
    cap.kind = "EndCap";
    cap.designation = "40x40x3 t=5";
    cap.quantity = 2;
    cap.massEach = 0.123;
    const auto items = cutListSpecItems({member, cap}, 3);
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items[0].position, 3);
    EXPECT_EQ(items[0].name, "GOST 30245 40x40x3 L=1040");
    EXPECT_EQ(items[0].quantity, 2);
    EXPECT_EQ(items[1].position, 4);
    EXPECT_EQ(items[1].name, "Заглушка 40x40x3 t=5");
    EXPECT_NEAR(*items[1].mass, 0.123, 1e-12);
}
