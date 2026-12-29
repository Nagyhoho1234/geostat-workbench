// gwb grid / krige / declus / nscore — native operations (wave 4); vario / fit (E-D-3).
#include "native_command.hpp"

#include "cli_parse.hpp"

#include "gw/app/grid_builder.hpp"
#include "gw/app/cokrige_ops.hpp"
#include "gw/app/ik_ops.hpp"
#include "gw/app/grid_export.hpp"
#include "gw/app/native_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"
#include "gw/app/vario_ops.hpp"
#include "gw/engines/search.hpp"
#include "gw/model/project.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace gwb {
namespace {

namespace fs = std::filesystem;
using namespace gw;

constexpr int kOk = 0, kRunFailed = 1, kUsage = 2, kBindError = 3;

// --key value / --flag parsing against a fixed option list.
struct Args {
    std::map<std::string, std::string> values;
    std::set<std::string> flags;
};

std::optional<Args> parse_args(const std::vector<std::string>& a, std::size_t start, const std::set<std::string>& keys,
                               const std::set<std::string>& flags, std::string& err) {
    Args out;
    for (std::size_t i = start; i < a.size(); ++i) {
        const std::string& k = a[i];
        if (flags.contains(k)) {
            out.flags.insert(k);
        } else if (keys.contains(k)) {
            if (i + 1 >= a.size()) {
                err = k + " needs a value";
                return std::nullopt;
            }
            out.values[k] = a[++i];
        } else {
            err = "unknown option '" + k + "'";
            return std::nullopt;
        }
    }
    return out;
}

// N-58: finite numbers only, parsed independently of LC_NUMERIC.
std::optional<std::vector<double>> numbers(const std::string& s, std::size_t min_count, std::size_t max_count) {
    return parse_numbers(s, min_count, max_count);
}

// --KEY VALUE as a finite number / an integer in range; false (with err) when
// the option is given but malformed (N-58: atof/atoi accepted junk as 0).
bool opt_num(const Args& a, const char* key, double& out, std::string& err) {
    auto it = a.values.find(key);
    if (it == a.values.end()) return true;
    auto d = parse_double(it->second);
    if (!d) {
        err = std::string(key) + " expects a number, not '" + it->second + "'";
        return false;
    }
    out = *d;
    return true;
}
template <class T>
bool opt_int(const Args& a, const char* key, T& out, std::string& err) {
    auto it = a.values.find(key);
    if (it == a.values.end()) return true;
    auto v = parse_int<T>(it->second);
    if (!v) {
        err = std::string(key) + " expects an integer, not '" + it->second + "'";
        return false;
    }
    out = *v;
    return true;
}
template <class T>
bool opt_int(const Args& a, const char* key, std::optional<T>& out, std::string& err) {
    T v{};
    const bool had = a.values.contains(key);
    if (!opt_int(a, key, v, err)) return false;
    if (had) out = v;
    return true;
}
bool opt_num(const Args& a, const char* key, std::optional<double>& out, std::string& err) {
    double v = 0.0;
    const bool had = a.values.contains(key);
    if (!opt_num(a, key, v, err)) return false;
    if (had) out = v;
    return true;
}
int bad_option(const char* cmd, const std::string& err) {
    std::fprintf(stderr, "%s: %s\n", cmd, err.c_str());
    return kUsage;
}

std::optional<ObjectId> resolve(const Project& p, ObjectKind kind, const std::string& key) {
    // N-23: an id of another kind is not a match (callers dereference p.get<kind>).
    if (auto id = ObjectId::parse(key); id && p.contains(*id)) {
        if (auto info = p.info(*id); info && info->kind == kind) return id;
        return std::nullopt;
    }
    std::optional<ObjectId> found;
    for (auto id : p.list(kind))
        if (p.name_of(id) == key) found = id;
    return found;
}

// --opt NAME|ID, else the active selection's object; error text on failure.
std::optional<ObjectId> pick(const Project& p, const Args& a, const char* key, ObjectKind kind,
                             std::optional<ObjectId> active, std::string& err) {
    if (auto it = a.values.find(key); it != a.values.end()) {
        auto id = resolve(p, kind, it->second);
        if (!id) err = std::string(key) + ": no " + std::string(object_kind_name(kind)) + " '" + it->second + "'";
        return id;
    }
    if (!active) err = std::string("no ") + std::string(object_kind_name(kind)) + ": give " + key;
    return active;
}

std::optional<Project> open_project(const Args& a, int& code) {
    auto it = a.values.find("--project");
    if (it == a.values.end()) {
        std::fprintf(stderr, "gwb: --project is required\n");
        code = kUsage;
        return std::nullopt;
    }
    auto p = Project::open(fs::path(it->second));
    if (!p) {
        std::fprintf(stderr, "gwb: cannot open project %s: %s\n", it->second.c_str(), p.error().message.c_str());
        code = kBindError;
        return std::nullopt;
    }
    return std::move(*p);
}

app::Executor project_executor(Project& p) {
    return [&p](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
}

int finish(Project& p, const Args& a, const app::NativeRun& run) {
    if (run.run) std::printf("run %s: %s\n", run.run->to_string().c_str(), run.ok ? "succeeded" : "failed");
    if (!run.message.empty()) std::printf("  %s\n", run.message.c_str());
    if (run.run)
        if (const auto* rec = p.get(Ref<RunRecord>{*run.run}))
            for (const auto& n : rec->notes) std::printf("  note: %s\n", n.c_str());
    for (auto id : run.outputs)
        if (auto info = p.info(id))
            std::printf("  output %s %s '%s'\n", id.to_string().c_str(), std::string(object_kind_name(info->kind)).c_str(),
                        info->name.c_str());
    if (!a.flags.contains("--no-save"))
        if (auto s = p.save(); !s) {
            std::fprintf(stderr, "gwb: cannot save the project: %s\n", s.error().message.c_str());
            return kRunFailed;
        }
    return run.ok ? kOk : kRunFailed;
}

// N-56: --gslib-bin / --schemas reach the gslib.* services too (one command per
// process, so the first call's options are the command's).
app::ServiceOptions service_options(const Args& a) {
    app::ServiceOptions o;
    if (auto it = a.values.find("--gslib-bin"); it != a.values.end()) o.gslib_bin_dir = fs::path(it->second);
    if (auto it = a.values.find("--schemas"); it != a.values.end()) o.schemas_dir = fs::path(it->second);
    return o;
}
engines::ServiceRegistry& registry(const app::ServiceOptions& opts = {}) {
    static engines::ServiceRegistry reg;
    static bool done = false;
    if (!done) {
        app::register_all_services(reg, opts);
        done = true;
    }
    return reg;
}

}  // namespace

// ---- grid ------------------------------------------------------------------------------------------
static void grid_help() {
    std::puts(
        "usage:\n"
        "  gwb grid list   --project DIR\n"
        "  gwb grid create --project DIR [--name NAME] [--activate] [--no-save]\n"
        "                  (--dataset NAME|ID (--cell-size DX[,DY[,DZ]] | --counts NX,NY[,NZ]) [--3d] [--margin M]\n"
        "                   | --def NX,NY,NZ,XMN,YMN,ZMN,XSIZ,YSIZ,ZSIZ)\n"
        "  Without --dataset and --def the active dataset gives the extent.\n"
        "  Cell size: cells cover the extent (+ margin), grid centred on it. Counts: cells tile it exactly.\n"
        "  2D grids (default) have nz = 1 and zmn = the middle of the data's Z range (0 without Z).\n"
        "  gwb grid data ...   deterministic gridding of a variable onto a grid (gwb grid data --help)\n"
        "  gwb grid methods    the gridding methods and their --set options");
}

// ---- grid data / grid methods (leftovers round, E-G-10: IInterpolator services) -----------------
static void grid_data_help() {
    std::puts(
        "usage: gwb grid data --project DIR [--dataset NAME|ID] [--variable COLUMN] [--grid NAME|ID]\n"
        "                     [--method ID] [--set KEY=VALUE]... [--tmin T] [--tmax T] [--name NAME] [--no-save]\n"
        "  Grids a variable with a deterministic method (no variogram model): gs.idw (default),\n"
        "  gs.shepard, gs.min_curvature, gs.rbf, gs.natural_neighbour, gs.nearest_neighbour,\n"
        "  gs.moving_average, gs.polynomial, gs.local_polynomial, gs.triangulation (Gridding Studio, 2D).\n"
        "  --set KEY=VALUE sets a method option (repeatable; `gwb grid methods` lists them with their\n"
        "  defaults). The result is a Grid with band \"estimate\"; the RunRecord keeps every option,\n"
        "  so `gwb project rerun-stale` repeats the run. Kriging: gwb krige.");
}

static std::string param_line(const engines::InterpolationParam& p) {
    using T = engines::InterpolationParam::Type;
    std::string s = "    " + p.key + " = " + (p.default_value.is_string() ? p.default_value.get<std::string>()
                                                                          : p.default_value.dump());
    if (p.type == T::Choice) {
        s += "  (";
        for (std::size_t i = 0; i < p.choices.size(); ++i) s += (i ? "|" : "") + p.choices[i];
        s += ")";
    } else if (p.type == T::Boolean) {
        s += "  (true|false)";
    }
    return s + "  " + p.help;
}

static int grid_methods_main() {
    auto& reg = registry();
    for (const auto& info : reg.list(engines::ServiceKind::Interpolator)) {
        std::printf("%c %-22s %s\n", info.is_default ? '*' : ' ', info.id.c_str(), info.title.c_str());
        if (auto svc = reg.create<engines::IInterpolator>(info.id))
            for (const auto& p : svc->parameters()) std::printf("%s\n", param_line(p).c_str());
    }
    return kOk;
}

static int grid_data_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        grid_data_help();
        return kOk;
    }
    // --set may repeat: take those out before the fixed-option parser.
    std::vector<std::string> rest, sets;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--set") {
            if (i + 1 >= args.size()) {
                std::fprintf(stderr, "gwb grid data: --set needs KEY=VALUE\n");
                return kUsage;
            }
            sets.push_back(args[++i]);
        } else {
            rest.push_back(args[i]);
        }
    }
    std::string err;
    auto a = parse_args(rest, 0,
                        {"--project", "--dataset", "--variable", "--grid", "--method", "--tmin", "--tmax", "--name"},
                        {"--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb grid data: %s\n", err.c_str());
        return kUsage;
    }
    app::InterpolateJob job;
    if (auto it = a->values.find("--method"); it != a->values.end()) job.service = it->second;
    auto& reg = registry();
    auto svc = reg.create<engines::IInterpolator>(job.service);
    if (!svc) {
        std::fprintf(stderr, "gwb grid data: no gridding method '%s' (gwb grid methods)\n", job.service.c_str());
        return kUsage;
    }
    const auto params = svc->parameters();
    for (const auto& kv : sets) {
        const auto eq = kv.find('=');
        const std::string key = kv.substr(0, eq), value = eq == std::string::npos ? std::string() : kv.substr(eq + 1);
        const auto it = std::find_if(params.begin(), params.end(), [&](const auto& p) { return p.key == key; });
        if (eq == std::string::npos || it == params.end()) {
            std::fprintf(stderr, "gwb grid data: --set %s: %s\n", kv.c_str(),
                         eq == std::string::npos ? "expected KEY=VALUE" : ("no option '" + key + "' for " + job.service).c_str());
            return kUsage;
        }
        using T = engines::InterpolationParam::Type;
        if (it->type == T::Choice) {
            job.params.options[key] = value;
        } else if (it->type == T::Boolean) {
            if (value == "true" || value == "1" || value == "yes") job.params.options[key] = true;
            else if (value == "false" || value == "0" || value == "no") job.params.options[key] = false;
            else {
                std::fprintf(stderr, "gwb grid data: --set %s expects true or false\n", key.c_str());
                return kUsage;
            }
        } else {
            auto d = parse_double(value);
            if (!d) {
                std::fprintf(stderr, "gwb grid data: --set %s expects a number, not '%s'\n", key.c_str(), value.c_str());
                return kUsage;
            }
            if (it->type == T::Integer && *d == std::floor(*d) && std::abs(*d) < 9e15)
                job.params.options[key] = static_cast<std::int64_t>(*d);
            else
                job.params.options[key] = *d;
        }
    }
    if (auto r = engines::resolve_interpolation_options(params, job.params.options); !r) {
        std::fprintf(stderr, "gwb grid data: %s\n", r.error().message.c_str());
        return kUsage;
    }
    if (!opt_num(*a, "--tmin", job.params.tmin, err)) return bad_option("gwb grid data", err);
    if (!opt_num(*a, "--tmax", job.params.tmax, err)) return bad_option("gwb grid data", err);
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    const ActiveSelection& act = p->active();
    auto ds = pick(*p, *a, "--dataset", ObjectKind::Dataset, act.dataset ? std::optional(act.dataset->id) : std::nullopt, err);
    auto g = ds ? pick(*p, *a, "--grid", ObjectKind::GridDef, act.grid ? std::optional(act.grid->id) : std::nullopt, err)
                : std::nullopt;
    if (!ds || !g) {
        std::fprintf(stderr, "gwb grid data: %s\n", err.c_str());
        return kBindError;
    }
    job.dataset = *ds;
    job.grid = *g;
    if (auto it = a->values.find("--variable"); it != a->values.end()) job.variable = it->second;
    else if (!act.variables.empty()) job.variable = act.variables.front();
    if (job.variable.empty()) {
        std::fprintf(stderr, "gwb grid data: give --variable\n");
        return kBindError;
    }
    if (auto it = a->values.find("--name"); it != a->values.end()) job.output_name = it->second;
    JobContext ctx;
    auto prepared = app::prepare_interpolation(*p, reg, job, ctx);
    auto run = app::commit_native(*p, job.service, std::move(prepared), project_executor(*p),
                                  app::interpolation_parameters_json(job));
    return finish(*p, *a, run);
}

