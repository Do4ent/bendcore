// Saved sections and measurements of the part (docs/modeling/PART_DOCUMENT.md, "Сохранённые
// сечения и измерения"): a measurement keeps its elements by topological references and follows
// the model (the sketch dimension W is a variable, the value is the formula), an element that is
// gone makes it dangling with the reason, sections and measurements go through undo/redo, the
// file round trip (v6) keeps them, and a file without the fields loads as before.

#include "modeling_document_test_util.hpp"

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

// Faces of the plate by normal: +X at x = W/2, -X at x = -W/2, +Y at y = 15, +Z at z = 20.
struct Faces {
    TopoReference px, mx, py, top;
};

Faces facesOf(const PartDocument& doc, double w) {
    const NamedShape s = doc.finalShape();
    Faces f;
    f.px = refTo(s, planarFace(s.shape(), gp::DX(), w / 2));
    f.mx = refTo(s, planarFace(s.shape(), gp::DX().Reversed(), w / 2));
    f.py = refTo(s, planarFace(s.shape(), gp::DY(), 15));
    f.top = refTo(s, planarFace(s.shape(), gp::DZ(), 20));
    return f;
}

const MeasurementInfo& byType(const std::vector<MeasurementInfo>& v, MeasurementType t) {
    for (const auto& m : v)
        if (m.saved.type == t) return m;
    ADD_FAILURE() << "no measurement of type " << toString(t);
    return v.front();
}

}  // namespace

TEST(PartSavedViews, MeasurementFollowsTheSketchDimension) {
    PartDocument doc = plate();
    const Faces f = facesOf(doc, 40);
    auto d = doc.addMeasurement(MeasurementType::Distance, f.mx, f.px, "Width");
    ASSERT_TRUE(d.ok()) << d.error().message;
    ASSERT_TRUE(doc.addMeasurement(MeasurementType::Angle, f.px, f.py).ok());
    ASSERT_TRUE(doc.addMeasurement(MeasurementType::Area, f.top).ok());
    {
        auto list = doc.measurements();
        ASSERT_EQ(list.size(), 3u);
        EXPECT_EQ(list[0].saved.label, "Width");
        EXPECT_EQ(list[1].saved.label, "Measure002");
        EXPECT_NEAR(byType(list, MeasurementType::Distance).value, 40.0, 1e-6);
        EXPECT_NEAR(byType(list, MeasurementType::Angle).value, 90.0, 1e-6);
        EXPECT_NEAR(byType(list, MeasurementType::Area).value, 40.0 * 30.0, 1e-6);
        EXPECT_EQ(byType(list, MeasurementType::Distance).unit, "mm");
        EXPECT_EQ(byType(list, MeasurementType::Area).unit, "mm2");
        EXPECT_EQ(byType(list, MeasurementType::Distance).points.size(), 2u);
        for (const auto& m : list) EXPECT_FALSE(m.dangling) << m.reason;
    }
    // The sketch dimension changes: values follow by the formula.
    setVar(doc, "W", 64);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    auto list = doc.measurements();
    for (const auto& m : list) EXPECT_FALSE(m.dangling) << m.reason;
    EXPECT_NEAR(byType(list, MeasurementType::Distance).value, 64.0, 1e-6);
    EXPECT_NEAR(byType(list, MeasurementType::Angle).value, 90.0, 1e-6);
    EXPECT_NEAR(byType(list, MeasurementType::Area).value, 64.0 * 30.0, 1e-6);
}

