// Embedded and loaded standard tables (standard_data.hpp, docs/assembly/STANDARD_DATA.md).

#include <bendcore/assembly_v2/standard_data.hpp>

#include <bendcore/kernel/json_schema.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>

namespace bendcore::embedded {
const std::vector<std::pair<std::string_view, std::string_view>>& standardTables();
std::string_view standardTablesSchema();
}  // namespace bendcore::embedded

namespace bendcore::assembly_v2::data {
namespace {

using json = nlohmann::ordered_json;

std::vector<double> numbers(const json& j, const char* key) {
    std::vector<double> out;
    if (j.contains(key))
        for (const json& v : j.at(key)) out.push_back(v.get<double>());
    return out;
}

std::vector<std::string> strings(const json& j, const char* key) {
    std::vector<std::string> out;
    if (j.contains(key))
        for (const json& v : j.at(key)) out.push_back(v.get<std::string>());
    return out;
}

std::string optionalString(const json& j, const char* key) {
    return j.contains(key) && j.at(key).is_string() ? j.at(key).get<std::string>() : std::string();
}

Verification verificationOf(const json& j) {
    return {j.at("verified").get<bool>(), optionalString(j, "verifiedBy"), optionalString(j, "verifiedAt"),
            optionalString(j, "clause")};
}

// The document has passed the schema.
StandardTable parseTable(const json& j, DataLevel level) {
    StandardTable t;
    t.tableId = j.at("tableId").get<std::string>();
    t.family = j.at("family").get<std::string>();
    t.kind = j.at("kind").get<std::string>();
    for (const json& s : j.at("standards"))
        t.standards.push_back({s.at("designation").get<std::string>(), optionalString(s, "edition")});
    t.tableVersion = j.at("tableVersion").get<int>();
    t.source = j.at("source").get<std::string>();
    t.note = optionalString(j, "note");
    t.lengths = numbers(j, "lengths");
    t.verification = verificationOf(j.at("verification"));
    t.level = level;
    for (const json& r : j.at("rows")) {
        TableRow row;
        row.designation = r.at("designation").get<std::string>();
        row.aliases = strings(r, "aliases");
        row.series = optionalString(r, "series");
        for (const auto& [k, v] : r.at("values").items()) row.values.emplace_back(k, v.get<double>());
        row.lengths = numbers(r, "lengths");
        row.strengthClasses = strings(r, "strengthClasses");
        row.finePitches = numbers(r, "finePitches");
        if (r.contains("massKg")) row.massKg = r.at("massKg").get<double>();
        row.verification = verificationOf(r.at("verification"));
        row.level = level;
        t.rows.push_back(std::move(row));
    }
    return t;
}

const std::map<std::string, std::shared_ptr<const StandardTable>>& builtIns() {
    static const auto all = [] {
        std::map<std::string, std::shared_ptr<const StandardTable>> out;
        for (const auto& [name, text] : embedded::standardTables()) {
            auto t = std::make_shared<StandardTable>(parseTable(json::parse(text), DataLevel::BuiltIn));
            out.emplace(t->tableId, std::move(t));
        }
        return out;
    }();
    return all;
}

struct Registry {
    std::mutex mutex;
    std::map<std::string, StandardTable> loaded[2];  // User, Project
    std::map<std::string, std::shared_ptr<const StandardTable>> merged;
    std::uint64_t generation = 1;
};

Registry& registry() {
    static Registry r;
    return r;
}

std::map<std::string, StandardTable>& levelMap(Registry& r, DataLevel level) {
    return r.loaded[level == DataLevel::Project ? 1 : 0];
}

void merge(StandardTable& base, const StandardTable& over) {
    for (const TableRow& row : over.rows) {
        const auto it = std::find_if(base.rows.begin(), base.rows.end(),
                                     [&](const TableRow& r) { return r.designation == row.designation; });
        if (it != base.rows.end()) *it = row;
        else base.rows.push_back(row);
    }
    if (!over.lengths.empty()) base.lengths = over.lengths;
    base.tableVersion = std::max(base.tableVersion, over.tableVersion);
    base.source = over.source;
    if (!over.note.empty()) base.note = over.note;
    base.standards = over.standards;
    // The table stays verified only while every level is.
    if (!over.verification.verified) base.verification = over.verification;
    base.level = over.level;
}

// Designations and aliases of the rows name one row each.
void checkUniqueNames(const StandardTable& t, std::vector<std::string>& errors) {
    std::set<std::string> seen;
    for (const TableRow& r : t.rows) {
        std::vector<std::string> names{r.designation};
        names.insert(names.end(), r.aliases.begin(), r.aliases.end());
        for (const std::string& n : names)
            if (!seen.insert(n).second) errors.push_back("rows: the designation \"" + n + "\" is used twice");
    }
}

bool integral(double v) { return v == std::floor(v) && v < 1e9; }

// What the models need beyond the schema, taken from the built-in table of the same id.
void checkAgainstBuiltIn(const StandardTable& t, const StandardTable& base, std::vector<std::string>& errors) {
    if (t.family != base.family) errors.push_back("family: must be \"" + base.family + "\"");
    if (t.kind != base.kind) errors.push_back("kind: must be \"" + base.kind + "\"");
    std::set<std::string> required, known;
    bool lengths = !base.rows.empty(), series = !base.rows.empty();
    if (!base.rows.empty())
        for (const auto& [k, v] : base.rows.front().values) required.insert(k);
    // A table of the V-belt power P0 (GOST 1284.3) is delivered empty: the values are entered by a
    // person, so the required values are listed here instead of being taken from the built-in rows.
    if (base.kind == "beltPower") {
        required = known = {"d1", "n", "p0"};
        series = true;
    }
    // The same for the positions of springs (GOST 13766...13776): class and grade in `series`.
    if (base.kind == "springPosition") {
        required = known = {"F3", "d", "D1", "c1", "s3"};
        series = true;
    }
    for (const TableRow& r : base.rows) {
        std::set<std::string> here;
        for (const auto& [k, v] : r.values) here.insert(k), known.insert(k);
        std::erase_if(required, [&](const std::string& k) { return !here.count(k); });
        lengths = lengths && !r.lengths.empty();
        series = series && !r.series.empty();
    }
    for (const TableRow& r : t.rows) {
        const std::string at = "rows[" + r.designation + "]";
        for (const std::string& k : required)
            if (!r.value(k)) errors.push_back(at + ": values." + k + " is required");
        for (const auto& [k, v] : r.values) {
            if (!known.count(k)) errors.push_back(at + ": unknown value \"" + k + "\"");
            const bool whole = k == "dn" || k == "pn" || k == "z" || (k == "n" && (t.family == "flange" || t.kind == "standardPart")) ||
                               (k == "d" && (t.kind == "fastener" || t.kind == "threadPitch"));
            if (whole && t.tableId.rfind("castle-nut", 0) != 0 && !integral(v))
                errors.push_back(at + ": values." + k + " must be a whole number");
        }
        if (lengths && r.lengths.empty()) errors.push_back(at + ": lengths is required");
        if (series && r.series.empty()) errors.push_back(at + ": series is required");
        if (t.kind == "beltPower" && !r.series.empty() && std::string("Z A B C D E ").find(r.series + " ") == std::string::npos)
            errors.push_back(at + ": series is the belt section Z, A, B, C, D or E");
        if (t.kind == "springPosition")
            for (const std::string& issue : springPositionIssues(r)) errors.push_back(at + ": " + issue);
        if (t.tableId == "ball-radial") {
            const int n = std::atoi(r.designation.c_str());
            if (std::to_string(n) != r.designation || n / 100 < 1 || n / 100 > 3 || r.aliases.empty())
                errors.push_back(at + ": the designation is a number of the series 1xx, 2xx or 3xx with its ISO alias");
        }
        if (t.tableId == "roller-cylindrical") {
            const std::string iso = r.aliases.empty() ? std::string() : r.aliases.front();
            const std::size_t digits = iso.find_first_of("0123456789");
            const std::string type = iso.substr(0, digits == std::string::npos ? 0 : digits);
            if ((type != "N" && type != "NU" && type != "NF" && type != "NJ" && type != "NUP") ||
                (iso[digits] != '2' && iso[digits] != '3'))
                errors.push_back(at + ": the first alias is the ISO designation N/NU/NF/NJ/NUP of series 2 or 3");
        }
        if (t.tableId == "roller-tapered") {
            const int iso = r.aliases.empty() ? 0 : std::atoi(r.aliases.front().c_str());
            if (iso / 100 != 302 && iso / 100 != 303 && iso / 100 != 322)
                errors.push_back(at + ": the first alias is the ISO designation of series 302, 303 or 322");
        }
    }
}

void appendNumber(std::uint64_t& h, const std::string& text) {
    for (const char c : text) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    h = (h ^ 0x1FU) * 1099511628211ULL;
}

}  // namespace

std::vector<std::string> springPositionIssues(const TableRow& row) {
    std::vector<std::string> out;
    const double d = row.number("d"), D1 = row.number("D1"), F3 = row.number("F3"), c1 = row.number("c1"), s3 = row.number("s3");
    if (!(D1 > d)) {
        out.push_back("values.D1 must be larger than values.d");
        return out;
    }
    const double mean = D1 - d;
    const double stiffness = kSpringShearModulus * std::pow(d, 4) / (8 * mean * mean * mean);
    char text[160];
    if (std::abs(c1 - stiffness) > kSpringPositionTolerance * stiffness) {
        std::snprintf(text, sizeof text, "values.c1 = %g differs from G d^4 / (8 D^3) = %.4g by more than %g %%", c1, stiffness,
                      kSpringPositionTolerance * 100);
        out.push_back(text);
    }
    if (std::abs(s3 - F3 / c1) > kSpringPositionTolerance * (F3 / c1)) {
        std::snprintf(text, sizeof text, "values.s3 = %g differs from F3 / c1 = %.4g by more than %g %%", s3, F3 / c1,
                      kSpringPositionTolerance * 100);
        out.push_back(text);
    }
    return out;
}

const char* toString(DataLevel level) noexcept {
    switch (level) {
        case DataLevel::User: return "user";
        case DataLevel::Project: return "project";
        default: return "builtin";
    }
}

std::optional<DataLevel> dataLevelFromString(std::string_view text) noexcept {
    for (DataLevel l : {DataLevel::BuiltIn, DataLevel::User, DataLevel::Project})
        if (text == toString(l)) return l;
    return std::nullopt;
}

std::optional<double> TableRow::value(std::string_view key) const {
    for (const auto& [k, v] : values)
        if (k == key) return v;
    return std::nullopt;
}

double TableRow::number(std::string_view key) const { return value(key).value_or(0.0); }

const TableRow* StandardTable::find(std::string_view key) const {
    for (const TableRow& r : rows)
        if (r.designation == key) return &r;
    for (const TableRow& r : rows)
        for (const std::string& a : r.aliases)
            if (a == key) return &r;
    return nullptr;
}

std::vector<std::string> tableIds() {
    std::vector<std::string> out;
    for (const auto& [id, t] : builtIns()) out.push_back(id);
    return out;
}

std::shared_ptr<const StandardTable> table(const std::string& tableId) {
    const auto base = builtIns().find(tableId);
    if (base == builtIns().end()) return nullptr;
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    if (const auto it = r.merged.find(tableId); it != r.merged.end()) return it->second;
    std::shared_ptr<const StandardTable> result = base->second;
    for (const auto& level : r.loaded) {
        const auto over = level.find(tableId);
        if (over == level.end()) continue;
        auto copy = std::make_shared<StandardTable>(*result);
        merge(*copy, over->second);
        result = std::move(copy);
    }
    r.merged.emplace(tableId, result);
    return result;
}

std::uint64_t generation() noexcept { return registry().generation; }

std::string rowDigest(const StandardTable& table, const TableRow& row) {
    std::uint64_t h = 14695981039346656037ULL;
    const auto add = [&](double v) { appendNumber(h, json(v).dump()); };
    appendNumber(h, row.designation);
    for (const auto& [k, v] : row.values) {
        appendNumber(h, k);
        add(v);
    }
    for (double v : row.lengths) add(v);
    appendNumber(h, "|");
    for (double v : table.lengths) add(v);
    appendNumber(h, row.series);
    char buf[24];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

LoadReport loadTable(DataLevel level, std::string_view text) {
    LoadReport report;
    if (level == DataLevel::BuiltIn) {
        report.errors.push_back("built-in tables are compiled into the program");
        return report;
    }
    report.errors = kernel::jsonSchemaViolations(text, tableSchema());
    if (!report.errors.empty()) return report;
    StandardTable t = parseTable(json::parse(text.begin(), text.end()), level);
    report.tableId = t.tableId;
    const auto base = builtIns().find(t.tableId);
    if (base == builtIns().end()) {
        report.errors.push_back("tableId: there is no table \"" + t.tableId + "\"");
        return report;
    }
    checkUniqueNames(t, report.errors);
    checkAgainstBuiltIn(t, *base->second, report.errors);
    if (!report.errors.empty()) return report;
    // The names stay unique in the merged table too.
    StandardTable merged = *base->second;
    Registry& r = registry();
    {
        const std::lock_guard<std::mutex> lock(r.mutex);
        for (DataLevel below : {DataLevel::User, DataLevel::Project}) {
            if (below == level) break;
            const auto it = levelMap(r, below).find(t.tableId);
            if (it != levelMap(r, below).end()) merge(merged, it->second);
        }
    }
    for (const TableRow& row : t.rows) {
        const bool present = std::any_of(merged.rows.begin(), merged.rows.end(),
                                         [&](const TableRow& x) { return x.designation == row.designation; });
        ++(present ? report.replaced : report.added);
    }
    merge(merged, t);
    checkUniqueNames(merged, report.errors);
    if (!report.errors.empty()) return report;
    const std::lock_guard<std::mutex> lock(r.mutex);
    levelMap(r, level).insert_or_assign(t.tableId, std::move(t));
    r.merged.clear();
    ++r.generation;
    report.ok = true;
    return report;
}

void clearLevel(DataLevel level) {
    if (level == DataLevel::BuiltIn) return;
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    if (levelMap(r, level).empty()) return;
    levelMap(r, level).clear();
    r.merged.clear();
    ++r.generation;
}

bool removeTable(DataLevel level, const std::string& tableId) {
    if (level == DataLevel::BuiltIn) return false;
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    if (!levelMap(r, level).erase(tableId)) return false;
    r.merged.clear();
    ++r.generation;
    return true;
}

std::vector<std::string> loadedTables(DataLevel level) {
    std::vector<std::string> out;
    if (level == DataLevel::BuiltIn) return tableIds();
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.mutex);
    for (const auto& [id, t] : levelMap(r, level)) out.push_back(id);
    return out;
}

std::string_view tableSchema() noexcept { return embedded::standardTablesSchema(); }

std::vector<std::pair<std::string_view, std::string_view>> builtInDocuments() { return embedded::standardTables(); }

}  // namespace bendcore::assembly_v2::data