int grid_main(const std::vector<std::string>& args) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        grid_help();
        return args.empty() ? kUsage : kOk;
    }
    std::string err;
    const std::string verb = args[0];
    if (verb == "data") return grid_data_main(std::vector<std::string>(args.begin() + 1, args.end()));
    if (verb == "methods") return grid_methods_main();
    if (verb != "list" && verb != "create") {
        std::fprintf(stderr, "gwb grid: unknown subcommand '%s'\n", verb.c_str());
        return kUsage;
    }
    auto a = parse_args(args, 1, {"--project", "--name", "--dataset", "--cell-size", "--counts", "--margin", "--def"},
                        {"--3d", "--activate", "--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb grid: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    if (verb == "list") {
        for (auto id : p->list(ObjectKind::GridDef)) {
            const GridDef* g = p->get(Ref<GridDef>{id});
            std::printf("%s  %-24s %lld x %lld x %lld  origin (%g, %g, %g)  cell (%g, %g, %g)%s\n",
                        id.to_string().c_str(), p->name_of(id).c_str(), static_cast<long long>(g->nx),
                        static_cast<long long>(g->ny), static_cast<long long>(g->nz), g->xmn, g->ymn, g->zmn, g->xsiz,
                        g->ysiz, g->zsiz,
                        p->active().grid && p->active().grid->id == id ? "  (active)" : "");
        }
        return kOk;
    }

    GridDef g;
    if (auto def = a->values.find("--def"); def != a->values.end()) {
        auto v = numbers(def->second, 9, 9);
        if (!v) {
            std::fprintf(stderr, "gwb grid: --def expects 9 numbers\n");
            return kUsage;
        }
        // N-58: node counts must be whole numbers in range before the cast.
        for (std::size_t i = 0; i < 3; ++i)
            if ((*v)[i] != std::floor((*v)[i]) || std::abs((*v)[i]) > 1e15) {
                std::fprintf(stderr, "gwb grid: --def node counts must be whole numbers\n");
                return kUsage;
            }
        g.nx = static_cast<std::int64_t>((*v)[0]);
        g.ny = static_cast<std::int64_t>((*v)[1]);
        g.nz = static_cast<std::int64_t>((*v)[2]);
        g.xmn = (*v)[3];
        g.ymn = (*v)[4];
        g.zmn = (*v)[5];
        g.xsiz = (*v)[6];
        g.ysiz = (*v)[7];
        g.zsiz = (*v)[8];
    } else {
        const auto active = p->active().dataset ? std::optional(p->active().dataset->id) : std::nullopt;
        auto ds_id = pick(*p, *a, "--dataset", ObjectKind::Dataset, active, err);
        if (!ds_id) {
            std::fprintf(stderr, "gwb grid: %s\n", err.c_str());
            return kBindError;
        }
        const Dataset* ds = p->get(Ref<Dataset>{*ds_id});
        if (!ds) {   // N-23
            std::fprintf(stderr, "gwb grid: --dataset does not name a dataset\n");
            return kBindError;
        }
        auto ext = app::dataset_extent(*ds);
        if (!ext) {
            std::fprintf(stderr, "gwb grid: %s\n", ext.error().message.c_str());
            return kBindError;
        }
        app::GridSpec spec;
        spec.three_d = a->flags.contains("--3d");
        if (!opt_num(*a, "--margin", spec.margin, err)) return bad_option("gwb grid", err);
        const bool cs = a->values.contains("--cell-size"), cn = a->values.contains("--counts");
        if (cs == cn) {
            std::fprintf(stderr, "gwb grid: give exactly one of --cell-size, --counts (or --def)\n");
            return kUsage;
        }
        if (cs) {
            auto v = numbers(a->values["--cell-size"], 1, 3);
            if (!v) {
                std::fprintf(stderr, "gwb grid: --cell-size expects 1 to 3 numbers\n");
                return kUsage;
            }
            spec.mode = app::GridSpec::Mode::CellSize;
            for (std::size_t i = 0; i < 3; ++i) spec.cell_size[i] = i < v->size() ? (*v)[i] : v->back();
        } else {
            auto v = parse_integers(a->values["--counts"], 2, 3);
            if (!v) {
                std::fprintf(stderr, "gwb grid: --counts expects 2 or 3 integers\n");
                return kUsage;
            }
            spec.mode = app::GridSpec::Mode::Counts;
            for (std::size_t i = 0; i < v->size(); ++i) spec.counts[i] = (*v)[i];
            if (v->size() == 3) spec.three_d = true;
        }
        auto made = app::grid_from_extent(*ext, spec);
        if (!made) {
            std::fprintf(stderr, "gwb grid: %s\n", made.error().message.c_str());
            return kBindError;
        }
        g = *made;   // no dependency on the dataset (E-G-2)
    }
    std::string name = a->values.contains("--name") ? a->values["--name"] : std::string();
    if (name.empty()) {
        char buf[96];
        std::snprintf(buf, sizeof buf, "grid %lldx%lldx%lld", static_cast<long long>(g.nx),
                      static_cast<long long>(g.ny), static_cast<long long>(g.nz));
        name = buf;
    }
    auto prepared = app::prepare_grid_def(*p, g, name);
    if (!prepared) {
        std::fprintf(stderr, "gwb grid: %s\n", prepared.error().message.c_str());
        return kBindError;
    }
    const ObjectId id = prepared->outputs.front();
    // A grid definition is an edit, not a computation: no run record (as in the GUI).
    if (auto r = p->execute(std::move(prepared->command)); !r) {
        std::fprintf(stderr, "gwb grid: %s\n", r.error().message.c_str());
        return kBindError;
    }
    if (a->flags.contains("--activate")) {
        ActiveSelection sel = p->active();
        sel.grid = Ref<GridDef>{id};
        p->set_active(sel);
    }
    std::printf("grid %s '%s': %lld x %lld x %lld, origin (%.10g, %.10g, %.10g), cell (%.10g, %.10g, %.10g)\n",
                id.to_string().c_str(), name.c_str(), static_cast<long long>(g.nx), static_cast<long long>(g.ny),
                static_cast<long long>(g.nz), g.xmn, g.ymn, g.zmn, g.xsiz, g.ysiz, g.zsiz);
    if (!a->flags.contains("--no-save"))
        if (auto s = p->save(); !s) {
            std::fprintf(stderr, "gwb: cannot save the project: %s\n", s.error().message.c_str());
            return kRunFailed;
        }
    return kOk;
}

// ---- krige -----------------------------------------------------------------------------------------
static void krige_help() {
    std::puts(
        "usage: gwb krige --project DIR [inputs] [options]\n"
        "inputs (default: the active selection):\n"
        "  --dataset NAME|ID  --variable COLUMN  --model NAME|ID  --grid NAME|ID\n"
        "options:\n"
        "  --service ID                 native.krige3d (default), gs.kriging2d or gslib.kt3d: one request,\n"
        "                               only the engine differs (options an engine cannot honour are\n"
        "                               refused or listed as run notes)\n"
        "  --type ok|sk|kt|ked|lvm  --mean M\n"
        "                               ordinary (default), simple kriging with mean M, kriging with a\n"
        "                               trend (universal kriging; needs --drift), external drift (ked) or\n"
        "                               simple kriging with a locally varying mean (lvm)\n"
        "  --drift TERMS                kt / ked drift terms, comma-separated from x,y,z,xx,yy,zz,xy,xz,yz\n"
        "                               (gs.kriging2d: x,y or x,y,xx,yy,xy)\n"
        "  --drift-grid NAME|ID         ked / lvm: Grid with the drift / local mean at the grid nodes\n"
        "  --drift-dataset NAME|ID      ... or a Dataset whose rows are the grid nodes (x fastest)\n"
        "  --drift-band NAME            band of --drift-grid (default \"drift\", else the first) or column\n"
        "                               of --drift-dataset (required)\n"
        "  --drift-column COLUMN        column of --dataset with the drift at the data (default: the drift\n"
        "                               grid sampled at the data); recorded, a change makes the grid stale\n"
        "  --tmin T  --tmax T           trimming limits: data outside are ignored\n"
        "  --radii A[,B[,C]]            search radii; radii not given come from the model's longest\n"
        "                               bounded structure (as in the Krige dialog)\n"
        "  --search-angles A,B,C        search angles (GSLIB sang1..3; default: that structure's angles)\n"
        "  --ndmin N  --ndmax N  --noct N   data per estimate (1, 16, 0)\n"
        "  --disc NX,NY,NZ              block discretisation (1,1,1 = points)\n"
        "  --block-rule gauss-legendre|surfer\n"
        "                               block weights of gs.kriging2d: gauss-legendre (default, Gridding\n"
        "                               Studio) or surfer (reproduces Surfer's block grids); native.krige3d\n"
        "                               ignores it\n"
        "  --stddev                     band \"stddev\" instead of \"variance\"\n"
        "  --stddev-convention surfer|noise-free\n"
        "                               surfer: the error nugget is added to point variances;\n"
        "                               noise-free: Gridding Studio / GSLIB convention\n"
        "                               (default: the project setting, gwb project settings)\n"
        "  --fold-error-nugget          GSLIB engines: write the error nugget into c0 (default: the\n"
        "                               project setting)\n"
        "  --xvalid                     leave-one-out cross-validation instead of a grid\n"
        "  --gslib-bin DIR  --schemas DIR   GSLIB executables / schemas of gslib.kt3d\n"
        "  --name NAME  --no-save");
}

