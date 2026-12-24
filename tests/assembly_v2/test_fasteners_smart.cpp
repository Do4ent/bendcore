// Hole series and smart fasteners (B3, docs/assembly/ASSEMBLY_FEATURES.md). The references are the
// values of the tables written out by hand: GOST 11284 row 2 for M8 is 9 mm, ISO 7089 M8 washer is
// 1.6 mm thick, ISO 4032 M8 nut 6.8 mm high, the coarse pitch of M8 is 1.25 mm; the length is the
// first of the row not shorter than the stack (row of ISO 4017 and ISO 4762: ..., 20, 25, 30, 35, 40, 45).

#include "series_helpers.hpp"

#include <bendcore/assembly_v2/fasteners.hpp>
#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/modeling/thread_standards.hpp>

#include <nlohmann/json.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
namespace fs = bendcore::assembly_v2::fasteners;
using nlohmann::json;

namespace {

struct Stack {
    AssemblyDocument doc{"Stack"};
    DefinitionId a = 0, b = 0, c = 0;
    OccurrenceId top = 0, middle = 0, base = 0;
};

// Plates 6, 8 and 12 mm: base z 0..12, middle 12..20, top 20..26.
Stack stack() {
    Stack s;
    s.a = addPlate(s.doc, "Cover", 60, 40, 6);
    s.b = addPlate(s.doc, "Spacer", 60, 40, 8);
    s.c = addPlate(s.doc, "Base", 60, 40, 12);
    s.base = place(s.doc, s.c, 0, 0, 0);
    s.middle = place(s.doc, s.b, 0, 0, 12);
    s.top = place(s.doc, s.a, 0, 0, 20);
    return s;
}

HoleSeriesSpec series(const Stack& s, bool tapped) {
    HoleSeriesSpec spec;
    spec.thread = 8;
    spec.row = 2;
    spec.tappedLast = tapped;
    spec.start.origin = Vec3(10, 5, 26);
    spec.parts = {{s.top}, {s.middle}, {s.base}};
    return spec;
}

double definitionVolume(const AssemblyDocument& doc, DefinitionId id) { return volume(doc.definition(id).shape); }

const double kDrill = bendcore::modeling::threadSize(bendcore::modeling::ThreadFamily::Metric, "8").value().drill;

}  // namespace

TEST(HoleSeries, WritesLinkedOperationsIntoEveryPart) {
    Stack s = stack();
    auto id = s.doc.addHoleSeries(series(s, true));
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(id.value(), "HoleSeries001");
    EXPECT_NEAR(kDrill, 6.8, 0.1);
    EXPECT_NEAR(definitionVolume(s.doc, s.a), 60 * 40 * 6 - kPi * 4.5 * 4.5 * 6, 1e-4);
    EXPECT_NEAR(definitionVolume(s.doc, s.b), 60 * 40 * 8 - kPi * 4.5 * 4.5 * 8, 1e-4);
    EXPECT_NEAR(definitionVolume(s.doc, s.c), 60 * 40 * 12 - kPi * kDrill * kDrill / 4 * 12, 1e-4);
    for (DefinitionId def : {s.a, s.b, s.c}) {
        const auto part = s.doc.partDocumentOf(def).value();
        ASSERT_EQ(part.seriesLinks().size(), 1u);
        EXPECT_EQ(part.seriesLinks()[0].series, id.value());
        EXPECT_EQ(part.seriesLinks()[0].role, def == s.c ? "tapped" : "clearance");
        const json j = json::parse(part.toJson().value());
        EXPECT_GE(j.at("version").get<int>(), 31);
    }
    EXPECT_FALSE(s.doc.holeSeriesStale(id.value()).value());
    const SeriesStack st = s.doc.holeSeriesStack(id.value()).value();
    ASSERT_EQ(st.parts.size(), 3u);
    EXPECT_NEAR(st.parts[0].entry, 0.0, 1e-6);
    EXPECT_NEAR(st.parts[1].exit, 14.0, 1e-6);
    EXPECT_NEAR(st.parts[2].exit, 26.0, 1e-6);

    // Change of size: M10, row 2 of GOST 11284 is 11 mm.
    HoleSeriesSpec bigger = series(s, true);
    bigger.thread = 10;
    ASSERT_TRUE(s.doc.updateHoleSeries(id.value(), bigger).ok());
    EXPECT_NEAR(definitionVolume(s.doc, s.a), 60 * 40 * 6 - kPi * 5.5 * 5.5 * 6, 1e-4);
    EXPECT_EQ(s.doc.partDocumentOf(s.a).value().featureIds().size(), 3u);

    ASSERT_TRUE(s.doc.removeHoleSeries(id.value()).ok());
    EXPECT_NEAR(definitionVolume(s.doc, s.a), 60 * 40 * 6, 1e-4);
    EXPECT_NEAR(definitionVolume(s.doc, s.c), 60 * 40 * 12, 1e-4);
    EXPECT_TRUE(s.doc.partDocumentOf(s.c).value().seriesLinks().empty());
}

