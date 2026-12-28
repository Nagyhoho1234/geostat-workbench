// gwb — headless Geostatistics Workbench command line.
#include "gslib_command.hpp"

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
    if (args[0] == "gslib") return gwb::gslib_main(std::vector<std::string>(args.begin() + 1, args.end()));
    std::fprintf(stderr, "gwb: unknown command '%s'\n", args[0].c_str());
    usage();
    return 2;
}
