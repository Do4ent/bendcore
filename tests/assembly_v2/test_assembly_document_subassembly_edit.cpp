// Subassembly editing in place, external sources and executions of embedded subassemblies
// (docs/assembly/ASSEMBLY_DOCUMENT.md, section 17). References are independent: the document of a
// subassembly edited standalone, the file read from disk, and the analytic mass of rectangular bars.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/history.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

constexpr double kDensity = 7850.0;  // kg/m^3

PartProperties steel() {
    PartProperties p;
    p.material = "S235";
    p.density = kDensity;
    return p;
}

struct Parts {
    TopoDS_Shape plate = box(0, 0, 0, 100, 50, 10);
    TopoDS_Shape bar = box(0, 0, 0, 20, 10, 5);
    TopoDS_Shape block = box(0, 0, 0, 30, 20, 8);
};

std::string readFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

// The unit: a fixed plate with one bar placed on it (positions as saved, no mates).
std::string unitText(const Parts& parts) {
    AssemblyDocument d("Узел");
    auto plate = d.addPart("Плита", {parts.plate, nullptr}, steel()).value();
    auto bar = d.addPart("Планка", {parts.bar, nullptr}, steel()).value();
    auto p = d.addOccurrence(plate, Transform::identity(), "Плита").value();
    EXPECT_TRUE(d.setFixed(p, true).ok());
    d.addOccurrence(bar, Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(10, 10, 10)), "Планка 1");
    return d.toJson().value();
}

OccurrenceId occurrenceNamed(const AssemblyDocument& d, const std::string& name) {
    for (const Occurrence& o : d.topLevel())
        if (o.name == name) return o.id;
    ADD_FAILURE() << "no occurrence " << name;
    return 0;
}

DefinitionId partNamed(const AssemblyDocument& d, const std::string& name) {
    for (const Definition& def : d.definitions())
        if (def.name == name) return def.id;
    ADD_FAILURE() << "no definition " << name;
    return 0;
}

// The edit: a second bar on the plate, a coincident mate, and a linear pattern of three bars.
void editUnit(const Parts& parts, AssemblyDocument& d) {
    const OccurrenceId plate = occurrenceNamed(d, "Плита");
    const DefinitionId bar = partNamed(d, "Планка");
    auto b2 = d.addOccurrence(bar, Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(40, 20, 10)), "Планка 2");
    ASSERT_TRUE(b2.ok()) << b2.error().message;
    auto m = d.addMate(MateSpec::coincident(faceRef(b2.value(), horizontalFace(parts.bar, 0, -1)),
                                            faceRef(plate, horizontalFace(parts.plate, 10, 1)), Alignment::AntiAligned));
    ASSERT_TRUE(m.ok()) << m.error().message;
    LinearPatternSpec spec;
    spec.seed = b2.value();
    spec.direction = Vec3::UnitX();
    spec.spacing = 25.0;
    spec.count = 3;
    auto pat = d.addLinearPattern(spec);
    ASSERT_TRUE(pat.ok()) << pat.error().message;
    auto s = d.solve();
    ASSERT_TRUE(s.ok()) << s.error().message;
}

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::string& name) {
        path = std::filesystem::path(BENDCORE_ASSEMBLY_TEST_TMP) / name;
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
};

}  // namespace

