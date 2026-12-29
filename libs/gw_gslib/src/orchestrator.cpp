// gw/gslib/orchestrator.hpp — stage, run, check, import, record.
#include "gw/gslib/orchestrator.hpp"

#include "gw/gslib/exchange.hpp"
#include "gw/gslib/importers.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/number_text.hpp"

#include "core/ProcessRunner.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <new>
#include <random>
#include <set>
#include <sstream>

namespace gw::gslib {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

Error stage_error(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kStageFailed, std::move(msg)); }

std::string str(const QString& s) { return s.toStdString(); }

std::string random_hex(std::size_t n) {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) s.push_back(kHex[rng() & 15u]);
    return s;
}

Result<void> write_text(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return stage_error(p.generic_string() + ": cannot write");
    out << text;
    if (!out) return stage_error(p.generic_string() + ": write failed");
    return {};
}

bool is_bare_ok(const std::string& s) {
    if (s.empty() || s.size() > kMaxParPath) return false;
    for (char c : s)
        if (c == '/' || c == '\\' || c == ' ' || c == '\t' || c == ':') return false;
    return true;
}

std::string bare(const std::string& v) {
    std::string s = v;
    const auto slash = s.find_last_of("/\\");
    if (slash != std::string::npos) s = s.substr(slash + 1);
    for (auto& c : s)
        if (c == ' ' || c == '\t' || c == ':') c = '_';
    return s;
}

// A bare name of at most 40 characters, not in 'taken'.
std::string short_unique(const std::string& wanted, const std::string& fallback_stem, std::set<std::string>& taken) {
    std::string name = bare(wanted);
    if (name.empty()) name = fallback_stem + ".dat";
    if (name.size() > kMaxParPath) {
        const auto dot = name.find_last_of('.');
        std::string ext = dot != std::string::npos && name.size() - dot <= 8 ? name.substr(dot) : std::string();
        name = fallback_stem + ext;
        if (name.size() > kMaxParPath) name = name.substr(0, kMaxParPath);
    }
    std::string base = name;
    int k = 2;
    while (taken.contains(name)) {
        const auto dot = base.find_last_of('.');
        name = (dot == std::string::npos ? base : base.substr(0, dot)) + "_" + std::to_string(k++) +
               (dot == std::string::npos ? std::string() : base.substr(dot));
        if (name.size() > kMaxParPath) name = "f" + random_hex(6) + ".dat";
    }
    taken.insert(name);
    return name;
}

// Rewrites every top-level FilePath field to a bare short name; files that exist
// (absolute, or relative to the current directory) and are not produced by the
// run are copied into the stage. 'fixed' fields were placed by the caller.
Result<void> stage_file_fields(const Operation& op, json& values, const fs::path& stage,
                               const std::set<std::string>& fixed, const std::set<std::string>& outputs,
                               std::set<std::string>& taken) {
    for (const auto& f : fixed)
        if (values.contains(f) && values[f].is_string()) taken.insert(values[f].get<std::string>());
    for (const auto& f : outputs)
        if (values.contains(f) && values[f].is_string()) taken.insert(values[f].get<std::string>());
    // An input value: copied into the stage under a short name when the file
    // exists elsewhere, else shortened when it is not a bare name.
    auto stage_input = [&](std::string& v, int k) -> Result<void> {
        std::error_code ec;
        const fs::path src(QString::fromStdString(v).toStdWString());
        const bool exists = !v.empty() && fs::is_regular_file(src, ec);
        if (exists && !(fs::equivalent(src.parent_path().empty() ? fs::current_path() : src.parent_path(), stage, ec))) {
            const std::string name = short_unique(v, "in" + std::to_string(k), taken);
            fs::copy_file(src, stage / name, fs::copy_options::overwrite_existing, ec);
            if (ec) return stage_error("cannot copy input '" + v + "' into the run directory: " + ec.message());
            v = name;
        } else if (!is_bare_ok(v)) {
            v = short_unique(v, op.program() + "_f" + std::to_string(k), taken);
        }
        return {};
    };
    int k = 0;
    for (const auto& f : op.file_fields()) {
        ++k;
        if (fixed.contains(f)) continue;
        std::string v = values.contains(f) && values[f].is_string() ? values[f].get<std::string>() : std::string();
        if (outputs.contains(f)) {
            if (!is_bare_ok(v)) {
                taken.erase(v);
                values[f] = short_unique(v, op.program() + "_o" + std::to_string(k), taken);
            }
            continue;
        }
        const std::string orig = v;
        if (auto r = stage_input(v, k); !r) return r.error();
        if (v != orig) values[f] = v;
    }
    for (const auto& f : op.file_fields()) {
        const std::string v = values.contains(f) && values[f].is_string() ? values[f].get<std::string>() : std::string();
        if (!is_bare_ok(v))
            return make_gw_error(ErrorCode::InvalidArgument, kPathTooLong,
                                 op.program() + "." + f + ": '" + v + "' is not a bare name of at most 40 characters");
    }
    // N-68: FilePath items of repeat groups (trans 'localfl') get the same
    // copy / shorten / 40-character rule as top-level fields.
    for (const auto& e : op.schema.sequence) {
        if (e.kind != SequenceKind::RepeatGroup) continue;
        const std::string group = str(e.repeatGroupName);
        if (!values.contains(group) || !values[group].is_array()) continue;
        for (const auto& item : e.itemFields) {
            if (item.type != FieldType::FilePath) continue;
            const std::string name = str(item.name);
            for (auto& rep : values[group]) {
                if (!rep.is_object() || !rep.contains(name) || !rep[name].is_string()) continue;
                std::string v = rep[name].get<std::string>();
                if (auto r = stage_input(v, ++k); !r) return r.error();
                if (!is_bare_ok(v))
                    return make_gw_error(ErrorCode::InvalidArgument, kPathTooLong,
                                         op.program() + "." + group + "." + name + ": '" + v +
                                             "' is not a bare name of at most 40 characters");
                rep[name] = v;
            }
        }
    }
    return {};
}

std::string tail_of(const std::vector<std::string>& console, std::size_t n = 20) {
    std::string s;
    const std::size_t first = console.size() > n ? console.size() - n : 0;
    for (std::size_t i = first; i < console.size(); ++i) {
        s += console[i];
        s += '\n';
    }
    return s;
}