TEST(PartSavedViews, RadiusAndLength) {
    PartDocument doc(partRegistry());
    setVar(doc, "R", 7);
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Circle";
    sk.options = {{"plane", "XY"}};
    sk.sketch = centredCircle("R");
    add(doc, sk);
    FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Pin";
    ex.parameters = {{"distance", "30"}};
    ex.links = {{"sketch", "Circle"}};
    add(doc, ex);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    const NamedShape s = doc.finalShape();
    TopoDS_Shape side, edge;
    for (TopExp_Explorer e(s.shape(), TopAbs_FACE); e.More(); e.Next()) {
        BRepAdaptor_Surface a(TopoDS::Face(e.Current()), false);
        if (a.GetType() == GeomAbs_Cylinder) side = e.Current();
    }
    ASSERT_FALSE(side.IsNull());
    for (TopExp_Explorer e(s.shape(), TopAbs_EDGE); e.More(); e.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(e.Current()));
        if (c.GetType() == GeomAbs_Line) edge = e.Current();
    }
    ASSERT_FALSE(edge.IsNull());
    ASSERT_TRUE(doc.addMeasurement(MeasurementType::Radius, refTo(s, side)).ok());
    ASSERT_TRUE(doc.addMeasurement(MeasurementType::Length, refTo(s, edge)).ok());
    auto list = doc.measurements();
    EXPECT_NEAR(byType(list, MeasurementType::Radius).value, 7.0, 1e-6);
    EXPECT_NEAR(byType(list, MeasurementType::Radius).diameter, 14.0, 1e-6);
    EXPECT_NEAR(byType(list, MeasurementType::Length).value, 30.0, 1e-6);
    setVar(doc, "R", 11);
    ASSERT_TRUE(doc.rebuild().failed.empty());
    EXPECT_NEAR(byType(doc.measurements(), MeasurementType::Radius).value, 11.0, 1e-6);
}

TEST(PartSavedViews, InvalidRequestsAreRefused) {
    PartDocument doc = plate();
    const Faces f = facesOf(doc, 40);
    const std::size_t steps = doc.undoHistory().size();
    EXPECT_FALSE(doc.addMeasurement(MeasurementType::Distance, f.px).ok());  // one element
    EXPECT_FALSE(doc.addMeasurement(MeasurementType::Length, f.px).ok());    // a face has no length
    TopoReference ghost = f.px;
    ghost.name = "G[Nowhere](Missing:F1)";
    ghost.signature = {};
    EXPECT_FALSE(doc.addMeasurement(MeasurementType::Area, ghost).ok());
    EXPECT_TRUE(doc.measurements().empty());
    EXPECT_EQ(doc.undoHistory().size(), steps) << "a refused request is not a history step";
}