// In place and standalone: the same edit gives bit-for-bit the same subassembly document.
TEST(SubassemblyEdit, ExternalEditInPlaceEqualsStandaloneEdit) {
    const Parts parts;
    const std::string unit = unitText(parts);
    LoadOptions options;
    options.assemblies = [&](const std::string& s) -> bendcore::kernel::Result<std::string> {
        if (s == "unit.json") return unit;
        return bendcore::kernel::Error{ErrorCode::IoError, "no source " + s};
    };
    AssemblyDocument top("Изделие");
    auto def = top.addSubassemblyFromSource("Узел", "unit.json", options).value();
    ASSERT_TRUE(top.addOccurrence(def, Transform::identity(), "Узел 1").ok());
    ASSERT_TRUE(top.canEditSubassembly(def));

    auto sub = top.subassemblyDocument(def, options);
    ASSERT_TRUE(sub.ok()) << sub.error().message;
    editUnit(parts, sub.value());
    auto commit = top.commitSubassembly(def, sub.value(), options);
    ASSERT_TRUE(commit.ok()) << commit.error().message;
    ASSERT_EQ(top.pendingSources().count("unit.json"), 1u);

    AssemblyDocument alone = AssemblyDocument::fromJson(unit, {}).value().document;
    editUnit(parts, alone);
    EXPECT_EQ(*top.pendingSources().at("unit.json"), alone.toJson().value());

    // The content of the definition follows the edit: plate, two bars and two pattern instances.
    EXPECT_EQ(top.definition(def).occurrences.size(), 1u + 1u + 1u + 2u);
    // The file is written at saving and the pending text is cleared.
    TempDir dir("subassembly_edit_external");
    ASSERT_TRUE(top.savePendingSources(dir.path.string()).ok());
    EXPECT_TRUE(top.pendingSources().empty());
    EXPECT_EQ(readFile(dir.path / "unit.json"), alone.toJson().value());
}

// A change of the file in a second instance is found and offered for reloading; after reloading the
// positions equal the file's to 1e-9 and the unchanged occurrences keep their IDs.
TEST(SubassemblyEdit, ChangedFileIsFoundAndReloaded) {
    const Parts parts;
    TempDir dir("subassembly_edit_reload");
    {
        std::ofstream out(dir.path / "unit.json", std::ios::binary);
        out << unitText(parts);
    }
    const LoadOptions options = fileLoadOptions(nullptr, dir.path.string());
    AssemblyDocument first("Изделие");
    auto def = first.addSubassemblyFromSource("Узел", "unit.json", options).value();
    const OccurrenceId node = first.addOccurrence(def, Transform::identity(), "Узел 1").value();
    EXPECT_TRUE(first.externalSourceChanges(options).empty());
    const auto idsBefore = first.definition(def).occurrences;

    // Second instance: opens the same file, edits the subassembly in place and saves it.
    AssemblyDocument second("Второй");
    auto def2 = second.addSubassemblyFromSource("Узел", "unit.json", options).value();
    auto sub = second.subassemblyDocument(def2, options).value();
    editUnit(parts, sub);
    ASSERT_TRUE(second.commitSubassembly(def2, sub, options).ok());
    EXPECT_EQ(second.externalSourceChanges(options).front().state, ExternalSourceState::LocalEdits);
    ASSERT_TRUE(second.savePendingSources(dir.path.string()).ok());
    EXPECT_TRUE(second.externalSourceChanges(options).empty());

    const auto changes = first.externalSourceChanges(options);
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].state, ExternalSourceState::Changed);
    EXPECT_EQ(changes[0].definition, def);

    auto reload = first.reloadSubassembly(def, options);
    ASSERT_TRUE(reload.ok()) << reload.error().message;
    EXPECT_TRUE(first.externalSourceChanges(options).empty());
    // Occurrences that stayed in the file keep their IDs.
    for (std::size_t k = 0; k < idsBefore.size(); ++k) EXPECT_EQ(first.definition(def).occurrences[k].id, idsBefore[k].id);
    // The positions equal the saved file's.
    auto file = AssemblyDocument::loadFile((dir.path / "unit.json").string(), nullptr);
    ASSERT_TRUE(file.ok()) << file.error().message;
    const auto& fileOccs = file.value().document.topLevel();
    ASSERT_EQ(first.definition(def).occurrences.size(), fileOccs.size());
    for (std::size_t k = 0; k < fileOccs.size(); ++k) {
        const Occurrence& got = first.definition(def).occurrences[k];
        EXPECT_EQ(got.name, fileOccs[k].name);
        EXPECT_NEAR((got.placement.position - fileOccs[k].placement.position).norm(), 0.0, 1e-9) << got.name;
        EXPECT_NEAR((got.placement.rotation.coeffs() - fileOccs[k].placement.rotation.coeffs()).norm(), 0.0, 1e-9) << got.name;
    }
    (void)node;
}

