// Parametrization level 2: measure variables, project variables, rules
// (docs/modeling/EXPRESSIONS.md, docs/modeling/PART_DOCUMENT.md).

#include "part_document_internal.hpp"

#include <bendcore/kernel/mass_properties.hpp>
#include <bendcore/modeling/saved_views.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace bendcore::modeling {

using json = nlohmann::json;

namespace {

Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

std::string number(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.10g", v);
    return buf;
}

}  // namespace

// ---------------------------------------------------------------- enums

const char* toString(MeasureQuantity q) noexcept {
    switch (q) {
        case MeasureQuantity::Mass: return "mass";
        case MeasureQuantity::Volume: return "volume";
        case MeasureQuantity::Area: return "area";
        case MeasureQuantity::Distance: return "distance";
    }
    return "volume";
}

std::optional<MeasureQuantity> measureQuantityFromString(std::string_view text) noexcept {
    for (MeasureQuantity q : {MeasureQuantity::Mass, MeasureQuantity::Volume, MeasureQuantity::Area, MeasureQuantity::Distance}) {
        if (text == toString(q)) return q;
    }
    return std::nullopt;
}

const char* measureQuantityUnit(MeasureQuantity q) noexcept {
    switch (q) {
        case MeasureQuantity::Mass: return "kg";
        case MeasureQuantity::Volume: return "mm3";
        case MeasureQuantity::Area: return "mm2";
        case MeasureQuantity::Distance: return "mm";
    }
    return "";
}

const char* toString(RuleSeverity s) noexcept { return s == RuleSeverity::Warning ? "warning" : "error"; }

std::optional<RuleSeverity> ruleSeverityFromString(std::string_view text) noexcept {
    if (text == "error") return RuleSeverity::Error;
    if (text == "warning") return RuleSeverity::Warning;
    return std::nullopt;
}

// ---------------------------------------------------------------- measuring

namespace {

struct ElementFound {
    TopoDS_Shape shape;
    std::string error;
};

ElementFound findElement(const TopoReference& ref, const NamedShape& shape, const char* which) {
    ElementFound f;
    Resolution r = resolveReference(ref, shape);
    if (r.method == ResolveMethod::Broken || r.indices.empty()) {
        f.error = std::string("element ") + which + " '" + ref.name + "' is gone: " + r.detail;
        return f;
    }
    if (r.indices.size() != 1) {
        f.error = std::string("element ") + which + " '" + ref.name + "' now matches " + std::to_string(r.indices.size()) + " elements";
        return f;
    }
    f.shape = shape.element(ref.kind, r.indices[0]);
    return f;
}

}  // namespace

Result<double> measureValue(const MeasureVariable& m, const NamedShape& shape, std::optional<double> density) {
    using R = Result<double>;
    if (shape.isNull()) return R::failure(ErrorCode::InvalidInput, "there is no solid to measure");
    switch (m.quantity) {
        case MeasureQuantity::Mass:
        case MeasureQuantity::Volume:
        case MeasureQuantity::Area: {
            if (m.quantity == MeasureQuantity::Mass && !density) {
                return R::failure(ErrorCode::InvalidInput,
                                  "mass needs a density: set the material or the density in the document properties");
            }
            const double rho = m.quantity == MeasureQuantity::Mass ? *density : 1.0;
            auto props = kernel::computeMassProperties(kernel::Shape(shape.shape()), rho);
            if (!props) return R::failure(props.error().code, "cannot measure the part: " + props.error().message);
            switch (m.quantity) {
                case MeasureQuantity::Mass: return props.value().mass;
                case MeasureQuantity::Volume: return props.value().volume;
                default: return props.value().area;
            }
        }
        case MeasureQuantity::Distance: {
            if (!m.a || !m.b) return R::failure(ErrorCode::InvalidInput, "a distance needs two elements");
            ElementFound a = findElement(*m.a, shape, "A");
            if (!a.error.empty()) return R::failure(ErrorCode::InvalidInput, a.error);
            ElementFound b = findElement(*m.b, shape, "B");
            if (!b.error.empty()) return R::failure(ErrorCode::InvalidInput, b.error);
            auto r = measureElements(MeasurementType::Distance, a.shape, &b.shape);
            if (!r) return R::failure(r.error().code, "the elements cannot be measured: " + r.error().message);
            return r.value().value;
        }
    }
    return R::failure(ErrorCode::InvalidInput, "unknown quantity");
}

// ---------------------------------------------------------------- project variables file

