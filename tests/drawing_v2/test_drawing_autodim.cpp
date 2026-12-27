// Basic automatic dimensioning (W2-5, docs/drawing/ANNOTATIONS.md, "Автообразмеривание"): the overall dimensions,
// the diameters of the holes and their positions from the lower left corner of the view. Reference: the plate
// 100 x 60 x 10 with four holes of diameter 8 at (15, 15), (85, 15), (15, 45), (85, 45); the values are the numbers
// of the construction (the overall 100 and 60, the diameters 8, the ordinates 15 and 85 along x and 15 and 45 along y).

#include "model_items_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <set>

using namespace modelitems;

namespace {

std::multiset<long long> milli(const std::vector<double>& v) {
    std::multiset<long long> out;
    for (double x : v) out.insert(std::llround(x * 1000.0));
    return out;
}

std::vector<double> valuesOn(const DrawingDocument& d, const std::string& view) {
    std::vector<double> out;
    const auto& dims = d.sheets()[0].dimensions;
    for (std::size_t i = 0; i < dims.size(); ++i)
        if (dims[i].view == view && d.computedSheets()[0].dimensions[i].state == annotations::DimensionState::Ok)
            out.push_back(d.computedSheets()[0].dimensions[i].value);
    return out;
}

AutoDimensionRequest top() {
    AutoDimensionRequest rq;
    rq.sheet = "S1";
    rq.view = "T";
    return rq;
}

struct Fixture {
    std::unique_ptr<m::PartDocument> part = plate();
    ModelSnapshot snap;
    DrawingDocument d = frontAndTop();
    views::ViewCache cache{8, 0};
    Fixture() {
        auto s = snapshotPart(*part, {});
        EXPECT_TRUE(s.ok());
        snap = std::move(s).value();
        EXPECT_TRUE(d.update(snap, cache).ok());
    }
};

}  // namespace

TEST(AutoDimension, PlateGetsOverallDiametersAndOrdinates) {
    Fixture s;
    auto rep = s.d.autoDimension(s.snap, top());
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    for (const ModelSkipped& k : rep.value().skipped) ADD_FAILURE() << k.item << ": " << k.reason << ": " << k.text;
    ASSERT_TRUE(s.d.update(s.snap, s.cache).ok());
    // 2 overall + 4 diameters + 2 ordinates along x (15, 85) + 2 along y (15, 45).
    EXPECT_EQ(rep.value().dimensions.size(), 10u);
    EXPECT_EQ(milli(valuesOn(s.d, "T")), milli({100, 60, 8, 8, 8, 8, 15, 85, 15, 45}));
    for (const annotations::DimensionResult& r : s.d.computedSheets()[0].dimensions)
        EXPECT_EQ(r.state, annotations::DimensionState::Ok) << r.reason;
    // The ordinates are a group of the ordinate mode.
    std::size_t ordinates = 0;
    for (const DimensionItem& di : s.d.sheets()[0].dimensions)
        if (di.def.type == annotations::DimensionType::Ordinate) {
            ++ordinates;
            EXPECT_EQ(di.groupMode, DimensionGroupMode::Ordinate);
            EXPECT_FALSE(di.group.empty());
        }
    EXPECT_EQ(ordinates, 4u);

    // Repeated: nothing is repeated.
    const std::size_t before = s.d.sheets()[0].dimensions.size();
    auto again = s.d.autoDimension(s.snap, top());
    ASSERT_TRUE(again.ok());
    EXPECT_TRUE(again.value().dimensions.empty());
    EXPECT_EQ(s.d.sheets()[0].dimensions.size(), before);
    EXPECT_FALSE(again.value().skipped.empty());
    for (const ModelSkipped& k : again.value().skipped) EXPECT_EQ(k.reason, kSkipAlreadyPlaced) << k.item << ": " << k.text;
    EXPECT_TRUE(s.d.validate().ok());
}

