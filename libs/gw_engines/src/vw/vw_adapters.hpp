#pragma once
// =============================================================================
//  gw_engines/src/vw/vw_adapters.hpp — VarioWin adapters (WS4), internal
// =============================================================================
//  C4 services around the copied VarioWin core (libs/imported/vw_core):
//    vw.directional       IExperimentalEngine  computeExperimentalVariogramGslib
//    vw.lm                IVariogramFitter     autoFitUnivariate / Anisotropic / 3D
//    vw.declus.cell       IDeclusterer         declusterCell (GSLIB declus)
//    vw.declus.polygon    IDeclusterer         declusterPolygon (GEOS, 2D)
//    vw.nscore            ITransform           applyNormalScoreTransform + a new
//                                              GSLIB backtr back-transform
//  The adapters are compiled only when vw_core is linked (GW_HAVE_VW_CORE);
//  the back-transform has no VarioWin dependency and is always available.
//  Conventions at the boundary (docs/conventions.md): VarioWin angles are
//  counter-clockwise from +X, so directionDeg / angleDeg = 90° − azimuth.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/convention/convert.hpp"

#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace gw::engines::vw_adapters {

// Detail codes used by the VarioWin adapters (gw::detail_code).
inline constexpr std::string_view kBadInput = "gw.engines.bad_input";
inline constexpr std::string_view kUnknownColumn = "gw.engines.unknown_column";
inline constexpr std::string_view kUnknownWeightSet = "gw.engines.unknown_weight_set";
inline constexpr std::string_view kMissingCoordinates = "gw.engines.missing_coordinates";
inline constexpr std::string_view kTooFewData = "gw.engines.too_few_data";
inline constexpr std::string_view kBadTransformTable = "gw.engines.bad_transform_table";
inline constexpr std::string_view kFitFailed = "gw.engines.fit_failed";

// ---- GSLIB back-transform (backtr.f semantics) ------------------------------------
// Back-transforms one normal score with the table (z, y) and its tails:
//   y <= y_1:  lower tail, option 1 linear / 2 power (ltpar = ω, exponent 1/ω)
//              between (0, zmin) and (G(y_1), z_1) in cdf space; any other
//              option returns z_1;
//   y >= y_n:  upper tail, option 1 linear / 2 power between (G(y_n), z_n)
//              and (1, zmax), 4 hyperbolic z = (λ / (1 − G(y)))^(1/ω) with
//              λ = z_n^ω (1 − G(y_n)); any other option returns z_n;
//   otherwise: linear interpolation in the table.
// The result is clamped to [zmin, zmax] (GSLIB backtr driver). G is the
// standard normal cdf (exact, std::erfc). NaN in → NaN out.
// The table must be non-empty, sorted by z and y (non-decreasing), with
// zmin <= z_1 and zmax >= z_n, and the hyperbolic tail needs z_n > 0; see
// validate_transform_table.
[[nodiscard]] Result<void> validate_transform_table(const TransformTable&);
[[nodiscard]] double back_transform_value(const TransformTable&, double y) noexcept;
[[nodiscard]] double standard_normal_cdf(double y) noexcept;

// ---- VarioWin model converters (contract C3, implemented by WS5) -------------------
// The LM fitter converts through gw::convention::from_variowin / to_variowin.
// Until WS5's implementations land the C3 functions are stubs, so tests can
// install their own implementation here; production code never changes it.
struct VariowinConverters {
    Result<convention::Converted<VariogramModel>> (*from)(const ::vw::VariogramModel&) =
        &convention::from_variowin;
    Result<std::vector<convention::ConversionNote>> (*to)(const VariogramModel&, ::vw::VariogramModel&,
                                                         bool fold_error_nugget) = &convention::to_variowin;
};
VariowinConverters& variowin_converters() noexcept;

// ---- service factories (nullptr when vw_core is not linked) -------------------------
[[nodiscard]] std::unique_ptr<IExperimentalEngine> make_directional_engine();
[[nodiscard]] std::unique_ptr<IVariogramFitter> make_lm_fitter();
[[nodiscard]] std::unique_ptr<IDeclusterer> make_cell_declusterer();
[[nodiscard]] std::unique_ptr<IDeclusterer> make_polygon_declusterer();   // needs GEOS
[[nodiscard]] std::unique_ptr<ITransform> make_normal_score();

}  // namespace gw::engines::vw_adapters
