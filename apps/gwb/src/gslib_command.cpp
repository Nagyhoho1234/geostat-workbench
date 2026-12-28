// gwb gslib — list / show / bind / run.
#include "gslib_command.hpp"

#include "cli_parse.hpp"

#include "gw/gslib/binder.hpp"
#include "gw/gslib/operation.hpp"
#include "gw/gslib/orchestrator.hpp"
#include "gw/gslib/par_import.hpp"
#include "gw/model/project.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#endif

namespace gwb {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;
using namespace gw;
using namespace gw::gslib;

constexpr int kOk = 0, kRunFailed = 1, kUsage = 2, kBindError = 3;

std::atomic<JobContext*> g_ctx{nullptr};

#ifdef _WIN32
BOOL WINAPI on_ctrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        if (auto* c = g_ctx.load()) {
            c->request_cancel();
            return TRUE;
        }
    }
    return FALSE;
}
#else
void on_sigint(int) {
    if (auto* c = g_ctx.load()) c->request_cancel();
}
#endif

void help() {
    std::puts(
        "usage:\n"
        "  gwb gslib list [--schemas DIR]\n"
        "  gwb gslib show <program> [--schemas DIR]\n"
        "  gwb gslib bind <program> --project DIR [context] [--set FIELD=VALUE]...\n"
        "  gwb gslib run  <program> --project DIR [context] [--set FIELD=VALUE]... [run options]\n"
        "context (default: the project's active selection):\n"
        "  --dataset NAME|ID  --variables A,B  --weights NAME  --secondary NAME\n"
        "  --model NAME|ID  --indicator-models NAME|ID  --coreg NAME|ID\n"
        "  --grid NAME|ID  --transform NAME|ID  --seed N  --nsim N\n"
        "  --sill-policy require|rescale|as-is   (normal-score programs; default: the project setting)\n"
        "  --rescale-sill | --sill-as-is   short forms of --sill-policy rescale / as-is\n"
        "  --fold-error-nugget   fold the model's error nugget into c0 (default: the project setting)\n"
        "  --stack NAME|ID    GridStack for a realizations input (postsim, gam, gtsim, pfsim, ...; default: the newest;\n"
        "                     trans: only when given)\n"
        "  --grid-input SLOT=NAME|ID[:ITEM]   gridded input file from a Grid (ITEM = band; default: the first),\n"
        "                     GridStack (ITEM = realization, 1-based) or Dataset (ITEM = column); repeatable.\n"
        "                     Slots: kt3d drift, sgsim secondary, cokb3d secondary / lvm, postik ccdf,\n"
        "                     sisim_lm prior (gwb gslib show <program> lists them)\n"
        "  --param-set NAME|ID   start from a saved parameter set (its pins stay pinned)\n"
        "  --par FILE            start from a GSLIB parameter file of the program; its values are pinned,\n"
        "                        except the data file / columns and realizations input the project binds\n"
        "  --set FIELD=VALUE     form value (JSON or text); the field is pinned\n"
        "run options:\n"
        "  --gslib-bin DIR  --schemas DIR  --timeout SECONDS  --threads N\n"
        "  --keep-stage  --no-save  --quiet\n"
        "exit codes: 0 succeeded, 1 run failed/cancelled, 2 usage, 3 binding or precondition error");
}

struct Options {
    std::string verb, program;
    fs::path project, schemas, gslib_bin, par;
    std::map<std::string, std::string> ctx;   // context option -> value
    std::vector<std::pair<std::string, std::string>> sets;
    std::vector<std::pair<std::string, std::string>> grid_inputs;   // M5: slot -> NAME|ID[:ITEM]
    std::optional<SillPolicy> sill;   // N-75: one policy, the last option given wins
    bool fold = false, keep_stage = false, no_save = false, quiet = false;
    double timeout_s = 0;
    int threads = 1;
};