// A conflict (the file changed and there are unsaved edits) is reported as such.
TEST(SubassemblyEdit, UnsavedEditAndChangedFileConflict) {
    const Parts parts;
    std::string unit = unitText(parts);
    LoadOptions options;
    options.assemblies = [&](const std::string&) -> bendcore::kernel::Result<std::string> { return unit; };
    AssemblyDocument top("Изделие");
    auto def = top.addSubassemblyFromSource("Узел", "unit.json", options).value();
    auto sub = top.subassemblyDocument(def, options).value();
    editUnit(parts, sub);
    ASSERT_TRUE(top.commitSubassembly(def, sub, options).ok());
    EXPECT_EQ(top.externalSourceChanges(options).front().state, ExternalSourceState::LocalEdits);
    AssemblyDocument other = AssemblyDocument::fromJson(unit, {}).value().document;
    ASSERT_TRUE(other.addOccurrence(partNamed(other, "Планка"), Transform::identity(), "Другая").ok());
    unit = other.toJson().value();
    EXPECT_EQ(top.externalSourceChanges(options).front().state, ExternalSourceState::Conflict);
    // Reloading discards the edit made in place and takes the file.
    ASSERT_TRUE(top.reloadSubassembly(def, options).ok());
    EXPECT_TRUE(top.pendingSources().empty());
    EXPECT_EQ(top.definition(def).occurrences.size(), 3u);
}

// Embedded: mates, insertion and patterns are written into the definition; the file keeps them.
TEST(SubassemblyEdit, EmbeddedEditWritesDefinitionAndSurvivesSaving) {
    const Parts parts;
    AssemblyDocument top("Изделие");
    auto plateDef = top.addPart("Плита", {parts.plate, nullptr}, steel()).value();
    auto barDef = top.addPart("Планка", {parts.bar, nullptr}, steel()).value();
    auto sub = top.addSubassembly("Узел").value();
    auto plate = top.addOccurrence(plateDef, Transform::identity(), "Плита", sub).value();
    top.addOccurrence(barDef, Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(10, 10, 10)), "Планка 1", sub);
    auto node = top.addOccurrence(sub, Transform::fromAxisAngle(Vec3::UnitX(), 0.0, Vec3(500, 0, 0)), "Узел 1").value();
    (void)plate;
    ASSERT_TRUE(top.canEditSubassembly(sub));

    auto doc = top.subassemblyDocument(sub);
    ASSERT_TRUE(doc.ok()) << doc.error().message;
    ASSERT_TRUE(doc.value().setFixed(occurrenceNamed(doc.value(), "Плита"), true).ok());
    editUnit(parts, doc.value());
    const std::string edited = doc.value().toJson().value();
    auto commit = top.commitSubassembly(sub, doc.value());
    ASSERT_TRUE(commit.ok()) << commit.error().message;
    EXPECT_EQ(top.definition(sub).mates.size(), 1u);
    ASSERT_EQ(top.definition(sub).patterns.size(), 1u);
    EXPECT_EQ(top.definition(sub).patterns[0].instances.size(), 2u);
    EXPECT_EQ(top.definition(sub).occurrences.size(), 5u);
    EXPECT_TRUE(top.mates().empty());  // the mate belongs to the definition, not to the top level

    // The subassembly opened again is the edited document.
    auto again = top.subassemblyDocument(sub).value();
    EXPECT_EQ(again.toJson().value(), edited);

    // Saving and loading keeps the definition mates and patterns (format version 12).
    auto json = top.toJson();
    ASSERT_TRUE(json.ok()) << json.error().message;
    auto loaded = AssemblyDocument::fromJson(json.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const AssemblyDocument& back = loaded.value().document;
    EXPECT_EQ(back.toJson().value(), json.value());
    DefinitionId backSub = 0;
    for (const Definition& d : back.definitions())
        if (d.name == "Узел") backSub = d.id;
    EXPECT_EQ(back.definition(backSub).patterns.size(), 1u);
    EXPECT_EQ(back.definition(backSub).mates.size(), 1u);
    EXPECT_EQ(back.definition(backSub).occurrences.size(), 5u);
    auto reopened = back.subassemblyDocument(backSub).value();
    EXPECT_EQ(reopened.toJson().value(), edited);
    (void)node;
}

