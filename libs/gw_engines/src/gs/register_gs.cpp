// Registration of the Gridding Studio adapters (WS7a owns src/gs/):
// gs.polar_grid, gs.powell (default fitter), gs.kriging2d.
#include "gw/engines/services.hpp"

namespace gw::engines {

void register_gs_services(ServiceRegistry&) {}

}  // namespace gw::engines
