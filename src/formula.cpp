// Реализация парсера формул, вычислителя и решателя Ньютона-Рафсона
#include "bendcore/formula.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>
#include <sstream>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace bendcore::formula {

// ---------- Tokenizer implementation ----------

using TokenType = FormulaParser::Tokenizer::TokenType;
using Token = FormulaParser::Tokenizer::Token;

void FormulaParser::Tokenizer::skip_whitespace() {
    while (pos_ < text_.size() && std::isspace(text_[pos_])) {
        ++pos_;
    }
}

bool FormulaParser::Tokenizer::is_digit(char c) const {
    return c >= '0' && c <= '9';
}

bool FormulaParser::Tokenizer::is_alpha(char c) const {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool FormulaParser::Tokenizer::is_alnum(char c) const {
    return is_alpha(c) || is_digit(c);
}

Token FormulaParser::Tokenizer::peek_token() {
    if (peeked_) {
        return *peeked_;
    }
    peeked_ = next_token();
    return *peeked_;
}

Token FormulaParser::Tokenizer::next_token() {
    if (peeked_) {
        Token result = *peeked_;
        peeked_ = std::nullopt;
        return result;
    }

    skip_whitespace();

    if (pos_ >= text_.size()) {
        return {TokenType::Eof, "", pos_};
    }

    size_t start_pos = pos_;
    char c = text_[pos_];

    // Number
    if (is_digit(c) || (c == '.' && pos_ + 1 < text_.size() && is_digit(text_[pos_ + 1]))) {
        while (pos_ < text_.size() && (is_digit(text_[pos_]) || text_[pos_] == '.')) {
            ++pos_;
        }
        return {TokenType::Number, text_.substr(start_pos, pos_ - start_pos), start_pos};
    }

    // Identifier or keyword
    if (is_alpha(c)) {
        while (pos_ < text_.size() && is_alnum(text_[pos_])) {
            ++pos_;
        }
        return {TokenType::Identifier, text_.substr(start_pos, pos_ - start_pos), start_pos};
    }

    // Two-character comparison and logic operators
    {
        const char next = pos_ + 1 < text_.size() ? text_[pos_ + 1] : '\0';
        auto two = [&](TokenType type, const char* spelling) {
            pos_ += 2;
            return Token{type, spelling, start_pos};
        };
        if (c == '=' && next == '=') return two(TokenType::EqEq, "==");
        if (c == '!' && next == '=') return two(TokenType::NotEq, "!=");
        if (c == '<' && next == '=') return two(TokenType::Le, "<=");
        if (c == '>' && next == '=') return two(TokenType::Ge, ">=");
        if (c == '&' && next == '&') return two(TokenType::AndAnd, "&&");
        if (c == '|' && next == '|') return two(TokenType::OrOr, "||");
    }

    // Single character tokens
    ++pos_;
    switch (c) {
        case '<':
            return {TokenType::Lt, "<", start_pos};
        case '>':
            return {TokenType::Gt, ">", start_pos};
        case '!':
            return {TokenType::Bang, "!", start_pos};
        case '+':
            return {TokenType::Plus, "+", start_pos};
        case '-':
            return {TokenType::Minus, "-", start_pos};
        case '*':
            return {TokenType::Star, "*", start_pos};
        case '/':
            return {TokenType::Slash, "/", start_pos};
        case '^':
            return {TokenType::Caret, "^", start_pos};
        case '(':
            return {TokenType::LParen, "(", start_pos};
        case ')':
            return {TokenType::RParen, ")", start_pos};
        case ',':
            return {TokenType::Comma, ",", start_pos};
        case '$':
            return {TokenType::Dollar, "$", start_pos};
        case '=':
            return {TokenType::Equal, "=", start_pos};
        case '.':
            return {TokenType::Dot, ".", start_pos};
        default:
            throw std::invalid_argument(std::string("Unknown character: ") + c);
    }
}

// ---------- FormulaParser implementation ----------

ASTNodePtr FormulaParser::parse(const std::string& formula_text) {
    FormulaParser parser(formula_text);
    auto result = parser.parse_expression();
    if (!parser.check(TokenType::Eof)) {
        throw std::invalid_argument("Unexpected tokens at end of formula");
    }
    return result;
}

void FormulaParser::advance() {
    current_token_ = tokenizer_.next_token();
}

bool FormulaParser::check(TokenType type) const {
    return current_token_.type == type;
}

bool FormulaParser::match(TokenType type) {
    if (check(type)) {
        advance();
        return true;
    }
    return false;
}

void FormulaParser::expect(TokenType type) {
    if (!check(type)) {
        throw std::invalid_argument(
            std::string("Expected token type ") + std::to_string(static_cast<int>(type)) +
            ", got " + std::to_string(static_cast<int>(current_token_.type))
        );
    }
    advance();
}

namespace {

bool is_keyword(const std::string& text, const char* word) {
    if (text.size() != std::char_traits<char>::length(word)) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) != word[i]) return false;
    }
    return true;
}

}  // namespace

