// Таблица исполнений сборки: проверка, подстановка значений столбцов, активация с решением,
// синхронизация с правками документа, CSV через код таблицы параметров детали
// (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 8.2).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <bendcore/modeling/configuration_table.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr const char* kAsSaved = "#";  // ячейка исполнения: компонент как сохранён

Status ok() { return std::monostate{}; }
Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

// Число без потерь и без лишних цифр: %.15g, если оно читается обратно точно, иначе %.17g.
std::string formatNumber(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.15g", v);
    if (std::strtod(buf, nullptr) != v) std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

// Число ячейки значения сопряжения: десятичная точка или запятая, весь текст — число.
std::optional<double> parseNumber(std::string text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.erase(0, 1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
    if (text.empty()) return std::nullopt;
    if (text.find('.') == std::string::npos) std::replace(text.begin(), text.end(), ',', '.');
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(v)) return std::nullopt;
    return v;
}

bool sameNumber(double a, double b) { return std::abs(a - b) <= 1e-12 * std::max(1.0, std::abs(b)); }

std::string formatClean(double v) { return formatNumber(v == 0.0 ? 0.0 : v); }

// Placement cell «x y z rx ry rz» (mm, degrees; R = Rz·Ry·Rx).
std::string formatPlacement(const Transform& t) {
    const Mat3 m = t.rotation.normalized().toRotationMatrix();
    double a = 0.0;
    double b = 0.0;
    double c = 0.0;
    const double s = std::clamp(-m(2, 0), -1.0, 1.0);
    b = std::asin(s);
    if (std::abs(s) < 1.0 - 1e-12) {
        a = std::atan2(m(2, 1), m(2, 2));
        c = std::atan2(m(1, 0), m(0, 0));
    } else {
        c = std::atan2(-m(0, 1), m(1, 1));
    }
    const double k = 180.0 / kPi;
    return formatClean(t.position.x()) + " " + formatClean(t.position.y()) + " " + formatClean(t.position.z()) + " " +
           formatClean(a * k) + " " + formatClean(b * k) + " " + formatClean(c * k);
}

std::optional<Transform> parsePlacement(const std::string& text) {
    std::vector<double> v;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        std::size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\t') ++j;
        if (j > i) {
            const auto n = parseNumber(text.substr(i, j - i));
            if (!n) return std::nullopt;
            v.push_back(*n);
        }
        i = j;
    }
    if (v.size() != 6) return std::nullopt;
    const double k = kPi / 180.0;
    Transform t;
    t.position = Vec3(v[0], v[1], v[2]);
    t.rotation = Eigen::AngleAxisd(v[5] * k, Vec3::UnitZ()) * Eigen::AngleAxisd(v[4] * k, Vec3::UnitY()) *
                 Eigen::AngleAxisd(v[3] * k, Vec3::UnitX());
    t.rotation.normalize();
    return t;
}

bool samePlacement(const Transform& a, const Transform& b) {
    return (a.position - b.position).norm() <= 1e-9 * std::max(1.0, b.position.norm()) &&
           a.rotation.normalized().angularDistance(b.rotation.normalized()) <= 1e-9;
}

// Colour cell: «RRGGBB» / «#RRGGBB»; «none» — no colour of the occurrence.
std::string formatColor(const std::optional<kernel::AssemblyColor>& c) {
    if (!c) return "none";
    char buf[16];
    const auto byte = [](double x) { return static_cast<int>(std::lround(std::clamp(x, 0.0, 1.0) * 255.0)); };
    std::snprintf(buf, sizeof buf, "#%02X%02X%02X", byte(c->r), byte(c->g), byte(c->b));
    return buf;
}

// Result: nullopt — invalid text; value nullopt inside — «none».
std::optional<std::optional<std::array<int, 3>>> parseColor(std::string text) {
    while (!text.empty() && text.front() == ' ') text.erase(0, 1);
    while (!text.empty() && text.back() == ' ') text.pop_back();
    if (text == "none" || text == "None" || text == "-") return std::optional<std::array<int, 3>>{};
    if (!text.empty() && text.front() == '#') text.erase(0, 1);
    if (text.size() != 6) return std::nullopt;
    std::array<int, 3> rgb{};
    for (int k = 0; k < 3; ++k) {
        int v = 0;
        for (int d = 0; d < 2; ++d) {
            const char ch = text[static_cast<std::size_t>(2 * k + d)];
            int x;
            if (ch >= '0' && ch <= '9') x = ch - '0';
            else if (ch >= 'a' && ch <= 'f') x = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F') x = ch - 'A' + 10;
            else return std::nullopt;
            v = v * 16 + x;
        }
        rgb[static_cast<std::size_t>(k)] = v;
    }
    return std::optional<std::array<int, 3>>(rgb);
}

// Pattern count cell: «n» or «nxm» (also «n×m»).
bool parseCounts(std::string text, int& n, int& m) {
    for (std::size_t p; (p = text.find("\xC3\x97")) != std::string::npos;) text.replace(p, 2, "x");
    for (char& ch : text)
        if (ch == 'X') ch = 'x';
    text.erase(std::remove(text.begin(), text.end(), ' '), text.end());
    const std::size_t x = text.find('x');
    const std::string a = text.substr(0, x);
    const std::string b = x == std::string::npos ? std::string() : text.substr(x + 1);
    const auto digits = [](const std::string& t) {
        return !t.empty() && t.size() <= 6 && std::all_of(t.begin(), t.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
    };
    if (!digits(a) || (x != std::string::npos && !digits(b))) return false;
    n = std::atoi(a.c_str());
    m = x == std::string::npos ? 0 : std::atoi(b.c_str());
    return n >= 1 && (x == std::string::npos || m >= 1);
}

}  // namespace

// ---------------------------------------------------------------- таблица

