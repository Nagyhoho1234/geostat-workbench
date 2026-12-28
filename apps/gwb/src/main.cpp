// gwb — headless Geostatistics Workbench command line.
#include "gslib_command.hpp"

#include <QCoreApplication>

#include <cstdio>
#include <string>
#include <vector>

namespace {
void usage() {
    std::puts(
        "usage: gwb <command> ...\n"
        "commands:\n"
        "  gslib list|show|bind|run ...   GSLIB programs (gwb gslib --help)");
}
}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        usage();
        return args.empty() ? 2 : 0;
    }
    if (args[0] == "gslib") return gwb::gslib_main(std::vector<std::string>(args.begin() + 1, args.end()));
    std::fprintf(stderr, "gwb: unknown command '%s'\n", args[0].c_str());
    usage();
    return 2;
}
