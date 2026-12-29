#pragma once
// gwb grid / krige / declus / nscore / export (wave 4): native operations on a saved
// project through gw::app (the same code as the GUI dialogs).
#include <string>
#include <vector>

namespace gwb {
int grid_main(const std::vector<std::string>& args);
int krige_main(const std::vector<std::string>& args);
// gwb cokrige (leftovers round, item 3): native.cokrige3d / gslib.cokb3d from one request.
int cokrige_main(const std::vector<std::string>& args);
// gwb ik (D46): native.ik3d / gslib.ik3d from one indicator-kriging request.
int ik_main(const std::vector<std::string>& args);
// gwb lmc fit: Goulard-Voltz fit of a coregionalization model to experimental variograms.
int lmc_main(const std::vector<std::string>& args);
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
