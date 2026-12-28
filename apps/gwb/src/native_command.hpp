#pragma once
// gwb grid / krige / declus / nscore / export (wave 4): native operations on a saved
// project through gw::app (the same code as the GUI dialogs).
#include <string>
#include <vector>

namespace gwb {
int grid_main(const std::vector<std::string>& args);
int krige_main(const std::vector<std::string>& args);
// gwb simulate: native.sgsim / native.sisim / gslib.sgsim / gslib.sisim from one request (fix round B).
int simulate_main(const std::vector<std::string>& args);
int project_settings_main(const std::vector<std::string>& args);
// gwb vario / fit (E-D-3): the Variogram Studio's experimental variogram, map and model fit
// through the registered engines and fitters, recorded like the Studio's runs.
int vario_main(const std::vector<std::string>& args);
int fit_main(const std::vector<std::string>& args);
int declus_main(const std::vector<std::string>& args);
int nscore_main(const std::vector<std::string>& args);
int export_main(const std::vector<std::string>& args);
// gwb project stale | rerun-stale: list / re-run the runs that produced stale results.
int project_main(const std::vector<std::string>& args);
}  // namespace gwb