kernel::Result<std::monostate> ProjectVariablesFile::set(const std::string& variableName, const std::string& expression,
                                                         const std::string& comment) {
    using R = kernel::Result<std::monostate>;
    if (!expr::isIdentifier(variableName) || expr::isReservedWord(variableName)) {
        return R::failure(ErrorCode::InvalidInput, "invalid variable name '" + variableName + "'");
    }
    if (auto ast = expr::parse(expression); !ast) return R::failure(ast.error().code, ast.error().message);
    for (auto& v : variables) {
        if (v.name == variableName) {
            v.expression = expression;
            v.comment = comment;
            return std::monostate{};
        }
    }
    variables.push_back({variableName, expression, comment});
    return std::monostate{};
}

kernel::Result<std::monostate> ProjectVariablesFile::remove(const std::string& variableName) {
    auto it = std::find_if(variables.begin(), variables.end(), [&](const ProjectVariable& v) { return v.name == variableName; });
    if (it == variables.end()) return kernel::Result<std::monostate>::failure(ErrorCode::InvalidInput, "no variable '" + variableName + "'");
    variables.erase(it);
    return std::monostate{};
}

const ProjectVariable* ProjectVariablesFile::find(std::string_view variableName) const {
    for (const auto& v : variables) {
        if (v.name == variableName) return &v;
    }
    return nullptr;
}

std::vector<ProjectVariableValue> ProjectVariablesFile::evaluate() const {
    std::vector<std::pair<std::string, std::string>> pairs;
    for (const auto& v : variables) pairs.emplace_back(v.name, v.expression);
    const auto values = expr::evaluateAll(pairs);
    std::vector<ProjectVariableValue> out;
    for (const auto& v : variables) {
        ProjectVariableValue r;
        r.variable = v;
        auto it = values.find(v.name);
        if (it != values.end() && it->second) r.value = it->second.value();
        else if (it != values.end()) r.error = it->second.error().message;
        out.push_back(std::move(r));
    }
    return out;
}

kernel::Result<std::monostate> ProjectVariablesFile::validate() const {
    std::string problems;
    for (const auto& v : evaluate()) {
        if (!v.value) problems += (problems.empty() ? "" : "; ") + std::string("variable '") + v.variable.name + "': " + v.error;
    }
    if (!problems.empty()) {
        return kernel::Result<std::monostate>::failure(ErrorCode::InvalidInput, "project variables '" + name + "': " + problems);
    }
    return std::monostate{};
}

bool ProjectVariablesFile::sameContent(const ProjectVariablesFile& o) const { return variables == o.variables; }

std::string ProjectVariablesFile::toJson() const {
    json arr = json::array();
    for (const auto& v : variables) {
        json item{{"name", v.name}, {"expression", v.expression}};
        if (!v.comment.empty()) item["comment"] = v.comment;
        arr.push_back(std::move(item));
    }
    json doc{{"format", "bendcore-variables"}, {"version", kFormatVersion}, {"name", name}, {"revision", revision}, {"variables", arr}};
    return doc.dump(1);
}

kernel::Result<ProjectVariablesFile> ProjectVariablesFile::fromJson(std::string_view text) {
    using R = kernel::Result<ProjectVariablesFile>;
    json doc;
    try {
        doc = json::parse(text.begin(), text.end());
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::ParseError, std::string("project variables: not JSON: ") + e.what());
    }
    try {
        if (!doc.is_object() || doc.value("format", std::string()) != "bendcore-variables") {
            return R::failure(ErrorCode::ParseError, "project variables: not a bendcore-variables file");
        }
        const int version = doc.at("version").get<int>();
        if (version > kFormatVersion) {
            return R::failure(ErrorCode::Unsupported, "project variables: format version " + std::to_string(version) +
                                                          " is newer than this program reads (" + std::to_string(kFormatVersion) + ")");
        }
        ProjectVariablesFile f;
        f.name = doc.value("name", std::string());
        f.revision = doc.value("revision", std::uint64_t(1));
        for (const json& item : doc.at("variables")) {
            const std::string vn = item.at("name").get<std::string>();
            if (f.find(vn)) return R::failure(ErrorCode::InvalidInput, "project variables: variable '" + vn + "' is repeated");
            auto st = f.set(vn, item.at("expression").get<std::string>(), item.value("comment", std::string()));
            if (!st) return R::failure(st.error().code, "project variables: " + st.error().message);
        }
        return f;
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::ParseError, std::string("project variables: ") + e.what());
    }
}