const char* toString(AssemblyColumnKind kind) noexcept {
    switch (kind) {
        case AssemblyColumnKind::Suppression: return "suppression";
        case AssemblyColumnKind::Configuration: return "configuration";
        case AssemblyColumnKind::MateValue: return "mateValue";
        case AssemblyColumnKind::Fixed: return "fixed";
        case AssemblyColumnKind::Placement: return "placement";
        case AssemblyColumnKind::Color: return "color";
        case AssemblyColumnKind::PatternCount: return "patternCount";
        case AssemblyColumnKind::FeatureSuppression: return "featureSuppression";
        case AssemblyColumnKind::FeatureParameter: return "featureParameter";
    }
    return "suppression";
}

std::optional<AssemblyColumnKind> assemblyColumnKindFromString(std::string_view text) noexcept {
    for (auto k : {AssemblyColumnKind::Suppression, AssemblyColumnKind::Configuration, AssemblyColumnKind::MateValue,
                   AssemblyColumnKind::Fixed, AssemblyColumnKind::Placement, AssemblyColumnKind::Color,
                   AssemblyColumnKind::PatternCount, AssemblyColumnKind::FeatureSuppression,
                   AssemblyColumnKind::FeatureParameter})
        if (text == toString(k)) return k;
    return std::nullopt;
}

std::optional<std::size_t> AssemblyConfigurationTable::rowOf(std::string_view designation) const {
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i].designation == designation) return i;
    return std::nullopt;
}

std::optional<std::size_t> AssemblyConfigurationTable::columnOf(const AssemblyConfigurationColumn& column) const {
    for (std::size_t i = 0; i < columns.size(); ++i)
        if (columns[i] == column) return i;
    return std::nullopt;
}

std::string fullDesignation(const AssemblyConfigurationTable& table, std::size_t row, const std::string& rootDesignation) {
    if (row >= table.rows.size()) return {};
    const std::string& d = table.rows[row].designation;
    if (d.empty() || d.front() != '-') return d;
    const std::string& first = table.rows.front().designation;
    if (row > 0 && !first.empty() && first.front() != '-') return first + d;
    return rootDesignation.empty() ? d : rootDesignation + d;
}

// ---------------------------------------------------------------- значения столбцов

Result<std::string> AssemblyDocument::columnValue(const AssemblyConfigurationColumn& c) const {
    switch (c.kind) {
        case AssemblyColumnKind::Suppression: {
            const Occurrence* o = findOccurrence(c.target);
            if (!o) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(c.target)};
            return std::string(o->suppressed ? "1" : "0");
        }
        case AssemblyColumnKind::Configuration: {
            const Occurrence* o = findOccurrence(c.target);
            if (!o) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(c.target)};
            const Definition& d = definitions_[o->definition];
            if (d.source.empty())
                return Error{ErrorCode::InvalidInput, "occurrence '" + o->name + "' has no source document"};
            const std::string cfg = splitConfigurationSource(d.source).second;
            return cfg.empty() ? std::string(kAsSaved) : cfg;
        }
        case AssemblyColumnKind::MateValue: {
            const DocumentMate* m = findMate(c.target);
            if (!m) return Error{ErrorCode::InvalidInput, "unknown mate " + std::to_string(c.target)};
            const double v = m->spec.type == MateType::Angle ? m->spec.value * 180.0 / kPi : m->spec.value;
            return formatNumber(v);
        }
        case AssemblyColumnKind::Fixed: {
            const Occurrence* o = findOccurrence(c.target);
            if (!o) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(c.target)};
            return std::string(o->fixed ? "1" : "0");
        }
        case AssemblyColumnKind::Placement: {
            const Occurrence* o = findOccurrence(c.target);
            if (!o) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(c.target)};
            return formatPlacement(o->placement);
        }
        case AssemblyColumnKind::Color: {
            const Occurrence* o = findOccurrence(c.target);
            if (!o) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(c.target)};
            return formatColor(o->color);
        }
        case AssemblyColumnKind::PatternCount: {
            for (const ComponentPattern& p : patterns_) {
                if (p.id != c.target) continue;
                if (const auto* l = std::get_if<LinearPatternSpec>(&p.spec))
                    return l->count2 > 1 ? std::to_string(l->count) + "x" + std::to_string(l->count2) : std::to_string(l->count);
                if (const auto* ci = std::get_if<CircularPatternSpec>(&p.spec)) return std::to_string(ci->count);
                if (const auto* cu = std::get_if<CurvePatternSpec>(&p.spec)) return std::to_string(cu->count);
                if (const auto* ch = std::get_if<ChainPatternSpec>(&p.spec)) return std::to_string(ch->count);
                return Error{ErrorCode::InvalidInput, "pattern " + std::to_string(c.target) + " (" + toString(p.kind) +
                                                          ") has no instance count"};
            }
            return Error{ErrorCode::InvalidInput, "unknown pattern " + std::to_string(c.target)};
        }
        case AssemblyColumnKind::FeatureSuppression:
        case AssemblyColumnKind::FeatureParameter: {
            const std::string id = assemblyFeatureId(c.target);
            for (const AssemblyFeature& f : features_) {
                if (f.id != id) continue;
                if (c.kind == AssemblyColumnKind::FeatureSuppression) return std::string(f.suppressed ? "1" : "0");
                AssemblyFeature copy = f;
                const double* v = assemblyFeatureParameter(copy, c.parameter);
                if (!v) return Error{ErrorCode::InvalidInput, "assembly feature " + id + " has no parameter '" + c.parameter + "'"};
                return formatClean(*v);
            }
            return Error{ErrorCode::InvalidInput, "no assembly feature " + id};
        }
    }
    return Error{ErrorCode::InvalidInput, "unknown column kind"};
}