int krige_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        krige_help();
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0,
                        {"--project", "--dataset", "--variable", "--model", "--grid", "--service", "--type", "--mean",
                         "--drift", "--drift-grid", "--drift-dataset", "--drift-band", "--drift-column",
                         "--tmin", "--tmax", "--radii", "--search-angles", "--ndmin", "--ndmax", "--noct", "--disc", "--block-rule",
                         "--stddev-convention", "--name", "--gslib-bin", "--schemas"},
                        {"--stddev", "--xvalid", "--no-save", "--fold-error-nugget"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb krige: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    const ActiveSelection& act = p->active();
    app::KrigeJob job;
    auto ds = pick(*p, *a, "--dataset", ObjectKind::Dataset, act.dataset ? std::optional(act.dataset->id) : std::nullopt, err);
    auto m = pick(*p, *a, "--model", ObjectKind::VariogramModel, act.model ? std::optional(act.model->id) : std::nullopt, err);
    std::optional<ObjectId> g;
    const bool xvalid = a->flags.contains("--xvalid");
    if (!xvalid || a->values.contains("--grid"))
        g = pick(*p, *a, "--grid", ObjectKind::GridDef, act.grid ? std::optional(act.grid->id) : std::nullopt, err);
    else if (act.grid)
        g = act.grid->id;
    // N-57: an explicit --grid must resolve, also with --xvalid.
    const bool need_grid = !xvalid || a->values.contains("--grid");
    if (!ds || !m || (need_grid && !g)) {
        std::fprintf(stderr, "gwb krige: %s\n", err.c_str());
        return kBindError;
    }
    job.dataset = *ds;
    job.model = *m;
    if (g) job.grid = *g;
    if (auto it = a->values.find("--variable"); it != a->values.end()) job.variable = it->second;
    else if (!act.variables.empty()) job.variable = act.variables.front();
    if (job.variable.empty()) {
        std::fprintf(stderr, "gwb krige: give --variable\n");
        return kBindError;
    }
    if (auto it = a->values.find("--service"); it != a->values.end()) job.service = it->second;
    auto& kp = job.params;
    app::apply_project_settings(*p, kp);   // the Project is the single source (fix round B)
    if (auto it = a->values.find("--type"); it != a->values.end()) {
        const auto t = app::parse_krige_type(it->second);
        if (!t) {
            std::fprintf(stderr, "gwb krige: --type is ok, sk, kt, ked or lvm\n");
            return kUsage;
        }
        kp.type = *t;
    }
    // services M10: external drift / locally varying mean source.
    const bool drift_type = app::needs_drift_input(kp.type);
    for (const char* o : {"--drift-grid", "--drift-dataset", "--drift-band", "--drift-column"})
        if (a->values.contains(o) && !drift_type) return bad_option("gwb krige", std::string(o) + " needs --type ked or lvm");
    if (a->values.contains("--drift-grid") && a->values.contains("--drift-dataset"))
        return bad_option("gwb krige", "give --drift-grid or --drift-dataset, not both");
    if (a->values.contains("--drift-grid") || a->values.contains("--drift-dataset")) {
        const bool grid_src = a->values.contains("--drift-grid");
        auto d = pick(*p, *a, grid_src ? "--drift-grid" : "--drift-dataset",
                      grid_src ? ObjectKind::Grid : ObjectKind::Dataset, std::nullopt, err);
        if (!d) {
            std::fprintf(stderr, "gwb krige: %s\n", err.c_str());
            return kBindError;
        }
        job.drift = *d;
    } else if (drift_type && !(xvalid && a->values.contains("--drift-column"))) {
        return bad_option("gwb krige", std::string("--type ") + app::krige_type_cli_name(kp.type) +
                                           " needs --drift-grid or --drift-dataset (the values at the grid nodes)");
    }
    if (auto it = a->values.find("--drift-band"); it != a->values.end()) job.drift_band = it->second;
    if (auto it = a->values.find("--drift-column"); it != a->values.end()) kp.external_drift_variable = it->second;
    if (auto it = a->values.find("--drift"); it != a->values.end()) {
        if (kp.type != engines::KrigeParams::Type::UniversalDrift && kp.type != engines::KrigeParams::Type::ExternalDrift)
            return bad_option("gwb krige", "--drift needs --type kt or ked");
        static constexpr const char* kTerms[] = {"x", "y", "z", "xx", "yy", "zz", "xy", "xz", "yz"};
        std::size_t pos = 0;
        const std::string& v = it->second;
        while (pos <= v.size()) {
            auto c = v.find(',', pos);
            if (c == std::string::npos) c = v.size();
            const std::string t = v.substr(pos, c - pos);
            bool known = false;
            for (std::size_t i = 0; i < 9; ++i)
                if (t == kTerms[i]) known = kp.drift_terms[i] = true;
            if (!known) return bad_option("gwb krige", "--drift: unknown term '" + t + "' (x,y,z,xx,yy,zz,xy,xz,yz)");
            pos = c + 1;
        }
    }
    if (kp.type == engines::KrigeParams::Type::UniversalDrift &&
        std::none_of(kp.drift_terms.begin(), kp.drift_terms.end(), [](bool b) { return b; }))
        return bad_option("gwb krige", "--type kt needs --drift");
    if (!opt_num(*a, "--tmin", kp.tmin, err)) return bad_option("gwb krige", err);
    if (!opt_num(*a, "--tmax", kp.tmax, err)) return bad_option("gwb krige", err);
    if (!opt_num(*a, "--mean", kp.simple_mean, err)) return bad_option("gwb krige", err);
    kp.search.radii = {0.0, 0.0, 0.0};
    if (auto it = a->values.find("--radii"); it != a->values.end()) {
        auto v = numbers(it->second, 1, 3);
        if (!v) {
            std::fprintf(stderr, "gwb krige: --radii expects 1 to 3 numbers\n");
            return kUsage;
        }
        for (std::size_t i = 0; i < 3; ++i) kp.search.radii[i] = i < v->size() ? (*v)[i] : 0.0;
    }
    bool keep_angles = false;
    if (auto it = a->values.find("--search-angles"); it != a->values.end()) {
        auto v = numbers(it->second, 3, 3);
        if (!v) {
            std::fprintf(stderr, "gwb krige: --search-angles expects 3 numbers\n");
            return kUsage;
        }
        for (std::size_t i = 0; i < 3; ++i) kp.search.angles[i] = (*v)[i];
        keep_angles = true;
    }
    if (a->flags.contains("--fold-error-nugget")) kp.fold_error_nugget = true;
    kp.search.min_data = 1;
    kp.search.max_data = 16;
    if (!opt_int(*a, "--ndmin", kp.search.min_data, err)) return bad_option("gwb krige", err);
    if (!opt_int(*a, "--ndmax", kp.search.max_data, err)) return bad_option("gwb krige", err);
    if (!opt_int(*a, "--noct", kp.search.max_per_octant, err)) return bad_option("gwb krige", err);
    if (auto it = a->values.find("--disc"); it != a->values.end()) {
        auto v = parse_integers(it->second, 3, 3);
        if (!v || (*v)[0] < 1 || (*v)[1] < 1 || (*v)[2] < 1 || (*v)[0] > 1000 || (*v)[1] > 1000 || (*v)[2] > 1000) {
            std::fprintf(stderr, "gwb krige: --disc expects 3 integers from 1 to 1000\n");
            return kUsage;
        }
        for (std::size_t i = 0; i < 3; ++i) kp.block_discretization[i] = static_cast<int>((*v)[i]);
    }
    if (auto it = a->values.find("--block-rule"); it != a->values.end()) {
        auto rule = app::parse_block_rule(it->second);
        if (!rule) {
            std::fprintf(stderr, "gwb krige: --block-rule is gauss-legendre or surfer\n");
            return kUsage;
        }
        kp.block_rule = *rule;
    }
    kp.report_stddev = a->flags.contains("--stddev");
    if (auto it = a->values.find("--stddev-convention"); it != a->values.end()) {
        if (it->second == "surfer") kp.variance_includes_error_nugget = true;
        else if (it->second == "noise-free" || it->second == "gs" || it->second == "gslib")
            kp.variance_includes_error_nugget = false;
        else {
            std::fprintf(stderr, "gwb krige: --stddev-convention is surfer or noise-free\n");
            return kUsage;
        }
    }
    if (const auto* vm = p->get(Ref<VariogramModel>{job.model})) app::fill_search_from_model(kp.search, *vm, keep_angles);
    if (auto it = a->values.find("--name"); it != a->values.end()) job.output_name = it->second;

    // Review M7: the GUI runner's three steps (snapshot, compute, commit), here on one thread.
    JobContext ctx;
    auto& reg = registry(service_options(*a));
    auto snap = app::snapshot_krige(*p, reg, job, xvalid);
    if (!snap) {
        auto run = app::commit_native(*p, job.service, snap.error(), project_executor(*p),
                                      app::krige_parameters_json(job));
        return finish(*p, *a, run);
    }
    auto run = app::commit_krige(*p, *snap, app::compute_krige(*snap, ctx), project_executor(*p));
    return finish(*p, *a, run);
}

// ---- declus ----------------------------------------------------------------------------------------
int declus_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        std::puts(
            "usage: gwb declus --project DIR [--dataset NAME|ID] [--variable COLUMN] [--method cell|polygon]\n"
            "                  [--name WEIGHTSET] [--ncell N] [--cmin C] [--cmax C] [--noff N]\n"
            "                  [--anis-y R] [--anis-z R] [--maximize] [--cell-size C] [--no-save]\n"
            "  Adds a weight set (mean 1) to the dataset and a declustering summary (vw.declus.cell /\n"
            "  vw.declus.polygon). Cell defaults are GSLIB declus's (24 sizes from 1 to 25, 8 offsets, minimum mean).");
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0,
                        {"--project", "--dataset", "--variable", "--method", "--name", "--ncell", "--cmin", "--cmax",
                         "--noff", "--anis-y", "--anis-z", "--cell-size"},
                        {"--maximize", "--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb declus: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    const ActiveSelection& act = p->active();
    auto ds = pick(*p, *a, "--dataset", ObjectKind::Dataset, act.dataset ? std::optional(act.dataset->id) : std::nullopt, err);
    if (!ds) {
        std::fprintf(stderr, "gwb declus: %s\n", err.c_str());
        return kBindError;
    }
    engines::DeclusParams dp;
    if (auto it = a->values.find("--variable"); it != a->values.end()) dp.variable = it->second;
    else if (!act.variables.empty()) dp.variable = act.variables.front();
    if (dp.variable.empty()) {
        std::fprintf(stderr, "gwb declus: give --variable\n");
        return kBindError;
    }
    std::string service(engines::ids::kCellDeclus);
    if (auto it = a->values.find("--method"); it != a->values.end()) {
        if (it->second == "polygon") {
            dp.method = engines::DeclusParams::Method::Polygon;
            service = std::string(engines::ids::kPolygonDeclus);
        } else if (it->second != "cell") {
            std::fprintf(stderr, "gwb declus: --method is cell or polygon\n");
            return kUsage;
        }
    }
    if (auto it = a->values.find("--name"); it != a->values.end()) dp.weight_set_name = it->second;
    if (!opt_int(*a, "--ncell", dp.ncell, err)) return bad_option("gwb declus", err);
    if (!opt_num(*a, "--cmin", dp.cmin, err)) return bad_option("gwb declus", err);
    if (!opt_num(*a, "--cmax", dp.cmax, err)) return bad_option("gwb declus", err);
    if (!opt_int(*a, "--noff", dp.noff, err)) return bad_option("gwb declus", err);
    if (!opt_num(*a, "--anis-y", dp.anis_y, err)) return bad_option("gwb declus", err);
    if (!opt_num(*a, "--anis-z", dp.anis_z, err)) return bad_option("gwb declus", err);
    if (!opt_num(*a, "--cell-size", dp.fixed_cell_size, err)) return bad_option("gwb declus", err);
    dp.minimize_mean = !a->flags.contains("--maximize");
    JobContext ctx;
    auto prepared = app::prepare_declustering(*p, registry(), service, *ds, dp, ctx);
    auto run = app::commit_native(*p, service, std::move(prepared), project_executor(*p),
                                  nlohmann::json{{"variable", dp.variable}});
    return finish(*p, *a, run);
}

