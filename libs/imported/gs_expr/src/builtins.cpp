// =============================================================================
//  gs_expr/builtins.cpp — Appendix A built-in function implementations
//  (Task T-010: Trig, Hyperbolic, Bessel j0..yn/i/k, Exp/Log, Misc, String).
// =============================================================================

#include "builtins.hpp"
#include "ast.hpp"
#include "expr_safe_cast.hpp"
#include "special_math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <unordered_map>
#include <cstddef>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include "gs/core/charconv.hpp"

namespace gs::expr {

using core::ErrorCode;
using core::Result;
using core::kNoDataValue;

namespace {

constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kE = std::numbers::e_v<double>;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

// SplitMix64 deterministic PRNG for rand/randn/randbetween.
[[nodiscard]] uint64_t splitmix64(uint64_t& state) noexcept {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

[[nodiscard]] double rand_uniform01(uint64_t& state) noexcept {
    return static_cast<double>(splitmix64(state) >> 11) * (1.0 / 9007199254740992.0);
}

[[nodiscard]] double rand_normal(uint64_t& state) noexcept {
    double u1 = rand_uniform01(state);
    if (u1 < 1e-300) u1 = 1e-300;
    const double u2 = rand_uniform01(state);
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2);
}

[[nodiscard]] Result<ExprValue> domain_or_nodata(const EvalOptions& opts,
                                                 std::string msg) {
    if (opts.nodata_on_domain_error) return ExprValue(kNoDataValue);
    return core::make_error(ErrorCode::InvalidArgument, std::move(msg));
}

[[nodiscard]] Result<ExprValue> finish_double(double v, const EvalOptions& opts,
                                              const char* fn) {
    if (std::isnan(v) || std::isinf(v)) {
        return domain_or_nodata(opts, std::string(fn) + ": domain or overflow error");
    }
    return ExprValue(v);
}

[[nodiscard]] bool any_nodata(std::span<const ExprValue> args) noexcept {
    for (const auto& a : args) {
        if (a.is_nodata()) return true;
    }
    return false;
}

[[nodiscard]] Result<double> require_num(const ExprValue& v, const char* fn) {
    if (!v.is_number()) {
        return core::make_error(ErrorCode::InvalidArgument,
                                std::string(fn) + ": expected numeric argument");
    }
    return v.as_number();
}

[[nodiscard]] Result<std::string> coerce_str(const ExprValue& v) {
    if (v.is_string()) return v.as_string();
    const double d = v.as_number();
    if (core::is_nodata(d)) return std::string{};
    char buf[64];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), d);
    if (ec == std::errc{}) return std::string(buf, ptr);
    return std::to_string(d);
}

