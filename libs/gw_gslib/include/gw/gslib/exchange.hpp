#pragma once
// =============================================================================
//  gw/gslib/exchange.hpp — the one export rule for data handed to GSLIB
// =============================================================================
//  Used by the RunOrchestrator (Toolbox, gwb gslib run) and by the gslib.gamv /
//  gslib.varmap engines, so a dataset is written the same way on every path
//  (D-15).
//
//  Missing values (D-01, amends WS8-2). GSLIB programs trim with
//  "v < tmin or v >= tmax" in most places, but gamv (pair loop, indicator
//  coding), ik3d, bivplt, sasim and sisim_gs test "v > tmax", and postsim only
//  tests "v < tmin". The sentinel is therefore kept strictly outside the bound
//  limits, so both comparisons trim it:
//    * point data: NaN is written as kMissingHigh = 1e30, and the binder binds
//      tmin = -kTrimLimit, tmax = kTrimLimit (1e21);
//    * realizations (postsim/gam input): NaN is written as kMissingLow = -1e30,
//      below every tmin (postsim trims only below tmin).
//  Both fit a Fortran REAL (max ~3.4e38). Importers read every value >= 1e21 or
//  < -1e21 as NaN.
// =============================================================================

#include "gw/model/dataset.hpp"
#include "gw/model/geoeas.hpp"

#include <array>
#include <filesystem>
#include <optional>

namespace gw::gslib::exchange {

inline constexpr double kTrimLimit = 1.0e21;     // bound |tmin| and tmax
inline constexpr double kMissingHigh = 1.0e30;   // NaN in exported point data
inline constexpr double kMissingLow = -1.0e30;   // NaN in exported realizations

// Automatic origin shift: per axis, a multiple of 1000 below the minimum when the
// largest |coordinate| exceeds 1e5 (float32 precision of GSLIB). Zero otherwise.
[[nodiscard]] std::array<double, 3> auto_shift(const Dataset&);

// The shift an export uses: 'explicit_shift' if given, else the dataset's own
// origin_shift, else auto_shift().
[[nodiscard]] std::array<double, 3> export_shift(const Dataset&,
                                                 const std::optional<std::array<double, 3>>& explicit_shift = {});

// GeoEAS write options of every point export (NaN -> kMissingHigh).
[[nodiscard]] geoeas::WriteOptions point_write_options();

// The table of a point export with coordinates shifted by 'shift'.
[[nodiscard]] Result<geoeas::Table> point_table(const Dataset&, const geoeas::PointExport&,
                                                const std::array<double, 3>& shift);

// point_table() written to 'path' with point_write_options().
[[nodiscard]] Result<void> write_points(const std::filesystem::path&, const Dataset&, const geoeas::PointExport&,
                                        const std::array<double, 3>& shift);

}  // namespace gw::gslib::exchange
