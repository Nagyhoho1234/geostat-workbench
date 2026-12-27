// =============================================================================
//  tests/unit/test_review_expr_hardening.cpp — regression tests for the
//  review-fixes hardening of gs_expr and gs_core number parsing:
//    * locale-independent number parsing (comma-decimal LC_NUMERIC)
//    * gs::core::parse_double_prefix strtod-compatible semantics
//    * double -> integer conversions without UB (NaN / inf / huge values)
//    * parser nesting depth / tree height limits
// =============================================================================

#include "../../libs/gs_expr/src/ast.hpp"
#include "../../libs/gs_expr/src/expr_safe_cast.hpp"
#include "../../libs/gs_expr/src/interval_stats.hpp"
#include "../../libs/gs_expr/src/parser.hpp"
#include "../../libs/gs_expr/src/vm.hpp"

#include <gs/core/number_parse.hpp>

#include <catch2/catch_test_macros.hpp>

#include <clocale>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

using namespace gs::expr;
using gs::core::ErrorCode;

namespace {

// Switches LC_NUMERIC to a comma-decimal locale for the scope; ok() is false
// when no such locale is installed (the test is then skipped).
class CommaDecimalLocale {
public:
    CommaDecimalLocale() {
        const char* prev = std::setlocale(LC_NUMERIC, nullptr);
        saved_ = prev ? prev : "C";
        for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "German_Germany.1252",
                                 "German", "hu_HU.UTF-8", "Hungarian"}) {
            if (std::setlocale(LC_NUMERIC, name) != nullptr) {
                const std::lconv* lc = std::localeconv();
                if (lc && lc->decimal_point && lc->decimal_point[0] == ',') {
                    ok_ = true;
                    return;
                }
            }
        }
        std::setlocale(LC_NUMERIC, saved_.c_str());
    }
    ~CommaDecimalLocale() { std::setlocale(LC_NUMERIC, saved_.c_str()); }
    CommaDecimalLocale(const CommaDecimalLocale&) = delete;
    CommaDecimalLocale& operator=(const CommaDecimalLocale&) = delete;
    [[nodiscard]] bool ok() const noexcept { return ok_; }

private:
    std::string saved_;
    bool ok_{false};
};

// Runs `fn` to completion on a thread whose native stack is `stack_bytes`
// (rounded up by the OS to its minimum / page granularity). Returns false
// when the thread could not be created. A stack overflow in `fn` crashes the
// test process, which is exactly the regression the callers guard against.
bool run_on_small_stack(std::size_t stack_bytes, std::function<void()> fn) {
#if defined(_WIN32)
    const auto entry = [](void* arg) -> unsigned {
        (*static_cast<std::function<void()>*>(arg))();
        return 0;
    };
    const std::uintptr_t h =
        _beginthreadex(nullptr, static_cast<unsigned>(stack_bytes), entry, &fn,
                       STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (h == 0) return false;
    WaitForSingleObject(reinterpret_cast<HANDLE>(h), INFINITE);
    CloseHandle(reinterpret_cast<HANDLE>(h));
    return true;
#else
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) return false;
    if (pthread_attr_setstacksize(&attr, stack_bytes) != 0) {
        pthread_attr_destroy(&attr);
        return false;
    }
    const auto entry = [](void* arg) -> void* {
        (*static_cast<std::function<void()>*>(arg))();
        return nullptr;
    };
    pthread_t tid{};
    const int rc = pthread_create(&tid, &attr, entry, &fn);
    pthread_attr_destroy(&attr);
    if (rc != 0) return false;
    pthread_join(tid, nullptr);
    return true;
#endif
}

// Sanitizer builds use several times more stack per frame (red zones, fake
// stacks); the small-stack budget below is only meaningful without them.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool kSanitizedBuild = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(memory_sanitizer)
constexpr bool kSanitizedBuild = true;
#else
constexpr bool kSanitizedBuild = false;
#endif
#else
constexpr bool kSanitizedBuild = false;
#endif

std::string repeat(const std::string& s, int n) {
    std::string out;
    for (int i = 0; i < n; ++i) out += s;
    return out;
}

} // namespace

