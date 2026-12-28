#pragma once
// =============================================================================
//  gw/model/settings.hpp — modelling settings stored in the Project
// =============================================================================
//  Decisions that change results and that every engine, dialog and form must
//  apply in the same way. They used to live in per-window memory (toolbox
//  binding options per program, the Krige dialog's convention box, a
//  QSettings key of the Variogram Studio), so two windows could disagree and
//  a new project inherited the previous project's choices (integration review
//  UI H5, M3, L4). Now the Project is the single source:
//
//    sill_policy            normal-score simulation (native.sgsim, gslib.sgsim,
//                           the sgsim form) with a model whose total sill is not 1
//    fold_error_nugget      GSLIB has no error nugget: write it into c0 (an
//                           approximation) instead of refusing the model; native
//                           sgsim simulates it as part of the nugget effect only
//                           when this is set, so both engines treat one model alike
//    fixed_seed             nullopt = draw seeds from the project seed sequence
//    variance_includes_error_nugget
//                           std-dev convention of kriging variances (Surfer, default)
//    azimuth_angles         how windows SHOW horizontal angles: false = VarioWin
//                           mathematical angles (D26 default), true = GSLIB azimuths.
//                           Display only; stored models always use GSLIB azimuths.
//
//  Persisted in project.json "settings" (docs/gwproj-v1.md §2); a project
//  written before the key existed opens with the defaults below. A new
//  Project starts with the defaults. Changing them is not undoable and emits
//  ChangeKind::SettingsChanged.
// =============================================================================

#include <cstdint>
#include <optional>
#include <string_view>

namespace gw {

// What a normal-score simulation does with a model whose total sill is not 1.
enum class SillPolicy : std::uint8_t {
    Require,   // refuse (gw.convert.sill_not_normalized) — default
    Rescale,   // rescale every sill by 1/total sill; recorded as an approximation
    AsIs,      // use the sills unchanged; recorded as a warning
};
[[nodiscard]] std::string_view sill_policy_name(SillPolicy) noexcept;            // "require", "rescale", "as-is"
[[nodiscard]] std::optional<SillPolicy> sill_policy_from_name(std::string_view) noexcept;

struct ModellingSettings {
    SillPolicy sill_policy = SillPolicy::Require;
    bool fold_error_nugget = false;
    std::optional<std::int64_t> fixed_seed;   // nullopt = the project seed sequence
    bool variance_includes_error_nugget = true;
    bool azimuth_angles = false;
    friend bool operator==(const ModellingSettings&, const ModellingSettings&) = default;
};

}  // namespace gw
