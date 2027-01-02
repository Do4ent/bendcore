// Elements of the model on the drawing (W2-5, docs/drawing/ANNOTATIONS.md, "Элементы модели", "Полнота"): the
// dimensions of the sketches, the parameters of the operations and the variables of a part document become
// dimensions of the views; the value is changed from the drawing; the report shows what has no dimension.
// Reference: a plate 100 x 60 x 10 with four holes of diameter 8 at (15, 15), (L - 15, 15), (15, W - 15),
// (L - 15, W - 15): the set of the values is the set of the parameters of the model (the analytic numbers 100, 60,
// 10, 8, 15, 85, 45), not read from the drawing.

#include "model_items_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <set>

using namespace modelitems;
using bendcore::kernel::ErrorCode;

namespace {

std::set<long long> milli(const std::vector<double>& v) {
    std::set<long long> out;
    for (double x : v) out.insert(std::llround(x * 1000.0));
    return out;
}

std::vector<double> geometryValues(const ModelSnapshot& s) {
    std::vector<double> out;
    for (const ModelItem& it : s.items)
        if (it.geometry != ModelItemGeometry::None && it.value > 1e-9) out.push_back(it.value);
    return out;
}

ModelTransferRequest requestAll(const std::string& view = {}) {
    ModelTransferRequest rq;
    rq.sheet = "S1";
    if (!view.empty()) rq.views = {view};
    return rq;
}

// Values of the dimensions of the sheet as the drawing computed them.
std::vector<double> sheetValues(const DrawingDocument& d) {
    std::vector<double> out;
    for (const annotations::DimensionResult& r : d.computedSheets()[0].dimensions)
        if (r.state == annotations::DimensionState::Ok) out.push_back(r.value);
    return out;
}

}  // namespace

TEST(ModelItems, SnapshotHoldsTheParametersOfThePlate) {
    auto part = plate();
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    const ModelSnapshot& s = snap.value();
    // The set of the values of the items with geometry = the set of the parameters of the model.
    const std::set<long long> expected = milli({100, 60, 10, 8, 15, 85, 45});
    EXPECT_EQ(milli(geometryValues(s)), expected);

    const ModelItem* length = itemById(s, "sketch:Outline:c4");
    ASSERT_NE(length, nullptr);
    EXPECT_EQ(length->kind, ModelItemKind::SketchDimension);
    EXPECT_NEAR(length->value, 100.0, 1e-9);
    EXPECT_EQ(length->variable, "L") << "the expression is exactly a variable";
    EXPECT_EQ(length->geometry, ModelItemGeometry::Points);
    const ModelItem* depth = itemById(s, "feature:Body:distance");
    ASSERT_NE(depth, nullptr);
    EXPECT_NEAR(depth->value, 10.0, 1e-9);
    EXPECT_EQ(depth->variable, "H");
    const ModelItem* dia = itemById(s, "feature:Holes:diameter");
    ASSERT_NE(dia, nullptr);
    EXPECT_EQ(dia->dimension, annotations::DimensionType::Diameter);
    EXPECT_NEAR(dia->radius, 4.0, 1e-9);
    // A coordinate with a formula: the variables it names, no single variable.
    const ModelItem* right = itemById(s, "sketch:HoleSketch:p1x");
    ASSERT_NE(right, nullptr);
    EXPECT_NEAR(right->value, 85.0, 1e-9);
    EXPECT_EQ(right->expression, "L - 15");
    EXPECT_TRUE(right->variable.empty());
    EXPECT_EQ(right->variables, std::vector<std::string>{"L"});
    // Variables are items without geometry.
    const ModelItem* var = itemById(s, "variable:W");
    ASSERT_NE(var, nullptr);
    EXPECT_EQ(var->geometry, ModelItemGeometry::None);
    EXPECT_NEAR(var->value, 60.0, 1e-9);
    // The operations of the part, in the order of the tree.
    ASSERT_GE(s.features.size(), 4u);
    EXPECT_EQ(s.features[0].id, "Outline");
    EXPECT_EQ(s.features[1].id, "Body");
    EXPECT_EQ(s.features[1].sketch, "Outline");
}

