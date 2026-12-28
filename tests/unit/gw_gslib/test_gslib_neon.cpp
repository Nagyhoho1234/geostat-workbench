// Regression tests for the Neon review fix round (n1: gw_gslib side).
// Each TEST_CASE names the finding (N-xx) it pins.
#include "gslib_test_support.hpp"

#include "gw/gslib/rerun.hpp"
#include "gw/model/convention/par_variogram.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/csv.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QtGlobal>

#include <chrono>
#include <clocale>
#include <cstdio>
#include <cmath>
#include <fstream>
#include <iterator>
#include <regex>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

// Small categorical dataset: codes 1, 2, 3 with proportions 0.5, 0.3, 0.2.
Dataset categorical_dataset() {
    Dataset d;
    d.name = "facies";
    Column x{"X", {}}, y{"Y", {}}, f{"Facies", {}};
    const double codes[] = {1, 1, 1, 1, 1, 2, 2, 2, 3, 3};
    for (int i = 0; i < 10; ++i) {
        x.values.push_back(i * 3.0);
        y.values.push_back((i % 3) * 4.0);
        f.values.push_back(codes[i]);
    }
    d.columns = {x, y, f};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

}  // namespace

TEST_CASE("N-10: categorical sisim/ik3d bind class proportions, not a cdf", "[gslib][binder][neon]") {
    ensure_qt_application();
    Project p;
    const auto ds = gwtest::add(p, categorical_dataset(), "facies");
    const auto grid = gwtest::add(p, gwtest::cluster_grid(), "grid");
    const auto model = gwtest::add(p, gwtest::unit_sill_model(), "m");
    BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.grid = Ref<GridDef>{grid};
    ctx.model = Ref<VariogramModel>{model};
    for (const char* prog : {"sisim", "ik3d"}) {
        const std::string cdf = std::string(prog) == "ik3d" ? "gcdf" : "cdf";
        auto op = gwtest::op(prog);
        // Categorical: thresholds are the codes, the list holds the pdf.
        auto b = Binder{}.bind(op, ctx, p, json{{"ivtype", 0}}, {});
        REQUIRE(b.has_value());
        CHECK(b->values_json["ncut"] == 3);
        CHECK(b->values_json["thres"] == json({1.0, 2.0, 3.0}));
        REQUIRE(b->values_json[cdf].size() == 3);
        CHECK(b->values_json[cdf][0].get<double>() == Approx(0.5));
        CHECK(b->values_json[cdf][1].get<double>() == Approx(0.3));
        CHECK(b->values_json[cdf][2].get<double>() == Approx(0.2));
        // With an indicator set the set's codes are used, still as a pdf.
        IndicatorModelSet set;
        set.cutoffs = {1.0, 2.0, 3.0};
        for (int i = 0; i < 3; ++i) set.models.push_back(gwtest::unit_sill_model());
        BindingContext c2 = ctx;
        c2.indicator_models = Ref<IndicatorModelSet>{gwtest::add(p, set, "ik")};
        auto bi = Binder{}.bind(op, c2, p, json{{"ivtype", 0}}, {});
        REQUIRE(bi.has_value());
        REQUIRE(bi->values_json[cdf].size() == 3);
        CHECK(bi->values_json[cdf][2].get<double>() == Approx(0.2));   // a cdf would be 1.0
        // Continuous (ivtype 1) keeps the cumulative form.
        auto bc = Binder{}.bind(op, c2, p, json{{"ivtype", 1}}, {});
        REQUIRE(bc.has_value());
        CHECK(bc->values_json[cdf][2].get<double>() == Approx(1.0));
    }
}

TEST_CASE("N-40: bigaus keeps its cumulative-probability cutoffs (no data-unit binding)", "[gslib][binder][neon]") {
    ensure_qt_application();
    auto op = gwtest::op("bigaus");
    CHECK_FALSE(op.bindings.cutoffs.has_value());
    Project p;
    IndicatorModelSet set;
    set.cutoffs = {0.5, 2.5, 7.0};
    for (int i = 0; i < 3; ++i) set.models.push_back(gwtest::unit_sill_model());
    BindingContext ctx;
    ctx.indicator_models = Ref<IndicatorModelSet>{gwtest::add(p, set, "ik")};
    ctx.model = Ref<VariogramModel>{gwtest::add(p, gwtest::unit_sill_model(), "m")};
    auto b = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    for (const auto& c : b->values_json["cutoffs"]) CHECK(c.get<double>() < 1.0);
}

