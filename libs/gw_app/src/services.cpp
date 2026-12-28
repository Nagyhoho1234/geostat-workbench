#include "gw/app/services.hpp"

#if defined(GW_APP_HAVE_ESTIM)
#include "gw/estim/krige3d.hpp"
#include "gw/estim/sim.hpp"
#endif
#if defined(GW_APP_HAVE_GSLIB)
#include "gw/gslib/services.hpp"
#endif

namespace gw::app {

void register_all_services(engines::ServiceRegistry& registry, [[maybe_unused]] const ServiceOptions& options) {
    engines::register_engine_services(registry);
#if defined(GW_APP_HAVE_ESTIM)
    estim::register_estim_services(registry);
    estim::register_sim_services(registry);   // native.sgsim, native.sisim (WS11)
#endif
#if defined(GW_APP_HAVE_GSLIB)
    gslib::GslibEnvironment env;
    env.bin_dir = options.gslib_bin_dir;
    gslib::register_gslib_services(registry, env, options.schemas_dir);
#endif
}

bool have_estim_services() noexcept {
#if defined(GW_APP_HAVE_ESTIM)
    return true;
#else
    return false;
#endif
}

bool have_gslib_services() noexcept {
#if defined(GW_APP_HAVE_GSLIB)
    return true;
#else
    return false;
#endif
}

}  // namespace gw::app
