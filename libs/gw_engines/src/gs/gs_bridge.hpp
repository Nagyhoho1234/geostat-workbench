#pragma once
// =============================================================================
//  gw_engines/src/gs/gs_bridge.hpp — shared helpers of the Gridding Studio
//  adapters (WS7a): includes of the copied gs_gridding headers, data
//  extraction from a Dataset, and the unified <-> GS 2D model bridge.
// =============================================================================
//  Only compiled when gs_gridding is linked into gw_engines (GW_HAVE_GS_GRIDDING).

#include "gw/engines/services.hpp"

// The copied library is built with relaxed warnings; its headers must not
// trip the strict /W4 /WX (-Werror) set of new Workbench code.
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#endif
#include "cross_val.hpp"
#include "grid_kriging.hpp"
#include "pipeline_core.hpp"
#include "variogram_exp.hpp"
#include "variogram_models.hpp"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <string>
#include <string_view>
#include <vector>

namespace gw::engines::gsadapt {

// Detail codes of the GS adapters.
inline constexpr std::string_view kNot2D = "gw.engines.gs.not_2d";
inline constexpr std::string_view kMissingColumn = "gw.engines.gs.missing_column";
inline constexpr std::string_view kNoData = "gw.engines.gs.no_data";
inline constexpr std::string_view kNoCurves = "gw.engines.gs.no_curves";

// Rows of a dataset as (x, y, value) after dropping missing values and
// applying GSLIB trimming (value < tmin or value >= tmax is excluded).
struct Samples {
    std::vector<gs::gridding::PipelinePoint> points;
    std::vector<std::size_t> rows;   // dataset row of each point
};
[[nodiscard]] Result<Samples> extract_samples(const Dataset& data, std::string_view variable,
                                              double tmin, double tmax);
[[nodiscard]] std::vector<gs::core::Point3D> to_point3d(const Samples&);

// Gridding Studio 2D angle theta (CCW from +X) <-> GSLIB azimuth (CW from +Y).
[[nodiscard]] double azimuth_from_gs_angle(double theta_deg) noexcept;
[[nodiscard]] double gs_angle_from_azimuth(double azimuth_deg) noexcept;

// unified -> GS 2D model. Uses gw::convention::to_gs2d (WS5); while that is a
// stub (gw.not_implemented) a local conversion of the horizontal case is used:
// dip = plunge = 0 for every anisotropic structure, no HoleEffectCos.
[[nodiscard]] Result<gs::gridding::VariogramModel> to_gs_model(const VariogramModel&,
                                                               std::vector<std::string>* notes = nullptr);
// GS 2D -> unified (convention::from_gs2d with the same local fallback).
[[nodiscard]] Result<VariogramModel> from_gs_model(const gs::gridding::VariogramModel&);

// gs::core NoData sentinel (or NaN) -> NaN.
[[nodiscard]] double nodata_to_nan(double v) noexcept;

}  // namespace gw::engines::gsadapt