// expression = or ; or = and {("or"|"||") and} ; and = not {("and"|"&&") not} ;
// not = ("not"|"!") not | comparison ; comparison = additive [cmp additive]
ASTNodePtr FormulaParser::parse_expression() {
    return parse_or();
}

ASTNodePtr FormulaParser::parse_or() {
    auto left = parse_and();
    while (check(TokenType::OrOr) ||
           (check(TokenType::Identifier) && is_keyword(current_token_.value, "or"))) {
        advance();
        auto right = parse_and();
        left = ASTNode::make_binary(BinaryOp::Or, left, right);
    }
    return left;
}

ASTNodePtr FormulaParser::parse_and() {
    auto left = parse_not();
    while (check(TokenType::AndAnd) ||
           (check(TokenType::Identifier) && is_keyword(current_token_.value, "and"))) {
        advance();
        auto right = parse_not();
        left = ASTNode::make_binary(BinaryOp::And, left, right);
    }
    return left;
}

ASTNodePtr FormulaParser::parse_not() {
    if (check(TokenType::Bang) ||
        (check(TokenType::Identifier) && is_keyword(current_token_.value, "not"))) {
        advance();
        return ASTNode::make_unary(UnaryOp::Not, parse_not());
    }
    return parse_comparison();
}

ASTNodePtr FormulaParser::parse_comparison() {
    auto left = parse_additive();
    BinaryOp op;
    switch (current_token_.type) {
        case TokenType::Lt: op = BinaryOp::Lt; break;
        case TokenType::Le: op = BinaryOp::Le; break;
        case TokenType::Gt: op = BinaryOp::Gt; break;
        case TokenType::Ge: op = BinaryOp::Ge; break;
        case TokenType::EqEq: op = BinaryOp::Eq; break;
        case TokenType::NotEq: op = BinaryOp::Ne; break;
        default: return left;
    }
    advance();
    auto right = parse_additive();
    switch (current_token_.type) {
        case TokenType::Lt:
        case TokenType::Le:
        case TokenType::Gt:
        case TokenType::Ge:
        case TokenType::EqEq:
        case TokenType::NotEq:
            throw std::invalid_argument("chained comparison: join comparisons with 'and' / 'or'");
        default: break;
    }
    return ASTNode::make_binary(op, left, right);
}

ASTNodePtr FormulaParser::parse_additive() {
    auto left = parse_multiplicative();

    while (check(TokenType::Plus) || check(TokenType::Minus)) {
        BinaryOp op;
        if (match(TokenType::Plus)) {
            op = BinaryOp::Add;
        } else {
            match(TokenType::Minus);
            op = BinaryOp::Sub;
        }
        auto right = parse_multiplicative();
        left = ASTNode::make_binary(op, left, right);
    }

    return left;
}

ASTNodePtr FormulaParser::parse_multiplicative() {
    auto left = parse_power();

    while (check(TokenType::Star) || check(TokenType::Slash)) {
        BinaryOp op;
        if (match(TokenType::Star)) {
            op = BinaryOp::Mul;
        } else {
            match(TokenType::Slash);
            op = BinaryOp::Div;
        }
        auto right = parse_power();
        left = ASTNode::make_binary(op, left, right);
    }

    return left;
}

ASTNodePtr FormulaParser::parse_power() {
    auto left = parse_unary();

    if (check(TokenType::Caret)) {
        match(TokenType::Caret);
        auto right = parse_power();  // Right associative
        left = ASTNode::make_binary(BinaryOp::Pow, left, right);
    }

    return left;
}

