// Frames in an assembly and lengthwise stock (stage E4, docs/assembly/FRAMES_IN_ASSEMBLY.md). Expected values are
// hand calculations: a mitred rectangle a x b of square tube 40x40x3 (GOST 30245, 3.30 kg/m in the table) has
// members of outer length a + 40 and b + 40; lengths are also measured on the solids of the components.

#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/frames.hpp>
#include <bendcore/assembly_v2/generators.hpp>
#include <bendcore/assembly_v2/piping.hpp>
#include <bendcore/drawing_v2/group_documents.hpp>
#include <bendcore/drawing_v2/specification.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <Bnd_Box.hxx>
#include <gp_Trsf.hxx>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>
#include <set>

namespace {

using namespace bendcore::assembly_v2;
namespace f = bendcore::assembly_v2::frames;
namespace p = bendcore::assembly_v2::piping;
namespace g = bendcore::assembly_v2::generators;
namespace an = bendcore::drawing_v2::annotations;
namespace m = bendcore::modeling;
using json = nlohmann::json;

constexpr double kTableMass = 3.30;  // kg/m, GOST 30245 40x40x3 as typed into the library

m::Sketch3DData rectangle(double a, double b) {
    m::Sketch3DData d;
    const double x[4] = {0, a, a, 0}, y[4] = {0, 0, b, b};
    for (int i = 0; i < 4; ++i) {
        m::Sketch3DPointDef point;
        point.x = std::to_string(x[i]);
        point.y = std::to_string(y[i]);
        point.z = "0";
        d.points.push_back(point);
        m::Sketch3DGeometryDef line;
        line.type = "line";
        line.points = {i, (i + 1) % 4};
        d.geometry.push_back(line);
    }
    return d;
}

m::PartDocument framePart(double a, double b, const std::map<std::string, std::string>& extra = {}) {
    m::PartDocument doc{m::partRegistry()};
    m::FeatureSpec sketch;
    sketch.type = "Sketch3D";
    sketch.id = "S3";
    sketch.sketch3d = rectangle(a, b);
    EXPECT_TRUE(doc.addFeature(sketch));
    m::FeatureSpec frame;
    frame.type = "Frame";
    frame.id = "F";
    frame.links = {{"path", "S3"}};
    frame.options = extra;
    EXPECT_TRUE(doc.addFeature(frame));
    doc.rebuild();
    EXPECT_TRUE(doc.cutList().ok()) << "the frame does not build";
    return doc;
}

std::string text(const m::PartDocument& part) { return part.toJson().value(); }

// Extent of a component along its member: the longest side of the box of the solid in the assembly (all
// members of the rectangle run along X or Y).
double lengthInModel(const AssemblyDocument& doc, const OccurrencePath& path) {
    const Occurrence* top = doc.findOccurrence(path.front());
    const Definition& unit = doc.definition(top->definition);
    const Occurrence* child = nullptr;
    for (const Occurrence& o : unit.occurrences)
        if (o.id == path.back()) child = &o;
    const Transform t = top->placement * child->placement;
    const Mat3 r = t.rotation.toRotationMatrix();
    gp_Trsf trsf;
    trsf.SetValues(r(0, 0), r(0, 1), r(0, 2), t.position.x(), r(1, 0), r(1, 1), r(1, 2), t.position.y(), r(2, 0), r(2, 1),
                   r(2, 2), t.position.z());
    Bnd_Box box;
    BRepBndLib::AddOptimal(BRepBuilderAPI_Transform(doc.definition(child->definition).shape, trsf, true).Shape(), box, false);
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return std::max(x1 - x0, y1 - y0);
}

double modelLength(const AssemblyDocument& doc, OccurrenceId frame) {
    double total = 0.0;
    for (const Occurrence& o : doc.definition(doc.findOccurrence(frame)->definition).occurrences)
        total += lengthInModel(doc, {frame, o.id});
    return total;
}

const an::SpecItem* find(const an::Specification& spec, an::SpecSection section, const std::string& part) {
    const an::SpecSectionData* s = spec.section(section);
    if (!s) return nullptr;
    for (const an::SpecItem& item : s->items)
        if (item.name.find(part) != std::string::npos) return &item;
    return nullptr;
}

AssemblyDocument named(const std::string& designation = "РМ.01.000") {
    AssemblyDocument doc("Стенд");
    PartProperties p;
    p.designation = designation;
    p.name = "Стенд";
    EXPECT_TRUE(doc.setProperties(doc.root(), p));
    return doc;
}

OccurrenceId insert(AssemblyDocument& doc, const m::PartDocument& part, const f::FrameOptions& options = {}) {
    auto r = f::insertFrame(doc, part, text(part), options);
    EXPECT_TRUE(r) << (r ? "" : r.error().message);
    return r ? r.value().occurrence : 0;
}

TEST(AssemblyFrames, MembersAreFixedComponentsWithLinearMass) {
    AssemblyDocument doc = named();
    const m::PartDocument part = framePart(1000, 600);
    const OccurrenceId id = insert(doc, part);
    const Definition& unit = doc.definition(doc.findOccurrence(id)->definition);
    ASSERT_EQ(unit.kind, DefinitionKind::Assembly);
    ASSERT_EQ(unit.occurrences.size(), 4u);
    std::set<DefinitionId> parts;
    for (const Occurrence& o : unit.occurrences) {
        EXPECT_TRUE(o.fixed) << o.name;
        parts.insert(o.definition);
    }
    EXPECT_EQ(parts.size(), 2u);  // opposite sides are the same piece
    const auto bom = structuredBom(doc);
    ASSERT_TRUE(bom);
    ASSERT_EQ(bom.value().rows.size(), 1u);
    const auto& members = bom.value().rows[0].children;
    ASSERT_EQ(members.size(), 2u);
    std::map<long, int> count;
    for (const BomRow& r : members) {
        ASSERT_EQ(r.stock.size(), 1u);
        const double length = r.stock[0].length;
        count[std::lround(length)] += r.quantity;
        EXPECT_EQ(r.stock[0].profile, "Труба профильная 40x40x3 ГОСТ 30245");
        ASSERT_TRUE(r.unitMass);
        EXPECT_NEAR(*r.unitMass, kTableMass * length * 1e-3, 1e-9);
    }
    EXPECT_EQ(count, (std::map<long, int>{{1040, 2}, {640, 2}}));
    EXPECT_NEAR(*bom.value().totalMass, kTableMass * 2 * (1.04 + 0.64), 1e-6);

    const auto totals = stockTotals(doc);
    ASSERT_TRUE(totals);
    ASSERT_EQ(totals.value().size(), 1u);
    EXPECT_EQ(totals.value()[0].pieces, 4);
    EXPECT_NEAR(totals.value()[0].length, 2 * (1040.0 + 640.0), 1e-6);
    EXPECT_NEAR(totals.value()[0].length, modelLength(doc, id), 1e-3);
    EXPECT_NEAR(totals.value()[0].mass, kTableMass * 3.36, 1e-6);
}

TEST(AssemblyFrames, SpecificationListsMembersAndMetres) {
    AssemblyDocument doc = named();
    insert(doc, framePart(1000, 600));
    insert(doc, framePart(1000, 600), {.name = "Рама 2", .placement = {Vec3(0, 0, 500), Quat::Identity()}});
    const auto spec = an::buildSpecification(doc);
    ASSERT_TRUE(spec) << spec.error().message;
    EXPECT_EQ(spec.value().section(an::SpecSection::AssemblyUnits), nullptr);  // no designation: dissolved
    const an::SpecItem* member = find(spec.value(), an::SpecSection::Parts, "L = 1040, срезы 45°/45°");
    ASSERT_TRUE(member);
    EXPECT_EQ(member->quantity, 4);
    EXPECT_EQ(member->format, "БЧ");
    EXPECT_EQ(member->note, "3,43 кг");  // 3.30 * 1.040
    const an::SpecItem* material = find(spec.value(), an::SpecSection::Materials, "Труба профильная 40x40x3");
    ASSERT_TRUE(material);
    EXPECT_FALSE(material->quantity);
    EXPECT_NEAR(*material->amount, 6.72, 1e-9);
    EXPECT_EQ(material->note, "м");
    EXPECT_GT(material->position, member->position);
    const auto sheets = an::renderSpecification(spec.value(), {});
    EXPECT_TRUE(sheets) << (sheets ? "" : sheets.error().message);
}

TEST(AssemblyFrames, DesignatedFrameIsAUnitWithItsOwnSpecification) {
    AssemblyDocument doc = named();
    m::PartDocument part = framePart(1000, 600);
    const OccurrenceId id = insert(doc, part);
    const DefinitionId unit = doc.findOccurrence(id)->definition;
    PartProperties p = doc.definition(unit).properties;
    p.designation = "РМ.02.000";
    p.name = "Рама";
    ASSERT_TRUE(doc.setProperties(unit, p));
    const auto spec = an::buildSpecification(doc);
    ASSERT_TRUE(spec) << spec.error().message;
    EXPECT_TRUE(find(spec.value(), an::SpecSection::AssemblyUnits, "Рама"));
    EXPECT_EQ(spec.value().section(an::SpecSection::Materials), nullptr);
    EXPECT_EQ(spec.value().section(an::SpecSection::Parts), nullptr);
}

TEST(AssemblyFrames, SinglePartKeepsTheMetres) {
    AssemblyDocument doc = named();
    const m::PartDocument part = framePart(1000, 600);
    const OccurrenceId id = insert(doc, part, {.components = false});
    const Definition& def = doc.definition(doc.findOccurrence(id)->definition);
    ASSERT_EQ(def.kind, DefinitionKind::Part);
    ASSERT_EQ(def.stock.size(), 2u);
    const auto spec = an::buildSpecification(doc);
    ASSERT_TRUE(spec) << spec.error().message;
    const an::SpecItem* material = find(spec.value(), an::SpecSection::Materials, "40x40x3");
    ASSERT_TRUE(material);
    EXPECT_NEAR(*material->amount, 3.36, 1e-9);
}

TEST(AssemblyFrames, UpdateKeepsComponentsAndTheNumberOfDefinitions) {
    AssemblyDocument doc = named();
    const OccurrenceId id = insert(doc, framePart(1000, 600));
    const DefinitionId unit = doc.findOccurrence(id)->definition;
    std::vector<OccurrenceId> before;
    for (const Occurrence& o : doc.definition(unit).occurrences) before.push_back(o.id);
    const std::size_t definitions = doc.liveDefinitionCount();
    for (int i = 0; i < 5; ++i) {
        const double a = 1100 + 100 * i;
        const m::PartDocument part = framePart(a, 600);
        auto r = f::updateFrame(doc, id, part, text(part));
        ASSERT_TRUE(r) << r.error().message;
        EXPECT_EQ(doc.liveDefinitionCount(), definitions);
        EXPECT_NEAR(modelLength(doc, id), 2 * (a + 40 + 640), 1e-3);
    }
    std::vector<OccurrenceId> after;
    for (const Occurrence& o : doc.definition(unit).occurrences) after.push_back(o.id);
    EXPECT_EQ(before, after);
    const auto totals = stockTotals(doc);
    ASSERT_TRUE(totals);
    EXPECT_NEAR(totals.value()[0].length, 2 * (1540.0 + 640.0), 1e-6);
    // A dimension tolerance of a member part goes with the part: the saved file opens.
    const DefinitionId part = doc.definition(unit).occurrences.front().definition;
    ASSERT_TRUE(doc.setDimensionTolerance(part, "d1", {ChainToleranceKind::Limits, "", 0.1, -0.1}));
    const m::PartDocument last = framePart(1000, 600);
    ASSERT_TRUE(f::updateFrame(doc, id, last, text(last)));
    EXPECT_TRUE(doc.dimensionTolerances().empty());
    const auto saved = doc.toJson();
    ASSERT_TRUE(saved);
    EXPECT_TRUE(AssemblyDocument::fromJson(saved.value(), {}).ok());
}

TEST(AssemblyFrames, SaveAndLoadKeepStockAndOrigin) {
    AssemblyDocument doc = named();
    const OccurrenceId id = insert(doc, framePart(1000, 600));
    const auto saved = doc.toJson();
    ASSERT_TRUE(saved) << saved.error().message;
    const json j = json::parse(saved.value());
    EXPECT_GE(j.at("version").get<int>(), 31);
    auto loaded = AssemblyDocument::fromJson(saved.value(), {});
    ASSERT_TRUE(loaded) << loaded.error().message;
    AssemblyDocument& back = loaded.value().document;
    const Definition& unit = back.definition(back.findOccurrence(id)->definition);
    ASSERT_TRUE(unit.frame);
    EXPECT_FALSE(unit.frame->document.empty());
    const auto totals = stockTotals(back);
    ASSERT_TRUE(totals);
    EXPECT_NEAR(totals.value()[0].length, 3360.0, 1e-6);
    json old = j;
    old["version"] = 28;
    EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), {}).ok());
}

