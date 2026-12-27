// =============================================================================
//  tests/unit/test_t-010.cpp — Appendix A Expression VM & Builtins (T-010)
// =============================================================================

#include "vm.hpp"
#include "builtins.hpp"
#include "parser.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <string>
#include <unordered_map>
#include <cstddef>
#include <string_view>
#include <vector>
#include "special_math.hpp"

using Catch::Approx;
using namespace gs::expr;
using gs::core::kNoDataValue;

namespace {

double eval_num(std::string_view src,
                const std::unordered_map<std::string, ExprValue>& vars = {},
                EvalOptions opts = {}) {
    auto r = eval_expression(src, vars, opts);
    REQUIRE(r.has_value());
    REQUIRE(r->is_number());
    return r->as_number();
}

std::string eval_str(std::string_view src,
                     const std::unordered_map<std::string, ExprValue>& vars = {}) {
    auto r = eval_expression(src, vars);
    REQUIRE(r.has_value());
    REQUIRE(r->is_string());
    return r->as_string();
}

}  // namespace

TEST_CASE("T-010 Trig & Hyperbolic builtins match std math to < 1e-12", "[t010][trig]") {
    const double x = 0.73;
    const std::unordered_map<std::string, ExprValue> v{{"X", x}, {"Y", -0.41}};

    REQUIRE(eval_num("sin(x)", v) == Approx(std::sin(x)).epsilon(1e-12));
    REQUIRE(eval_num("cos(x)", v) == Approx(std::cos(x)).epsilon(1e-12));
    REQUIRE(eval_num("tan(x)", v) == Approx(std::tan(x)).epsilon(1e-12));
    REQUIRE(eval_num("asin(x)", v) == Approx(std::asin(x)).epsilon(1e-12));
    REQUIRE(eval_num("acos(x)", v) == Approx(std::acos(x)).epsilon(1e-12));
    REQUIRE(eval_num("atan(x)", v) == Approx(std::atan(x)).epsilon(1e-12));
    REQUIRE(eval_num("atan2(y, x)", v) == Approx(std::atan2(-0.41, x)).epsilon(1e-12));
    REQUIRE(eval_num("sinh(x)", v) == Approx(std::sinh(x)).epsilon(1e-12));
    REQUIRE(eval_num("cosh(x)", v) == Approx(std::cosh(x)).epsilon(1e-12));
    REQUIRE(eval_num("tanh(x)", v) == Approx(std::tanh(x)).epsilon(1e-12));
    REQUIRE(eval_num("asinh(x)", v) == Approx(std::asinh(x)).epsilon(1e-12));
    REQUIRE(eval_num("acosh(2.5)") == Approx(std::acosh(2.5)).epsilon(1e-12));
    REQUIRE(eval_num("atanh(x)", v) == Approx(std::atanh(x)).epsilon(1e-12));
    REQUIRE(eval_num("sec(x)", v) == Approx(1.0 / std::cos(x)).epsilon(1e-12));
    REQUIRE(eval_num("csc(x)", v) == Approx(1.0 / std::sin(x)).epsilon(1e-12));
    REQUIRE(eval_num("cot(x)", v) == Approx(1.0 / std::tan(x)).epsilon(1e-12));
    REQUIRE(eval_num("d2r(180)") == Approx(std::numbers::pi).epsilon(1e-12));
    REQUIRE(eval_num("r2d(pi())") == Approx(180.0).epsilon(1e-12));
    REQUIRE(eval_num("hypot(3, 4)") == Approx(5.0).epsilon(1e-12));
}