// Undo and redo of the commit through the history.
TEST(SubassemblyEdit, HistoryStepOfTheCommitIsUndoable) {
    const Parts parts;
    AssemblyDocument top("Изделие");
    auto plateDef = top.addPart("Плита", {parts.plate, nullptr}, steel()).value();
    auto barDef = top.addPart("Планка", {parts.bar, nullptr}, steel()).value();
    auto sub = top.addSubassembly("Узел").value();
    top.addOccurrence(plateDef, Transform::identity(), "Плита", sub);
    top.addOccurrence(barDef, Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(10, 10, 10)), "Планка 1", sub);
    top.addOccurrence(sub, Transform::identity(), "Узел 1");
    AssemblyHistory history(std::move(top));
    const std::string before = history.document().toJson().value();
    auto doc = history.document().subassemblyDocument(sub).value();
    editUnit(parts, doc);
    auto r = history.commitSubassembly(sub, doc);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(history.undoLabel(), "Edit subassembly");
    const std::string after = history.document().toJson().value();
    EXPECT_NE(after, before);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().toJson().value(), before);
    ASSERT_TRUE(history.redo().ok());
    EXPECT_EQ(history.document().toJson().value(), after);
}

// Executions of an embedded subassembly: the one with a suppressed component has the mass without it.
TEST(SubassemblyEdit, EmbeddedConfigurationWithSuppressedComponentHasAnalyticMass) {
    const Parts parts;
    AssemblyDocument top("Изделие");
    auto plateDef = top.addPart("Плита", {parts.plate, nullptr}, steel()).value();
    auto barDef = top.addPart("Планка", {parts.bar, nullptr}, steel()).value();
    auto blockDef = top.addPart("Блок", {parts.block, nullptr}, steel()).value();
    auto sub = top.addSubassembly("Узел").value();
    top.addOccurrence(plateDef, Transform::identity(), "Плита", sub);
    auto bar = top.addOccurrence(barDef, Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(10, 10, 10)), "Планка", sub).value();
    top.addOccurrence(blockDef, Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(50, 10, 10)), "Блок", sub);
    auto node = top.addOccurrence(sub, Transform::identity(), "Узел 1").value();

    auto doc = top.subassemblyDocument(sub).value();
    AssemblyConfigurationTable table;
    table.columns.push_back({AssemblyColumnKind::Suppression, bar});
    table.rows.push_back({"-01", "Без планки", {"1"}});
    ASSERT_TRUE(doc.setConfigurationTable(table).ok());
    ASSERT_TRUE(top.commitSubassembly(sub, doc).ok());
    ASSERT_TRUE(top.definition(sub).configurations.has_value());

    const double vPlate = 100.0 * 50.0 * 10.0, vBar = 20.0 * 10.0 * 5.0, vBlock = 30.0 * 20.0 * 8.0;
    auto full = computeAssemblyMass(top);
    ASSERT_TRUE(full.ok());
    EXPECT_NEAR(full.value().total->mass, kDensity * 1e-9 * (vPlate + vBar + vBlock), 1e-9);

    auto r = top.setOccurrenceConfiguration(node, "-01", LoadOptions{});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_NE(top.findOccurrence(node)->definition, sub);
    auto cut = computeAssemblyMass(top);
    ASSERT_TRUE(cut.ok());
    EXPECT_NEAR(cut.value().total->mass, kDensity * 1e-9 * (vPlate + vBlock), 1e-9);

    // The execution is written to the file as a reference and rebuilt at loading.
    auto json = top.toJson().value();
    auto back = AssemblyDocument::fromJson(json, {});
    ASSERT_TRUE(back.ok()) << back.error().message;
    auto cut2 = computeAssemblyMass(back.value().document);
    ASSERT_TRUE(cut2.ok());
    EXPECT_NEAR(cut2.value().total->mass, kDensity * 1e-9 * (vPlate + vBlock), 1e-9);
    // Rebuilding the execution at loading takes IDs of the counter, so only the counter differs.
    auto withoutCounter = [](std::string text) {
        const std::size_t at = text.find("\"next\"");
        const std::size_t from = text.find("\"occurrence\":", at);
        const std::size_t to = text.find('\n', from);
        return text.erase(from, to - from);
    };
    EXPECT_EQ(withoutCounter(back.value().document.toJson().value()), withoutCounter(json));

    // Back to the base execution.
    ASSERT_TRUE(top.setOccurrenceConfiguration(node, "", LoadOptions{}).ok());
    EXPECT_EQ(top.findOccurrence(node)->definition, sub);
    EXPECT_NEAR(computeAssemblyMass(top).value().total->mass, kDensity * 1e-9 * (vPlate + vBar + vBlock), 1e-9);
}