bool console_has_error(const std::vector<std::string>& console) {
    for (const auto& l : console) {
        std::string u = l;
        for (auto& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (u.find("ERROR") != std::string::npos) return true;
    }
    return false;
}

Result<void> copy_tree(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to, ec);
    if (ec) return stage_error("cannot create " + to.generic_string() + ": " + ec.message());
    for (const auto& e : fs::directory_iterator(from, ec)) {
        if (!e.is_regular_file()) continue;
        fs::copy_file(e.path(), to / e.path().filename(), fs::copy_options::overwrite_existing, ec);
        if (ec) return stage_error("cannot copy " + e.path().generic_string() + ": " + ec.message());
    }
    return {};
}

std::string unique_name(const std::vector<std::string>& existing, const std::string& want) {
    auto taken = [&](const std::string& n) { return std::find(existing.begin(), existing.end(), n) != existing.end(); };
    if (!taken(want)) return want;
    for (int k = 2;; ++k) {
        std::string n = want + " (" + std::to_string(k) + ")";
        if (!taken(n)) return n;
    }
}

// Rescales GridDef for importers: outputs without a grid binding (postsim2)
// take the context grid when the sizes agree, else unit cells.
GridDef output_grid(const BoundParameters& b, const json& values) {
    GridDef g;
    if (b.grid) g = *b.grid;
    auto n = [&](const char* f, std::int64_t d) {
        auto v = number_value(values, f);
        return v ? static_cast<std::int64_t>(*v) : d;
    };
    const std::int64_t nx = n("nx", g.nx), ny = n("ny", g.ny), nz = n("nz", g.nz);
    if (!b.grid || nx != g.nx || ny != g.ny || nz != g.nz) {
        GridDef u;
        u.nx = nx;
        u.ny = ny;
        u.nz = nz;
        u.xmn = u.ymn = u.zmn = 0.5;
        return u;
    }
    return g;
}

// M5: the GeoEAS table of a grid input, rows in GSLIB grid order (x fastest).
Result<geoeas::Table> grid_input_table(const Project& project, const GridInputExport& gx) {
    const ObjectId id = gx.source.object;
    auto gone = [&] { return stage_error("the grid input '" + gx.slot + "' is no longer in the project"); };
    geoeas::Table t;
    t.title = project.name_of(id);
    switch (gx.kind) {
        case ObjectKind::Grid: {
            const Grid* g = project.get(Ref<Grid>{id});
            if (!g) return gone();
            for (std::size_t k = 0; k < g->bands.size(); ++k) {
                const std::string name = k < g->band_names.size() ? g->band_names[k] : "band " + std::to_string(k + 1);
                if (!gx.all_bands && name != gx.source.band) continue;
                t.names.push_back(name);
                t.columns.push_back(g->bands[k]);
            }
            break;
        }
        case ObjectKind::GridStack: {
            const GridStack* st = project.get(Ref<GridStack>{id});
            if (!st) return gone();
            auto v = st->read(gx.source.realization);
            if (!v) return v.error();
            t.names.push_back("realization " + std::to_string(gx.source.realization + 1));
            t.columns.emplace_back(v->begin(), v->end());
            break;
        }
        case ObjectKind::Dataset: {
            const Dataset* ds = project.get(Ref<Dataset>{id});
            auto c = ds ? ds->column_index(gx.source.band) : std::nullopt;
            if (!c) return gone();
            t.names.push_back(gx.source.band);
            t.columns.push_back(ds->columns[*c].values);
            break;
        }
        default: return gone();
    }
    if (t.columns.empty()) return stage_error("the grid input '" + gx.slot + "' has no band '" + gx.source.band + "'");
    if (!gx.missing)
        for (const auto& col : t.columns)
            if (const auto n = std::count_if(col.begin(), col.end(), [](double x) { return std::isnan(x); }); n > 0)
                return make_gw_error(ErrorCode::InvalidArgument, kGridInputMissing,
                                     std::to_string(n) + " node(s) of '" + t.title + "' (grid input '" + gx.slot +
                                         "') have no value; the program reads a value at every node");
    return t;
}

}  // namespace

// ---- environment ------------------------------------------------------------------------------
fs::path GslibEnvironment::resolved_bin_dir() const { return bin_dir.empty() ? default_gslib_bin_dir() : bin_dir; }

fs::path GslibEnvironment::executable(std::string_view name) const {
#ifdef _WIN32
    return resolved_bin_dir() / (std::string(name) + ".exe");
#else
    return resolved_bin_dir() / std::string(name);
#endif
}

std::string GslibEnvironment::version_string() const {
    if (!backend_version.empty()) return backend_version;
    std::ifstream in(resolved_bin_dir() / "gslib_build.json", std::ios::binary);
    if (!in) return "gslib (unknown build)";
    json j = json::parse(in, nullptr, false);
    if (j.is_discarded()) return "gslib (unknown build)";
    std::string s = j.value("/source/name"_json_pointer, std::string("gslib"));
    const std::string commit = j.value("/source/commit"_json_pointer, std::string());
    if (!commit.empty()) s += " " + commit.substr(0, 7);
    const std::string cid = j.value("/compiler/id"_json_pointer, std::string());
    const std::string cver = j.value("/compiler/version"_json_pointer, std::string());
    if (!cid.empty()) s += " / " + cid + " " + cver;
    if (j.contains("fflags") && j["fflags"].is_array()) {
        for (const auto& f : j["fflags"])
            if (f.is_string() && f.get<std::string>() != "/nologo") s += " " + f.get<std::string>();
    }
    return s;
}

// ---- process layer -------------------------------------------------------------------------------
void ensure_qt_application() {
    if (QCoreApplication::instance()) return;
    static int argc = 1;
    static char arg0[] = "geostat-workbench";
    static char* argv[] = {arg0, nullptr};
    static QCoreApplication* app = new QCoreApplication(argc, argv);
    (void)app;
}

Result<fs::path> make_stage_dir(const GslibEnvironment& env) {
    fs::path root = env.stage_root.empty() ? fs::path(QDir::tempPath().toStdWString()) / "gwr" : env.stage_root;
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) return stage_error("cannot create " + root.generic_string() + ": " + ec.message());
    for (int attempt = 0; attempt < 32; ++attempt) {
        fs::path d = root / random_hex(8);
        if (fs::create_directory(d, ec)) return d;
    }
    return stage_error("cannot create a run directory under " + root.generic_string());
}

