#include <bendcore/kernel/json_schema.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <map>
#include <regex>
#include <set>

namespace bendcore::kernel {
namespace {

using nlohmann::json;

const std::set<std::string>& knownKeywords() {
    static const std::set<std::string> k{"$schema", "$id", "$defs", "$ref", "title", "description", "x-uniqueKeys",
                                         "type", "properties", "required", "additionalProperties", "items", "enum",
                                         "const", "minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum",
                                         "minLength", "minItems", "minProperties", "uniqueItems", "pattern", "if", "then"};
    return k;
}

bool hasType(const json& v, const std::string& type) {
    if (type == "object") return v.is_object();
    if (type == "array") return v.is_array();
    if (type == "string") return v.is_string();
    if (type == "boolean") return v.is_boolean();
    if (type == "null") return v.is_null();
    if (type == "integer") return v.is_number_integer();
    return type == "number" && v.is_number() && std::isfinite(v.get<double>());
}

std::size_t codePoints(const std::string& s) {
    std::size_t n = 0;
    for (const char c : s)
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
    return n;
}

struct Checker {
    const json& root;
    std::map<std::string, std::regex> patterns;

    void check(const json& value, const json& schema, const std::string& path, std::vector<std::string>& out) {
        for (const auto& [keyword, unused] : schema.items())
            if (!knownKeywords().count(keyword)) {
                out.push_back(path + ": schema keyword not supported: " + keyword);
                return;
            }
        if (schema.contains("$ref")) {
            const std::string ref = schema.at("$ref").get<std::string>();
            const json::json_pointer pointer(ref.substr(1));
            check(value, root.at(pointer), path, out);
        }
        if (schema.contains("type")) {
            const json& type = schema.at("type");
            bool any = false;
            std::string names;
            for (const json& t : type.is_array() ? type : json::array({type})) {
                any = any || hasType(value, t.get<std::string>());
                names += (names.empty() ? "" : "/") + t.get<std::string>();
            }
            if (!any) {
                out.push_back(path + ": expected " + names);
                return;
            }
        }
        if (schema.contains("const") && value != schema.at("const"))
            out.push_back(path + ": must be " + schema.at("const").dump());
        if (schema.contains("enum")) {
            bool found = false;
            for (const json& e : schema.at("enum")) found = found || e == value;
            if (!found) out.push_back(path + ": " + value.dump() + " is not one of " + schema.at("enum").dump());
        }
        if (value.is_number()) checkRange(value.get<double>(), schema, path, out);
        if (value.is_string()) checkString(value.get<std::string>(), schema, path, out);
        if (value.is_array()) checkArray(value, schema, path, out);
        if (value.is_object()) checkObject(value, schema, path, out);
        if (schema.contains("if")) {
            std::vector<std::string> condition;
            check(value, schema.at("if"), path, condition);
            if (condition.empty() && schema.contains("then")) check(value, schema.at("then"), path, out);
        }
    }

    static void checkRange(double v, const json& schema, const std::string& path, std::vector<std::string>& out) {
        const auto violates = [&](const char* key, auto bad) {
            if (schema.contains(key) && bad(schema.at(key).get<double>()))
                out.push_back(path + ": violates " + key + " " + schema.at(key).dump());
        };
        violates("minimum", [v](double b) { return v < b; });
        violates("maximum", [v](double b) { return v > b; });
        violates("exclusiveMinimum", [v](double b) { return v <= b; });
        violates("exclusiveMaximum", [v](double b) { return v >= b; });
    }

    void checkString(const std::string& v, const json& schema, const std::string& path, std::vector<std::string>& out) {
        if (schema.contains("minLength") && codePoints(v) < schema.at("minLength").get<std::size_t>())
            out.push_back(path + ": string too short");
        if (schema.contains("pattern")) {
            const std::string p = schema.at("pattern").get<std::string>();
            auto it = patterns.find(p);
            if (it == patterns.end()) it = patterns.emplace(p, std::regex(p)).first;
            if (!std::regex_search(v, it->second)) out.push_back(path + ": \"" + v + "\" does not match " + p);
        }
    }

    void checkArray(const json& v, const json& schema, const std::string& path, std::vector<std::string>& out) {
        if (schema.contains("minItems") && v.size() < schema.at("minItems").get<std::size_t>())
            out.push_back(path + ": too few items");
        if (schema.value("uniqueItems", false)) {
            std::set<std::string> seen;
            for (const json& item : v)
                if (!seen.insert(item.dump()).second) {
                    out.push_back(path + ": items are not unique");
                    break;
                }
        }
        if (schema.contains("items"))
            for (std::size_t i = 0; i < v.size(); ++i)
                check(v[i], schema.at("items"), path + "[" + std::to_string(i) + "]", out);
        if (schema.contains("x-uniqueKeys")) {
            std::set<std::string> seen;
            for (const json& item : v) {
                if (!item.is_object()) continue;
                for (const json& key : schema.at("x-uniqueKeys")) {
                    const auto found = item.find(key.get<std::string>());
                    if (found == item.end()) continue;
                    for (const json& x : found->is_array() ? *found : json::array({*found})) {
                        const std::string text = x.is_string() ? x.get<std::string>() : x.dump();
                        if (!seen.insert(text).second) out.push_back(path + ": duplicate " + text);
                    }
                }
            }
        }
    }

    void checkObject(const json& v, const json& schema, const std::string& path, std::vector<std::string>& out) {
        if (schema.contains("minProperties") && v.size() < schema.at("minProperties").get<std::size_t>())
            out.push_back(path + ": too few properties");
        for (const json& key : schema.value("required", json::array()))
            if (!v.contains(key.get<std::string>())) out.push_back(path + ": missing '" + key.get<std::string>() + "'");
        const json properties = schema.value("properties", json::object());
        const json additional = schema.value("additionalProperties", json(true));
        for (const auto& [key, item] : v.items()) {
            if (properties.contains(key)) check(item, properties.at(key), path + "." + key, out);
            else if (additional == json(false)) out.push_back(path + ": unknown property '" + key + "'");
            else if (additional.is_object()) check(item, additional, path + "." + key, out);
        }
    }
};

}  // namespace

std::vector<std::string> jsonSchemaViolations(std::string_view document, std::string_view schema) {
    const json value = json::parse(document.begin(), document.end(), nullptr, false);
    if (value.is_discarded()) return {"$: not a JSON document"};
    const json rules = json::parse(schema.begin(), schema.end(), nullptr, false);
    if (rules.is_discarded()) return {"$: the schema is not a JSON document"};
    std::vector<std::string> out;
    Checker checker{rules, {}};
    checker.check(value, rules, "$", out);
    return out;
}

}  // namespace bendcore::kernel
