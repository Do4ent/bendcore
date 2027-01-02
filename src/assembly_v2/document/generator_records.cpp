// Records of the engineering generators (format v25, docs/assembly/GENERATORS.md).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

std::vector<GeneratorRecord> AssemblyDocument::generators() const {
    std::vector<GeneratorRecord> out;
    for (const GeneratorRecord& g : generators_) {
        const auto& occurrences = definitions_[0].occurrences;
        if (std::any_of(occurrences.begin(), occurrences.end(), [&](const Occurrence& o) { return o.id == g.occurrence; }))
            out.push_back(g);
    }
    return out;
}

Result<GeneratorId> AssemblyDocument::setGenerator(GeneratorRecord record) {
    const auto parsed = nlohmann::json::parse(record.params, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return Error{ErrorCode::InvalidInput, "generator parameters must be a JSON object"};
    const auto& occurrences = definitions_[0].occurrences;
    if (std::none_of(occurrences.begin(), occurrences.end(), [&](const Occurrence& o) { return o.id == record.occurrence; }))
        return Error{ErrorCode::InvalidInput, "the generator has no component"};
    record.params = parsed.dump();
    if (!record.owned.empty()) {
        const auto owned = nlohmann::json::parse(record.owned, nullptr, false);
        if (owned.is_discarded() || !owned.is_object()) return Error{ErrorCode::InvalidInput, "generator parameters must be a JSON object"};
        record.owned = owned.dump();
    }
    if (record.id == 0) {
        record.id = nextGenerator_++;
        generators_.push_back(record);
        return record.id;
    }
    for (GeneratorRecord& g : generators_)
        if (g.id == record.id) {
            g = record;
            return record.id;
        }
    return Error{ErrorCode::InvalidInput, "unknown generator " + std::to_string(record.id)};
}

}  // namespace bendcore::assembly_v2
