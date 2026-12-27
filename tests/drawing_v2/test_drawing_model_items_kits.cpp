// Model items and automatic dimensioning on the reference parts 1-13 (docs/modeling/REFERENCE_PARTS.md, phase 1)
// (W2-5, docs/drawing/ANNOTATIONS.md, "Элементы модели"): every item with geometry is placed on a view or reported with
// its reason, the placed dimensions are all computed (no dangling), none repeats another between the same elements, and
// after the arrangement the texts of the dimensions that the arrangement lays out (horizontal, vertical, radius,
// diameter) do not overlap. The table "placed / not placed / reason" is printed for the record.

#include "reference_kit_support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

using namespace kittest;

namespace {

DrawingDocument threeViews() {
    DrawingDocument d;
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    s.views.push_back(f);
    ViewDef t;
    t.id = "T";
    t.kind = ViewKind::Projected;
    t.parent = "F";
    t.side = views::SheetSide::Below;
    s.views.push_back(t);
    ViewDef l;
    l.id = "L";
    l.kind = ViewKind::Projected;
    l.parent = "F";
    l.side = views::SheetSide::RightOf;
    s.views.push_back(l);
    d.sheets().push_back(std::move(s));
    return d;
}

bool layoutable(annotations::DimensionType t) {
    return t == annotations::DimensionType::Horizontal || t == annotations::DimensionType::Vertical ||
           t == annotations::DimensionType::Diameter || t == annotations::DimensionType::Radius;
}

void check(const std::string& name) {
    ReferencePart part = referencePart(name);
    ASSERT_FALSE(part.name.empty()) << name;
    auto doc = instantiate(part);
    auto snap = snapshotPart(*doc, {});
    ASSERT_TRUE(snap.ok()) << name << ": " << snap.error().message;
    DrawingDocument d = threeViews();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(d.update(snap.value(), cache).ok()) << name;

    ModelTransferRequest rq;
    rq.sheet = "S1";
    auto rep = d.transferModelItems(snap.value(), rq);
    ASSERT_TRUE(rep.ok()) << name << ": " << rep.error().message;
    std::map<std::string, int> reasons;
    for (const ModelSkipped& k : rep.value().skipped) ++reasons[k.reason];
    std::string table;
    for (const auto& [r, n] : reasons) table += " " + r + "=" + std::to_string(n);
    std::size_t withGeometry = 0;
    for (const ModelItem& it : snap.value().items) withGeometry += it.geometry != ModelItemGeometry::None ? 1 : 0;
    std::printf("[model items] %-34s items %zu (with geometry %zu): placed %zu, not placed:%s\n", name.c_str(), snap.value().items.size(),
                withGeometry, rep.value().transferred.size(), table.empty() ? " none" : table.c_str());
    // Every skipped item has one of the stated reasons.
    for (const ModelSkipped& k : rep.value().skipped)
        EXPECT_TRUE(k.reason == kSkipNoGeometry || k.reason == kSkipNoSupports || k.reason == kSkipNotShown || k.reason == kSkipAlreadyPlaced ||
                    k.reason == kSkipZeroValue || k.reason == kSkipUnknownItem)
            << name << ": " << k.reason;
    EXPECT_GE(rep.value().transferred.size(), 1u) << name << ": nothing placed";

    for (const char* view : {"F", "T"}) {
        AutoDimensionRequest ar;
        ar.sheet = "S1";
        ar.view = view;
        ar.positions = AutoDimensionRequest::Positions::Ordinate;
        auto auto_ = d.autoDimension(snap.value(), ar);
        ASSERT_TRUE(auto_.ok()) << name << ": " << auto_.error().message;
    }
    for (const char* view : {"F", "T", "L"}) {
        auto arranged = d.arrangeDimensions(snap.value(), "S1", view);
        ASSERT_TRUE(arranged.ok()) << name << ": " << arranged.error().message;
    }
    ASSERT_TRUE(d.update(snap.value(), cache).ok()) << name;
    const ComputedSheet& cs = d.computedSheets()[0];
    const auto& dims = d.sheets()[0].dimensions;
    ASSERT_EQ(cs.dimensions.size(), dims.size());
    for (std::size_t i = 0; i < dims.size(); ++i)
        EXPECT_EQ(cs.dimensions[i].state, annotations::DimensionState::Ok) << name << " " << dims[i].id << ": " << cs.dimensions[i].reason;
    // No repeated dimension between the same elements on a view.
    std::set<std::string> seen;
    for (const DimensionItem& di : dims) {
        std::string key = di.view + "|" + std::to_string(int(di.def.type)) + "|" + std::to_string(di.def.ordinateY) + "|" + std::to_string(di.def.supplementary);
        std::multiset<std::pair<int, std::uint32_t>> anchors;
        for (const annotations::Anchor& a : di.def.anchors) anchors.insert({int(a.ref.kind) * 8 + int(a.kind), a.ref.index});
        for (const auto& a : anchors) key += "|" + std::to_string(a.first) + ":" + std::to_string(a.second);
        EXPECT_TRUE(seen.insert(key).second) << name << ": " << di.id << " repeats another dimension between the same elements";
    }
    // Texts of the laid out dimensions do not overlap.
    for (const char* view : {"F", "T", "L"}) {
        std::vector<std::pair<std::string, views::Box2>> boxes;
        for (std::size_t i = 0; i < dims.size(); ++i) {
            if (dims[i].view != view || !layoutable(dims[i].def.type) || dims[i].def.type == annotations::DimensionType::Diameter) continue;
            for (const views::Box2& b : annotations::labelBoxes(cs.dimensions[i].geometry)) boxes.push_back({dims[i].id, b});
        }
        for (std::size_t i = 0; i < boxes.size(); ++i)
            for (std::size_t j = i + 1; j < boxes.size(); ++j) {
                const views::Box2 &a = boxes[i].second, &b = boxes[j].second;
                const bool overlap = a.minX < b.maxX - 1e-9 && b.minX < a.maxX - 1e-9 && a.minY < b.maxY - 1e-9 && b.minY < a.maxY - 1e-9;
                EXPECT_FALSE(overlap) << name << " view " << view << ": the texts of " << boxes[i].first << " and " << boxes[j].first << " overlap";
            }
    }
}

}  // namespace

TEST(ModelItemsKits, Phase1Parts) {
    std::vector<std::string> names;
    for (const ReferencePart& p : bendcore::modeling::refparts::phase1Parts()) names.push_back(p.name);
    ASSERT_EQ(names.size(), 13u);
    for (const std::string& n : names) {
        SCOPED_TRACE(n);
        check(n);
    }
}
