#pragma once
// =============================================================================
//  gs_core/types.hpp — fundamental constants, Error, Result and geometry value
//  types (Doc 02 §2.1). ZERO heavy dependencies; C++20 standard library only.
//
//  NOTE: Doc 02 writes `using Result<T> = std::expected<T, Error>`. The project
//  standard is C++20, where std::expected (<expected>) is not available
//  (libstdc++ gates it behind C++23). gs::core therefore ships a small
//  standards-conforming Expected<T, E> and Result<T> aliases it, preserving the
//  exact contract surface: has_value(), operator bool, *, ->, value(),
//  value_or(), error(), error_or(), and construction from a value or from
//  make_unexpected()/unexpected{}.
// =============================================================================

#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <tuple>

namespace gs::core {

// --- Fundamental constants ---------------------------------------------------
// Surfer-compatible blank value (1.70141e+038). Kept on the grid node as the
// sentinel for "no data".
inline constexpr double kNoDataValue = 1.70141e+038;
inline constexpr uint64_t kLargeGridQuickStatsThreshold = 40'000'000ULL;
inline constexpr uint64_t kMaxWorksheetRows = 1'000'000'000ULL;
inline constexpr uint64_t kMaxWorksheetCols = 1'000'000'000ULL;

[[nodiscard]] inline bool is_nodata(double v) noexcept {
    return v == kNoDataValue || std::isnan(v);
}

// --- Error model -------------------------------------------------------------
enum class ErrorCode : uint32_t {
    Ok = 0, Cancelled, InvalidArgument, OutOfMemory, FileNotFound,
    UnsupportedFormat, ParseError, CrsMismatch, SingularMatrix,
    ConvergenceFailed, AllNoDataGrid, LayerIncompatible, GpuResourceLimit, NetworkError
};

[[nodiscard]] constexpr std::string_view error_code_name(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::Ok:                 return "Ok";
        case ErrorCode::Cancelled:          return "Cancelled";
        case ErrorCode::InvalidArgument:    return "InvalidArgument";
        case ErrorCode::OutOfMemory:        return "OutOfMemory";
        case ErrorCode::FileNotFound:       return "FileNotFound";
        case ErrorCode::UnsupportedFormat:  return "UnsupportedFormat";
        case ErrorCode::ParseError:         return "ParseError";
        case ErrorCode::CrsMismatch:        return "CrsMismatch";
        case ErrorCode::SingularMatrix:     return "SingularMatrix";
        case ErrorCode::ConvergenceFailed:  return "ConvergenceFailed";
        case ErrorCode::AllNoDataGrid:      return "AllNoDataGrid";
        case ErrorCode::LayerIncompatible:  return "LayerIncompatible";
        case ErrorCode::GpuResourceLimit:   return "GpuResourceLimit";
        case ErrorCode::NetworkError:       return "NetworkError";
    }
    return "Unknown";
}

struct Error {
    ErrorCode code{ErrorCode::Ok};
    std::string message;
    std::string detail;

    [[nodiscard]] bool ok() const noexcept { return code == ErrorCode::Ok; }
};

[[nodiscard]] inline Error make_error(ErrorCode code, std::string message, std::string detail = {}) {
    return Error{code, std::move(message), std::move(detail)};
}

// --- C++20 Expected<T, E> ----------------------------------------------------
// E must be a non-void type (Error in this code base).
template <typename E>
struct Unexpected {
    E value;
};

template <typename E>
[[nodiscard]] inline Unexpected<std::decay_t<E>> unexpected(E&& e) {
    return Unexpected<std::decay_t<E>>{std::forward<E>(e)};
}

template <typename T, typename E>
class Expected {
public:
    using value_type = T;
    using error_type = E;

    Expected() requires std::default_initializable<T> : storage_(std::in_place_index<0>) {}
    Expected(const T& v) : storage_(std::in_place_index<0>, v) {}
    Expected(T&& v) noexcept(std::is_nothrow_move_constructible_v<T>)
        : storage_(std::in_place_index<0>, std::move(v)) {}