ASTNodePtr FormulaParser::parse_unary() {
    if (match(TokenType::Minus)) {
        auto operand = parse_unary();
        return ASTNode::make_unary(UnaryOp::Neg, operand);
    }

    if (match(TokenType::Plus)) {
        return parse_unary();
    }

    return parse_postfix();
}

ASTNodePtr FormulaParser::parse_postfix() {
    return parse_primary();
}

ASTNodePtr FormulaParser::parse_primary() {
    // Spec reference: =BOM.B5
    if (check(TokenType::Equal)) {
        match(TokenType::Equal);
        return parse_spec_reference();
    }

    // Variable: $OD, $Wall, etc.
    if (match(TokenType::Dollar)) {
        if (current_token_.type != TokenType::Identifier) {
            throw std::invalid_argument("Expected identifier after $");
        }
        std::string var_name = current_token_.value;
        advance();
        return ASTNode::make_variable("$" + var_name);
    }

    // Number
    if (check(TokenType::Number)) {
        double value = std::stod(current_token_.value);
        advance();
        return ASTNode::make_number(value);
    }

    // Function call or variable
    if (check(TokenType::Identifier)) {
        std::string name = current_token_.value;
        if (is_keyword(name, "and") || is_keyword(name, "or") || is_keyword(name, "not")) {
            throw std::invalid_argument("'" + name + "' is a reserved word, it cannot be a variable name");
        }
        advance();

        // Check for function call
        if (check(TokenType::LParen)) {
            return parse_function_call(name);
        }

        // Otherwise, it's a variable without $ prefix
        return ASTNode::make_variable(name);
    }

    // Parenthesized expression
    if (match(TokenType::LParen)) {
        auto expr = parse_expression();
        expect(TokenType::RParen);
        return expr;
    }

    throw std::invalid_argument("Unexpected token in primary expression");
}

ASTNodePtr FormulaParser::parse_spec_reference() {
    // Parse table name
    if (!check(TokenType::Identifier)) throw std::invalid_argument("Expected a specification table name after '='");
    std::string table_name = current_token_.value;
    advance();

    expect(TokenType::Dot);

    // Parse cell address (e.g., B5)
    if (!check(TokenType::Identifier)) throw std::invalid_argument("Expected a specification cell address after '.'");
    std::string address = current_token_.value;
    advance();

    if (address.empty() || !std::isalpha(address[0])) {
        throw std::invalid_argument("Invalid specification cell address");
    }

    char column = std::toupper(address[0]);
    int row = 0;

    try {
        row = std::stoi(address.substr(1));
    } catch (...) {
        throw std::invalid_argument("Invalid specification cell row number");
    }

    return ASTNode::make_spec_reference(table_name, column, row);
}

ASTNodePtr FormulaParser::parse_function_call(const std::string& func_name) {
    expect(TokenType::LParen);

    std::vector<ASTNodePtr> args;
    if (!check(TokenType::RParen)) {
        args.push_back(parse_expression());
        while (match(TokenType::Comma)) {
            args.push_back(parse_expression());
        }
    }

    expect(TokenType::RParen);
    return ASTNode::make_function(func_name, args);
}

// ---------- SpecificationReference helpers ----------

std::string SpecificationReference::address() const {
    return std::string(1, column) + std::to_string(row);
}

SpecificationReference parse_spec_address(const std::string& address) {
    if (address.empty() || !std::isalpha(address[0])) {
        throw std::invalid_argument("Invalid specification cell address");
    }

    SpecificationReference ref;
    ref.column = std::toupper(address[0]);

    try {
        ref.row = std::stoi(address.substr(1));
    } catch (...) {
        throw std::invalid_argument("Invalid specification cell row number");
    }

    return ref;
}

// ---------- FormulaEvaluator implementation ----------