Status AssemblyDocument::checkConfigurationTable(const AssemblyConfigurationTable& t) const {
    for (std::size_t k = 0; k < t.columns.size(); ++k) {
        const AssemblyConfigurationColumn& c = t.columns[k];
        const std::string col = std::to_string(k + 1);
        for (std::size_t j = 0; j < k; ++j)
            if (t.columns[j] == c) return fail(ErrorCode::InvalidInput, "repeated column '" + configurationColumnTitle(*this, c) + "'");
        if (c.kind == AssemblyColumnKind::PatternCount || c.kind == AssemblyColumnKind::FeatureSuppression ||
            c.kind == AssemblyColumnKind::FeatureParameter) {
            if (auto v = columnValue(c); !v) return fail(ErrorCode::InvalidInput, "column " + col + ": " + v.error().message);
            continue;
        }
        if (c.kind == AssemblyColumnKind::MateValue) {
            const DocumentMate* m = findMate(c.target);
            if (!m) return fail(ErrorCode::InvalidInput, "column " + col + ": unknown mate " + std::to_string(c.target));
            if (m->spec.type != MateType::Distance && m->spec.type != MateType::Angle && m->spec.type != MateType::Gear)
                return fail(ErrorCode::InvalidInput, "column " + col + ": mate " + std::to_string(c.target) + " (" +
                                                         toString(m->spec.type) + ") has no value");
            continue;
        }
        const Occurrence* o = findOccurrence(c.target);
        if (!o) return fail(ErrorCode::InvalidInput, "column " + col + ": unknown occurrence " + std::to_string(c.target));
        if (auto e = checkEditable(c.target); !e) return fail(ErrorCode::InvalidInput, "column " + col + ": " + e.error().message);
        // Экземпляры массива создаются и удаляются массивом (число отверстий зависит от
        // исполнения детали): они следуют за исходным компонентом.
        if (o->pattern)
            return fail(ErrorCode::InvalidInput, "column " + col + ": occurrence '" + o->name +
                                                     "' is a pattern instance; it follows the pattern seed");
        if (c.kind == AssemblyColumnKind::Fixed || c.kind == AssemblyColumnKind::Placement) {
            if (parentOf(c.target) != std::optional<DefinitionId>(root()))
                return fail(ErrorCode::InvalidInput, "column " + col + ": occurrence '" + o->name + "' is not a top-level occurrence");
        }
        if (c.kind == AssemblyColumnKind::Configuration) {
            const Definition& d = definitions_[o->definition];
            if (d.source.empty() || (d.kind == DefinitionKind::Assembly && d.external))
                return fail(ErrorCode::InvalidInput, "column " + col + ": occurrence '" + o->name +
                                                         "' has no source document: configurations need one");
        }
    }
    std::set<std::string> seen;
    for (const AssemblyConfiguration& r : t.rows) {
        const std::size_t number = static_cast<std::size_t>(&r - t.rows.data()) + 1;
        if (r.designation.empty())
            return fail(ErrorCode::InvalidInput, "configuration " + std::to_string(number) + " has no designation");
        if (!seen.insert(r.designation).second)
            return fail(ErrorCode::InvalidInput, "repeated designation '" + r.designation + "'");
        if (r.cells.size() != t.columns.size())
            return fail(ErrorCode::InvalidInput, "configuration '" + r.designation + "' has " +
                                                     std::to_string(r.cells.size()) + " cells, the table has " +
                                                     std::to_string(t.columns.size()) + " columns");
        for (std::size_t k = 0; k < r.cells.size(); ++k) {
            const std::string& cell = r.cells[k];
            if (cell.empty()) continue;
            const AssemblyConfigurationColumn& c = t.columns[k];
            const std::string title = configurationColumnTitle(*this, c);
            if ((c.kind == AssemblyColumnKind::Suppression || c.kind == AssemblyColumnKind::FeatureSuppression) &&
                !modeling::parseSuppressionCell(cell))
                return fail(ErrorCode::InvalidInput, "configuration '" + r.designation + "', column '" + title + "': invalid value '" + cell + "' (expected 1 or 0)");
            const auto bad = [&](const std::string& what) {
                return fail(ErrorCode::InvalidInput, "configuration '" + r.designation + "', column '" + title + "': invalid value '" + cell + "': " + what);
            };
            if (c.kind == AssemblyColumnKind::Fixed && !modeling::parseSuppressionCell(cell)) return bad("expected 1 or 0");
            if (c.kind == AssemblyColumnKind::Placement && !parsePlacement(cell)) return bad("expected 'x y z rx ry rz'");
            if (c.kind == AssemblyColumnKind::Color && !parseColor(cell)) return bad("expected RRGGBB or none");
            if (c.kind == AssemblyColumnKind::PatternCount) {
                int n = 0;
                int m = 0;
                if (!parseCounts(cell, n, m)) return bad("expected n or nxm");
                const auto base = columnValue(c);
                if (m > 0 && base && base.value().find('x') == std::string::npos) {
                    for (const ComponentPattern& p : patterns_)
                        if (p.id == c.target && p.kind != PatternKind::Linear) return bad("only a linear pattern has two counts");
                }
            }
            if (c.kind == AssemblyColumnKind::FeatureParameter) {
                const auto v = parseNumber(cell);
                if (!v) return bad("expected a number");
                if (c.parameter == "depth" ? *v < 0.0 : c.parameter != "u" && c.parameter != "v" && !(*v > 0.0))
                    return bad(c.parameter == "depth" ? "expected a number >= 0" : "expected a positive number");
            }
            if (c.kind == AssemblyColumnKind::MateValue) {
                const auto v = parseNumber(cell);
                if (!v) return fail(ErrorCode::InvalidInput, "configuration '" + r.designation + "', column '" + title + "': invalid value '" + cell + "': expected a number");
                const DocumentMate* m = findMate(c.target);
                if (m->spec.type == MateType::Gear && !(*v > 0.0))
                    return fail(ErrorCode::InvalidInput, "configuration '" + r.designation + "', column '" + title + "': invalid value '" + cell + "': a gear ratio must be positive");
            }
        }
    }
    if (!t.active.empty() && !t.rowOf(t.active))
        return fail(ErrorCode::InvalidInput, "no configuration '" + t.active + "'");
    return ok();
}