TEST(PartSavedViews, DanglingWhenTheElementIsGone) {
    PartDocument doc = plate();
    const Faces f = facesOf(doc, 40);
    ASSERT_TRUE(doc.addMeasurement(MeasurementType::Distance, f.mx, f.px).ok());
    setVar(doc, "W", 52);  // the last value found is the one of the last rebuild, not the one at creation
    ASSERT_TRUE(doc.rebuild().failed.empty());
    ASSERT_TRUE(doc.removeFeature("Body").ok());
    doc.rebuild();
    auto list = doc.measurements();
    ASSERT_EQ(list.size(), 1u);
    EXPECT_TRUE(list[0].dangling);
    EXPECT_FALSE(list[0].reason.empty());
    EXPECT_NEAR(list[0].value, 52.0, 1e-6) << "the last value is kept";
    // A dangling measurement is saved and stays dangling after loading, with its last value.
    auto json = doc.toJson();
    ASSERT_TRUE(json.ok()) << json.error().message;
    auto loaded = PartDocument::fromJson(json.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    auto l2 = loaded.value().measurements();
    ASSERT_EQ(l2.size(), 1u);
    EXPECT_TRUE(l2[0].dangling);
    EXPECT_NEAR(l2[0].value, 52.0, 1e-6);
    // Undo brings the body back and the measurement is resolved again.
    ASSERT_TRUE(doc.undo().ok());
    list = doc.measurements();
    EXPECT_FALSE(list[0].dangling) << list[0].reason;
    EXPECT_NEAR(list[0].value, 52.0, 1e-6);
}

TEST(PartSavedViews, SectionsPlanesAndUndo) {
    PartDocument doc = plate();
    FeatureSpec dp;
    dp.type = "DatumPlane";
    dp.id = "Mid";
    dp.parameters = {{"offset", "5"}};
    dp.options = {{"base", "XY"}};
    add(doc, dp);
    ASSERT_TRUE(doc.rebuild().failed.empty());

    SavedSection x;
    x.axis = SectionAxis::X;
    x.offset = 12.5;
    auto a = doc.addSection(x);
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_EQ(a.value(), "Section001");
    SavedSection d;
    d.axis = SectionAxis::Datum;
    d.datum = "Mid";
    d.offset = 3;
    d.name = "Cut at the datum";
    auto b = doc.addSection(d);
    ASSERT_TRUE(b.ok()) << b.error().message;
    auto list = doc.sections();
    ASSERT_EQ(list.size(), 2u);
    EXPECT_EQ(list[0].saved.name, "Section001");
    EXPECT_DOUBLE_EQ(list[0].plane.origin[0], 12.5);
    EXPECT_DOUBLE_EQ(list[0].plane.normal[0], 1.0);
    EXPECT_NEAR(list[1].plane.origin[2], 8.0, 1e-9);  // datum z = 5, moved by 3 along +Z
    EXPECT_NEAR(list[1].plane.normal[2], 1.0, 1e-12);
    EXPECT_FALSE(list[1].dangling);

    // Refused: unknown datum, a feature that is not a plane, a non-finite offset.
    SavedSection bad = d;
    bad.datum = "Nope";
    EXPECT_FALSE(doc.addSection(bad).ok());
    bad.datum = "Body";
    EXPECT_FALSE(doc.addSection(bad).ok());
    bad = x;
    bad.offset = std::nan("");
    EXPECT_FALSE(doc.addSection(bad).ok());

    // Edit and flip, rename, hide.
    SavedSection e = x;
    e.axis = SectionAxis::Y;
    e.offset = -4;
    e.flip = true;
    e.visible = false;
    e.name = "Along";
    ASSERT_TRUE(doc.editSection("Section001", e).ok());
    list = doc.sections();
    EXPECT_EQ(list[0].saved.id, "Section001");
    EXPECT_EQ(list[0].saved.name, "Along");
    EXPECT_DOUBLE_EQ(list[0].plane.origin[1], -4.0);
    EXPECT_DOUBLE_EQ(list[0].plane.normal[1], -1.0);
    EXPECT_FALSE(list[0].saved.visible);

    // The file keeps both and carries a version that older programs refuse.
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 6);
    ASSERT_EQ(j.at("sections").size(), 2u);
    EXPECT_EQ(j.at("sections")[1].at("datum"), "Mid");
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    auto l = loaded.value().sections();
    ASSERT_EQ(l.size(), 2u);
    EXPECT_EQ(l[0].saved.name, "Along");
    EXPECT_TRUE(l[0].saved.flip);
    EXPECT_FALSE(l[0].saved.visible);
    EXPECT_NEAR(l[1].plane.origin[2], 8.0, 1e-9);

    // The datum plane is removed: the section is dangling with the reason.
    ASSERT_TRUE(doc.removeFeature("Mid").ok());
    list = doc.sections();
    EXPECT_TRUE(list[1].dangling);
    EXPECT_FALSE(list[1].reason.empty());
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_FALSE(doc.sections()[1].dangling);

    // Undo / redo of the section edits.
    ASSERT_TRUE(doc.removeSection("Section002").ok());
    EXPECT_EQ(doc.sections().size(), 1u);
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_EQ(doc.sections().size(), 2u);
    ASSERT_TRUE(doc.redo().ok());
    EXPECT_EQ(doc.sections().size(), 1u);
    ASSERT_TRUE(doc.undo().ok());
    ASSERT_TRUE(doc.undo().ok());  // the edit of Section001
    EXPECT_EQ(doc.sections()[0].saved.axis, SectionAxis::X);
    EXPECT_DOUBLE_EQ(doc.sections()[0].saved.offset, 12.5);
    EXPECT_FALSE(doc.removeSection("Missing").ok());
}