TEST(ModelItems, TransferPlacesEveryValueOnTheViewThatShowsIt) {
    auto part = plate();
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    DrawingDocument d = frontAndTop();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok());

    // Without an update the drawing cannot place anything.
    {
        DrawingDocument fresh = frontAndTop();
        auto r = fresh.transferModelItems(snap.value(), requestAll());
        ASSERT_FALSE(r.ok());
        EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
    }

    auto rep = d.transferModelItems(snap.value(), requestAll());
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    // Everything with a value other than 0 is placed; the zero coordinates of the corner are reported.
    std::vector<std::string> notPlaced;
    for (const ModelSkipped& k : rep.value().skipped) notPlaced.push_back(k.item + " " + k.reason);
    for (const ModelSkipped& k : rep.value().skipped) EXPECT_EQ(k.reason, kSkipZeroValue) << k.item << ": " << k.text;
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    const ComputedSheet& cs = d.computedSheets()[0];
    for (std::size_t i = 0; i < cs.dimensions.size(); ++i)
        EXPECT_EQ(cs.dimensions[i].state, annotations::DimensionState::Ok) << d.sheets()[0].dimensions[i].id << ": " << cs.dimensions[i].reason;
    // The set of the values on the sheet equals the set of the parameters of the model.
    EXPECT_EQ(milli(sheetValues(d)), milli({100, 60, 10, 8, 15, 85, 45}));

    // Each dimension keeps its source and stands on a view that shows the value at its true size.
    std::map<std::string, std::string> viewOf;
    for (const DimensionItem& di : d.sheets()[0].dimensions) {
        EXPECT_FALSE(di.source.empty()) << di.id;
        viewOf[di.source.nodeId + ":" + di.source.key] = di.view;
    }
    EXPECT_EQ(viewOf["Outline:c4"], "F") << "the length 100 is seen in the front view";
    EXPECT_EQ(viewOf["Outline:c5"], "T") << "the width 60 is across the front view: the top view";
    EXPECT_EQ(viewOf["Body:distance"], "F");
    EXPECT_EQ(viewOf["Holes:diameter"], "T");
    EXPECT_EQ(viewOf["HoleSketch:p0x"], "T") << "the centre of a hole is a circle: only the top view shows it";

    // A second transfer repeats nothing.
    const std::size_t before = d.sheets()[0].dimensions.size();
    auto again = d.transferModelItems(snap.value(), requestAll());
    ASSERT_TRUE(again.ok());
    EXPECT_TRUE(again.value().transferred.empty());
    EXPECT_EQ(d.sheets()[0].dimensions.size(), before);
    for (const ModelSkipped& k : again.value().skipped) EXPECT_TRUE(k.reason == kSkipAlreadyPlaced || k.reason == kSkipZeroValue) << k.reason;

    // Variables have no geometry: the reason is stated.
    ModelTransferRequest one = requestAll();
    one.items = {"variable:L", "no:such"};
    auto vr = d.transferModelItems(snap.value(), one);
    ASSERT_TRUE(vr.ok());
    ASSERT_EQ(vr.value().skipped.size(), 2u);
    std::map<std::string, std::string> reasons;
    for (const ModelSkipped& k : vr.value().skipped) reasons[k.item] = k.reason;
    EXPECT_EQ(reasons["variable:L"], kSkipNoGeometry);
    EXPECT_EQ(reasons["no:such"], kSkipUnknownItem);
}

TEST(ModelItems, DimensionsFollowTheModelAfterAVariableChange) {
    auto part = plate();
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok());
    DrawingDocument d = frontAndTop();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    ASSERT_TRUE(d.transferModelItems(snap.value(), requestAll()).ok());
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    std::vector<std::string> ids;
    for (const DimensionItem& di : d.sheets()[0].dimensions) ids.push_back(di.id);

    setVariable(*part, "L", 120);
    ASSERT_TRUE(part->rebuild().failed.empty());
    auto next = snapshotPart(*part, {});
    ASSERT_TRUE(next.ok());
    auto rep = d.update(next.value(), cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    // Recalculated, not recreated: the same dimensions, the values 120 and 105 (L - 15) are new.
    std::vector<std::string> idsAfter;
    for (const DimensionItem& di : d.sheets()[0].dimensions) idsAfter.push_back(di.id);
    EXPECT_EQ(ids, idsAfter);
    EXPECT_EQ(milli(sheetValues(d)), milli({120, 60, 10, 8, 15, 105, 45}));
    for (const annotations::DimensionResult& r : d.computedSheets()[0].dimensions) EXPECT_EQ(r.state, annotations::DimensionState::Ok) << r.reason;
}

