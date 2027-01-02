// Registry of the kinds of sheet elements (src/drawing_v2/document/items): every kind is written, read,
// removed with its view or by id, and restored by undo; ids are shared by the kinds of a sheet.
#include "test_drawing_document_support.hpp"

#include <bendcore/drawing_v2/sheet_items.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <nlohmann/json.hpp>

#include "items/item_kind.hpp"

using namespace ddtest;
using bendcore::modeling::ElementKind;

namespace {

bendcore::modeling::TopoReference ref(ElementKind kind, const std::string& name) {
    bendcore::modeling::TopoReference r;
    r.kind = kind;
    r.name = name;
    return r;
}

ViewDef view(const std::string& id, ViewKind kind) {
    ViewDef v;
    v.id = id;
    v.kind = kind;
    return v;
}

// One element of every kind: on the base view F (and the flat pattern view P for the bend table).
DrawingDocument allKinds() {
    DrawingDocument d;
    d.model().kind = ModelKind::Part;
    d.model().path = "p.json";
    SheetDef s;
    s.id = "S1";
    ViewDef section = view("S", ViewKind::Section);
    section.markView = "F";
    s.views = {view("F", ViewKind::Base), view("P", ViewKind::Flat), section};
    DimensionItem dim;
    dim.id = "D1";
    dim.view = "F";
    s.dimensions.push_back(dim);
    RoughnessItem rough;
    rough.id = "R1";
    rough.view = "F";
    rough.edge = ref(ElementKind::Edge, "E1");
    s.roughness.push_back(rough);
    ToleranceItem tol;
    tol.id = "T1";
    tol.view = "F";
    tol.edge = ref(ElementKind::Edge, "E2");
    tol.frame.tolerance = "0,05";
    s.tolerances.push_back(tol);
    DatumItem datum;
    datum.id = "B1";
    datum.view = "F";
    datum.edge = ref(ElementKind::Edge, "E3");
    datum.letter = "A";
    s.datums.push_back(datum);
    BalloonItem balloon;
    balloon.id = "P1";
    balloon.view = "F";
    balloon.edge = ref(ElementKind::Edge, "E4");
    s.balloons.push_back(balloon);
    ThreadNoteItem thread;
    thread.id = "H1";
    thread.view = "F";
    thread.face = ref(ElementKind::Face, "F1");
    s.threadNotes.push_back(thread);
    s.bendTable = BendTableDef{"P"};
    annotations::HoleTableDef holes;
    holes.id = "HT1";
    holes.view = "F";
    s.holeTables.push_back(holes);
    // v5 kinds: coordinate table and simplified hole notes.
    auto centreOf = [](const std::string& name) {
        annotations::Anchor a;
        a.kind = annotations::AnchorKind::Center;
        a.ref.kind = annotations::RefKind::Edge;
        a.ref.persistent = ref(ElementKind::Edge, name);
        return a;
    };
    CoordinateTableItem coords;
    coords.id = "CT1";
    coords.view = "F";
    coords.def.origin = centreOf("E6");
    coords.def.points = {centreOf("E7")};
    s.coordinateTables.push_back(coords);
    HoleNotesItem notes;
    notes.id = "HN1";
    notes.view = "F";
    s.holeNotes.push_back(notes);
    s.gearTable = annotations::GearTableDef{};
    UnderlayItem underlay;
    underlay.id = "U1";
    underlay.entities.push_back(Entity{LineSeg{{0, 0}, {10, 0}}, "UNDERLAY", LineType::SolidThin});
    s.underlays.push_back(underlay);
    // v7 kinds: a manual centre line and the hatching of an area.
    CenterItem centre;
    centre.id = "C1";
    centre.view = "F";
    centre.kind = CenterKind::Free;
    centre.free = {{0, 0}, {20, 0}};
    s.centerItems.push_back(centre);
    AreaHatchItem hatch;
    hatch.id = "A1";
    hatch.view = "F";
    hatch.loop = {{0, 0}, {20, 0}, {20, 10}};
    s.areaHatches.push_back(hatch);
    SectionHatchItem sectionHatch;  // format v9
    sectionHatch.id = "SH1";
    sectionHatch.view = "S";
    s.sectionHatches.push_back(sectionHatch);
    // Free geometry of the sheet (W2-2): one shape on the view F (free points in mm of the model) and one fixed on the sheet.
    SheetShapeItem onView;
    onView.id = "SG1";
    onView.view = "F";
    onView.kind = SheetShapeKind::Line;
    onView.points = {ShapePoint{std::nullopt, {0, 0}}, ShapePoint{std::nullopt, {20, 10}}};
    s.sheetShapes.push_back(onView);
    SheetShapeItem onSheet = onView;
    onSheet.id = "SG2";
    onSheet.view = "";
    s.sheetShapes.push_back(onSheet);
    FreeTableItem table;
    table.id = "TB1";
    table.def.cells = {{"a", "b"}, {"1", "2"}};
    s.freeTables.push_back(table);
    d.sheets().push_back(s);
    return d;
}

std::vector<std::string> keys() {
    std::vector<std::string> out;
    for (const auto* k : document::items::registry()) out.push_back(k->key);
    return out;
}

}  // namespace