TEST_CASE("review: parse_double_prefix mirrors strtod grammar", "[review][number_parse]") {
    using gs::core::parse_double_prefix;

    auto r = parse_double_prefix("  +1.5e3xyz");
    REQUIRE(r.ok);
    REQUIRE(r.value == 1500.0);
    REQUIRE(r.consumed == 8);

    r = parse_double_prefix("-0.25");
    REQUIRE(r.ok);
    REQUIRE(r.value == -0.25);
    REQUIRE(r.consumed == 5);

    r = parse_double_prefix("-inf");
    REQUIRE(r.ok);
    REQUIRE(std::isinf(r.value));
    REQUIRE(r.value < 0.0);

    r = parse_double_prefix("NaN");
    REQUIRE(r.ok);
    REQUIRE(std::isnan(r.value));

    r = parse_double_prefix("0x1p3");
    REQUIRE(r.ok);
    REQUIRE(r.value == 8.0);
    REQUIRE(r.consumed == 5);

    r = parse_double_prefix("0xzz");  // strtod parses just the "0"
    REQUIRE(r.ok);
    REQUIRE(r.value == 0.0);
    REQUIRE(r.consumed == 1);

    REQUIRE_FALSE(parse_double_prefix("").ok);
    REQUIRE_FALSE(parse_double_prefix("   ").ok);
    REQUIRE_FALSE(parse_double_prefix("+-1").ok);
    REQUIRE_FALSE(parse_double_prefix("abc").ok);
    REQUIRE(parse_double_prefix("abc").consumed == 0);

    r = parse_double_prefix("1e400");
    REQUIRE(r.ok);
    REQUIRE(r.out_of_range);
    REQUIRE(r.value == HUGE_VAL);

    r = parse_double_prefix("-1e400");
    REQUIRE(r.ok);
    REQUIRE(r.out_of_range);
    REQUIRE(r.value == -HUGE_VAL);

    r = parse_double_prefix("1e-400");
    REQUIRE(r.ok);
    REQUIRE(r.out_of_range);
    REQUIRE(r.value == 0.0);

    double v = 0.0;
    REQUIRE(gs::core::parse_double_full(" 2.5 ", v));
    REQUIRE(v == 2.5);
    REQUIRE_FALSE(gs::core::parse_double_full("2.5x", v));
    REQUIRE_FALSE(gs::core::parse_double_full("2,5", v));
}

TEST_CASE("review: number parsing ignores a comma-decimal LC_NUMERIC", "[review][locale]") {
    CommaDecimalLocale loc;
    if (!loc.ok()) {
        SKIP("no comma-decimal locale (de_DE / German / hu_HU) is installed");
    }
    double v = 0.0;
    REQUIRE(gs::core::parse_double_full("1.5", v));
    REQUIRE(v == 1.5);
    REQUIRE(gs::core::c_strtod("-2.75e1") == -27.5);

    auto r = eval_expression("1.5 + 1.25");
    REQUIRE(r.has_value());
    REQUIRE(r->as_number() == 2.75);

    auto parsed = parse("0.5");
    REQUIRE(parsed.has_value());
    REQUIRE((*parsed)->is<NumberLit>());
}

TEST_CASE("review: safe integer conversion helpers are total", "[review][expr][ub]") {
    using namespace gs::expr::detail;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    REQUIRE(safe_to_i64(nan) == 0);
    REQUIRE(safe_to_i64(inf) == 0);
    REQUIRE(safe_to_i64(1e300) == std::numeric_limits<std::int64_t>::max());
    REQUIRE(safe_to_i64(-1e300) == std::numeric_limits<std::int64_t>::min());
    REQUIRE(safe_to_i64(-2.9) == -2);
    REQUIRE(safe_to_int(1e300) == std::numeric_limits<int>::max());
    REQUIRE(safe_to_int(-1e300) == std::numeric_limits<int>::min());
    REQUIRE(safe_to_size(nan) == 0);
    REQUIRE(safe_to_size(-5.0) == 0);
    REQUIRE(safe_to_size(3.9) == 3);
    REQUIRE(safe_to_size(inf) == std::numeric_limits<std::size_t>::max());
    REQUIRE(safe_to_size(1e300) == std::numeric_limits<std::size_t>::max());
}