namespace {

bool numbers_equal(double a, double b) {
    return std::abs(a - b) <= kComparisonTolerance * std::max({1.0, std::abs(a), std::abs(b)});
}

struct FunctionSpec {
    const char* name;
    size_t min_args;
    size_t max_args;  // SIZE_MAX: any number
};

constexpr size_t kMany = static_cast<size_t>(-1);

// Functions of the language (docs/modeling/EXPRESSIONS.md). Angles of sin, cos, tan, asin, acos,
// atan, atan2 are in degrees. `if` is evaluated lazily by the evaluator.
constexpr FunctionSpec kFunctions[] = {
    {"if", 3, 3},    {"sqrt", 1, 1},  {"abs", 1, 1},   {"sin", 1, 1},   {"cos", 1, 1},    {"tan", 1, 1},
    {"asin", 1, 1},  {"acos", 1, 1},  {"atan", 1, 1},  {"atan2", 2, 2}, {"min", 2, kMany}, {"max", 2, kMany},
    {"floor", 1, 1}, {"ceil", 1, 1},  {"round", 1, 2}, {"mod", 2, 2},   {"sign", 1, 1},   {"clamp", 3, 3},
    {"pow", 2, 2},   {"exp", 1, 1},   {"ln", 1, 1},    {"log10", 1, 1},
};

const FunctionSpec* find_function(const std::string& name) {
    for (const auto& f : kFunctions) {
        if (name == f.name) return &f;
    }
    return nullptr;
}

void check_arity(const FunctionSpec& f, size_t n) {
    if (n < f.min_args || n > f.max_args) {
        std::string want = f.min_args == f.max_args ? std::to_string(f.min_args)
                           : f.max_args == kMany    ? "at least " + std::to_string(f.min_args)
                                                    : std::to_string(f.min_args) + " or " + std::to_string(f.max_args);
        throw std::invalid_argument(std::string("function ") + f.name + " takes " + want + " argument(s), got " +
                                    std::to_string(n));
    }
}

}  // namespace

const std::vector<std::string>& function_signatures() {
    static const std::vector<std::string> out = [] {
        std::vector<std::string> v;
        for (const auto& f : kFunctions) {
            std::string s = std::string(f.name) + "/" + std::to_string(f.min_args);
            if (f.max_args == kMany) s += "+";
            else if (f.max_args != f.min_args) s += "-" + std::to_string(f.max_args);
            v.push_back(std::move(s));
        }
        return v;
    }();
    return out;
}

std::string validate(const ASTNodePtr& node) {
    if (!node) return "empty expression";
    try {
        switch (node->type) {
            case ASTNode::UnaryOpNode: return validate(node->unary_operand);
            case ASTNode::BinaryOpNode: {
                auto e = validate(node->left_operand);
                return e.empty() ? validate(node->right_operand) : e;
            }
            case ASTNode::FunctionCall: {
                const FunctionSpec* f = find_function(node->function_name);
                if (!f) return "Unknown function: " + node->function_name;
                check_arity(*f, node->function_args.size());
                for (const auto& a : node->function_args) {
                    auto e = validate(a);
                    if (!e.empty()) return e;
                }
                return {};
            }
            default: return {};
        }
    } catch (const std::exception& e) {
        return e.what();
    }
}

double FormulaEvaluator::eval_function(const std::string& fname, const std::vector<double>& args) {
    const FunctionSpec* spec = find_function(fname);
    if (!spec) throw std::invalid_argument("Unknown function: " + fname);
    check_arity(*spec, args.size());
    constexpr double kDeg = M_PI / 180.0;
    const double x = args[0];
    if (fname == "sqrt") {
        if (x < 0) throw std::invalid_argument("sqrt of negative number");
        return std::sqrt(x);
    }
    if (fname == "abs") return std::abs(x);
    if (fname == "sin") return std::sin(x * kDeg);
    if (fname == "cos") return std::cos(x * kDeg);
    if (fname == "tan") return std::tan(x * kDeg);
    if (fname == "asin" || fname == "acos") {
        if (x < -1.0 || x > 1.0) throw std::invalid_argument(fname + " argument outside [-1, 1]");
        return (fname == "asin" ? std::asin(x) : std::acos(x)) / kDeg;
    }
    if (fname == "atan") return std::atan(x) / kDeg;
    if (fname == "atan2") return std::atan2(args[0], args[1]) / kDeg;
    if (fname == "min") return *std::min_element(args.begin(), args.end());
    if (fname == "max") return *std::max_element(args.begin(), args.end());
    if (fname == "floor") return std::floor(x);
    if (fname == "ceil") return std::ceil(x);
    if (fname == "round") {
        if (args.size() == 1) return std::round(x);
        // round(x, digits): half away from zero at the given decimal place.
        const double digits = std::round(args[1]);
        if (digits < -15 || digits > 15) throw std::invalid_argument("round: digits must be within [-15, 15]");
        const double scale = std::pow(10.0, digits);
        return std::round(x * scale) / scale;
    }
    if (fname == "mod") {
        if (args[1] == 0.0) throw std::invalid_argument("mod by zero");
        return std::fmod(args[0], args[1]);
    }
    if (fname == "sign") return x > 0 ? 1.0 : (x < 0 ? -1.0 : 0.0);
    if (fname == "clamp") {
        if (args[1] > args[2]) throw std::invalid_argument("clamp: lower bound is greater than the upper one");
        return std::min(std::max(x, args[1]), args[2]);
    }
    if (fname == "pow") return std::pow(args[0], args[1]);
    if (fname == "exp") return std::exp(x);
    if (fname == "ln" || fname == "log10") {
        if (x <= 0) throw std::invalid_argument(fname + " of a non-positive number");
        return fname == "ln" ? std::log(x) : std::log10(x);
    }
    throw std::invalid_argument("Unknown function: " + fname);
}