Result<ProcessOutcome> run_process(const fs::path& exe, InvocationMode mode, const std::string& par_name,
                                   const fs::path& cwd, const GslibEnvironment& env, JobContext& ctx,
                                   const LineSink& sink) {
    ensure_qt_application();
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec))
        return make_gw_error(ErrorCode::FileNotFound, kNoExecutable, exe.generic_string() + " not found");
    ProcessOutcome out;
    ProcessRunner runner;
    QEventLoop loop;
    bool done = false;
    QObject::connect(&runner, &ProcessRunner::outputLine, &loop, [&](const QString& l) {
        out.console.push_back(str(l));
        if (sink) sink(out.console.back());
    });
    QObject::connect(&runner, &ProcessRunner::finished, &loop, [&](int code) {
        out.exit_code = code;
        done = true;
        loop.quit();
    });
    QObject::connect(&runner, &ProcessRunner::failedToStart, &loop, [&](const QString& why) {
        out.start_error = str(why);
        done = true;
        loop.quit();
    });
    QElapsedTimer clock;
    QElapsedTimer kill_clock;
    QTimer poll;
    poll.setInterval(25);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&]() {
        if (done) return;
        const bool timeout = env.timeout.count() > 0 && clock.elapsed() > env.timeout.count();
        if ((ctx.is_cancelled() || timeout) && !kill_clock.isValid()) {
            out.cancelled = ctx.is_cancelled();
            out.timed_out = !out.cancelled && timeout;
            kill_clock.start();
            runner.cancel();
        }
        // finished() is expected after cancel(); never wait for it forever.
        if (kill_clock.isValid() && kill_clock.elapsed() > 10000) {
            done = true;
            loop.quit();
        }
    });

    // OMP_NUM_THREADS for this child only (N-13: changing the shared process
    // environment around start() raced with concurrent runs).
    QProcessEnvironment penv = QProcessEnvironment::systemEnvironment();
    penv.insert(QStringLiteral("OMP_NUM_THREADS"), QString::number(std::max(1, env.omp_threads)));
    runner.setProcessEnvironment(penv);
    const QString qexe = QString::fromStdWString(exe.wstring());
    const QString qcwd = QString::fromStdWString(cwd.wstring());
    clock.start();
    if (mode == InvocationMode::Stdin) runner.runViaStdin(qexe, QString::fromStdString(par_name), qcwd);
    else runner.run(qexe, {QString::fromStdString(par_name)}, qcwd);
    out.started = true;
    poll.start();
    if (!done) loop.exec();
    poll.stop();
    if (!out.start_error.empty()) out.started = false;
    return out;
}

Result<StandaloneRun> run_standalone(const Operation& op, json values, const std::vector<StagedFile>& files,
                                     const GslibEnvironment& env, JobContext& ctx, const LineSink& sink) {
    if (op.backend != Backend::Gslib)
        return make_gw_error(ErrorCode::InvalidArgument, kNativeOperation, op.id() + " is a native operation");
    const fs::path exe = env.executable(str(op.schema.executable).empty() ? op.program() : str(op.schema.executable));
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec))
        return make_gw_error(ErrorCode::FileNotFound, kNoExecutable, exe.generic_string() + " not found");
    auto done = complete_values(op, std::move(values));
    if (!done) return done.error();
    auto dir = make_stage_dir(env);
    if (!dir) return dir.error();
    StandaloneRun r;
    r.dir = *dir;
    r.values = std::move(*done);
    std::set<std::string> fixed, outputs, taken;
    for (const auto& f : files) {
        if (!is_bare_ok(f.name))
            return make_gw_error(ErrorCode::InvalidArgument, kPathTooLong, "staged file '" + f.name + "'");
        if (auto w = f.write(r.dir / f.name); !w) return w.error();
        taken.insert(f.name);
    }
    for (const auto& f : op.file_fields()) {
        const auto v = r.values.contains(f) && r.values[f].is_string() ? r.values[f].get<std::string>() : std::string();
        if (taken.contains(v)) fixed.insert(f);
    }
    for (const auto& o : op.bindings.outputs) outputs.insert(o.field);
    if (auto s = stage_file_fields(op, r.values, r.dir, fixed, outputs, taken); !s) return s.error();
    auto text = write_par_text(op, r.values);
    if (!text) return text.error();
    r.par_text = *text;
    const std::string par_name = op.program().substr(0, 30) + ".par";
    if (auto w = write_text(r.dir / par_name, r.par_text); !w) return w.error();
    auto outcome = run_process(exe, op.schema.invocation, par_name, r.dir, env, ctx, sink);
    if (!outcome) return outcome.error();
    r.outcome = std::move(*outcome);
    return r;
}

// ---- project layer -------------------------------------------------------------------------------
PreparedRun::PreparedRun(PreparedRun&& o) noexcept
    : run(o.run), op(std::move(o.op)), bound(std::move(o.bound)), values(std::move(o.values)), exe(std::move(o.exe)),
      stage(std::move(o.stage)), workdir(std::move(o.workdir)), par_name(std::move(o.par_name)),
      exported_names(std::move(o.exported_names)), dataset(o.dataset), keep_stage(o.keep_stage),
      replace_outputs(std::move(o.replace_outputs)) {
    o.stage.clear();
}

PreparedRun& PreparedRun::operator=(PreparedRun&& o) noexcept {
    if (this != &o) {
        this->~PreparedRun();
        new (this) PreparedRun(std::move(o));
    }
    return *this;
}

PreparedRun::~PreparedRun() {
    std::error_code e;
    if (!keep_stage && !stage.empty()) fs::remove_all(stage, e);
}

RunOrchestrator::RunOrchestrator(GslibEnvironment env) : env_(std::move(env)) {}

Result<RunResult> RunOrchestrator::run(Project& project, const Operation& op, const BoundParameters& bound,
                                       JobContext& ctx, std::optional<ObjectId> parameter_set) {
    auto prep = prepare(project, op, bound, parameter_set);
    if (!prep) return prep.error();
    ProcessOutcome outcome = execute(*prep, ctx, sink_);
    return complete(project, std::move(*prep), std::move(outcome));
}

