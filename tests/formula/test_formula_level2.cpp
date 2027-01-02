// Parametrisation level 2: the expression language of bendcore_formula
// (docs/modeling/EXPRESSIONS.md). References are independent of the implementation: truth tables
// written out by hand, std:: functions, hand-computed values.

#include <bendcore/formula.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using namespace bendcore::formula;

namespace {

double eval(const std::string& text, std::map<std::string, double> vars = {}) {
    EvaluationContext ctx;
    ctx.variables = std::move(vars);
    return FormulaEvaluator::evaluate_formula(text, ctx);
}

bool fails(const std::string& text, std::map<std::string, double> vars = {}) {
    try {
        eval(text, std::move(vars));
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

std::string failure(const std::string& text) {
    try {
        eval(text);
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

}  // namespace

// Truth table of the comparisons: every row is a value of (a, b) and the expected 0/1 of the six
// operators, in the order < <= > >= == !=.
TEST(FormulaLevel2, ComparisonTruthTable) {
    struct Row {
        double a, b;
        int lt, le, gt, ge, eq, ne;
    };
    const Row rows[] = {
        {1, 2, 1, 1, 0, 0, 0, 1},
        {2, 2, 0, 1, 0, 1, 1, 0},
        {3, 2, 0, 0, 1, 1, 0, 1},
        {-1, -2, 0, 0, 1, 1, 0, 1},
        {0, 0, 0, 1, 0, 1, 1, 0},
        {-5, 5, 1, 1, 0, 0, 0, 1},
    };
    for (const Row& r : rows) {
        const std::map<std::string, double> v{{"a", r.a}, {"b", r.b}};
        EXPECT_EQ(eval("a < b", v), r.lt) << r.a << "," << r.b;
        EXPECT_EQ(eval("a <= b", v), r.le) << r.a << "," << r.b;
        EXPECT_EQ(eval("a > b", v), r.gt) << r.a << "," << r.b;
        EXPECT_EQ(eval("a >= b", v), r.ge) << r.a << "," << r.b;
        EXPECT_EQ(eval("a == b", v), r.eq) << r.a << "," << r.b;
        EXPECT_EQ(eval("a != b", v), r.ne) << r.a << "," << r.b;
    }
}

// and / or / not over all four combinations of two booleans, in both spellings.
TEST(FormulaLevel2, LogicTruthTable) {
    struct Row {
        int p, q, andv, orv, notp;
    };
    const Row rows[] = {{0, 0, 0, 0, 1}, {0, 1, 0, 1, 1}, {1, 0, 0, 1, 0}, {1, 1, 1, 1, 0}};
    for (const Row& r : rows) {
        const std::map<std::string, double> v{{"p", double(r.p)}, {"q", double(r.q)}};
        EXPECT_EQ(eval("p and q", v), r.andv);
        EXPECT_EQ(eval("p && q", v), r.andv);
        EXPECT_EQ(eval("p AND q", v), r.andv);
        EXPECT_EQ(eval("p or q", v), r.orv);
        EXPECT_EQ(eval("p || q", v), r.orv);
        EXPECT_EQ(eval("p Or q", v), r.orv);
        EXPECT_EQ(eval("not p", v), r.notp);
        EXPECT_EQ(eval("!p", v), r.notp);
    }
    // Any non-zero number is true.
    EXPECT_EQ(eval("not 5"), 0);
    EXPECT_EQ(eval("not 0"), 1);
    EXPECT_EQ(eval("-2 and 0.5"), 1);
    // Three-valued combinations of one expression: (p and q) or not p.
    for (int p = 0; p < 2; ++p) {
        for (int q = 0; q < 2; ++q) {
            const bool expected = (p && q) || !p;
            EXPECT_EQ(eval("(p and q) or not p", {{"p", double(p)}, {"q", double(q)}}), expected ? 1 : 0);
        }
    }
}

// Precedence: not > comparison > and > or; arithmetic binds tighter than comparison.
TEST(FormulaLevel2, Precedence) {
    EXPECT_EQ(eval("1 or 0 and 0"), 1);            // and before or
    EXPECT_EQ(eval("(1 or 0) and 0"), 0);
    EXPECT_EQ(eval("not 1 == 0"), 1);              // not (1 == 0)
    EXPECT_EQ(eval("2 + 3 > 4 and 10 / 2 == 5"), 1);
    EXPECT_EQ(eval("1 + 1 == 2"), 1);
    EXPECT_EQ(eval("2 * 3 <= 5"), 0);
}

TEST(FormulaLevel2, IfSelectsBranch) {
    EXPECT_EQ(eval("if(1, 10, 20)"), 10);
    EXPECT_EQ(eval("if(0, 10, 20)"), 20);
    EXPECT_EQ(eval("if(x > 5, x * 2, x / 2)", {{"x", 8}}), 16);
    EXPECT_EQ(eval("if(x > 5, x * 2, x / 2)", {{"x", 4}}), 2);
    // Nested.
    for (double x : {-3.0, 0.0, 7.0}) {
        const double expected = x < 0 ? -1.0 : (x == 0 ? 0.0 : 1.0);
        EXPECT_EQ(eval("if(x < 0, -1, if(x == 0, 0, 1))", {{"x", x}}), expected);
    }
    // Lazy: the branch not taken is not evaluated (division by zero, unknown variable).
    EXPECT_EQ(eval("if(d != 0, 10 / d, -1)", {{"d", 0}}), -1);
    EXPECT_EQ(eval("if(d != 0, 10 / d, -1)", {{"d", 4}}), 2.5);
    EXPECT_EQ(eval("if(1, 5, missing)"), 5);
    EXPECT_TRUE(fails("if(0, 5, missing)"));
    // Short-circuit and/or.
    EXPECT_EQ(eval("d != 0 and 10 / d > 1", {{"d", 0}}), 0);
    EXPECT_EQ(eval("d == 0 or 10 / d > 1", {{"d", 0}}), 1);
}

TEST(FormulaLevel2, FunctionsAgainstStd) {
    for (double x : {-7.5, -2.5, -0.4, 0.0, 0.4, 2.5, 3.49, 7.5}) {
        const std::map<std::string, double> v{{"x", x}};
        EXPECT_DOUBLE_EQ(eval("abs(x)", v), std::fabs(x));
        EXPECT_DOUBLE_EQ(eval("floor(x)", v), std::floor(x));
        EXPECT_DOUBLE_EQ(eval("ceil(x)", v), std::ceil(x));
        EXPECT_DOUBLE_EQ(eval("round(x)", v), std::round(x));
        EXPECT_DOUBLE_EQ(eval("sign(x)", v), (x > 0) - (x < 0));
        EXPECT_DOUBLE_EQ(eval("exp(x / 4)", v), std::exp(x / 4));
        EXPECT_DOUBLE_EQ(eval("sin(x)", v), std::sin(x * M_PI / 180));
        EXPECT_DOUBLE_EQ(eval("cos(x)", v), std::cos(x * M_PI / 180));
        EXPECT_DOUBLE_EQ(eval("atan(x)", v), std::atan(x) * 180 / M_PI);
        EXPECT_DOUBLE_EQ(eval("round(x, 1)", v), std::round(x * 10) / 10);
        EXPECT_DOUBLE_EQ(eval("round(x, 0)", v), std::round(x));
        EXPECT_DOUBLE_EQ(eval("clamp(x, -1, 3)", v), std::min(std::max(x, -1.0), 3.0));
        EXPECT_DOUBLE_EQ(eval("mod(x, 2)", v), std::fmod(x, 2.0));
        EXPECT_DOUBLE_EQ(eval("pow(2, x)", v), std::pow(2.0, x));
        for (double y : {-3.0, 0.0, 1.5, 9.0}) {
            const std::map<std::string, double> w{{"x", x}, {"y", y}};
            EXPECT_DOUBLE_EQ(eval("min(x, y)", w), std::min(x, y));
            EXPECT_DOUBLE_EQ(eval("max(x, y)", w), std::max(x, y));
            EXPECT_DOUBLE_EQ(eval("atan2(x, y)", w), std::atan2(x, y) * 180 / M_PI);
        }
    }
    EXPECT_DOUBLE_EQ(eval("min(4, 2, 9, 3)"), 2);
    EXPECT_DOUBLE_EQ(eval("max(4, 2, 9, 3)"), 9);
    EXPECT_DOUBLE_EQ(eval("sqrt(144)"), 12);
    EXPECT_DOUBLE_EQ(eval("ln(x)", {{"x", 5}}), std::log(5.0));
    EXPECT_DOUBLE_EQ(eval("log10(1000)"), 3);
    EXPECT_DOUBLE_EQ(eval("asin(0.5)"), std::asin(0.5) * 180 / M_PI);
    EXPECT_DOUBLE_EQ(eval("acos(0.5)"), std::acos(0.5) * 180 / M_PI);
    // round: half away from zero.
    EXPECT_EQ(eval("round(2.5)"), 3);
    EXPECT_EQ(eval("round(-2.5)"), -3);
    EXPECT_NEAR(eval("round(3.14159, 2)"), 3.14, 1e-12);
    EXPECT_NEAR(eval("round(1234, -2)"), 1200, 1e-9);
}

TEST(FormulaLevel2, ComparisonTolerance) {
    // 0.1 + 0.2 is not 0.3 in binary floating point; the comparison tolerates the rounding.
    EXPECT_NE(0.1 + 0.2, 0.3);
    EXPECT_EQ(eval("0.1 + 0.2 == 0.3"), 1);
    EXPECT_EQ(eval("0.1 + 0.2 != 0.3"), 0);
    EXPECT_EQ(eval("0.1 + 0.2 <= 0.3"), 1);
    EXPECT_EQ(eval("0.1 + 0.2 < 0.3"), 0);
    EXPECT_EQ(eval("0.3 >= 0.1 + 0.2"), 1);
    // A real difference is still a difference.
    EXPECT_EQ(eval("1 == 1.000001"), 0);
}

TEST(FormulaLevel2, Diagnostics) {
    EXPECT_NE(failure("1 < 2 < 3").find("chained comparison"), std::string::npos);
    EXPECT_NE(failure("if(1, 2)").find("3 argument"), std::string::npos);
    EXPECT_NE(failure("round(1, 2, 3)").find("round"), std::string::npos);
    EXPECT_NE(failure("clamp(1, 5, 2)").find("clamp"), std::string::npos);
    EXPECT_NE(failure("and + 1").find("reserved"), std::string::npos);
    EXPECT_NE(failure("foo(1)").find("Unknown function"), std::string::npos);
    EXPECT_TRUE(fails("1 / 0"));
    EXPECT_TRUE(fails("mod(1, 0)"));
    EXPECT_TRUE(fails("ln(0)"));
    EXPECT_TRUE(fails("asin(2)"));
    EXPECT_TRUE(fails("1 &"));
    EXPECT_TRUE(fails("1 |"));
    EXPECT_TRUE(fails("1 = 2"));

    // validate(): errors without evaluation (unknown variables are not an error).
    EXPECT_EQ(validate(FormulaParser::parse("if(a > 1, b, c)")), "");
    EXPECT_NE(validate(FormulaParser::parse("if(a, b)")), "");
    EXPECT_NE(validate(FormulaParser::parse("nosuch(a)")), "");
    EXPECT_NE(validate(FormulaParser::parse("1 + min(a)")), "");
}

// Expressions that were valid before keep their value: arithmetic, $names, specification
// references, the old function names.
TEST(FormulaLevel2, OldSyntaxUnchanged) {
    EXPECT_DOUBLE_EQ(eval("5 + 3 * 2"), 11);
    EXPECT_DOUBLE_EQ(eval("$OD * 2 + 5", {{"$OD", 20}}), 45);
    EXPECT_DOUBLE_EQ(eval("2 ^ 3 ^ 2"), 512);
    EXPECT_DOUBLE_EQ(eval("-(3 - 5)"), 2);
    EXPECT_DOUBLE_EQ(eval("sqrt(16) + abs(-3) + min(7, 4) + max(1, 2) + floor(2.9) + ceil(2.1) + round(2.4)"),
                     4 + 3 + 4 + 2 + 2 + 3 + 2);
    EXPECT_DOUBLE_EQ(eval("sin(30) + cos(60) + tan(45)"), std::sin(M_PI / 6) + std::cos(M_PI / 3) + std::tan(M_PI / 4));
    EvaluationContext ctx;
    ctx.specification_tables["BOM"][5]['B'] = 12.5;
    EXPECT_DOUBLE_EQ(FormulaEvaluator::evaluate_formula("=BOM.B5 * 2", ctx), 25);
    // The '=' of a specification reference is not a comparison.
    EXPECT_DOUBLE_EQ(FormulaEvaluator::evaluate_formula("=BOM.B5 == 12.5", ctx), 1);
}