kernel::Result<ProjectVariablesFile> readProjectVariablesFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return kernel::Result<ProjectVariablesFile>::failure(ErrorCode::IoError, "cannot open '" + path + "'");
    std::ostringstream ss;
    ss << in.rdbuf();
    auto f = ProjectVariablesFile::fromJson(ss.str());
    if (!f) return kernel::Result<ProjectVariablesFile>::failure(f.error().code, path + ": " + f.error().message);
    return f;
}

kernel::Result<std::monostate> writeProjectVariablesFile(const std::string& path, const ProjectVariablesFile& file) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return kernel::Result<std::monostate>::failure(ErrorCode::IoError, "cannot write '" + path + "'");
    out << file.toJson();
    out.close();
    if (!out) return kernel::Result<std::monostate>::failure(ErrorCode::IoError, "cannot write '" + path + "'");
    return std::monostate{};
}

// ---------------------------------------------------------------- registry

kernel::Result<std::uint64_t> ProjectVariablesRegistry::publish(ProjectVariablesFile file) {
    using R = kernel::Result<std::uint64_t>;
    if (file.name.empty()) return R::failure(ErrorCode::InvalidInput, "a project variable set needs a name");
    if (auto st = file.validate(); !st) return R::failure(st.error().code, st.error().message);
    auto it = sets_.find(file.name);
    if (it == sets_.end()) {
        const std::uint64_t rev = std::max<std::uint64_t>(file.revision, 1);
        file.revision = rev;
        sets_.emplace(file.name, std::move(file));
        return rev;
    }
    if (!it->second.sameContent(file)) {
        file.revision = it->second.revision + 1;
        it->second = std::move(file);
    }
    return it->second.revision;
}

const ProjectVariablesFile* ProjectVariablesRegistry::find(const std::string& name) const {
    auto it = sets_.find(name);
    return it == sets_.end() ? nullptr : &it->second;
}

std::vector<std::string> ProjectVariablesRegistry::names() const {
    std::vector<std::string> out;
    for (const auto& [n, f] : sets_) out.push_back(n);
    return out;
}

kernel::Result<std::monostate> ProjectVariablesRegistry::remove(const std::string& name) {
    if (sets_.erase(name) == 0) return kernel::Result<std::monostate>::failure(ErrorCode::InvalidInput, "no project variable set '" + name + "'");
    return std::monostate{};
}

kernel::Result<bool> ProjectVariablesRegistry::sync(PartDocument& doc) const {
    const auto& link = doc.projectVariables();
    if (!link) return false;
    const ProjectVariablesFile* current = find(link->source);
    if (!current) return false;
    return doc.syncProjectVariables(*current);
}

// ---------------------------------------------------------------- document: variables

bool PartDocument::isVariableName(const std::string& name) const {
    for (const auto& v : variables_) {
        if (v.first == name) return true;
    }
    if (project_) {
        for (const auto& v : project_->file.variables) {
            if (v.name == name) return true;
        }
    }
    return false;
}

std::vector<std::pair<std::string, std::string>> PartDocument::effectiveAllVariables() const {
    std::vector<std::pair<std::string, std::string>> local = effectiveVariables();
    if (!project_) return local;
    // Configuration overrides of project variables (a column that names one).
    std::map<std::string, std::string> overrides;
    if (auto row = table_.active.empty() ? std::nullopt : table_.rowOf(table_.active)) {
        for (std::size_t k = 0; k < table_.columns.size(); ++k) {
            const ConfigurationColumn& c = table_.columns[k];
            const std::string& cell = table_.rows[*row].cells[k];
            if (c.kind == ConfigurationColumnKind::Variable && !cell.empty()) overrides[c.target] = cell;
        }
    }
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& v : project_->file.variables) {
        const bool shadowed = std::any_of(variables_.begin(), variables_.end(), [&](const auto& l) { return l.first == v.name; });
        if (shadowed) continue;
        auto it = overrides.find(v.name);
        out.emplace_back(v.name, it != overrides.end() ? it->second : v.expression);
    }
    out.insert(out.end(), local.begin(), local.end());
    return out;
}

void PartDocument::pruneConfigurationColumns() {
    for (std::size_t k = table_.columns.size(); k-- > 0;) {
        const ConfigurationColumn& c = table_.columns[k];
        if (c.kind == ConfigurationColumnKind::Variable && !isVariableName(c.target)) {
            for (auto& r : table_.rows) {
                if (k < r.cells.size()) r.cells.erase(r.cells.begin() + static_cast<std::ptrdiff_t>(k));
            }
            table_.columns.erase(table_.columns.begin() + static_cast<std::ptrdiff_t>(k));
        }
    }
}