TEST(HoleSeries, MovedComponentIsStaleAndUpdated) {
    Stack s = stack();
    const std::string id = s.doc.addHoleSeries(series(s, true)).value();
    ASSERT_TRUE(s.doc.setFixed(s.middle, false).ok());
    ASSERT_TRUE(s.doc.setPlacement(s.middle, Transform::fromTranslation(Vec3(4, 0, 12))).ok());
    EXPECT_TRUE(s.doc.holeSeriesStale(id).value());
    ASSERT_TRUE(s.doc.updateHoleSeries(id, series(s, true)).ok());
    EXPECT_FALSE(s.doc.holeSeriesStale(id).value());
    EXPECT_NEAR(definitionVolume(s.doc, s.b), 60 * 40 * 8 - kPi * 4.5 * 4.5 * 8, 1e-4);
    EXPECT_EQ(s.doc.holeSeriesStack(id).value().parts.size(), 3u);
}

TEST(HoleSeries, ExistingHoleIsTakenAndAWrongOneRejected) {
    Stack s = stack();
    const std::string first = s.doc.addHoleSeries(series(s, true)).value();
    // The same axis again: the holes exist, no new operation.
    auto again = s.doc.addHoleSeries(series(s, true));
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(s.doc.partDocumentOf(s.a).value().featureIds().size(), 3u);
    EXPECT_TRUE(s.doc.findHoleSeries(again.value())->members[0].featureId.empty());
    HoleSeriesSpec other = series(s, true);
    other.thread = 10;
    EXPECT_FALSE(s.doc.addHoleSeries(other).ok());
    ASSERT_TRUE(s.doc.findHoleSeries(first) != nullptr);
    EXPECT_EQ(s.doc.holeSeries().size(), 2u);
}

TEST(HoleSeries, BadInputChangesNothing) {
    Stack s = stack();
    HoleSeriesSpec spec = series(s, true);
    spec.parts = {{s.top}, {s.top}};
    EXPECT_FALSE(s.doc.addHoleSeries(spec).ok());
    spec = series(s, true);
    spec.row = 4;
    EXPECT_FALSE(s.doc.addHoleSeries(spec).ok());
    spec = series(s, true);
    spec.start.origin = Vec3(500, 0, 26);  // the axis misses the plates
    EXPECT_FALSE(s.doc.addHoleSeries(spec).ok());
    spec = series(s, true);
    spec.thread = 7;
    EXPECT_FALSE(s.doc.addHoleSeries(spec).ok());
    EXPECT_NEAR(definitionVolume(s.doc, s.a), 60 * 40 * 6, 1e-4);
    EXPECT_TRUE(s.doc.holeSeries().empty());
}