std::optional<Options> parse(const std::vector<std::string>& a, std::string& err) {
    Options o;
    if (a.empty()) {
        err = "missing subcommand";
        return std::nullopt;
    }
    o.verb = a[0];
    std::size_t i = 1;
    if (o.verb == "show" || o.verb == "bind" || o.verb == "run") {
        if (a.size() < 2 || a[1].rfind("--", 0) == 0) {
            err = "missing program name";
            return std::nullopt;
        }
        o.program = a[1];
        i = 2;
    }
    static const std::set<std::string> ctx_keys = {"--dataset", "--variables", "--weights", "--secondary",
                                                   "--model", "--indicator-models", "--coreg", "--grid",
                                                   "--transform", "--seed", "--nsim", "--param-set", "--stack"};
    for (; i < a.size(); ++i) {
        const std::string& k = a[i];
        auto next = [&]() -> std::optional<std::string> {
            if (i + 1 >= a.size()) {
                err = k + " needs a value";
                return std::nullopt;
            }
            return a[++i];
        };
        if (k == "--project") {
            auto v = next();
            if (!v) return std::nullopt;
            o.project = fs::path(*v);
        } else if (k == "--schemas") {
            auto v = next();
            if (!v) return std::nullopt;
            o.schemas = fs::path(*v);
        } else if (k == "--par") {
            auto v = next();
            if (!v) return std::nullopt;
            o.par = fs::path(*v);
        } else if (k == "--gslib-bin") {
            auto v = next();
            if (!v) return std::nullopt;
            o.gslib_bin = fs::path(*v);
        } else if (k == "--timeout") {
            auto v = next();
            if (!v) return std::nullopt;
            auto t = parse_double(*v);   // N-58: no silent 0 for junk
            if (!t || *t < 0.0 || *t > 1e6) {
                err = "--timeout expects seconds (a number from 0 to 1000000)";
                return std::nullopt;
            }
            o.timeout_s = *t;
        } else if (k == "--threads") {
            auto v = next();
            if (!v) return std::nullopt;
            auto t = parse_int<int>(*v, 1, 1024);
            if (!t) {
                err = "--threads expects an integer from 1 to 1024";
                return std::nullopt;
            }
            o.threads = *t;
        } else if (k == "--sill-policy") {
            auto v = next();
            if (!v) return std::nullopt;
            auto sp = sill_policy_from_name(*v);
            if (!sp) {
                err = "--sill-policy is require, rescale or as-is";
                return std::nullopt;
            }
            o.sill = *sp;
        } else if (k == "--set") {
            auto v = next();
            if (!v) return std::nullopt;
            const auto eq = v->find('=');
            if (eq == std::string::npos || eq == 0) {
                err = "--set expects FIELD=VALUE";
                return std::nullopt;
            }
            o.sets.emplace_back(v->substr(0, eq), v->substr(eq + 1));
        } else if (k == "--grid-input") {
            auto v = next();
            if (!v) return std::nullopt;
            const auto eq = v->find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 >= v->size()) {
                err = "--grid-input expects SLOT=NAME|ID[:ITEM]";
                return std::nullopt;
            }
            o.grid_inputs.emplace_back(v->substr(0, eq), v->substr(eq + 1));
        } else if (ctx_keys.contains(k)) {
            auto v = next();
            if (!v) return std::nullopt;
            o.ctx[k] = *v;
        } else if (k == "--rescale-sill") o.sill = SillPolicy::Rescale;
        else if (k == "--sill-as-is") o.sill = SillPolicy::AsIs;
        else if (k == "--fold-error-nugget") o.fold = true;
        else if (k == "--keep-stage") o.keep_stage = true;
        else if (k == "--no-save") o.no_save = true;
        else if (k == "--quiet") o.quiet = true;
        else {
            err = "unknown option '" + k + "'";
            return std::nullopt;
        }
    }
    return o;
}

// NAME or UUID of an object of 'kind' (last object with that name wins).
std::optional<ObjectId> resolve(const Project& p, ObjectKind kind, const std::string& key) {
    // N-23: an id of another kind is not a match.
    if (auto id = ObjectId::parse(key); id && p.contains(*id)) {
        if (auto info = p.info(*id); info && info->kind == kind) return id;
        return std::nullopt;
    }
    std::optional<ObjectId> found;
    for (auto id : p.list(kind))
        if (p.name_of(id) == key) found = id;
    return found;
}

json parse_value(const std::string& text) {
    json j = json::parse(text, nullptr, false);
    if (!j.is_discarded()) return j;
    return json(text);
}

std::string state_name(RunRecord::State s) { return std::string(run_state_name(s)); }