// ---------------------------------------------------------------- document: measure variables

Status PartDocument::setMeasureVariable(MeasureVariable v) {
    if (!expr::isIdentifier(v.name) || expr::isReservedWord(v.name)) {
        return fail(ErrorCode::InvalidInput, "invalid measure variable name '" + v.name + "'");
    }
    if (isVariableName(v.name)) {
        return fail(ErrorCode::InvalidInput, "the name '" + v.name + "' is taken by a variable");
    }
    if (!v.after.empty() && !node(v.after)) return fail(ErrorCode::InvalidInput, "there is no feature '" + v.after + "'");
    if (v.quantity == MeasureQuantity::Distance) {
        if (!v.a || !v.b) return fail(ErrorCode::InvalidInput, "a distance needs two elements");
    } else {
        v.a.reset();
        v.b.reset();
    }
    State before = captureState();
    bool replaced = false;
    for (auto& m : measureVariables_) {
        if (m.name == v.name) {
            m = v;
            replaced = true;
        }
    }
    if (!replaced) measureVariables_.push_back(v);
    recordEdit("set measure variable " + v.name, std::move(before));
    return std::monostate{};
}

Status PartDocument::removeMeasureVariable(const std::string& name) {
    auto it = std::find_if(measureVariables_.begin(), measureVariables_.end(), [&](const MeasureVariable& m) { return m.name == name; });
    if (it == measureVariables_.end()) return fail(ErrorCode::InvalidInput, "no measure variable '" + name + "'");
    State before = captureState();
    measureVariables_.erase(it);
    recordEdit("remove measure variable " + name, std::move(before));
    return std::monostate{};
}

std::vector<MeasureVariableInfo> PartDocument::measureVariables() const {
    std::vector<MeasureVariableInfo> out;
    for (const MeasureVariable& m : measureVariables_) {
        MeasureVariableInfo info;
        info.def = m;
        info.unit = measureQuantityUnit(m.quantity);
        auto it = variableValues_.find(m.name);
        if (it != variableValues_.end()) {
            if (it->second) info.value = it->second.value();
            else info.error = it->second.error().message;
        } else {
            info.error = "not evaluated";
        }
        if (auto a = measureAfter_.find(m.name); a != measureAfter_.end()) info.measuredAfter = a->second;
        out.push_back(std::move(info));
    }
    return out;
}

// ---------------------------------------------------------------- document: rules

Status PartDocument::setRule(ParameterRule rule) {
    if (rule.id.empty()) return fail(ErrorCode::InvalidInput, "a rule needs an id");
    if (rule.id.find_first_of("\r\n") != std::string::npos) return fail(ErrorCode::InvalidInput, "the rule id must be a single line");
    if (auto ast = expr::parse(rule.condition); !ast) {
        return fail(ast.error().code, "rule '" + rule.id + "': " + ast.error().message);
    }
    State before = captureState();
    bool replaced = false;
    for (auto& r : rules_) {
        if (r.id == rule.id) {
            r = rule;
            replaced = true;
        }
    }
    if (!replaced) rules_.push_back(rule);
    recordEdit("set rule " + rule.id, std::move(before));
    return std::monostate{};
}

Status PartDocument::removeRule(const std::string& id) {
    auto it = std::find_if(rules_.begin(), rules_.end(), [&](const ParameterRule& r) { return r.id == id; });
    if (it == rules_.end()) return fail(ErrorCode::InvalidInput, "no rule '" + id + "'");
    State before = captureState();
    rules_.erase(it);
    recordEdit("remove rule " + id, std::move(before));
    return std::monostate{};
}

std::vector<RuleResult> PartDocument::rules() const {
    std::vector<RuleResult> out;
    for (const ParameterRule& r : rules_) {
        auto it = std::find_if(ruleResults_.begin(), ruleResults_.end(), [&](const RuleResult& x) { return x.rule.id == r.id; });
        RuleResult res;
        if (it != ruleResults_.end()) res = *it;
        res.rule = r;
        if (it == ruleResults_.end()) res.error = "not evaluated";
        out.push_back(std::move(res));
    }
    return out;
}

bool PartDocument::rulesSatisfied() const noexcept {
    return std::none_of(violations_.begin(), violations_.end(), [](const RuleViolation& v) { return v.severity == RuleSeverity::Error; });
}