TEST_CASE("N-11: a postsim re-run binds its recorded GridStack and re-exports it", "[gslib][rerun][neon]") {
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("neon_n11");
    GridDef g;
    g.nx = 3;
    g.ny = 2;
    g.nz = 1;
    auto st = GridStack::create(g, 2, dir / "s.gwgrid");
    REQUIRE(st.has_value());
    for (std::int64_t r = 0; r < 2; ++r) REQUIRE(st->write(r, std::vector<float>(6, 1.0f + static_cast<float>(r))).has_value());
    Project p;
    const ObjectId sid = gwtest::add(p, std::move(*st), "realizations");
    auto op = gwtest::op("postsim");
    RunRecord rec;
    rec.operation = "gslib.postsim";
    rec.backend = RunRecord::Backend::Gslib;
    rec.bindings = json{{"datafl", {{"source", sid.to_string()}, {"role", "realizations.file"}}}};
    rec.parameters = json{{"datafl", "realiz.dat"}, {"iout", 1}};
    auto rb = rerun_binding(p, rec, op);
    REQUIRE(rb.context.realizations_input);
    CHECK(rb.context.realizations_input->id == sid);
    auto b = Binder{}.bind(op, rb.context, p, rb.values, rb.pins);
    REQUIRE(b.has_value());
    CHECK(b->runnable());
    REQUIRE(b->realizations_export);
    CHECK(b->realizations_export->stack == sid);
    CHECK(b->values_json["nsim"] == 2);
}

namespace {
Operation fake_op(const std::string& name) {
    auto o = find_operation(fs::path(GW_FAKE_SCHEMAS_DIR), name);
    REQUIRE(o.has_value());
    return std::move(*o);
}
RunResult run_fake(Project& p, ObjectId grid, json user, int omp, std::chrono::milliseconds timeout) {
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{grid};
    auto op = fake_op("fake_argv");
    auto b = Binder{}.bind(op, ctx, p, user, {});
    REQUIRE(b.has_value());
    GslibEnvironment env;
    env.bin_dir = fs::path(GW_FAKE_BIN_DIR);
    env.stage_root = gwtest::work_dir("neon_stage_" + std::to_string(user.value("mode", 0)));
    env.omp_threads = omp;
    env.timeout = timeout;
    RunOrchestrator orch(env);
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    return std::move(*r);
}
bool has_line(const std::vector<std::string>& c, const std::string& s) {
    for (const auto& l : c)
        if (l == s) return true;
    return false;
}
}  // namespace

TEST_CASE("N-13/N-67: per-process OMP_NUM_THREADS, the unterminated last line is kept", "[gslib][orchestrator][neon]") {
    ensure_qt_application();
    Project p;
    GridDef g;
    g.nx = 2;
    g.ny = 2;
    const ObjectId grid = gwtest::add(p, g, "grid");
    const bool had = qEnvironmentVariableIsSet("OMP_NUM_THREADS");
    const QByteArray before = qgetenv("OMP_NUM_THREADS");
    auto r = run_fake(p, grid, json{{"mode", 8}}, 3, std::chrono::milliseconds(60000));
    CHECK(r.state == RunRecord::State::Succeeded);
    CHECK(has_line(r.console, "omp=3"));
    CHECK(has_line(r.console, "last line without newline"));
    // The parent's environment is never touched.
    CHECK(qEnvironmentVariableIsSet("OMP_NUM_THREADS") == had);
    CHECK(qgetenv("OMP_NUM_THREADS") == before);
}

TEST_CASE("N-14: an argv program that prompts on stdin gets EOF instead of hanging", "[gslib][orchestrator][neon]") {
    ensure_qt_application();
    Project p;
    GridDef g;
    g.nx = 2;
    g.ny = 2;
    const ObjectId grid = gwtest::add(p, g, "grid");
    auto r = run_fake(p, grid, json{{"mode", 9}}, 1, std::chrono::milliseconds(20000));
    CHECK(r.state == RunRecord::State::Succeeded);
    CHECK(has_line(r.console, "stdin returned"));
}

TEST_CASE("N-14: the plotting programs without getarg read their .par name from stdin", "[gslib][schemas][neon]") {
    for (const char* prog : {"locmap", "pixelplt", "probplt", "qpplt", "scatplt", "bivplt", "vargplt"}) {
        INFO(prog);
        CHECK(gwtest::op(prog).schema.invocation == InvocationMode::Stdin);
    }
}

