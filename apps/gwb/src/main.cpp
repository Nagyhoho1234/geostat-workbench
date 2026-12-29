// gwb — headless Geostatistics Workbench command line.
#include "data_command.hpp"
#include "gslib_command.hpp"
#include "native_command.hpp"

#include "gw/app/services.hpp"
#include "gw/gslib/operation.hpp"

#include <QCoreApplication>

#include <cstdio>
#include <exception>
#include <filesystem>
#include <system_error>
#include <string>
#include <vector>

namespace {
void usage() {
    std::puts(
        "usage: gwb <command> ...\n"
        "commands:\n"
        "  gslib list|show|bind|run ...   GSLIB programs (gwb gslib --help)\n"
        "  data import-csv ...            point data from a CSV/semicolon/tab file (gwb data --help)\n"
        "  data import-vector ...         point layer of a Shapefile/GeoPackage/GeoJSON/... (GDAL)\n"
        "  data import-grid ...           a grid from Surfer .grd, GeoTIFF, .asc, .vtk or GeoEAS\n"
        "  grid list|create ...           grid definitions (gwb grid --help)\n"
        "  grid data|methods ...          deterministic gridding: IDW, RBF, minimum curvature, ...\n"
        "  krige ...                      kriging / cross-validation, native or GSLIB (gwb krige --help)\n"
        "  cokrige ...                    cokriging (LMC or Markov model 1), native or GSLIB cokb3d\n"
        "  ik ...                         indicator kriging (probabilities per cutoff), native or GSLIB ik3d\n"
        "  lmc fit ...                    fit a coregionalization model (Goulard-Voltz) to direct + cross variograms\n"
        "  simulate ...                   SGSIM / SISIM, native or GSLIB (gwb simulate --help)\n"
        "  vario ...                      experimental variogram or map via a registered engine (gwb vario --help)\n"
        "  fit ...                        variogram model fit via a registered fitter (gwb fit --help)\n"
        "  declus ...                     native declustering -> weight set (gwb declus --help)\n"
        "  nscore ...                     native normal score -> transform table (gwb nscore --help)\n"
        "  export ...                     write a grid: GeoEAS, Surfer .grd, GeoTIFF, .asc, .vtk (gwb export --help)\n"
        "  project settings|stale|rerun-stale ...\n"
        "                                 modelling settings; list / re-run stale results (gwb project --help)\n"
        "  services                       registered services by kind (default marked *)\n"
        "  self-test [--schemas DIR] [--gslib-bin DIR]\n"
        "                                 installation check: services, schemas, bundled GSLIB;\n"
        "                                 one result line, exit 0 = OK, 1 = a check failed");
}

// contracts-v3: the same registration as the GUI (gw::app::register_all_services).
int services_main() {
    gw::engines::ServiceRegistry registry;
    gw::app::register_all_services(registry);
    using K = gw::engines::ServiceKind;
    for (K k : {K::ExperimentalEngine, K::VariogramMapEngine, K::VariogramFitter, K::Declusterer, K::Transform,
                K::Estimator, K::Cokriger, K::IndicatorKriger, K::Interpolator, K::Simulator, K::Operation}) {
        const auto list = registry.list(k);
        if (list.empty()) continue;
        std::printf("%s:\n", std::string(gw::engines::service_kind_name(k)).c_str());
        for (const auto& s : list)
            std::printf("  %c %-22s %s\n", s.is_default ? '*' : ' ', s.id.c_str(), s.title.c_str());
    }
    return 0;
}
// gwb self-test: services registered, the schemas directory found and every
// schema parses, the GSLIB directory found (when present: it is optional).
int self_test_main(const std::vector<std::string>& args) {
    namespace fs = std::filesystem;
    fs::path schemas, gslib;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if ((args[i] == "--schemas" || args[i] == "--gslib-bin") && i + 1 < args.size()) {
            (args[i] == "--schemas" ? schemas : gslib) = fs::path(args[i + 1]);
            ++i;
        } else if (args[i] == "--help" || args[i] == "-h") {
            std::puts("usage: gwb self-test [--schemas DIR] [--gslib-bin DIR]\n"
                      "exit codes: 0 every check passed, 1 a check failed, 2 usage");
            return 0;
        } else {
            std::fprintf(stderr, "gwb self-test: unknown option '%s'\n", args[i].c_str());
            return 2;
        }
    }
    std::vector<std::string> ok, failed;