TEST_CASE("review: bitwise ops and string builtins on NaN/inf/huge values", "[review][expr][ub]") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    EvalOptions strict;
    strict.nodata_on_domain_error = false;

    const std::unordered_map<std::string, ExprValue> vars = {
        {"N", ExprValue(nan)}, {"I", ExprValue(inf)}, {"H", ExprValue(1e300)},
        {"M", ExprValue(-1e300)}};

    // Infinite operands of integer operators are domain errors.
    for (const char* src : {"I & 1", "I | 1", "I << 1", "I >> 1", "1 << I", "~I"}) {
        auto r = eval_expression(src, vars, strict);
        INFO(src);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
        // Default options map the domain error to NoData instead.
        auto d = eval_expression(src, vars);
        REQUIRE(d.has_value());
        REQUIRE(gs::core::is_nodata(d->as_number()));
    }

    // NaN counts as NoData and propagates (never reaches an integer cast).
    for (const char* src : {"N & 1", "N >> 2", "~N"}) {
        INFO(src);
        auto r = eval_expression(src, vars, strict);
        REQUIRE(r.has_value());
        REQUIRE(gs::core::is_nodata(r->as_number()));
    }

    // Huge finite operands saturate instead of invoking UB.
    for (const char* src : {"H & 1", "H | 1", "H << 1", "M >> 1", "~H", "~M"}) {
        INFO(src);
        REQUIRE(eval_expression(src, vars, strict).has_value());
    }

    auto left = eval_expression("left(\"abcdef\", H)", vars, strict);
    REQUIRE(left.has_value());
    REQUIRE(left->as_string() == "abcdef");
    auto right = eval_expression("right(\"abcdef\", H)", vars, strict);
    REQUIRE(right.has_value());
    REQUIRE(right->as_string() == "abcdef");
    auto mid = eval_expression("mid(\"abcdef\", M, H)", vars, strict);
    REQUIRE(mid.has_value());
    REQUIRE(mid->as_string() == "abcdef");
    auto find = eval_expression("find(\"c\", \"abcdef\", M)", vars, strict);
    REQUIRE(find.has_value());
    REQUIRE(find->as_number() == 3.0);

    // NaN counts / positions: a domain error, or NoData if the engine
    // short-circuits NoData arguments first; never UB.
    for (const char* src : {"left(\"abc\", N)", "right(\"abc\", N)", "mid(\"abc\", N)",
                            "mid(\"abc\", 1, N)", "find(\"a\", \"abc\", N)", "chr(N)"}) {
        INFO(src);
        auto r = eval_expression(src, vars, strict);
        if (r.has_value()) {
            REQUIRE(r->is_number());
            REQUIRE(gs::core::is_nodata(r->as_number()));
        } else {
            REQUIRE(r.error().code == ErrorCode::InvalidArgument);
        }
    }
    REQUIRE_FALSE(eval_expression("chr(H)", vars, strict).has_value());

    // Integer literal beyond int64 falls back to double without UB.
    auto big = eval_expression("99999999999999999999");
    REQUIRE(big.has_value());
    REQUIRE(big->as_number() == 1e20);
}