Result<PreparedRun> RunOrchestrator::prepare(Project& project, const Operation& op, const BoundParameters& bound,
                                             std::optional<ObjectId> parameter_set) const {
    // ---- preconditions (no RunRecord) ---------------------------------------------------------
    if (!bound.runnable()) {
        const Refusal& r = bound.refusals.front();
        Error e = r.error;
        e.message = "run blocked: " + e.message;
        if (detail_code(e).empty()) e.detail = std::string(kRefused) + (e.detail.empty() ? "" : ": " + e.detail);
        return e;
    }
    if (op.backend != Backend::Gslib)
        return make_gw_error(ErrorCode::InvalidArgument, kNativeOperation,
                             op.id() + " is a native operation; run it through its IOperation service");
    const std::string exe_name = str(op.schema.executable).empty() ? op.program() : str(op.schema.executable);
    const fs::path exe = env_.executable(exe_name);
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec))
        return make_gw_error(ErrorCode::FileNotFound, kNoExecutable, exe.generic_string() + " not found");

    json values = bound.values_json;
    std::vector<std::int64_t> seeds;
    const auto& b = op.bindings;
    if (!b.seed.empty()) {
        if (bound.seed_deferred) values[b.seed] = project.next_seed();
        if (auto s = number_value(values, b.seed)) seeds.push_back(static_cast<std::int64_t>(*s));
    }

    // ---- stage ------------------------------------------------------------------------------------
    auto stage_r = make_stage_dir(env_);
    if (!stage_r) return stage_r.error();
    PreparedRun prep;   // owns (and on error removes) the stage directory
    prep.stage = *stage_r;
    prep.keep_stage = env_.keep_stage;
    const fs::path stage = prep.stage;

    std::set<std::string> fixed, outputs, taken;
    if (bound.data_export) {
        const auto& ex = *bound.data_export;
        const Dataset* ds = project.get(Ref<Dataset>{ex.dataset});
        if (!ds) return stage_error("the bound dataset is no longer in the project");
        geoeas::PointExport pe;
        pe.columns = ex.columns;
        pe.weight_sets = ex.weight_sets;
        // The one export rule (gw/gslib/exchange.hpp): NaN -> 1e30, above the bound tmax.
        const geoeas::WriteOptions wo = exchange::point_write_options();
        auto table = exchange::point_table(*ds, pe, ex.origin_shift);
        if (!table) return table.error();
        if (ex.constant_z) {   // 2D data on the grid's first layer (conventions.md §4)
            const std::size_t rows = table->rows();
            table->names.emplace_back("z (grid zmn)");
            table->columns.emplace_back(rows, *ex.constant_z);
        }
        prep.exported_names = table->names;
        if (auto w = geoeas::write(stage / ex.file_name, *table, wo); !w) return w.error();
        fixed.insert(ex.field);
        values[ex.field] = ex.file_name;
        prep.dataset = ex.dataset;
    }
    if (bound.transform_export) {
        const auto& tx = *bound.transform_export;
        const TransformTable* t = project.get(Ref<TransformTable>{tx.table});
        if (!t) return stage_error("the bound transform table is no longer in the project");
        if (auto w = importers::write_trn(stage / tx.file_name, *t); !w) return w.error();
        fixed.insert(tx.field);
        values[tx.field] = tx.file_name;
    }
    if (bound.realizations_export) {   // m7: a GridStack as GSLIB realizations (postsim)
        const auto& rx = *bound.realizations_export;
        const GridStack* st = project.get(Ref<GridStack>{rx.stack});
        if (!st) return stage_error("the bound GridStack is no longer in the project");
        if (auto w = importers::write_realizations(stage / rx.file_name, *st, exchange::kMissingLow, project.name_of(rx.stack)); !w)
            return w.error();
        fixed.insert(rx.field);
        values[rx.field] = rx.file_name;
    }
    for (const auto& gx : bound.grid_input_exports) {   // M5: gridded inputs (docs/schema-grammar.md §5.3)
        auto t = grid_input_table(project, gx);
        if (!t) return t.error();
        geoeas::WriteOptions wo;
        wo.unest = gx.missing.value_or(exchange::kMissingLow);
        if (auto w = geoeas::write(stage / gx.file_name, *t, wo); !w) return w.error();
        fixed.insert(gx.field);
        values[gx.field] = gx.file_name;
    }
    for (const auto& o : b.outputs) outputs.insert(o.field);
    if (auto s = stage_file_fields(op, values, stage, fixed, outputs, taken); !s) return s.error();
    auto completed = complete_values(op, std::move(values));
    if (!completed) return completed.error();
    values = std::move(*completed);
    auto par_text = write_par_text(op, values);
    if (!par_text) return par_text.error();
    const std::string par_name = op.program().substr(0, 30) + ".par";
    if (auto w = write_text(stage / par_name, *par_text); !w) return w.error();

    // ---- record (Running) ------------------------------------------------------------------------
    RunRecord rec;
    rec.operation = op.id();
    rec.backend = RunRecord::Backend::Gslib;
    rec.backend_version = env_.version_string();
    rec.parameter_set = parameter_set;
    rec.parameters = values;
    rec.par_text = *par_text;
    rec.bindings = bound.bindings_json();
    rec.notes = bound.all_notes();
    rec.seeds = seeds;
    prep.run = project.begin_run(rec);
    prep.workdir = project.runs_root() / prep.run.to_string();
    prep.op = op;
    prep.bound = bound;
    prep.values = std::move(values);
    prep.exe = exe;
    prep.par_name = par_name;
    return prep;
}

ProcessOutcome RunOrchestrator::execute(const PreparedRun& prep, JobContext& ctx, const LineSink& sink) const {
    auto outcome_r = run_process(prep.exe, prep.op.schema.invocation, prep.par_name, prep.stage, env_, ctx, sink);
    ProcessOutcome outcome;
    if (outcome_r) outcome = std::move(*outcome_r);
    else outcome.start_error = outcome_r.error().message;
    return outcome;
}

