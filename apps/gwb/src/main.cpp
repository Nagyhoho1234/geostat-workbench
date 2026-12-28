// gwb — headless Geostatistics Workbench command line.
#include "gslib_command.hpp"
#include "native_command.hpp"

#include "gw/app/services.hpp"

#include <QCoreApplication>

#include <cstdio>
#include <string>
#include <vector>

namespace {
void usage() {
    std::puts(
        "usage: gwb <command> ...\n"
        "commands:\n"
        "  gslib list|show|bind|run ...   GSLIB programs (gwb gslib --help)\n"
        "  grid list|create ...           grid definitions (gwb grid --help)\n"
        "  krige ...                      native kriging / cross-validation (gwb krige --help)\n"
        "  declus ...                     native declustering -> weight set (gwb declus --help)\n"
        "  nscore ...                     native normal score -> transform table (gwb nscore --help)\n"
        "  export ...                     write a grid: GeoEAS, Surfer .grd, GeoTIFF, .asc, .vtk (gwb export --help)\n"
        "  project stale|rerun-stale ...  list / re-run the runs behind stale results (gwb project --help)\n"
        "  services                       registered services by kind (default marked *)");
}

// contracts-v3: the same registration as the GUI (gw::app::register_all_services).
int services_main() {
    gw::engines::ServiceRegistry registry;
    gw::app::register_all_services(registry);
    using K = gw::engines::ServiceKind;
    for (K k : {K::ExperimentalEngine, K::VariogramMapEngine, K::VariogramFitter, K::Declusterer, K::Transform,
                K::Estimator, K::Simulator, K::Operation}) {
        const auto list = registry.list(k);
        if (list.empty()) continue;
        std::printf("%s:\n", std::string(gw::engines::service_kind_name(k)).c_str());
        for (const auto& s : list)
            std::printf("  %c %-22s %s\n", s.is_default ? '*' : ' ', s.id.c_str(), s.title.c_str());
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        usage();
        return args.empty() ? 2 : 0;
    }
    if (args[0] == "services") return services_main();
    const std::vector<std::string> rest(args.begin() + 1, args.end());
    if (args[0] == "gslib") return gwb::gslib_main(rest);
    if (args[0] == "grid") return gwb::grid_main(rest);
    if (args[0] == "krige") return gwb::krige_main(rest);
    if (args[0] == "declus") return gwb::declus_main(rest);
    if (args[0] == "nscore") return gwb::nscore_main(rest);
    if (args[0] == "export") return gwb::export_main(rest);
    if (args[0] == "project") return gwb::project_main(rest);
    std::fprintf(stderr, "gwb: unknown command '%s'\n", args[0].c_str());
    usage();
    return 2;
}
