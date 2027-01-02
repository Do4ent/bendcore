// Records of the pipeline routes (format v28, docs/assembly/PIPING.md).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

std::vector<PipeRouteRecord> AssemblyDocument::pipeRoutes() const {
    std::vector<PipeRouteRecord> out;
    for (const PipeRouteRecord& r : pipeRoutes_) {
        const auto& occurrences = definitions_[0].occurrences;
        if (std::any_of(occurrences.begin(), occurrences.end(), [&](const Occurrence& o) { return o.id == r.occurrence; }))
            out.push_back(r);
    }
    return out;
}

Result<PipeRouteId> AssemblyDocument::setPipeRoute(PipeRouteRecord record) {
    const auto parsed = nlohmann::json::parse(record.params, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object())
        return Error{ErrorCode::InvalidInput, "route parameters must be a JSON object"};
    const auto& occurrences = definitions_[0].occurrences;
    if (std::none_of(occurrences.begin(), occurrences.end(), [&](const Occurrence& o) { return o.id == record.occurrence; }))
        return Error{ErrorCode::InvalidInput, "the route has no component"};
    record.params = parsed.dump();
    if (record.id == 0) {
        record.id = nextPipeRoute_++;
        pipeRoutes_.push_back(record);
        return record.id;
    }
    for (PipeRouteRecord& r : pipeRoutes_)
        if (r.id == record.id) {
            r = record;
            return record.id;
        }
    return Error{ErrorCode::InvalidInput, "unknown pipeline route " + std::to_string(record.id)};
}

}  // namespace bendcore::assembly_v2
