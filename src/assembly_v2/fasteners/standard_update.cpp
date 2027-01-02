// Update of inserted standard parts after their table changed (standard_parts.hpp,
// docs/assembly/STANDARD_DATA.md).

#include <bendcore/assembly_v2/keys.hpp>

#include "table_access.hpp"

#include <algorithm>

namespace bendcore::assembly_v2::fasteners {
namespace {

using kernel::Error;
using kernel::ErrorCode;

bool outdated(const StandardSource& s) {
    const auto table = data::table(s.table);
    if (!table) return true;
    const data::TableRow* row = table->find(s.designation);
    return !row || table->tableVersion != s.tableVersion || data::rowDigest(*table, *row) != s.digest;
}

struct Rebuilt {
    PartData data;
    PartProperties properties;
};

}  // namespace

std::optional<FastenerSpec> fastenerSpecOf(const StandardSource& s) {
    const auto table = data::table(s.table);
    const data::TableRow* row = table ? table->find(s.designation) : nullptr;
    if (!row) return std::nullopt;
    for (FastenerStandard standard : allStandards()) {
        if (s.table != tableOf(standard)) continue;
        FastenerSpec spec;
        spec.standard = standard;
        spec.size = static_cast<int>(row->number("d"));
        spec.length = s.length;
        spec.pitch = s.pitch;
        spec.strengthClass = s.strengthClass;
        return spec;
    }
    return std::nullopt;
}

namespace {

kernel::Result<Rebuilt> rebuild(const StandardSource& s) {
    const auto table = data::table(s.table);
    if (!table || !table->find(s.designation))
        return Error{ErrorCode::Unsupported, "the row " + s.designation + " is not in the table " + s.table};
    for (FastenerStandard standard : allStandards()) {
        if (s.table != tableOf(standard)) continue;
        FastenerSpec spec;
        spec.standard = standard;
        spec.size = static_cast<int>(table->find(s.designation)->number("d"));
        spec.length = s.length;
        spec.pitch = s.pitch;
        spec.strengthClass = s.strengthClass;
        auto f = makeFastener(spec);
        if (!f) return f.error();
        return Rebuilt{toPartData(f.value()), toPartProperties(f.value())};
    }
    if (s.table == "key-parallel-gost23360") {
        const data::TableRow& row = *table->find(s.designation);
        KeySpec spec;
        spec.execution = static_cast<KeyExecution>(s.execution);
        spec.b = row.number("b");
        spec.h = row.number("h");
        spec.l = s.length;
        if (s.chamfer > 0.0) spec.chamfer = std::clamp(s.chamfer, row.number("sMin"), row.number("sMax"));
        auto key = makeKey(spec);
        if (!key) return key.error();
        return Rebuilt{toPartData(key.value()), toPartProperties(key.value())};
    }
    const auto family = standardFamilyFromId(s.table);
    if (!family) return Error{ErrorCode::Unsupported, "no models for the table " + s.table};
    std::optional<double> length;
    if (!standardLengths(*family, s.designation).empty()) length = s.length;
    auto part = makeStandardPart(*family, s.designation, length);
    if (!part) return part.error();
    return Rebuilt{toPartData(part.value()), toPartProperties(part.value())};
}

}  // namespace

std::vector<DefinitionId> outdatedStandardParts(const AssemblyDocument& document) {
    std::vector<DefinitionId> out;
    for (const Definition& d : document.definitions())
        if (!d.removed && !d.external && d.kind == DefinitionKind::Part && d.standard && outdated(*d.standard)) out.push_back(d.id);
    return out;
}

kernel::Result<StandardUpdateReport> updateStandardParts(AssemblyDocument& document) {
    StandardUpdateReport report;
    AssemblyDocument work = document;
    for (DefinitionId id : outdatedStandardParts(work)) {
        const std::string name = work.definitionInfo(id).name;
        auto made = rebuild(*work.definitionInfo(id).standard);
        if (!made) {
            report.failed.push_back(name + ": " + made.error().message);
            continue;
        }
        PartProperties properties = work.definitionInfo(id).properties;
        const bool generatedName = properties.name == name;
        auto replaced = work.replacePartGeometry(id, made.value().data);
        if (!replaced) return replaced.error();
        if (generatedName) {
            properties.name = made.value().properties.name;
            if (auto st = work.setProperties(id, properties); !st) return st.error();
        }
        for (const auto& [mate, reason] : replaced.value().broken) report.brokenMates.push_back(mate);
        report.updated.push_back(id);
    }
    if (!report.updated.empty()) document = std::move(work);
    return report;
}

}  // namespace bendcore::assembly_v2::fasteners
