// Records of the connectors and harnesses (format v29, docs/assembly/HARNESS.md).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

template <class Record>
std::vector<Record> present(const std::vector<Record>& records, const std::vector<Occurrence>& occurrences) {
    std::vector<Record> out;
    for (const Record& r : records)
        if (std::any_of(occurrences.begin(), occurrences.end(), [&](const Occurrence& o) { return o.id == r.occurrence; }))
            out.push_back(r);
    return out;
}

template <class Record, class Id>
Result<Id> store(std::vector<Record>& records, Id& next, Record record, const std::vector<Occurrence>& occurrences) {
    if (std::none_of(occurrences.begin(), occurrences.end(), [&](const Occurrence& o) { return o.id == record.occurrence; }))
        return Error{ErrorCode::InvalidInput, "the record has no component"};
    if (record.id == 0) {
        record.id = next++;
        records.push_back(record);
        return record.id;
    }
    for (Record& r : records)
        if (r.id == record.id) {
            r = record;
            return record.id;
        }
    return Error{ErrorCode::InvalidInput, "unknown record " + std::to_string(record.id)};
}

}  // namespace

std::vector<ConnectorRecord> AssemblyDocument::connectors() const { return present(connectors_, definitions_[0].occurrences); }

Result<ConnectorId> AssemblyDocument::setConnector(ConnectorRecord record) {
    if (record.name.empty()) return Error{ErrorCode::InvalidInput, "a connector needs a name"};
    for (const ConnectorRecord& r : connectors())
        if (r.name == record.name && r.id != record.id)
            return Error{ErrorCode::InvalidInput, "the connector name '" + record.name + "' is taken"};
    return store(connectors_, nextConnector_, std::move(record), definitions_[0].occurrences);
}

std::vector<HarnessRecord> AssemblyDocument::harnesses() const { return present(harnesses_, definitions_[0].occurrences); }

Result<HarnessId> AssemblyDocument::setHarness(HarnessRecord record) {
    const auto parsed = nlohmann::json::parse(record.params, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return Error{ErrorCode::InvalidInput, "harness parameters must be a JSON object"};
    record.params = parsed.dump();
    return store(harnesses_, nextHarness_, std::move(record), definitions_[0].occurrences);
}

}  // namespace bendcore::assembly_v2