Status AssemblyDocument::writeColumnValue(const AssemblyConfigurationColumn& c, const std::string& value,
                                          const LoadOptions& options, ConfigurationActivation& report) {
    switch (c.kind) {
        case AssemblyColumnKind::Suppression: {
            const auto v = modeling::parseSuppressionCell(value);
            if (!v) return fail(ErrorCode::InvalidInput, "invalid suppression value '" + value + "'");
            findOccurrenceMutable(c.target)->suppressed = *v;
            return ok();
        }
        case AssemblyColumnKind::Configuration: {
            auto r = setOccurrenceConfiguration(c.target, value == kAsSaved ? std::string() : value, options);
            if (!r) {
                const Occurrence* o = findOccurrence(c.target);
                return fail(r.error().code, "occurrence '" + (o ? o->name : std::to_string(c.target)) +
                                                "', configuration '" + value + "': " + r.error().message);
            }
            report.replaced.emplace_back(c.target, std::move(r).value());
            return ok();
        }
        case AssemblyColumnKind::MateValue: {
            const auto v = parseNumber(value);
            if (!v) return fail(ErrorCode::InvalidInput, "invalid mate value '" + value + "'");
            for (DocumentMate& m : mates_)
                if (m.id == c.target) {
                    m.spec.value = m.spec.type == MateType::Angle ? *v * kPi / 180.0 : *v;
                    return ok();
                }
            return fail(ErrorCode::InvalidInput, "unknown mate " + std::to_string(c.target));
        }
        case AssemblyColumnKind::Fixed: {
            const auto v = modeling::parseSuppressionCell(value);
            if (!v) return fail(ErrorCode::InvalidInput, "invalid fixation value '" + value + "'");
            return setFixed(c.target, *v);
        }
        case AssemblyColumnKind::Placement: {
            const auto t = parsePlacement(value);
            if (!t) return fail(ErrorCode::InvalidInput, "invalid placement '" + value + "'");
            return setPlacement(c.target, *t);
        }
        case AssemblyColumnKind::Color: {
            const auto rgb = parseColor(value);
            if (!rgb) return fail(ErrorCode::InvalidInput, "invalid colour '" + value + "'");
            if (!*rgb) return setOccurrenceColor(c.target, std::nullopt);
            kernel::AssemblyColor color;
            color.r = (**rgb)[0] / 255.0;
            color.g = (**rgb)[1] / 255.0;
            color.b = (**rgb)[2] / 255.0;
            if (const Occurrence* o = findOccurrence(c.target); o && o->color) color.alpha = o->color->alpha;
            return setOccurrenceColor(c.target, color);
        }
        case AssemblyColumnKind::PatternCount: {
            int n = 0;
            int m = 0;
            if (!parseCounts(value, n, m)) return fail(ErrorCode::InvalidInput, "invalid instance count '" + value + "'");
            for (const ComponentPattern& p : patterns_) {
                if (p.id != c.target) continue;
                PatternSpec next = p.spec;
                if (auto* l = std::get_if<LinearPatternSpec>(&next)) {
                    l->count = n;
                    l->count2 = m > 0 ? m : 1;
                } else if (auto* ci = std::get_if<CircularPatternSpec>(&next)) {
                    ci->count = n;
                } else if (auto* cu = std::get_if<CurvePatternSpec>(&next)) {
                    cu->count = n;
                } else if (auto* ch = std::get_if<ChainPatternSpec>(&next)) {
                    ch->count = n;
                } else {
                    return fail(ErrorCode::InvalidInput, "pattern " + std::to_string(c.target) + " has no instance count");
                }
                return editPattern(c.target, std::move(next));
            }
            return fail(ErrorCode::InvalidInput, "unknown pattern " + std::to_string(c.target));
        }
        case AssemblyColumnKind::FeatureSuppression:
        case AssemblyColumnKind::FeatureParameter: {
            const std::string id = assemblyFeatureId(c.target);
            for (AssemblyFeature& f : features_) {
                if (f.id != id) continue;
                if (c.kind == AssemblyColumnKind::FeatureSuppression) {
                    const auto v = modeling::parseSuppressionCell(value);
                    if (!v) return fail(ErrorCode::InvalidInput, "invalid suppression value '" + value + "'");
                    f.suppressed = *v;
                    return ok();
                }
                double* field = assemblyFeatureParameter(f, c.parameter);
                const auto v = parseNumber(value);
                if (!field || !v)
                    return fail(ErrorCode::InvalidInput, "invalid value '" + value + "' of the parameter '" + c.parameter + "'");
                *field = *v;
                return ok();
            }
            return fail(ErrorCode::InvalidInput, "no assembly feature " + id);
        }
    }
    return fail(ErrorCode::InvalidInput, "unknown column kind");
}

// Текущее состояние документа → непустые ячейки активного исполнения и базовые значения
// (правки при активном исполнении не теряются при переключении). Текст ячейки, который
// задаёт то же значение («30» градусов), сохраняется как записан.
void AssemblyDocument::captureConfiguration() { captureInto(configurations_, configurationBase_); }

void AssemblyDocument::captureInto(AssemblyConfigurationTable& table, std::vector<std::string>& base) const {
    base.resize(table.columns.size());
    const auto row = table.rowOf(table.active);
    for (std::size_t k = 0; k < table.columns.size(); ++k) {
        const AssemblyConfigurationColumn& c = table.columns[k];
        auto now = columnValue(c);
        if (!now) continue;
        std::string* slot = &base[k];
        if (row && !table.rows[*row].cells[k].empty()) slot = &table.rows[*row].cells[k];
        bool same = *slot == now.value();
        if (!same && (c.kind == AssemblyColumnKind::Suppression || c.kind == AssemblyColumnKind::FeatureSuppression)) {
            same = modeling::parseSuppressionCell(*slot) == modeling::parseSuppressionCell(now.value());
        } else if (!same && c.kind == AssemblyColumnKind::Fixed) {
            same = modeling::parseSuppressionCell(*slot) == modeling::parseSuppressionCell(now.value());
        } else if (!same && c.kind == AssemblyColumnKind::Placement) {
            const auto a = parsePlacement(*slot);
            const auto b = parsePlacement(now.value());
            same = a && b && samePlacement(*a, *b);
        } else if (!same && c.kind == AssemblyColumnKind::Color) {
            const auto a = parseColor(*slot);
            const auto b = parseColor(now.value());
            same = a && b && *a == *b;
        } else if (!same && c.kind == AssemblyColumnKind::PatternCount) {
            int an = 0, am = 0, bn = 0, bm = 0;
            same = parseCounts(*slot, an, am) && parseCounts(now.value(), bn, bm) && an == bn && std::max(am, 1) == std::max(bm, 1);
        } else if (!same && (c.kind == AssemblyColumnKind::MateValue || c.kind == AssemblyColumnKind::FeatureParameter)) {
            const auto a = parseNumber(*slot);
            const auto b = parseNumber(now.value());
            same = a && b && sameNumber(*a, *b);
        }
        if (!same) *slot = now.value();
    }
}

