// Part document: feature tree, expressions, rebuild (docs/modeling/PART_DOCUMENT.md).

#include "part_document_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/formula.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/modeling/sketch_text.hpp>

#include <Standard_Failure.hxx>
#include <BRep_Builder.hxx>
#include <TopExp.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopExp_Explorer.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <stdexcept>

namespace bendcore::modeling {

namespace fc = ::bendcore::modeling::detail;


namespace expr {

bool isIdentifier(const std::string& name) {
    if (name.empty()) return false;
    auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    if (!alpha(name[0])) return false;
    for (char c : name) {
        if (!alpha(c) && !(c >= '0' && c <= '9')) return false;
    }
    return true;
}

bool isReservedWord(const std::string& name) {
    std::string lower = name;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lower == "and" || lower == "or" || lower == "not";
}

namespace {

void collect(const formula::ASTNodePtr& node, std::set<std::string>& out) {
    if (!node) return;
    switch (node->type) {
        case formula::ASTNode::Variable: {
            std::string n = node->variable_name;
            if (!n.empty() && n[0] == '$') n.erase(0, 1);
            out.insert(n);
            break;
        }
        case formula::ASTNode::UnaryOpNode: collect(node->unary_operand, out); break;
        case formula::ASTNode::BinaryOpNode:
            collect(node->left_operand, out);
            collect(node->right_operand, out);
            break;
        case formula::ASTNode::FunctionCall:
            for (const auto& a : node->function_args) collect(a, out);
            break;
        default: break;
    }
}

}  // namespace

std::set<std::string> usedVariables(const formula::ASTNodePtr& ast) {
    std::set<std::string> out;
    collect(ast, out);
    return out;
}

Result<formula::ASTNodePtr> parse(const std::string& text) {
    try {
        auto ast = formula::FormulaParser::parse(text);
        if (!ast) return Result<formula::ASTNodePtr>::failure(ErrorCode::InvalidInput, "empty expression");
        if (std::string why = formula::validate(ast); !why.empty()) {
            return Result<formula::ASTNodePtr>::failure(ErrorCode::InvalidInput, "cannot parse '" + text + "': " + why);
        }
        return ast;
    } catch (const std::exception& e) {
        return Result<formula::ASTNodePtr>::failure(ErrorCode::InvalidInput,
                                                    "cannot parse '" + text + "': " + e.what());
    }
}

Result<double> evaluate(const std::string& text, const std::map<std::string, Result<double>>& vars) {
    auto ast = parse(text);
    if (!ast) return Result<double>::failure(ast.error().code, ast.error().message);
    formula::EvaluationContext ctx;
    for (const auto& name : usedVariables(ast.value())) {
        auto it = vars.find(name);
        if (it == vars.end()) {
            if (name == "pi") {
                ctx.variables["pi"] = M_PI;
                ctx.variables["$pi"] = M_PI;
                continue;
            }
            return Result<double>::failure(ErrorCode::InvalidInput, "unknown variable '" + name + "'");
        }
        if (!it->second) {
            return Result<double>::failure(ErrorCode::InvalidInput,
                                           "variable '" + name + "': " + it->second.error().message);
        }
        ctx.variables[name] = it->second.value();
        ctx.variables["$" + name] = it->second.value();
    }
    try {
        double v = formula::FormulaEvaluator::evaluate(ast.value(), ctx);
        if (!std::isfinite(v)) {
            return Result<double>::failure(ErrorCode::InvalidInput, "'" + text + "' is not finite");
        }
        return v;
    } catch (const std::exception& e) {
        return Result<double>::failure(ErrorCode::InvalidInput, "cannot evaluate '" + text + "': " + e.what());
    }
}

std::map<std::string, Result<double>> evaluateAll(const std::vector<std::pair<std::string, std::string>>& vars,
                                                  const std::map<std::string, Result<double>>& known) {
    std::map<std::string, std::string> exprs(vars.begin(), vars.end());
    std::map<std::string, Result<double>> values = known;
    std::map<std::string, int> mark;  // 1 visiting, 2 done
    std::function<void(const std::string&, std::vector<std::string>&)> visit =
        [&](const std::string& name, std::vector<std::string>& stack) {
            if (mark[name] == 2) return;
            if (mark[name] == 1) {
                std::string cycle;
                auto from = std::find(stack.begin(), stack.end(), name);
                for (auto it = from; it != stack.end(); ++it) cycle += *it + " -> ";
                cycle += name;
                for (auto it = from; it != stack.end(); ++it) {
                    values.insert_or_assign(*it, Result<double>::failure(ErrorCode::InvalidInput, "cyclic dependency " + cycle));
                    mark[*it] = 2;
                }
                return;
            }
            mark[name] = 1;
            stack.push_back(name);
            auto ast = parse(exprs[name]);
            if (ast) {
                for (const auto& u : usedVariables(ast.value())) {
                    if (exprs.count(u)) visit(u, stack);
                }
            }
            stack.pop_back();
            if (mark[name] == 2) return;  // marked by a cycle found below
            values.insert_or_assign(name, evaluate(exprs[name], values));
            mark[name] = 2;
        };
    for (const auto& [name, e] : vars) {
        std::vector<std::string> stack;
        visit(name, stack);
    }
    return values;
}

}  // namespace expr

namespace {

Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

bool isIdentifier(const std::string& name) { return expr::isIdentifier(name); }

void collectVariables(const formula::ASTNodePtr& ast, std::set<std::string>& out) {
    for (auto& n : expr::usedVariables(ast)) out.insert(n);
}

Result<formula::ASTNodePtr> parseExpression(const std::string& text) { return expr::parse(text); }

Result<double> evaluateWith(const std::string& text, const std::map<std::string, Result<double>>& vars) {
    return expr::evaluate(text, vars);
}

}  // namespace

void Hasher::add(double v) {
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(v));
    std::memcpy(&bits, &v, sizeof(v));
    add(bits);
}

void Hasher::add(std::uint64_t v) {
    char buf[8];
    for (int i = 0; i < 8; ++i) buf[i] = static_cast<char>((v >> (8 * i)) & 0xff);
    add(std::string_view(buf, 8));
}

const char* toString(FeatureState state) noexcept {
    switch (state) {
        case FeatureState::Ok: return "ok";
        case FeatureState::Warning: return "warning";
        case FeatureState::Error: return "error";
        case FeatureState::Suppressed: return "suppressed";
        case FeatureState::RolledBack: return "rolled-back";
    }
    return "unknown";
}

