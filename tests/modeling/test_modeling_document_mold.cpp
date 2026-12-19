// Mould nodes of the part tree (PART_LEVEL2_PLAN D1, docs/modeling/MOLDS.md; format v25): MoldScale, PartingLine,
// PartingSurface and MoldSplit on a box. References are formulas: the blank (L k + 2 m)(W k + 2 m)(H k + 2 m) minus
// the shrunk box L k * W k * H k. Scenario "change a size -> the rebuild keeps the dependent operations" is
// checked through the document variables.

#include "modeling_document_test_util.hpp"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepGProp.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>

#include <nlohmann/json.hpp>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

double solidsVolume(const PartDocument& doc) {
    double total = 0.0;
    const NamedShape s = doc.finalShape();
    if (s.isNull()) return 0.0;
    for (TopExp_Explorer ex(s.shape(), TopAbs_SOLID); ex.More(); ex.Next()) {
        GProp_GProps p;
        BRepGProp::VolumeProperties(ex.Current(), p, 1e-9, false, false);
        total += p.Mass();
    }
    return total;
}

int solidCount(const PartDocument& doc) {
    int n = 0;
    for (TopExp_Explorer ex(doc.finalShape().shape(), TopAbs_SOLID); ex.More(); ex.Next()) ++n;
    return n;
}

bool built(const PartDocument& doc, const std::string& id) {
    const FeatureState st = info(doc, id).state;
    return st == FeatureState::Ok || st == FeatureState::Warning;
}

// Edges of the whole part whose centre lies at the height z.
std::vector<TopoDS_Shape> edgesAtZ(const PartDocument& doc, double z) {
    std::vector<TopoDS_Shape> out;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(doc.finalShape().shape(), TopAbs_EDGE, edges);
    for (int i = 1; i <= edges.Extent(); ++i) {
        GProp_GProps p;
        BRepGProp::LinearProperties(edges(i), p);
        if (std::abs(p.CentreOfMass().Z() - z) < 1e-6) out.push_back(edges(i));
    }
    return out;
}

void addBoxChain(PartDocument& doc, double shrinkPercent) {
    setVar(doc, "L", 40);
    setVar(doc, "W", 30);
    setVar(doc, "H", 10);
    add(doc, {"Box", "Block", "", {{"length", "L"}, {"width", "W"}, {"height", "H"}}, {}, {}, false});
    add(doc, {"MoldScale", "Shrink", "", {{"shrink", num(shrinkPercent)}}, {}, {}, false});
    add(doc, {"PartingLine", "Line", "", {}, {}, {{"pull", "+Z"}, {"vertical", "lower"}}, false});
    add(doc, {"PartingSurface", "Surf", "", {{"width", "10"}}, {}, {}, false, {{"line", "Line"}}});
    add(doc, {"MoldSplit", "Split", "", {{"marginX", "5"}, {"marginY", "5"}, {"marginZ", "5"}}, {}, {}, false, {{"line", "Line"}, {"parting", "Surf"}}});
}

double expectedMould(double L, double W, double H, double s, double m) {
    const double k = 1.0 + s / 100.0;
    return (L * k + 2 * m) * (W * k + 2 * m) * (H * k + 2 * m) - L * k * W * k * H * k;
}

}  // namespace