int list_cmd(const Options& o) {
    const fs::path dir = o.schemas.empty() ? default_schemas_dir() : o.schemas;
    for (const auto& f : list_operation_files(dir)) {
        auto op = load_operation(f);
        if (!op) {
            std::printf("%-28s  (error: %s)\n", f.stem().string().c_str(), op.error().message.c_str());
            continue;
        }
        std::string roles;
        const auto& b = op->bindings;
        if (b.data) roles += " data";
        if (b.grid) roles += " grid";
        if (b.variogram) roles += " variogram:" + std::string(shape_name(b.variogram->shape));
        if (b.search) roles += " search";
        if (b.transform) roles += " transform";
        if (b.cutoffs) roles += " cutoffs";
        for (const auto& out : b.outputs) roles += " ->" + std::string(output_kind_name(out.kind));
        std::printf("%-20s %-40s%s\n", op->id().c_str(), op->schema.title.toStdString().c_str(), roles.c_str());
    }
    return kOk;
}

int show_cmd(const Options& o) {
    const fs::path dir = o.schemas.empty() ? default_schemas_dir() : o.schemas;
    auto op = find_operation(dir, o.program);
    if (!op) {
        std::fprintf(stderr, "gwb: %s\n", op.error().message.c_str());
        return kBindError;
    }
    json out = {{"id", op->id()},
                {"title", op->schema.title.toStdString()},
                {"invocation", op->schema.invocation == InvocationMode::Stdin ? "stdin" : "argv"},
                {"bindings", encode_bindings(op->bindings)},
                {"defaults", default_values(*op)}};
    std::puts(out.dump(2).c_str());
    return kOk;
}

json refusals_json(const BoundParameters& bp) {
    json r = json::array();
    for (const auto& x : bp.refusals)
        r.push_back({{"fields", x.fields}, {"code", std::string(detail_code(x.error))}, {"message", x.error.message}});
    return r;
}

}  // namespace