TEST_CASE("N-15: Fortran readparm never blanks str past its declared length", "[gslib][fortran][neon]") {
    // A 'do i=1,512 / str(i:i) = ' '' loop needs str*512 in the same file.
    const fs::path root = gwtest::repo_root() / "third_party/gslib";
    REQUIRE(fs::is_directory(root));
    const std::regex loop(R"(do\s+i\s*=\s*1\s*,\s*512\s*\n\s*str\(i:i\))", std::regex::icase);
    const std::regex decl512(R"(str\s*\*\s*512)", std::regex::icase);
    int checked = 0;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        if (e.path().extension() != ".f") continue;
        std::ifstream in(e.path(), std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!std::regex_search(text, loop)) continue;
        ++checked;
        INFO(e.path().generic_string());
        CHECK(std::regex_search(text, decl512));
    }
    CHECK(checked > 0);
}

TEST_CASE("N-12/N-43: the bound search ellipsoid is float-safe and has major >= minor", "[gslib][binder][neon]") {
    ensure_qt_application();
    Project p;
    const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const auto grid = gwtest::add(p, gwtest::cluster_grid(), "grid");
    const auto model = gwtest::add(p, gwtest::unit_sill_model(), "m");
    BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.grid = Ref<GridDef>{grid};
    ctx.model = Ref<VariogramModel>{model};
    auto op = gwtest::op("kt3d");

    SessionSearch unlimited;   // 1e21 in every direction
    ctx.session_search = unlimited;
    auto b = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    for (const char* f : {"radius", "radius1", "radius2"}) {
        const double r = b->values_json[f].get<double>();
        CHECK(r < 1e18);                       // r*r stays finite in single precision
        CHECK(r >= 50.0 * std::sqrt(2.0));     // still covers the 50 x 50 area
    }

    SessionSearch s;
    s.radii = {10.0, 20.0, 5.0};
    s.angles = {30.0, 0.0, 0.0};
    ctx.session_search = s;
    b = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    CHECK(b->values_json["radius"].get<double>() == Approx(20.0));
    CHECK(b->values_json["radius1"].get<double>() == Approx(10.0));
    CHECK(b->values_json["radius2"].get<double>() == Approx(5.0));
    CHECK(b->values_json["sang1"].get<double>() == Approx(120.0));

    // A pinned angle leaves the ellipsoid as given.
    b = Binder{}.bind(op, ctx, p, json{{"sang1", 30.0}}, {"sang1"});
    REQUIRE(b.has_value());
    CHECK(b->values_json["radius"].get<double>() == Approx(10.0));
}

TEST_CASE("N-18: .par and GeoEAS writers ignore a comma-decimal LC_NUMERIC", "[gslib][locale][neon]") {
    ensure_qt_application();
    const std::string saved = std::setlocale(LC_NUMERIC, nullptr);
    const char* got = nullptr;
    for (const char* name : {"de-DE", "de_DE.UTF-8", "de_DE", "German", "hu_HU.UTF-8"})
        if ((got = std::setlocale(LC_NUMERIC, name)) != nullptr) break;
    if (!got) SKIP("no comma-decimal locale installed");
    char probe[16];
    std::snprintf(probe, sizeof probe, "%.1f", 0.5);
    const bool comma = std::string(probe) == "0,5";
    // .par text
    auto op = gwtest::op("kt3d");
    json v = json{{"tmin", -0.5}, {"xsiz", 2.5}, {"c0", 0.25}};
    auto text = write_par_text(op, v);
    // GeoEAS
    geoeas::Table t;
    t.title = "t";
    t.names = {"a"};
    t.columns = {{1.5, 2.25}};
    geoeas::WriteOptions wo;
    wo.precision = 6;
    const std::string g = geoeas::format(t, wo);
    // Variogram lines
    convention::GslibModel m;
    m.c0 = 0.5;
    m.structures.push_back(convention::GslibStructure{1, 0.75, 12.5, 6.5, 3.5, 30.5, 0.0, 0.0});
    const auto lines = convention::par::write_lines(m, convention::par::Shape::Gslib3d2Line);
    std::setlocale(LC_NUMERIC, saved.c_str());
    CHECK(comma);   // the locale really uses a decimal comma
    REQUIRE(text.has_value());
    CHECK(text->find("-0.5") != std::string::npos);
    CHECK(text->find("2.5") != std::string::npos);
    CHECK(text->find("0,5") == std::string::npos);
    CHECK(g.find("1.5") != std::string::npos);
    CHECK(g.find("2.25") != std::string::npos);
    std::string all;
    for (const auto& l : lines) all += l + "\n";
    CHECK(all.find("12.5") != std::string::npos);
    CHECK(all.find("0,75") == std::string::npos);
}