void AssemblyDocument::pruneConfigurationColumns() {
    for (std::size_t k = configurations_.columns.size(); k-- > 0;) {
        const AssemblyConfigurationColumn& c = configurations_.columns[k];
        const bool exists =
            c.kind == AssemblyColumnKind::FeatureSuppression || c.kind == AssemblyColumnKind::FeatureParameter
                ? std::any_of(features_.begin(), features_.end(),
                              [&](const AssemblyFeature& f) { return f.id == assemblyFeatureId(c.target); })
            : c.kind == AssemblyColumnKind::MateValue
                ? findMate(c.target) != nullptr
                : c.kind == AssemblyColumnKind::PatternCount
                      ? std::any_of(patterns_.begin(), patterns_.end(), [&](const ComponentPattern& p) { return p.id == c.target; })
                      : findOccurrence(c.target) != nullptr;
        if (exists) continue;
        configurations_.columns.erase(configurations_.columns.begin() + static_cast<std::ptrdiff_t>(k));
        for (AssemblyConfiguration& r : configurations_.rows)
            if (k < r.cells.size()) r.cells.erase(r.cells.begin() + static_cast<std::ptrdiff_t>(k));
        if (k < configurationBase_.size())
            configurationBase_.erase(configurationBase_.begin() + static_cast<std::ptrdiff_t>(k));
    }
    pruneDisplayStates();  // the same removals leave the display entries of vanished occurrences
}

AssemblyConfigurationTable AssemblyDocument::configurationTable() const {
    AssemblyConfigurationTable table = configurations_;
    std::vector<std::string> base = configurationBase_;
    captureInto(table, base);
    return table;
}

std::vector<std::string> AssemblyDocument::configurationBase() const {
    AssemblyConfigurationTable table = configurations_;
    std::vector<std::string> base = configurationBase_;
    captureInto(table, base);
    return base;
}

std::string AssemblyDocument::configurationFullDesignation(std::size_t row) const {
    return fullDesignation(configurations_, row, definitions_[0].properties.designation);
}

PartProperties AssemblyDocument::configurationProperties() const {
    PartProperties p = definitions_[0].properties;
    if (const auto row = configurations_.rowOf(configurations_.active)) {
        p.designation = configurationFullDesignation(*row);
        if (!configurations_.rows[*row].name.empty()) p.name = configurations_.rows[*row].name;
    }
    return p;
}

// ---------------------------------------------------------------- активация

Result<ConfigurationActivation> AssemblyDocument::applyConfiguration(const std::string& designation,
                                                                     const LoadOptions& options,
                                                                     const ActivationOptions& activation) {
    const auto row = configurations_.rowOf(designation);
    if (!designation.empty() && !row) return Error{ErrorCode::InvalidInput, "no configuration '" + designation + "'"};
    captureConfiguration();
    // Положения уходящего исполнения — чтобы вернуться к ним.
    auto& saved = configurationPlacements_[configurations_.active];
    saved.clear();
    auto& savedFlex = configurationFlexPlacements_[configurations_.active];
    savedFlex.clear();
    for (const Occurrence& o : topLevel()) {
        if (o.pattern) continue;
        saved[o.id] = o.placement;
        if (o.flexible && !o.flexComponents.empty()) savedFlex[o.id] = o.flexComponents;
    }

    ConfigurationActivation report;
    report.designation = designation;
    if (row) report.fullDesignation = configurationFullDesignation(*row);
    for (std::size_t k = 0; k < configurations_.columns.size(); ++k) {
        const AssemblyConfigurationColumn c = configurations_.columns[k];
        const std::string cell = row ? configurations_.rows[*row].cells[k] : std::string();
        const std::string target = cell.empty() ? configurationBase_[k] : cell;
        auto now = columnValue(c);
        if (now && now.value() == target) continue;
        if (target.empty()) continue;  // базовое значение неизвестно (столбец без значения)
        if (auto w = writeColumnValue(c, target, options, report); !w) return w.error();
    }
    // Sizes are checked after all columns are written (a row may change two dependent sizes).
    for (const AssemblyConfigurationColumn& c : configurations_.columns) {
        if (c.kind != AssemblyColumnKind::FeatureParameter) continue;
        if (auto st = checkAssemblyFeatureSizes(assemblyFeatureId(c.target)); !st)
            return Error{st.error().code, "configuration '" + designation + "': sizes of the assembly feature: " + st.error().message};
    }
    configurations_.active = designation;
    if (auto it = configurationPlacements_.find(designation); it != configurationPlacements_.end()) {
        for (const auto& [id, placement] : it->second) {
            // The position set by a placement column is the value of the configuration table.
            if (configurations_.columnOf({AssemblyColumnKind::Placement, id})) continue;
            Occurrence* o = findOccurrenceMutable(id);
            if (o && !o->pattern && parentOf(id) == std::optional<DefinitionId>(root())) o->placement = placement;
        }
    }
    // Положения деталей гибких подсборок, которые были у этого исполнения (формат v12).
    if (auto it = configurationFlexPlacements_.find(designation); it != configurationFlexPlacements_.end()) {
        for (const auto& [id, poses] : it->second) {
            Occurrence* o = findOccurrenceMutable(id);
            if (!o || !o->flexible || o->pattern || parentOf(id) != std::optional<DefinitionId>(root())) continue;
            for (const auto& [path, pose] : poses) o->flexComponents[path] = pose;
            syncFlexible(*o);
        }
    }
    if (auto u = updatePatterns(); !u) return u.error();
    for (const AssemblyConfigurationColumn& c : configurations_.columns) {
        if (c.kind != AssemblyColumnKind::Suppression) continue;
        const Occurrence* o = findOccurrence(c.target);
        if (o && o->suppressed) report.excluded.push_back(o->id);
    }
    for (const DocumentMate& m : mates_) {
        if (m.suppressed) continue;
        for (std::size_t side = 0; side < m.spec.sideCount(); ++side) {
            const OccurrencePath* path = &m.spec.side(side).path;
            auto it = std::find_if(path->begin(), path->end(), [&](OccurrenceId id) {
                const Occurrence* o = findOccurrence(id);
                return o && o->suppressed;
            });
            if (it != path->end()) {
                report.disabledMates.emplace_back(m.id, *it);
                break;
            }
        }
    }
    if (activation.solve) {
        auto s = solve(activation.solver);
        if (!s) return s.error();
        report.solve = std::move(s).value();
    }
    return report;
}