double FormulaEvaluator::evaluate(const ASTNodePtr& node, EvaluationContext& context) {
    return eval_node(node, context);
}

double FormulaEvaluator::evaluate_formula(const std::string& formula_text,
                                        EvaluationContext& context) {
    try {
        auto ast = FormulaParser::parse(formula_text);
        return evaluate(ast, context);
    } catch (const std::exception& e) {
        context.last_error = e.what();
        throw;
    }
}

double FormulaEvaluator::eval_node(const ASTNodePtr& node, EvaluationContext& context) {
    if (!node) {
        throw std::logic_error("Null AST node");
    }

    switch (node->type) {
        case ASTNode::Number:
            return node->number_value;

        case ASTNode::Variable: {
            auto it = context.variables.find(node->variable_name);
            if (it == context.variables.end()) {
                throw std::invalid_argument(
                    "Undefined variable: " + node->variable_name
                );
            }
            return it->second;
        }

        case ASTNode::UnaryOpNode:
            return eval_unary(node->unary_op, eval_node(node->unary_operand, context));

        case ASTNode::BinaryOpNode: {
            // And / Or evaluate the right operand only when it decides the result:
            // `x != 0 and 1 / x > 2` does not divide by zero.
            if (node->binary_op == BinaryOp::And) {
                if (eval_node(node->left_operand, context) == 0.0) return 0.0;
                return eval_node(node->right_operand, context) != 0.0 ? 1.0 : 0.0;
            }
            if (node->binary_op == BinaryOp::Or) {
                if (eval_node(node->left_operand, context) != 0.0) return 1.0;
                return eval_node(node->right_operand, context) != 0.0 ? 1.0 : 0.0;
            }
            double left = eval_node(node->left_operand, context);
            double right = eval_node(node->right_operand, context);
            return eval_binary(node->binary_op, left, right);
        }

        case ASTNode::FunctionCall: {
            const auto& fname = node->function_name;
            const size_t n = node->function_args.size();
            // if(condition, then, else): only the chosen branch is evaluated.
            if (fname == "if") {
                if (n != 3) throw std::invalid_argument("if(condition, a, b) takes 3 arguments, got " + std::to_string(n));
                return eval_node(node->function_args[0], context) != 0.0 ? eval_node(node->function_args[1], context)
                                                                         : eval_node(node->function_args[2], context);
            }
            std::vector<double> args;
            for (const auto& arg : node->function_args) {
                args.push_back(eval_node(arg, context));
            }
            return eval_function(fname, args);
        }

        case ASTNode::SpecReference: {
            const auto& table_name = node->spec_table_name;
            auto table_it = context.specification_tables.find(table_name);
            if (table_it == context.specification_tables.end()) {
                throw std::invalid_argument(
                    "Unknown specification table: " + table_name
                );
            }

            const auto& table = table_it->second;
            auto row_it = table.find(node->spec_row);
            if (row_it == table.end()) {
                throw std::invalid_argument(
                    "Row " + std::to_string(node->spec_row) + " not found in table " + table_name
                );
            }

            const auto& row_data = row_it->second;
            auto col_it = row_data.find(node->spec_column);
            if (col_it == row_data.end()) {
                throw std::invalid_argument(
                    "Cell " + table_name + "." + node->spec_column +
                    std::to_string(node->spec_row) + " not found"
                );
            }

            return col_it->second;
        }

        default:
            throw std::logic_error("Unknown AST node type");
    }
}