Result<RunResult> RunOrchestrator::complete(Project& project, PreparedRun&& prep_in, ProcessOutcome outcome) const {
    PreparedRun prep = std::move(prep_in);   // owns the stage until this returns
    const Operation& op = prep.op;
    const BoundParameters& bound = prep.bound;
    const auto& b = op.bindings;
    json& values = prep.values;
    const fs::path& stage = prep.stage;
    const std::vector<std::string>& exported_names = prep.exported_names;
    const ObjectId run_id = prep.run;
    const Dataset* ds = prep.dataset ? project.get(Ref<Dataset>{*prep.dataset}) : nullptr;
    std::error_code ec;
    std::vector<std::string> notes;   // run notes added while importing (contracts-v3)

    RunResult result;
    result.run = run_id;
    result.workdir = prep.workdir;
    result.exit_code = outcome.exit_code;
    result.console = outcome.console;

    auto finish = [&](RunRecord::State st, std::string message, std::vector<ObjectId> outs) -> Result<RunResult> {
        result.state = st;
        result.message = message;
        result.outputs = outs;
        std::string tail = tail_of(outcome.console);
        tail += "[exit code " + std::to_string(outcome.exit_code) + "]\n";
        if (!message.empty()) tail += message + "\n";
        (void)write_text(stage / "console.log", tail_of(outcome.console, outcome.console.size()));
        if (auto c = copy_tree(stage, result.workdir); !c && message.empty()) {
            // Outputs were imported from the stage already; a copy failure is reported, not fatal.
            tail += c.error().message + "\n";
        }
        Project::RunCompletion done;
        done.state = st;
        done.outputs = std::move(outs);
        done.log_tail = std::move(tail);
        done.exit_code = outcome.exit_code;
        done.notes = notes;
        if (auto f = project.finish_run(run_id, std::move(done)); !f) return f.error();
        return result;
    };

    if (outcome.cancelled) return finish(RunRecord::State::Cancelled, "cancelled", {});
    if (!outcome.start_error.empty())
        return finish(RunRecord::State::Failed, "failed to start: " + outcome.start_error, {});
    if (outcome.timed_out)
        return finish(RunRecord::State::Failed,
                      "timed out after " + std::to_string(env_.timeout.count()) + " ms", {});

    // ---- check + parse (nothing is committed unless every expected output parses) --------------
    struct Pending {
        ObjectValue value;
        std::string name;
    };
    std::vector<Pending> pending;
    std::vector<Column> new_columns;
    std::vector<WeightSet> new_weights;
    std::vector<std::pair<ObjectId, TransformTable>> new_tables;
    std::optional<DeclusterResult> declus_result;
    bool any_expected = false;
    std::set<std::string> handled_fields;
    const std::string program = op.program();
    const fs::path grids_dir = result.workdir;

    for (const auto& o : b.outputs) {
        if (!o.when.empty()) {
            auto c = evaluate_condition(o.when, values);
            if (!c) return finish(RunRecord::State::Failed, "output condition: " + c.error().message, {});
            if (!*c) continue;
        }
        // M5: a program without grid fields (postik, trans, pfsim, gtsim) knows its output
        // geometry only from a bound grid input or GridStack; without one the file stays
        // in the run directory.
        if ((o.kind == OutputKind::Grid || o.kind == OutputKind::Realizations) && !o.grid.empty() && !b.grid &&
            (b.realizations || !b.grid_inputs.empty()) && !bound.grid) {
            notes.push_back(program + ": no grid input or GridStack gives the geometry of '" + o.field +
                            "'; the file stays in the run directory");
            continue;
        }
        if (!handled_fields.insert(o.field + "#" + std::string(output_kind_name(o.kind))).second) continue;
        any_expected = true;
        const std::string fname = values.contains(o.field) && values[o.field].is_string()
                                      ? values[o.field].get<std::string>()
                                      : std::string();
        const fs::path file = stage / fname;
        if (!fs::is_regular_file(file, ec))
            return finish(RunRecord::State::Failed,
                          "expected output '" + fname + "' (" + o.field + ") was not written" +
                              (console_has_error(outcome.console) ? "; the program reported an error" : ""),
                          {});
        const std::string label = program + ": " + fname;
        switch (o.kind) {
            case OutputKind::Grid: {
                const GridDef g = o.grid.empty() ? output_grid(bound, values) : (bound.grid ? *bound.grid : output_grid(bound, values));
                // E18: dual3d writes bare values, one per node, without a GeoEAS header.
                auto grid = o.headerless ? importers::headerless_grid(file, g, "value", o.unest)
                                         : importers::grid(file, g, o.unest);
                if (grid && o.headerless)
                    notes.push_back(program + ": " + fname + " has no GeoEAS header; read as " +
                                    std::to_string(g.cell_count()) + " values, one per grid node in GSLIB order (x fastest)");
                if (!grid) return finish(RunRecord::State::Failed, grid.error().message + " " + grid.error().detail, {});
                std::string grid_label = label;
                if (auto iout = number_value(values, "iout"); iout && (program == "postsim" || program == "postsim2")) {
                    // m7 (E-G-10/E18): band names of the native postsim (E-WS11-7).
                    auto names = importers::postsim_band_names(program, static_cast<int>(*iout));
                    if (names.size() == grid->bands.size()) {
                        grid->band_names = std::move(names);
                        static const char* kinds[] = {"", "E-type", "probability", "quantile", "interval", "variance"};
                        if (*iout >= 1 && *iout <= 5) grid_label += std::string(" (") + kinds[static_cast<int>(*iout)] + ")";
                    } else {
                        notes.push_back(program + ": " + std::to_string(grid->bands.size()) +
                                        " column(s) for iout = " + std::to_string(static_cast<int>(*iout)) +
                                        "; band names kept from the file");
                    }
                    if (*iout == 2)
                        notes.push_back(program + ": prob_above counts z >= cutoff (native postsim: z > cutoff); "
                                                  "-999 (no value) imported as NaN");
                    if (!bound.grid || !(g == *bound.grid))
                        notes.push_back(program + ": no GridStack or grid of this size gives the geometry; unit cells used");
                } else if (!o.bands.empty()) {
                    // M9: the native band names (estimate, variance) instead of the file's column names.
                    if (o.bands.size() == grid->bands.size()) {
                        grid->band_names = o.bands;
                        if (std::find(o.bands.begin(), o.bands.end(), "variance") != o.bands.end())
                            notes.push_back("std-dev convention: " + program +
                                            " writes the kriging variance (not a standard deviation) of a noise-free "
                                            "surface; an error nugget is not added at the data points");
                    } else {
                        notes.push_back(program + ": " + std::to_string(grid->bands.size()) +
                                        " column(s); band names kept from the file");
                    }
                }
                pending.push_back({ObjectValue{std::move(*grid)}, grid_label});
                break;
            }
            case OutputKind::Realizations: {
                if (!bound.grid) return finish(RunRecord::State::Failed, "realizations need a bound grid", {});
                std::int64_t nreal = 0;
                if (!o.count.empty())
                    if (auto n = number_value(values, o.count)) nreal = static_cast<std::int64_t>(*n);
                fs::create_directories(grids_dir, ec);
                const fs::path storage = grids_dir / (o.field + ".gwgrid");
                GridDef def = *bound.grid;
                std::string what = o.back_transformed ? "" : " (normal scores)";
                if (!o.stratigraphic_z.empty()) {
                    // E18: fluvsim's vertical axis is stratigraphic (nz layers of 1/nz), not the grid's Z.
                    const auto nz = number_value(values, o.stratigraphic_z);
                    if (!nz || *nz < 1)
                        return finish(RunRecord::State::Failed, "'" + o.stratigraphic_z + "' gives no layer count", {});
                    def = importers::stratigraphic_grid(*bound.grid, static_cast<std::int64_t>(*nz));
                    // gw::text::format_number: locale-independent (snprintf %g writes
                    // "12,5" under LC_NUMERIC=de_DE).
                    std::string note = program + ": Z is the relative stratigraphic position in [0, 1), not an "
                                                 "elevation: " +
                                       std::to_string(def.nz) + " layers, zmn = " + text::format_number(def.zmn, 10) +
                                       ", zsiz = " + text::format_number(def.zsiz, 10) + ", as " + program +
                                       " computes them";
                    if (auto t = number_value(values, "avgthick"))
                        note += "; the unit is avgthick = " + text::format_number(*t, 10) +
                                " physical units thick on average";
                    notes.push_back(note + "; x and y are the grid's");
                    what += " (stratigraphic Z)";
                }
                Result<GridStack> st = make_gw_error(ErrorCode::InvalidArgument, kStageFailed, "not read");
                if (o.snapshots) {
                    // E18: anneal writes a snapshot every 'interval' iterations; the last one of each
                    // realization is its final image. Its position in the file comes from the console.
                    const auto interval = number_value(values, o.snapshots->interval);
                    const auto iters = number_value(values, o.snapshots->iterations);
                    std::optional<std::vector<std::int64_t>> counts;
                    if (interval && iters)
                        counts = importers::snapshot_counts(outcome.console, nreal, static_cast<std::int64_t>(*interval),
                                                            static_cast<std::int64_t>(*iters));
                    const bool writes = interval && iters && *interval >= 1 && *iters >= 1;
                    if (!counts && writes && nreal == 1) counts.emplace();   // one realization: the file's last block
                    if (!counts) {
                        notes.push_back(program + ": " + fname + " is not imported, it stays in the run directory: " +
                                        (writes ? "the console does not tell how many snapshots each realization has"
                                                : o.snapshots->interval + " and " + o.snapshots->iterations +
                                                      " must be at least 1"));
                        continue;
                    }
                    st = importers::last_snapshots(file, def, *counts, o.unest, storage);
                    if (st) {
                        std::int64_t total = 0;
                        for (const std::int64_t c : *counts) total += c;
                        notes.push_back(program + ": the last snapshot of each realization (its final image) imported" +
                                        (counts->empty() ? std::string()
                                                         : "; " + std::to_string(total) + " snapshot(s) in " + fname));
                        what += " (final images)";
                    }
                } else {
                    st = importers::realizations(file, def, nreal, o.unest, storage);
                }
                if (!st) return finish(RunRecord::State::Failed, st.error().message + " " + st.error().detail, {});
                pending.push_back({ObjectValue{std::move(*st)}, label + what});
                break;
            }
            case OutputKind::Experimental: {
                auto setup = importers::gamv_setup(values);
                if (!setup) return finish(RunRecord::State::Failed, setup.error().message, {});
                // Variable numbers refer to the columns named on the data line.
                if (b.data && !b.data->variables.empty() && !exported_names.empty())
                    for (const auto& vf : b.data->variables)
                        if (auto c = number_value(values, vf); c && *c >= 1 && *c <= static_cast<double>(exported_names.size()))
                            setup->variable_names.push_back(exported_names[static_cast<std::size_t>(*c) - 1]);
                auto ev = importers::gamv(file, *setup);
                if (!ev) return finish(RunRecord::State::Failed, ev.error().message, {});
                if (ev->standardized) notes.push_back(program + ": isill = 1, sills divided by the data variance");
                pending.push_back({ObjectValue{std::move(*ev)}, label});
                break;
            }
            case OutputKind::ExperimentalGridded: {   // H1: gam on a regular grid
                auto setup = importers::gam_setup(values);
                if (!setup) return finish(RunRecord::State::Failed, setup.error().message, {});
                if (bound.realizations_export)   // the file is a GridStack written by the binder (one column)
                    setup->variable_names.push_back(project.name_of(bound.realizations_export->stack));
                auto ev = importers::gam(file, *setup);
                if (!ev) return finish(RunRecord::State::Failed, ev.error().message, {});
                if (ev->standardized) notes.push_back(program + ": isill = 1, sills divided by the data variance");
                pending.push_back({ObjectValue{std::move(*ev)}, label});
                break;
            }
            case OutputKind::CrossValidation: {   // H2: kt3d koption = 1; the dataset is not changed
                if (!ds) return finish(RunRecord::State::Failed, "cross-validation output without a bound dataset", {});
                std::optional<std::size_t> var;
                if (b.data && !b.data->variables.empty() && bound.data_export)
                    if (auto c = number_value(values, b.data->variables.front());
                        c && *c >= 1 && *c <= static_cast<double>(bound.data_export->columns.size()))
                        var = bound.data_export->columns[static_cast<std::size_t>(*c) - 1];
                if (!var || *var >= ds->columns.size())
                    return finish(RunRecord::State::Failed, "cross-validation: the validated variable is not a dataset column", {});
                std::vector<double> truth = ds->columns[*var].values;
                if (auto t = b.data->trim) {   // rows outside the trimming limits are not data
                    const auto lo = number_value(values, (*t)[0]), hi = number_value(values, (*t)[1]);
                    for (double& v : truth)
                        if ((lo && v < *lo) || (hi && v >= *hi)) v = std::nan("");
                }
                auto cv = importers::cross_validation(file, truth);
                if (!cv) return finish(RunRecord::State::Failed, cv.error().message, {});
                char buf[240];
                std::snprintf(buf, sizeof buf, "%s cross-validation of %zu points: ME %.6g, MSE %.6g, MSSE %.6g, r %.4f",
                              program.c_str(), cv->rows.size(), cv->mean_error, cv->mean_squared_error,
                              cv->mean_standardized_squared_error, cv->correlation);
                notes.emplace_back(buf);
                notes.push_back("std-dev convention: " + program +
                                " reports the kriging variance of a noise-free surface; estimates are written with "
                                "3 decimals (f12.3)");
                pending.push_back({ObjectValue{std::move(*cv)}, ds->columns[*var].name + " cross-validation (" + program + ")"});
                break;
            }
            case OutputKind::Varmap: {
                auto setup = importers::varmap_setup(values);
                if (!setup) return finish(RunRecord::State::Failed, setup.error().message, {});
                if (b.data && !b.data->variables.empty() && !exported_names.empty())
                    for (const auto& vf : b.data->variables)
                        if (auto c = number_value(values, vf); c && *c >= 1 && *c <= static_cast<double>(exported_names.size()))
                            setup->variable_names.push_back(exported_names[static_cast<std::size_t>(*c) - 1]);
                auto maps = importers::varmap(file, *setup);
                if (!maps) return finish(RunRecord::State::Failed, maps.error().message, {});
                if (setup->standardized) notes.push_back(program + ": isill = 1, sills divided by the data variance");
                int k = 0;
                for (auto& m : *maps) pending.push_back({ObjectValue{std::move(m)}, label + " #" + std::to_string(++k)});
                break;
            }
            case OutputKind::Points: {
                if (!ds) return finish(RunRecord::State::Failed, "points output without a bound dataset", {});
                auto cols = importers::points(file, exported_names, ds->row_count(), o.unest);
                if (!cols) return finish(RunRecord::State::Failed, cols.error().message, {});
                if (program == "declus") {
                    WeightSet w;
                    w.name = "declus";
                    w.w = cols->columns.back().values;
                    w.producer = run_id;
                    new_weights.push_back(std::move(w));
                    const std::string sumf = values.contains("sumfile") && values["sumfile"].is_string()
                                                 ? values["sumfile"].get<std::string>()
                                                 : std::string();
                    if (!sumf.empty() && fs::is_regular_file(stage / sumf, ec)) {
                        auto sr = importers::declus_summary(stage / sumf);
                        if (!sr) return finish(RunRecord::State::Failed, sr.error().message, {});
                        declus_result = std::move(*sr);
                    }
                } else {
                    for (auto& c : cols->columns) {
                        if (!cols->prefix_matched) c.name = program + ": " + c.name;
                        new_columns.push_back(std::move(c));
                    }
                }
                break;
            }
            case OutputKind::TransformTable: {
                auto t = importers::trn(file);
                if (!t) return finish(RunRecord::State::Failed, t.error().message, {});
                if (b.data && !b.data->variables.empty() && !exported_names.empty())
                    if (auto c = number_value(values, b.data->variables.front());
                        c && *c >= 1 && *c <= static_cast<double>(exported_names.size()))
                        t->source_variable = exported_names[static_cast<std::size_t>(*c) - 1];
                if (b.data && !b.data->weight.empty())
                    if (auto c = number_value(values, b.data->weight);
                        c && *c >= 1 && *c <= static_cast<double>(exported_names.size()))
                        t->weight_set = exported_names[static_cast<std::size_t>(*c) - 1];
                if (b.transform && b.transform->tails) {
                    const auto& f = *b.transform->tails;
                    if (auto v = number_value(values, f[0])) t->zmin = *v;
                    if (auto v = number_value(values, f[1])) t->zmax = *v;
                    if (auto v = number_value(values, f[2])) t->lower.option = static_cast<int>(*v);
                    if (auto v = number_value(values, f[3])) t->lower.param = *v;
                    if (auto v = number_value(values, f[4])) t->upper.option = static_cast<int>(*v);
                    if (auto v = number_value(values, f[5])) t->upper.param = *v;
                }
                new_tables.emplace_back(ObjectId::generate(), std::move(*t));
                break;
            }
            case OutputKind::ModelCurve: {
                // Validated only (contracts-v3): model curves are not stored; they are
                // recomputed from the model with gw::model_curve (model_curve.hpp).
                auto curves = importers::vmodel(file);
                if (!curves) return finish(RunRecord::State::Failed, curves.error().message, {});
                notes.push_back("model curves (" + fname + ") validated, not stored: recompute with gw::model_curve");
                break;
            }
        }
    }
    if (!any_expected && console_has_error(outcome.console))
        return finish(RunRecord::State::Failed, "the program reported an error (no outputs declared)", {});

    // ---- commit -----------------------------------------------------------------------------------
    // Re-run: earlier outputs to update in place, taken by kind in order.
    std::vector<ObjectId> replaceable;
    for (ObjectId id : prep.replace_outputs)
        if (project.contains(id) && !project.get(Ref<Dataset>{id})) replaceable.push_back(id);
    auto take_old = [&](ObjectKind kind) -> std::optional<ObjectId> {
        for (auto it = replaceable.begin(); it != replaceable.end(); ++it)
            if (auto info = project.info(*it); info && info->kind == kind) {
                const ObjectId id = *it;
                replaceable.erase(it);
                return id;
            }
        return std::nullopt;
    };
    const bool replacing = !prep.replace_outputs.empty();
    std::optional<ObjectId> old_declus = declus_result ? take_old(ObjectKind::DeclusterResult) : std::nullopt;
    std::vector<std::optional<ObjectId>> old_tables;
    for (std::size_t i = 0; i < new_tables.size(); ++i) {
        old_tables.push_back(take_old(ObjectKind::TransformTable));
        if (old_tables.back()) new_tables[i].first = *old_tables.back();
    }
    std::vector<ObjectId> created;
    std::map<ObjectId, Revision> dep_revs;
    for (const auto& fb : bound.bindings)
        if (!fb.source.is_null() && project.contains(fb.source)) dep_revs.emplace(fb.source, fb.rev);
    // Review UI H1: the exported dataset is a dependency on the columns and weight
    // sets written to the data file only, at the revision that was bound, so the
    // columns / weights this run adds to the dataset do not stale its own results
    // or unrelated ones.
    std::vector<Dependency> deps;
    for (const auto& [id, rev] : dep_revs) {
        if (bound.data_export && id == bound.data_export->dataset && ds) {
            const auto& ex = *bound.data_export;
            auto part_of_file_column = [&](std::size_t k) -> std::string {   // 0-based column of the data file
                if (k < ex.columns.size())
                    return ex.columns[k] < ds->columns.size() ? column_part(ds->columns[ex.columns[k]].name) : std::string();
                k -= ex.columns.size();
                return k < ex.weight_sets.size() ? weight_part(ex.weight_sets[k]) : std::string();
            };
            // The columns the program reads: the column-number fields of the data role.
            std::vector<std::string> parts;
            if (b.data) {
                std::vector<std::string> fields{b.data->x, b.data->y, b.data->z, b.data->weight, b.data->secondary};
                fields.insert(fields.end(), b.data->variables.begin(), b.data->variables.end());
                for (const auto& f : fields) {
                    if (f.empty()) continue;
                    const auto c = number_value(values, f);
                    if (!c || *c < 1) continue;
                    auto part = part_of_file_column(static_cast<std::size_t>(*c) - 1);
                    if (!part.empty() && std::find(parts.begin(), parts.end(), part) == parts.end())
                        parts.push_back(std::move(part));
                }
            }
            if (parts.empty())   // no column fields known: everything written to the file
                for (std::size_t k = 0; k < ex.columns.size() + ex.weight_sets.size(); ++k)
                    if (auto part = part_of_file_column(k); !part.empty()) parts.push_back(std::move(part));
            for (const auto& gx : bound.grid_input_exports)   // M5: a column of the same dataset as a grid input
                if (gx.kind == ObjectKind::Dataset && gx.source.object == id)
                    if (auto part = column_part(gx.source.band); std::find(parts.begin(), parts.end(), part) == parts.end())
                        parts.push_back(std::move(part));
            for (auto& part : parts) deps.push_back(Dependency{id, rev, std::move(part)});
            if (!parts.empty()) continue;
        }
        deps.push_back(Dependency{id, rev});
    }
    std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
    std::optional<ObjectId> updated_dataset;

    const bool touches_dataset = !new_columns.empty() || !new_weights.empty() || !new_tables.empty();
    if (touches_dataset && ds && bound.data_export) {
        const ObjectId ds_id = bound.data_export->dataset;
        Dataset updated = *ds;
        std::vector<std::string> names;
        for (const auto& c : updated.columns) names.push_back(c.name);
        for (auto& c : new_columns) {
            if (replacing)
                if (auto at = updated.column_index(c.name)) {   // re-run: overwrite the column of that name
                    updated.columns[*at].values = std::move(c.values);
                    continue;
                }
            c.name = unique_name(names, c.name);
            names.push_back(c.name);
            updated.columns.push_back(std::move(c));
            updated.roles[ColumnRole::Variable].push_back(updated.columns.size() - 1);
        }
        std::vector<std::string> wnames;
        for (const auto& w : updated.weights) wnames.push_back(w.name);
        std::optional<std::string> old_weight_name;
        if (old_declus)
            if (const auto* od = project.get(Ref<DeclusterResult>{*old_declus}); od && !od->weight_set.empty())
                old_weight_name = od->weight_set;
        for (auto& w : new_weights) {
            WeightSet* existing = nullptr;
            if (old_weight_name)
                for (auto& ow : updated.weights)
                    if (ow.name == *old_weight_name) existing = &ow;
            if (existing) {   // re-run: overwrite the weight set the replaced summary names
                w.name = existing->name;
                if (declus_result) declus_result->weight_set = w.name;
                *existing = std::move(w);
                old_weight_name.reset();
                continue;
            }
            w.name = unique_name(wnames, w.name);
            wnames.push_back(w.name);
            if (declus_result) declus_result->weight_set = w.name;
            updated.weights.push_back(std::move(w));
        }
        for (const auto& [tid, t] : new_tables) {
            const bool listed = std::any_of(updated.transforms.begin(), updated.transforms.end(),
                                            [&](const Ref<TransformTable>& r) { return r.id == tid; });
            if (!listed) updated.transforms.push_back(Ref<TransformTable>{tid});
        }
        // Review UI M10: the dataset update is part of the one undo entry of the import.
        cmds.push_back(replace_object(project, ds_id, ObjectValue{std::move(updated)}));
        updated_dataset = ds_id;
    }

    std::vector<ObjectId> added;
    if (updated_dataset) added.push_back(*updated_dataset);
    for (std::size_t i = 0; i < new_tables.size(); ++i) {
        auto& [tid, t] = new_tables[i];
        if (old_tables[i]) cmds.push_back(replace_object(project, tid, ObjectValue{std::move(t)}, deps));
        else cmds.push_back(add_object(project, tid, ObjectValue{std::move(t)}, program + ": transform table", deps));
        added.push_back(tid);
    }
    if (declus_result) {
        if (auto v = number_value(values, "iminmax")) {
            // N-69: the size whose weights declus.out holds (declus.f's own rule).
            const auto nc = number_value(values, "ncell");
            importers::declus_choose_optimum(*declus_result, *v != 0.0, nc ? static_cast<int>(*nc) : 0);
        }
        if (bound.data_export && ds && b.data && !b.data->variables.empty())
            if (auto c = number_value(values, b.data->variables.front());
                c && *c >= 1 && *c <= static_cast<double>(exported_names.size()))
                declus_result->variable = exported_names[static_cast<std::size_t>(*c) - 1];
        if (old_declus) {
            cmds.push_back(replace_object(project, *old_declus, ObjectValue{std::move(*declus_result)}, deps));
            added.push_back(*old_declus);
        } else {
            const ObjectId id = ObjectId::generate();
            cmds.push_back(add_object(project, id, ObjectValue{std::move(*declus_result)}, program + ": summary", deps));
            added.push_back(id);
        }
    }
    for (auto& p : pending) {
        if (auto old = replacing ? take_old(kind_of(p.value)) : std::nullopt) {
            cmds.push_back(replace_object(project, *old, std::move(p.value), deps));
            added.push_back(*old);
            continue;
        }
        const ObjectId id = ObjectId::generate();
        cmds.push_back(add_object(project, id, std::move(p.value), p.name, deps));
        added.push_back(id);
    }
    if (!cmds.empty()) {
        const std::string label = (replacing ? "Re-run " : "Import ") + op.id() + " results";
        if (auto r = project.execute(make_macro_command(label, std::move(cmds))); !r)
            return finish(RunRecord::State::Failed, "cannot add the results: " + r.error().message, created);
        created.insert(created.end(), added.begin(), added.end());
    }
    return finish(RunRecord::State::Succeeded, {}, created);
}

}  // namespace gw::gslib