    Expected(const Unexpected<E>& u) : storage_(std::in_place_index<1>, u.value) {}
    Expected(Unexpected<E>&& u) : storage_(std::in_place_index<1>, std::move(u.value)) {}
    Expected(const E& e) : storage_(std::in_place_index<1>, e) {}
    Expected(E&& e) : storage_(std::in_place_index<1>, std::move(e)) {}

    Expected(const Expected&) = default;
    Expected(Expected&&) noexcept = default;
    Expected& operator=(const Expected&) = default;
    Expected& operator=(Expected&&) noexcept = default;
    ~Expected() = default;

    [[nodiscard]] bool has_value() const noexcept { return storage_.index() == 0; }
    explicit operator bool() const noexcept { return has_value(); }

    [[nodiscard]] T& value() & { return std::get<0>(storage_); }
    [[nodiscard]] const T& value() const& { return std::get<0>(storage_); }
    [[nodiscard]] T&& value() && { return std::get<0>(std::move(storage_)); }

    [[nodiscard]] T& operator*() & noexcept { return std::get<0>(storage_); }
    [[nodiscard]] const T& operator*() const& noexcept { return std::get<0>(storage_); }
    [[nodiscard]] T&& operator*() && noexcept { return std::get<0>(std::move(storage_)); }
    [[nodiscard]] T* operator->() noexcept { return &std::get<0>(storage_); }
    [[nodiscard]] const T* operator->() const noexcept { return &std::get<0>(storage_); }

    [[nodiscard]] E& error() & { return std::get<1>(storage_); }
    [[nodiscard]] const E& error() const& { return std::get<1>(storage_); }
    [[nodiscard]] E&& error() && { return std::get<1>(std::move(storage_)); }

    template <typename U>
    [[nodiscard]] T value_or(U&& fallback) const& {
        return has_value() ? value() : static_cast<T>(std::forward<U>(fallback));
    }

    [[nodiscard]] E error_or(E fallback) const& { return has_value() ? std::move(fallback) : error(); }

private:
    std::variant<T, E> storage_;
};

template <typename E>
class Expected<void, E> {
public:
    using value_type = void;
    using error_type = E;

    Expected() noexcept : storage_(std::in_place_index<0>) {}

    Expected(const Unexpected<E>& u) : storage_(std::in_place_index<1>, u.value) {}
    Expected(Unexpected<E>&& u) : storage_(std::in_place_index<1>, std::move(u.value)) {}
    Expected(const E& e) : storage_(std::in_place_index<1>, e) {}
    Expected(E&& e) : storage_(std::in_place_index<1>, std::move(e)) {}

    Expected(const Expected&) = default;
    Expected(Expected&&) noexcept = default;
    Expected& operator=(const Expected&) = default;
    Expected& operator=(Expected&&) noexcept = default;
    ~Expected() = default;

    [[nodiscard]] bool has_value() const noexcept { return storage_.index() == 0; }
    explicit operator bool() const noexcept { return has_value(); }

    void value() const { (void)std::get<0>(storage_); }
    void operator*() const noexcept {}

    [[nodiscard]] E& error() & { return std::get<1>(storage_); }
    [[nodiscard]] const E& error() const& { return std::get<1>(storage_); }
    [[nodiscard]] E&& error() && { return std::get<1>(std::move(storage_)); }

    [[nodiscard]] E error_or(E fallback) const& { return has_value() ? std::move(fallback) : error(); }

private:
    std::variant<std::monostate, E> storage_;
};

template <typename T>
using Result = Expected<T, Error>;

[[nodiscard]] inline Result<void> ok_result() { return {}; }

[[nodiscard]] inline Result<void> make_unexpected(ErrorCode code, std::string message,
                                                  std::string detail = {}) {
    return Result<void>(Unexpected<Error>{make_error(code, std::move(message), std::move(detail))});
}

// --- Geometry value types ----------------------------------------------------
struct Point2D { double x{0.0}, y{0.0}; };
struct Point3D { double x{0.0}, y{0.0}, z{0.0}; };
struct BBox2D  { double xmin{0}, xmax{0}, ymin{0}, ymax{0}; };
struct BBox3D  { double xmin{0}, xmax{0}, ymin{0}, ymax{0}, zmin{0}, zmax{0}; };

struct ColorRGBA {
    uint8_t r{0}, g{0}, b{0}, a{255};
};

} // namespace gs::core
