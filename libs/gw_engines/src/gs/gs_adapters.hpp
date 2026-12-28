#pragma once
// Factories of the Gridding Studio adapters (WS7a); registered in register_gs.cpp.
#include "gw/engines/services.hpp"

#include <memory>

namespace gw::engines::gsadapt {

std::unique_ptr<IService> make_polar_grid_engine();   // gs.polar_grid  (IExperimentalEngine)
std::unique_ptr<IService> make_powell_fitter();       // gs.powell      (IVariogramFitter, default)
std::unique_ptr<IService> make_gs_kriging();          // gs.kriging2d   (IEstimator, 2D)
std::unique_ptr<IService> make_polar_grid_map();      // gs.polar_grid.map (IVariogramMapEngine, default; contracts-v3)
// IInterpolator adapters (gs.idw, gs.shepard, …): gs_interpolators.hpp.

}  // namespace gw::engines::gsadapt