// ---- nscore ----------------------------------------------------------------------------------------
int nscore_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        std::puts(
            "usage: gwb nscore --project DIR [--dataset NAME|ID] [--variable COLUMN] [--weights WEIGHTSET]\n"
            "                  [--column NAME] [--zmin Z] [--zmax Z] [--ltail 1|2] [--ltpar P]\n"
            "                  [--utail 1|2|4] [--utpar P] [--unweighted] [--no-save]\n"
            "  Adds a normal-score column to the dataset and a transform table (vw.nscore) that GSLIB\n"
            "  forms and native SGSIM use for the back-transform. Default weight set: the active one\n"
            "  (--unweighted: equal weights).");
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0,
                        {"--project", "--dataset", "--variable", "--weights", "--column", "--zmin", "--zmax", "--ltail",
                         "--ltpar", "--utail", "--utpar"},
                        {"--no-save", "--unweighted"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb nscore: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    const ActiveSelection& act = p->active();
    auto ds = pick(*p, *a, "--dataset", ObjectKind::Dataset, act.dataset ? std::optional(act.dataset->id) : std::nullopt, err);
    if (!ds) {
        std::fprintf(stderr, "gwb nscore: %s\n", err.c_str());
        return kBindError;
    }
    engines::NscoreParams np;
    if (auto it = a->values.find("--variable"); it != a->values.end()) np.variable = it->second;
    else if (!act.variables.empty()) np.variable = act.variables.front();
    if (np.variable.empty()) {
        std::fprintf(stderr, "gwb nscore: give --variable\n");
        return kBindError;
    }
    if (auto it = a->values.find("--weights"); it != a->values.end()) np.weight_set = it->second;
    else if (!a->flags.contains("--unweighted") && act.weight_set && act.dataset && act.dataset->id == *ds)
        np.weight_set = act.weight_set;
    if (auto it = a->values.find("--column"); it != a->values.end()) np.output_column = it->second;
    if (!opt_num(*a, "--zmin", np.zmin, err)) return bad_option("gwb nscore", err);
    if (!opt_num(*a, "--zmax", np.zmax, err)) return bad_option("gwb nscore", err);
    if (!opt_int(*a, "--ltail", np.lower.option, err)) return bad_option("gwb nscore", err);
    if (!opt_num(*a, "--ltpar", np.lower.param, err)) return bad_option("gwb nscore", err);
    if (!opt_int(*a, "--utail", np.upper.option, err)) return bad_option("gwb nscore", err);
    if (!opt_num(*a, "--utpar", np.upper.param, err)) return bad_option("gwb nscore", err);
    JobContext ctx;
    const std::string service(engines::ids::kNormalScore);
    auto prepared = app::prepare_normal_score(*p, registry(), service, *ds, np, ctx);
    auto run = app::commit_native(*p, service, std::move(prepared), project_executor(*p),
                                  nlohmann::json{{"variable", np.variable}});
    return finish(*p, *a, run);
}

// ---- export ---------------------------------------------------------------------------------------
int export_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        std::puts(
            "usage: gwb export --project DIR --grid NAME|ID --out FILE [--band NAME]\n"
            "  Writes a Grid object. Format from the extension: .dat/.gslib/.out (GeoEAS, every band,\n"
            "  2D or 3D), .grd (Surfer 7), .tif (GeoTIFF), .asc (ESRI ASCII), .vtk (VTK); the last four\n"
            "  take one band (default: the first) of a 2D grid. Empty nodes are written as blanks.");
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0, {"--project", "--grid", "--out", "--band"}, {}, err);
    if (!a) {
        std::fprintf(stderr, "gwb export: %s\n", err.c_str());
        return kUsage;
    }
    if (!a->values.contains("--grid") || !a->values.contains("--out")) {
        std::fprintf(stderr, "gwb export: --grid and --out are required\n");
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    auto id = resolve(*p, ObjectKind::Grid, a->values["--grid"]);
    const Grid* g = id ? p->get(Ref<Grid>{*id}) : nullptr;
    if (!g) {
        std::fprintf(stderr, "gwb export: no grid '%s'\n", a->values["--grid"].c_str());
        return kBindError;
    }
    const std::string band = a->values.contains("--band") ? a->values["--band"] : std::string();
    if (auto r = app::export_grid(*g, fs::path(a->values["--out"]), band); !r) {
        std::fprintf(stderr, "gwb export: %s\n", r.error().message.c_str());
        return kRunFailed;
    }
    std::printf("wrote %s\n", a->values["--out"].c_str());
    return kOk;
}

// ---- project stale / rerun-stale ----------------------------------------------------------------
// ---- project settings (fix round B) ---------------------------------------------------------------
static void print_settings(const ModellingSettings& st) {
    std::printf("sill policy: %s\n", std::string(sill_policy_name(st.sill_policy)).c_str());
    std::printf("fold error nugget: %s\n", st.fold_error_nugget ? "on" : "off");
    if (st.fixed_seed) std::printf("seed: fixed %lld\n", static_cast<long long>(*st.fixed_seed));
    else std::puts("seed: project sequence");
    std::printf("std-dev convention: %s\n", st.variance_includes_error_nugget ? "surfer" : "noise-free");
    std::printf("angles shown as: %s\n", st.azimuth_angles ? "azimuth" : "variowin");
}