[[nodiscard]] std::string to_lower_str(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

[[nodiscard]] std::string to_upper_str(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

[[nodiscard]] std::string ltrim_str(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return std::string(s.substr(i));
}

[[nodiscard]] std::string rtrim_str(std::string_view s) {
    std::size_t n = s.size();
    while (n > 0 && std::isspace(static_cast<unsigned char>(s[n - 1]))) --n;
    return std::string(s.substr(0, n));
}

[[nodiscard]] double eval_bessel_j(int n, double x) noexcept {
    if (n < 0) {
        // -static_cast<double>(n): negating as double avoids INT_MIN overflow.
        const double v = special::cyl_bessel_j(-static_cast<double>(n), x);
        return (n & 1) ? -v : v;
    }
    return special::cyl_bessel_j(static_cast<double>(n), x);
}

[[nodiscard]] double eval_bessel_y(int n, double x) noexcept {
    if (x <= 0.0) return std::numeric_limits<double>::quiet_NaN();
    if (n < 0) {
        const double v = special::cyl_neumann(-static_cast<double>(n), x);
        return (n & 1) ? -v : v;
    }
    return special::cyl_neumann(static_cast<double>(n), x);
}

// Built-in ID enum (indices into kBuiltins).
enum BuiltinId : uint16_t {
    // Trig & Hyperbolic
    B_SIN = 0, B_COS, B_TAN, B_ASIN, B_ACOS, B_ATAN, B_ATAN2,
    B_SINH, B_COSH, B_TANH, B_ASINH, B_ACOSH, B_ATANH,
    B_SEC, B_CSC, B_COT, B_ASEC, B_ACSC, B_ACOT,
    B_SECH, B_CSCH, B_COTH,
    B_D2R, B_RAD, B_RADIANS, B_R2D, B_DEG, B_DEGREES, B_HYPOT,
    // Bessel
    B_J0, B_J1, B_JN, B_Y0, B_Y1, B_YN,
    B_BESSELJ, B_BESSELY, B_BESSELI, B_BESSELK,
    // Exp / Log / Power / Special
    B_EXP, B_EXP2, B_EXPM1, B_LN, B_LOG, B_LOG10, B_LOG2, B_LOG1P,
    B_POW, B_SQRT, B_CBRT, B_ERF, B_ERFC, B_GAMMA, B_TGAMMA, B_LGAMMA, B_BETA,
    // Misc / Rounding / Clamping / Comparison
    B_ABS, B_FABS, B_SIGN, B_SGN, B_FLOOR, B_CEIL, B_ROUND, B_TRUNC, B_INT,
    B_FRAC, B_FMOD, B_MOD, B_MIN, B_MAX, B_CLAMP, B_STEP, B_SMOOTHSTEP,
    // Constants / NoData / Random
    B_PI, B_E, B_NODATA, B_ISNODATA, B_ISNAN, B_RAND, B_RANDU, B_RANDN, B_RANDNORM, B_RANDBETWEEN,
    // String
    B_LEN, B_LEFT, B_RIGHT, B_MID, B_LOWER, B_LCASE, B_UPPER, B_UCASE,
    B_TRIM, B_LTRIM, B_RTRIM, B_FIND, B_REPLACE, B_CONCAT,
    B_STR, B_TOSTR, B_VAL, B_TONUM, B_CHR, B_ASC, B_STRCMP, B_STRICMP,
    B_COUNT
};

constexpr std::array<BuiltinInfo, B_COUNT> kBuiltins = {{
    {B_SIN, "sin", 1, 1, true},
    {B_COS, "cos", 1, 1, true},
    {B_TAN, "tan", 1, 1, true},
    {B_ASIN, "asin", 1, 1, true},
    {B_ACOS, "acos", 1, 1, true},
    {B_ATAN, "atan", 1, 1, true},
    {B_ATAN2, "atan2", 2, 2, true},
    {B_SINH, "sinh", 1, 1, true},
    {B_COSH, "cosh", 1, 1, true},
    {B_TANH, "tanh", 1, 1, true},
    {B_ASINH, "asinh", 1, 1, true},
    {B_ACOSH, "acosh", 1, 1, true},
    {B_ATANH, "atanh", 1, 1, true},
    {B_SEC, "sec", 1, 1, true},
    {B_CSC, "csc", 1, 1, true},
    {B_COT, "cot", 1, 1, true},
    {B_ASEC, "asec", 1, 1, true},
    {B_ACSC, "acsc", 1, 1, true},
    {B_ACOT, "acot", 1, 1, true},
    {B_SECH, "sech", 1, 1, true},
    {B_CSCH, "csch", 1, 1, true},
    {B_COTH, "coth", 1, 1, true},
    {B_D2R, "d2r", 1, 1, true},
    {B_RAD, "rad", 1, 1, true},
    {B_RADIANS, "radians", 1, 1, true},
    {B_R2D, "r2d", 1, 1, true},
    {B_DEG, "deg", 1, 1, true},
    {B_DEGREES, "degrees", 1, 1, true},
    {B_HYPOT, "hypot", 2, 2, true},

    {B_J0, "j0", 1, 1, true},
    {B_J1, "j1", 1, 1, true},
    {B_JN, "jn", 2, 2, true},
    {B_Y0, "y0", 1, 1, true},
    {B_Y1, "y1", 1, 1, true},
    {B_YN, "yn", 2, 2, true},
    {B_BESSELJ, "besselj", 2, 2, true},
    {B_BESSELY, "bessely", 2, 2, true},
    {B_BESSELI, "besseli", 2, 2, true},
    {B_BESSELK, "besselk", 2, 2, true},

    {B_EXP, "exp", 1, 1, true},
    {B_EXP2, "exp2", 1, 1, true},
    {B_EXPM1, "expm1", 1, 1, true},
    {B_LN, "ln", 1, 1, true},
    {B_LOG, "log", 1, 1, true},
    {B_LOG10, "log10", 1, 1, true},
    {B_LOG2, "log2", 1, 1, true},
    {B_LOG1P, "log1p", 1, 1, true},
    {B_POW, "pow", 2, 2, true},
    {B_SQRT, "sqrt", 1, 1, true},
    {B_CBRT, "cbrt", 1, 1, true},
    {B_ERF, "erf", 1, 1, true},
    {B_ERFC, "erfc", 1, 1, true},
    {B_GAMMA, "gamma", 1, 1, true},
    {B_TGAMMA, "tgamma", 1, 1, true},
    {B_LGAMMA, "lgamma", 1, 1, true},
    {B_BETA, "beta", 2, 2, true},

    {B_ABS, "abs", 1, 1, true},
    {B_FABS, "fabs", 1, 1, true},
    {B_SIGN, "sign", 1, 1, true},
    {B_SGN, "sgn", 1, 1, true},
    {B_FLOOR, "floor", 1, 1, true},
    {B_CEIL, "ceil", 1, 1, true},
    {B_ROUND, "round", 1, 2, true},
    {B_TRUNC, "trunc", 1, 1, true},
    {B_INT, "int", 1, 1, true},
    {B_FRAC, "frac", 1, 1, true},
    {B_FMOD, "fmod", 2, 2, true},
    {B_MOD, "mod", 2, 2, true},
    {B_MIN, "min", 2, -1, true},
    {B_MAX, "max", 2, -1, true},
    {B_CLAMP, "clamp", 3, 3, true},
    {B_STEP, "step", 2, 2, true},
    {B_SMOOTHSTEP, "smoothstep", 3, 3, true},

    {B_PI, "pi", 0, 0, true},
    {B_E, "e", 0, 0, true},
    {B_NODATA, "nodata", 0, 0, true},
    {B_ISNODATA, "isnodata", 1, 1, true},
    {B_ISNAN, "isnan", 1, 1, true},
    {B_RAND, "rand", 0, 0, false},
    {B_RANDU, "randu", 0, 0, false},
    {B_RANDN, "randn", 0, 0, false},
    {B_RANDNORM, "randnorm", 0, 0, false},
    {B_RANDBETWEEN, "randbetween", 2, 2, false},

    {B_LEN, "len", 1, 1, true},
    {B_LEFT, "left", 2, 2, true},
    {B_RIGHT, "right", 2, 2, true},
    {B_MID, "mid", 2, 3, true},
    {B_LOWER, "lower", 1, 1, true},
    {B_LCASE, "lcase", 1, 1, true},
    {B_UPPER, "upper", 1, 1, true},
    {B_UCASE, "ucase", 1, 1, true},
    {B_TRIM, "trim", 1, 1, true},
    {B_LTRIM, "ltrim", 1, 1, true},
    {B_RTRIM, "rtrim", 1, 1, true},
    {B_FIND, "find", 2, 3, true},
    {B_REPLACE, "replace", 3, 3, true},
    {B_CONCAT, "concat", 1, -1, true},
    {B_STR, "str", 1, 1, true},
    {B_TOSTR, "tostr", 1, 1, true},
    {B_VAL, "val", 1, 1, true},
    {B_TONUM, "tonum", 1, 1, true},
    {B_CHR, "chr", 1, 1, true},
    {B_ASC, "asc", 1, 1, true},
    {B_STRCMP, "strcmp", 2, 2, true},
    {B_STRICMP, "stricmp", 2, 2, true},
}};

const std::unordered_map<std::string_view, uint16_t>& name_table() {
    static const std::unordered_map<std::string_view, uint16_t> kMap = [] {
        std::unordered_map<std::string_view, uint16_t> m;
        m.reserve(kBuiltins.size() * 2);
        for (const auto& info : kBuiltins) {
            m.emplace(info.name, info.id);
        }
        return m;
    }();
    return kMap;
}

}  // namespace

const BuiltinInfo* find_builtin(std::string_view canonical_name) noexcept {
    const auto& m = name_table();
    const auto it = m.find(canonical_name);
    if (it == m.end()) return nullptr;
    return &kBuiltins[it->second];
}

const BuiltinInfo* builtin_by_id(uint16_t id) noexcept {
    if (id >= kBuiltins.size()) return nullptr;
    return &kBuiltins[id];
}

std::size_t builtin_count() noexcept {
    return kBuiltins.size();
}

Result<ExprValue> invoke_builtin(uint16_t id,
                                 std::span<const ExprValue> args,
                                 const EvalOptions& opts,
                                 uint64_t& rng_state) {
    if (id >= kBuiltins.size()) {
        return core::make_error(ErrorCode::InvalidArgument, "unknown builtin id");
    }
    const BuiltinInfo& info = kBuiltins[id];
    const int argc = static_cast<int>(args.size());
    if (argc < info.min_args || (info.max_args >= 0 && argc > info.max_args)) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "wrong argument count for " + std::string(info.name));
    }

    // Special functions that inspect NoData directly without propagating it.
    if (id == B_ISNODATA || id == B_ISNAN) {
        if (!args[0].is_number()) return ExprValue(0.0);
        const double v = args[0].as_number();
        return ExprValue((core::is_nodata(v) || std::isnan(v)) ? 1.0 : 0.0);
    }
    if (id == B_NODATA) return ExprValue(kNoDataValue);
    if (id == B_PI) return ExprValue(kPi);
    if (id == B_E) return ExprValue(kE);
    if (id == B_RAND || id == B_RANDU) return ExprValue(rand_uniform01(rng_state));
    if (id == B_RANDN || id == B_RANDNORM) return ExprValue(rand_normal(rng_state));

    // String functions (do not blindly convert to numeric).
    if (id >= B_LEN) {
        switch (id) {
            case B_LEN: {
                auto s = coerce_str(args[0]);
                if (!s) return s.error();
                return ExprValue(static_cast<double>(s->size()));
            }
            case B_LEFT: {
                auto s = coerce_str(args[0]);
                auto n = require_num(args[1], "left");
                if (!s) return s.error();
                if (!n) return n.error();
                if (std::isnan(*n)) return domain_or_nodata(opts, "left: NaN count");
                const std::size_t k = detail::safe_to_size(std::floor(*n));
                return ExprValue(s->substr(0, std::min(k, s->size())));
            }
            case B_RIGHT: {
                auto s = coerce_str(args[0]);
                auto n = require_num(args[1], "right");
                if (!s) return s.error();
                if (!n) return n.error();
                if (std::isnan(*n)) return domain_or_nodata(opts, "right: NaN count");
                const std::size_t k = detail::safe_to_size(std::floor(*n));
                const std::size_t start = k >= s->size() ? 0u : s->size() - k;
                return ExprValue(s->substr(start));
            }
            case B_MID: {
                auto s = coerce_str(args[0]);
                auto pos = require_num(args[1], "mid");
                if (!s) return s.error();
                if (!pos) return pos.error();
                if (std::isnan(*pos)) return domain_or_nodata(opts, "mid: NaN position");
                const int64_t p1 = detail::safe_to_i64(std::floor(*pos));
                const std::size_t start = p1 <= 1 ? 0u : static_cast<std::size_t>(p1 - 1);
                if (start >= s->size()) return ExprValue(std::string{});
                if (args.size() == 2) return ExprValue(s->substr(start));
                auto cnt = require_num(args[2], "mid");
                if (!cnt) return cnt.error();
                if (std::isnan(*cnt)) return domain_or_nodata(opts, "mid: NaN count");
                const std::size_t k = detail::safe_to_size(std::floor(*cnt));
                return ExprValue(s->substr(start, k));
            }
            case B_LOWER:
            case B_LCASE: {
                auto s = coerce_str(args[0]);
                if (!s) return s.error();
                return ExprValue(to_lower_str(std::move(*s)));
            }
            case B_UPPER:
            case B_UCASE: {
                auto s = coerce_str(args[0]);
                if (!s) return s.error();
                return ExprValue(to_upper_str(std::move(*s)));
            }
            case B_TRIM: {
                auto s = coerce_str(args[0]);
                if (!s) return s.error();
                return ExprValue(rtrim_str(ltrim_str(*s)));
            }
            case B_LTRIM: {
                auto s = coerce_str(args[0]);
                if (!s) return s.error();
                return ExprValue(ltrim_str(*s));
            }
            case B_RTRIM: {
                auto s = coerce_str(args[0]);
                if (!s) return s.error();
                return ExprValue(rtrim_str(*s));
            }
            case B_FIND: {
                auto needle = coerce_str(args[0]);
                auto hay = coerce_str(args[1]);
                if (!needle) return needle.error();
                if (!hay) return hay.error();
                std::size_t start = 0;
                if (args.size() == 3) {
                    auto p = require_num(args[2], "find");
                    if (!p) return p.error();
                    if (std::isnan(*p)) return domain_or_nodata(opts, "find: NaN position");
                    const int64_t p1 = detail::safe_to_i64(std::floor(*p));
                    start = p1 <= 1 ? 0u : static_cast<std::size_t>(p1 - 1);
                }
                if (start > hay->size()) return ExprValue(0.0);
                const std::size_t found = hay->find(*needle, start);
                return ExprValue(found == std::string::npos ? 0.0 : static_cast<double>(found + 1));
            }
            case B_REPLACE: {
                auto src = coerce_str(args[0]);
                auto from = coerce_str(args[1]);
                auto to = coerce_str(args[2]);
                if (!src) return src.error();
                if (!from) return from.error();
                if (!to) return to.error();
                if (from->empty()) return ExprValue(*src);
                std::string out;
                std::size_t pos = 0;
                while (true) {
                    const std::size_t hit = src->find(*from, pos);
                    if (hit == std::string::npos) {
                        out.append(*src, pos, std::string::npos);
                        break;
                    }
                    out.append(*src, pos, hit - pos);
                    out.append(*to);
                    pos = hit + from->size();
                }
                return ExprValue(std::move(out));
            }
            case B_CONCAT: {
                std::string out;
                for (const auto& a : args) {
                    auto s = coerce_str(a);
                    if (!s) return s.error();
                    out.append(*s);
                }
                return ExprValue(std::move(out));
            }
            case B_STR:
            case B_TOSTR: {
                auto s = coerce_str(args[0]);
                if (!s) return s.error();
                return ExprValue(std::move(*s));
            }
            case B_VAL:
            case B_TONUM: {
                if (args[0].is_number()) return args[0];
                const std::string trimmed = rtrim_str(ltrim_str(args[0].as_string()));
                if (trimmed.empty()) return domain_or_nodata(opts, "val: empty string");
                double v = 0.0;
                auto [ptr, ec] = gs::core::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), v);
                if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size()) {
                    return domain_or_nodata(opts, "val: non-numeric string");
                }
                return ExprValue(v);
            }
            case B_CHR: {
                auto n = require_num(args[0], "chr");
                if (!n) return n.error();
                if (!std::isfinite(*n)) return domain_or_nodata(opts, "chr: out of range");
                const int code = detail::safe_to_int(std::floor(*n));
                if (code < 0 || code > 255) return domain_or_nodata(opts, "chr: out of range");
                return ExprValue(std::string(1, static_cast<char>(code)));
            }
            case B_ASC: {
                auto s = coerce_str(args[0]);
                if (!s) return s.error();
                if (s->empty()) return ExprValue(0.0);
                return ExprValue(static_cast<double>(static_cast<unsigned char>((*s)[0])));
            }
            case B_STRCMP: {
                auto a = coerce_str(args[0]);
                auto b = coerce_str(args[1]);
                if (!a) return a.error();
                if (!b) return b.error();
                const int cmp = a->compare(*b);
                return ExprValue(cmp < 0 ? -1.0 : (cmp > 0 ? 1.0 : 0.0));
            }
            case B_STRICMP: {
                auto a = coerce_str(args[0]);
                auto b = coerce_str(args[1]);
                if (!a) return a.error();
                if (!b) return b.error();
                const int cmp = to_lower_str(std::move(*a)).compare(to_lower_str(std::move(*b)));
                return ExprValue(cmp < 0 ? -1.0 : (cmp > 0 ? 1.0 : 0.0));
            }
            default:
                break;
        }
    }

    // All remaining functions are numeric and propagate NoData.
    if (any_nodata(args)) return ExprValue(kNoDataValue);

    // Variadic min / max
    if (id == B_MIN || id == B_MAX) {
        auto first = require_num(args[0], info.name.data());
        if (!first) return first.error();
        double acc = *first;
        for (std::size_t i = 1; i < args.size(); ++i) {
            auto v = require_num(args[i], info.name.data());
            if (!v) return v.error();
            acc = (id == B_MIN) ? std::min(acc, *v) : std::max(acc, *v);
        }
        return ExprValue(acc);
    }

    auto a0 = require_num(args[0], info.name.data());
    if (!a0) return a0.error();
    const double x = *a0;

    if (args.size() == 1) {
        switch (id) {
            case B_SIN:   return finish_double(std::sin(x), opts, "sin");
            case B_COS:   return finish_double(std::cos(x), opts, "cos");
            case B_TAN:   return finish_double(std::tan(x), opts, "tan");
            case B_ASIN:  return finish_double(std::asin(x), opts, "asin");
            case B_ACOS:  return finish_double(std::acos(x), opts, "acos");
            case B_ATAN:  return finish_double(std::atan(x), opts, "atan");
            case B_SINH:  return finish_double(std::sinh(x), opts, "sinh");
            case B_COSH:  return finish_double(std::cosh(x), opts, "cosh");
            case B_TANH:  return finish_double(std::tanh(x), opts, "tanh");
            case B_ASINH: return finish_double(std::asinh(x), opts, "asinh");
            case B_ACOSH: return finish_double(std::acosh(x), opts, "acosh");
            case B_ATANH: return finish_double(std::atanh(x), opts, "atanh");
            case B_SEC: {
                const double c = std::cos(x);
                if (c == 0.0) return domain_or_nodata(opts, "sec: division by zero");
                return finish_double(1.0 / c, opts, "sec");
            }
            case B_CSC: {
                const double s = std::sin(x);
                if (s == 0.0) return domain_or_nodata(opts, "csc: division by zero");
                return finish_double(1.0 / s, opts, "csc");
            }
            case B_COT: {
                const double t = std::tan(x);
                if (t == 0.0) return domain_or_nodata(opts, "cot: division by zero");
                return finish_double(1.0 / t, opts, "cot");
            }
            case B_ASEC:
                if (std::abs(x) < 1.0) return domain_or_nodata(opts, "asec: |x| < 1");
                return finish_double(std::acos(1.0 / x), opts, "asec");
            case B_ACSC:
                if (std::abs(x) < 1.0) return domain_or_nodata(opts, "acsc: |x| < 1");
                return finish_double(std::asin(1.0 / x), opts, "acsc");
            case B_ACOT:
                return finish_double(kPi * 0.5 - std::atan(x), opts, "acot");
            case B_SECH: return finish_double(1.0 / std::cosh(x), opts, "sech");
            case B_CSCH:
                if (x == 0.0) return domain_or_nodata(opts, "csch: x == 0");
                return finish_double(1.0 / std::sinh(x), opts, "csch");
            case B_COTH:
                if (x == 0.0) return domain_or_nodata(opts, "coth: x == 0");
                return finish_double(std::cosh(x) / std::sinh(x), opts, "coth");
            case B_D2R:
            case B_RAD:
            case B_RADIANS: return ExprValue(x * kDegToRad);
            case B_R2D:
            case B_DEG:
            case B_DEGREES: return ExprValue(x * kRadToDeg);

            case B_J0: return finish_double(special::cyl_bessel_j(0.0, x), opts, "j0");
            case B_J1: return finish_double(special::cyl_bessel_j(1.0, x), opts, "j1");
            case B_Y0:
                if (x <= 0.0) return domain_or_nodata(opts, "y0: x <= 0");
                return finish_double(special::cyl_neumann(0.0, x), opts, "y0");
            case B_Y1:
                if (x <= 0.0) return domain_or_nodata(opts, "y1: x <= 0");
                return finish_double(special::cyl_neumann(1.0, x), opts, "y1");

            case B_EXP:   return finish_double(std::exp(x), opts, "exp");
            case B_EXP2:  return finish_double(std::exp2(x), opts, "exp2");
            case B_EXPM1: return finish_double(std::expm1(x), opts, "expm1");
            case B_LN:
            case B_LOG:
                if (x <= 0.0) return domain_or_nodata(opts, "log: x <= 0");
                return finish_double(std::log(x), opts, "log");
            case B_LOG10:
                if (x <= 0.0) return domain_or_nodata(opts, "log10: x <= 0");
                return finish_double(std::log10(x), opts, "log10");
            case B_LOG2:
                if (x <= 0.0) return domain_or_nodata(opts, "log2: x <= 0");
                return finish_double(std::log2(x), opts, "log2");
            case B_LOG1P:
                if (x <= -1.0) return domain_or_nodata(opts, "log1p: x <= -1");
                return finish_double(std::log1p(x), opts, "log1p");
            case B_SQRT:
                if (x < 0.0) return domain_or_nodata(opts, "sqrt: x < 0");
                return finish_double(std::sqrt(x), opts, "sqrt");
            case B_CBRT:   return finish_double(std::cbrt(x), opts, "cbrt");
            case B_ERF:    return finish_double(std::erf(x), opts, "erf");
            case B_ERFC:   return finish_double(std::erfc(x), opts, "erfc");
            case B_GAMMA:
            case B_TGAMMA: return finish_double(std::tgamma(x), opts, "gamma");
            case B_LGAMMA: return finish_double(std::lgamma(x), opts, "lgamma");

            case B_ABS:
            case B_FABS:  return ExprValue(std::fabs(x));
            case B_SIGN:
            case B_SGN:   return ExprValue(x > 0.0 ? 1.0 : (x < 0.0 ? -1.0 : 0.0));
            case B_FLOOR: return ExprValue(std::floor(x));
            case B_CEIL:  return ExprValue(std::ceil(x));
            case B_ROUND: return ExprValue(std::round(x));
            case B_TRUNC:
            case B_INT:   return ExprValue(std::trunc(x));
            case B_FRAC:  return ExprValue(x - std::trunc(x));
            default: break;
        }
    }

    auto a1 = require_num(args[1], info.name.data());
    if (!a1) return a1.error();
    const double y = *a1;

    if (args.size() == 2) {
        switch (id) {
            case B_ATAN2: return finish_double(std::atan2(x, y), opts, "atan2");
            case B_HYPOT: return finish_double(std::hypot(x, y), opts, "hypot");
            case B_JN: {
                if (!std::isfinite(x)) return domain_or_nodata(opts, "jn: non-finite order");
                const int n = detail::safe_to_int(x);
                return finish_double(eval_bessel_j(n, y), opts, "jn");
            }
            case B_YN: {
                if (!std::isfinite(x)) return domain_or_nodata(opts, "yn: non-finite order");
                const int n = detail::safe_to_int(x);
                return finish_double(eval_bessel_y(n, y), opts, "yn");
            }
            case B_BESSELJ:
                if (x >= 0.0 && std::floor(x) != x && y < 0.0) {
                    return domain_or_nodata(opts, "besselj: negative arg for fractional order");
                }
                if (!std::isfinite(x)) return domain_or_nodata(opts, "besselj: non-finite order");
                if (std::floor(x) == x) {
                    return finish_double(eval_bessel_j(detail::safe_to_int(x), y), opts, "besselj");
                }
                return finish_double(special::cyl_bessel_j(x, y), opts, "besselj");
            case B_BESSELY:
                if (y <= 0.0) return domain_or_nodata(opts, "bessely: x <= 0");
                if (std::floor(x) == x) {
                    if (!std::isfinite(x)) return domain_or_nodata(opts, "bessely: non-finite order");
                    return finish_double(eval_bessel_y(detail::safe_to_int(x), y), opts, "bessely");
                }
                return finish_double(special::cyl_neumann(x, y), opts, "bessely");
            case B_BESSELI:
                if (x < 0.0 && std::floor(x) != x) {
                    return domain_or_nodata(opts, "besseli: negative non-integer order");
                }
                return finish_double(special::cyl_bessel_i(std::abs(x), y), opts, "besseli");
            case B_BESSELK:
                if (y <= 0.0) return domain_or_nodata(opts, "besselk: x <= 0");
                return finish_double(special::cyl_bessel_k(std::abs(x), y), opts, "besselk");
            case B_POW:  return finish_double(std::pow(x, y), opts, "pow");
            case B_BETA: return finish_double(special::beta(x, y), opts, "beta");
            case B_ROUND: {
                const double scale = std::pow(10.0, std::trunc(y));
                if (!std::isfinite(scale) || scale == 0.0) return ExprValue(x);
                return finish_double(std::round(x * scale) / scale, opts, "round");
            }
            case B_FMOD:
            case B_MOD:
                // Appendix A explicit contract: fmod(x, 0) == 0.
                if (y == 0.0) return ExprValue(0.0);
                return finish_double(std::fmod(x, y), opts, "fmod");
            case B_STEP:
                return ExprValue(y < x ? 0.0 : 1.0);
            case B_RANDBETWEEN: {
                const double lo = std::min(x, y);
                const double hi = std::max(x, y);
                return ExprValue(lo + (hi - lo) * rand_uniform01(rng_state));
            }
            default: break;
        }
    }

    auto a2 = require_num(args[2], info.name.data());
    if (!a2) return a2.error();
    const double z = *a2;

    if (id == B_CLAMP) {
        if (y > z) return domain_or_nodata(opts, "clamp: lo > hi");
        return ExprValue(std::clamp(x, y, z));
    }
    if (id == B_SMOOTHSTEP) {
        if (x == y) return ExprValue(z < x ? 0.0 : 1.0);
        const double t = std::clamp((z - x) / (y - x), 0.0, 1.0);
        return ExprValue(t * t * (3.0 - 2.0 * t));
    }

    return core::make_error(ErrorCode::InvalidArgument, "unhandled builtin");
}

Result<ExprValue> invoke_builtin_by_name(std::string_view name,
                                         std::span<const ExprValue> args,
                                         const EvalOptions& opts,
                                         uint64_t& rng_state) {
    const std::string canon = canonical_function_name(name);
    const BuiltinInfo* info = find_builtin(canon);
    if (!info) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "unknown function: " + std::string(name));
    }
    return invoke_builtin(info->id, args, opts, rng_state);
}

}  // namespace gs::expr