TEST_CASE("N-38/N-39: no output binding without a dataset to attach it to", "[gslib][schemas][neon]") {
    CHECK(gwtest::op("addcoord2").bindings.outputs.empty());
    for (const auto& o : gwtest::op("kt3d").bindings.outputs) CHECK(o.kind != OutputKind::Points);
}

TEST_CASE("N-44: a pure-nugget model is written with nst = 1 (zero-sill structure)", "[gslib][convert][neon]") {
    VariogramModel m;
    m.nugget_micro = 0.7;
    auto g = convention::to_gslib(m);
    REQUIRE(g.has_value());
    REQUIRE(g->value.structures.size() == 1);
    CHECK(g->value.structures[0].cc == 0.0);
    CHECK(g->value.c0 == Approx(0.7));
    const auto lines = convention::par::write_lines(g->value, convention::par::Shape::Gslib3d2Line);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines[0].rfind("1 ", 0) == 0);   // nst
}

TEST_CASE("N-45: variogram .par lines with CRLF endings read back", "[gslib][convert][neon]") {
    convention::GslibModel m;
    m.c0 = 0.1;
    m.structures.push_back(convention::GslibStructure{1, 0.9, 10.0, 5.0, 2.0, 30.0, 0.0, 0.0});
    auto lines = convention::par::write_lines(m, convention::par::Shape::Gslib3d2Line);
    for (auto& l : lines) {
        // Only the values, then CR (a CRLF file read line by line keeps the CR).
        const auto dash = l.find(" -");   // all values here are positive
        if (dash != std::string::npos) l = l.substr(0, dash);
        while (!l.empty() && l.back() == ' ') l.pop_back();
        l += "\r";
    }
    std::size_t pos = 0;
    auto back = convention::par::read_lines(lines, pos, convention::par::Shape::Gslib3d2Line);
    INFO((back ? std::string() : back.error().message));
    REQUIRE(back.has_value());
    REQUIRE(back->structures.size() == 1);
    CHECK(back->structures[0].aa_hmin == Approx(5.0));
}

TEST_CASE("N-76: GSLIB programs are counted by the platform rule", "[gslib][neon]") {
    const fs::path dir = gwtest::work_dir("neon_n76");
#ifdef _WIN32
    for (const char* f : {"kt3d.exe", "GAMV.EXE", "readme.txt"}) std::ofstream(dir / f) << "x";
    CHECK(count_gslib_programs(dir) == 2);
#else
    for (const char* f : {"kt3d", "gamv", "readme.txt"}) std::ofstream(dir / f) << "x";
    fs::permissions(dir / "kt3d", fs::perms::owner_exec, fs::perm_options::add);
    fs::permissions(dir / "gamv", fs::perms::owner_exec, fs::perm_options::add);
    CHECK(count_gslib_programs(dir) == 2);
#endif
    CHECK(count_gslib_programs(dir / "missing") == 0);
}

TEST_CASE("N-19/N-20/N-50: CSV sniffing, column numbers, missing counts", "[csv][neon]") {
    // N-19: headerless decimal-comma data with ';' delimiters.
    auto a = csv::parse("1,5;2,5;3,5\n4,5;5,5;6,5\n");
    REQUIRE(a.has_value());
    CHECK(a->delimiter == csv::Delimiter::Semicolon);
    REQUIRE(a->table.columns.size() == 3);
    CHECK(a->table.columns[0][0] == Approx(1.5));
    // N-20: a long digit string is not a column (no exception).
    const std::vector<std::string> names{"x", "y", "v"};
    CHECK_FALSE(csv::find_column(names, "99999999999999999999999").has_value());
    CHECK(csv::find_column(names, "2") == std::optional<std::size_t>(1));
    // N-50: an empty field in a dropped text column is not a missing cell.
    auto b = csv::parse("x,y,name,v\n1,2,a,3\n4,5,,6\n7,8,c,\n");
    REQUIRE(b.has_value());
    CHECK(b->text_columns == std::vector<std::string>{"name"});
    CHECK(b->missing_cells == 1);
}