void PartDocument::evaluateRules(RebuildReport& report) {
    ruleResults_.clear();
    violations_.clear();
    for (const ParameterRule& rule : rules_) {
        RuleResult res;
        res.rule = rule;
        std::string detail;
        auto v = expr::evaluate(rule.condition, variableValues_);
        if (v) {
            res.value = v.value();
            res.satisfied = v.value() != 0.0;
            if (!res.satisfied) {
                auto ast = expr::parse(rule.condition);
                if (ast) {
                    for (const std::string& name : expr::usedVariables(ast.value())) {
                        auto it = variableValues_.find(name);
                        if (it != variableValues_.end() && it->second) {
                            detail += (detail.empty() ? "" : ", ") + name + " = " + number(it->second.value());
                        }
                    }
                }
                if (detail.empty()) detail = "the condition is false";
            }
        } else {
            res.error = v.error().message;
            detail = v.error().message;
        }
        if (!res.satisfied) {
            RuleViolation viol;
            viol.id = rule.id;
            viol.severity = rule.severity;
            viol.message = !rule.message.empty() ? rule.message : rule.messageEn;
            viol.messageEn = !rule.messageEn.empty() ? rule.messageEn : rule.message;
            viol.condition = rule.condition;
            viol.detail = detail;
            viol.text = "rule '" + rule.id + "' violated" + (viol.messageEn.empty() ? "" : ": " + viol.messageEn) + " (" + rule.condition +
                        "; " + detail + ")";
            violations_.push_back(viol);
        }
        ruleResults_.push_back(std::move(res));
    }
    report.violations = violations_;
}

// ---------------------------------------------------------------- document: project variables

namespace {

// A project set must not name a measure variable.
Status checkProjectNames(const ProjectVariablesFile& file, const std::vector<MeasureVariable>& measures) {
    for (const auto& v : file.variables) {
        for (const auto& m : measures) {
            if (m.name == v.name) return fail(ErrorCode::InvalidInput, "the project variable '" + v.name + "' repeats a measure variable");
        }
    }
    return std::monostate{};
}

}  // namespace

Status PartDocument::attachProjectVariables(ProjectVariablesFile file, std::string source) {
    if (source.empty()) source = file.name;
    if (source.empty()) return fail(ErrorCode::InvalidInput, "a project variable set needs a name or a source");
    if (auto st = file.validate(); !st) return fail(st.error().code, st.error().message);
    if (auto st = checkProjectNames(file, measureVariables_); !st) return st;
    State before = captureState();
    project_ = ProjectVariablesLink{std::move(source), std::move(file)};
    recordEdit("attach project variables", std::move(before));
    return std::monostate{};
}

Status PartDocument::detachProjectVariables() {
    if (!project_) return fail(ErrorCode::InvalidInput, "no project variables are attached");
    State before = captureState();
    project_.reset();
    pruneConfigurationColumns();
    recordEdit("detach project variables", std::move(before));
    return std::monostate{};
}

std::vector<PartDocument::ProjectVariableState> PartDocument::projectVariableValues() const {
    std::vector<ProjectVariableState> out;
    if (!project_) return out;
    for (const ProjectVariable& v : project_->file.variables) {
        ProjectVariableState s;
        s.entry.variable = v;
        s.overridden = std::any_of(variables_.begin(), variables_.end(), [&](const auto& l) { return l.first == v.name; });
        auto it = variableValues_.find(v.name);
        if (!s.overridden && it != variableValues_.end()) {
            if (it->second) s.entry.value = it->second.value();
            else s.entry.error = it->second.error().message;
        }
        out.push_back(std::move(s));
    }
    return out;
}

Result<bool> PartDocument::syncProjectVariables(const ProjectVariablesFile& current) {
    using R = Result<bool>;
    if (!project_) return R::failure(ErrorCode::InvalidInput, "no project variables are attached");
    if (project_->file.sameContent(current)) {
        if (project_->file.revision != current.revision) project_->file.revision = current.revision;
        return false;
    }
    if (auto st = current.validate(); !st) return R::failure(st.error().code, st.error().message);
    if (auto st = checkProjectNames(current, measureVariables_); !st) return R::failure(st.error().code, st.error().message);
    State before = captureState();
    project_->file = current;
    pruneConfigurationColumns();
    recordEdit("update project variables", std::move(before));
    return true;
}

}  // namespace bendcore::modeling
