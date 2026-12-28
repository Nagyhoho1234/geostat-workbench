// Registration of the native simulators (WS11) and the project seed helper.
#include "gw/estim/sim.hpp"

namespace gw::estim {

std::int64_t take_project_seed(engines::SimParams& params, Project& project) {
    params.seed = project.next_seed();
    return params.seed;
}

void register_sim_services(engines::ServiceRegistry& registry) {
    (void)registry.add({std::string(engines::ids::kSgsim), engines::ServiceKind::Simulator,
                        "Sequential Gaussian simulation (native)", true},
                       [] { return std::make_unique<Sgsim>(); });
    (void)registry.add({std::string(engines::ids::kSisim), engines::ServiceKind::Simulator,
                        "Sequential indicator simulation (native)", false},
                       [] { return std::make_unique<Sisim>(); });
}

}  // namespace gw::estim
