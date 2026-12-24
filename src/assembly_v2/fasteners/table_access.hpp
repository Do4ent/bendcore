#pragma once

// Internal: access of the fastener sources to the standard tables of standard_data.hpp.

#include <bendcore/assembly_v2/standard_data.hpp>
#include <bendcore/assembly_v2/standard_parts.hpp>

#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::assembly_v2::fasteners {

// Table id of a fastener standard ("hex-bolt-iso4014").
const char* tableOf(FastenerStandard standard) noexcept;

// Status text of a table: the entered check, else `unverified`.
inline std::string verificationText(const data::Verification& v, const std::string& unverified) {
    if (!v.verified) return unverified;
    return "сверено: " + v.verifiedBy + ", " + v.verifiedAt + ", " + v.clause;
}

// Value derived from the tables, rebuilt after a table is loaded; earlier references stay valid.
template <class Build>
const auto& cachedRows(Build build) {
    using T = decltype(build());
    static std::mutex mutex;
    static std::deque<T> history;
    static std::uint64_t seen = 0;
    const std::lock_guard<std::mutex> lock(mutex);
    if (history.empty() || seen != data::generation()) {
        seen = data::generation();
        history.push_back(build());
    }
    return history.back();
}

// Record of the table row a part is built from (kept by its definition, format v33).
inline std::optional<StandardSource> standardSource(const std::string& tableId, const std::string& designation, double length) {
    const auto table = data::table(tableId);
    const data::TableRow* row = table ? table->find(designation) : nullptr;
    if (!row) return std::nullopt;
    StandardSource s;
    s.table = tableId;
    s.designation = row->designation;
    s.length = length;
    s.tableVersion = table->tableVersion;
    s.digest = data::rowDigest(*table, *row);
    return s;
}

namespace detail {

// Row of the table of a family by designation or alias; nullptr when absent.
inline std::shared_ptr<const data::TableRow> tableRow(StandardFamily family, const std::string& key) {
    const auto table = data::table(standardFamilyInfo(family).id);
    const data::TableRow* row = table->find(key);
    return row ? std::shared_ptr<const data::TableRow>(table, row) : nullptr;
}

inline std::vector<std::string> tableKeys(StandardFamily family) {
    std::vector<std::string> out;
    for (const data::TableRow& r : data::table(standardFamilyInfo(family).id)->rows) out.push_back(r.designation);
    return out;
}

template <StandardFamily F>
std::vector<std::string> keysOf() {
    return tableKeys(F);
}

}  // namespace detail

}  // namespace bendcore::assembly_v2::fasteners