TEST(AssemblyFrames, AngleFrameSharesCongruentPieces) {
    AssemblyDocument doc = named();
    const m::PartDocument part = framePart(1000, 600, {{"standard", "GOST 8509"}, {"designation", "40x40x4"}});
    const OccurrenceId id = insert(doc, part);
    const auto bom = structuredBom(doc);
    ASSERT_TRUE(bom);
    const auto& rows = bom.value().rows[0].children;
    ASSERT_EQ(rows.size(), 2u);
    for (const BomRow& r : rows) EXPECT_EQ(r.quantity, 2);
    // Every component covers the body of the frame it stands for.
    const Definition& unit = doc.definition(doc.findOccurrence(id)->definition);
    double volume = 0.0;
    for (const Occurrence& o : unit.occurrences) volume += doc.definition(o.definition).shape.IsNull() ? 0.0 : 1.0;
    EXPECT_EQ(volume, 4.0);
    EXPECT_NEAR(*bom.value().totalMass, 2.42 * stockTotals(doc).value()[0].length * 1e-3, 1e-6);
}

TEST(AssemblyFrames, GroupSpecificationHasMetresPerConfiguration) {
    AssemblyDocument doc = named();
    const OccurrenceId id = insert(doc, framePart(1000, 600));
    AssemblyConfigurationTable t;
    t.columns.push_back({AssemblyColumnKind::Suppression, id});
    t.rows = {{"РМ.01.000", "Стенд", {"0"}}, {"-01", "Стенд без рамы", {"1"}}};
    t.active = "РМ.01.000";
    ASSERT_TRUE(doc.setConfigurationTable(t));
    const auto bom = configurationBom(doc);
    ASSERT_TRUE(bom) << bom.error().message;
    const auto group = an::buildGroupSpecification(bom.value(), "РМ.01.000", "Стенд");
    ASSERT_TRUE(group) << group.error().message;
    const an::GroupSpecItem* material = nullptr;
    for (const auto& s : group.value().sections)
        if (s.section == an::SpecSection::Materials) material = &s.items.at(0);
    ASSERT_TRUE(material);
    ASSERT_EQ(material->amounts.size(), 2u);
    EXPECT_NEAR(material->amounts[0], 3.36, 1e-9);
    EXPECT_EQ(material->amounts[1], 0.0);
    const auto sheets = an::renderGroupSpecification(group.value(), {});
    EXPECT_TRUE(sheets) << (sheets ? "" : sheets.error().message);
}

