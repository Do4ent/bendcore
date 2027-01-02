// Saved geometry analyses of the part (B6; docs/modeling/ANALYSIS_LEVEL2.md): parameters and elements are
// kept in the document, elements follow the model through a rebuild, the results are the analytic ones, the
// file round trip (v19) keeps them, a document without analyses keeps its lower version, undo restores them.

#include "modeling_document_test_util.hpp"

#include <BRepPrimAPI_MakeBox.hxx>
#include <nlohmann/json.hpp>

#include <cmath>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

PartDocument plate() {
    PartDocument doc(partRegistry());
    setVar(doc, "W", 40);
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    sk.sketch = centredRectangle("W", "30");
    add(doc, sk);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", "20"}};
    ex.links = {{"sketch", "Profile"}};
    add(doc, ex);
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc;
}

template <class T>
const T& as(const AnalysisRun& run) {
    EXPECT_TRUE(std::holds_alternative<T>(run));
    return std::get<T>(run);
}

}  // namespace

TEST(PartAnalysis, ThicknessOfSelectedFacesFollowsTheModel) {
    PartDocument doc = plate();
    const NamedShape s = doc.finalShape();
    SavedAnalysis a;
    a.kind = AnalysisKind::Thickness;
    a.elements = {refTo(s, planarFace(s.shape(), gp::DZ(), 20)), refTo(s, planarFace(s.shape(), gp::DZ().Reversed(), 0))};
    a.numbers = {{"thinBelow", 25.0}};
    auto id = doc.addAnalysis(a);
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(id.value(), "Analysis001");
    auto run = doc.runAnalysis(doc.analyses()[0].saved);
    ASSERT_TRUE(run.ok()) << run.error().message;
    EXPECT_NEAR(as<analysis::ThicknessResult>(run.value()).minThickness, 20.0, 1e-6);
    EXPECT_NEAR(as<analysis::ThicknessResult>(run.value()).maxThickness, 20.0, 1e-6);
    EXPECT_GT(as<analysis::ThicknessResult>(run.value()).thin, 0u);
    // The sketch dimension and the distance change: the references find the faces again.
    setVar(doc, "W", 60);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    const auto info = doc.analyses();
    ASSERT_EQ(info.size(), 1u);
    EXPECT_FALSE(info[0].dangling) << info[0].reason;
    EXPECT_EQ(info[0].elementIndices.size(), 2u);
    auto again = doc.runAnalysis(info[0].saved);
    ASSERT_TRUE(again.ok());
    EXPECT_NEAR(as<analysis::ThicknessResult>(again.value()).minThickness, 20.0, 1e-6);
}

TEST(PartAnalysis, DraftDirectionFromAFaceAndCompareWithAStep) {
    PartDocument doc = plate();
    const NamedShape s = doc.finalShape();
    SavedAnalysis d;
    d.kind = AnalysisKind::Draft;
    d.texts = {{"direction", "face"}};
    d.numbers = {{"thresholdDeg", 3.0}};
    d.elements = {refTo(s, planarFace(s.shape(), gp::DZ(), 20))};
    auto run = doc.runAnalysis(d);
    ASSERT_TRUE(run.ok()) << run.error().message;
    const auto& r = as<analysis::DraftResult>(run.value());
    EXPECT_EQ(r.faceCount[static_cast<int>(analysis::DraftClass::Vertical)], 4u);
    EXPECT_EQ(r.faceCount[static_cast<int>(analysis::DraftClass::Positive)], 1u);
    EXPECT_EQ(r.faceCount[static_cast<int>(analysis::DraftClass::Negative)], 1u);

    // A step of the tree against the final shape: the sketch is not a body, the extrusion itself equals the result.
    SavedAnalysis c;
    c.kind = AnalysisKind::Compare;
    c.texts = {{"against", "after:Body"}};
    auto cmp = doc.runAnalysis(c);
    ASSERT_TRUE(cmp.ok()) << cmp.error().message;
    EXPECT_NEAR(as<analysis::CompareResult>(cmp.value()).maxDeviation, 0.0, 1e-9);
    // An external body replaces the reference: the same plate 3 mm higher.
    const TopoDS_Shape other = BRepPrimAPI_MakeBox(gp_Pnt(-20, -15, 3), 40, 30, 20).Shape();
    auto ext = doc.runAnalysis(c, &other);
    ASSERT_TRUE(ext.ok()) << ext.error().message;
    EXPECT_NEAR(as<analysis::CompareResult>(ext.value()).maxDeviation, 3.0, 1e-6);
    c.texts = {{"against", "nowhere"}};
    EXPECT_FALSE(doc.runAnalysis(c).ok());
    SavedAnalysis zebra;
    zebra.kind = AnalysisKind::Zebra;
    EXPECT_TRUE(doc.runAnalysis(zebra).ok());
}

