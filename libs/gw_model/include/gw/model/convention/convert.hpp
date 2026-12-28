#pragma once
// =============================================================================
//  gw/model/convention/convert.hpp — contract C3: converters between the
//  unified model and the Gridding Studio, VarioWin and GSLIB conventions
// =============================================================================
//  Every converter returns the converted value plus ConversionNotes (shown in
//  the UI, stored in RunRecords). A conversion that cannot be exact is REFUSED
//  (Error, code InvalidArgument, detail code below) unless the caller passes an
//  explicit approximation option, which is then recorded as a note.
//
//  Rules: docs/plan.md §3.2–3.4.
// =============================================================================

#include "gw/model/variogram.hpp"

#include <string>
#include <vector>

// Forward declarations of the copied libraries' types (adapters include them).
namespace gs::gridding { struct VariogramModel; }
namespace vw { class VariogramModel; }

namespace gw::convention {

struct ConversionNote {
    enum class Kind : std::uint8_t { Info, Approximation, Warning };
    Kind kind = Kind::Info;
    std::string text;        // e.g. "exponential range ×3 → GSLIB practical range"
};

template <class T>
struct Converted {
    T value;
    std::vector<ConversionNote> notes;
};

// Detail codes for refusals (gw::detail_code(error)).
inline constexpr std::string_view kUnsupportedType      = "gw.convert.unsupported_type";
inline constexpr std::string_view kErrorNugget          = "gw.convert.error_nugget";
inline constexpr std::string_view kTooManyStructures    = "gw.convert.too_many_structures";
inline constexpr std::string_view kNot2D                = "gw.convert.not_2d";
inline constexpr std::string_view kSillNotNormalized    = "gw.convert.sill_not_normalized";
inline constexpr std::string_view kInvalidModel         = "gw.convert.invalid_model";
inline constexpr std::string_view kLmcNotPsd            = "gw.convert.lmc_not_psd";  // CoregionalizationModel

struct ToGslibOptions {
    bool fold_error_nugget_into_c0 = false;   // approximation: estimate at data changes
    // Normal-score simulation (SGSIM/SISIM) needs a total sill of 1 (contracts-v2, E21):
    bool require_unit_sill = false;           // refuse (kSillNotNormalized) unless |total − 1| <= 1e-6
    bool rescale_to_unit_sill = false;        // rescale c0 and cc by 1/total (recorded as an approximation)
    // Deprecated (contracts-v1 name): same as rescale_to_unit_sill. Removed in contracts-v3.
    bool normalize_sill_to_one = false;
    bool target_2d = false;                   // kb2d one-line shape (requires dip = plunge = 0)
    int max_structures = 4;                   // GSLIB MAXNST
};

// ---- GSLIB ----------------------------------------------------------------------
// GSLIB parameterisation of one nested structure (cova3 / the .par lines).
struct GslibStructure {
    int it = 1;                 // 1 sph, 2 exp, 3 gau, 4 power, 5 hole effect
    double cc = 0.0;            // sill contribution (power: slope)
    double aa_hmax = 1.0;       // practical range along major axis (power: exponent)
    double aa_hmin = 1.0;
    double aa_vert = 1.0;
    double ang1 = 0.0, ang2 = 0.0, ang3 = 0.0;
};
struct GslibModel {
    double c0 = 0.0;
    std::vector<GslibStructure> structures;
};
[[nodiscard]] Result<Converted<VariogramModel>> from_gslib(const GslibModel&, bool is_2d = false);
[[nodiscard]] Result<Converted<GslibModel>> to_gslib(const VariogramModel&, const ToGslibOptions& = {});

// ---- VarioWin and Gridding Studio ---------------------------------------------------
// These converters touch the copied libraries' types, which gw_model must not
// link (gw_model depends only on gs_core + nlohmann_json). They are DECLARED
// here, so every conversion rule lives in one contract header, and DEFINED in
// gw_engines (libs/gw_engines/src/convention/, owned by WS5), which links
// vw_core and gs_gridding. The "to" direction writes through an out-parameter
// so this header compiles with forward declarations only; on error 'out' is
// left unchanged.

// VarioWin → unified (§3.4.2): nugget → nugget_micro, az = 90° − angleDeg.
[[nodiscard]] Result<Converted<VariogramModel>> from_variowin(const vw::VariogramModel&);
// unified → VarioWin. Refused for types outside {Sph, Exp, Gau, Pow, Linear→Pow}
// and for nugget_error > 0 unless fold_error_nugget (recorded as an approximation).
[[nodiscard]] Result<std::vector<ConversionNote>> to_variowin(const VariogramModel&, vw::VariogramModel& out,
                                                              bool fold_error_nugget = false);

// Gridding Studio 2D → unified (§3.4.3): exact; vertical_defined = false.
[[nodiscard]] Result<Converted<VariogramModel>> from_gs2d(const gs::gridding::VariogramModel&);
// unified → Gridding Studio 2D: horizontal section of each structure's anisotropy
// ellipsoid (exact for every separation with dz = 0, including dipping/plunging
// models). Refused for HoleEffectCos (no GS equivalent).
[[nodiscard]] Result<std::vector<ConversionNote>> to_gs2d(const VariogramModel&, gs::gridding::VariogramModel& out);

// ---- Indicator / coregionalization sets: the rules above, per member -------------------
[[nodiscard]] Result<Converted<std::vector<GslibModel>>> to_gslib(const IndicatorModelSet&,
                                                                  const ToGslibOptions& = {});

}  // namespace gw::convention