TEST(PartSavedViews, FileRoundTripAndOldFiles) {
    PartDocument doc = plate();
    const std::string plain = doc.toJson().value();
    EXPECT_EQ(json::parse(plain).at("version"), 3);
    EXPECT_FALSE(json::parse(plain).contains("sections"));
    EXPECT_FALSE(json::parse(plain).contains("measurements"));

    const Faces f = facesOf(doc, 40);
    ASSERT_TRUE(doc.addMeasurement(MeasurementType::Distance, f.mx, f.px, "Width").ok());
    ASSERT_TRUE(doc.addMeasurement(MeasurementType::Angle, f.px, f.top, "Corner").ok());
    SavedSection s;
    s.axis = SectionAxis::Z;
    s.offset = 10;
    ASSERT_TRUE(doc.addSection(s).ok());

    const std::string text = doc.toJson().value();
    json j = json::parse(text);
    EXPECT_EQ(j.at("version"), 6);
    ASSERT_EQ(j.at("measurements").size(), 2u);
    EXPECT_EQ(j.at("measurements")[0].at("type"), "distance");
    EXPECT_NEAR(j.at("measurements")[0].at("value").get<double>(), 40.0, 1e-6);

    auto loaded = PartDocument::fromJson(text, partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    PartDocument& again = loaded.value();
    auto m = again.measurements();
    ASSERT_EQ(m.size(), 2u);
    EXPECT_EQ(m[0].saved.label, "Width");
    EXPECT_NEAR(m[0].value, 40.0, 1e-6);
    EXPECT_NEAR(m[1].value, 90.0, 1e-6);
    EXPECT_FALSE(m[0].dangling);
    EXPECT_EQ(again.toJson().value(), text);
    // ...and the measurements follow an edit made after loading.
    setVar(again, "W", 55);
    ASSERT_TRUE(again.rebuild().failed.empty());
    EXPECT_NEAR(again.measurements()[0].value, 55.0, 1e-6);

    // Without the optional fields (a file of an older program) the document loads, empty.
    json old = j;
    old.erase("sections");
    old.erase("measurements");
    old["version"] = 3;
    auto oldDoc = PartDocument::fromJson(old.dump(), partRegistry());
    ASSERT_TRUE(oldDoc.ok()) << oldDoc.error().message;
    EXPECT_TRUE(oldDoc.value().sections().empty());
    EXPECT_TRUE(oldDoc.value().measurements().empty());
    EXPECT_FALSE(oldDoc.value().finalShape().isNull());

    // A damaged field is a load error naming it.
    json broken = j;
    broken["measurements"][0]["type"] = "perimeter";
    auto r = PartDocument::fromJson(broken.dump(), partRegistry());
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("perimeter"), std::string::npos);
}

TEST(PartSavedViews, MeasurementsGoThroughUndo) {
    PartDocument doc = plate();
    const Faces f = facesOf(doc, 40);
    auto id = doc.addMeasurement(MeasurementType::Distance, f.mx, f.px);
    ASSERT_TRUE(id.ok());
    ASSERT_TRUE(doc.setMeasurementLabel(id.value(), "Width").ok());
    EXPECT_EQ(doc.measurements()[0].saved.label, "Width");
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_EQ(doc.measurements()[0].saved.label, id.value());
    ASSERT_TRUE(doc.undo().ok());
    EXPECT_TRUE(doc.measurements().empty());
    ASSERT_TRUE(doc.redo().ok());
    ASSERT_TRUE(doc.removeMeasurement(id.value()).ok());
    EXPECT_TRUE(doc.measurements().empty());
    EXPECT_FALSE(doc.removeMeasurement(id.value()).ok());
}