TEST(PartAnalysis, ValidationAndDanglingElements) {
    PartDocument doc = plate();
    SavedAnalysis bad;
    bad.kind = AnalysisKind::Check;
    bad.numbers = {{"nonsense", 1.0}};
    EXPECT_FALSE(doc.addAnalysis(bad).ok());
    bad.numbers = {{"smallEdge", std::nan("")}};
    EXPECT_FALSE(doc.addAnalysis(bad).ok());
    SavedAnalysis noAgainst;
    noAgainst.kind = AnalysisKind::Compare;
    EXPECT_FALSE(doc.addAnalysis(noAgainst).ok());
    SavedAnalysis datum;
    datum.kind = AnalysisKind::Draft;
    datum.texts = {{"direction", "datum"}, {"datum", "NoSuchPlane"}};
    EXPECT_FALSE(doc.addAnalysis(datum).ok());
    EXPECT_TRUE(doc.analyses().empty());

    const NamedShape s = doc.finalShape();
    SavedAnalysis a;
    a.kind = AnalysisKind::Undercut;
    a.texts = {{"direction", "face"}};
    TopoReference ghost = refTo(s, planarFace(s.shape(), gp::DZ(), 20));
    ghost.name = "Gone.Face99";
    ghost.signature = GeometricSignature{};
    a.elements = {ghost};
    auto id = doc.addAnalysis(a);
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_TRUE(doc.analyses()[0].dangling);
    EXPECT_FALSE(doc.runAnalysis(doc.analyses()[0].saved).ok());
    EXPECT_FALSE(doc.addAnalysis(SavedAnalysis{id.value(), "", AnalysisKind::Zebra, {}, {}, {}}).ok());  // duplicate id
}

TEST(PartAnalysis, FileRoundTripUndoAndVersion) {
    PartDocument doc = plate();
    {
        auto plain = doc.toJson();
        ASSERT_TRUE(plain.ok());
        EXPECT_LT(json::parse(plain.value()).at("version").get<int>(), 19);  // no analyses: the lower version
    }
    SavedAnalysis a;
    a.kind = AnalysisKind::Comb;
    a.name = "Comb of the edges";
    a.numbers = {{"scale", 12.5}, {"density", 30.0}};
    ASSERT_TRUE(doc.addAnalysis(a).ok());
    SavedAnalysis z;
    z.kind = AnalysisKind::Zebra;
    z.numbers = {{"count", 12.0}, {"width", 0.4}, {"angleDeg", 30.0}};
    z.texts = {{"mode", "isophote"}};
    ASSERT_TRUE(doc.addAnalysis(z).ok());
    EXPECT_GE(PartDocument::kFormatVersion, 19);
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version").get<int>(), 19);
    ASSERT_EQ(j.at("analyses").size(), 2u);
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const auto info = loaded.value().analyses();
    ASSERT_EQ(info.size(), 2u);
    EXPECT_EQ(info[0].saved.name, "Comb of the edges");
    EXPECT_EQ(info[0].saved.numbers.at("scale"), 12.5);
    EXPECT_EQ(info[1].saved.texts.at("mode"), "isophote");
    EXPECT_NEAR(loaded.value().finalShape().isNull() ? 0.0 : volume(loaded.value().finalShape().shape()), 40.0 * 30.0 * 20.0, 1e-6);

    ASSERT_TRUE(doc.editAnalysis("Analysis001", [&] { SavedAnalysis e = a; e.numbers["scale"] = 3.0; return e; }()).ok());
    EXPECT_EQ(doc.analyses()[0].saved.numbers.at("scale"), 3.0);
    ASSERT_TRUE(doc.removeAnalysis("Analysis002").ok());
    EXPECT_EQ(doc.analyses().size(), 1u);
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_EQ(doc.analyses().size(), 2u);
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_EQ(doc.analyses()[0].saved.numbers.at("scale"), 12.5);
    EXPECT_FALSE(doc.removeAnalysis("Nothing").ok());

    // A newer file is refused.
    json newer = j;
    newer["version"] = PartDocument::kFormatVersion + 1;
    auto refused = PartDocument::fromJson(newer.dump(), partRegistry());
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::Unsupported);
    // An unknown kind in the file is a parse error.
    json odd = j;
    odd["analyses"][0]["kind"] = "magic";
    EXPECT_FALSE(PartDocument::fromJson(odd.dump(), partRegistry()).ok());
}