std::optional<FeatureState> featureStateFromString(std::string_view text) noexcept {
    for (FeatureState s : {FeatureState::Ok, FeatureState::Warning, FeatureState::Error, FeatureState::Suppressed,
                           FeatureState::RolledBack}) {
        if (text == toString(s)) return s;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- registry

Status FeatureRegistry::add(const std::string& type, Factory factory) {
    if (type.empty() || !factory) return fail(ErrorCode::InvalidInput, "feature type needs a name and a factory");
    if (!factories_.emplace(type, std::move(factory)).second) {
        return fail(ErrorCode::InvalidInput, "feature type '" + type + "' is already registered");
    }
    return std::monostate{};
}

std::unique_ptr<Feature> FeatureRegistry::create(const std::string& type) const {
    auto it = factories_.find(type);
    if (it == factories_.end()) return nullptr;
    return it->second();
}

std::vector<std::string> FeatureRegistry::types() const {
    std::vector<std::string> out;
    for (const auto& [t, f] : factories_) out.push_back(t);
    return out;
}

// ---------------------------------------------------------------- document


PartDocument::PartDocument(std::shared_ptr<const FeatureRegistry> registry)
    : registry_(std::move(registry)), transactions_(std::make_unique<Transactions>()) {
    if (!registry_) throw std::invalid_argument("PartDocument: registry is null");
}
PartDocument::PartDocument(PartDocument&&) noexcept = default;
PartDocument& PartDocument::operator=(PartDocument&&) noexcept = default;
PartDocument::~PartDocument() = default;

PartDocument::Node* PartDocument::node(const std::string& id) {
    for (auto& n : nodes_) {
        if (n->id == id) return n.get();
    }
    return nullptr;
}

const PartDocument::Node* PartDocument::node(const std::string& id) const {
    for (const auto& n : nodes_) {
        if (n->id == id) return n.get();
    }
    return nullptr;
}

CachedResult PartDocument::Node::snapshot() const {
    CachedResult r;
    r.hash = hash.value_or(0);
    r.state = state;
    r.messages = messages;
    r.values = values;
    r.reports = reports;
    r.output = output;
    r.tool = tool;
    r.toolMode = toolMode;
    r.toolNamed = toolNamed;
    r.sketch = sketchResult;
    r.datum = datum;
    r.curve = curve;
    r.frame = frame;
    r.meshResult = meshResult;
    r.copies = copies;
    r.orientation = orientation;
    return r;
}

void PartDocument::Node::apply(const CachedResult& r) {
    state = r.state;
    messages = r.messages;
    values = r.values;
    reports = r.reports;
    output = r.output;
    tool = r.tool;
    toolMode = r.toolMode;
    toolNamed = r.toolNamed;
    sketchResult = r.sketch;
    datum = r.datum;
    curve = r.curve;
    frame = r.frame;
    meshResult = r.meshResult;
    copies = r.copies;
    orientation = r.orientation;
    hash = r.hash;
}

void PartDocument::Node::clearResults() {
    messages.clear();
    reports.clear();
    output.reset();
    tool.Nullify();
    toolMode.reset();
    toolNamed.reset();
    sketchResult.reset();
    datum.reset();
    curve.reset();
    frame.reset();
    meshResult.reset();
    copies.clear();
    orientation = 1;
    hash.reset();
}

Status PartDocument::checkExpression(const std::string& expression) const {
    auto ast = parseExpression(expression);
    if (!ast) return fail(ast.error().code, ast.error().message);
    return std::monostate{};
}

Status PartDocument::setVariable(const std::string& name, const std::string& expression) {
    if (!isIdentifier(name) || expr::isReservedWord(name)) return fail(ErrorCode::InvalidInput, "invalid variable name '" + name + "'");
    for (const auto& m : measureVariables_) {
        if (m.name == name) return fail(ErrorCode::InvalidInput, "the name '" + name + "' is taken by a measure variable");
    }
    auto st = checkExpression(expression);
    if (!st) return st;
    State before = captureState();
    if (writeDrivenCell(ConfigurationColumnKind::Variable, name, expression)) {
        recordEdit("set variable " + name + " in configuration " + table_.active, std::move(before));
        return std::monostate{};
    }
    bool found = false;
    for (auto& [n, e] : variables_) {
        if (n == name) {
            e = expression;
            found = true;
        }
    }
    if (!found) variables_.emplace_back(name, expression);
    recordEdit("set variable " + name, std::move(before));
    return std::monostate{};
}

Status PartDocument::removeVariable(const std::string& name) {
    auto it = std::find_if(variables_.begin(), variables_.end(), [&](const auto& v) { return v.first == name; });
    if (it == variables_.end()) return fail(ErrorCode::InvalidInput, "no variable '" + name + "'");
    State before = captureState();
    variables_.erase(it);
    std::erase_if(adaptive_, [&](const AdaptiveParameter& a) { return a.variable == name; });
    removeColumns(ConfigurationColumnKind::Variable, name);
    recordEdit("remove variable " + name, std::move(before));
    return std::monostate{};
}

std::vector<std::pair<std::string, std::string>> PartDocument::variables() const { return effectiveVariables(); }

Result<double> PartDocument::variableValue(const std::string& name) const {
    auto it = variableValues_.find(name);
    if (it == variableValues_.end()) {
        return Result<double>::failure(ErrorCode::InvalidInput, "variable '" + name + "' is not evaluated");
    }
    return it->second;
}

namespace {

// Structural check of sketch data: operand indices in range, expressions parse.
Status checkSketch(const SketchData& s) {
    const int np = static_cast<int>(s.points.size());
    const int ng = static_cast<int>(s.geometry.size());
    // Group operands (block instances, derived curves): (g + 1)·kSketchGroupBase + k; whether
    // the group has that many points/entities is checked when the sketch is built.
    auto group = [&](int id) {
        const int g = id / kSketchGroupBase - 1;
        if (g < 0 || g >= ng) return false;
        const auto t = s.geometry[static_cast<std::size_t>(g)].type;
        return t == SketchGeometryType::BlockInstance || t == SketchGeometryType::Derived;
    };
    auto point = [&](int p, const std::string& where) -> Status {
        if (p >= kSketchGroupBase && group(p)) return std::monostate{};
        if (p < 0 || p >= np) return fail(ErrorCode::InvalidInput, where + ": no sketch point " + std::to_string(p));
        return std::monostate{};
    };
    auto entity = [&](int e, const std::string& where) -> Status {
        if (e > kSketchGroupBase && group(e) && e % kSketchGroupBase != 0) return std::monostate{};
        if (e < 1 || e > ng) return fail(ErrorCode::InvalidInput, where + ": no sketch entity " + std::to_string(e));
        const auto t = s.geometry[static_cast<std::size_t>(e - 1)].type;
        if (t == SketchGeometryType::Text) {
            return fail(ErrorCode::InvalidInput, where + ": sketch entity " + std::to_string(e) +
                                                     " is a text; its glyph curves cannot be constrained, constrain its anchor point");
        }
        if (t == SketchGeometryType::BlockInstance || t == SketchGeometryType::Derived) {
            return fail(ErrorCode::InvalidInput, where + ": sketch entity " + std::to_string(e) +
                                                     " is a group; reference its curves (" + std::to_string(e) + "*" +
                                                     std::to_string(kSketchGroupBase) + " + k)");
        }
        return std::monostate{};
    };
    for (std::size_t k = 0; k < s.geometry.size(); ++k) {
        const auto& g = s.geometry[k];
        const std::string where = "sketch entity " + std::to_string(k + 1);
        Status st = std::monostate{};
        switch (g.type) {
            case SketchGeometryType::Line:
                if (!(st = point(g.start, where))) return st;
                if (!(st = point(g.end, where))) return st;
                if (g.start == g.end) return fail(ErrorCode::InvalidInput, where + ": line with equal end points");
                break;
            case SketchGeometryType::Circle:
                if (!(st = point(g.center, where))) return st;
                break;
            case SketchGeometryType::Arc:
                if (!(st = point(g.center, where))) return st;
                if (!(st = point(g.start, where))) return st;
                if (!(st = point(g.end, where))) return st;
                break;
            case SketchGeometryType::Ellipse:
                if (!(st = point(g.center, where))) return st;
                if (!(st = point(g.focus, where))) return st;
                break;
            case SketchGeometryType::EllipticalArc:
                if (!(st = point(g.center, where))) return st;
                if (!(st = point(g.focus, where))) return st;
                if (!(st = point(g.start, where))) return st;
                if (!(st = point(g.end, where))) return st;
                break;
            case SketchGeometryType::BSpline:
                if (g.poles.size() < 2) return fail(ErrorCode::InvalidInput, where + ": a B-spline needs at least 2 poles");
                for (int p : g.poles) {
                    if (!(st = point(p, where))) return st;
                }
                break;
            case SketchGeometryType::InterpolatedSpline:
                if (g.poles.size() < 2) return fail(ErrorCode::InvalidInput, where + ": a spline through points needs at least 2 points");
                for (int p : g.poles) {
                    if (!(st = point(p, where))) return st;
                }
                for (const auto& t : g.tangents) {
                    if (t.index < 0 || static_cast<std::size_t>(t.index) >= g.poles.size()) {
                        return fail(ErrorCode::InvalidInput, where + ": tangent at through point #" + std::to_string(t.index) +
                                                                 " of " + std::to_string(g.poles.size()));
                    }
                }
                break;
            case SketchGeometryType::Conic:
            case SketchGeometryType::Parabola:
                if (!(st = point(g.start, where)) || !(st = point(g.control, where)) || !(st = point(g.end, where))) return st;
                break;
            case SketchGeometryType::BlockInstance:
                if (g.block < 0 || static_cast<std::size_t>(g.block) >= s.blocks.size()) {
                    return fail(ErrorCode::InvalidInput, where + ": no sketch block " + std::to_string(g.block));
                }
                if (!(st = point(g.center, where))) return st;
                break;
            case SketchGeometryType::Derived:
                if (g.derive != "silhouette" && g.derive != "section" && g.derive != "offset") {
                    return fail(ErrorCode::InvalidInput, where + ": unknown derived mode '" + g.derive + "' (silhouette, section, offset)");
                }
                break;
            case SketchGeometryType::Text:
                if (g.text.empty()) return fail(ErrorCode::InvalidInput, where + ": the text is empty");
                if (!textAlignHFromString(g.alignH)) {
                    return fail(ErrorCode::InvalidInput, where + ": unknown horizontal alignment '" + g.alignH + "' (left, center, right)");
                }
                if (!textAlignVFromString(g.alignV)) {
                    return fail(ErrorCode::InvalidInput, where + ": unknown vertical alignment '" + g.alignV + "' (bottom, middle, top)");
                }
                if (g.base >= 1) {
                    if (g.base > ng || static_cast<std::size_t>(g.base) > k) {
                        return fail(ErrorCode::InvalidInput, where + ": the base curve " + std::to_string(g.base) +
                                                                 " must be an earlier sketch entity");
                    }
                    const auto bt = s.geometry[static_cast<std::size_t>(g.base) - 1].type;
                    if (bt == SketchGeometryType::BlockInstance || bt == SketchGeometryType::Derived || bt == SketchGeometryType::Text) {
                        return fail(ErrorCode::InvalidInput, where + ": the base curve must be a plain curve, entity " + std::to_string(g.base) +
                                                                 " is a " + toString(bt));
                    }
                } else if (!(st = point(g.center, where))) {
                    return fail(ErrorCode::InvalidInput, where + ": a text needs an anchor point (center) or a base curve (base)");
                }
                break;
        }
    }
    for (std::size_t k = 0; k < s.constraints.size(); ++k) {
        const auto& c = s.constraints[k];
        const std::string where = std::string("sketch constraint ") + std::to_string(k + 1) + " (" + toString(c.type) + ")";
        Status st = std::monostate{};
        switch (c.type) {
            case SketchConstraintType::Coincident:
            case SketchConstraintType::Horizontal:
            case SketchConstraintType::Vertical:
            case SketchConstraintType::Distance:
            case SketchConstraintType::DistanceX:
            case SketchConstraintType::DistanceY:
                if (!(st = point(c.a, where)) || !(st = point(c.b, where))) return st;
                break;
            case SketchConstraintType::Radius:
            case SketchConstraintType::Diameter:
            case SketchConstraintType::ArcLength:
            case SketchConstraintType::MajorRadius:
            case SketchConstraintType::MinorRadius:
                if (!(st = entity(c.a, where))) return st;
                break;
            case SketchConstraintType::Fix:
                if (!(st = point(c.a, where))) return st;
                break;
            case SketchConstraintType::SymmetricPoint:
            case SketchConstraintType::Rotation:
                if (!(st = point(c.a, where)) || !(st = point(c.b, where)) || !(st = point(c.c, where))) return st;
                break;
            case SketchConstraintType::Tangent:
            case SketchConstraintType::Equal:
            case SketchConstraintType::Concentric:
            case SketchConstraintType::EqualMinorRadius:
                if (!(st = entity(c.a, where)) || !(st = entity(c.b, where))) return st;
                break;
            case SketchConstraintType::OffsetDistance:
                if (!(st = entity(c.a, where)) || !(st = entity(c.b, where))) return st;
                if (c.c >= 1) {
                    if (static_cast<std::size_t>(c.c) > k) {
                        return fail(ErrorCode::InvalidInput, where + ": offset dimension " + std::to_string(c.c) +
                                                                 " must be an earlier constraint");
                    }
                    if (s.constraints[static_cast<std::size_t>(c.c) - 1].type != SketchConstraintType::OffsetDistance) {
                        return fail(ErrorCode::InvalidInput, where + ": constraint " + std::to_string(c.c) + " is not an offset distance");
                    }
                }
                break;
            case SketchConstraintType::Midpoint:
            case SketchConstraintType::PointOn:
            case SketchConstraintType::PointCurveDistance:
                if (!(st = point(c.a, where)) || !(st = entity(c.b, where))) return st;
                break;
            case SketchConstraintType::Parallel:
            case SketchConstraintType::Perpendicular:
            case SketchConstraintType::EqualLength:
            case SketchConstraintType::Angle:
            case SketchConstraintType::EqualRadius:
                if (!(st = entity(c.a, where)) || !(st = entity(c.b, where))) return st;
                break;
            case SketchConstraintType::PointOnLine:
            case SketchConstraintType::PointOnCircle:
                if (!(st = point(c.a, where)) || !(st = entity(c.b, where))) return st;
                break;
            case SketchConstraintType::Symmetric:
                if (!(st = point(c.a, where)) || !(st = point(c.b, where)) || !(st = entity(c.c, where))) return st;
                break;
            case SketchConstraintType::Collinear:
            case SketchConstraintType::EqualCurvature:
            case SketchConstraintType::CurvatureContinuous:
                if (!(st = entity(c.a, where)) || !(st = entity(c.b, where))) return st;
                break;
            case SketchConstraintType::CurveLength:
                if (!(st = entity(c.a, where))) return st;
                break;
            case SketchConstraintType::AxisAngle:
                if (!(st = entity(c.a, where))) return st;
                if (c.b > 1) return fail(ErrorCode::InvalidInput, where + ": axis must be 0 (X) or 1 (Y)");
                break;
            case SketchConstraintType::QuadrantDistance:
                if (!(st = point(c.a, where)) || !(st = entity(c.b, where))) return st;
                if (c.c < 0 || c.c > 3) return fail(ErrorCode::InvalidInput, where + ": quadrant must be 0..3 (+X, +Y, -X, -Y)");
                break;
        }
    }
    for (SketchEntityId r : s.regions) {
        if (r < 1 || static_cast<int>(r) > ng) {
            return fail(ErrorCode::InvalidInput, "region selection: no sketch entity " + std::to_string(r));
        }
    }
    for (const std::string* e : sketchExpressions(s)) {
        auto ast = parseExpression(*e);
        if (!ast) return fail(ast.error().code, "sketch: " + ast.error().message);
    }
    return std::monostate{};
}

// Table against its spec: columns, row width, row limit; returns the table with the spec's
// columns filled in when the given one has none.
Result<FeatureTable> checkedTable(const TableSpec& spec, FeatureTable table, const std::string& type) {
    using R = Result<FeatureTable>;
    const std::string where = type + " table '" + spec.name + "'";
    if (table.columns.empty()) table.columns = spec.columns;
    if (!spec.freeColumns) {
        // Any subset of the spec's columns, each once, in any order; a missing column reads as "not set".
        std::set<std::string> seen;
        bool ok = true;
        for (const auto& c : table.columns)
            ok = ok && std::find(spec.columns.begin(), spec.columns.end(), c) != spec.columns.end() && seen.insert(c).second;
        if (!ok) {
            std::string expected;
            for (const auto& c : spec.columns) expected += (expected.empty() ? "" : ", ") + c;
            return R::failure(ErrorCode::InvalidInput, where + ": the columns must be among " + expected + ", each once");
        }
    } else {
        std::set<std::string> seen;
        for (const auto& c : table.columns) {
            if (!expr::isIdentifier(c)) return R::failure(ErrorCode::InvalidInput, where + ": '" + c + "' is not a valid column name");
            if (!seen.insert(c).second) return R::failure(ErrorCode::InvalidInput, where + ": column '" + c + "' is repeated");
        }
    }
    if (table.rows.size() > spec.maxRows)
        return R::failure(ErrorCode::InvalidInput, where + " has " + std::to_string(table.rows.size()) + " rows, the limit is " +
                                                       std::to_string(spec.maxRows));
    for (std::size_t r = 0; r < table.rows.size(); ++r) {
        if (table.rows[r].size() != table.columns.size())
            return R::failure(ErrorCode::InvalidInput, where + ", row " + std::to_string(r + 1) + " has " +
                                                           std::to_string(table.rows[r].size()) + " cells, expected " +
                                                           std::to_string(table.columns.size()));
    }
    return table;
}

// A value of an option: one of the listed ones, or any single line of a free-text option.
bool optionValueAllowed(const OptionSpec& spec, const std::string& value) {
    if (spec.freeText) return value.find_first_of("\r\n") == std::string::npos;
    return std::find(spec.allowed.begin(), spec.allowed.end(), value) != spec.allowed.end();
}

}  // namespace

Result<std::string> PartDocument::addFeature(FeatureSpec spec, std::optional<std::size_t> position) {
    auto feature = registry_->create(spec.type);
    if (!feature) return Result<std::string>::failure(ErrorCode::Unsupported, "unknown feature type '" + spec.type + "'");
    auto n = std::make_unique<Node>();
    if (spec.id.empty()) {
        for (int k = 1;; ++k) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%03d", k);
            std::string candidate = spec.type + buf;
            if (!node(candidate)) {
                spec.id = candidate;
                break;
            }
        }
    } else if (node(spec.id)) {
        return Result<std::string>::failure(ErrorCode::InvalidInput, "feature id '" + spec.id + "' already exists");
    }
    if (!isIdentifier(spec.id)) {
        return Result<std::string>::failure(ErrorCode::InvalidInput, "invalid feature id '" + spec.id + "'");
    }
    for (const auto& p : feature->parameterSpecs()) n->parameters[p.name] = p.defaultExpression;
    for (const auto& [name, expr] : spec.parameters) {
        if (n->parameters.count(name) == 0) {
            return Result<std::string>::failure(ErrorCode::InvalidInput,
                                                spec.type + " has no parameter '" + name + "'");
        }
        auto st = checkExpression(expr);
        if (!st) return Result<std::string>::failure(st.error().code, name + ": " + st.error().message);
        n->parameters[name] = expr;
    }
    for (const auto& o : feature->optionSpecs()) n->options[o.name] = o.allowed.front();
    for (const auto& [name, value] : spec.options) {
        const auto specs = feature->optionSpecs();
        auto it = std::find_if(specs.begin(), specs.end(), [&](const OptionSpec& o) { return o.name == name; });
        if (it == specs.end() || !optionValueAllowed(*it, value)) {
            return Result<std::string>::failure(ErrorCode::InvalidInput,
                                                "invalid option " + name + "='" + value + "' for " + spec.type);
        }
        n->options[name] = value;
    }
    const auto tableSpecs = feature->tableSpecs();
    for (const auto& t : tableSpecs) n->tables[t.name] = FeatureTable{t.columns, {}};
    for (auto& [name, table] : spec.tables) {
        auto it = std::find_if(tableSpecs.begin(), tableSpecs.end(), [&](const TableSpec& t) { return t.name == name; });
        if (it == tableSpecs.end()) return Result<std::string>::failure(ErrorCode::InvalidInput, spec.type + " has no table '" + name + "'");
        auto checked = checkedTable(*it, std::move(table), spec.type);
        if (!checked) return Result<std::string>::failure(checked.error().code, checked.error().message);
        for (const auto& row : checked.value().rows)
            for (const auto& cell : row) {
                if (cell.empty()) continue;
                auto st = checkExpression(cell);
                if (!st) return Result<std::string>::failure(st.error().code, spec.type + " table '" + name + "': " + st.error().message);
            }
        n->tables[name] = std::move(checked).value();
    }
    for (const auto& slot : feature->referenceSlots()) n->references[slot.name] = {};
    for (auto& [slot, refs] : spec.references) {
        if (n->references.count(slot) == 0) {
            return Result<std::string>::failure(ErrorCode::InvalidInput, spec.type + " has no reference slot '" + slot + "'");
        }
        n->references[slot] = std::move(refs);
    }
    const auto linkSlots = feature->linkSlots();
    for (const auto& [slot, target] : spec.links) {
        auto it = std::find_if(linkSlots.begin(), linkSlots.end(), [&](const LinkSlot& l) { return l.name == slot; });
        if (it == linkSlots.end()) {
            return Result<std::string>::failure(ErrorCode::InvalidInput, spec.type + " has no link slot '" + slot + "'");
        }
        if (!target.empty()) n->links[slot] = target;
    }
    if (feature->hasSketchData()) {
        n->sketch = spec.sketch ? std::move(*spec.sketch) : SketchData{};
        auto st = checkSketch(*n->sketch);
        if (!st) return Result<std::string>::failure(st.error().code, st.error().message);
    } else if (spec.sketch) {
        return Result<std::string>::failure(ErrorCode::InvalidInput, spec.type + " does not take sketch data");
    }
    if (feature->hasSketch3DData()) {
        n->sketch3d = spec.sketch3d ? std::move(*spec.sketch3d) : Sketch3DData{};
        auto st = checkSketch3D(*n->sketch3d);
        if (!st) return Result<std::string>::failure(st.error().code, st.error().message);
        for (const std::string* e : sketch3dExpressions(*n->sketch3d)) {
            auto ck = checkExpression(*e);
            if (!ck) return Result<std::string>::failure(ck.error().code, "3D sketch: " + ck.error().message);
        }
    } else if (spec.sketch3d) {
        return Result<std::string>::failure(ErrorCode::InvalidInput, spec.type + " does not take 3D sketch data");
    }
    n->id = spec.id;
    n->type = spec.type;
    n->label = spec.label.empty() ? spec.id : spec.label;
    n->suppressed = spec.suppressed;
    n->feature = std::move(feature);

    State before = captureState();
    std::size_t at = nodes_.size();
    if (position) {
        at = std::min(*position, nodes_.size());
    } else if (rollback_) {
        at = std::min(*rollback_, nodes_.size());
    }
    if (rollback_ && at <= *rollback_) ++*rollback_;
    std::string id = n->id;
    nodes_.insert(nodes_.begin() + static_cast<std::ptrdiff_t>(at), std::move(n));
    recordEdit("add " + id, std::move(before));
    return id;
}

Status PartDocument::removeFeature(const std::string& id) {
    auto idx = indexOf(id);
    if (!idx) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    State before = captureState();
    nodes_.erase(nodes_.begin() + static_cast<std::ptrdiff_t>(*idx));
    if (rollback_ && *idx < *rollback_) --*rollback_;
    removeColumns(ConfigurationColumnKind::Suppression, id);
    std::erase_if(seriesLinks_, [&](const SavedSeriesLink& l) { return l.feature == id; });
    recordEdit("remove " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::setSeriesLink(const std::string& feature, const std::string& series, const std::string& role) {
    if (!indexOf(feature)) return fail(ErrorCode::InvalidInput, "no feature '" + feature + "'");
    if (series.empty() || (role != "clearance" && role != "tapped"))
        return fail(ErrorCode::InvalidInput, "a hole series link needs a series id and the role clearance or tapped");
    State before = captureState();
    std::erase_if(seriesLinks_, [&](const SavedSeriesLink& l) { return l.feature == feature; });
    seriesLinks_.push_back({feature, series, role});
    recordEdit("link " + feature + " to " + series, std::move(before));
    return std::monostate{};
}

Status PartDocument::moveFeature(const std::string& id, std::size_t newIndex) {
    auto idx = indexOf(id);
    if (!idx) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    if (newIndex >= nodes_.size()) {
        return fail(ErrorCode::InvalidInput, "index " + std::to_string(newIndex) + " is out of range");
    }
    State before = captureState();
    auto n = std::move(nodes_[*idx]);
    nodes_.erase(nodes_.begin() + static_cast<std::ptrdiff_t>(*idx));
    nodes_.insert(nodes_.begin() + static_cast<std::ptrdiff_t>(newIndex), std::move(n));
    recordEdit("move " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::setSuppressed(const std::string& id, bool suppressed) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    State before = captureState();
    if (writeDrivenCell(ConfigurationColumnKind::Suppression, id, suppressed ? "1" : "0")) {
        recordEdit((suppressed ? "suppress " : "unsuppress ") + id + " in configuration " + table_.active,
                   std::move(before));
        return std::monostate{};
    }
    n->suppressed = suppressed;
    recordEdit((suppressed ? "suppress " : "unsuppress ") + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::setParameter(const std::string& id, const std::string& name, const std::string& expression) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    if (n->parameters.count(name) == 0) return fail(ErrorCode::InvalidInput, n->type + " has no parameter '" + name + "'");
    auto st = checkExpression(expression);
    if (!st) return st;
    State before = captureState();
    n->parameters[name] = expression;
    recordEdit("set " + id + "." + name, std::move(before));
    return std::monostate{};
}

Status PartDocument::setReferences(const std::string& id, const std::string& slot, std::vector<TopoReference> refs) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    if (n->references.count(slot) == 0) return fail(ErrorCode::InvalidInput, n->type + " has no reference slot '" + slot + "'");
    State before = captureState();
    n->references[slot] = std::move(refs);
    recordEdit("set references " + id + "." + slot, std::move(before));
    return std::monostate{};
}

Status PartDocument::setOption(const std::string& id, const std::string& name, const std::string& value) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    for (const auto& o : n->feature->optionSpecs()) {
        if (o.name == name && optionValueAllowed(o, value)) {
            State before = captureState();
            n->options[name] = value;
            recordEdit("set " + id + "." + name, std::move(before));
            return std::monostate{};
        }
    }
    return fail(ErrorCode::InvalidInput, "invalid option " + name + "='" + value + "' for " + n->type);
}

Status PartDocument::setLink(const std::string& id, const std::string& slot, const std::string& target) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    const auto slots = n->feature->linkSlots();
    if (std::none_of(slots.begin(), slots.end(), [&](const LinkSlot& l) { return l.name == slot; })) {
        return fail(ErrorCode::InvalidInput, n->type + " has no link slot '" + slot + "'");
    }
    State before = captureState();
    if (target.empty()) {
        n->links.erase(slot);
    } else {
        n->links[slot] = target;
    }
    recordEdit("link " + id + "." + slot, std::move(before));
    return std::monostate{};
}

Status PartDocument::setTable(const std::string& id, const std::string& name, FeatureTable table) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    const auto specs = n->feature->tableSpecs();
    auto it = std::find_if(specs.begin(), specs.end(), [&](const TableSpec& t) { return t.name == name; });
    if (it == specs.end()) return fail(ErrorCode::InvalidInput, n->type + " has no table '" + name + "'");
    auto checked = checkedTable(*it, std::move(table), n->type);
    if (!checked) return fail(checked.error().code, checked.error().message);
    for (const auto& row : checked.value().rows)
        for (const auto& cell : row) {
            if (cell.empty()) continue;
            auto st = checkExpression(cell);
            if (!st) return fail(st.error().code, n->type + " table '" + name + "': " + st.error().message);
        }
    State before = captureState();
    n->tables[name] = std::move(checked).value();
    recordEdit("set table " + id + "." + name, std::move(before));
    return std::monostate{};
}

Status PartDocument::setSketch(const std::string& id, SketchData sketch) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    if (!n->feature->hasSketchData()) return fail(ErrorCode::InvalidInput, n->type + " does not take sketch data");
    auto st = checkSketch(sketch);
    if (!st) return st;
    State before = captureState();
    n->sketch = std::move(sketch);
    recordEdit("edit sketch " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::setSketch3D(const std::string& id, Sketch3DData sketch) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    if (!n->feature->hasSketch3DData()) return fail(ErrorCode::InvalidInput, n->type + " does not take 3D sketch data");
    auto st = checkSketch3D(sketch);
    if (!st) return fail(st.error().code, st.error().message);
    for (const std::string* e : sketch3dExpressions(sketch)) {
        auto ck = checkExpression(*e);
        if (!ck) return fail(ck.error().code, "3D sketch: " + ck.error().message);
    }
    State before = captureState();
    n->sketch3d = std::move(sketch);
    recordEdit("edit 3D sketch " + id, std::move(before));
    return std::monostate{};
}

Result<Sketch3DSolved> PartDocument::solveSketch3DDraft(const Sketch3DData& data,
                                                         const std::map<std::string, std::vector<TopoReference>>& references,
                                                         const std::string& beforeId) const {
    using R = Result<Sketch3DSolved>;
    std::vector<double> values;
    for (const std::string* e : sketch3dExpressions(data)) {
        auto v = evaluateWith(*e, variableValues_);
        if (!v) return R::failure(ErrorCode::InvalidInput, "3D sketch expression '" + *e + "': " + v.error().message);
        values.push_back(v.value());
    }
    NamedShape body;
    if (beforeId.empty()) {
        body = finalShape();
    } else {
        auto in = inputOf(beforeId);
        if (!in) return R::failure(in.error().code, in.error().message);
        body = std::move(in).value();
    }
    Sketch3DModel model;
    for (const auto& [slot, list] : references) {
        std::vector<TopoDS_Shape>* out = slot == "vertices" ? &model.vertices : slot == "edges" ? &model.edges
                                         : slot == "faces"  ? &model.faces : nullptr;
        if (!out) return R::failure(ErrorCode::InvalidInput, "3D sketch has no reference slot '" + slot + "'");
        for (const auto& ref : list) {
            if (body.isNull()) return R::failure(ErrorCode::InvalidInput, "there is no body to attach the 3D sketch to");
            const Resolution r = resolveReference(ref, body);
            if (r.method == ResolveMethod::Broken) return R::failure(ErrorCode::InvalidInput, "broken reference '" + ref.name + "': " + r.detail);
            for (std::size_t idx : r.indices) out->push_back(body.element(ref.kind, idx));
        }
    }
    return solveSketch3D(data, values, model, false);
}

Status PartDocument::setLabel(const std::string& id, const std::string& label) {
    Node* n = node(id);
    if (!n) return fail(ErrorCode::InvalidInput, "no feature '" + id + "'");
    State before = captureState();
    n->label = label.empty() ? n->id : label;
    recordEdit("rename " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::setRollback(std::optional<std::size_t> position) {
    if (position && *position > nodes_.size()) {
        return fail(ErrorCode::InvalidInput, "rollback position " + std::to_string(*position) + " is out of range");
    }
    State before = captureState();
    rollback_ = position;
    recordEdit("rollback", std::move(before));
    return std::monostate{};
}

std::size_t PartDocument::size() const noexcept { return nodes_.size(); }

std::vector<std::string> PartDocument::featureIds() const {
    std::vector<std::string> ids;
    for (const auto& n : nodes_) ids.push_back(n->id);
    return ids;
}

std::optional<std::size_t> PartDocument::indexOf(const std::string& id) const {
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        if (nodes_[i]->id == id) return i;
    }
    return std::nullopt;
}

Result<FeatureInfo> PartDocument::feature(const std::string& id) const {
    const Node* n = node(id);
    if (!n) return Result<FeatureInfo>::failure(ErrorCode::InvalidInput, "no feature '" + id + "'");
    FeatureInfo info;
    info.id = n->id;
    info.type = n->type;
    info.label = n->label;
    info.suppressed = effectiveSuppressed(*n);
    info.state = n->state;
    info.messages = n->messages;
    info.parameters = n->parameters;
    info.values = n->values;
    info.references = n->references;
    info.options = n->options;
    info.referenceReports = n->reports;
    info.output = n->output;
    info.links = n->links;
    info.tables = n->tables;
    info.sketch = n->sketch;
    info.sketch3d = n->sketch3d;
    info.sketchResult = n->sketchResult;
    info.datum = n->datum;
    info.curve = n->curve;
    info.frame = n->frame;
    info.meshResult = n->meshResult;
    info.tool = n->tool;
    info.copies = n->copies;
    info.orientation = n->orientation;
    return info;
}

Result<NamedShape> PartDocument::inputOf(const std::string& id) const {
    auto idx = indexOf(id);
    if (!idx) return Result<NamedShape>::failure(ErrorCode::InvalidInput, "no feature '" + id + "'");
    for (std::size_t i = *idx; i-- > 0;) {
        if (nodes_[i]->output) return *nodes_[i]->output;
    }
    return NamedShape{};
}

NamedShape PartDocument::finalShape() const {
    std::size_t end = rollback_ ? std::min(*rollback_, nodes_.size()) : nodes_.size();
    for (std::size_t i = end; i-- > 0;) {
        if (nodes_[i]->output) return *nodes_[i]->output;
    }
    return NamedShape{};
}

std::vector<BodyInfo> PartDocument::bodies() const {
    const NamedShape s = finalShape();
    std::vector<BodyInfo> out;
    for (std::size_t i = 0; i < s.bodyCount(); ++i) {
        BodyInfo b;
        b.name = s.bodyName(i);
        b.volume = fc::volumeOf(s.body(i));
        for (TopExp_Explorer ex(s.body(i), TopAbs_FACE); ex.More(); ex.Next()) ++b.faces;
        out.push_back(std::move(b));
    }
    return out;
}

std::vector<ThreadInfo> threadsOf(const NamedShape& shape) {
    std::vector<ThreadInfo> out;
    for (std::size_t i = 0; i < shape.count(ElementKind::Face); ++i) {
        const ElementRecord& r = shape.record(ElementKind::Face, i);
        if (std::none_of(r.attributes.begin(), r.attributes.end(),
                         [](const auto& kv) { return kv.first.rfind("thread.", 0) == 0; }))
            continue;
        auto spec = threadFromAttributes(r.attributes);
        if (!spec) continue;
        ThreadInfo t;
        t.face = i;
        t.name = r.name;
        if (auto b = shape.bodyOf(shape.element(ElementKind::Face, i))) t.body = shape.bodyName(*b);
        t.thread = std::move(spec).value();
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<GearInfo> gearsOf(const NamedShape& shape) {
    std::vector<GearInfo> out;
    std::vector<ElementAttributes> keys;
    for (std::size_t i = 0; i < shape.count(ElementKind::Face); ++i) {
        const ElementRecord& r = shape.record(ElementKind::Face, i);
        if (std::none_of(r.attributes.begin(), r.attributes.end(),
                         [](const auto& kv) { return kv.first.rfind("gear.", 0) == 0; }))
            continue;
        ElementAttributes key;
        for (const auto& kv : r.attributes)
            if (kv.first.rfind("gear.", 0) == 0) key.push_back(kv);
        std::sort(key.begin(), key.end());
        auto it = std::find(keys.begin(), keys.end(), key);
        if (it == keys.end()) {
            auto spec = gearFromAttributes(key);
            if (!spec) continue;
            GearInfo g;
            g.gear = std::move(spec).value();
            if (auto b = shape.bodyOf(shape.element(ElementKind::Face, i))) g.body = shape.bodyName(*b);
            keys.push_back(key);
            out.push_back(std::move(g));
            it = keys.end() - 1;
        }
        GearInfo& g = out[static_cast<std::size_t>(it - keys.begin())];
        g.faces.push_back(i);
        g.names.push_back(r.name);
    }
    return out;
}

Result<TopoReference> makeBodyReference(const NamedShape& shape, std::string_view bodyName) {
    auto b = shape.findBody(bodyName);
    if (!b) return Result<TopoReference>::failure(ErrorCode::InvalidInput, "no body named '" + std::string(bodyName) + "'");
    std::optional<std::size_t> best;
    for (TopExp_Explorer ex(shape.body(*b), TopAbs_FACE); ex.More(); ex.Next()) {
        auto i = shape.indexOf(ElementKind::Face, ex.Current());
        if (i && (!best || shape.record(ElementKind::Face, *i).name < shape.record(ElementKind::Face, *best).name)) best = i;
    }
    if (!best) return Result<TopoReference>::failure(ErrorCode::InvalidInput, "body '" + std::string(bodyName) + "' has no faces");
    return makeReference(shape, shape.element(ElementKind::Face, *best));
}

// The surface area of a result that is one solid without free faces is the sum of its face signatures
// (each is the area integral of one face): the next boolean operation takes it as the known area of its
// argument instead of integrating the whole body again.
void rememberAreaFromNames(const TopoDS_Shape& result, const NamedShape& named, double volume) {
    if (named.bodyCount() != 1 || named.surfaceCount() != 0 || !(volume > 0.0)) return;
    double area = 0.0;
    for (const ElementRecord& r : named.records(ElementKind::Face)) {
        if (!r.signature.valid) return;
        area += r.signature.size;
    }
    fc::rememberFacts(result, fc::ShapeFacts{false, false, std::nullopt, kernel::BooleanInputMass{volume, area}});
}

// ---------------------------------------------------------------- tool naming

Result<NamedShape> nameTool(const std::string& featureId, const TopoDS_Shape& tool, const NamedShape* known) {
    struct Item {
        TopoDS_Shape face;
        GeometricSignature sig;
    };
    std::vector<Item> faces;
    kernel::ShapeIndexMap map;
    TopExp::MapShapes(tool, TopAbs_FACE, map);
    for (int i = 1; i <= map.Extent(); ++i) {
        // A face that the feature result holds as well (a tool that is the result itself, faces that
        // an operation passed on) has its signature already.
        if (known && !known->isNull()) {
            if (auto at = known->indexOf(ElementKind::Face, map.FindKey(i));
                at && known->element(ElementKind::Face, *at).IsEqual(map.FindKey(i)) &&
                known->record(ElementKind::Face, *at).signature.valid) {
                faces.push_back({map.FindKey(i), known->record(ElementKind::Face, *at).signature});
                continue;
            }
        }
        auto sig = computeSignature(map.FindKey(i));
        if (!sig) return Result<NamedShape>::failure(sig.error().code, sig.error().message);
        faces.push_back({map.FindKey(i), std::move(sig).value()});
    }
    auto cmp = [](double a, double b) { return std::abs(a - b) <= 1e-6 ? 0 : (a < b ? -1 : 1); };
    std::stable_sort(faces.begin(), faces.end(), [&](const Item& x, const Item& y) {
        if (x.sig.geometry != y.sig.geometry) return x.sig.geometry < y.sig.geometry;
        for (int k = 0; k < 3; ++k) {
            if (int c = cmp(x.sig.direction[k], y.sig.direction[k])) return c < 0;
        }
        if (int c = cmp(x.sig.radius, y.sig.radius)) return c < 0;
        for (int k = 0; k < 3; ++k) {
            if (int c = cmp(x.sig.center[k], y.sig.center[k])) return c < 0;
        }
        return cmp(x.sig.size, y.sig.size) < 0;
    });
    NamingRequest req;
    req.featureId = featureId;
    req.result = tool;
    if (known) req.signatureHints.push_back(known);
    for (std::size_t k = 0; k < faces.size(); ++k) req.roles.push_back({faces[k].face, "Tool.F" + std::to_string(k + 1)});
    return buildNamedShape(req);
}

// ---------------------------------------------------------------- rebuild

namespace {

void hashSketch(Hasher& h, const SketchData& s) {
    h.add(std::uint64_t(s.points.size()));
    for (const auto& p : s.points) h.add(p.fixed ? "fixed" : "free");
    h.add(std::uint64_t(s.geometry.size()));
    for (const auto& g : s.geometry) {
        h.add(toString(g.type));
        for (int v : {g.start, g.end, g.center, g.projection, g.focus}) h.add(std::uint64_t(static_cast<std::int64_t>(v)));
        for (int v : g.poles) h.add(std::uint64_t(static_cast<std::int64_t>(v)));
        h.add(std::uint64_t(static_cast<std::int64_t>(g.degree)));
        for (double v : g.knots) h.add(v);
        for (int v : g.multiplicities) h.add(std::uint64_t(static_cast<std::int64_t>(v)));
        for (double v : g.weights) h.add(v);
        h.add(g.periodic ? "periodic" : "open");
        h.add(g.counterClockwise ? "ccw" : "cw");
        h.add(g.construction ? "construction" : "profile");
        if (g.type == SketchGeometryType::Text) {
            // The strings of a text are not numeric sketch values: they must change the node's key.
            h.add(g.text);
            h.add(g.font);
            h.add(g.alignH);
            h.add(g.alignV);
            h.add(std::uint64_t(static_cast<std::int64_t>(g.base)));
        }
    }
    h.add(std::uint64_t(s.constraints.size()));
    for (const auto& c : s.constraints) {
        h.add(toString(c.type));
        for (int v : {c.a, c.b, c.c}) h.add(std::uint64_t(static_cast<std::int64_t>(v)));
        h.add(c.driven ? "driven" : "driving");
    }
    h.add(std::uint64_t(s.regions.size()));
    for (SketchEntityId r : s.regions) h.add(std::uint64_t(r));
}

}  // namespace

namespace {

// A node that works with the surface bodies of the part itself: a feature of the surface kind or one whose
// option "result" is "surface". The other nodes are solid operations.
bool surfaceAware(const Feature& feature, const std::map<std::string, std::string>& options) {
    if (feature.usesSurfaceBodies()) return true;
    const auto it = options.find("result");
    return it != options.end() && it->second == "surface";
}

// The shape a solid operation made, with the surface bodies of its input back in (unchanged, so that
// their element names pass through the naming as unchanged elements).
TopoDS_Shape withSurfaceBodies(const TopoDS_Shape& result, const NamedShape& input) {
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    if (result.ShapeType() == TopAbs_COMPOUND) {
        for (TopoDS_Iterator it(result); it.More(); it.Next()) b.Add(c, it.Value());
    } else {
        b.Add(c, result);
    }
    for (std::size_t i = 0; i < input.surfaceCount(); ++i) b.Add(c, input.surface(i));
    return c;
}

}  // namespace

RebuildReport PartDocument::rebuild() {
    RebuildReport report;
    const auto allVariables = effectiveAllVariables();
    const std::size_t limit = rollback_ ? std::min(*rollback_, nodes_.size()) : nodes_.size();

    // Measure variables are known only after the feature they measure; the variables that use
    // them ("late" ones) are evaluated at that point. Everything else is evaluated up front.
    std::map<std::string, const MeasureVariable*> measures;
    std::map<std::string, std::size_t> measureAt;  // measure variable -> index of the feature measured
    std::set<std::string> measureDone;
    measureErrors_.clear();
    measureAfter_.clear();
    for (const auto& m : measureVariables_) measures[m.name] = &m;
    std::map<std::string, std::string> lateExpr;                // late variable -> expression
    std::map<std::string, std::set<std::string>> lateMeasures;  // late variable -> measure variables it needs
    std::map<std::string, std::string> lateChain;               // late variable -> "variable 'v' -> ... -> measurement 'm'"
    {
        std::map<std::string, std::set<std::string>> uses;
        for (const auto& [name, e] : allVariables) {
            auto ast = expr::parse(e);
            if (ast) uses[name] = expr::usedVariables(ast.value());
        }
        for (bool changed = true; changed;) {
            changed = false;
            for (const auto& [name, e] : allVariables) {
                auto it = uses.find(name);
                if (it == uses.end()) continue;
                for (const std::string& u : it->second) {
                    if (u == name) continue;
                    std::set<std::string> single;
                    const std::set<std::string>* need = nullptr;
                    std::string chain;
                    if (measures.count(u)) {
                        single.insert(u);
                        need = &single;
                        chain = "measurement '" + u + "'";
                    } else if (lateMeasures.count(u)) {
                        need = &lateMeasures[u];
                        chain = lateChain[u];
                    } else {
                        continue;
                    }
                    auto& have = lateMeasures[name];
                    const std::size_t before = have.size();
                    have.insert(need->begin(), need->end());
                    if (!lateExpr.count(name)) {
                        lateExpr[name] = e;
                        lateChain[name] = "variable '" + name + "' -> " + chain;
                        changed = true;
                    } else if (have.size() != before) {
                        changed = true;
                    }
                }
            }
        }
    }
    {
        std::vector<std::pair<std::string, std::string>> early;
        for (const auto& v : allVariables) {
            if (!lateExpr.count(v.first)) early.push_back(v);
        }
        variableValues_ = expr::evaluateAll(early);
    }
    for (const auto& m : measureVariables_) {
        std::string why;
        if (m.after.empty()) {
            if (limit == 0) why = "the part has no features";
            else measureAt[m.name] = limit - 1;
        } else if (auto idx = indexOf(m.after)) {
            if (*idx >= limit) why = "feature '" + m.after + "' is rolled back";
            else measureAt[m.name] = *idx;
        } else {
            why = "there is no feature '" + m.after + "'";
        }
        if (!why.empty()) {
            measureErrors_[m.name] = why;
            variableValues_.insert_or_assign(m.name, Result<double>::failure(ErrorCode::InvalidInput, why));
            measureDone.insert(m.name);
        }
    }
    std::set<std::string> lateDone;

    auto computeMeasure = [&](const MeasureVariable& m, std::size_t at) -> Result<double> {
        std::shared_ptr<const NamedShape> shape;
        for (std::size_t j = at + 1; j-- > 0;) {
            const Node& n = *nodes_[j];
            if (n.output && (n.state == FeatureState::Ok || n.state == FeatureState::Warning)) {
                shape = n.output;
                measureAfter_[m.name] = n.id;
                break;
            }
        }
        if (!shape || shape->isNull()) {
            return Result<double>::failure(ErrorCode::InvalidInput,
                                           "there is no solid " + (m.after.empty() ? std::string("in the part") : "up to feature '" + m.after + "'"));
        }
        return measureValue(m, *shape, effectiveProperties().density);
    };
    // All features before index i are built: measure the variables that wait for them and
    // evaluate the variables that needed those.
    auto advanceTo = [&](std::size_t i) {
        for (const auto& [name, m] : measures) {
            if (measureDone.count(name) || !measureAt.count(name) || measureAt[name] >= i) continue;
            auto v = computeMeasure(*m, measureAt[name]);
            if (!v) measureErrors_[name] = v.error().message;
            variableValues_.insert_or_assign(name, std::move(v));
            measureDone.insert(name);
        }
        std::vector<std::pair<std::string, std::string>> ready;
        for (const auto& [name, e] : lateExpr) {
            if (lateDone.count(name)) continue;
            const auto& need = lateMeasures[name];
            if (std::all_of(need.begin(), need.end(), [&](const std::string& m) { return measureDone.count(m) > 0; })) {
                ready.emplace_back(name, e);
            }
        }
        if (ready.empty()) return;
        auto vals = expr::evaluateAll(ready, variableValues_);
        for (const auto& [name, e] : ready) {
            variableValues_.insert_or_assign(name, vals.at(name));
            lateDone.insert(name);
        }
    };
    // What a feature at index i sees of a measure that is not available to it: the chain of the cycle.
    auto markPending = [&](std::size_t i) {
        const std::string& f = nodes_[i]->id;
        auto cycle = [&](const std::string& through, const std::string& m) {
            const std::string& x = nodes_[measureAt[m]]->id;
            std::string chain = "cyclic dependency feature '" + f + "' -> " + through + " -> feature '" + x + "'";
            if (x != f) chain += " -> feature '" + f + "'";
            return chain;
        };
        for (const auto& [name, m] : measures) {
            if (measureDone.count(name) || !measureAt.count(name)) continue;
            variableValues_.insert_or_assign(
                name, Result<double>::failure(ErrorCode::InvalidInput,
                                              cycle("measurement '" + name + "' (" + toString(m->quantity) + " after feature '" +
                                                        nodes_[measureAt[name]]->id + "')",
                                                    name)));
        }
        for (const auto& [name, e] : lateExpr) {
            if (lateDone.count(name)) continue;
            // The first measure still missing names the cycle.
            std::string missing;
            for (const std::string& m : lateMeasures[name]) {
                if (!measureDone.count(m)) {
                    missing = m;
                    break;
                }
            }
            if (missing.empty()) continue;
            variableValues_.insert_or_assign(
                name, Result<double>::failure(ErrorCode::InvalidInput, cycle(lateChain[name], missing)));
        }
    };

    auto empty = std::make_shared<const NamedShape>();
    std::shared_ptr<const NamedShape> current = empty;
    std::uint64_t chain = 0x62656e64636f7265ULL;  // "bendcore"
    // The body each node saw at this rebuild: the variational pattern runs its source again on it.
    std::vector<std::shared_ptr<const NamedShape>> inputAt(nodes_.size());

    // Tables of a node with their cells evaluated; a cell that does not evaluate is reported
    // (at most a few per table) and counts as empty.
    auto evaluateTables = [&](const Node& node, std::vector<std::string>& errors) {
        std::map<std::string, EvaluatedTable> out;
        for (const auto& [name, table] : node.tables) {
            EvaluatedTable et;
            et.columns = table.columns;
            int reported = 0;
            for (std::size_t r = 0; r < table.rows.size(); ++r) {
                std::vector<std::optional<double>> row;
                for (std::size_t c = 0; c < table.rows[r].size(); ++c) {
                    const std::string& cell = table.rows[r][c];
                    if (cell.empty()) {
                        row.emplace_back();
                        continue;
                    }
                    auto v = evaluateWith(cell, variableValues_);
                    if (v) {
                        row.emplace_back(v.value());
                    } else {
                        row.emplace_back();
                        if (++reported <= 3)
                            errors.push_back("table '" + name + "', row " + std::to_string(r + 1) + ", column '" + table.columns[c] +
                                             "' = '" + cell + "': " + v.error().message);
                    }
                }
                et.rows.push_back(std::move(row));
            }
            if (reported > 3) errors.push_back("table '" + name + "': " + std::to_string(reported - 3) + " more cells do not evaluate");
            out[name] = std::move(et);
        }
        return out;
    };

    // Document variables used by the expression options of a feature (the equation of a curve):
    // syntax errors and variables without a value are reported, the free variables are skipped.
    auto expressionVariables = [&](const Node& node, std::vector<std::string>& errors) {
        std::map<std::string, double> out;
        const auto optionNames = node.feature->expressionOptions();
        if (optionNames.empty()) return out;
        const auto freeNames = node.feature->expressionFreeVariables();
        for (const auto& name : optionNames) {
            const auto it = node.options.find(name);
            if (it == node.options.end()) continue;
            auto ast = expr::parse(it->second);
            if (!ast) {
                errors.push_back("option '" + name + "': " + ast.error().message);
                continue;
            }
            for (const auto& used : expr::usedVariables(ast.value())) {
                if (std::find(freeNames.begin(), freeNames.end(), used) != freeNames.end()) continue;
                const auto v = variableValues_.find(used);
                if (v == variableValues_.end()) {
                    if (used == "pi") continue;
                    errors.push_back("option '" + name + "': unknown variable '" + used + "'");
                } else if (!v->second) {
                    errors.push_back("option '" + name + "': variable '" + used + "': " + v->second.error().message);
                } else {
                    out[used] = v->second.value();
                }
            }
        }
        return out;
    };

    // Runs node j again with other parameter values (LinkedFeature::reexecute).
    auto reexecuteNode = [&](std::size_t j, const std::map<std::string, double>& overrides) -> Result<FeatureOutput> {
        using RO = Result<FeatureOutput>;
        Node& s = *nodes_[j];
        if (!inputAt[j]) return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "' has not been built");
        std::map<std::string, double> vals;
        for (const auto& [name, e] : s.parameters) {
            auto v = evaluateWith(e, variableValues_);
            if (!v) return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "', parameter '" + name + "': " + v.error().message);
            vals[name] = v.value();
        }
        for (const auto& [name, v] : overrides) {
            if (!vals.count(name))
                return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "' (" + s.type + ") has no parameter '" + name + "'");
            vals[name] = v;
        }
        std::vector<double> sketchVals;
        if (s.sketch) {
            for (const std::string* e : sketchExpressions(*s.sketch)) {
                auto v = evaluateWith(*e, variableValues_);
                if (!v) return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "', sketch expression '" + *e + "': " + v.error().message);
                sketchVals.push_back(v.value());
            }
        }
        if (s.sketch3d) {
            for (const std::string* e : sketch3dExpressions(*s.sketch3d)) {
                auto v = evaluateWith(*e, variableValues_);
                if (!v) return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "', 3D sketch expression '" + *e + "': " + v.error().message);
                sketchVals.push_back(v.value());
            }
        }
        std::vector<std::string> tableErrors;
        auto tables = evaluateTables(s, tableErrors);
        if (!tableErrors.empty()) return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "', " + tableErrors.front());
        std::deque<LinkedFeature> store;
        std::map<std::string, const LinkedFeature*> sl;
        for (const auto& slot : s.feature->linkSlots()) {
            auto it = s.links.find(slot.name);
            if (it == s.links.end()) {
                if (!slot.optional) return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "': link '" + slot.name + "' is not set");
                continue;
            }
            auto k = indexOf(it->second);
            const Node* t = k ? nodes_[*k].get() : nullptr;
            if (!t || *k >= j || (t->state != FeatureState::Ok && t->state != FeatureState::Warning))
                return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "': link '" + slot.name + "' to '" + it->second + "' is not available");
            store.push_back(LinkedFeature{t->id, t->type, t->output, t->tool, t->toolMode, t->toolNamed, t->sketchResult, t->datum, t->curve, t->frame, {}});
            sl[slot.name] = &store.back();
        }
        std::map<std::string, std::vector<TopoDS_Shape>> resolved;
        for (const auto& slot : s.feature->referenceSlots()) {
            auto& shapes = resolved[slot.name];
            for (const auto& ref : s.references[slot.name]) {
                if (inputAt[j]->isNull())
                    return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "': there is no shape before it");
                const Resolution r = resolveReference(ref, *inputAt[j]);
                if (r.method == ResolveMethod::Broken)
                    return RO::failure(ErrorCode::InvalidInput, "feature '" + s.id + "': broken reference '" + ref.name + "': " + r.detail);
                for (std::size_t idx : r.indices) shapes.push_back(inputAt[j]->element(ref.kind, idx));
            }
        }
        std::shared_ptr<const NamedShape> view = inputAt[j];
        if (view->surfaceCount() > 0 && !surfaceAware(*s.feature, s.options)) {
            auto v = view->solidsOnly();
            if (!v) return RO::failure(v.error().code, v.error().message);
            view = std::make_shared<const NamedShape>(std::move(v).value());
        }
        FeatureContext ctx(s.id, *view, vals, std::move(resolved), s.options, sl, s.sketch ? &*s.sketch : nullptr,
                           sketchVals, std::move(tables));
        if (s.sketch3d) ctx.setSketch3D(&*s.sketch3d);
        try {
            return s.feature->execute(ctx);
        } catch (const Standard_Failure& f) {
            return RO::failure(ErrorCode::OperationFailed, std::string("OCCT exception: ") + f.what());
        } catch (const std::exception& e) {
            return RO::failure(ErrorCode::OperationFailed, e.what());
        }
    };

    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        advanceTo(i);
        markPending(i);
        Node& n = *nodes_[i];
        inputAt[i] = current;
        const bool suppressed = effectiveSuppressed(n);
        if (rollback_ && i >= *rollback_) {
            n.state = FeatureState::RolledBack;
            n.clearResults();
            continue;
        }

        // Evaluated parameters.
        std::map<std::string, double> values;
        std::vector<std::string> paramErrors;
        for (const auto& [name, expr] : n.parameters) {
            auto v = evaluateWith(expr, variableValues_);
            if (v) {
                values[name] = v.value();
            } else {
                paramErrors.push_back("parameter '" + name + "' = '" + expr + "': " + v.error().message);
            }
        }
        std::vector<double> sketchValues;
        if (n.sketch) {
            const auto exprs = sketchExpressions(*n.sketch);
            for (std::size_t k = 0; k < exprs.size(); ++k) {
                auto v = evaluateWith(*exprs[k], variableValues_);
                if (v) {
                    sketchValues.push_back(v.value());
                } else {
                    sketchValues.push_back(0.0);
                    paramErrors.push_back("sketch expression #" + std::to_string(k + 1) + " '" + *exprs[k] +
                                          "': " + v.error().message);
                }
            }
        }

        if (n.sketch3d) {
            const auto exprs = sketch3dExpressions(*n.sketch3d);
            for (std::size_t k = 0; k < exprs.size(); ++k) {
                auto v = evaluateWith(*exprs[k], variableValues_);
                if (v) {
                    sketchValues.push_back(v.value());
                } else {
                    sketchValues.push_back(0.0);
                    paramErrors.push_back("3D sketch expression #" + std::to_string(k + 1) + " '" + *exprs[k] + "': " + v.error().message);
                }
            }
        }

        auto tables = evaluateTables(n, paramErrors);
        const auto exprVariables = expressionVariables(n, paramErrors);

        // Links to earlier nodes.
        std::deque<LinkedFeature> linked;
        std::map<std::string, const LinkedFeature*> links;
        std::vector<std::string> linkErrors;
        std::vector<std::pair<std::string, std::uint64_t>> linkKeys;
        for (const auto& slot : n.feature->linkSlots()) {
            auto it = n.links.find(slot.name);
            if (it == n.links.end()) {
                if (!slot.optional) linkErrors.push_back("link '" + slot.name + "' is not set");
                continue;
            }
            const std::string& target = it->second;
            auto j = indexOf(target);
            const Node* t = j ? nodes_[*j].get() : nullptr;
            std::string problem;
            if (!t) {
                problem = "there is no feature '" + target + "'";
            } else if (*j >= i) {
                problem = "feature '" + target + "' comes after this feature";
            } else if (!slot.types.empty() &&
                       std::find(slot.types.begin(), slot.types.end(), t->type) == slot.types.end()) {
                problem = "feature '" + target + "' is a " + t->type + ", expected one of";
                for (const auto& ty : slot.types) problem += " " + ty;
            } else if (t->state == FeatureState::Suppressed) {
                problem = "feature '" + target + "' is suppressed";
            } else if (t->state != FeatureState::Ok && t->state != FeatureState::Warning) {
                problem = "feature '" + target + "' is not built (" + toString(t->state) + ")";
            }
            if (!problem.empty()) {
                linkErrors.push_back("link '" + slot.name + "': " + problem);
                continue;
            }
            linked.push_back(LinkedFeature{t->id, t->type, t->output, t->tool, t->toolMode, t->toolNamed,
                                           t->sketchResult, t->datum, t->curve, t->frame, {}});
            linked.back().reexecute = [&reexecuteNode, at = *j](const std::map<std::string, double>& overrides) {
                return reexecuteNode(at, overrides);
            };
            links[slot.name] = &linked.back();
            linkKeys.emplace_back(slot.name + "=" + t->id, t->hash.value_or(0));
        }

        // Sketches and datums without references do not see the body: the chain stays out of
        // their hash, and they do not advance it.
        bool bodyIndependent = !n.feature->readsInputBody();
        for (const auto& [slot, refs] : n.references) bodyIndependent = bodyIndependent && refs.empty();
        auto inputHash = [&]() {
            Hasher h;
            h.add(bodyIndependent ? std::uint64_t(0x6e6f2d626f6479ULL) : chain);  // "no-body"
            h.add(n.id);
            h.add(n.type);
            h.add(suppressed ? "suppressed" : "active");
            for (const auto& [name, v] : values) {
                h.add(name);
                h.add(v);
            }
            for (const auto& e : paramErrors) h.add(e);
            for (const auto& [name, v] : n.options) {
                h.add(name);
                h.add(v);
            }
            // A derived part depends on the content of its source part.
            if (const auto so = n.options.find("sourcePart"); so != n.options.end() && !so->second.empty()) {
                for (const auto& d : derived_)
                    if (d.id == so->second) h.add(derivedKey(d));
            }
            // A node that names external references depends on their geometry (B1a).
            for (const std::string& eid : externalIdsOf(n.options)) {
                h.add(eid);
                for (const auto& er : externalReferences_)
                    if (er.id == eid) h.add(er.brep);
            }
            // A mesh node depends on the content and the placement of its reference mesh.
            if (const auto mo = n.options.find("mesh"); mo != n.options.end() && !mo->second.empty()) {
                if (const MeshEntry* me = meshEntry(mo->second)) {
                    h.add(*me->data);
                    h.add(me->unit);
                    for (int k = 0; k < 3; ++k) {
                        h.add(me->rotationDegrees[k]);
                        h.add(me->translation[k]);
                    }
                } else {
                    h.add("no-mesh");
                }
            }
            for (const auto& [slot, refs] : n.references) {
                h.add(slot);
                for (const auto& r : refs) {
                    h.add(toString(r.kind));
                    h.add(r.name);
                }
            }
            for (const auto& [slot, key] : linkKeys) {
                h.add(slot);
                h.add(key);
            }
            for (const auto& e : linkErrors) h.add(e);
            for (const auto& [name, v] : exprVariables) {
                h.add(name);
                h.add(v);
            }
            if (n.sketch) {
                hashSketch(h, *n.sketch);
                for (double v : sketchValues) h.add(v);
            }
            if (n.sketch3d) {
                h.add(sketch3dToJson(*n.sketch3d));
                for (double v : sketchValues) h.add(v);
            }
            for (const auto& [name, t] : tables) {
                h.add(name);
                for (const auto& c : t.columns) h.add(c);
                h.add(std::uint64_t(t.rows.size()));
                for (const auto& row : t.rows)
                    for (const auto& cell : row) {
                        if (cell) {
                            h.add(*cell);
                        } else {
                            h.add("empty");
                        }
                    }
            }
            return h.value();
        };

        std::uint64_t key = inputHash();
        if (n.hash && *n.hash == key && n.state != FeatureState::RolledBack) {
            report.reused.push_back(n.id);
            if (n.state == FeatureState::Error) report.failed.push_back(n.id);
            if (n.output) current = n.output;
            if (!bodyIndependent) chain = key;
            continue;
        }
        if (n.cache && n.cache->hash == key && !suppressed) {
            n.apply(*n.cache);
            n.cache.reset();
            report.fromCache.push_back(n.id);
            if (n.state == FeatureState::Error) report.failed.push_back(n.id);
            if (n.output) current = n.output;
            if (!bodyIndependent) chain = key;
            continue;
        }
        n.cache.reset();
        if (!suppressed) {
            auto pooled = std::find_if(n.pool.begin(), n.pool.end(), [&](const CachedResult& r) { return r.hash == key; });
            if (pooled != n.pool.end()) {
                n.apply(*pooled);
                report.reused.push_back(n.id);
                if (n.state == FeatureState::Error) report.failed.push_back(n.id);
                if (n.output) current = n.output;
                if (!bodyIndependent) chain = key;
                continue;
            }
        }
        n.clearResults();
        n.values = values;

        if (suppressed) {
            n.state = FeatureState::Suppressed;
            n.hash = key;
            if (!bodyIndependent) chain = key;
            continue;
        }
        report.recomputed.push_back(n.id);

        auto markError = [&](std::string message) {
            n.state = FeatureState::Error;
            n.messages.push_back(std::move(message));
            if (report.failed.empty() || report.failed.back() != n.id) report.failed.push_back(n.id);
        };

        bool warning = false;
        if (!paramErrors.empty() || !linkErrors.empty()) {
            for (auto& e : paramErrors) markError(e);
            for (auto& e : linkErrors) markError(e);
        } else {
            // References against the shape this feature sees.
            std::map<std::string, std::vector<TopoDS_Shape>> resolved;
            bool broken = false;
            for (const auto& slot : n.feature->referenceSlots()) {
                auto& refs = n.references[slot.name];
                auto& shapes = resolved[slot.name];
                if (!slot.multiple && refs.size() > 1) {
                    markError("reference slot '" + slot.name + "' needs exactly one " + toString(slot.kind) + ", has " +
                              std::to_string(refs.size()));
                    broken = true;
                    continue;
                }
                if (!slot.optional && refs.empty()) {
                    markError("reference slot '" + slot.name + "' needs " + (slot.multiple ? "at least" : "exactly") +
                              " one " + toString(slot.kind) + ", has 0");
                    broken = true;
                    continue;
                }
                for (std::size_t k = 0; k < refs.size(); ++k) {
                    TopoReference& ref = refs[k];
                    ReferenceReport rep{slot.name, ref, {}};
                    if (ref.kind != slot.kind) {
                        rep.resolution.detail = std::string("reference is a ") + toString(ref.kind) + ", slot expects a " +
                                                toString(slot.kind);
                    } else if (current->isNull()) {
                        rep.resolution.detail = "there is no shape before this feature";
                    } else {
                        rep.resolution = resolveReference(ref, *current);
                    }
                    const std::string where = slot.name + "[" + std::to_string(k) + "] '" + ref.name + "'";
                    switch (rep.resolution.method) {
                        case ResolveMethod::Broken:
                            markError("broken reference " + where + ": " + rep.resolution.detail);
                            broken = true;
                            break;
                        case ResolveMethod::Signature:
                            warning = true;
                            n.messages.push_back("reference " + where + " resolved by geometry: " + rep.resolution.detail);
                            break;
                        case ResolveMethod::History:
                            n.messages.push_back("reference " + where + " resolved through history: " +
                                                 rep.resolution.detail);
                            break;
                        case ResolveMethod::Exact: break;
                    }
                    if (rep.resolution.method != ResolveMethod::Broken) {
                        for (std::size_t idx : rep.resolution.indices) shapes.push_back(current->element(ref.kind, idx));
                        // Follow the element: the stored signature tracks gradual edits; the name is
                        // replaced when the old one no longer designates a single element.
                        const std::size_t first = rep.resolution.indices.front();
                        ref.signature = current->record(ref.kind, first).signature;
                        if (rep.resolution.indices.size() == 1 && rep.resolution.method != ResolveMethod::Exact) {
                            ref.name = rep.resolution.names.front();
                        }
                    }
                    n.reports.push_back(std::move(rep));
                }
            }

            // The source part of a derived feature (option "sourcePart"): built once per content.
            std::shared_ptr<const NamedShape> external;
            if (!broken) {
                if (const auto so = n.options.find("sourcePart"); so != n.options.end() && !so->second.empty()) {
                    auto ev = evaluateDerived(so->second);
                    if (!ev) {
                        markError("there is no source part '" + so->second + "' in the document");
                        broken = true;
                    } else if (!ev->error.empty()) {
                        markError("source part '" + so->second + "': " + ev->error);
                        broken = true;
                    } else {
                        external = ev->shape;
                        for (const auto& w : ev->warnings) {
                            n.messages.push_back("source part '" + so->second + "': " + w);
                            warning = true;
                        }
                    }
                }
            }

            // The geometry of the external references of the node (options "limitExternal", "external", "externalRefs").
            std::vector<TopoDS_Shape> externalShapes;
            std::vector<std::string> externalIds;
            if (!broken) {
                for (const std::string& eid : externalIdsOf(n.options)) {
                    const auto er = std::find_if(externalReferences_.begin(), externalReferences_.end(),
                                                 [&](const SavedExternalReference& r) { return r.id == eid; });
                    if (er == externalReferences_.end() || er->shape.IsNull()) {
                        markError("there is no external reference '" + eid + "' in the document");
                        broken = true;
                        break;
                    }
                    externalShapes.push_back(er->shape);
                    externalIds.push_back(eid);
                }
            }

            // The reference mesh of a mesh node (option "mesh").
            std::shared_ptr<const kernel::TriangleMesh> meshInput;
            if (!broken) {
                if (const auto mo = n.options.find("mesh"); mo != n.options.end()) {
                    if (mo->second.empty()) {
                        markError("choose a reference mesh");
                        broken = true;
                    } else if (auto placed = placedReferenceMesh(mo->second)) {
                        meshInput = placed.value();
                    } else {
                        markError(placed.error().message);
                        broken = true;
                    }
                }
            }

            // Solid operations see the solids only; the surface bodies come back after the operation.
            std::shared_ptr<const NamedShape> view = current;
            bool solidView = false;
            if (!broken && current->surfaceCount() > 0 && !surfaceAware(*n.feature, n.options)) {
                auto v = current->solidsOnly();
                if (!v) {
                    markError(v.error().message);
                    broken = true;
                } else {
                    view = std::make_shared<const NamedShape>(std::move(v).value());
                    solidView = true;
                }
            }

            if (!broken) {
                FeatureContext ctx(n.id, *view, values, std::move(resolved), n.options, links,
                                   n.sketch ? &*n.sketch : nullptr, sketchValues, tables, std::move(external),
                                   exprVariables);
                if (n.sketch3d) ctx.setSketch3D(&*n.sketch3d);
                if (meshInput) ctx.setMesh(meshInput);
                if (!externalShapes.empty()) ctx.setExternalShapes(std::move(externalShapes), std::move(externalIds));
                Result<FeatureOutput> out = Result<FeatureOutput>::failure(ErrorCode::OperationFailed, "not executed");
                try {
                    out = n.feature->execute(ctx);
                } catch (const Standard_Failure& f) {
                    out = Result<FeatureOutput>::failure(ErrorCode::OperationFailed,
                                                         std::string("OCCT exception: ") + f.what());
                } catch (const std::exception& e) {
                    out = Result<FeatureOutput>::failure(ErrorCode::OperationFailed, e.what());
                }
                if (out && solidView && !out.value().shape.IsNull())
                    out.value().shape = withSurfaceBodies(out.value().shape, *current);
                if (!out) {
                    markError(out.error().message);
                } else if (out.value().shape.IsNull()) {
                    if (!out.value().sketch && !out.value().datum && !out.value().curve) {
                        markError("feature produced neither a shape nor a sketch, datum or curve");
                    } else {
                        for (const auto& w : out.value().warnings) {
                            n.messages.push_back(w);
                            warning = true;
                        }
                        n.sketchResult = out.value().sketch;
                        n.datum = out.value().datum;
                        n.curve = out.value().curve;
                        n.state = warning ? FeatureState::Warning : FeatureState::Ok;
                    }
                } else {
                    // Validity and volume are usually known already: the operation checked its
                    // result (detail::ShapeFacts), so BRepCheck/GProp run only for new shapes.
                    const TopoDS_Shape& result = out.value().shape;
                    kernel::ValidityReport validity;
                    validity.valid = fc::isValidShape(result);
                    if (!validity.valid) validity = kernel::Shape(result).checkValidity();
                    const bool hasSolid = TopExp_Explorer(result, TopAbs_SOLID).More();
                    const double volume = hasSolid ? fc::volumeOf(result) : 0.0;
                    if (!validity.valid) {
                        std::string issues;
                        for (std::size_t q = 0; q < validity.issues.size() && q < 3; ++q) issues += " " + validity.issues[q] + ";";
                        markError("result is not a valid shape:" + issues);
                    } else if (out.value().surface && !TopExp_Explorer(result, TopAbs_FACE).More()) {
                        markError("result is a surface without faces");
                    } else if (!out.value().surface && (!hasSolid || !(volume > 0))) {
                        markError("result is not a solid with positive volume");
                    } else {
                        NamingRequest req;
                        req.featureId = n.id;
                        req.result = out.value().shape;
                        req.history = out.value().history;
                        req.inputs = {current.get()};
                        for (const auto& extra : out.value().namingInputs) {
                            if (extra) req.inputs.push_back(extra.get());
                        }
                        req.roles = out.value().roles;
                        req.attributes = out.value().attributes;
                        req.bodyNames = out.value().bodyNames;
                        auto named = buildNamedShape(req);
                        if (!named) {
                            markError(named.error().message);
                        } else {
                            for (const auto& w : out.value().warnings) {
                                n.messages.push_back(w);
                                warning = true;
                            }
                            n.output = std::make_shared<const NamedShape>(std::move(named).value());
                            rememberAreaFromNames(result, *n.output, volume);
                            n.sketchResult = out.value().sketch;
                            n.datum = out.value().datum;
                            n.copies = out.value().copies;
                            n.frame = out.value().frame;
                            n.meshResult = out.value().meshResult;
                            n.orientation = out.value().orientation;
                            if (!out.value().tool.IsNull()) {
                                n.tool = out.value().tool;
                                n.toolMode = out.value().toolMode;
                                auto toolNamed = nameTool(n.id, n.tool, n.output.get());
                                if (toolNamed) {
                                    n.toolNamed = std::make_shared<const NamedShape>(std::move(toolNamed).value());
                                } else {
                                    n.messages.push_back("tool naming failed: " + toolNamed.error().message);
                                    warning = true;
                                }
                            }
                            n.state = warning ? FeatureState::Warning : FeatureState::Ok;
                        }
                    }
                }
            }
        }
        // References may have been renamed: the stored hash describes the stored inputs.
        key = inputHash();
        n.hash = key;
        if (!bodyIndependent) chain = key;
        if (n.output) current = n.output;
        n.pool.erase(std::remove_if(n.pool.begin(), n.pool.end(), [&](const CachedResult& r) { return r.hash == key; }),
                     n.pool.end());
        n.pool.push_back(n.snapshot());
        while (n.pool.size() > Node::kPoolSize) n.pool.pop_front();
    }
    advanceTo(nodes_.size());
    refreshMeasurementValues();
    evaluateRules(report);
    return report;
}

}  // namespace bendcore::modeling