TEST_CASE("review: parser rejects excessive nesting with ParseError", "[review][expr][depth]") {
    // Moderate nesting still parses.
    {
        const std::string ok_src = repeat("(", 100) + "1" + repeat(")", 100);
        auto r = parse(ok_src);
        REQUIRE(r.has_value());
    }
    // Deep parentheses, prefix operators, IF nesting and power chains fail
    // cleanly instead of overflowing the stack.
    const std::string deep_parens = repeat("(", 5000) + "1" + repeat(")", 5000);
    const std::string deep_unary = repeat("-", 5000) + "1";
    const std::string deep_power = "2" + repeat("^2", 5000);
    const std::string deep_calls = repeat("abs(", 5000) + "1" + repeat(")", 5000);
    const std::string deep_ternary = repeat("1 ? 1 : ", 5000) + "1";
    for (const std::string* src : {&deep_parens, &deep_unary, &deep_power, &deep_calls, &deep_ternary}) {
        auto r = parse(*src);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }

    // Long left-associative chains: moderate length works, absurd length is
    // rejected (tree height limit) rather than overflowing during compile/eval
    // or AST destruction.
    {
        const std::string sum = "1" + repeat("+1", 499);
        auto r = eval_expression(sum);
        REQUIRE(r.has_value());
        REQUIRE(r->as_number() == 500.0);
    }
    {
        // Height is computed per subtree: a long chain followed by a
        // parenthesised chain has height ~601, not 600 + 500.
        const std::string src = "1" + repeat("+1", 599) + "+(1" + repeat("+1", 499) + ")";
        auto r = eval_expression(src);
        REQUIRE(r.has_value());
        REQUIRE(r->as_number() == 1100.0);
        const std::string args = "max(1" + repeat("+1", 899) + ", 1" + repeat("+1", 899) + ")";
        auto m = eval_expression(args);
        REQUIRE(m.has_value());
        REQUIRE(m->as_number() == 900.0);
    }
    {
        const std::string sum = "1" + repeat("+1", 100000);
        auto r = parse(sum);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
}

TEST_CASE("review: operator-stack parser keeps Appendix A precedence and associativity",
          "[review][expr][precedence]") {
    const auto dump = [](const char* src) {
        auto r = parse(src);
        REQUIRE(r.has_value());
        return dump_ast(**r);
    };
    // Loosest to tightest: every operator nests into the right operand.
    REQUIRE(dump("1 || 2 && 3 | 4 xor 5 & 6 == 7 < 8 << 9 + 10 * 11") ==
            "(OR 1 (AND 2 (| 3 (XOR 4 (& 5 (= 6 (< 7 (<< 8 (+ 9 (* 10 11))))))))))");
    // Tightest to loosest: every operator reduces before the next one.
    REQUIRE(dump("1 * 2 + 3 << 4 < 5 == 6 & 7 xor 8 | 9 && 10 || 11") ==
            "(OR (AND (| (XOR (& (= (< (<< (+ (* 1 2) 3) 4) 5) 6) 7) 8) 9) 10) 11)");
    // Left associativity within a tier, mixed tiers in the middle of a chain.
    REQUIRE(dump("1 - 2 - 3") == "(- (- 1 2) 3)");
    REQUIRE(dump("8 / 4 / 2 % 3") == "(% (/ (/ 8 4) 2) 3)");
    REQUIRE(dump("1 + 2 * 3 - 4 / 5 + 6") == "(+ (- (+ 1 (* 2 3)) (/ 4 5)) 6)");
    REQUIRE(dump("1 < 2 + 3 * 4 && 5 > 6 - 7") ==
            "(AND (< 1 (+ 2 (* 3 4))) (> 5 (- 6 7)))");
    REQUIRE(dump("A <> B = C") == "(= (<> A B) C)");
    // Power is right-associative and binds tighter than prefix operators.
    REQUIRE(dump("2 ^ 3 ^ 2") == "(^ 2 (^ 3 2))");
    REQUIRE(dump("-2 ^ 2") == "(- (^ 2 2))");
    REQUIRE(dump("2 ^ -3 ^ 2") == "(^ 2 (- (^ 3 2)))");
    REQUIRE(dump("- ! ~ + X * 2") == "(* (- (! (~ (+ X)))) 2)");
    // Conditionals: right-associative ternary, IF in operand position.
    REQUIRE(dump("A ? B : C ? D : E") == "(?: A B (?: C D E))");
    REQUIRE(dump("A || B ? 1 + 2 : 3 * 4") == "(?: (OR A B) (+ 1 2) (* 3 4))");
    REQUIRE(dump("1 + IF(A, B, C) * 2") == "(+ 1 (* (IF A B C) 2))");
    REQUIRE(dump("(1 + 2) * (3 - 4)") == "(* (+ 1 2) (- 3 4))");
    REQUIRE(dump("max(1, 2 + 3, -4) ^ 2") == "(^ (max 1 (+ 2 3) (- 4)) 2)");

    // Values through the bytecode compiler (left-spine iteration must emit
    // the same program as a post-order walk, including short-circuit jumps).
    const auto value = [](const char* src) {
        auto r = eval_expression(src);
        REQUIRE(r.has_value());
        return r->as_number();
    };
    REQUIRE(value("1 + 2 * 3 - 4 / 5 + 6") == 1.0 + 2.0 * 3.0 - 4.0 / 5.0 + 6.0);
    REQUIRE(value("100 - 1 - 2 - 3 - 4") == 90.0);
    REQUIRE(value("0 && 1/0 && 1/0") == 0.0);        // rhs never evaluated
    REQUIRE(value("0 || 0 || 3 || 1/0") == 1.0);     // normalised to 0/1
    REQUIRE(value("1 && 2 && 0 || 7 && 1") == 1.0);
    REQUIRE(value("2 ^ 3 ^ 2") == 512.0);
    REQUIRE(value("-2 ^ 2") == -4.0);
    REQUIRE(value("1 ? 2 : 0 ? 3 : 4") == 2.0);
}

TEST_CASE("review: expression limits leave headroom on a small thread stack",
          "[review][expr][depth][stack]") {
    if (kSanitizedBuild) {
        SKIP("stack budget is not meaningful in a sanitizer build");
    }

    // Worst-case shapes for the parser (frames per nesting level), the
    // bytecode compiler and the tree-walking worksheet evaluator (frames per
    // walk level). Each generator is driven to the deepest input the parser
    // still accepts.
    struct Shape {
        const char* name;
        std::function<std::string(int)> gen;
    };
    const std::vector<Shape> shapes = {
        {"parens", [](int n) { return repeat("(", n) + "1" + repeat(")", n); }},
        {"calls", [](int n) { return repeat("abs(", n) + "1" + repeat(")", n); }},
        {"if", [](int n) { return repeat("IF(1,1,", n) + "1" + repeat(")", n); }},
        {"ternary", [](int n) { return repeat("1?1:", n) + "1"; }},
        {"ternary in parens", [](int n) { return repeat("1?(", n) + "1" + repeat("):1", n); }},
        {"prefix", [](int n) { return repeat("-", n) + "1"; }},
        {"power", [](int n) { return "2" + repeat("^1", n); }},
        {"right nesting", [](int n) { return repeat("1+(", n) + "1" + repeat(")", n); }},
        {"all tiers",
         [](int n) {
             return repeat("1||1&&1|1 xor 1&1==1<1<<1+1*-(", n) + "1" + repeat(")", n);
         }},
        {"mixed calls", [](int n) { return repeat("1+2*-max(1,", n) + "1" + repeat(")", n); }},
        {"mixed IF", [](int n) { return repeat("1+2*-IF(1,1,", n) + "1" + repeat(")", n); }},
        {"short circuit", [](int n) { return repeat("1&&(", n) + "1" + repeat(")", n); }},
        {"strings",
         [](int n) { return repeat("concat(\"a\",", n) + "\"b\"" + repeat(")", n); }},
        {"long chain", [](int n) { return "1" + repeat("+1", n); }},
    };

    // 256 KiB: a quarter of the smallest default thread stack we ship on
    // (1 MiB for lld-linked Windows executables), half of a macOS secondary
    // thread.
    constexpr std::size_t kStackBytes = 256u * 1024u;

    for (const Shape& shape : shapes) {
        INFO(shape.name);
        // Largest n the parser accepts (accepting is monotonic in n).
        int lo = 1;
        int hi = 4096;
        REQUIRE(parse(shape.gen(lo)).has_value());
        REQUIRE_FALSE(parse(shape.gen(hi)).has_value());
        while (lo + 1 < hi) {
            const int mid = lo + (hi - lo) / 2;
            (parse(shape.gen(mid)).has_value() ? lo : hi) = mid;
        }
        // Every shape must admit a useful depth; none may be unbounded.
        REQUIRE(lo >= 10);
        const std::string at_limit = shape.gen(lo);
        const std::string far_beyond = shape.gen(lo + 20000);

        bool parsed = false;
        bool compiled = false;
        bool evaluated = false;
        bool worksheet_ok = false;
        bool dumped = false;
        bool rejected = false;
        const bool ran = run_on_small_stack(kStackBytes, [&] {
            {
                auto beyond = parse(far_beyond);
                rejected = !beyond.has_value() && beyond.error().code == ErrorCode::ParseError;
            }
            auto ast = parse(at_limit);
            parsed = ast.has_value();
            if (!parsed) return;
            compiled = compile(**ast).has_value();
            dumped = !dump_ast(**ast).empty();
            evaluated = eval_expression(at_limit).has_value();
            DenseWorksheetView sheet;
            sheet.rows = 1;
            sheet.cols = 1;
            sheet.cells = {ExprValue(1.0)};
            worksheet_ok = eval_worksheet_ast(**ast, sheet, 0, 0).has_value();
            // `ast` is destroyed here, still on the small stack.
        });
        REQUIRE(ran);
        REQUIRE(rejected);
        REQUIRE(parsed);
        REQUIRE(compiled);
        REQUIRE(dumped);
        REQUIRE(evaluated);
        REQUIRE(worksheet_ok);
    }

    // A chain at the cap evaluates to the right value on the small stack, in
    // both engines.
    double vm_sum = 0.0;
    double ws_sum = 0.0;
    REQUIRE(run_on_small_stack(kStackBytes, [&] {
        const std::string sum = "1" + repeat("+1", 1000);
        if (auto v = eval_expression(sum); v.has_value()) vm_sum = v->as_number();
        DenseWorksheetView sheet;
        sheet.rows = 1;
        sheet.cols = 1;
        sheet.cells = {ExprValue(1.0)};
        if (auto v = eval_worksheet_expr(sum, sheet, 0, 0); v.has_value()) ws_sum = v->as_number();
    }));
    REQUIRE(vm_sum == 1001.0);
    REQUIRE(ws_sum == 1001.0);
}
