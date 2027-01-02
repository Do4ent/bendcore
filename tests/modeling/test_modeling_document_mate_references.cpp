// Mate references of the part (A1b, docs/modeling/PART_DOCUMENT.md, "Ссылки сопряжений"): a name on
// an element of the final shape, found again after a rebuild through the topological naming,
// dangling when the element is gone, recorded for undo and redo, saved from format version 27
// (a file without references keeps the lower version). The plate and the hole are known by
// construction: 40 x 30 x 20 with a through hole of diameter 10 on the axis Z.

#include "modeling_document_test_util.hpp"

#include <nlohmann/json.hpp>

#include <BRepAdaptor_Surface.hxx>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

PartDocument plateWithHole() {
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
    const NamedShape s = doc.finalShape();
    addSketchCut(doc, "Hole", refTo(s, planarFace(s.shape(), gp::DZ(), 20)), "0", "0", "20", centredCircle("5"), "");
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc;
}

TopoDS_Shape boreFace(const NamedShape& s) {
    for (TopExp_Explorer ex(s.shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface surf(TopoDS::Face(ex.Current()), false);
        if (surf.GetType() == GeomAbs_Cylinder && std::abs(surf.Cylinder().Radius() - 5.0) < 1e-9) return ex.Current();
    }
    ADD_FAILURE() << "no bore";
    return {};
}

}  // namespace

TEST(PartMateReferences, NamedBoreAndSeatFollowTheModel) {
    PartDocument doc = plateWithHole();
    const NamedShape s = doc.finalShape();
    auto axis = doc.addMateReference("  ось  ", refTo(s, boreFace(s)));
    ASSERT_TRUE(axis.ok()) << axis.error().message;
    auto seat = doc.addMateReference("посадка", refTo(s, planarFace(s.shape(), gp::DZ(), 20)));
    ASSERT_TRUE(seat.ok()) << seat.error().message;
    auto list = doc.mateReferences();
    ASSERT_EQ(list.size(), 2u);
    EXPECT_EQ(list[0].saved.name, "ось");
    EXPECT_FALSE(list[0].dangling);
    EXPECT_EQ(list[0].index, *s.indexOf(ElementKind::Face, boreFace(s)));
    // Widening the plate keeps the references and the same bore.
    setVar(doc, "W", 52);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    const NamedShape wide = doc.finalShape();
    list = doc.mateReferences();
    EXPECT_FALSE(list[0].dangling) << list[0].reason;
    EXPECT_EQ(list[0].index, *wide.indexOf(ElementKind::Face, boreFace(wide)));
    EXPECT_FALSE(list[1].dangling) << list[1].reason;
}

TEST(PartMateReferences, RefusedRequestsAreNotHistorySteps) {
    PartDocument doc = plateWithHole();
    const NamedShape s = doc.finalShape();
    ASSERT_TRUE(doc.addMateReference("ось", refTo(s, boreFace(s))).ok());
    const std::size_t steps = doc.undoHistory().size();
    EXPECT_FALSE(doc.addMateReference("ОСЬ", refTo(s, planarFace(s.shape(), gp::DZ(), 20))).ok()) << "names are unique, case-insensitive";
    EXPECT_FALSE(doc.addMateReference("   ", refTo(s, boreFace(s))).ok());
    EXPECT_FALSE(doc.addMateReference(std::string(65, 'a'), refTo(s, boreFace(s))).ok());
    EXPECT_FALSE(doc.addMateReference("плоскость", refTo(s, planarFace(s.shape(), gp::DZ(), 20)), MateReferenceUse::Axis).ok());
    EXPECT_FALSE(doc.addMateReference("центр", refTo(s, boreFace(s)), MateReferenceUse::Point).ok());
    TopoReference ghost = refTo(s, boreFace(s));
    ghost.name = "G[Nowhere](Missing:F1)";
    ghost.signature = {};
    EXPECT_FALSE(doc.addMateReference("призрак", ghost).ok());
    EXPECT_FALSE(doc.editMateReference("nope", "x").ok());
    EXPECT_FALSE(doc.removeMateReference("nope").ok());
    EXPECT_EQ(doc.undoHistory().size(), steps);
    EXPECT_EQ(doc.mateReferences().size(), 1u);
}