Result<ConfigurationActivation> AssemblyDocument::activateConfiguration(const std::string& designation,
                                                                        const LoadOptions& options,
                                                                        const ActivationOptions& activation) {
    AssemblyDocument backup = *this;
    auto r = applyConfiguration(designation, options, activation);
    if (!r) *this = std::move(backup);
    return r;
}

Status AssemblyDocument::setConfigurationTable(AssemblyConfigurationTable table, const LoadOptions& options,
                                               const ActivationOptions& activation) {
    if (auto c = checkConfigurationTable(table); !c) return c;
    AssemblyDocument backup = *this;
    auto restore = [&](Error e) -> Status {
        *this = std::move(backup);
        return e;
    };
    // К базовым значениям прежней таблицы (без решения), затем базовые значения новой таблицы:
    // прежние для общих столбцов, текущее состояние — для новых.
    ActivationOptions quiet;
    quiet.solve = false;
    if (auto r = applyConfiguration({}, options, quiet); !r) return restore(r.error());
    std::vector<std::string> base;
    for (const AssemblyConfigurationColumn& c : table.columns) {
        if (const auto k = configurations_.columnOf(c)) {
            base.push_back(configurationBase_[*k]);
        } else {
            auto v = columnValue(c);
            if (!v) return restore(v.error());
            base.push_back(v.value());
        }
    }
    const std::string active = table.active;
    table.active.clear();
    configurations_ = std::move(table);
    configurationBase_ = std::move(base);
    for (auto it = configurationPlacements_.begin(); it != configurationPlacements_.end();) {
        if (!it->first.empty() && !configurations_.rowOf(it->first)) it = configurationPlacements_.erase(it);
        else ++it;
    }
    for (auto it = configurationFlexPlacements_.begin(); it != configurationFlexPlacements_.end();) {
        if (!it->first.empty() && !configurations_.rowOf(it->first)) it = configurationFlexPlacements_.erase(it);
        else ++it;
    }
    if (active.empty() && !activation.solve) return ok();
    auto r = applyConfiguration(active, options, activation);
    if (!r) return restore(r.error());
    return ok();
}

// Путь через вхождение подсборки path[0] → тот же путь в составе newDefinition: вхождения
// сопоставляются по ID в файле подсборки (sourceId). nullopt — вхождения нет в новом составе.
std::optional<OccurrencePath> AssemblyDocument::remapPathInto(const OccurrencePath& path,
                                                              DefinitionId newDefinition) const {
    if (path.empty()) return std::nullopt;
    const Occurrence* top = findOccurrence(path[0]);
    if (!top) return std::nullopt;
    OccurrencePath out{path[0]};
    DefinitionId newCurrent = newDefinition;
    for (std::size_t k = 1; k < path.size(); ++k) {
        // Вхождение пути ищется по всему документу: путь, сломанный в прошлом исполнении, ещё
        // ссылается на состав, где вхождение было.
        const Occurrence* o = findOccurrence(path[k]);
        if (!o) return std::nullopt;
        const OccurrenceId local = o->sourceId.value_or(o->id);
        const auto& newOccs = definitions_[newCurrent].occurrences;
        auto n = std::find_if(newOccs.begin(), newOccs.end(),
                              [&](const Occurrence& x) { return x.sourceId.value_or(x.id) == local; });
        if (n == newOccs.end()) return std::nullopt;
        out.push_back(n->id);
        newCurrent = n->definition;
    }
    return out;
}

// ---------------------------------------------------------------- CSV

