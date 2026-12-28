// Registration of the Gridding Studio adapters (WS7a owns src/gs/):
// gs.polar_grid, gs.powell (default fitter), gs.kriging2d, gs.polar_grid.map and
// the interpolators gs.idw (default), gs.shepard, gs.min_curvature, gs.rbf, ….
// Without gs_gridding (GW_CONTRACTS_ONLY) nothing is registered.
#include "gw/engines/services.hpp"

#if defined(GW_HAVE_GS_GRIDDING)
#include "gs_adapters.hpp"
#include "gs_interpolators.hpp"
#endif

namespace gw::engines {

void register_gs_services([[maybe_unused]] ServiceRegistry& registry) {
#if defined(GW_HAVE_GS_GRIDDING)
    // add() only fails for a duplicate id, i.e. when registration runs twice.
    (void)registry.add({std::string(ids::kPolarGrid), ServiceKind::ExperimentalEngine,
                        "Polar grid (Gridding Studio)", false},
                       gsadapt::make_polar_grid_engine);
    (void)registry.add({std::string(ids::kPowell), ServiceKind::VariogramFitter,
                        "Powell (bounded, weighted least squares)", true},
                       gsadapt::make_powell_fitter);
    (void)registry.add({std::string(ids::kGsKriging), ServiceKind::Estimator,
                        "Kriging 2D (Gridding Studio)", false},
                       gsadapt::make_gs_kriging);
    (void)registry.add({std::string(ids::kPolarGridMap), ServiceKind::VariogramMapEngine,
                        "Variogram map (polar grid sectors)", true},
                       gsadapt::make_polar_grid_map);
    // Leftovers round (E-G-10): the deterministic 2D gridders (IInterpolator).
    for (const auto& e : gsadapt::interpolators()) {
        const std::string id(e.id);
        (void)registry.add({id, ServiceKind::Interpolator, e.title, e.id == ids::kGsIdw},
                           [id] { return gsadapt::make_gs_interpolator(id); });
    }
#endif
}

}  // namespace gw::engines