// An execution follows an edit of the subassembly; a row that disappeared returns its users to the base.
TEST(SubassemblyEdit, ExecutionFollowsEditsOfTheSubassembly) {
    const Parts parts;
    AssemblyDocument top("Изделие");
    auto plateDef = top.addPart("Плита", {parts.plate, nullptr}, steel()).value();
    auto barDef = top.addPart("Планка", {parts.bar, nullptr}, steel()).value();
    auto sub = top.addSubassembly("Узел").value();
    top.addOccurrence(plateDef, Transform::identity(), "Плита", sub);
    auto bar = top.addOccurrence(barDef, Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(10, 10, 10)), "Планка", sub).value();
    auto node = top.addOccurrence(sub, Transform::identity(), "Узел 1").value();
    auto doc = top.subassemblyDocument(sub).value();
    AssemblyConfigurationTable table;
    table.columns.push_back({AssemblyColumnKind::Suppression, bar});
    table.rows.push_back({"-01", "Без планки", {"1"}});
    ASSERT_TRUE(doc.setConfigurationTable(table).ok());
    ASSERT_TRUE(top.commitSubassembly(sub, doc).ok());
    ASSERT_TRUE(top.setOccurrenceConfiguration(node, "-01", LoadOptions{}).ok());

    // A new bar added to the subassembly appears in the execution.
    auto doc2 = top.subassemblyDocument(sub).value();
    doc2.addOccurrence(partNamed(doc2, "Планка"), Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(60, 10, 10)), "Планка 2");
    ASSERT_TRUE(top.commitSubassembly(sub, doc2).ok());
    const double vPlate = 100.0 * 50.0 * 10.0, vBar = 20.0 * 10.0 * 5.0;
    EXPECT_NEAR(computeAssemblyMass(top).value().total->mass, kDensity * 1e-9 * (vPlate + vBar), 1e-9);

    // Removing the row returns the occurrence to the base execution.
    auto doc3 = top.subassemblyDocument(sub).value();
    ASSERT_TRUE(doc3.setConfigurationTable(AssemblyConfigurationTable{}).ok());
    ASSERT_TRUE(top.commitSubassembly(sub, doc3).ok());
    EXPECT_EQ(top.findOccurrence(node)->definition, sub);
    EXPECT_NEAR(computeAssemblyMass(top).value().total->mass, kDensity * 1e-9 * (vPlate + 2 * vBar), 1e-9);
}