int project_settings_main(const std::vector<std::string>& args) {
    std::string err;
    auto a = parse_args(args, 1,
                        {"--project", "--sill-policy", "--fold-error-nugget", "--seed", "--stddev-convention", "--angles"},
                        {"--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb project settings: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    ModellingSettings st = p->settings();
    auto bad = [](const char* what) {
        std::fprintf(stderr, "gwb project settings: %s\n", what);
        return kUsage;
    };
    if (auto it = a->values.find("--sill-policy"); it != a->values.end()) {
        auto v = sill_policy_from_name(it->second);
        if (!v) return bad("--sill-policy is require, rescale or as-is");
        st.sill_policy = *v;
    }
    if (auto it = a->values.find("--fold-error-nugget"); it != a->values.end()) {
        if (it->second != "on" && it->second != "off") return bad("--fold-error-nugget is on or off");
        st.fold_error_nugget = it->second == "on";
    }
    if (auto it = a->values.find("--seed"); it != a->values.end()) {
        if (it->second == "sequence") st.fixed_seed.reset();
        else {
            char* end = nullptr;
            const long long v = std::strtoll(it->second.c_str(), &end, 10);
            if (!end || *end != '\0' || v <= 0) return bad("--seed is a positive integer or 'sequence'");
            st.fixed_seed = v;
        }
    }
    if (auto it = a->values.find("--stddev-convention"); it != a->values.end()) {
        if (it->second == "surfer") st.variance_includes_error_nugget = true;
        else if (it->second == "noise-free") st.variance_includes_error_nugget = false;
        else return bad("--stddev-convention is surfer or noise-free");
    }
    if (auto it = a->values.find("--angles"); it != a->values.end()) {
        if (it->second == "azimuth") st.azimuth_angles = true;
        else if (it->second == "variowin") st.azimuth_angles = false;
        else return bad("--angles is variowin or azimuth");
    }
    const bool changed = !(st == p->settings());
    p->set_settings(st);
    print_settings(p->settings());
    if (changed && !a->flags.contains("--no-save"))
        if (auto r = p->save(); !r) {
            std::fprintf(stderr, "gwb: cannot save the project: %s\n", r.error().message.c_str());
            return kRunFailed;
        }
    return kOk;
}

// ---- simulate (fix round B: one request for native.* and gslib.*) ------------------------------
static void simulate_help() {
    std::puts(
        "usage: gwb simulate --project DIR [inputs] [options]\n"
        "inputs (default: the active selection):\n"
        "  --dataset NAME|ID  --variable COLUMN  --grid NAME|ID  --weights NAME\n"
        "  --model NAME|ID (SGSIM)  --indicator-models NAME|ID (SISIM)  --transform NAME|ID (SGSIM)\n"
        "options:\n"
        "  --service ID                 native.sgsim (default), native.sisim, gslib.sgsim or gslib.sisim\n"
        "  --realizations N  --seed S   (default 1; seed: the project setting / seed sequence)\n"
        "  --type sk|ok  --mean M       simple (default) or ordinary kriging\n"
        "  --radii A[,B[,C]]  --search-angles A,B,C   as gwb krige (from the model when not given)\n"
        "  --ndmin N  --ndmax N  --noct N  --nodmax N  --mgrid N\n"
        "  --no-assign                  do not assign data to nodes\n"
        "  --no-back-transform          SGSIM: keep normal scores\n"
        "  --categorical                SISIM: categorical variable\n"
        "  --sill-policy require|rescale|as-is  --fold-error-nugget   (default: the project settings)\n"
        "  --gslib-bin DIR  --schemas DIR   GSLIB executables / schemas of gslib.sgsim / gslib.sisim\n"
        "  --name NAME  --no-save");
}

int simulate_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        simulate_help();
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0,
                        {"--project", "--dataset", "--variable", "--grid", "--weights", "--model", "--indicator-models",
                         "--transform", "--service", "--realizations", "--seed", "--type", "--mean", "--radii",
                         "--search-angles", "--ndmin", "--ndmax", "--noct", "--nodmax", "--mgrid", "--sill-policy",
                         "--name", "--gslib-bin", "--schemas"},
                        {"--no-assign", "--no-back-transform", "--categorical", "--fold-error-nugget", "--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb simulate: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    const ActiveSelection& act = p->active();
    app::SimJob job;
    if (auto it = a->values.find("--service"); it != a->values.end()) job.service = it->second;
    const bool sgs = job.service == engines::ids::kSgsim || job.service == engines::ids::kGslibSgsim;
    auto ds = pick(*p, *a, "--dataset", ObjectKind::Dataset, act.dataset ? std::optional(act.dataset->id) : std::nullopt, err);
    auto g = pick(*p, *a, "--grid", ObjectKind::GridDef, act.grid ? std::optional(act.grid->id) : std::nullopt, err);
    std::optional<ObjectId> m, ims, tr;
    if (sgs) m = pick(*p, *a, "--model", ObjectKind::VariogramModel, act.model ? std::optional(act.model->id) : std::nullopt, err);
    else
        ims = pick(*p, *a, "--indicator-models", ObjectKind::IndicatorModelSet,
                   act.indicator_models ? std::optional(act.indicator_models->id) : std::nullopt, err);
    if (!ds || !g || (sgs ? !m : !ims)) {
        std::fprintf(stderr, "gwb simulate: %s\n", err.c_str());
        return kBindError;
    }
    if (sgs && a->values.contains("--transform")) {
        tr = pick(*p, *a, "--transform", ObjectKind::TransformTable, std::nullopt, err);
        if (!tr) {
            std::fprintf(stderr, "gwb simulate: %s\n", err.c_str());
            return kBindError;
        }
    }
    job.dataset = *ds;
    job.grid = *g;
    job.model = m;
    job.indicator_models = ims;
    job.transform = tr;
    if (auto it = a->values.find("--variable"); it != a->values.end()) job.variable = it->second;
    else if (!act.variables.empty()) job.variable = act.variables.front();
    if (job.variable.empty()) {
        std::fprintf(stderr, "gwb simulate: give --variable\n");
        return kBindError;
    }
    auto& sp = job.params;
    app::apply_project_settings(*p, sp);
    sp.method = sgs ? engines::SimParams::Method::SequentialGaussian : engines::SimParams::Method::SequentialIndicator;
    sp.kriging.type = engines::KrigeParams::Type::Simple;
    if (auto it = a->values.find("--type"); it != a->values.end()) {
        if (it->second == "ok") sp.kriging.type = engines::KrigeParams::Type::Ordinary;
        else if (it->second != "sk") {
            std::fprintf(stderr, "gwb simulate: --type is sk or ok\n");
            return kUsage;
        }
    }
    if (!opt_num(*a, "--mean", sp.kriging.simple_mean, err)) return bad_option("gwb simulate", err);
    auto& se = sp.kriging.search;
    se.radii = {0.0, 0.0, 0.0};
    if (auto it = a->values.find("--radii"); it != a->values.end()) {
        auto v = numbers(it->second, 1, 3);
        if (!v) {
            std::fprintf(stderr, "gwb simulate: --radii expects 1 to 3 numbers\n");
            return kUsage;
        }
        for (std::size_t i = 0; i < 3; ++i) se.radii[i] = i < v->size() ? (*v)[i] : 0.0;
    }
    bool keep_angles = false;
    if (auto it = a->values.find("--search-angles"); it != a->values.end()) {
        auto v = numbers(it->second, 3, 3);
        if (!v) {
            std::fprintf(stderr, "gwb simulate: --search-angles expects 3 numbers\n");
            return kUsage;
        }
        for (std::size_t i = 0; i < 3; ++i) se.angles[i] = (*v)[i];
        keep_angles = true;
    }
    se.min_data = 0;
    se.max_data = 16;
    if (!opt_int(*a, "--ndmin", se.min_data, err)) return bad_option("gwb simulate", err);
    if (!opt_int(*a, "--ndmax", se.max_data, err)) return bad_option("gwb simulate", err);
    if (!opt_int(*a, "--noct", se.max_per_octant, err)) return bad_option("gwb simulate", err);
    if (!opt_int(*a, "--nodmax", sp.max_previous_nodes, err)) return bad_option("gwb simulate", err);
    if (!opt_int(*a, "--mgrid", sp.multiple_grid_levels, err)) return bad_option("gwb simulate", err);
    if (auto it = a->values.find("--realizations"); it != a->values.end()) {
        auto n = parse_int<std::int64_t>(it->second, 1, 100000);
        if (!n) return bad_option("gwb simulate", "--realizations expects an integer from 1 to 100000");
        sp.realizations = *n;
    }
    if (auto it = a->values.find("--weights"); it != a->values.end()) sp.weight_set = it->second;
    sp.assign_data_to_nodes = !a->flags.contains("--no-assign");
    sp.back_transform = !a->flags.contains("--no-back-transform");
    sp.categorical = !sgs && a->flags.contains("--categorical");
    if (auto it = a->values.find("--sill-policy"); it != a->values.end()) {
        auto v = sill_policy_from_name(it->second);
        if (!v) {
            std::fprintf(stderr, "gwb simulate: --sill-policy is require, rescale or as-is\n");
            return kUsage;
        }
        sp.sill_policy = *v;
    }
    if (a->flags.contains("--fold-error-nugget")) sp.kriging.fold_error_nugget = true;
    // Search from the model(s): one rule (gw/engines/search.hpp).
    std::vector<const VariogramModel*> models;
    if (m) models.push_back(p->get(Ref<VariogramModel>{*m}));
    if (ims)
        if (const auto* set = p->get(Ref<IndicatorModelSet>{*ims}))
            for (const auto& mm : set->models) models.push_back(&mm);
    (void)engines::fill_search_from_models(se, models, keep_angles);
    if (auto it = a->values.find("--seed"); it != a->values.end()) {
        auto v = parse_int<std::int64_t>(it->second, 1);
        if (!v) return bad_option("gwb simulate", "--seed expects a positive integer");
        sp.seed = *v;
    } else {
        sp.seed = p->draw_seed();
    }
    if (auto it = a->values.find("--name"); it != a->values.end()) job.output_name = it->second;
    JobContext ctx;
    auto run = app::run_simulation(*p, registry(service_options(*a)), job, project_executor(*p), ctx);
    return finish(*p, *a, run);
}

// ---- vario / fit (E-D-3: the Variogram Studio's computations as recorded runs) -------------------
namespace {

std::optional<Estimator> estimator_of(const std::string& s) {
    if (s == "semivariogram") return Estimator::Semivariogram;
    if (s == "cross-semivariogram") return Estimator::CrossSemivariogram;
    if (s == "covariance") return Estimator::Covariance;
    if (s == "correlogram") return Estimator::Correlogram;
    if (s == "general-relative") return Estimator::GeneralRelative;
    if (s == "pairwise-relative") return Estimator::PairwiseRelative;
    if (s == "logarithmic") return Estimator::Logarithmic;
    if (s == "madogram") return Estimator::Madogram;
    if (s == "indicator") return Estimator::Indicator;
    if (s == "standardized") return Estimator::StandardizedSemivariogram;
    return std::nullopt;
}

// "AZ,AZTOL[,BANDH[,DIP,DIPTOL[,BANDV]]]" directions separated by ';'.
std::optional<std::vector<Direction3>> directions_of(const std::string& s) {
    std::vector<Direction3> out;
    std::size_t pos = 0;
    while (pos <= s.size()) {
        auto c = s.find(';', pos);
        if (c == std::string::npos) c = s.size();
        auto v = numbers(s.substr(pos, c - pos), 2, 6);
        if (!v || v->size() == 4) return std::nullopt;
        Direction3 d;
        d.azimuth = (*v)[0];
        d.az_tol = (*v)[1];
        if (v->size() > 2) d.bandh = (*v)[2];
        if (v->size() > 4) {
            d.dip = (*v)[3];
            d.dip_tol = (*v)[4];
        }
        if (v->size() > 5) d.bandv = (*v)[5];
        out.push_back(d);
        pos = c + 1;
    }
    return out;
}

std::string unique_object_name(const Project& p, ObjectKind kind, const std::string& want) {
    std::vector<std::string> taken;
    for (ObjectId id : p.list(kind)) taken.push_back(p.name_of(id));
    return app::unique_name(taken, want);
}

}  // namespace

static void vario_help() {
    std::puts(
        "usage: gwb vario --project DIR [inputs] [options]\n"
        "  Experimental variogram (or, with --map, a variogram map) of the dataset through a registered\n"
        "  engine; the result and its RunRecord are written like the Variogram Studio's (re-runnable).\n"
        "inputs (default: the active selection):\n"
        "  --dataset NAME|ID  --variable COLUMN[,TAIL]   (TAIL: cross variogram)\n"
        "options:\n"
        "  --service ID              vw.directional (default), gs.polar_grid, native.gridded, gslib.gamv;\n"
        "                            with --map: gs.polar_grid.map (default), gslib.varmap\n"
        "  --lag L  --nlags N        lag spacing (default: half the data extent's diagonal / N) and count (10)\n"
        "  --lag-tol T               lag tolerance (default L/2)\n"
        "  --directions AZ,AZTOL[,BANDH[,DIP,DIPTOL[,BANDV]]][;...]\n"
        "                            GSLIB directions (default: one omnidirectional curve)\n"
        "  --estimator NAME          semivariogram (default), cross-semivariogram, covariance, correlogram,\n"
        "                            general-relative, pairwise-relative, logarithmic, madogram, indicator,\n"
        "                            standardized\n"
        "  --cutoff C                indicator cutoff\n"
        "  --weights SET             declustering weight set (default: the active one, if any)\n"
        "  --tmin T  --tmax T        trimming limits\n"
        "  --standardize             standardise the sill (GSLIB isill = 1)\n"
        "  --sectors N               polar grid angular sectors (0 = engine default)\n"
        "  --map                     a variogram map instead of curves\n"
        "  --gslib-bin DIR  --schemas DIR   GSLIB executables / schemas (gslib.gamv, gslib.varmap)\n"
        "  --name NAME  --no-save");
}

int vario_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        vario_help();
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0,
                        {"--project", "--dataset", "--variable", "--service", "--lag", "--nlags", "--lag-tol",
                         "--directions", "--estimator", "--cutoff", "--weights", "--tmin", "--tmax", "--sectors",
                         "--name", "--gslib-bin", "--schemas"},
                        {"--standardize", "--map", "--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb vario: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    const ActiveSelection& act = p->active();
    auto ds = pick(*p, *a, "--dataset", ObjectKind::Dataset, act.dataset ? std::optional(act.dataset->id) : std::nullopt, err);
    if (!ds) {
        std::fprintf(stderr, "gwb vario: %s\n", err.c_str());
        return kBindError;
    }
    const bool map = a->flags.contains("--map");
    engines::ExpVarParams ep;
    engines::VariablePair vp;
    if (auto it = a->values.find("--variable"); it != a->values.end()) {
        const auto c = it->second.find(',');
        vp.head = it->second.substr(0, c);
        vp.tail = c == std::string::npos ? vp.head : it->second.substr(c + 1);
    } else if (!act.variables.empty()) {
        vp.head = vp.tail = act.variables.front();
    }
    if (vp.head.empty()) {
        std::fprintf(stderr, "gwb vario: give --variable\n");
        return kBindError;
    }
    if (vp.head != vp.tail) vp.est = Estimator::CrossSemivariogram;
    if (auto it = a->values.find("--estimator"); it != a->values.end()) {
        auto e = estimator_of(it->second);
        if (!e) {
            std::fprintf(stderr, "gwb vario: unknown --estimator '%s'\n", it->second.c_str());
            return kUsage;
        }
        vp.est = *e;
    }
    if (!opt_num(*a, "--cutoff", vp.cutoff, err)) return bad_option("gwb vario", err);
    ep.variables = {vp};
    if (!opt_int(*a, "--nlags", ep.nlags, err)) return bad_option("gwb vario", err);
    if (ep.nlags < 1 || ep.nlags > 10000) return bad_option("gwb vario", "--nlags must be 1 to 10000");
    double lag = 0.0;
    if (!opt_num(*a, "--lag", lag, err)) return bad_option("gwb vario", err);
    if (a->values.contains("--lag") && lag <= 0.0) return bad_option("gwb vario", "--lag must be > 0");
    if (lag <= 0.0) {   // half the extent's diagonal over the lags
        const Dataset* d = p->get(Ref<Dataset>{*ds});
        auto e = d ? app::dataset_extent(*d) : Result<app::Extent3>(make_error(ErrorCode::InvalidArgument, "no dataset"));
        if (e) {
            const double dx = e->max[0] - e->min[0], dy = e->max[1] - e->min[1], dz = e->max[2] - e->min[2];
            lag = 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz) / ep.nlags;
        }
        if (!(lag > 0.0)) {
            std::fprintf(stderr, "gwb vario: give --lag (the dataset has no extent)\n");
            return kBindError;
        }
    }
    ep.lag_spacing = lag;
    ep.lag_tol = 0.5 * lag;
    if (!opt_num(*a, "--lag-tol", ep.lag_tol, err)) return bad_option("gwb vario", err);
    if (auto it = a->values.find("--directions"); it != a->values.end()) {
        auto d = directions_of(it->second);
        if (!d) {
            std::fprintf(stderr, "gwb vario: --directions expects AZ,AZTOL[,BANDH[,DIP,DIPTOL[,BANDV]]] per direction, "
                                 "separated by ';'\n");
            return kUsage;
        }
        ep.directions = std::move(*d);
    } else if (!map) {
        ep.directions = {Direction3{}};   // omnidirectional
    }
    if (auto it = a->values.find("--weights"); it != a->values.end()) ep.weight_set = it->second;
    else if (act.weight_set) ep.weight_set = act.weight_set;
    if (!opt_num(*a, "--tmin", ep.tmin, err)) return bad_option("gwb vario", err);
    if (!opt_num(*a, "--tmax", ep.tmax, err)) return bad_option("gwb vario", err);
    ep.standardize_sill = a->flags.contains("--standardize");
    if (!opt_int(*a, "--sectors", ep.polar_angle_sectors, err)) return bad_option("gwb vario", err);

    auto& reg = registry(service_options(*a));
    const auto kind = map ? engines::ServiceKind::VariogramMapEngine : engines::ServiceKind::ExperimentalEngine;
    std::string service = map ? std::string(engines::ids::kPolarGridMap) : std::string(engines::ids::kDirectional);
    if (auto it = a->values.find("--service"); it != a->values.end()) service = it->second;
    if (auto info = reg.info(service); !info || info->kind != kind) {
        std::fprintf(stderr, "gwb vario: '%s' is not a registered %s (gwb services)\n", service.c_str(),
                     map ? "variogram map engine" : "experimental variogram engine");
        return kUsage;
    }
    const std::string var = vp.head == vp.tail ? vp.head : vp.head + "-" + vp.tail;
    std::string name = map ? "Variogram map " + var : "Variogram " + var;
    if (auto it = a->values.find("--name"); it != a->values.end()) name = it->second;
    else name = unique_object_name(*p, map ? ObjectKind::VariogramMap : ObjectKind::ExperimentalVariogram, name);
    JobContext ctx;
    auto prepared = map ? app::prepare_variogram_map(*p, reg, service, *ds, ep, ctx, name)
                        : app::prepare_experimental(*p, reg, service, *ds, ep, ctx, name);
    auto params = app::exp_var_parameters_json(ep);
    params["service"] = service;
    auto run = app::commit_native(*p, service, std::move(prepared), project_executor(*p), std::move(params));
    return finish(*p, *a, run);
}

static void fit_help() {
    std::puts(
        "usage: gwb fit --project DIR [--experimental NAME|ID] [options]\n"
        "  Fits a variogram model to an experimental variogram with a registered fitter; the model and its\n"
        "  RunRecord are written like the Variogram Studio's Auto-fit (re-runnable).\n"
        "  --experimental NAME|ID    default: the newest experimental variogram of the project\n"
        "  --fitter ID               gs.powell (default) or vw.lm\n"
        "  --start NAME|ID           start model (default: the active model with --start-active, else one\n"
        "                            spherical structure: half the largest lag, sill of the far lags)\n"
        "  --start-active            start from the active variogram model\n"
        "  --weighting equal|pairs|pairs-over-distance|cressie   (default pairs)\n"
        "  --curves I,J,...          curve indices to fit (default: all)\n"
        "  --max-lag L               fit lags up to L (default: all)\n"
        "  --fix-nugget  --free-angles  --fix-ratios\n"
        "  --max-iter N  --tolerance T\n"
        "  --activate                make the fitted model the active one\n"
        "  --name NAME  --no-save");
}

int fit_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        fit_help();
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0,
                        {"--project", "--experimental", "--fitter", "--start", "--weighting", "--curves", "--max-lag",
                         "--max-iter", "--tolerance", "--name"},
                        {"--start-active", "--fix-nugget", "--free-angles", "--fix-ratios", "--activate", "--no-save"},
                        err);
    if (!a) {
        std::fprintf(stderr, "gwb fit: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    std::optional<ObjectId> newest;
    for (ObjectId id : p->list(ObjectKind::ExperimentalVariogram)) newest = id;
    auto ev = pick(*p, *a, "--experimental", ObjectKind::ExperimentalVariogram, newest, err);
    if (!ev) {
        std::fprintf(stderr, "gwb fit: %s\n", err.c_str());
        return kBindError;
    }
    std::optional<ObjectId> start_id;
    if (a->values.contains("--start")) {
        start_id = pick(*p, *a, "--start", ObjectKind::VariogramModel, std::nullopt, err);
        if (!start_id) {
            std::fprintf(stderr, "gwb fit: %s\n", err.c_str());
            return kBindError;
        }
    } else if (a->flags.contains("--start-active")) {
        if (!p->active().model) {
            std::fprintf(stderr, "gwb fit: there is no active variogram model\n");
            return kBindError;
        }
        start_id = p->active().model->id;
    }
    const auto* evp = p->get(Ref<ExperimentalVariogram>{*ev});
    VariogramModel start = start_id ? *p->get(Ref<VariogramModel>{*start_id}) : app::default_start_model(*evp);
    if (start.structures.empty()) start.structures.push_back(app::default_start_structure(*evp));

    engines::FitSpec spec;
    if (auto it = a->values.find("--weighting"); it != a->values.end()) {
        using W = engines::FitSpec::Weighting;
        const std::string& w = it->second;
        if (w == "equal") spec.weighting = W::Equal;
        else if (w == "pairs") spec.weighting = W::Pairs;
        else if (w == "pairs-over-distance") spec.weighting = W::PairsOverDistance;
        else if (w == "cressie") spec.weighting = W::Cressie;
        else return bad_option("gwb fit", "--weighting is equal, pairs, pairs-over-distance or cressie");
    }
    if (auto it = a->values.find("--curves"); it != a->values.end()) {
        auto v = parse_integers(it->second, 1, 1000);
        if (!v) return bad_option("gwb fit", "--curves expects curve indices");
        for (auto c : *v) {
            if (c < 0 || static_cast<std::size_t>(c) >= evp->curves.size())
                return bad_option("gwb fit", "--curves: no curve " + std::to_string(c));
            spec.curves.push_back(static_cast<std::size_t>(c));
        }
    }
    if (!opt_num(*a, "--max-lag", spec.max_lag, err)) return bad_option("gwb fit", err);
    if (!opt_int(*a, "--max-iter", spec.max_iterations, err)) return bad_option("gwb fit", err);
    if (!opt_num(*a, "--tolerance", spec.tolerance, err)) return bad_option("gwb fit", err);
    spec.fix_nugget = a->flags.contains("--fix-nugget");
    spec.fix_angles = !a->flags.contains("--free-angles");
    spec.fix_anisotropy_ratios = a->flags.contains("--fix-ratios");

    auto& reg = registry();
    std::string fitter = std::string(engines::ids::kPowell);
    if (auto it = a->values.find("--fitter"); it != a->values.end()) fitter = it->second;
    if (auto info = reg.info(fitter); !info || info->kind != engines::ServiceKind::VariogramFitter) {
        std::fprintf(stderr, "gwb fit: '%s' is not a registered variogram fitter (gwb services)\n", fitter.c_str());
        return kUsage;
    }
    std::string name = "Model " + p->name_of(*ev);
    if (auto it = a->values.find("--name"); it != a->values.end()) name = it->second;
    else name = unique_object_name(*p, ObjectKind::VariogramModel, name);
    JobContext ctx;
    auto prepared = app::prepare_fit(*p, reg, fitter, *ev, start, spec, ctx, name, {}, start_id);
    auto params = app::fit_spec_json(spec);
    params["service"] = fitter;
    auto run = app::commit_native(*p, fitter, std::move(prepared), project_executor(*p), std::move(params));
    if (run.ok && a->flags.contains("--activate") && !run.outputs.empty()) {
        ActiveSelection act = p->active();
        act.model = Ref<VariogramModel>{run.outputs.front()};
        p->set_active(act);
    }
    return finish(*p, *a, run);
}

int project_main(const std::vector<std::string>& args) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        std::puts(
            "usage: gwb project settings --project DIR [--sill-policy require|rescale|as-is]\n"
            "                              [--fold-error-nugget on|off] [--seed N|sequence]\n"
            "                              [--stddev-convention surfer|noise-free] [--angles variowin|azimuth]\n"
            "       gwb project stale --project DIR\n"
            "       gwb project rerun-stale --project DIR [--object NAME|ID] [--gslib-bin DIR] [--schemas DIR]\n"
            "                              [--no-save] [--quiet]\n"
            "  settings     shows (and with options changes) the project's modelling settings, used by\n"
            "               every engine, form and dialog (saved in project.json)\n"
            "  stale        lists the stale objects, the run that produced each and whether it can be re-run\n"
            "  rerun-stale  repeats those runs (upstream first) with their recorded parameters on the current\n"
            "               inputs and updates the stale results in place; --object re-runs one object's run\n"
            "exit codes: 0 every re-run succeeded, 1 a re-run failed, 2 usage, 3 project error");
        return args.empty() ? kUsage : kOk;
    }
    const std::string verb = args[0];
    if (verb == "settings") return project_settings_main(args);
    if (verb != "stale" && verb != "rerun-stale") {
        std::fprintf(stderr, "gwb project: unknown subcommand '%s'\n", verb.c_str());
        return kUsage;
    }
    std::string err;
    auto a = parse_args(args, 1, {"--project", "--object", "--gslib-bin", "--schemas"}, {"--no-save", "--quiet"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb project: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    auto& reg = registry(service_options(*a));
    if (verb == "stale") {
        int n = 0;
        for (ObjectId id : p->list_all()) {
            if (!p->is_stale(id)) continue;
            ++n;
            const auto plan = app::plan_rerun_for(*p, reg, id);
            std::printf("%s %s '%s'\n", id.to_string().c_str(), std::string(object_kind_name(p->info(id)->kind)).c_str(),
                        p->name_of(id).c_str());
            if (plan.run)
                std::printf("  run %s (%s): %s\n", plan.run->to_string().c_str(), plan.operation.c_str(),
                            plan.supported ? "can be re-run" : ("cannot be re-run: " + plan.reason).c_str());
            else
                std::printf("  cannot be re-run: %s\n", plan.reason.c_str());
        }
        if (n == 0) std::puts("no stale objects");
        return kOk;
    }
    std::vector<ObjectId> runs;
    if (auto it = a->values.find("--object"); it != a->values.end()) {
        std::optional<ObjectId> obj;
        if (auto id = ObjectId::parse(it->second); id && p->contains(*id)) obj = id;
        else
            for (ObjectId cand : p->list_all())
                if (p->name_of(cand) == it->second) obj = cand;
        if (!obj) {
            std::fprintf(stderr, "gwb project: no object '%s'\n", it->second.c_str());
            return kBindError;
        }
        const auto plan = app::plan_rerun_for(*p, reg, *obj);
        if (!plan.supported) {
            std::fprintf(stderr, "gwb project: cannot re-run '%s': %s\n", it->second.c_str(), plan.reason.c_str());
            return kBindError;
        }
        runs.push_back(*plan.run);
    } else {
        runs = app::stale_runs(*p);
    }
    if (runs.empty()) {
        std::puts("no stale results to re-run");
        return kOk;
    }
    app::RerunOptions opt;
    if (auto it = a->values.find("--gslib-bin"); it != a->values.end()) opt.gslib_bin_dir = it->second;
    if (auto it = a->values.find("--schemas"); it != a->values.end()) opt.schemas_dir = it->second;
    if (!a->flags.contains("--quiet"))
        opt.console = [](std::string_view line) {
            std::fwrite(line.data(), 1, line.size(), stdout);
            std::fputc('\n', stdout);
        };
    bool all_ok = true;
    auto count_stale = [&] {
        int n = 0;
        for (ObjectId id : p->list_all()) n += p->is_stale(id) ? 1 : 0;
        return n;
    };
    const bool single = a->values.contains("--object");
    // Review UI H1: repeat while a pass leaves fewer stale objects (a re-run can
    // refresh an input of a run that was already visited); bounded.
    for (int pass = 0; pass < 4; ++pass) {
    const int stale_before = count_stale();
    if (pass > 0) {
        runs = app::stale_runs(*p);
        if (runs.empty()) break;
    }
    for (ObjectId run : runs) {
        const auto plan = app::plan_rerun(*p, reg, run);
        if (!plan.supported) {
            std::printf("skip run %s (%s): %s\n", run.to_string().c_str(), plan.operation.c_str(), plan.reason.c_str());
            continue;
        }
        JobContext ctx;
        auto r = app::rerun(*p, reg, run, project_executor(*p), ctx, opt);
        std::printf("re-run of %s (run %s): %s\n", plan.operation.c_str(), run.to_string().c_str(),
                    r.ok ? "succeeded" : "failed");
        if (r.run) std::printf("  new run %s\n", r.run->to_string().c_str());
        if (!r.message.empty()) std::printf("  %s\n", r.message.c_str());
        for (auto id : r.outputs)
            if (auto info = p->info(id))
                std::printf("  output %s %s '%s'\n", id.to_string().c_str(),
                            std::string(object_kind_name(info->kind)).c_str(), info->name.c_str());
        all_ok = all_ok && r.ok;
    }
    if (single || count_stale() >= stale_before) break;
    }
    const int still = count_stale();
    if (still) std::printf("%d object(s) still stale\n", still);
    if (!a->flags.contains("--no-save"))
        if (auto s = p->save(); !s) {
            std::fprintf(stderr, "gwb: cannot save the project: %s\n", s.error().message.c_str());
            return kRunFailed;
        }
    return all_ok ? kOk : kRunFailed;
}

// ---- cokrige (leftovers round, item 3) -------------------------------------------------------------
int cokrige_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        std::puts(
            "usage: gwb cokrige --project DIR [--dataset NAME|ID] --primary COLUMN [--grid NAME|ID]\n"
            "                   full:       --secondary COLUMN[,COLUMN] [--lmc NAME|ID]\n"
            "                   collocated: --collocated --secondary-grid NAME|ID [--secondary-band BAND]\n"
            "                               [--lmc NAME|ID | --mm1 --model NAME|ID --rho R [--secondary-variance V]]\n"
            "                   [--service native.cokrige3d|gslib.cokb3d] [--type sk|ok|ok-trad] [--means M1,M2[,M3]]\n"
            "                   [--radii R[,R2,R3]] [--search-angles A1,A2,A3] [--ndmin N] [--ndmax N] [--ndmax-sec N]\n"
            "                   [--disc NX,NY,NZ] [--tmin T] [--tmax T] [--stddev] [--name NAME] [--no-save]\n"
            "                   [--gslib-bin DIR] [--schemas DIR]\n"
            "  Cokriging (GSLIB cokb3d's method): --type ok = one constraint over all weights with the secondary\n"
            "  data shifted to the primary mean, ok-trad = primary weights sum to 1 and each secondary's to 0,\n"
            "  sk = known means (--means, else the data means). The LMC defaults to the active coregionalization\n"
            "  model; its variables are matched to [primary, secondaries] by name, else by position. Markov model 1\n"
            "  (collocated only) uses the primary model, --rho and the secondary variance (default: the grid's).\n"
            "  Radii default to the practical range of the primary model's longest structure.");
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0,
                        {"--project", "--dataset", "--primary", "--secondary", "--lmc", "--secondary-grid",
                         "--secondary-band", "--model", "--rho", "--secondary-variance", "--grid", "--service", "--type",
                         "--means", "--radii", "--search-angles", "--ndmin", "--ndmax", "--ndmax-sec", "--disc",
                         "--tmin", "--tmax", "--name", "--gslib-bin", "--schemas"},
                        {"--collocated", "--mm1", "--stddev", "--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb cokrige: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    const ActiveSelection& act = p->active();
    app::CokrigeJob job;
    auto& kp = job.params;
    const bool coloc = a->flags.contains("--collocated");
    const bool mm1 = a->flags.contains("--mm1");
    if (mm1 && !coloc) return bad_option("gwb cokrige", "--mm1 needs --collocated");
    kp.mode = coloc ? engines::CokrigeParams::Mode::Collocated : engines::CokrigeParams::Mode::Full;
    kp.model = mm1 ? engines::CokrigeParams::Model::MarkovModel1 : engines::CokrigeParams::Model::Lmc;
    auto ds = pick(*p, *a, "--dataset", ObjectKind::Dataset, act.dataset ? std::optional(act.dataset->id) : std::nullopt, err);
    auto g = ds ? pick(*p, *a, "--grid", ObjectKind::GridDef, act.grid ? std::optional(act.grid->id) : std::nullopt, err)
                : std::nullopt;
    if (!ds || !g) {
        std::fprintf(stderr, "gwb cokrige: %s\n", err.c_str());
        return kBindError;
    }
    job.dataset = *ds;
    job.grid = *g;
    const VariogramModel* primary_model = nullptr;
    if (mm1) {
        auto m = pick(*p, *a, "--model", ObjectKind::VariogramModel, act.model ? std::optional(act.model->id) : std::nullopt, err);
        if (!m) {
            std::fprintf(stderr, "gwb cokrige: %s\n", err.c_str());
            return kBindError;
        }
        job.primary_model = *m;
        primary_model = p->get(Ref<VariogramModel>{*m});
        if (!opt_num(*a, "--rho", kp.correlation, err)) return bad_option("gwb cokrige", err);
        if (!a->values.contains("--rho")) return bad_option("gwb cokrige", "--mm1 needs --rho");
        if (!opt_num(*a, "--secondary-variance", kp.secondary_variance, err)) return bad_option("gwb cokrige", err);
    } else {
        auto l = pick(*p, *a, "--lmc", ObjectKind::CoregionalizationModel,
                      act.coregionalization ? std::optional(act.coregionalization->id) : std::nullopt, err);
        if (!l) {
            std::fprintf(stderr, "gwb cokrige: %s\n", err.c_str());
            return kBindError;
        }
        job.lmc = *l;
        if (const auto* c = p->get(Ref<CoregionalizationModel>{*l}); c && c->size() > 0) primary_model = c->member(0, 0);
    }
    if (coloc) {
        auto sg = pick(*p, *a, "--secondary-grid", ObjectKind::Grid, std::nullopt, err);
        if (!sg) {
            std::fprintf(stderr, "gwb cokrige: %s\n", err.c_str());
            return kBindError;
        }
        job.secondary_grid = *sg;
        if (auto it = a->values.find("--secondary-band"); it != a->values.end()) job.secondary_band = it->second;
        if (a->values.contains("--secondary")) return bad_option("gwb cokrige", "--secondary is for full cokriging");
    } else {
        for (const char* o : {"--secondary-grid", "--secondary-band"})
            if (a->values.contains(o)) return bad_option("gwb cokrige", std::string(o) + " needs --collocated");
        auto it = a->values.find("--secondary");
        if (it == a->values.end()) return bad_option("gwb cokrige", "give --secondary (full cokriging)");
        std::size_t pos = 0;
        while (pos <= it->second.size()) {
            auto c = it->second.find(',', pos);
            if (c == std::string::npos) c = it->second.size();
            kp.secondaries.push_back(it->second.substr(pos, c - pos));
            pos = c + 1;
        }
    }
    if (auto it = a->values.find("--primary"); it != a->values.end()) kp.primary = it->second;
    else if (!act.variables.empty()) kp.primary = act.variables.front();
    if (kp.primary.empty()) return bad_option("gwb cokrige", "give --primary");
    if (auto it = a->values.find("--service"); it != a->values.end()) job.service = it->second;
    if (auto it = a->values.find("--type"); it != a->values.end()) {
        const std::string t = it->second == "sk" ? "simple" : it->second == "ok" ? "ordinary"
                              : it->second == "ok-trad" ? "ordinary-traditional" : it->second;
        auto ty = engines::cokrige_type_from_name(t);
        if (!ty) return bad_option("gwb cokrige", "--type is sk, ok or ok-trad");
        kp.type = *ty;
    }
    if (auto it = a->values.find("--means"); it != a->values.end()) {
        auto v = numbers(it->second, 1, 4);
        if (!v) return bad_option("gwb cokrige", "--means expects 1 to 4 numbers");
        kp.means = *v;
    }
    if (!opt_num(*a, "--tmin", kp.tmin, err)) return bad_option("gwb cokrige", err);
    if (!opt_num(*a, "--tmax", kp.tmax, err)) return bad_option("gwb cokrige", err);
    kp.search.radii = {0.0, 0.0, 0.0};
    if (auto it = a->values.find("--radii"); it != a->values.end()) {
        auto v = numbers(it->second, 1, 3);
        if (!v) return bad_option("gwb cokrige", "--radii expects 1 to 3 numbers");
        for (std::size_t i = 0; i < 3; ++i) kp.search.radii[i] = i < v->size() ? (*v)[i] : 0.0;
    }
    bool keep_angles = false;
    if (auto it = a->values.find("--search-angles"); it != a->values.end()) {
        auto v = numbers(it->second, 3, 3);
        if (!v) return bad_option("gwb cokrige", "--search-angles expects 3 numbers");
        for (std::size_t i = 0; i < 3; ++i) kp.search.angles[i] = (*v)[i];
        keep_angles = true;
    }
    kp.search.min_data = 1;
    kp.search.max_data = 12;
    kp.max_secondary = 12;
    if (!opt_int(*a, "--ndmin", kp.search.min_data, err)) return bad_option("gwb cokrige", err);
    if (!opt_int(*a, "--ndmax", kp.search.max_data, err)) return bad_option("gwb cokrige", err);
    if (!opt_int(*a, "--ndmax-sec", kp.max_secondary, err)) return bad_option("gwb cokrige", err);
    if (auto it = a->values.find("--disc"); it != a->values.end()) {
        auto v = parse_integers(it->second, 3, 3);
        if (!v || (*v)[0] < 1 || (*v)[1] < 1 || (*v)[2] < 1 || (*v)[0] > 64 || (*v)[1] > 64 || (*v)[2] > 64)
            return bad_option("gwb cokrige", "--disc expects 3 integers from 1 to 64");
        for (std::size_t i = 0; i < 3; ++i) kp.block_discretization[i] = static_cast<int>((*v)[i]);
    }
    kp.report_stddev = a->flags.contains("--stddev");
    if (primary_model) app::fill_search_from_model(kp.search, *primary_model, keep_angles);
    if (auto it = a->values.find("--name"); it != a->values.end()) job.output_name = it->second;

    JobContext ctx;
    auto& reg = registry(service_options(*a));
    auto snap = app::snapshot_cokrige(*p, reg, job);
    if (!snap) {
        auto run = app::commit_native(*p, job.service, snap.error(), project_executor(*p), app::cokrige_parameters_json(job));
        return finish(*p, *a, run);
    }
    auto run = app::commit_native(*p, job.service, app::finish_cokrige(*p, *snap, app::compute_cokrige(*snap, ctx)),
                                  project_executor(*p), snap->parameters);
    return finish(*p, *a, run);
}

// ---- indicator kriging (D46) ----------------------------------------------------------------------
int ik_main(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        std::puts(
            "usage: gwb ik --project DIR [--dataset NAME|ID] [--variable COLUMN] [--models NAME|ID] [--grid NAME|ID]\n"
            "              [--service native.ik3d|gslib.ik3d] [--type ok|sk] [--global-cdf F1,F2,...]\n"
            "              [--weight-set NAME] [--radii R[,R2,R3]] [--search-angles A1,A2,A3] [--ndmin N]\n"
            "              [--ndmax N] [--noct N] [--tmin T] [--tmax T] [--no-order-relations] [--name NAME]\n"
            "              [--no-save] [--gslib-bin DIR] [--schemas DIR]\n"
            "  Indicator kriging (GSLIB ik3d's method) with an indicator model set: one probability band\n"
            "  P(Z <= cutoff) per cutoff of the set (indicator 1 when z <= cutoff). Full IK uses one model per\n"
            "  cutoff, median IK the set's single model. --type sk uses the global cdf as the means (default:\n"
            "  the proportion of data <= each cutoff, declustered with --weight-set). Order relations are\n"
            "  corrected as ik3d does unless --no-order-relations (native.ik3d only). The model set and grid\n"
            "  default to the active ones; radii to the practical range of the first model's longest structure.");
        return kOk;
    }
    std::string err;
    auto a = parse_args(args, 0,
                        {"--project", "--dataset", "--variable", "--models", "--grid", "--service", "--type",
                         "--global-cdf", "--weight-set", "--radii", "--search-angles", "--ndmin", "--ndmax", "--noct",
                         "--tmin", "--tmax", "--name", "--gslib-bin", "--schemas"},
                        {"--no-order-relations", "--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb ik: %s\n", err.c_str());
        return kUsage;
    }
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    const ActiveSelection& act = p->active();
    app::IndicatorKrigeJob job;
    auto& kp = job.params;
    auto ds = pick(*p, *a, "--dataset", ObjectKind::Dataset, act.dataset ? std::optional(act.dataset->id) : std::nullopt, err);
    auto m = ds ? pick(*p, *a, "--models", ObjectKind::IndicatorModelSet,
                       act.indicator_models ? std::optional(act.indicator_models->id) : std::nullopt, err)
                : std::nullopt;
    auto g = m ? pick(*p, *a, "--grid", ObjectKind::GridDef, act.grid ? std::optional(act.grid->id) : std::nullopt, err)
               : std::nullopt;
    if (!ds || !m || !g) {
        std::fprintf(stderr, "gwb ik: %s\n", err.c_str());
        return kBindError;
    }
    job.dataset = *ds;
    job.models = *m;
    job.grid = *g;
    if (auto it = a->values.find("--variable"); it != a->values.end()) kp.variable = it->second;
    else if (!act.variables.empty()) kp.variable = act.variables.front();
    if (kp.variable.empty()) return bad_option("gwb ik", "give --variable");
    if (auto it = a->values.find("--service"); it != a->values.end()) job.service = it->second;
    if (auto it = a->values.find("--type"); it != a->values.end()) {
        auto ty = engines::indicator_krige_type_from_name(it->second);
        if (!ty) return bad_option("gwb ik", "--type is ok or sk");
        kp.type = *ty;
    }
    if (auto it = a->values.find("--global-cdf"); it != a->values.end()) {
        auto v = numbers(it->second, 1, 100);
        if (!v) return bad_option("gwb ik", "--global-cdf expects one number per cutoff");
        kp.global_cdf = *v;
    }
    if (auto it = a->values.find("--weight-set"); it != a->values.end()) kp.weight_set = it->second;
    if (!opt_num(*a, "--tmin", kp.tmin, err)) return bad_option("gwb ik", err);
    if (!opt_num(*a, "--tmax", kp.tmax, err)) return bad_option("gwb ik", err);
    kp.search.radii = {0.0, 0.0, 0.0};
    if (auto it = a->values.find("--radii"); it != a->values.end()) {
        auto v = numbers(it->second, 1, 3);
        if (!v) return bad_option("gwb ik", "--radii expects 1 to 3 numbers");
        for (std::size_t i = 0; i < 3; ++i) kp.search.radii[i] = i < v->size() ? (*v)[i] : (*v)[0];
    }
    bool keep_angles = false;
    if (auto it = a->values.find("--search-angles"); it != a->values.end()) {
        auto v = numbers(it->second, 3, 3);
        if (!v) return bad_option("gwb ik", "--search-angles expects 3 numbers");
        for (std::size_t i = 0; i < 3; ++i) kp.search.angles[i] = (*v)[i];
        keep_angles = true;
    }
    kp.search.min_data = 1;
    kp.search.max_data = 16;
    if (!opt_int(*a, "--ndmin", kp.search.min_data, err)) return bad_option("gwb ik", err);
    if (!opt_int(*a, "--ndmax", kp.search.max_data, err)) return bad_option("gwb ik", err);
    if (!opt_int(*a, "--noct", kp.search.max_per_octant, err)) return bad_option("gwb ik", err);
    kp.order_relations = !a->flags.contains("--no-order-relations");
    if (const auto* set = p->get(Ref<IndicatorModelSet>{*m}); set && !set->models.empty())
        app::fill_search_from_model(kp.search, set->models.front(), keep_angles);
    if (auto it = a->values.find("--name"); it != a->values.end()) job.output_name = it->second;

    JobContext ctx;
    auto& reg = registry(service_options(*a));
    auto snap = app::snapshot_ik(*p, reg, job);
    if (!snap) {
        auto run = app::commit_native(*p, job.service, snap.error(), project_executor(*p), app::ik_parameters_json(job));
        return finish(*p, *a, run);
    }
    auto run = app::commit_native(*p, job.service, app::finish_ik(*p, *snap, app::compute_ik(*snap, ctx)),
                                  project_executor(*p), snap->parameters);
    return finish(*p, *a, run);
}