TEST(PartMateReferences, DanglingEditUndoRedo) {
    PartDocument doc = plateWithHole();
    const NamedShape s = doc.finalShape();
    const std::string id = doc.addMateReference("ось", refTo(s, boreFace(s)), MateReferenceUse::Axis).value();
    ASSERT_TRUE(doc.editMateReference(id, "вал", std::nullopt).ok());
    EXPECT_EQ(doc.mateReferences()[0].saved.name, "вал");
    EXPECT_EQ(doc.mateReferences()[0].saved.use, MateReferenceUse::Axis);
    ASSERT_TRUE(doc.editMateReference(id, "", MateReferenceUse::Auto).ok());
    EXPECT_EQ(doc.mateReferences()[0].saved.name, "вал") << "an empty name keeps the old one";
    // Removing the cut makes the reference dangling; undo brings it back.
    ASSERT_TRUE(doc.removeFeature("Hole").ok());
    doc.rebuild();
    auto list = doc.mateReferences();
    ASSERT_EQ(list.size(), 1u);
    EXPECT_TRUE(list[0].dangling);
    EXPECT_FALSE(list[0].reason.empty());
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_FALSE(doc.mateReferences()[0].dangling);
    ASSERT_TRUE(doc.undo().ok());  // the second edit of the reference
    ASSERT_TRUE(doc.undo().ok());  // the first edit
    EXPECT_EQ(doc.mateReferences()[0].saved.name, "ось");
    ASSERT_TRUE(doc.undo().ok());  // the addition
    EXPECT_TRUE(doc.mateReferences().empty());
    ASSERT_TRUE(doc.redo().ok());
    EXPECT_EQ(doc.mateReferences().size(), 1u);
    ASSERT_TRUE(doc.removeMateReference(id).ok());
    EXPECT_TRUE(doc.mateReferences().empty());
}

TEST(PartMateReferences, FileVersionAndRoundTrip) {
    PartDocument doc = plateWithHole();
    EXPECT_GE(PartDocument::kFormatVersion, 27);
    // Without references the file does not need version 27.
    const json plain = json::parse(doc.toJson().value());
    EXPECT_LT(plain.at("version").get<int>(), 27);
    EXPECT_FALSE(plain.contains("mateReferences"));
    const NamedShape s = doc.finalShape();
    ASSERT_TRUE(doc.addMateReference("ось", refTo(s, boreFace(s))).ok());
    ASSERT_TRUE(doc.addMateReference("посадка", refTo(s, planarFace(s.shape(), gp::DZ(), 20)), MateReferenceUse::Auto).ok());
    const std::string text = doc.toJson().value();
    const json j = json::parse(text);
    EXPECT_EQ(j.at("version").get<int>(), 27);
    ASSERT_EQ(j.at("mateReferences").size(), 2u);
    EXPECT_EQ(j.at("mateReferences")[0].at("name").get<std::string>(), "ось");
    auto loaded = PartDocument::fromJson(text, partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    auto list = loaded.value().mateReferences();
    ASSERT_EQ(list.size(), 2u);
    EXPECT_EQ(list[1].saved.name, "посадка");
    EXPECT_FALSE(list[0].dangling);
    // The text is stable: writing the loaded document gives the same file.
    EXPECT_EQ(loaded.value().toJson().value(), text);
    // A reader of a newer version refuses.
    json newer = j;
    newer["version"] = PartDocument::kFormatVersion + 1;
    EXPECT_FALSE(PartDocument::fromJson(newer.dump(), partRegistry()).ok());
}

TEST(PartMateReferences, ReferenceKeyFoldsCase) {
    EXPECT_EQ(mateReferenceKey("  Ось "), mateReferenceKey("ОСЬ"));
    EXPECT_EQ(mateReferenceKey("Axis"), mateReferenceKey("aXIS"));
    EXPECT_NE(mateReferenceKey("ось"), mateReferenceKey("оси"));
    EXPECT_EQ(mateReferenceKey("Ёж"), mateReferenceKey("ёЖ"));
}