// The format version is not lower than 12; a file with a newer version is refused.
TEST(SubassemblyEdit, FormatVersion) {
    EXPECT_GE(AssemblyDocument::kFormatVersion, 12);
    AssemblyDocument d("x");
    std::string json = d.toJson().value();
    const std::string current = "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion);
    const std::size_t at = json.find(current);
    ASSERT_NE(at, std::string::npos);
    json.replace(at, current.size(), "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion + 1));
    auto newer = AssemblyDocument::fromJson(json, {});
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
    // A file of version 10 is read and migrated.
    json.replace(json.find("\"version\": " + std::to_string(AssemblyDocument::kFormatVersion + 1)),
                 std::string("\"version\": " + std::to_string(AssemblyDocument::kFormatVersion + 1)).size(), "\"version\": 10");
    auto old = AssemblyDocument::fromJson(json, {});
    ASSERT_TRUE(old.ok()) << old.error().message;
    EXPECT_TRUE(old.value().report.migrated);
}

// A part is not a subassembly, a configuration and a nested file are edited at their own definitions.
TEST(SubassemblyEdit, RefusesWhatCannotBeEditedInPlace) {
    const Parts parts;
    AssemblyDocument top("Изделие");
    auto part = top.addPart("Плита", {parts.plate, nullptr}, steel()).value();
    EXPECT_FALSE(top.canEditSubassembly(part));
    EXPECT_FALSE(top.canEditSubassembly(top.root()));
    auto r = top.subassemblyDocument(part);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
    auto sub = top.addSubassembly("Узел").value();
    auto other = top.addSubassembly("Другой").value();
    auto doc = top.subassemblyDocument(sub).value();
    auto wrong = top.commitSubassembly(other, doc);
    ASSERT_FALSE(wrong.ok());
    EXPECT_EQ(wrong.error().code, ErrorCode::InvalidInput);
}

// Positions of the parts of a flexible subassembly are stored by the executions (format v12).
TEST(SubassemblyEdit, ConfigurationsKeepPositionsOfFlexibleParts) {
    const Parts parts;
    AssemblyDocument top("Изделие");
    auto plateDef = top.addPart("Плита", {parts.plate, nullptr}, steel()).value();
    auto barDef = top.addPart("Планка", {parts.bar, nullptr}, steel()).value();
    auto sub = top.addSubassembly("Узел").value();
    top.addOccurrence(plateDef, Transform::identity(), "Плита", sub);
    auto bar = top.addOccurrence(barDef, Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(10, 10, 10)), "Планка", sub).value();
    auto node = top.addOccurrence(sub, Transform::identity(), "Узел 1").value();
    ASSERT_TRUE(top.setOccurrenceFlexible(node, true).ok());
    // A second bar column: the execution "-01" is the same but the bar stays where it is put.
    AssemblyConfigurationTable table;
    table.columns.push_back({AssemblyColumnKind::Suppression, bar});
    table.rows.push_back({"-01", "Вторая", {"0"}});
    ASSERT_TRUE(top.setConfigurationTable(table).ok());
    const Transform home = Transform::fromAxisAngle(Vec3::UnitZ(), 0.0, Vec3(10, 10, 10));
    const Transform moved = Transform::fromAxisAngle(Vec3::UnitZ(), 0.5, Vec3(33, 21, 10));
    ASSERT_TRUE(top.setComponentPlacement({node, bar}, home).ok());

    ASSERT_TRUE(top.activateConfiguration("-01").ok());
    ASSERT_TRUE(top.setComponentPlacement({node, bar}, moved).ok());
    ASSERT_TRUE(top.activateConfiguration("").ok());
    EXPECT_NEAR((top.worldPlacement({node, bar}).value().position - home.position).norm(), 0.0, 1e-12);
    ASSERT_TRUE(top.activateConfiguration("-01").ok());
    EXPECT_NEAR((top.worldPlacement({node, bar}).value().position - moved.position).norm(), 0.0, 1e-12);

    // The positions of the other execution survive saving and loading.
    ASSERT_TRUE(top.activateConfiguration("").ok());
    auto json = top.toJson().value();
    auto back = AssemblyDocument::fromJson(json, {});
    ASSERT_TRUE(back.ok()) << back.error().message;
    AssemblyDocument d = std::move(back.value().document);
    OccurrenceId node2 = d.topLevel().front().id, bar2 = 0;
    for (const Occurrence& o : d.definition(d.topLevel().front().definition).occurrences)
        if (o.name == "Планка") bar2 = o.id;
    ASSERT_TRUE(d.activateConfiguration("-01").ok());
    EXPECT_NEAR((d.worldPlacement({node2, bar2}).value().position - moved.position).norm(), 0.0, 1e-12);
    EXPECT_EQ(d.toJson().value().size() > 0, true);
}