double FormulaEvaluator::eval_unary(UnaryOp op, double operand) {
    switch (op) {
        case UnaryOp::Neg:
            return -operand;
        case UnaryOp::Abs:
            return std::abs(operand);
        case UnaryOp::Sqrt:
            if (operand < 0) {
                throw std::invalid_argument("sqrt of negative number");
            }
            return std::sqrt(operand);
        case UnaryOp::Sin:
            return std::sin(operand * M_PI / 180.0);
        case UnaryOp::Cos:
            return std::cos(operand * M_PI / 180.0);
        case UnaryOp::Tan:
            return std::tan(operand * M_PI / 180.0);
        case UnaryOp::Floor:
            return std::floor(operand);
        case UnaryOp::Ceil:
            return std::ceil(operand);
        case UnaryOp::Not:
            return operand == 0.0 ? 1.0 : 0.0;
        default:
            throw std::logic_error("Unknown unary operator");
    }
}

double FormulaEvaluator::eval_binary(BinaryOp op, double left, double right) {
    switch (op) {
        case BinaryOp::Add:
            return left + right;
        case BinaryOp::Sub:
            return left - right;
        case BinaryOp::Mul:
            return left * right;
        case BinaryOp::Div:
            if (right == 0) {
                throw std::invalid_argument("Division by zero");
            }
            return left / right;
        case BinaryOp::Pow:
            return std::pow(left, right);
        case BinaryOp::Min:
            return std::min(left, right);
        case BinaryOp::Max:
            return std::max(left, right);
        case BinaryOp::Eq:
            return numbers_equal(left, right) ? 1.0 : 0.0;
        case BinaryOp::Ne:
            return numbers_equal(left, right) ? 0.0 : 1.0;
        case BinaryOp::Lt:
            return (left < right && !numbers_equal(left, right)) ? 1.0 : 0.0;
        case BinaryOp::Le:
            return (left < right || numbers_equal(left, right)) ? 1.0 : 0.0;
        case BinaryOp::Gt:
            return (left > right && !numbers_equal(left, right)) ? 1.0 : 0.0;
        case BinaryOp::Ge:
            return (left > right || numbers_equal(left, right)) ? 1.0 : 0.0;
        case BinaryOp::And:
            return (left != 0.0 && right != 0.0) ? 1.0 : 0.0;
        case BinaryOp::Or:
            return (left != 0.0 || right != 0.0) ? 1.0 : 0.0;
        default:
            throw std::logic_error("Unknown binary operator");
    }
}

bool FormulaEvaluator::has_circular_reference(const ASTNodePtr& node,
                                             const std::vector<SpecificationReference>& already_evaluating) {
    if (!node) {
        return false;
    }

    switch (node->type) {
        case ASTNode::SpecReference: {
            SpecificationReference ref;
            ref.table_name = node->spec_table_name;
            ref.column = node->spec_column;
            ref.row = node->spec_row;

            for (const auto& evaluating : already_evaluating) {
                if (evaluating.table_name == ref.table_name &&
                    evaluating.column == ref.column &&
                    evaluating.row == ref.row) {
                    return true;
                }
            }
            return false;
        }

        case ASTNode::UnaryOpNode:
            return has_circular_reference(node->unary_operand, already_evaluating);

        case ASTNode::BinaryOpNode:
            return has_circular_reference(node->left_operand, already_evaluating) ||
                   has_circular_reference(node->right_operand, already_evaluating);

        case ASTNode::FunctionCall:
            for (const auto& arg : node->function_args) {
                if (has_circular_reference(arg, already_evaluating)) {
                    return true;
                }
            }
            return false;

        default:
            return false;
    }
}

// ---------- NewtonRaphsonSolver implementation ----------

