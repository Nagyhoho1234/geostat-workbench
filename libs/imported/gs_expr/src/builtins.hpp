#pragma once
// =============================================================================
//  gs_expr/builtins.hpp — Appendix A built-in function registry & value type
//  (Task T-010, Spec Appendix A "Mathematical Functions").
// =============================================================================

#include <gs/core/types.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <tuple>
#include <utility>

namespace gs::expr {

// Runtime value carried on the VM stack (double or UTF-8 string).
struct ExprValue {
    std::variant<double, std::string> data{0.0};

    constexpr ExprValue() noexcept = default;
    constexpr ExprValue(double v) noexcept : data(v) {}
    ExprValue(std::string s) : data(std::move(s)) {}
    ExprValue(std::string_view s) : data(std::string(s)) {}

    [[nodiscard]] bool is_number() const noexcept {
        return std::holds_alternative<double>(data);
    }
    [[nodiscard]] bool is_string() const noexcept {
        return std::holds_alternative<std::string>(data);
    }
    [[nodiscard]] double as_number() const noexcept {
        return is_number() ? std::get<double>(data) : 0.0;
    }
    [[nodiscard]] const std::string& as_string() const {
        return std::get<std::string>(data);
    }
    [[nodiscard]] bool is_nodata() const noexcept {
        return is_number() && core::is_nodata(std::get<double>(data));
    }
    [[nodiscard]] bool is_truthy() const noexcept {
        if (is_number()) {
            const double v = std::get<double>(data);
            return !core::is_nodata(v) && std::isfinite(v) && v != 0.0;
        }
        return !std::get<std::string>(data).empty();
    }
};

// Evaluation mode flags shared between VM and built-ins.
struct EvalOptions {
    // When true, domain errors (e.g. sqrt(-1), log(0), division by 0) evaluate
    // to gs::core::kNoDataValue rather than aborting with an Error.
    bool nodata_on_domain_error{true};
    // Deterministic RNG seed used by rand()/randn()/randbetween() when rng_state
    // is not supplied per-call.
    uint64_t rng_seed{0x9E3779B97F4A7C15ULL};
};

// Built-in function descriptor resolved at compile time (zero string lookup
// during per-cell evaluation).
struct BuiltinInfo {
    uint16_t id{0};
    std::string_view name;
    int min_args{0};
    int max_args{0};  // -1 => variadic
    bool is_pure{true};
};

// Look up a canonical lowercase function name. Returns nullptr if unknown.
[[nodiscard]] const BuiltinInfo* find_builtin(std::string_view canonical_name) noexcept;

// Look up a built-in by numeric id (0..builtin_count()-1).
[[nodiscard]] const BuiltinInfo* builtin_by_id(uint16_t id) noexcept;

// Total number of registered built-in functions.
[[nodiscard]] std::size_t builtin_count() noexcept;

// Invoke a registered built-in by id. `rng_state` is updated by random builtins.
[[nodiscard]] core::Result<ExprValue> invoke_builtin(uint16_t id,
                                                     std::span<const ExprValue> args,
                                                     const EvalOptions& opts,
                                                     uint64_t& rng_state);

// Convenience: invoke by name (case-insensitive).
[[nodiscard]] core::Result<ExprValue> invoke_builtin_by_name(std::string_view name,
                                                             std::span<const ExprValue> args,
                                                             const EvalOptions& opts,
                                                             uint64_t& rng_state);

}  // namespace gs::expr