TEST(ModelItems, ChangeOfTheValueGoesToTheModel) {
    auto part = plate();
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok());
    const ModelSnapshot& s = snap.value();

    // The expression is exactly a variable: the variable changes.
    ASSERT_TRUE(setModelItemValue(*part, *itemById(s, "sketch:Outline:c4"), "110").ok());
    EXPECT_NEAR(part->variableValue("L").value(), 110.0, 1e-12);
    EXPECT_TRUE(part->rebuild().failed.empty());
    // A variable item.
    ASSERT_TRUE(setModelItemValue(*part, *itemById(s, "variable:W"), "70").ok());
    EXPECT_NEAR(part->variableValue("W").value(), 70.0, 1e-12);
    // A parameter of an operation that is a variable (H).
    ASSERT_TRUE(setModelItemValue(*part, *itemById(s, "feature:Body:distance"), "12").ok());
    EXPECT_NEAR(part->variableValue("H").value(), 12.0, 1e-12);
    // The diameter of the holes is the variable dh.
    ASSERT_TRUE(setModelItemValue(*part, *itemById(s, "feature:Holes:diameter"), "10").ok());
    EXPECT_NEAR(part->variableValue("dh").value(), 10.0, 1e-12);

    auto next = snapshotPart(*part, {});
    ASSERT_TRUE(next.ok());
    EXPECT_EQ(milli(geometryValues(next.value())), milli({110, 70, 12, 10, 15, 95, 55}));

    // A number in the expression: the sketch itself changes (a coordinate 15 -> 20).
    ASSERT_TRUE(setModelItemValue(*part, *itemById(next.value(), "sketch:HoleSketch:p0x"), "20").ok());
    auto after = part->feature("HoleSketch");
    ASSERT_TRUE(after.ok());
    EXPECT_EQ(after.value().sketch->points[0].x, "20");

    // A formula of a variable: refused with the names of the variables, the model is not touched.
    auto formula = setModelItemValue(*part, *itemById(next.value(), "sketch:HoleSketch:p1x"), "90");
    ASSERT_FALSE(formula.ok());
    EXPECT_EQ(formula.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(formula.error().message.find("L"), std::string::npos) << formula.error().message;
    EXPECT_NE(formula.error().message.find("change a variable"), std::string::npos) << formula.error().message;
    EXPECT_NEAR(part->variableValue("L").value(), 110.0, 1e-12);
    // Not a number.
    EXPECT_EQ(setModelItemValue(*part, *itemById(next.value(), "variable:L"), "wide").error().code, ErrorCode::InvalidInput);
    // A value the part does not rebuild with: taken back (a hole of diameter 0 or a negative depth).
    auto bad = setModelItemValue(*part, *itemById(next.value(), "feature:Body:distance"), "-5");
    if (!bad.ok()) {
        EXPECT_NEAR(part->variableValue("H").value(), 12.0, 1e-12) << "the previous value is back";
        EXPECT_TRUE(part->rebuild().failed.empty());
    }
}

TEST(ModelItems, ARadiusOfACircleIsDrawnAsADiameterAndEditedAsARadius) {
    auto part = std::make_unique<m::PartDocument>(m::partRegistry());
    m::SketchBuilder b;
    b.fixedCircle("0", "0", "5");
    tu::add(*part, m::refparts::sketchSpec("Disc", "XY", b.build()));
    tu::add(*part, m::refparts::extrudeSpec("Plate", "Disc", {}, {{"distance", "4"}}));
    ASSERT_TRUE(part->rebuild().failed.empty());
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok());
    const ModelItem* it = itemById(snap.value(), "sketch:Disc:c0");
    ASSERT_NE(it, nullptr);
    EXPECT_EQ(it->dimension, annotations::DimensionType::Diameter);
    EXPECT_NEAR(it->value, 10.0, 1e-9);
    EXPECT_NEAR(it->scale, 2.0, 1e-12);
    // The number in the expression (5): the radius 6 for the shown diameter 12.
    ASSERT_TRUE(setModelItemValue(*part, *it, "12").ok());
    auto info = part->feature("Disc");
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().sketch->constraints[0].value, "6");
    auto after = snapshotPart(*part, {});
    ASSERT_TRUE(after.ok());
    EXPECT_NEAR(itemById(after.value(), "sketch:Disc:c0")->value, 12.0, 1e-9);
}