int gslib_main(const std::vector<std::string>& args) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        help();
        return args.empty() ? kUsage : kOk;
    }
    std::string err;
    auto opt = parse(args, err);
    if (!opt) {
        std::fprintf(stderr, "gwb gslib: %s\n", err.c_str());
        return kUsage;
    }
    const Options& o = *opt;
    if (o.verb == "list") return list_cmd(o);
    if (o.verb == "show") return show_cmd(o);
    if (o.verb != "bind" && o.verb != "run") {
        std::fprintf(stderr, "gwb gslib: unknown subcommand '%s'\n", o.verb.c_str());
        return kUsage;
    }
    if (o.project.empty()) {
        std::fprintf(stderr, "gwb gslib %s: --project is required\n", o.verb.c_str());
        return kUsage;
    }
    auto opened = Project::open(o.project);
    if (!opened) {
        std::fprintf(stderr, "gwb: cannot open project %s: %s\n", o.project.string().c_str(),
                     opened.error().message.c_str());
        return kBindError;
    }
    Project& project = *opened;
    const fs::path dir = o.schemas.empty() ? default_schemas_dir() : o.schemas;
    auto op = find_operation(dir, o.program);
    if (!op) {
        std::fprintf(stderr, "gwb: %s\n", op.error().message.c_str());
        return kBindError;
    }

    // ---- context ----------------------------------------------------------------------------
    BindingContext ctx = BindingContext::from_active(project);
    auto need = [&](const char* key, ObjectKind kind) -> std::optional<ObjectId> {
        auto it = o.ctx.find(key);
        if (it == o.ctx.end()) return std::nullopt;
        auto id = resolve(project, kind, it->second);
        if (!id) {
            err = std::string(key) + ": no " + std::string(object_kind_name(kind)) + " '" + it->second + "'";
        }
        return id;
    };
    if (auto id = need("--dataset", ObjectKind::Dataset)) ctx.data = Ref<Dataset>{*id};
    if (auto id = need("--model", ObjectKind::VariogramModel)) ctx.model = Ref<VariogramModel>{*id};
    if (auto id = need("--indicator-models", ObjectKind::IndicatorModelSet)) ctx.indicator_models = Ref<IndicatorModelSet>{*id};
    if (auto id = need("--coreg", ObjectKind::CoregionalizationModel)) ctx.coregionalization = Ref<CoregionalizationModel>{*id};
    if (auto id = need("--grid", ObjectKind::GridDef)) ctx.grid = Ref<GridDef>{*id};
    if (auto id = need("--transform", ObjectKind::TransformTable)) ctx.transform = Ref<TransformTable>{*id};
    if (auto id = need("--stack", ObjectKind::GridStack)) {
        ctx.realizations_input = Ref<GridStack>{*id};
        ctx.realizations_input_is_default = false;
    }
    for (const auto& [slot, spec] : o.grid_inputs) {   // M5: grid_inputs slots
        const bool known = std::any_of(op->bindings.grid_inputs.begin(), op->bindings.grid_inputs.end(),
                                       [&](const GridInputBinding& g) { return g.slot == slot; });
        if (!known) {
            err = "--grid-input: " + o.program + " has no grid input slot '" + slot + "'";
            break;
        }
        // The whole value names the object, else NAME:ITEM (split at the last ':').
        auto find_obj = [&](const std::string& key) -> std::optional<ObjectId> {
            for (ObjectKind k : {ObjectKind::Grid, ObjectKind::GridStack, ObjectKind::Dataset})
                if (auto id = resolve(project, k, key)) return id;
            return std::nullopt;
        };
        std::string item;
        auto id = find_obj(spec);
        if (!id)
            if (const auto colon = spec.rfind(':'); colon != std::string::npos && colon > 0) {
                id = find_obj(spec.substr(0, colon));
                item = spec.substr(colon + 1);
            }
        if (!id) {
            err = "--grid-input " + slot + ": no Grid, GridStack or Dataset '" + spec + "'";
            break;
        }
        GridInputSource src;
        src.object = *id;
        if (project.info(*id)->kind == ObjectKind::GridStack) {
            const auto r = item.empty() ? std::optional<std::int64_t>(1) : parse_int<std::int64_t>(item, 1);
            if (!r) {
                err = "--grid-input " + slot + ": a GridStack item is a realization number from 1";
                break;
            }
            src.realization = *r - 1;
        } else if (project.info(*id)->kind == ObjectKind::Dataset && item.empty()) {
            err = "--grid-input " + slot + ": name the dataset column (NAME:COLUMN)";
            break;
        } else {
            src.band = item;
        }
        ctx.grid_inputs[slot] = std::move(src);
    }
    std::optional<ObjectId> param_set;
    if (auto id = need("--param-set", ObjectKind::ParameterSet)) param_set = *id;
    if (!err.empty()) {
        std::fprintf(stderr, "gwb: %s\n", err.c_str());
        return kBindError;
    }
    if (auto it = o.ctx.find("--variables"); it != o.ctx.end()) {
        ctx.variables.clear();
        std::string s = it->second;
        std::size_t pos = 0;
        while (pos <= s.size()) {
            auto c = s.find(',', pos);
            if (c == std::string::npos) c = s.size();
            if (c > pos) ctx.variables.push_back(s.substr(pos, c - pos));
            pos = c + 1;
        }
    }
    if (auto it = o.ctx.find("--weights"); it != o.ctx.end()) ctx.weight_set = it->second;
    if (auto it = o.ctx.find("--secondary"); it != o.ctx.end()) ctx.secondary = it->second;
    if (auto it = o.ctx.find("--seed"); it != o.ctx.end()) {
        auto v = parse_int<std::int64_t>(it->second, 1);
        if (!v) {
            std::fprintf(stderr, "gwb: --seed expects a positive integer\n");
            return kUsage;
        }
        ctx.seed = *v;
    }
    if (auto it = o.ctx.find("--nsim"); it != o.ctx.end()) {
        auto v = parse_int<std::int64_t>(it->second, 1, 100000);
        if (!v) {
            std::fprintf(stderr, "gwb: --nsim expects an integer from 1 to 100000\n");
            return kUsage;
        }
        ctx.realizations = *v;
    }
    if (o.sill) ctx.sill_policy = *o.sill;
    if (o.fold) ctx.fold_error_nugget = true;   // else the project setting (from_active, fix round B)

    // ---- values + pins -------------------------------------------------------------------------
    json values = json::object();
    std::set<std::string> pins;
    if (param_set) {
        const auto* ps = project.get(Ref<ParameterSet>{*param_set});
        if (!ps || ps->operation != op->id()) {
            std::fprintf(stderr, "gwb: parameter set is not for %s\n", op->id().c_str());
            return kBindError;
        }
        values = ps->values;
        for (const auto& [f, v] : ps->overrides) {
            values[f] = v;
            pins.insert(f);
        }
    }
    if (!o.par.empty()) {
        // E-G-10: values of a .par file. Project inputs (data file and columns,
        // realizations file and dims) are not pinned: the binder keeps them
        // linked when it binds them, else the file's values are used.
        auto par = read_par_file(*op, o.par);
        if (!par) {
            std::fprintf(stderr, "gwb: --par: %s\n", par.error().message.c_str());
            return kBindError;
        }
        const auto keep = par_project_inputs(*op);
        const auto outputs = par_output_fields(*op);   // the binder keeps their bare names
        for (auto it = par->values.begin(); it != par->values.end(); ++it) {
            values[it.key()] = it.value();
            if (!keep.contains(it.key()) && !outputs.contains(it.key())) pins.insert(it.key());
        }
        for (const auto& n : par->notes) std::fprintf(stderr, "note: %s\n", n.c_str());
    }
    for (const auto& [f, v] : o.sets) {
        if (!op->has_name(f)) {
            std::fprintf(stderr, "gwb: %s has no field '%s'\n", op->id().c_str(), f.c_str());
            return kUsage;
        }
        values[f] = parse_value(v);
        pins.insert(f);
    }

    Binder binder;
    auto bound = binder.bind(*op, ctx, project, values, pins);
    if (!bound) {
        std::fprintf(stderr, "gwb: binding failed: %s (%s)\n", bound.error().message.c_str(), bound.error().detail.c_str());
        return kBindError;
    }
    if (o.verb == "bind") {
        json out = {{"operation", op->id()},
                    {"values", bound->values_json},
                    {"bindings", bound->bindings_json()},
                    {"warnings", bound->warnings},
                    {"refusals", refusals_json(*bound)}};
        auto par = write_par_text(*op, bound->values_json);
        if (par) out["par"] = *par;
        std::puts(out.dump(2).c_str());
        return bound->runnable() ? kOk : kBindError;
    }

    // ---- run --------------------------------------------------------------------------------------
    for (const auto& w : bound->warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
    GslibEnvironment env;
    env.bin_dir = o.gslib_bin;
    env.keep_stage = o.keep_stage;
    env.omp_threads = o.threads;
    env.timeout = std::chrono::milliseconds(static_cast<long long>(o.timeout_s * 1000.0));
    RunOrchestrator orch(env);
    if (!o.quiet) orch.set_output_sink([](std::string_view line) {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    });
    JobContext job;
    g_ctx.store(&job);
#ifdef _WIN32
    SetConsoleCtrlHandler(on_ctrl, TRUE);
#else
    std::signal(SIGINT, on_sigint);
#endif
    auto res = orch.run(project, *op, *bound, job, param_set);
    g_ctx.store(nullptr);
    if (!res) {
        std::fprintf(stderr, "gwb: %s [%s]\n", res.error().message.c_str(), res.error().detail.c_str());
        // E41: name the option that resolves a sill / error-nugget refusal.
        if (auto hint = refusal_hint(detail_code(res.error()), true); !hint.empty())
            std::fprintf(stderr, "gwb: %s\n", hint.c_str());
        return kBindError;
    }
    if (param_set) {
        if (const auto* ps = project.get(Ref<ParameterSet>{*param_set})) {
            ParameterSet updated = *ps;
            updated.last_run = res->run;
            (void)project.execute(replace_object(project, *param_set, ObjectValue{std::move(updated)}));
        }
    }
    std::printf("run %s: %s\n", res->run.to_string().c_str(), state_name(res->state).c_str());
    if (!res->message.empty()) std::printf("  %s\n", res->message.c_str());
    for (auto id : res->outputs) {
        auto info = project.info(id);
        if (info)
            std::printf("  output %s %s '%s'\n", id.to_string().c_str(),
                        std::string(object_kind_name(info->kind)).c_str(), info->name.c_str());
    }
    std::printf("  workdir %s\n", res->workdir.string().c_str());
    if (!o.no_save) {
        if (auto s = project.save(); !s) {
            std::fprintf(stderr, "gwb: cannot save the project: %s\n", s.error().message.c_str());
            return kRunFailed;
        }
    }
    return res->state == RunRecord::State::Succeeded ? kOk : kRunFailed;
}

}  // namespace gwb
