#pragma once
// =============================================================================
//  gw/engines/search.hpp — "search from the model" and the normal-score sill
//  policy, shared by every engine, dialog, form binder and gwb (fix round B)
// =============================================================================
//  Search from the model (integration review services M6, data D-02): the
//  search ellipsoid defaults to the LONGEST BOUNDED structure of the model(s):
//  radii = its practical range along the major axis and the two anisotropy
//  ratios, angles = its anisotropy angles (GSLIB convention). Unbounded
//  structures (linear, power, logarithmic: no range) are skipped; a model with
//  no bounded structure leaves the radii unlimited (1e21) and reports so.
//  Rule for a partially given search: every radius <= 0 or >= 1e20 is taken
//  from the model, the others are kept; the angles are the model's unless the
//  caller gives its own (keep_angles). The same function is used by the Krige
//  and Simulate dialogs, gw_app (gwb krige / simulate, re-run) and the GSLIB
//  binder, so a GUI run, its gwb repeat and a kt3d run use one ellipsoid.
//
//  Normal-score sill policy (UI H5): a Gaussian simulation needs a model with a
//  total sill of 1. apply_normal_score_policy applies the Project's policy
//  (gw/model/settings.hpp) to a unified model in exactly the way the GSLIB
//  converter does for the sgsim form, so native.sgsim and gslib.sgsim refuse,
//  rescale or accept the same model.
// =============================================================================

#include "gw/engines/services.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gw::engines {

struct ModelSearch {
    std::array<double, 3> radii{1e21, 1e21, 1e21};
    std::array<double, 3> angles{0.0, 0.0, 0.0};
    bool bounded = false;   // a bounded structure was found
};

// Longest bounded structure over all models (practical range, VariogramModel::practical_range).
[[nodiscard]] ModelSearch search_from_models(std::span<const VariogramModel* const> models);
[[nodiscard]] ModelSearch search_from_model(const VariogramModel& model);

// Fills the radii that are not given (<= 0 or >= 1e20) and, unless keep_angles,
// the angles from the model(s). Returns a note when the model has no bounded
// structure (search unlimited), else "".
std::string fill_search_from_models(SearchParams& s, std::span<const VariogramModel* const> models,
                                    bool keep_angles = false);
std::string fill_search_from_model(SearchParams& s, const VariogramModel& model, bool keep_angles = false);

// The normal-score sill policy and "fold error nugget" applied to a unified
// model (native Gaussian simulation). Error nugget: refused (gw.convert.
// error_nugget) unless fold, then kept as part of the nugget effect. Sill
// (nuggets + bounded sills, tolerance 1e-6 as the GSLIB converter): Require
// refuses (gw.convert.sill_not_normalized), Rescale divides every sill and
// nugget by the total (an "approximation:" note), AsIs keeps it (a "warning:"
// note). Unbounded models are refused for Require/Rescale.
[[nodiscard]] Result<VariogramModel> apply_normal_score_policy(const VariogramModel& model, SillPolicy policy,
                                                               bool fold_error_nugget,
                                                               std::vector<std::string>& notes);

}  // namespace gw::engines