TEST(SmartFastener, BoltNutAndWashersLengthByTheFormula) {
    Stack s = stack();
    const std::string id = s.doc.addHoleSeries(series(s, false)).value();
    SeriesFastener f;
    f.screwStandard = "ISO 4017";
    f.nutStandard = "ISO 4032";
    f.headWasherStandard = "ISO 7089";
    f.nutWasherStandard = "ISO 7089";
    f.protrusionPitches = 2;
    auto r = fs::insertSmartFastener(s.doc, id, f);
    ASSERT_TRUE(r.ok()) << r.error().message;
    // 6 + 8 + 12 = 26, washers 1.6 + 1.6, nut 6.8, two pitches 2.5: 38.5 -> 40.
    EXPECT_NEAR(r.value().required, 26 + 1.6 + 1.6 + 6.8 + 2 * 1.25, 1e-6);
    EXPECT_NEAR(r.value().length, 40.0, 1e-9);
    ASSERT_EQ(r.value().placements.size(), 1u);
    EXPECT_NEAR(r.value().placements[0].protrusion, 40 - 26 - 1.6 - 1.6 - 6.8, 1e-6);
    EXPECT_EQ(s.doc.findHoleSeries(id)->fastener->occurrences.size(), 4u);
    EXPECT_TRUE(s.doc.solve().ok());

    // Three pitches: 39.75 -> 40; one pitch: 37.25 -> 40.
    f.protrusionPitches = 3;
    EXPECT_NEAR(fs::insertSmartFastener(s.doc, id, f).value().length, 40.0, 1e-9);
    EXPECT_EQ(s.doc.findHoleSeries(id)->fastener->occurrences.size(), 4u);  // replaced, not added
    f.protrusionPitches = 4;
    EXPECT_FALSE(fs::insertSmartFastener(s.doc, id, f).ok());

    // The series is saved with its fasteners and loaded.
    const std::string text = s.doc.toJson().value();
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    ASSERT_EQ(loaded.value().document.holeSeries().size(), 1u);
    EXPECT_NEAR(loaded.value().document.holeSeries()[0].fastener->length, 40.0, 1e-9);
    // The first load canonicalises the embedded geometry of the drilled parts; after it the text is stable.
    const std::string canonical = loaded.value().document.toJson().value();
    EXPECT_EQ(AssemblyDocument::fromJson(canonical, {}).value().document.toJson().value(), canonical);

    // Removal takes the operations and the fasteners.
    const std::size_t components = s.doc.definition(s.doc.root()).occurrences.size();
    ASSERT_TRUE(s.doc.removeHoleSeries(id).ok());
    EXPECT_EQ(s.doc.definition(s.doc.root()).occurrences.size(), components - 4);
}

TEST(SmartFastener, ScrewIntoTheTappedPart) {
    Stack s = stack();
    const std::string id = s.doc.addHoleSeries(series(s, true)).value();
    SeriesFastener f;
    f.screwStandard = "ISO 4762";
    f.headWasherStandard = "ISO 7089";
    auto r = fs::insertSmartFastener(s.doc, id, f);
    ASSERT_TRUE(r.ok()) << r.error().message;
    // Clearance 14 mm, washer 1.6, engagement 1 d = 8: 23.6 -> 25.
    EXPECT_NEAR(r.value().required, 14 + 1.6 + 8, 1e-6);
    EXPECT_NEAR(r.value().length, 25.0, 1e-9);
    f.nutStandard = "ISO 4032";
    EXPECT_FALSE(fs::insertSmartFastener(s.doc, id, f).ok());
    // A thicker stack after an update: the fasteners follow (M8 -> M10).
    HoleSeriesSpec bigger = series(s, true);
    bigger.thread = 10;
    ASSERT_TRUE(fs::updateSeriesWithFasteners(s.doc, id, bigger).ok());
    // M10: washer 2 mm, engagement 10: 14 + 2 + 10 = 26 -> 30.
    EXPECT_NEAR(s.doc.findHoleSeries(id)->fastener->length, 30.0, 1e-9);
}

TEST(SmartFastener, FasteningErrorsAreReported) {
    Stack s = stack();
    const std::string id = s.doc.addHoleSeries(series(s, false)).value();
    SeriesFastener f;  // through series without a nut
    EXPECT_FALSE(fs::insertSmartFastener(s.doc, id, f).ok());
    f.nutStandard = "ISO 9999";
    EXPECT_FALSE(fs::insertSmartFastener(s.doc, id, f).ok());
    EXPECT_FALSE(fs::insertSmartFastener(s.doc, "HoleSeries009", f).ok());
    EXPECT_EQ(s.doc.definition(s.doc.root()).occurrences.size(), 3u);
}

// ---------------------------------------------------------------- F7: automatic update of a series