TEST(MoldDocument, ChainSplitsTheShrunkBoxAndFollowsTheSizes) {
    PartDocument doc(partRegistry());
    addBoxChain(doc, 0.5);
    doc.rebuild();
    for (const char* id : {"Shrink", "Line", "Surf", "Split"}) ASSERT_TRUE(built(doc, id)) << id << ": " << messages(info(doc, id));
    EXPECT_EQ(solidCount(doc), 2) << "matrix and punch";
    EXPECT_NEAR(solidsVolume(doc), expectedMould(40, 30, 10, 0.5, 5), 1e-6 * 20000);
    // Change a size: the dependent operations are rebuilt.
    setVar(doc, "H", 25);
    setVar(doc, "L", 60);
    doc.rebuild();
    for (const char* id : {"Line", "Surf", "Split"}) ASSERT_TRUE(built(doc, id)) << id << ": " << messages(info(doc, id));
    EXPECT_NEAR(solidsVolume(doc), expectedMould(60, 30, 25, 0.5, 5), 1e-6 * 60000);
    // Change the shrinkage and a margin.
    ASSERT_TRUE(doc.setParameter("Shrink", "shrink", "2").ok());
    ASSERT_TRUE(doc.setParameter("Split", "marginZ", "8").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Split")) << messages(info(doc, "Split"));
    const double k = 1.02;
    EXPECT_NEAR(solidsVolume(doc), (60 * k + 10) * (30 * k + 10) * (25 * k + 16) - 60 * 30 * 25 * k * k * k, 1e-6 * 80000);
}

TEST(MoldDocument, AxisShrinkageScalesTheVolumeByTheProduct) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Block", "", {{"length", "20"}, {"width", "10"}, {"height", "30"}}, {}, {}, false});
    add(doc, {"MoldScale", "Shrink", "", {{"shrinkX", "1"}, {"shrinkY", "2"}, {"shrinkZ", "3"}}, {}, {{"mode", "axes"}, {"center", "bodyCentre"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Shrink")) << messages(info(doc, "Shrink"));
    EXPECT_NEAR(solidsVolume(doc), 6000.0 * 1.01 * 1.02 * 1.03, 1e-6 * 6000);
}

TEST(MoldDocument, ManualExclusionOfTheUpperContourKeepsTheSplit) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Block", "", {{"length", "40"}, {"width", "30"}, {"height", "10"}}, {}, {}, false});
    add(doc, {"PartingLine", "Line", "", {}, {}, {{"vertical", "both"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Line")) << messages(info(doc, "Line"));
    const NamedShape shape = doc.finalShape();
    std::vector<TopoReference> refs;
    for (const auto& e : edgesAtZ(doc, 10.0)) refs.push_back(refTo(shape, e));
    ASSERT_EQ(refs.size(), 4u);
    ASSERT_TRUE(doc.setReferences("Line", "exclude", refs).ok());
    add(doc, {"PartingSurface", "Surf", "", {{"width", "10"}}, {}, {}, false, {{"line", "Line"}}});
    add(doc, {"MoldSplit", "Split", "", {}, {}, {}, false, {{"line", "Line"}}});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Surf")) << messages(info(doc, "Surf"));
    ASSERT_TRUE(built(doc, "Split")) << messages(info(doc, "Split"));
    EXPECT_NEAR(solidsVolume(doc), 50.0 * 40 * 20 - 40 * 30 * 10, 1e-6 * 40000) << "margins 5: (40+10)(30+10)(10+10) - the box";
    // Without the exclusion the two levels are refused by the split.
    ASSERT_TRUE(doc.setReferences("Line", "exclude", {}).ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Split").state, FeatureState::Error);
}

TEST(MoldDocument, SaveOpenAndFormatVersion) {
    PartDocument doc(partRegistry());
    addBoxChain(doc, 0.5);
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 25);
    EXPECT_GE(PartDocument::kFormatVersion, 25);
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    loaded.value().rebuild();
    EXPECT_NEAR(solidsVolume(loaded.value()), solidsVolume(doc), 1e-9);
    auto again = loaded.value().toJson();
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(json::parse(again.value()).at("features"), j.at("features"));
    json n = j;
    n["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(n.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
    // A part without mould nodes keeps the old version.
    PartDocument plain(partRegistry());
    add(plain, {"Box", "Block", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    auto pt = plain.toJson();
    ASSERT_TRUE(pt.ok());
    EXPECT_LT(json::parse(pt.value()).at("version").get<int>(), 25);
}
