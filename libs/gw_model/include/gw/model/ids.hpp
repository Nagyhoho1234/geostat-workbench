#pragma once
// =============================================================================
//  gw/model/ids.hpp — contract C1: identity, revisions, typed references
// =============================================================================
//  Every object in a Project (dataset, model, grid, run record, …) has a
//  random 128-bit ObjectId and a Revision that bumps on every committed change.
//  Derived objects store Dependency{id, rev} pairs; when an input's revision
//  moves past the stored one, the derived object is stale (never recomputed
//  automatically — see project.hpp).
//
//  Error model: gs::core::Result / Error / ErrorCode are reused unchanged
//  (gs_core is frozen). Workbench-specific failure reasons are carried as a
//  stable dotted code in Error::detail, e.g. "gw.convert.unsupported_type";
//  see gw::detail_code().
// =============================================================================

#include "gs/core/job.hpp"
#include "gs/core/types.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace gw {

using gs::core::Error;
using gs::core::ErrorCode;
using gs::core::JobContext;
using gs::core::Result;

// ---- ObjectId -----------------------------------------------------------------
struct ObjectId {
    std::array<std::uint8_t, 16> bytes{};  // RFC 4122 version-4 UUID; all zero = null

    [[nodiscard]] static ObjectId generate();                       // random v4
    [[nodiscard]] static std::optional<ObjectId> parse(std::string_view canonical);
    [[nodiscard]] std::string to_string() const;                     // 8-4-4-4-12 lower-case hex
    [[nodiscard]] constexpr bool is_null() const noexcept {
        for (auto b : bytes) if (b != 0) return false;
        return true;
    }
    friend constexpr auto operator<=>(const ObjectId&, const ObjectId&) = default;
};

using Revision = std::uint64_t;  // 0 = never committed; first commit = 1

enum class ObjectKind : std::uint8_t {
    Dataset,
    VariogramModel,
    IndicatorModelSet,
    CoregionalizationModel,
    ExperimentalVariogram,
    VariogramMap,
    GridDef,
    Grid,
    GridStack,
    TransformTable,
    DeclusterResult,
    CrossValidation,
    ReproductionCheck,
    ParameterSet,
    RunRecord,
};
[[nodiscard]] std::string_view object_kind_name(ObjectKind) noexcept;   // "dataset", …
[[nodiscard]] std::optional<ObjectKind> object_kind_from_name(std::string_view) noexcept;

// Typed handle; resolved through Project::get<T>(). The kind is implied by T.
template <class T>
struct Ref {
    ObjectId id;
    friend constexpr auto operator<=>(const Ref&, const Ref&) = default;
};

// What a derived object was built from.
// contracts-v5 (review UI H1): a dependency may name one PART of its input
// instead of the whole object. Parts of a Dataset are "column:<name>",
// "weights:<name>", "roles", "transforms" and "origin_shift" (column_part(),
// weight_part()). A whole-object dependency (part empty) is stale when the
// input's revision differs from `rev`; a part dependency only when that part
// changed after `rev`, was removed, or the input was rolled back below `rev`.
// So declustering, normal score and GSLIB point outputs, which write new
// columns or weight sets into the dataset, no longer stale results built from
// other columns. Objects without parts treat every part dependency as a
// whole-object dependency.
struct Dependency {
    ObjectId id;
    Revision rev = 0;
    std::string part;   // "" = the whole object
    friend bool operator==(const Dependency&, const Dependency&) = default;
};
[[nodiscard]] inline std::string column_part(std::string_view column) { return "column:" + std::string(column); }
[[nodiscard]] inline std::string weight_part(std::string_view weight_set) { return "weights:" + std::string(weight_set); }

// ---- Workbench error codes (carried in Error::detail) ------------------------------
// Error::detail = "<gw_code>" or "<gw_code>: <extra text>". The code is dotted,
// lower-case, stable across versions, and is what tests and callers compare.
//
// Returns the dotted code at the start of Error::detail ("gw.convert.too_many_structures")
// or an empty view when the error carries none.
[[nodiscard]] std::string_view detail_code(const Error&) noexcept;
[[nodiscard]] Error make_gw_error(ErrorCode code, std::string_view gw_code, std::string message);

// Returned by stub implementations and by services asked for an unsupported option.
inline constexpr std::string_view kNotImplemented = "gw.not_implemented";
// make_gw_error(ErrorCode::InvalidArgument, kNotImplemented, "<what> is not implemented").
[[nodiscard]] Error not_implemented(std::string_view what);

// Review L2 (leftovers): the one detail code of a cancelled job, for every engine
// (native, gs.*, vw.*, gslib.*). cancelled_error("<what>") =
// make_gw_error(ErrorCode::Cancelled, kCancelled, "<what> cancelled").
inline constexpr std::string_view kCancelled = "gw.cancelled";
[[nodiscard]] Error cancelled_error(std::string_view what);
// A Cancelled error without a gw.* code (from the imported libraries) gets
// kCancelled; any other error is returned unchanged. Services apply it where
// errors of the imported code cross their boundary.
[[nodiscard]] Error with_cancel_code(Error);
template <class T>
[[nodiscard]] Result<T> with_cancel_code(Result<T> r) {
    if (r) return r;
    return with_cancel_code(Error(r.error()));
}
// Shared failure detail codes of the engines (review L2): a requested column the
// dataset does not have, and request values a service cannot use.
inline constexpr std::string_view kUnknownColumn = "gw.engines.unknown_column";
inline constexpr std::string_view kBadParams = "gw.engines.bad_params";

}  // namespace gw

template <>
struct std::hash<gw::ObjectId> {
    std::size_t operator()(const gw::ObjectId& id) const noexcept {
        std::size_t h = 1469598103934665603ULL;
        for (auto b : id.bytes) { h ^= b; h *= 1099511628211ULL; }
        return h;
    }
};