TEST(AutoDimension, HoleNotesAndATableOfCoordinatesInsteadOfDimensions) {
    Fixture s;
    AutoDimensionRequest rq = top();
    rq.holeNotes = true;
    rq.positions = AutoDimensionRequest::Positions::Table;
    auto rep = s.d.autoDimension(s.snap, rq);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    ASSERT_TRUE(s.d.update(s.snap, s.cache).ok());
    // Only the overall dimensions are dimensions; the holes are a note, the positions a table.
    EXPECT_EQ(milli(valuesOn(s.d, "T")), milli({100, 60}));
    ASSERT_EQ(rep.value().items.size(), 2u);
    ASSERT_EQ(s.d.sheets()[0].holeNotes.size(), 1u);
    ASSERT_EQ(s.d.sheets()[0].coordinateTables.size(), 1u);
    const ComputedSheet& cs = s.d.computedSheets()[0];
    ASSERT_EQ(cs.holeNotes.size(), 1u);
    ASSERT_TRUE(cs.holeNotes[0].has_value());
    const auto notes = annotations::simplifiedHoleNotes(*cs.holeNotes[0]);
    ASSERT_EQ(notes.size(), 1u);
    EXPECT_EQ(notes[0].count, 4u);
    ASSERT_EQ(cs.coordinateTables.size(), 1u);
    ASSERT_TRUE(cs.coordinateTables[0].has_value());
    std::multiset<long long> xs, ys;
    for (const annotations::CoordinateRow& row : cs.coordinateTables[0]->rows) {
        xs.insert(std::llround(row.x * 1000.0));
        ys.insert(std::llround(row.y * 1000.0));
    }
    EXPECT_EQ(xs, (std::multiset<long long>{15000, 15000, 85000, 85000}));
    EXPECT_EQ(ys, (std::multiset<long long>{15000, 15000, 45000, 45000}));
    // The completeness counts a note and a table as the dimensioning of the holes.
    auto comp = s.d.completenessReport(s.snap, "S1");
    ASSERT_TRUE(comp.ok());
    for (const MissingDimension& miss : comp.value().missing) EXPECT_NE(miss.feature, "Holes");
}

TEST(AutoDimension, FrontViewHasOnlyTheDimensionsItShowsAtTrueSize) {
    Fixture s;
    AutoDimensionRequest rq;
    rq.sheet = "S1";
    rq.view = "F";
    rq.positions = AutoDimensionRequest::Positions::None;
    auto rep = s.d.autoDimension(s.snap, rq);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    ASSERT_TRUE(s.d.update(s.snap, s.cache).ok());
    // The front view of the plate: the overall length 100 and the thickness 10.
    EXPECT_EQ(milli(valuesOn(s.d, "F")), milli({100, 10}));
}

TEST(AutoDimension, RejectsWhatItCannotDimension) {
    Fixture s;
    AutoDimensionRequest rq = top();
    rq.sheet = "S9";
    EXPECT_EQ(s.d.autoDimension(s.snap, rq).error().code, bendcore::kernel::ErrorCode::InvalidInput);
    rq = top();
    rq.view = "T9";
    EXPECT_EQ(s.d.autoDimension(s.snap, rq).error().code, bendcore::kernel::ErrorCode::InvalidInput);
    rq = top();
    rq.offset = -1;
    EXPECT_EQ(s.d.autoDimension(s.snap, rq).error().code, bendcore::kernel::ErrorCode::InvalidInput);
    DrawingDocument fresh = frontAndTop();
    EXPECT_EQ(fresh.autoDimension(s.snap, top()).error().code, bendcore::kernel::ErrorCode::InvalidInput);
}

TEST(AutoDimension, DimensionsOfTheReferenceKitsDoNotRepeatAndDoNotOverlap) {
    // The plate again after arrangement: the texts of the arranged dimensions do not overlap one another.
    Fixture s;
    ASSERT_TRUE(s.d.autoDimension(s.snap, top()).ok());
    ASSERT_TRUE(s.d.update(s.snap, s.cache).ok());
    const ComputedSheet& cs = s.d.computedSheets()[0];
    std::vector<views::Box2> boxes;
    for (std::size_t i = 0; i < cs.dimensions.size(); ++i) {
        const DimensionItem& di = s.d.sheets()[0].dimensions[i];
        // Only the types that the arrangement lays out (horizontal, vertical, radius and diameter).
        if (di.def.type != annotations::DimensionType::Horizontal && di.def.type != annotations::DimensionType::Vertical &&
            di.def.type != annotations::DimensionType::Diameter && di.def.type != annotations::DimensionType::Radius)
            continue;
        for (const views::Box2& b : annotations::labelBoxes(cs.dimensions[i].geometry)) boxes.push_back(b);
    }
    ASSERT_GE(boxes.size(), 6u);
    for (std::size_t i = 0; i < boxes.size(); ++i)
        for (std::size_t j = i + 1; j < boxes.size(); ++j) {
            const bool overlap = boxes[i].minX < boxes[j].maxX - 1e-9 && boxes[j].minX < boxes[i].maxX - 1e-9 &&
                                 boxes[i].minY < boxes[j].maxY - 1e-9 && boxes[j].minY < boxes[i].maxY - 1e-9;
            EXPECT_FALSE(overlap) << "texts " << i << " and " << j << " overlap";
        }
}