namespace {

// Centre of the single hole of a part (part frame): the middle of the mass removed from the plain plate.
Vec3 holeCentre(const AssemblyDocument& doc, DefinitionId id, double w, double h, double t) {
    GProp_GProps g;
    BRepGProp::VolumeProperties(doc.definition(id).shape, g);
    const double left = std::abs(g.Mass()), removed = w * h * t - left;
    const gp_Pnt c = g.CentreOfMass();
    return Vec3(-left * c.X() / removed, -left * c.Y() / removed, 0);
}

AssemblyHistory automatic(const AssemblyDocument& doc) {
    HistoryOptions options;
    options.afterEdit = [](AssemblyDocument& d) { return fs::refreshStaleSeries(d); };
    return AssemblyHistory(doc, options);
}

}  // namespace

TEST(HoleSeriesAutoUpdate, HolesFollowAMovedPartInTheSameUndoStep) {
    Stack s = stack();
    const std::string id = s.doc.addHoleSeries(series(s, false)).value();
    ASSERT_TRUE(s.doc.setFixed(s.middle, false).ok());
    const Vec3 before = holeCentre(s.doc, s.b, 60, 40, 8);
    EXPECT_NEAR((before - Vec3(10, 5, 0)).norm(), 0.0, 1e-6);
    AssemblyHistory history = automatic(s.doc);
    const Vec3 delta(4, -3, 0);
    ASSERT_TRUE(history.moveComponent(s.middle, Transform::fromTranslation(Vec3(0, 0, 12) + delta)).ok());
    const AssemblyDocument& doc = history.document();
    EXPECT_FALSE(doc.holeSeriesStale(id).value());
    EXPECT_NEAR((holeCentre(doc, s.b, 60, 40, 8) - (before - delta)).norm(), 0.0, 1e-6);
    // The old hole is gone: one hole 9 mm (M8, row 2) through 8 mm.
    EXPECT_NEAR(definitionVolume(doc, s.b), 60 * 40 * 8 - kPi * 4.5 * 4.5 * 8, 1e-4);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_NEAR((holeCentre(history.document(), s.b, 60, 40, 8) - before).norm(), 0.0, 1e-6);
    EXPECT_FALSE(history.document().holeSeriesStale(id).value());
    ASSERT_TRUE(history.redo().ok());
    EXPECT_NEAR((holeCentre(history.document(), s.b, 60, 40, 8) - (before - delta)).norm(), 0.0, 1e-6);
}