TEST(DrawingDocumentRegistry, EveryKindIsWrittenAndRead) {
    DrawingDocument d = allKinds();
    ASSERT_TRUE(d.validate().ok()) << d.validate().error().message;
    const std::string text = d.toJson().value();
    auto j = nlohmann::json::parse(text);
    for (const std::string& key : keys()) EXPECT_TRUE(j["sheets"][0].contains(key)) << key;
    EXPECT_EQ(j["sheets"][0]["dimensions"][0]["id"], "D1");
    EXPECT_EQ(j["sheets"][0]["balloons"][0]["id"], "P1");
    EXPECT_EQ(j["sheets"][0]["threadNotes"][0]["id"], "H1");
    EXPECT_EQ(j["sheets"][0]["holeTables"][0]["id"], "HT1");
    EXPECT_EQ(j["sheets"][0]["coordinateTables"][0]["id"], "CT1");
    EXPECT_EQ(j["sheets"][0]["holeNotes"][0]["id"], "HN1");
    EXPECT_EQ(j["sheets"][0]["bendTable"]["view"], "P");
    EXPECT_EQ(j["sheets"][0]["underlays"][0]["id"], "U1");
    EXPECT_EQ(j["sheets"][0]["centerItems"][0]["id"], "C1");
    EXPECT_EQ(j["sheets"][0]["areaHatches"][0]["id"], "A1");
    EXPECT_EQ(j["sheets"][0]["sectionHatches"][0]["id"], "SH1");
    EXPECT_EQ(j["sheets"][0]["sheetShapes"][0]["id"], "SG1");
    EXPECT_EQ(j["sheets"][0]["freeTables"][0]["id"], "TB1");
    EXPECT_EQ(j["sheets"][0]["sheetShapes"][1]["view"], "");
    auto back = DrawingDocument::fromJson(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().toJson().value(), text);
    const SheetDef& s = back.value().sheets()[0];
    EXPECT_EQ(s.dimensions.size(), 1u);
    EXPECT_EQ(s.roughness.size(), 1u);
    EXPECT_EQ(s.tolerances.size(), 1u);
    EXPECT_EQ(s.datums.size(), 1u);
    EXPECT_EQ(s.balloons.size(), 1u);
    EXPECT_EQ(s.threadNotes.size(), 1u);
    EXPECT_EQ(s.holeTables.size(), 1u);
    EXPECT_EQ(s.coordinateTables.size(), 1u);
    EXPECT_EQ(s.holeNotes.size(), 1u);
    EXPECT_TRUE(s.bendTable.has_value());
    EXPECT_TRUE(s.gearTable.has_value());
    EXPECT_EQ(s.underlays.size(), 1u);
    EXPECT_EQ(s.centerItems.size(), 1u);
    EXPECT_EQ(s.areaHatches.size(), 1u);
    EXPECT_EQ(s.sectionHatches.size(), 1u);
    EXPECT_EQ(s.sheetShapes.size(), 2u);
}

TEST(DrawingDocumentRegistry, IdsAreSharedByTheKindsOfASheet) {
    DrawingDocument d = allKinds();
    auto ids = document::sheetItemIds(d.sheets()[0]);
    std::sort(ids.begin(), ids.end());
    // Annotation kinds, the coordinate tables, hole notes, hole tables and the underlays; the bend table and gear
    // table are single per sheet and are not in the editor's id list.
    EXPECT_EQ(ids, (std::vector<std::string>{"A1", "B1", "C1", "CT1", "D1", "H1", "HN1", "HT1", "P1", "R1", "SG1", "SG2", "SH1", "T1", "TB1", "U1"}));
    // An id used by two kinds of the same sheet is rejected.
    d.sheets()[0].roughness[0].id = "D1";
    auto st = d.validate();
    ASSERT_FALSE(st.ok());
    EXPECT_NE(st.error().message.find("duplicate annotation id 'D1'"), std::string::npos) << st.error().message;
}

TEST(DrawingDocumentRegistry, ElementsGoWithTheirView) {
    DrawingDocument d = allKinds();
    // The flat pattern view takes only the bend table.
    EXPECT_EQ(document::eraseSheetItemsOfViews(d.sheets()[0], {"P"}), 1u);
    EXPECT_FALSE(d.sheets()[0].bendTable.has_value());
    EXPECT_EQ(d.sheets()[0].dimensions.size(), 1u);
    // The base view takes every element that depends on a view; the underlays and the gear table stay.
    EXPECT_EQ(document::eraseSheetItemsOfViews(d.sheets()[0], {"F"}), 12u);
    const SheetDef& s = d.sheets()[0];
    EXPECT_TRUE(s.dimensions.empty() && s.roughness.empty() && s.tolerances.empty() && s.datums.empty());
    EXPECT_TRUE(s.balloons.empty() && s.threadNotes.empty() && s.holeTables.empty());
    EXPECT_TRUE(s.coordinateTables.empty() && s.holeNotes.empty());
    EXPECT_TRUE(s.centerItems.empty() && s.areaHatches.empty());
    EXPECT_EQ(s.sectionHatches.size(), 1u);  // on the section view S, not on F
    // A shape of the view F goes with it; the shape fixed on the sheet (empty view) stays.
    ASSERT_EQ(s.sheetShapes.size(), 1u);
    EXPECT_EQ(s.sheetShapes[0].id, "SG2");
    EXPECT_EQ(document::eraseSheetItemsOfViews(d.sheets()[0], {"S"}), 1u);
    EXPECT_TRUE(d.sheets()[0].sectionHatches.empty());
    EXPECT_EQ(s.underlays.size(), 1u);
    EXPECT_TRUE(s.gearTable.has_value());
}

