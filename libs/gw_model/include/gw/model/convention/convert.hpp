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

struct ToGslibOptions {
    bool fold_error_nugget_into_c0 = false;   // approximation: estimate at data changes
    bool normalize_sill_to_one = false;       // SGSIM/SISIM on normal scores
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

// ---- VarioWin --------------------------------------------------------------------
[[nodiscard]] Result<Converted<VariogramModel>> from_variowin(const vw::VariogramModel&);
[[nodiscard]] Result<Converted<vw::VariogramModel>> to_variowin(const VariogramModel&,
                                                                bool fold_error_nugget = false);

// ---- Gridding Studio (2D) ----------------------------------------------------------
// GS → unified: exact; vertical_defined = false.
[[nodiscard]] Result<Converted<VariogramModel>> from_gs2d(const gs::gridding::VariogramModel&);
// unified → GS: horizontal section of each structure's anisotropy ellipsoid
// (exact for every separation with dz = 0, including dipping/plunging models).
// Refused for HoleEffectCos (no GS equivalent).
[[nodiscard]] Result<Converted<gs::gridding::VariogramModel>> to_gs2d(const VariogramModel&);

// ---- Indicator / coregionalization sets: the rules above, per member -------------------
[[nodiscard]] Result<Converted<std::vector<GslibModel>>> to_gslib(const IndicatorModelSet&,
                                                                  const ToGslibOptions& = {});

}  // namespace gw::convention
