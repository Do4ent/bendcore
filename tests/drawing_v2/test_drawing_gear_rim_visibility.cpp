// Visibility of the rim lines of meshing gears (GOST 2.402): the tooth tips of the rear wheel inside the
// tooth zone of the front one are hidden, the tips of the front wheel are visible, the tip circles on the
// end view are visible. Dimensions are computed here from the formulas of GOST 16532 (d = m z,
// da = d + 2m, df = d - 2.5m), not taken from the gear code.

#include <bendcore/drawing_v2/gears.hpp>

#include <gtest/gtest.h>

#include <cmath>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::annotations;

namespace {

GearImage wheel(int z, Point2 origin, GearAspect aspect, std::size_t child) {
    GearImage g;
    g.spec.module = 2.0;
    g.spec.teeth = z;
    g.spec.width = 20.0;
    g.geometry.d = 2.0 * z;
    g.geometry.da = 2.0 * z + 4.0;
    g.geometry.df = 2.0 * z - 5.0;
    g.aspect = aspect;
    g.origin = origin;
    g.axis = {1.0, 0.0};
    g.along = 1.0;
    g.child = child;
    return g;
}

views::ViewEdge line(double x0, double y, double x1, views::Visibility v) {
    views::ViewEdge e;
    e.curve = LineSeg{{x0, y}, {x1, y}};
    e.visibility = v;
    return e;
}

}  // namespace

TEST(DrawingGearRimVisibility, SideViewTipsInTheMeshZone) {
    // Front: z = 20 at (0, 0), rear: z = 40 at (0, 60): centre distance (40 + 80) / 2 = 60.
    std::vector<GearImage> imgs{wheel(20, {0, 0}, GearAspect::Side, 1), wheel(40, {0, 60}, GearAspect::Side, 2)};
    const auto meshes = gearMeshes(imgs);
    ASSERT_EQ(meshes.size(), 1u);
    EXPECT_EQ(meshes[0].front, 0u);  // the pinion is in front
    EXPECT_EQ(meshes[0].rear, 1u);
    using V = views::Visibility;
    std::vector<views::ViewEdge> edges{
        line(-10, 18, 30, V::Visible),   // rear tip line: y = 60 - 42 = 18, inside the zone y in [17.5, 22]
        line(-10, 22, 30, V::Hidden),    // front tip line: y = 22, inside the zone of the rear wheel [18, 22.5]
        line(-10, 22.5, 30, V::Visible), // rear root line: outside the zone of the front wheel
        line(-10, 17.5, 30, V::Visible), // front root line: outside the zone of the rear wheel
    };
    const EdgeChildOf childOf = [](const views::ViewEdge& e) -> std::optional<std::size_t> {
        const double y = std::get<LineSeg>(e.curve).a.y;
        return (y == 18 || y == 22.5) ? 2u : 1u;
    };
    applyGearMesh(edges, imgs, meshes, childOf);
    std::vector<std::pair<LineSeg, V>> out;
    for (const auto& e : edges) out.push_back({std::get<LineSeg>(e.curve), e.visibility});
    auto find = [&](double y, double x0, double x1) {
        for (const auto& [s, v] : out)
            if (std::abs(s.a.y - y) < 1e-9 && std::abs(std::min(s.a.x, s.b.x) - x0) < 0.01 && std::abs(std::max(s.a.x, s.b.x) - x1) < 0.01)
                return std::optional<V>(v);
        return std::optional<V>();
    };
    // The rear tip line is cut at the ends of the front rim [0, 20]: the middle part is hidden.
    ASSERT_TRUE(find(18, 0, 20));
    EXPECT_EQ(*find(18, 0, 20), V::Hidden);
    ASSERT_TRUE(find(18, -10, 0));
    EXPECT_EQ(*find(18, -10, 0), V::Visible);
    ASSERT_TRUE(find(18, 20, 30));
    EXPECT_EQ(*find(18, 20, 30), V::Visible);
    // The front tip line is visible in the zone [0, 20] of the rear rim, the rest keeps the old visibility.
    ASSERT_TRUE(find(22, 0, 20));
    EXPECT_EQ(*find(22, 0, 20), V::Visible);
    EXPECT_EQ(*find(22, -10, 0), V::Hidden);
    // Lines outside the zones do not change and are not split.
    ASSERT_TRUE(find(22.5, -10, 30));
    EXPECT_EQ(*find(22.5, -10, 30), V::Visible);
    ASSERT_TRUE(find(17.5, -10, 30));
    EXPECT_EQ(*find(17.5, -10, 30), V::Visible);
}

TEST(DrawingGearRimVisibility, EndViewTipCirclesVisible) {
    std::vector<GearImage> imgs{wheel(20, {0, 0}, GearAspect::End, 1), wheel(40, {60, 0}, GearAspect::End, 2)};
    const auto meshes = gearMeshes(imgs);
    ASSERT_EQ(meshes.size(), 1u);
    views::ViewEdge c1, c2, other;
    c1.curve = Circle{{0, 0}, 22};
    c2.curve = Circle{{60, 0}, 42};
    other.curve = Circle{{60, 0}, 30};  // a bore of the wheel: unchanged
    c1.visibility = c2.visibility = other.visibility = views::Visibility::Hidden;
    std::vector<views::ViewEdge> edges{c1, c2, other};
    applyGearMesh(edges, imgs, meshes, [&](const views::ViewEdge& e) -> std::optional<std::size_t> {
        return std::get<Circle>(e.curve).center.x == 0 ? 1u : 2u;
    });
    EXPECT_EQ(edges[0].visibility, views::Visibility::Visible);
    EXPECT_EQ(edges[1].visibility, views::Visibility::Visible);
    EXPECT_EQ(edges[2].visibility, views::Visibility::Hidden);
}

TEST(DrawingGearRimVisibility, NonMeshingWheelsAreNotTouched) {
    std::vector<GearImage> imgs{wheel(20, {0, 0}, GearAspect::Side, 1), wheel(40, {0, 70}, GearAspect::Side, 2)};  // 70 != 60
    EXPECT_TRUE(gearMeshes(imgs).empty());
    std::vector<views::ViewEdge> edges{line(-10, 18, 30, views::Visibility::Visible)};
    applyGearMesh(edges, imgs, {}, [](const views::ViewEdge&) { return std::optional<std::size_t>(2); });
    ASSERT_EQ(edges.size(), 1u);
    EXPECT_EQ(edges[0].visibility, views::Visibility::Visible);
}