TEST_CASE("T-010 Bessel functions j0..yn, besselj/y/i/k match C++ std math to < 1e-12",
          "[t010][bessel]") {
    const double x = 2.4;
    const std::unordered_map<std::string, ExprValue> v{{"X", x}};

    REQUIRE(eval_num("j0(x)", v) == Approx(gs::expr::special::cyl_bessel_j(0.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("j1(x)", v) == Approx(gs::expr::special::cyl_bessel_j(1.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("jn(3, x)", v) == Approx(gs::expr::special::cyl_bessel_j(3.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("jn(-3, x)", v) == Approx(-gs::expr::special::cyl_bessel_j(3.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("y0(x)", v) == Approx(gs::expr::special::cyl_neumann(0.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("y1(x)", v) == Approx(gs::expr::special::cyl_neumann(1.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("yn(2, x)", v) == Approx(gs::expr::special::cyl_neumann(2.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("besselj(2, x)", v) == Approx(gs::expr::special::cyl_bessel_j(2.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("bessely(2, x)", v) == Approx(gs::expr::special::cyl_neumann(2.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("besseli(1, x)", v) == Approx(gs::expr::special::cyl_bessel_i(1.0, x)).epsilon(1e-12));
    REQUIRE(eval_num("besselk(1, x)", v) == Approx(gs::expr::special::cyl_bessel_k(1.0, x)).epsilon(1e-12));

    // Domain error y0(0) -> NoData in default safe mode, Error in strict mode
    REQUIRE(gs::core::is_nodata(eval_num("y0(0)")));
    EvalOptions strict;
    strict.nodata_on_domain_error = false;
    REQUIRE_FALSE(eval_expression("y0(0)", {}, strict).has_value());
}

TEST_CASE("T-010 Exp/Log, Special, Misc and fmod(x,0)==0 contract", "[t010][math]") {
    REQUIRE(eval_num("exp(1.5)") == Approx(std::exp(1.5)).epsilon(1e-12));
    REQUIRE(eval_num("ln(e())") == Approx(1.0).epsilon(1e-12));
    REQUIRE(eval_num("log(e())") == Approx(1.0).epsilon(1e-12));
    REQUIRE(eval_num("log10(1000)") == Approx(3.0).epsilon(1e-12));
    REQUIRE(eval_num("log2(256)") == Approx(8.0).epsilon(1e-12));
    REQUIRE(eval_num("pow(2, 10)") == Approx(1024.0).epsilon(1e-12));
    REQUIRE(eval_num("2^3^2") == Approx(512.0).epsilon(1e-12));       // right-associative
    REQUIRE(eval_num("-3^2") == Approx(-9.0).epsilon(1e-12));         // -(3^2)
    REQUIRE(eval_num("sqrt(2)") == Approx(std::sqrt(2.0)).epsilon(1e-12));
    REQUIRE(eval_num("cbrt(27)") == Approx(3.0).epsilon(1e-12));
    REQUIRE(eval_num("erf(0.5)") == Approx(std::erf(0.5)).epsilon(1e-12));
    REQUIRE(eval_num("erfc(0.5)") == Approx(std::erfc(0.5)).epsilon(1e-12));
    REQUIRE(eval_num("gamma(5)") == Approx(24.0).epsilon(1e-12));
    REQUIRE(eval_num("lgamma(5)") == Approx(std::lgamma(5.0)).epsilon(1e-12));

    // Explicit T-010 verification gate: fmod(x, 0) == 0 (even in strict mode!)
    EvalOptions strict;
    strict.nodata_on_domain_error = false;
    REQUIRE(eval_num("fmod(7.5, 0)", {}, strict) == 0.0);
    REQUIRE(eval_num("fmod(-7.5, 0)", {}, strict) == 0.0);
    REQUIRE(eval_num("7.5 % 0", {}, strict) == 0.0);
    REQUIRE(eval_num("fmod(7.5, 2.0)") == Approx(1.5).epsilon(1e-12));

    REQUIRE(eval_num("abs(-42.5)") == Approx(42.5));
    REQUIRE(eval_num("sign(-9)") == -1.0);
    REQUIRE(eval_num("sign(0)") == 0.0);
    REQUIRE(eval_num("sign(9)") == 1.0);
    REQUIRE(eval_num("floor(3.9)") == 3.0);
    REQUIRE(eval_num("ceil(3.1)") == 4.0);
    REQUIRE(eval_num("round(3.14159, 2)") == Approx(3.14));
    REQUIRE(eval_num("trunc(-3.9)") == -3.0);
    REQUIRE(eval_num("frac(3.25)") == Approx(0.25));
    REQUIRE(eval_num("min(5, -2, 9, 1)") == -2.0);
    REQUIRE(eval_num("max(5, -2, 9, 1)") == 9.0);
    REQUIRE(eval_num("clamp(12, 0, 10)") == 10.0);
}

TEST_CASE("T-010 Boolean operators, IF, ternary short-circuiting and NoData", "[t010][bool]") {
    EvalOptions strict;
    strict.nodata_on_domain_error = false;

    // Short-circuit prevents divide-by-zero in untaken branch even under strict mode!
    REQUIRE(eval_num("IF(0, 1/0, 42)", {}, strict) == 42.0);
    REQUIRE(eval_num("IF(1, 99, 1/0)", {}, strict) == 99.0);
    REQUIRE(eval_num("0 ? 1/0 : 7", {}, strict) == 7.0);
    REQUIRE(eval_num("0 && (1/0)", {}, strict) == 0.0);
    REQUIRE(eval_num("1 || (1/0)", {}, strict) == 1.0);
    REQUIRE(eval_num("1 XOR 1") == 0.0);
    REQUIRE(eval_num("1 XOR 0") == 1.0);
    REQUIRE(eval_num("NOT 0") == 1.0);
    REQUIRE(eval_num("5 = 5") == 1.0);
    REQUIRE(eval_num("5 <> 6") == 1.0);
    REQUIRE(eval_num("(1 << 4) + (32 >> 2)") == 24.0);
    REQUIRE(eval_num("(12 & 10) | 1") == 9.0);

    // NoData propagation & inspection
    const std::unordered_map<std::string, ExprValue> nd{{"Z", kNoDataValue}};
    REQUIRE(gs::core::is_nodata(eval_num("Z + 5", nd)));
    REQUIRE(eval_num("isnodata(Z)", nd) == 1.0);
    REQUIRE(eval_num("IF(isnodata(Z), 0, Z * 2)", nd) == 0.0);
}

TEST_CASE("T-010 String builtins and fast pre-bound slot evaluation", "[t010][string]") {
    REQUIRE(eval_num(R"(len("Surfer"))") == 6.0);
    REQUIRE(eval_str(R"(left("Surfer", 3))") == "Sur");
    REQUIRE(eval_str(R"(right("Surfer", 3))") == "fer");
    REQUIRE(eval_str(R"(mid("Surfer", 2, 3))") == "urf");
    REQUIRE(eval_str(R"(lower("AbC"))") == "abc");
    REQUIRE(eval_str(R"(upper("AbC"))") == "ABC");
    REQUIRE(eval_str(R"(trim("  hi  "))") == "hi");
    REQUIRE(eval_num(R"(find("rf", "Surfer"))") == 3.0);
    REQUIRE(eval_num(R"(find("zz", "Surfer"))") == 0.0);
    REQUIRE(eval_str(R"(replace("a-b-c", "-", "/"))") == "a/b/c");
    REQUIRE(eval_str(R"(concat("Z=", str(42)))") == "Z=42");
    REQUIRE(eval_str(R"("Grid" + "_" + "01")") == "Grid_01");
    REQUIRE(eval_num(R"(val("3.5") * 2)") == Approx(7.0));
    REQUIRE(eval_num(R"(strcmp("abc", "abd"))") == -1.0);
    REQUIRE(eval_num(R"(stricmp("ABC", "abc"))") == 0.0);
    REQUIRE(eval_num(R"("alpha" < "beta")") == 1.0);

    // Fast slot-based evaluation (zero map lookup per call)
    auto prog = compile("sin(X) + cos(Y) * Z");
    REQUIRE(prog.has_value());
    const int sx = prog->variable_slot("X");
    const int sy = prog->variable_slot("Y");
    const int sz = prog->variable_slot("Z");
    REQUIRE(sx >= 0);
    REQUIRE(sy >= 0);
    REQUIRE(sz >= 0);

    std::vector<ExprValue> slots(prog->variable_names.size());
    slots[static_cast<std::size_t>(sx)] = 0.5;
    slots[static_cast<std::size_t>(sy)] = 1.0;
    slots[static_cast<std::size_t>(sz)] = 2.0;

    EvalContext ctx;
    ctx.slots = slots;
    auto res = eval(*prog, ctx);
    REQUIRE(res.has_value());
    REQUIRE(res->as_number() == Approx(std::sin(0.5) + std::cos(1.0) * 2.0).epsilon(1e-12));
}
