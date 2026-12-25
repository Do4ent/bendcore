#pragma once

// Engineering generators of the assembly (plan D2a, docs/assembly/GENERATORS.md): stepped shaft,
// V-belt drive (GOST 1284), roller chain drive (GOST 13568), compression spring (GOST 13765), a
// bolted joint (after VDI 2230) and, stage D2b, toothed gear pairs: cylindrical (geometry GOST 16532,
// strength GOST 21354), orthogonal bevel (GOST 19624) and worm (GOST 19650). A generator has parameters (stored in the assembly, format v25), a
// calculation report and a model: a subassembly of parts (part documents) joined by mates. The
// methods and the tables are written from memory and require a human check.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::assembly_v2::generators {

enum class GeneratorKind { Shaft, VBelt, Chain, Spring, BoltedJoint, SpurGear, BevelGear, WormGear };

const char* toString(GeneratorKind kind) noexcept;
std::optional<GeneratorKind> kindFromString(std::string_view text) noexcept;
std::vector<GeneratorKind> allKinds();

// ---- parameters

enum class FieldType { Number, Text, Choice };

struct Field {
    std::string key;
    FieldType type = FieldType::Number;
    std::string labelRu, labelEn, unit;
    double number = 0.0;             // default of a Number field
    std::string text;                // default of a Text or Choice field
    std::vector<std::string> options;  // Choice
};

std::vector<Field> fields(GeneratorKind kind);
std::string kindTitle(GeneratorKind kind, bool russian);

// Canonical JSON object with every field of the kind; missing fields take the defaults.
// InvalidInput: not a JSON object, unknown key, wrong type, a choice outside its options.
kernel::Result<std::string> normalizeParams(GeneratorKind kind, const std::string& json);

// ---- report

struct ReportRow {
    std::string key, labelRu, labelEn, unit;
    std::optional<double> value;
    std::string text;  // used when value is empty
};
struct ReportSection {
    std::string key, titleRu, titleEn;
    std::vector<ReportRow> rows;
};
struct ReportNote {
    std::string severity;  // "warning" or "review" (needs a human)
    std::string ru, en;
};
struct Diagram {
    std::string key, titleRu, titleEn, unit;
    std::vector<double> x, y;
};
struct Report {
    std::string titleRu, titleEn;
    std::vector<ReportSection> sections;
    std::vector<ReportNote> notes;
    std::vector<Diagram> diagrams;

    const ReportRow* find(std::string_view key) const;
    double value(std::string_view key) const;  // NaN when absent
    bool hasWarnings() const;
};

std::string reportText(const Report& report, bool russian);
std::string reportCsv(const Report& report, bool russian);  // section;key;label;value;unit

// The calculation alone (no geometry). InvalidInput: parameters that cannot be calculated.
kernel::Result<Report> calculate(GeneratorKind kind, const std::string& paramsJson);

// ---- model

// Creates the subassembly of the generator (component of the root, fixed) and records the
// generator in the document. The document is unchanged on error.
kernel::Result<GeneratorId> createGenerator(AssemblyDocument& document, GeneratorKind kind,
                                            const std::string& paramsJson, const std::string& name = {});
// Recalculates and rebuilds the parts of the generator; parts keep their component ids, mates of
// the subassembly are made again. The document is unchanged on error. `notes` receives what the
// rebuild breaks without failing: a feature of the user in a generator part that built before and
// does not build now (it stays in the tree with its message).
Status updateGenerator(AssemblyDocument& document, GeneratorId id, const std::string& paramsJson,
                       std::vector<std::string>* notes = nullptr);
// Report of a stored generator.
kernel::Result<Report> generatorReport(const AssemblyDocument& document, GeneratorId id);

}  // namespace bendcore::assembly_v2::generators