    gw::engines::ServiceRegistry registry;
    gw::app::ServiceOptions opts;
    opts.schemas_dir = schemas;
    opts.gslib_bin_dir = gslib;
    gw::app::register_all_services(registry, opts);
    std::size_t nservices = 0, ngslib = 0;
    using K = gw::engines::ServiceKind;
    for (K k : {K::ExperimentalEngine, K::VariogramMapEngine, K::VariogramFitter, K::Declusterer, K::Transform,
                K::Estimator, K::Simulator, K::Operation})
        for (const auto& s : registry.list(k)) {
            ++nservices;
            if (s.id.rfind("gslib.", 0) == 0) ++ngslib;
        }
    if (nservices == 0) failed.push_back("no services registered");
    if (gw::app::have_gslib_services() && ngslib == 0) failed.push_back("no GSLIB services registered");
    ok.push_back(std::to_string(nservices) + " services");

    std::error_code ec;
    if (schemas.empty()) schemas = gw::gslib::default_schemas_dir();
    if (!fs::is_directory(schemas, ec)) {
        failed.push_back("schemas directory not found (" + schemas.string() + ")");
    } else {
        const auto files = gw::gslib::list_operation_files(schemas);
        int bad = 0;
        for (const auto& f : files)
            if (!gw::gslib::load_operation(f)) {
                ++bad;
                failed.push_back("schema " + f.filename().string() + " does not load");
            }
        if (files.empty()) failed.push_back("no schemas in " + schemas.string());
        ok.push_back(std::to_string(files.size() - static_cast<std::size_t>(bad)) + "/" + std::to_string(files.size()) + " schemas in " +
                     schemas.string());
    }

    if (gslib.empty()) gslib = gw::gslib::default_gslib_bin_dir();
    if (!gslib.empty() && fs::is_directory(gslib, ec)) {
        const std::size_t n = gw::gslib::count_gslib_programs(gslib);   // N-76: not only *.exe
        ok.push_back("GSLIB " + std::to_string(n) + " programs in " + gslib.string());
    } else {
        ok.push_back("no GSLIB directory");
    }

    auto join = [](const std::vector<std::string>& v, const char* sep) {
        std::string s;
        for (const auto& x : v) s += (s.empty() ? "" : sep) + x;
        return s;
    };
    if (failed.empty())
        std::printf("gwb self-test: OK (%s)\n", join(ok, ", ").c_str());
    else
        std::printf("gwb self-test: FAILED: %s (%s)\n", join(failed, "; ").c_str(), join(ok, ", ").c_str());
    return failed.empty() ? 0 : 1;
}
}  // namespace

int run_command(int argc, char** argv);

int main(int argc, char** argv) {
    // N-20: an exception escaping a command (std::stoul, bad_alloc, ...) aborted
    // gwb with 0xC0000409; report it and fail instead.
    try {
        return run_command(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "gwb: internal error: %s\n", e.what());
        return 1;
    } catch (...) {
        std::fprintf(stderr, "gwb: internal error\n");
        return 1;
    }
}

int run_command(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        usage();
        return args.empty() ? 2 : 0;
    }
    if (args[0] == "services") return services_main();
    const std::vector<std::string> rest(args.begin() + 1, args.end());
    if (args[0] == "self-test" || args[0] == "--self-test") return self_test_main(rest);
    if (args[0] == "gslib") return gwb::gslib_main(rest);
    if (args[0] == "data") return gwb::data_main(rest);
    if (args[0] == "grid") return gwb::grid_main(rest);
    if (args[0] == "krige") return gwb::krige_main(rest);
    if (args[0] == "cokrige") return gwb::cokrige_main(rest);
    if (args[0] == "ik") return gwb::ik_main(rest);
    if (args[0] == "lmc") return gwb::lmc_main(rest);
    if (args[0] == "simulate") return gwb::simulate_main(rest);
    if (args[0] == "vario") return gwb::vario_main(rest);
    if (args[0] == "fit") return gwb::fit_main(rest);
    if (args[0] == "declus") return gwb::declus_main(rest);
    if (args[0] == "nscore") return gwb::nscore_main(rest);
    if (args[0] == "export") return gwb::export_main(rest);
    if (args[0] == "project") return gwb::project_main(rest);
    std::fprintf(stderr, "gwb: unknown command '%s'\n", args[0].c_str());
    usage();
    return 2;
}