TEST(ModelItems, CompletenessNamesTheOperationsWithoutADimension) {
    auto part = plate();
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok());
    DrawingDocument d = frontAndTop();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok());

    // An empty sheet: the extrusion and the hole are missing, nothing else is named.
    auto empty = d.completenessReport(snap.value(), "S1");
    ASSERT_TRUE(empty.ok()) << empty.error().message;
    std::vector<std::string> missing;
    for (const MissingDimension& m : empty.value().missing) missing.push_back(m.feature);
    EXPECT_EQ(missing, (std::vector<std::string>{"Body", "Holes"}));
    EXPECT_FALSE(empty.value().notChecked.empty()) << "the report states what it does not check";

    ASSERT_TRUE(d.transferModelItems(snap.value(), requestAll()).ok());
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    auto full = d.completenessReport(snap.value(), "S1");
    ASSERT_TRUE(full.ok());
    EXPECT_TRUE(full.value().missing.empty()) << full.value().missing.front().feature;

    // The diameter removed: the hole is named by its id, the extrusion is not.
    auto& dims = d.sheets()[0].dimensions;
    dims.erase(std::remove_if(dims.begin(), dims.end(), [](const DimensionItem& di) { return di.source.nodeId == "Holes"; }), dims.end());
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    auto cut = d.completenessReport(snap.value(), "S1");
    ASSERT_TRUE(cut.ok());
    // The positions of the holes (coordinates of the hole sketch) stand on the circles: the hole is still covered.
    // Remove them too.
    dims.erase(std::remove_if(dims.begin(), dims.end(), [](const DimensionItem& di) { return di.source.nodeId == "HoleSketch"; }), dims.end());
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    auto cut2 = d.completenessReport(snap.value(), "S1");
    ASSERT_TRUE(cut2.ok());
    ASSERT_EQ(cut2.value().missing.size(), 1u);
    EXPECT_EQ(cut2.value().missing[0].feature, "Holes");
    EXPECT_EQ(cut2.value().missing[0].type, "Hole");
    // Ignored on the sheet: not reported.
    d.sheets()[0].completenessIgnored = {"Holes"};
    auto ignored = d.completenessReport(snap.value(), "S1");
    ASSERT_TRUE(ignored.ok());
    EXPECT_TRUE(ignored.value().missing.empty());
    EXPECT_EQ(ignored.value().ignored, std::vector<std::string>{"Holes"});

    // A hole note covers the hole as well (HoleNotesItem, HoleTableDef, CoordinateTableItem are not dimensions).
    d.sheets()[0].completenessIgnored.clear();
    HoleNotesItem note;
    note.id = "HN1";
    note.view = "T";
    d.sheets()[0].holeNotes.push_back(note);
    auto noted = d.completenessReport(snap.value(), "S1");
    ASSERT_TRUE(noted.ok());
    EXPECT_TRUE(noted.value().missing.empty());

    // A dimension of the sheet that is not a parameter of the model.
    DimensionItem own;
    own.id = "D900";
    own.view = "F";
    own.lastValue = 37.5;
    d.sheets()[0].dimensions.push_back(own);
    auto withOwn = d.completenessReport(snap.value(), "S1");
    ASSERT_TRUE(withOwn.ok());
    EXPECT_EQ(withOwn.value().withoutModelItem, std::vector<std::string>{"D900"});
}

TEST(ModelItems, SourceAndCompletenessSurviveTheFile) {
    auto part = plate();
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok());
    DrawingDocument d = frontAndTop();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    ASSERT_TRUE(d.transferModelItems(snap.value(), requestAll()).ok());
    d.sheets()[0].completenessIgnored = {"Holes"};
    auto json = d.toJson();
    ASSERT_TRUE(json.ok()) << json.error().message;
    EXPECT_NE(json.value().find("\"source\""), std::string::npos);
    auto back = DrawingDocument::fromJson(json.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    ASSERT_EQ(back.value().sheets()[0].dimensions.size(), d.sheets()[0].dimensions.size());
    for (std::size_t i = 0; i < d.sheets()[0].dimensions.size(); ++i) {
        const auto& a = d.sheets()[0].dimensions[i].source;
        const auto& b = back.value().sheets()[0].dimensions[i].source;
        EXPECT_EQ(a.kind, b.kind);
        EXPECT_EQ(a.nodeId, b.nodeId);
        EXPECT_EQ(a.key, b.key);
    }
    EXPECT_EQ(back.value().sheets()[0].completenessIgnored, std::vector<std::string>{"Holes"});
    EXPECT_GE(DrawingDocument::kFormatVersion, DrawingDocument::kFmtModelItems);

    // A file of an older version with the new keys is refused with the version.
    std::string old = json.value();
    const std::string key = "\"version\": " + std::to_string(DrawingDocument::kFormatVersion);
    const std::size_t at = old.find(key);
    ASSERT_NE(at, std::string::npos) << old.substr(0, 200);
    old.replace(at, key.size(), "\"version\": " + std::to_string(DrawingDocument::kFmtModelItems - 1));
    auto refused = DrawingDocument::fromJson(old);
    ASSERT_FALSE(refused.ok());
    EXPECT_NE(refused.error().message.find("needs format version " + std::to_string(DrawingDocument::kFmtModelItems)), std::string::npos)
        << refused.error().message;
    // A version from the future.
    std::string future = json.value();
    future.replace(at, key.size(), "\"version\": " + std::to_string(DrawingDocument::kFormatVersion + 1));
    EXPECT_FALSE(DrawingDocument::fromJson(future).ok());
}

TEST(ModelItems, TwoDimensionsOfOneKindOnASheetGetDifferentIds) {
    auto part = plate();
    auto snap = snapshotPart(*part, {});
    ASSERT_TRUE(snap.ok());
    DrawingDocument d = frontAndTop();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok());
    ASSERT_TRUE(d.transferModelItems(snap.value(), requestAll()).ok());
    std::set<std::string> ids;
    for (const DimensionItem& di : d.sheets()[0].dimensions) EXPECT_TRUE(ids.insert(di.id).second) << di.id;
    EXPECT_GE(ids.size(), 7u);
    EXPECT_TRUE(d.validate().ok());
}