TEST(DrawingDocumentRegistry, RemoveByIdAndUndo) {
    DrawingDocument d = allKinds();
    const std::string before = d.toJson().value();
    for (const std::string& id : {"D1", "R1", "T1", "B1", "P1", "H1", "HT1", "CT1", "HN1", "C1", "A1", "SH1", "SG1", "SG2", "TB1"}) {
        DrawingDocument e = allKinds();
        EXPECT_EQ(document::eraseSheetItem(e.sheets()[0], id), 1u) << id;
        EXPECT_NE(e.toJson().value(), before) << id;
        EXPECT_TRUE(e.validate().ok()) << id;
    }
    // Underlays are removed by their own command, not by id.
    EXPECT_EQ(document::eraseSheetItem(d.sheets()[0], "U1"), 0u);
    EXPECT_EQ(document::eraseSheetItem(d.sheets()[0], "nope"), 0u);
    // Undo and redo bring every kind back.
    DrawingHistory history;
    history.record(captureEditState(d), "remove everything");
    document::eraseSheetItemsOfViews(d.sheets()[0], {"F", "P", "S"});
    ASSERT_NE(d.toJson().value(), before);
    ASSERT_TRUE(history.undo(d).ok());
    EXPECT_EQ(d.toJson().value(), before);
    ASSERT_TRUE(history.redo(d).ok());
    EXPECT_TRUE(d.sheets()[0].dimensions.empty());
}

// Two elements of one kind on a sheet get different ids (the kinds list their ids with collectIds, so a fresh id is never
// one that is taken). One element of every list kind is added twice through freshItemId.
TEST(DrawingDocumentRegistry, TwoElementsOfOneKindGetDifferentIds) {
    DrawingDocument d = allKinds();
    auto next = [&](const std::string& prefix) { return document::freshItemId(d, prefix); };
    auto idsOf = [&]() {
        auto ids = document::sheetItemIds(d.sheets()[0]);
        std::sort(ids.begin(), ids.end());
        return ids;
    };
    SheetDef& s = d.sheets()[0];
    const std::size_t before = idsOf().size();
    struct Kind {
        const char* prefix;
        std::function<void(const std::string&)> add;
    };
    const std::vector<Kind> kinds = {
        {"CT", [&](const std::string& id) { CoordinateTableItem x = s.coordinateTables[0]; x.id = id; s.coordinateTables.push_back(x); }},
        {"HN", [&](const std::string& id) { HoleNotesItem x = s.holeNotes[0]; x.id = id; s.holeNotes.push_back(x); }},
        {"HT", [&](const std::string& id) { annotations::HoleTableDef x = s.holeTables[0]; x.id = id; s.holeTables.push_back(x); }},
        {"C", [&](const std::string& id) { CenterItem x = s.centerItems[0]; x.id = id; s.centerItems.push_back(x); }},
        {"A", [&](const std::string& id) { AreaHatchItem x = s.areaHatches[0]; x.id = id; s.areaHatches.push_back(x); }},
        {"SH", [&](const std::string& id) { SectionHatchItem x = s.sectionHatches[0]; x.id = id; s.sectionHatches.push_back(x); }},
        {"SG", [&](const std::string& id) { SheetShapeItem x = s.sheetShapes[0]; x.id = id; s.sheetShapes.push_back(x); }},
        {"TB", [&](const std::string& id) { FreeTableItem x = s.freeTables[0]; x.id = id; s.freeTables.push_back(x); }},
    };
    for (const Kind& k : kinds) {
        const std::string first = next(k.prefix);
        k.add(first);
        const std::string second = next(k.prefix);
        EXPECT_NE(first, second) << k.prefix;
        k.add(second);
    }
    auto ids = idsOf();
    EXPECT_EQ(ids.size(), before + 2 * kinds.size());
    EXPECT_EQ(std::adjacent_find(ids.begin(), ids.end()), ids.end()) << "an id is used twice";
    EXPECT_TRUE(d.validate().ok()) << d.validate().error().message;
    // Every one of them goes by id and with its view.
    for (const std::string& id : ids) EXPECT_TRUE(id != "U1" ? document::eraseSheetItem(s, id) == 1u : true) << id;
}