TEST(AssemblyFrames, EndCapsAreComponentsWithoutStock) {
    m::PartDocument part = framePart(1000, 600, {{"joint", "butt"}});
    m::FeatureSpec cap;
    cap.type = "EndCap";
    cap.id = "C";
    cap.links = {{"frame", "F"}};
    cap.options = {{"members", "Pos1.1"}, {"end", "both"}};
    cap.parameters = {{"thickness", "5"}};
    ASSERT_TRUE(part.addFeature(cap));
    part.rebuild();
    ASSERT_EQ(part.feature("C").value().state, m::FeatureState::Ok);
    AssemblyDocument doc = named();
    const OccurrenceId id = insert(doc, part);
    ASSERT_EQ(doc.definition(doc.findOccurrence(id)->definition).occurrences.size(), 6u);
    const auto spec = an::buildSpecification(doc);
    ASSERT_TRUE(spec) << spec.error().message;
    int caps = 0;
    for (const auto& s : spec.value().sections)
        for (const an::SpecItem& item : s.items)
            if (item.name.find("Заглушка") != std::string::npos) caps += *item.quantity;
    EXPECT_EQ(caps, 2);
    // The metres are those of the members as they are in the model; the caps add none.
    double members = 0.0;
    for (const Occurrence& o : doc.definition(doc.findOccurrence(id)->definition).occurrences)
        if (!doc.definition(o.definition).stock.empty()) members += lengthInModel(doc, {id, o.id});
    EXPECT_NEAR(stockTotals(doc).value()[0].length, members, 1e-3);
}

