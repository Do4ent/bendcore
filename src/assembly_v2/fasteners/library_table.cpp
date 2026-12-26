// Size tables of the user library (include/bendcore/assembly_v2/library_table.hpp).

#include <bendcore/assembly_v2/library_table.hpp>

#include <bendcore/modeling/configuration_table.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <charconv>
#include <set>

namespace bendcore::assembly_v2::library {

using kernel::Error;
using kernel::ErrorCode;
using nlohmann::json;

namespace {

template <class T>
kernel::Result<T> invalid(std::string message) {
    return kernel::Result<T>::failure(ErrorCode::InvalidInput, "library table: " + std::move(message));
}

// Shortest decimal text (no exponent) of a number that reads back as the same double.
std::string numberText(double v) {
    char text[400];
    const auto end = std::to_chars(text, text + sizeof text, v, std::chars_format::fixed);
    return std::string(text, end.ptr);
}

}  // namespace

kernel::Result<Table> parseTable(std::string_view text) {
    const json doc = json::parse(text.begin(), text.end(), nullptr, false);
    if (doc.is_discarded()) return kernel::Result<Table>::failure(ErrorCode::ParseError, "library table: not a JSON document");
    if (!doc.is_object()) return invalid<Table>("the document must be an object");
    const auto field = [&](const json& from, const char* key) -> const json* {
        const auto it = from.find(key);
        return it == from.end() ? nullptr : &*it;
    };
    const json* format = field(doc, "format");
    if (!format || !format->is_string() || format->get<std::string>() != kTableFormat)
        return invalid<Table>(std::string("format must be \"") + kTableFormat + "\"");
    const json* version = field(doc, "formatVersion");
    if (!version || !version->is_number_integer() || version->get<int>() != 1) return invalid<Table>("formatVersion must be 1");
    const json* id = field(doc, "tableId");
    if (!id || !id->is_string() || id->get<std::string>().empty()) return invalid<Table>("tableId must be a non-empty string");
    const json* rows = field(doc, "rows");
    if (!rows || !rows->is_array() || rows->empty()) return invalid<Table>("rows must be a non-empty array");
    for (const auto& [key, value] : doc.items())
        if (key != "$schema" && key != "format" && key != "formatVersion" && key != "tableId" && key != "note" && key != "rows")
            return invalid<Table>("unknown field \"" + key + "\"");
    Table out;
    out.tableId = id->get<std::string>();
    std::set<std::string> designations;
    for (const json& r : *rows) {
        if (!r.is_object()) return invalid<Table>("every row must be an object");
        const json* designation = field(r, "designation");
        if (!designation || !designation->is_string() || designation->get<std::string>().empty())
            return invalid<Table>("every row needs a non-empty designation");
        TableRow row;
        row.designation = designation->get<std::string>();
        const std::string at = "row \"" + row.designation + "\": ";
        if (!designations.insert(row.designation).second) return invalid<Table>(at + "the designation is used twice");
        for (const auto& [key, value] : r.items())
            if (key != "designation" && key != "name" && key != "values" && key != "verification")
                return invalid<Table>(at + "unknown field \"" + key + "\"");
        if (const json* name = field(r, "name")) {
            if (!name->is_string()) return invalid<Table>(at + "name must be a string");
            row.name = name->get<std::string>();
        }
        const json* values = field(r, "values");
        if (!values || !values->is_object() || values->empty()) return invalid<Table>(at + "values must be a non-empty object");
        for (const auto& [key, value] : values->items()) {
            if (key.empty() || !value.is_number() || !std::isfinite(value.get<double>()))
                return invalid<Table>(at + "values." + key + " must be a finite number");
            row.values.emplace_back(key, value.get<double>());
        }
        const json* verification = field(r, "verification");
        if (!verification || !verification->is_object()) return invalid<Table>(at + "verification is required");
        const json* verified = field(*verification, "verified");
        if (!verified || !verified->is_boolean()) return invalid<Table>(at + "verification.verified must be a boolean");
        for (const char* key : {"verifiedBy", "verifiedAt", "clause"}) {
            const json* v = field(*verification, key);
            if (!v || !(v->is_null() || (v->is_string() && !v->get<std::string>().empty())))
                return invalid<Table>(at + "verification." + key + " must be null or a non-empty string");
            if (verified->get<bool>() && !v->is_string()) return invalid<Table>(at + "a verified row needs verification." + key);
        }
        row.verified = verified->get<bool>();
        out.rows.push_back(std::move(row));
    }
    return out;
}

kernel::Result<std::string> applyTable(std::string_view partJson, std::string_view tableJson, const std::string& source) {
    using R = kernel::Result<std::string>;
    auto parsed = parseTable(tableJson);
    if (!parsed) return parsed.error();
    const Table& table = parsed.value();
    if (table.tableId != source)
        return R::failure(ErrorCode::InvalidInput,
                          "library table: tableId \"" + table.tableId + "\" is not the source \"" + source + "\" of the part");
    auto document = modeling::PartDocument::fromJson(std::string(partJson), modeling::partRegistry());
    if (!document) return document.error();
    modeling::PartDocument& part = document.value();
    std::set<std::string> variables;
    for (const auto& [name, expression] : part.variables()) variables.insert(name);
    modeling::ConfigurationTable sizes;
    std::vector<std::string> columns;
    for (const TableRow& row : table.rows)
        for (const auto& [key, value] : row.values) {
            if (!variables.count(key))
                return R::failure(ErrorCode::InvalidInput,
                                  "library table: row \"" + row.designation + "\": \"" + key + "\" is not a variable of the part");
            if (std::find(columns.begin(), columns.end(), key) == columns.end()) columns.push_back(key);
        }
    for (const std::string& key : columns) sizes.columns.push_back({modeling::ConfigurationColumnKind::Variable, key});
    for (const TableRow& row : table.rows) {
        modeling::Configuration c;
        c.designation = row.designation;
        c.name = row.name.empty() ? row.designation : row.name;
        for (const std::string& key : columns) {
            const auto it = std::find_if(row.values.begin(), row.values.end(), [&](const auto& kv) { return kv.first == key; });
            c.cells.push_back(it == row.values.end() ? std::string() : numberText(it->second));
        }
        sizes.rows.push_back(std::move(c));
    }
    if (auto set = part.setConfigurationTable(std::move(sizes)); !set) return set.error();
    for (const modeling::ConfigurationCheck& check : part.checkConfigurations())
        if (!check.ok)
            return R::failure(ErrorCode::InvalidInput, "library table: size \"" + check.designation + "\" does not rebuild: " +
                                                           (check.problems.empty() ? std::string("no body") : check.problems.front()));
    part.rebuild();
    return part.toJson();
}

}  // namespace bendcore::assembly_v2::library