// ---- lmc fit (leftovers round, item 3) -------------------------------------------------------------
int lmc_main(const std::vector<std::string>& args) {
    const bool help = !args.empty() && (args.back() == "--help" || args.back() == "-h");
    if (help || args.empty() || args[0] != "fit") {
        std::puts(
            "usage: gwb lmc fit --project DIR --experimental NAME|ID[,NAME|ID...] --variables V1,V2[,V3]\n"
            "                   --structures TYPE:RANGE[:AZIMUTH:ANIS1][,...] [--no-nugget]\n"
            "                   [--weight pairs|pairs-h2|equal] [--name NAME] [--no-save]\n"
            "  Fits a linear model of coregionalization (Goulard-Voltz, every coefficient matrix positive\n"
            "  semi-definite) to the direct and cross semivariograms of the given experimental variograms\n"
            "  (gwb vario --variable P,S gives a cross semivariogram). TYPE: spherical, exponential, gaussian, ...\n"
            "  The model is added as a coregionalization model and becomes the active one.");
        return help ? kOk : kUsage;
    }
    std::string err;
    auto a = parse_args(args, 1, {"--project", "--experimental", "--variables", "--structures", "--weight", "--name"},
                        {"--no-nugget", "--no-save"}, err);
    if (!a) {
        std::fprintf(stderr, "gwb lmc fit: %s\n", err.c_str());
        return kUsage;
    }
    auto split = [](const std::string& v) {
        std::vector<std::string> out;
        std::size_t pos = 0;
        while (pos <= v.size()) {
            auto c = v.find(',', pos);
            if (c == std::string::npos) c = v.size();
            out.push_back(v.substr(pos, c - pos));
            pos = c + 1;
        }
        return out;
    };
    app::LmcFitJob job;
    for (const char* o : {"--experimental", "--variables", "--structures"})
        if (!a->values.contains(o)) return bad_option("gwb lmc fit", std::string("give ") + o);
    job.variables = split(a->values["--variables"]);
    for (const auto& s : split(a->values["--structures"])) {
        auto f = [&] {
            std::vector<std::string> v;
            std::size_t pos = 0;
            while (pos <= s.size()) {
                auto c = s.find(':', pos);
                if (c == std::string::npos) c = s.size();
                v.push_back(s.substr(pos, c - pos));
                pos = c + 1;
            }
            return v;
        }();
        Structure st;
        auto t = structure_type_from_name(f[0]);
        const auto range = f.size() > 1 ? parse_double(f[1]) : std::nullopt;
        if (!t || !range || *range <= 0.0 || (f.size() != 2 && f.size() != 4))
            return bad_option("gwb lmc fit", "--structures: '" + s + "' is not TYPE:RANGE[:AZIMUTH:ANIS1]");
        st.type = *t;
        st.length = *range;
        if (f.size() == 4) {
            auto az = parse_double(f[2]), an = parse_double(f[3]);
            if (!az || !an || *an <= 0.0) return bad_option("gwb lmc fit", "--structures: bad AZIMUTH:ANIS1 in '" + s + "'");
            st.aniso.azimuth = *az;
            st.aniso.anis1 = *an;
        }
        job.basic.push_back(st);
    }
    job.fit_nugget = !a->flags.contains("--no-nugget");
    if (auto it = a->values.find("--weight"); it != a->values.end()) {
        if (it->second == "pairs") job.weight = LmcFitInput::Weight::Pairs;
        else if (it->second == "pairs-h2") job.weight = LmcFitInput::Weight::PairsOverDistanceSquared;
        else if (it->second == "equal") job.weight = LmcFitInput::Weight::Equal;
        else return bad_option("gwb lmc fit", "--weight is pairs, pairs-h2 or equal");
    }
    if (auto it = a->values.find("--name"); it != a->values.end()) job.output_name = it->second;
    int code = kOk;
    auto p = open_project(*a, code);
    if (!p) return code;
    for (const auto& e : split(a->values["--experimental"])) {
        auto id = resolve(*p, ObjectKind::ExperimentalVariogram, e);
        if (!id) {
            std::fprintf(stderr, "gwb lmc fit: no experimental_variogram '%s'\n", e.c_str());
            return kBindError;
        }
        job.experimentals.push_back(*id);
    }
    auto run = app::commit_native(*p, app::kLmcFitOperation, app::prepare_lmc_fit(*p, job), project_executor(*p),
                                  app::lmc_fit_parameters_json(job));
    if (run.ok && !run.outputs.empty()) {
        ActiveSelection act = p->active();
        act.coregionalization = Ref<CoregionalizationModel>{run.outputs.front()};
        p->set_active(act);
    }
    return finish(*p, *a, run);
}

}  // namespace gwb