// ---- pipelines and generators: rebuilding does not pile up part definitions

json route(double x, double y) {
    return {{"mode", "bent"},
            {"bendRadius", 150},
            {"pipe", {{"standard", "gost10704"}, {"size", "57x3.5"}}},
            {"source", {{"type", "points"}, {"points", json::array({json::array({0, 0, 0}), json::array({x, 0, 0}), json::array({x, y, 0})})}}}};
}

TEST(AssemblyStock, PipelinePipesAreMaterialsAndRebuildsDoNotPileUp) {
    AssemblyDocument doc = named();
    auto id = p::createRoute(doc, route(1000, 500).dump(), "");
    ASSERT_TRUE(id) << id.error().message;
    const std::size_t definitions = doc.liveDefinitionCount();
    for (int i = 1; i <= 5; ++i) {
        { const auto st = p::updateRoute(doc, id.value(), route(1000 + 50 * i, 500).dump()); ASSERT_TRUE(st) << st.error().message; }
        EXPECT_EQ(doc.liveDefinitionCount(), definitions) << "rebuild " << i;
    }
    // Developed length of a bent tube: straight parts and the arc R * pi / 2.
    const double length = 1250 + 500 - 2 * 150 + 150 * std::numbers::pi / 2;
    const auto totals = stockTotals(doc);
    ASSERT_TRUE(totals);
    ASSERT_EQ(totals.value().size(), 1u);
    EXPECT_NEAR(totals.value()[0].length, length, 0.05);
    const auto spec = an::buildSpecification(doc);
    ASSERT_TRUE(spec) << spec.error().message;
    const an::SpecItem* material = find(spec.value(), an::SpecSection::Materials, "Труба 57×3,5 ГОСТ 10704-91");
    ASSERT_TRUE(material);
    EXPECT_NEAR(*material->amount, length * 1e-3, 1e-4);
    // Fittings mode: straight pipes of different lengths are replaced on every rebuild as well.
    json fittings = route(1000, 500);
    fittings["mode"] = "fittings";
    { const auto st = p::updateRoute(doc, id.value(), fittings.dump()); ASSERT_TRUE(st) << st.error().message; }
    const std::size_t straight = doc.liveDefinitionCount();
    for (int i = 1; i <= 4; ++i) {
        fittings["source"]["points"] = json::array({json::array({0, 0, 0}), json::array({900 + 70 * i, 0, 0}), json::array({900 + 70 * i, 500, 0})});
        { const auto st = p::updateRoute(doc, id.value(), fittings.dump()); ASSERT_TRUE(st) << st.error().message; }
        EXPECT_EQ(doc.liveDefinitionCount(), straight) << "rebuild " << i;
    }
    const auto saved = doc.toJson();
    ASSERT_TRUE(saved);
    EXPECT_EQ(json::parse(saved.value()).at("definitions").size() + 1, straight);
}

TEST(AssemblyStock, GeneratorRebuildsDoNotPileUpDefinitions) {
    AssemblyDocument doc("Привод");
    auto id = g::createGenerator(doc, g::GeneratorKind::Chain, json{{"z1", 17}, {"z2", 25}, {"centerDistance", 250}}.dump());
    ASSERT_TRUE(id) << id.error().message;
    const std::size_t definitions = doc.liveDefinitionCount();
    for (int i = 1; i <= 4; ++i) {
        const json params = {{"z1", 17 + i}, {"z2", 25 + i}, {"centerDistance", 250 + 20 * i}};
        auto s = g::updateGenerator(doc, id.value(), params.dump());
        ASSERT_TRUE(s) << s.error().message;
        EXPECT_EQ(doc.liveDefinitionCount(), definitions) << "rebuild " << i;
    }
}

}  // namespace
