#pragma once
// =============================================================================
//  gw/app/services.hpp — one registration of every service (contracts-v3)
// =============================================================================
//  gw_engines cannot call gw_estim or gw_gslib (dependency order, E-WS7b-5),
//  so applications used to call several register_* functions. The GUI
//  (gw_ui Session) and the CLI (gwb) call register_all_services instead:
//    engines::register_engine_services   gs.*, vw.*        (always)
//    estim::register_estim_services      native.krige3d    (when gw_estim is built)
//    estim::register_sim_services        native.sgsim, native.sisim (idem, WS11)
//    gslib::register_gslib_services      gslib.gamv, gslib.varmap (when gw_gslib
//                                        is built with Qt Core)
//  Registering twice is harmless (duplicate ids are ignored).
// =============================================================================

#include "gw/engines/services.hpp"

#include <filesystem>

namespace gw::app {

struct ServiceOptions {
    std::filesystem::path gslib_bin_dir;   // "" = gslib::default_gslib_bin_dir()
    std::filesystem::path schemas_dir;     // "" = gslib::default_schemas_dir()
};

void register_all_services(engines::ServiceRegistry&, const ServiceOptions& = {});

// What register_all_services can register in this build.
[[nodiscard]] bool have_estim_services() noexcept;
[[nodiscard]] bool have_gslib_services() noexcept;

}  // namespace gw::app
