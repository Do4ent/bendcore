// Sections of level 2 on documents: the rib of a bracket is recognised in the model snapshot
// (A1-0, prototype P1) and later the manual hatching, the rules of ribs and the broken sections.
// References are closed-form values of known geometry (docs/drawing/SECTIONS_LEVEL2.md).

#include "test_drawing_document_support.hpp"

#include "../modeling/reference_parts.hpp"

#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gtest/gtest.h>

#include <cmath>

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::document;
using bendcore::drawing_v2::views::Vec3;
using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;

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
    add(doc, {"Box", "Base", "", {{"length", "100"}, {"width", "60"}, {"height", "10"}}, {}, {}, false});
    add(doc, {"Box", "Wall", "", {{"length", "10"}, {"width", "60"}, {"height", "80"}}, {}, {}, false});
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