NewtonRaphsonSolver::SolverResult NewtonRaphsonSolver::solve(
    const std::function<double(double)>& equation,
    const SolverOptions& options,
    double target) {

    SolverResult result;
    result.value = options.initial_guess;
    double x = options.initial_guess;

    for (int i = 0; i < options.max_iterations; ++i) {
        double fx = equation(x) - target;
        double fp = (equation(x + options.step_size) - equation(x)) / options.step_size;

        if (std::abs(fp) < 1e-12) {
            result.error = "Derivative is too small";
            return result;
        }

        double x_new = x - fx / fp;
        double delta = std::abs(x_new - x);

        if (delta < options.tolerance) {
            result.value = x_new;
            result.converged = true;
            result.iterations = i + 1;
            return result;
        }

        x = x_new;
    }

    result.error = "Did not converge after " + std::to_string(options.max_iterations) + " iterations";
    result.value = x;
    return result;
}

// ---------- DimensionFormula implementation ----------

void DimensionFormula::evaluate(EvaluationContext& context) {
    if (!formula_ast) {
        is_valid = false;
        error_message = "Formula not parsed";
        return;
    }

    try {
        // Update context with current variables
        for (const auto& [name, value] : variables_map) {
            context.variables[name] = value;
        }

        result = FormulaEvaluator::evaluate(formula_ast, context);
        is_valid = true;
        error_message.clear();
    } catch (const std::exception& e) {
        is_valid = false;
        error_message = e.what();
    }
}

void DimensionFormula::set_formula(const std::string& text) {
    formula_text = text;
    try {
        formula_ast = FormulaParser::parse(text);
        is_valid = true;
        error_message.clear();
    } catch (const std::exception& e) {
        is_valid = false;
        error_message = e.what();
        formula_ast = nullptr;
    }
}

void DimensionFormula::set_variable(const std::string& name, double value) {
    variables_map[name] = value;
}

std::vector<std::string> DimensionFormula::get_variables() const {
    std::vector<std::string> result_vars;

    if (!formula_ast) {
        return result_vars;
    }

    // Use a stack-based approach for traversal
    std::vector<ASTNodePtr> work_stack;
    work_stack.push_back(formula_ast);

    while (!work_stack.empty()) {
        ASTNodePtr current = work_stack.back();
        work_stack.pop_back();

        if (!current) {
            continue;
        }

        switch (current->type) {
            case ASTNode::Variable: {
                auto& var_name = current->variable_name;
                if (std::find(result_vars.begin(), result_vars.end(), var_name) == result_vars.end()) {
                    result_vars.push_back(var_name);
                }
                break;
            }

            case ASTNode::UnaryOpNode: {
                if (current->unary_operand) {
                    work_stack.push_back(current->unary_operand);
                }
                break;
            }

            case ASTNode::BinaryOpNode: {
                if (current->left_operand) {
                    work_stack.push_back(current->left_operand);
                }
                if (current->right_operand) {
                    work_stack.push_back(current->right_operand);
                }
                break;
            }

            case ASTNode::FunctionCall: {
                for (const auto& arg : current->function_args) {
                    if (arg) {
                        work_stack.push_back(arg);
                    }
                }
                break;
            }

            default:
                break;
        }
    }

    return result_vars;
}

// ---------- JSON serialization (basic implementation) ----------

std::string dimension_formula_to_json(const DimensionFormula& dim_formula) {
    std::ostringstream oss;
    oss << "{"
        << "\"id\":\"" << dim_formula.id << "\","
        << "\"formula_text\":\"" << dim_formula.formula_text << "\","
        << "\"result\":" << dim_formula.result << ","
        << "\"is_valid\":" << (dim_formula.is_valid ? "true" : "false") << ","
        << "\"author\":\"" << dim_formula.author << "\","
        << "\"created_at\":\"" << dim_formula.created_at << "\","
        << "\"modified_at\":\"" << dim_formula.modified_at << "\""
        << "}";
    return oss.str();
}

// Forward declaration for recursive JSON deserialization
static ASTNodePtr deserialize_formula_json(const json& j);