namespace {

const char* kindPrefix(AssemblyColumnKind kind) {
    switch (kind) {
        case AssemblyColumnKind::Suppression: return "suppress:";
        case AssemblyColumnKind::Configuration: return "configuration:";
        case AssemblyColumnKind::MateValue: return "mate:";
        case AssemblyColumnKind::Fixed: return "fixed:";
        case AssemblyColumnKind::Placement: return "placement:";
        case AssemblyColumnKind::Color: return "color:";
        case AssemblyColumnKind::PatternCount: return "count:";
        case AssemblyColumnKind::FeatureSuppression: return "feature:";
        case AssemblyColumnKind::FeatureParameter: return "featureValue:";
    }
    return "suppress:";
}

bool startsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

// Вхождения состава, который можно править (без внешних подсборок).
std::vector<const Occurrence*> editableOccurrences(const AssemblyDocument& doc) {
    std::vector<const Occurrence*> out;
    for (const Definition& d : doc.definitions()) {
        if (d.kind != DefinitionKind::Assembly || doc.isReadOnlyAssembly(d.id) || d.external) continue;
        for (const Occurrence& o : d.occurrences) out.push_back(&o);
    }
    return out;
}

std::string targetName(const AssemblyDocument& doc, const AssemblyConfigurationColumn& c) {
    const std::string byId = "#" + std::to_string(c.target);
    if (c.kind == AssemblyColumnKind::PatternCount) return byId;
    if (c.kind == AssemblyColumnKind::FeatureSuppression || c.kind == AssemblyColumnKind::FeatureParameter) {
        // A parameter column is «<feature>:<parameter>»; names with ':' are written by number.
        const std::string suffix = c.kind == AssemblyColumnKind::FeatureParameter ? ":" + c.parameter : std::string();
        const std::string id = assemblyFeatureId(c.target);
        for (const AssemblyFeature& f : doc.assemblyFeatures()) {
            if (f.id != id || f.name.empty() || startsWith(f.name, "#") || f.name.find(':') != std::string::npos) continue;
            const auto n = std::count_if(doc.assemblyFeatures().begin(), doc.assemblyFeatures().end(),
                                         [&](const AssemblyFeature& x) { return x.name == f.name; });
            if (n == 1) return f.name + suffix;
        }
        return byId + suffix;
    }
    if (c.kind == AssemblyColumnKind::MateValue) {
        const DocumentMate* m = doc.findMate(c.target);
        if (!m || m->spec.name.empty() || startsWith(m->spec.name, "#")) return byId;
        const auto n = std::count_if(doc.mates().begin(), doc.mates().end(),
                                     [&](const DocumentMate& x) { return x.spec.name == m->spec.name; });
        return n == 1 ? m->spec.name : byId;
    }
    const Occurrence* o = doc.findOccurrence(c.target);
    if (!o || o->name.empty() || startsWith(o->name, "#")) return byId;
    const auto all = editableOccurrences(doc);
    const auto n = std::count_if(all.begin(), all.end(), [&](const Occurrence* x) { return x->name == o->name; });
    return n == 1 ? o->name : byId;
}

Result<std::uint32_t> resolveTarget(const AssemblyDocument& doc, AssemblyColumnKind kind, const std::string& name,
                                    const std::string& title) {
    if (kind == AssemblyColumnKind::PatternCount) {
        if (name.size() > 1 && name.front() == '#' &&
            std::all_of(name.begin() + 1, name.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
            const auto id = static_cast<std::uint32_t>(std::strtoul(name.c_str() + 1, nullptr, 10));
            for (const ComponentPattern& p : doc.patterns())
                if (p.id == id) return id;
            return Error{ErrorCode::ParseError, "CSV column '" + title + "': no such pattern"};
        }
        return Error{ErrorCode::ParseError, "CSV column '" + title + "': a pattern is named '#<id>'"};
    }
    if (kind == AssemblyColumnKind::FeatureSuppression || kind == AssemblyColumnKind::FeatureParameter) {
        std::vector<std::uint32_t> found;
        for (const AssemblyFeature& f : doc.assemblyFeatures()) {
            const std::uint32_t n = assemblyFeatureNumber(f.id);
            if (n && (name == "#" + std::to_string(n) || f.name == name)) found.push_back(n);
        }
        if (found.empty()) return Error{ErrorCode::ParseError, "CSV column '" + title + "': no such assembly feature"};
        if (found.size() > 1)
            return Error{ErrorCode::ParseError, "CSV column '" + title + "': several assembly features are named '" + name +
                                                    "'; use #<number>"};
        return found.front();
    }
    if (name.size() > 1 && name.front() == '#' &&
        std::all_of(name.begin() + 1, name.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
        const auto id = static_cast<std::uint32_t>(std::strtoul(name.c_str() + 1, nullptr, 10));
        const bool exists = kind == AssemblyColumnKind::MateValue ? doc.findMate(id) != nullptr
                                                                  : doc.findOccurrence(id) != nullptr;
        if (!exists && kind == AssemblyColumnKind::MateValue)
            return Error{ErrorCode::ParseError, "CSV column '" + title + "': no such mate"};
        if (!exists) return Error{ErrorCode::ParseError, "CSV column '" + title + "': no such occurrence"};
        return id;
    }
    std::vector<std::uint32_t> found;
    if (kind == AssemblyColumnKind::MateValue) {
        for (const DocumentMate& m : doc.mates())
            if (m.spec.name == name) found.push_back(m.id);
    } else {
        for (const Occurrence* o : editableOccurrences(doc))
            if (o->name == name) found.push_back(o->id);
    }
    const bool mate = kind == AssemblyColumnKind::MateValue;
    if (found.empty() && mate) return Error{ErrorCode::ParseError, "CSV column '" + title + "': no mate named '" + name + "'"};
    if (found.empty()) return Error{ErrorCode::ParseError, "CSV column '" + title + "': no occurrence named '" + name + "'"};
    if (found.size() > 1 && mate)
        return Error{ErrorCode::ParseError, "CSV column '" + title + "': " + std::to_string(found.size()) +
                                                " mates are named '" + name + "'; use #<id>"};
    if (found.size() > 1)
        return Error{ErrorCode::ParseError, "CSV column '" + title + "': " + std::to_string(found.size()) +
                                                " occurrences are named '" + name + "'; use #<id>"};
    return found.front();
}

}  // namespace

std::string configurationColumnTitle(const AssemblyDocument& document, const AssemblyConfigurationColumn& column) {
    return kindPrefix(column.kind) + targetName(document, column);
}

std::string configurationTableToCsv(const AssemblyDocument& document, const AssemblyConfigurationTable& table,
                                    char decimal, bool byteOrderMark) {
    // Столбцы сборки — столбцы таблицы детали: подавление — Suppression «suppress:<имя>»,
    // исполнение и значение — Variable с заголовком «configuration:<имя>», «mate:<имя>».
    modeling::ConfigurationTable t;
    for (const AssemblyConfigurationColumn& c : table.columns) {
        modeling::ConfigurationColumn mc;
        const std::string name = targetName(document, c);
        if (c.kind == AssemblyColumnKind::Suppression) {
            mc.kind = modeling::ConfigurationColumnKind::Suppression;
            mc.target = name;
        } else {
            mc.kind = modeling::ConfigurationColumnKind::Variable;
            mc.target = kindPrefix(c.kind) + name;
        }
        t.columns.push_back(std::move(mc));
    }
    for (const AssemblyConfiguration& r : table.rows) t.rows.push_back({r.designation, r.name, r.cells});
    modeling::CsvOptions options;
    options.decimal = decimal;  // у столбцов Variable: значения сопряжений (обозначение «-01» — без точки)
    options.byteOrderMark = byteOrderMark;
    return modeling::configurationTableToCsv(t, options);
}

Result<AssemblyConfigurationTable> configurationTableFromCsv(const AssemblyDocument& document, std::string_view csv) {
    auto parsed = modeling::configurationTableFromCsv(csv);
    if (!parsed) return parsed.error();
    AssemblyConfigurationTable table;
    for (const modeling::ConfigurationColumn& mc : parsed.value().columns) {
        AssemblyConfigurationColumn c;
        std::string name;
        std::string title = modeling::columnTitle(mc);
        if (mc.kind == modeling::ConfigurationColumnKind::Material) {
            return Error{ErrorCode::ParseError, "CSV column 'material': an assembly configuration has no material; "
                                                "set it in the part's design table"};
        } else if (mc.kind == modeling::ConfigurationColumnKind::Suppression) {
            c.kind = AssemblyColumnKind::Suppression;
            name = mc.target;
        } else {
            const std::string& t = mc.target;
            bool matched = false;
            for (const auto& [prefix, kind] :
                 {std::pair<std::string_view, AssemblyColumnKind>{"configuration:", AssemblyColumnKind::Configuration},
                  {"исполнение:", AssemblyColumnKind::Configuration},
                  {"Исполнение:", AssemblyColumnKind::Configuration},
                  {"mate:", AssemblyColumnKind::MateValue},
                  {"сопряжение:", AssemblyColumnKind::MateValue},
                  {"Сопряжение:", AssemblyColumnKind::MateValue},
                  {"fixed:", AssemblyColumnKind::Fixed},
                  {"фиксация:", AssemblyColumnKind::Fixed},
                  {"Фиксация:", AssemblyColumnKind::Fixed},
                  {"placement:", AssemblyColumnKind::Placement},
                  {"положение:", AssemblyColumnKind::Placement},
                  {"Положение:", AssemblyColumnKind::Placement},
                  {"color:", AssemblyColumnKind::Color},
                  {"цвет:", AssemblyColumnKind::Color},
                  {"Цвет:", AssemblyColumnKind::Color},
                  {"count:", AssemblyColumnKind::PatternCount},
                  {"число:", AssemblyColumnKind::PatternCount},
                  {"Число:", AssemblyColumnKind::PatternCount},
                  {"feature:", AssemblyColumnKind::FeatureSuppression},
                  {"операция:", AssemblyColumnKind::FeatureSuppression},
                  {"Операция:", AssemblyColumnKind::FeatureSuppression},
                  {"featureValue:", AssemblyColumnKind::FeatureParameter},
                  {"параметр операции:", AssemblyColumnKind::FeatureParameter},
                  {"Параметр операции:", AssemblyColumnKind::FeatureParameter}}) {
                if (startsWith(t, prefix) && t.size() > prefix.size()) {
                    c.kind = kind;
                    name = t.substr(prefix.size());
                    matched = true;
                    break;
                }
            }
            if (!matched)
                return Error{ErrorCode::ParseError,
                             "CSV column '" + t + "': expected 'suppress:<component>', 'configuration:<component>', "
                                                  "'mate:<mate>', 'fixed:<component>', 'placement:<component>', "
                                                  "'color:<component>', 'count:#<pattern>', 'feature:<feature>' or 'featureValue:<feature>:<parameter>'"};
        }
        while (!name.empty() && name.front() == ' ') name.erase(0, 1);
        while (!name.empty() && name.back() == ' ') name.pop_back();
        if (c.kind == AssemblyColumnKind::FeatureParameter) {
            const std::size_t colon = name.rfind(':');
            if (colon == std::string::npos || colon + 1 == name.size())
                return Error{ErrorCode::ParseError, "CSV column '" + title + "': expected 'featureValue:<feature>:<parameter>'"};
            c.parameter = name.substr(colon + 1);
            name.erase(colon);
        }
        auto target = resolveTarget(document, c.kind, name, title);
        if (!target) return target.error();
        c.target = target.value();
        if (table.columnOf(c)) return Error{ErrorCode::ParseError, "CSV column '" + title + "' is repeated"};
        table.columns.push_back(c);
    }
    for (const modeling::Configuration& r : parsed.value().rows) table.rows.push_back({r.designation, r.name, r.cells});
    return table;
}

// ---------------------------------------------------------------- XLSX

namespace {

// Table columns of the assembly table as the columns of a part table (see configurationTableToCsv).
modeling::ConfigurationTable partTableOf(const AssemblyDocument& document, const AssemblyConfigurationTable& table) {
    modeling::ConfigurationTable t;
    for (const AssemblyConfigurationColumn& c : table.columns) {
        modeling::ConfigurationColumn mc;
        const std::string name = targetName(document, c);
        if (c.kind == AssemblyColumnKind::Suppression) {
            mc.kind = modeling::ConfigurationColumnKind::Suppression;
            mc.target = name;
        } else {
            mc.kind = modeling::ConfigurationColumnKind::Variable;
            mc.target = kindPrefix(c.kind) + name;
        }
        t.columns.push_back(std::move(mc));
    }
    for (const AssemblyConfiguration& r : table.rows) t.rows.push_back({r.designation, r.name, r.cells});
    return t;
}

}  // namespace

Result<std::string> configurationTableToXlsx(const AssemblyDocument& document, const AssemblyConfigurationTable& table) {
    return modeling::configurationTableToXlsx(partTableOf(document, table));
}

Result<AssemblyConfigurationTable> configurationTableFromXlsx(const AssemblyDocument& document, std::string_view xlsx) {
    auto parsed = modeling::configurationTableFromXlsx(xlsx);
    if (!parsed) return parsed.error();
    // The same column rules as for CSV: the table is written to CSV and read back by the assembly reader.
    return configurationTableFromCsv(document, modeling::configurationTableToCsv(parsed.value()));
}

}  // namespace bendcore::assembly_v2
