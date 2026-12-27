#pragma once
// =============================================================================
//  gs_expr/expr_safe_cast.hpp — INTERNAL helpers for double -> integer
//  conversions in the expression engine.
//
//  A plain static_cast<int64_t>(double) is undefined behaviour when the value
//  is NaN, infinite or outside the target range. Every numeric -> integer
//  conversion in gs_expr goes through these helpers instead.
//
//  Conventions:
//    * safe_to_i64 / safe_to_int / safe_to_size are total (never UB): NaN
//      maps to 0, out-of-range values saturate (see each helper for inf).
//    * Callers that must treat NaN / inf as a domain error check
//      is_integral_convertible() first (see vm.cpp / builtins.cpp).
// =============================================================================

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace gs::expr::detail {

// True when `v` is finite (not NaN / inf). Values that are finite but out of
// range are still "convertible": the helpers below saturate them.
[[nodiscard]] inline bool is_integral_convertible(double v) noexcept {
    return std::isfinite(v);
}

// Truncates toward zero; NaN/inf -> 0; saturates at the int64_t limits.
[[nodiscard]] inline std::int64_t safe_to_i64(double v) noexcept {
    if (!std::isfinite(v)) return 0;
    const double t = std::trunc(v);
    if (t < -9223372036854775808.0) return std::numeric_limits<std::int64_t>::min();
    if (t >= 9223372036854775808.0) return std::numeric_limits<std::int64_t>::max();
    return static_cast<std::int64_t>(t);
}

// Truncates toward zero; NaN/inf -> 0; saturates at the int limits.
[[nodiscard]] inline int safe_to_int(double v) noexcept {
    if (!std::isfinite(v)) return 0;
    const double t = std::trunc(v);
    if (t <= static_cast<double>(std::numeric_limits<int>::min())) return std::numeric_limits<int>::min();
    if (t >= static_cast<double>(std::numeric_limits<int>::max())) return std::numeric_limits<int>::max();
    return static_cast<int>(t);
}

// Truncates toward zero; NaN, inf and values <= 0 -> 0; +inf and values beyond
// SIZE_MAX saturate at SIZE_MAX.
[[nodiscard]] inline std::size_t safe_to_size(double v) noexcept {
    if (std::isnan(v) || !(v > 0.0)) return 0;
    constexpr double kLimit =
        static_cast<double>(std::numeric_limits<std::size_t>::max() / 2 + 1) * 2.0; // 2^N exactly
    if (v >= kLimit) return std::numeric_limits<std::size_t>::max();
    return static_cast<std::size_t>(std::trunc(v));
}

// Two's-complement left shift without signed-overflow UB.
[[nodiscard]] inline std::int64_t shl_i64(std::int64_t a, std::int64_t s) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) << static_cast<unsigned>(s));
}

} // namespace gs::expr::detail