// Recursive JSON deserialization implementation
static ASTNodePtr deserialize_formula_json(const json& j) {
    if (!j.contains("type")) {
        throw std::invalid_argument("Formula JSON missing 'type' field");
    }

    std::string type = j["type"].get<std::string>();

    if (type == "constant") {
        if (!j.contains("value")) {
            throw std::invalid_argument("Constant formula missing 'value'");
        }
        double value = j["value"].get<double>();
        return ASTNode::make_number(value);
    }
    else if (type == "variable") {
        if (!j.contains("name")) {
            throw std::invalid_argument("Variable formula missing 'name'");
        }
        std::string name = j["name"].get<std::string>();
        return ASTNode::make_variable("$" + name);
    }
    else if (type == "binary_op") {
        if (!j.contains("left") || !j.contains("right") || !j.contains("op")) {
            throw std::invalid_argument("Binary op formula missing 'left', 'right', or 'op'");
        }
        auto left = deserialize_formula_json(j["left"]);
        auto right = deserialize_formula_json(j["right"]);
        std::string op = j["op"].get<std::string>();

        BinaryOp binary_op;
        if (op == "+") binary_op = BinaryOp::Add;
        else if (op == "-") binary_op = BinaryOp::Sub;
        else if (op == "*") binary_op = BinaryOp::Mul;
        else if (op == "/") binary_op = BinaryOp::Div;
        else if (op == "^") binary_op = BinaryOp::Pow;
        else if (op == "min") binary_op = BinaryOp::Min;
        else if (op == "max") binary_op = BinaryOp::Max;
        else throw std::invalid_argument("Unknown binary operator: " + op);

        return ASTNode::make_binary(binary_op, left, right);
    }
    else if (type == "unary_op") {
        if (!j.contains("operand") || !j.contains("op")) {
            throw std::invalid_argument("Unary op formula missing 'operand' or 'op'");
        }
        auto operand = deserialize_formula_json(j["operand"]);
        std::string op = j["op"].get<std::string>();

        UnaryOp unary_op;
        if (op == "-") unary_op = UnaryOp::Neg;
        else if (op == "abs") unary_op = UnaryOp::Abs;
        else if (op == "sqrt") unary_op = UnaryOp::Sqrt;
        else if (op == "sin") unary_op = UnaryOp::Sin;
        else if (op == "cos") unary_op = UnaryOp::Cos;
        else if (op == "tan") unary_op = UnaryOp::Tan;
        else if (op == "floor") unary_op = UnaryOp::Floor;
        else if (op == "ceil") unary_op = UnaryOp::Ceil;
        else throw std::invalid_argument("Unknown unary operator: " + op);

        return ASTNode::make_unary(unary_op, operand);
    }
    else if (type == "function") {
        if (!j.contains("name") || !j.contains("args")) {
            throw std::invalid_argument("Function formula missing 'name' or 'args'");
        }
        std::string func_name = j["name"].get<std::string>();
        std::vector<ASTNodePtr> args;

        for (const auto& arg : j["args"]) {
            args.push_back(deserialize_formula_json(arg));
        }

        return ASTNode::make_function(func_name, args);
    }
    else if (type == "spec_reference") {
        if (!j.contains("table") || !j.contains("column") || !j.contains("row")) {
            throw std::invalid_argument("Spec reference missing 'table', 'column', or 'row'");
        }
        std::string table = j["table"].get<std::string>();
        std::string col_str = j["column"].get<std::string>();
        int row = j["row"].get<int>();

        char column = col_str.empty() ? 'A' : col_str[0];
        return ASTNode::make_spec_reference(table, column, row);
    }
    else {
        throw std::invalid_argument("Unknown formula type: " + type);
    }
}

DimensionFormula dimension_formula_from_json(const std::string& json_text) {
    DimensionFormula dim_formula;
    dim_formula.is_valid = true;

    try {
        // Parse JSON and extract formula information
        if (json_text.empty()) {
            dim_formula.is_valid = false;
            dim_formula.error_message = "Empty JSON";
            return dim_formula;
        }

        // Use nlohmann::json for proper JSON parsing
        json j = json::parse(json_text);

        // Deserialize the formula AST
        dim_formula.formula_ast = deserialize_formula_json(j);

        // Generate formula text representation
        if (j.contains("formula_text")) {
            dim_formula.formula_text = j["formula_text"].get<std::string>();
        } else {
            dim_formula.formula_text = "[parsed from JSON]";
        }

        return dim_formula;
    }
    catch (const json::exception& e) {
        dim_formula.is_valid = false;
        dim_formula.error_message = std::string("JSON parse error: ") + e.what();
        return dim_formula;
    }
    catch (const std::exception& e) {
        dim_formula.is_valid = false;
        dim_formula.error_message = std::string("Formula deserialization error: ") + e.what();
        return dim_formula;
    }
}

}  // namespace bendcore::formula