TEST(HoleSeriesAutoUpdate, SwitchedOffStaysStaleAndAFailureKeepsTheEdit) {
    Stack s = stack();
    const std::string id = s.doc.addHoleSeries(series(s, false)).value();
    ASSERT_TRUE(s.doc.setFixed(s.middle, false).ok());
    ASSERT_TRUE(s.doc.setHoleSeriesAutoUpdate(id, false).ok());
    AssemblyHistory off = automatic(s.doc);
    ASSERT_TRUE(off.moveComponent(s.middle, Transform::fromTranslation(Vec3(4, 0, 12))).ok());
    EXPECT_TRUE(off.document().holeSeriesStale(id).value());
    EXPECT_NEAR((holeCentre(off.document(), s.b, 60, 40, 8) - Vec3(10, 5, 0)).norm(), 0.0, 1e-6);

    // The axis leaves the moved plate: the edit stays, the series stays stale with a message.
    ASSERT_TRUE(s.doc.setHoleSeriesAutoUpdate(id, true).ok());
    AssemblyHistory on = automatic(s.doc);
    ASSERT_TRUE(on.moveComponent(s.middle, Transform::fromTranslation(Vec3(100, 0, 12))).ok());
    const HoleSeries* h = on.document().findHoleSeries(id);
    EXPECT_TRUE(on.document().holeSeriesStale(id).value());
    EXPECT_NE(h->updateError.find("flat face"), std::string::npos) << h->updateError;
    EXPECT_NEAR(on.document().findOccurrence(s.middle)->placement.position.x(), 100.0, 1e-9);
    // Back under the axis: updated, the message is gone.
    ASSERT_TRUE(on.moveComponent(s.middle, Transform::fromTranslation(Vec3(2, 0, 12))).ok());
    EXPECT_FALSE(on.document().holeSeriesStale(id).value());
    EXPECT_TRUE(on.document().findHoleSeries(id)->updateError.empty());

    // Format: autoUpdate is saved (v32); a v31 file with it is refused.
    const std::string text = s.doc.toJson().value();
    json j = json::parse(text);
    EXPECT_TRUE(j.at("holeSeries")[0].at("autoUpdate").get<bool>());
    j["holeSeries"][0]["autoUpdate"] = false;
    auto loaded = AssemblyDocument::fromJson(j.dump(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_FALSE(loaded.value().document.findHoleSeries(id)->autoUpdate);
    j["version"] = 31;
    EXPECT_FALSE(AssemblyDocument::fromJson(j.dump(), {}).ok());
    j["holeSeries"][0].erase("autoUpdate");
    auto old = AssemblyDocument::fromJson(j.dump(), {});
    ASSERT_TRUE(old.ok()) << old.error().message;
    EXPECT_FALSE(old.value().document.findHoleSeries(id)->autoUpdate);
}

// A series of a v31 file stays manual (a move leaves it stale, the holes are not rewritten); a series
// created after opening is automatic.
TEST(HoleSeriesAutoUpdate, SeriesOfAVersion31FileAreManual) {
    Stack s = stack();
    const std::string id = s.doc.addHoleSeries(series(s, false)).value();
    ASSERT_TRUE(s.doc.setFixed(s.middle, false).ok());
    json j = json::parse(s.doc.toJson().value());
    j["version"] = 31;
    j["holeSeries"][0].erase("autoUpdate");
    auto loaded = AssemblyDocument::fromJson(j.dump(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    AssemblyDocument doc = std::move(loaded.value().document);
    EXPECT_FALSE(doc.findHoleSeries(id)->autoUpdate);
    EXPECT_FALSE(json::parse(doc.toJson().value()).at("holeSeries")[0].at("autoUpdate").get<bool>());
    AssemblyHistory history = automatic(doc);
    ASSERT_TRUE(history.moveComponent(s.middle, Transform::fromTranslation(Vec3(4, 0, 12))).ok());
    EXPECT_TRUE(history.document().holeSeriesStale(id).value());
    EXPECT_NEAR((holeCentre(history.document(), s.b, 60, 40, 8) - Vec3(10, 5, 0)).norm(), 0.0, 1e-6);

    HoleSeriesSpec second = series(s, false);
    second.start.origin = Vec3(-15, -8, 26);
    second.parts = {{s.top}};
    AssemblyDocument next = history.document();
    const auto added = next.addHoleSeries(second);
    ASSERT_TRUE(added.ok()) << added.error().message;
    EXPECT_TRUE(next.findHoleSeries(added.value())->autoUpdate);
    EXPECT_FALSE(next.findHoleSeries(id)->autoUpdate);
}

TEST(HoleSeriesAutoUpdate, FastenersArePlacedAgain) {
    Stack s = stack();
    const std::string id = s.doc.addHoleSeries(series(s, false)).value();
    SeriesFastener f;
    f.nutStandard = "ISO 4032";
    ASSERT_TRUE(fs::insertSmartFastener(s.doc, id, f).ok());
    ASSERT_TRUE(s.doc.setFixed(s.middle, false).ok());
    const std::size_t occurrences = s.doc.findHoleSeries(id)->fastener->occurrences.size();
    AssemblyHistory history = automatic(s.doc);
    ASSERT_TRUE(history.moveComponent(s.middle, Transform::fromTranslation(Vec3(3, 0, 12))).ok());
    const HoleSeries* h = history.document().findHoleSeries(id);
    EXPECT_TRUE(h->updateError.empty()) << h->updateError;
    EXPECT_FALSE(history.document().holeSeriesStale(id).value());
    ASSERT_TRUE(h->fastener);
    EXPECT_EQ(h->fastener->occurrences.size(), occurrences);
    for (OccurrenceId o : h->fastener->occurrences) EXPECT_NE(history.document().findOccurrence(o), nullptr);
}
