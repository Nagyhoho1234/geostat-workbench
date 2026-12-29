// .gwproj v1 persistence (contract C6, docs/gwproj-v1.md): round trip of every
// object kind, header/object versioning, sidecar layout, incremental saves.
#include "test_support.hpp"

#include "file_io.hpp"
#include "json_codec.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <fstream>

using namespace gw;
using gwtest::add;
using gwtest::run;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

json read_json_file(const fs::path& p) {
    std::ifstream in(p);
    return json::parse(in);
}
void write_json_file(const fs::path& p, const json& j) {
    std::ofstream out(p, std::ios::trunc);
    out << j.dump(2);
}

struct EveryKind {
    std::map<ObjectKind, ObjectId> ids;
};

// One object of every kind, with dependencies, NaNs and enums.
EveryKind fill_every_kind(Project& p, const fs::path& scratch) {
    EveryKind k;
    auto put = [&](ObjectValue v, const std::string& name, std::vector<Dependency> deps = {}) {
        const auto kind = kind_of(v);
        k.ids[kind] = add(p, std::move(v), name, std::move(deps));
    };
    put(gwtest::sample_dataset(1), "data");
    const auto d = k.ids[ObjectKind::Dataset];
    put(gwtest::sample_model(2), "model", {{d, 1}});
    IndicatorModelSet ims;
    ims.cutoffs = {0.5, 1.0};
    ims.models = {gwtest::sample_model(3), gwtest::sample_model(4)};
    put(ims, "indicators");
    CoregionalizationModel cm;
    cm.variables = {"Cu", "Au"};
    cm.models = {{gwtest::sample_model(5), gwtest::sample_model(6)}, {gwtest::sample_model(7)}};
    put(cm, "coreg");
    put(gwtest::sample_experimental(8), "exp", {{d, 1}});
    VariogramMap vm;
    vm.lag_grid.nx = 3;
    vm.lag_grid.ny = 3;
    vm.lag_grid.xmn = -10;
    vm.lag_grid.ymn = -10;
    vm.lag_grid.xsiz = 10;
    vm.lag_grid.ysiz = 10;
    vm.est = Estimator::Madogram;
    vm.head = vm.tail = "Cu";
    vm.values = {1, 2, 3, 4, gwtest::kNaN, 6, 7, 8, 9};
    vm.pairs = {1, 2, 3, 4, 0, 6, 7, 8, 9};
    put(vm, "varmap");
    GridDef gd;
    gd.nx = 10;
    gd.ny = 20;
    gd.nz = 3;
    gd.xmn = 0.5;
    gd.zsiz = 2.5;
    put(gd, "griddef");
    put(gwtest::sample_grid(9), "grid", {{d, 1}});
    auto stack = GridStack::create(gwtest::sample_grid(1).def, 3, scratch / "outside.gwgrid");
    REQUIRE(stack);
    for (std::int64_t r = 0; r < 3; ++r) {
        std::vector<float> v(static_cast<std::size_t>(stack->def().cell_count()), static_cast<float>(r) + 0.25f);
        v[0] = std::numeric_limits<float>::quiet_NaN();
        REQUIRE(stack->write(r, v));
    }
    put(*stack, "realizations");
    TransformTable tt;
    tt.kind = TransformTable::Kind::NormalScore;
    tt.source_variable = "Cu";
    tt.weight_set = "declus";
    tt.table = {{0.1, -2.0}, {0.5, 0.0}, {2.0, 2.0}};
    tt.lower = {2, 0.5};
    tt.upper = {4, 1.5};
    tt.zmin = 0.0;
    tt.zmax = 10.0;
    put(tt, "nscore", {{d, 1}});
    DeclusterResult dr;
    dr.method = DeclusterResult::Method::GslibDeclus;
    dr.variable = "Cu";
    dr.weight_set = "declus";
    dr.cell_sizes = {1, 2, 3};
    dr.declustered_means = {1.5, 1.4, 1.45};
    dr.chosen_cell_size = 2;
    dr.naive_mean = 1.6;
    dr.declustered_mean = 1.4;
    put(dr, "declus");
    CrossValidation cv;
    cv.rows = {0, 2, 4};
    cv.true_value = {1, 2, 3};
    cv.estimate = {1.1, gwtest::kNaN, 2.9};
    cv.variance = {0.1, 0.2, 0.3};
    cv.mean_error = 0.01;
    cv.correlation = 0.9;
    put(cv, "xval");
    ReproductionCheck rc;
    rc.data_variogram = gwtest::sample_experimental(10);
    rc.realization_variograms = {gwtest::sample_experimental(11), gwtest::sample_experimental(12)};
    rc.p05 = {{0.1, 0.2}};
    rc.p50 = {{0.2, 0.3}};
    rc.p95 = {{0.3, gwtest::kNaN}};
    rc.quantile_levels = {0.1, 0.5, 0.9};
    rc.data_quantiles = {1, 2, 3};
    rc.realization_quantiles = {{1.1, 2.1, 3.1}, {0.9, 1.9, 2.9}};
    put(rc, "repro");
    ParameterSet ps;
    ps.operation = "gslib.sgsim";
    ps.values = json{{"nsim", 10}, {"structures", json::array({json{{"it", 1}, {"cc", 0.9}}})}};
    ps.overrides["seed"] = 12345;
    put(ps, "sgsim params");

    RunRecord rr;
    rr.operation = "gslib.sgsim";
    rr.backend = RunRecord::Backend::Gslib;
    rr.backend_version = "gslib-reborn 7a2f144";
    rr.parameter_set = k.ids[ObjectKind::ParameterSet];
    rr.parameters = json{{"nsim", 10}};
    rr.par_text = "START OF PARAMETERS:\n...\n";
    rr.bindings = json{{"nst", {{"role", "variogram"}, {"source", k.ids[ObjectKind::VariogramModel].to_string()}}}};
    rr.notes = {"sills rescaled"};
    rr.seeds = {69069, 69071};
    rr.exit_code = 0;
    rr.log_tail = "sgsim finished";
    const auto run_id = p.begin_run(rr);
    REQUIRE(p.finish_run(run_id, RunRecord::State::Succeeded, {k.ids[ObjectKind::GridStack]}));
    k.ids[ObjectKind::RunRecord] = run_id;
    return k;
}

}  // namespace

TEST_CASE("round trip of every object kind", "[persist]") {
    gwtest::TempDir tmp("gwproj_rt");
    Project p;
    p.set_name("Round trip");
    const auto k = fill_every_kind(p, tmp.path());
    REQUIRE(k.ids.size() == 15);
    ActiveSelection a;
    a.dataset = Ref<Dataset>{k.ids.at(ObjectKind::Dataset)};
    a.variables = {"Cu", "Au"};
    a.weight_set = "declus";
    a.model = Ref<VariogramModel>{k.ids.at(ObjectKind::VariogramModel)};
    a.grid = Ref<GridDef>{k.ids.at(ObjectKind::GridDef)};
    p.set_active(a);
    (void)p.next_seed();
    const auto seed_after = p.next_seed();
    // Make one object stale so staleness must be restored exactly.
    run(p, replace_object(p, k.ids.at(ObjectKind::Dataset), gwtest::sample_dataset(99)));
    REQUIRE(p.is_stale(k.ids.at(ObjectKind::ExperimentalVariogram)));

    const auto image = gwtest::project_image(p);
    const auto dir = tmp / "Study.gwproj";
    auto saved = p.save_as(dir);
    INFO((saved ? "" : saved.error().message));
    REQUIRE(saved);
    CHECK_FALSE(p.is_dirty());
    CHECK(p.location() == dir);
    // The stack now lives inside the project.
    const auto* gs = p.get(Ref<GridStack>{k.ids.at(ObjectKind::GridStack)});
    CHECK(fs::equivalent(gs->storage(), persistence::Layout{dir}.grid_file(k.ids.at(ObjectKind::GridStack))));

    auto q = Project::open(dir);
    INFO((q ? "" : q->name() + q.error().message));
    REQUIRE(q);
    CHECK(q->name() == "Round trip");
    CHECK(gwtest::project_image(*q) == image);
    CHECK_FALSE(q->is_dirty());
    CHECK(q->active() == a);
    CHECK(q->next_seed() == seed_after + 2);
    CHECK(q->is_stale(k.ids.at(ObjectKind::ExperimentalVariogram)));
    CHECK_FALSE(q->can_undo());
    // Typed values compare equal too (operator== where available).
    CHECK(*q->get(Ref<VariogramModel>{k.ids.at(ObjectKind::VariogramModel)}) ==
          *p.get(Ref<VariogramModel>{k.ids.at(ObjectKind::VariogramModel)}));
    CHECK(*q->get(Ref<GridDef>{k.ids.at(ObjectKind::GridDef)}) == *p.get(Ref<GridDef>{k.ids.at(ObjectKind::GridDef)}));
    const auto* r1 = q->get(Ref<RunRecord>{k.ids.at(ObjectKind::RunRecord)});
    const auto* r0 = p.get(Ref<RunRecord>{k.ids.at(ObjectKind::RunRecord)});
    CHECK(r1->started == r0->started);
    CHECK(r1->finished == r0->finished);

    // A second save/load cycle is stable and the reopened project keeps working.
    run(*q, replace_object(*q, k.ids.at(ObjectKind::VariogramModel), gwtest::sample_model(50)));
    REQUIRE(q->save());
    auto q2 = Project::open(dir);
    REQUIRE(q2);
    CHECK(gwtest::project_image(*q2) == gwtest::project_image(*q));
}

TEST_CASE("object files follow docs/gwproj-v1.md", "[persist][format]") {
    gwtest::TempDir tmp("gwproj_fmt");
    Project p;
    const auto k = fill_every_kind(p, tmp.path());
    const auto dir = tmp / "F.gwproj";
    REQUIRE(p.save_as(dir));
    const persistence::Layout L{dir};

    const json hdr = read_json_file(L.project_json());
    CHECK(hdr["format"] == "gwproj");
    CHECK(hdr["version"] == 1);
    CHECK(hdr["objects"].size() == 15);
    CHECK(hdr["seeds"]["next"].is_number_integer());
    CHECK(hdr["name"] == "F");

    const auto mid = k.ids.at(ObjectKind::VariogramModel);
    const json m = read_json_file(L.object_json(mid));
    CHECK(m["kind"] == "variogram_model");
    CHECK(m["schema_version"] == 1);
    CHECK(m["revision"] == 1);
    CHECK(m["dependencies"][0]["id"] == k.ids.at(ObjectKind::Dataset).to_string());
    CHECK(m["payload"]["structures"][0]["type"] == "spherical");
    CHECK(m["payload"]["structures"][1]["type"] == "power");

    const auto did = k.ids.at(ObjectKind::Dataset);
    const json d = read_json_file(L.object_json(did));
    CHECK(d["payload"]["columns_file"] == "data/" + did.to_string() + ".gwcol");
    CHECK(d["payload"]["roles"]["x"] == json::array({0}));
    CHECK(fs::exists(L.column_file(did)));

    const json e = read_json_file(L.object_json(k.ids.at(ObjectKind::ExperimentalVariogram)));
    CHECK(e["payload"]["engine"] == "gslib_gamv");
    CHECK(e["payload"]["curves"][0]["est"] == "indicator");
    CHECK(e["payload"]["curves"][0]["lags"][0]["head_var"].is_null());   // NaN → null

    const auto rid = k.ids.at(ObjectKind::RunRecord);
    const json r = read_json_file(L.object_json(rid));
    CHECK(r["payload"]["state"] == "succeeded");
    CHECK(r["payload"]["backend"] == "gslib");
    CHECK(read_json_file(L.run_dir(rid) / "run.json") == r["payload"]);   // identical content

    // .gwcol: magic, header length, 8-byte aligned float64 data.
    {
        std::ifstream in(L.column_file(did), std::ios::binary);
        char head[16];
        in.read(head, 16);
        CHECK(std::memcmp(head, persistence::kGwcolMagic.data(), 8) == 0);
        std::uint64_t len = 0;
        std::memcpy(&len, head + 8, 8);
        std::string h(len, '\0');
        in.read(h.data(), static_cast<std::streamsize>(len));
        const json hj = json::parse(h);
        CHECK(hj["dtype"] == "f64le");
        CHECK(hj["rows"] == 25);
        CHECK(hj["columns"][3]["name"] == "Cu");
        const auto off = (16 + len + 7) / 8 * 8;
        CHECK(fs::file_size(L.column_file(did)) == off + 25 * 5 * 8);
    }
    // .gwgrid: 64-byte aligned data.
    {
        const auto gid = k.ids.at(ObjectKind::Grid);
        auto h = persistence::detail::read_sidecar_header(L.grid_file(gid), persistence::kGwgridMagic, 64);
        REQUIRE(h);
        CHECK(h->data_offset % 64 == 0);
        CHECK(h->header["dtype"] == "f64le");
        CHECK(h->header["bands"] == json::array({"estimate", "variance"}));
        CHECK(h->file_size - h->data_offset == 24u * 2u * 8u);
        auto sh = persistence::detail::read_sidecar_header(L.grid_file(k.ids.at(ObjectKind::GridStack)),
                                                           persistence::kGwgridMagic, 64);
        REQUIRE(sh);
        CHECK(sh->header["dtype"] == "f32le");
        CHECK(sh->header["nreal"] == 3);
    }
}

TEST_CASE("open refuses non-projects, newer formats and broken files", "[persist][errors]") {
    gwtest::TempDir tmp("gwproj_err");
    Project p;
    const auto id = add(p, gwtest::sample_model(1), "m");
    const auto dir = tmp / "E.gwproj";
    REQUIRE(p.save_as(dir));
    const persistence::Layout L{dir};
    const json good_header = read_json_file(L.project_json());
    const json good_object = read_json_file(L.object_json(id));

    auto expect = [&](std::string_view code) {
        auto q = Project::open(dir);
        REQUIRE_FALSE(q);
        CHECK(detail_code(q.error()) == code);
    };

    SECTION("no project.json") { CHECK(detail_code(Project::open(tmp / "nothing").error()) == persistence::kNotAProject); }
    SECTION("wrong format") {
        json h = good_header;
        h["format"] = "vwproj";
        write_json_file(L.project_json(), h);
        expect(persistence::kNotAProject);
    }
    SECTION("newer format version") {
        json h = good_header;
        h["version"] = 2;
        write_json_file(L.project_json(), h);
        expect(persistence::kNewerFormat);
    }
    SECTION("unknown keys are ignored (additive changes)") {
        json h = good_header;
        h["future_key"] = {{"x", 1}};
        write_json_file(L.project_json(), h);
        json o = good_object;
        o["payload"]["future_field"] = 3;
        write_json_file(L.object_json(id), o);
        REQUIRE(Project::open(dir));
    }
    SECTION("newer object schema") {
        json o = good_object;
        o["schema_version"] = 2;
        write_json_file(L.object_json(id), o);
        expect(persistence::kNewerObject);
    }
    SECTION("listed object without a file") {
        fs::remove(L.object_json(id));
        expect(persistence::kMissingFile);
    }
    SECTION("malformed object") {
        std::ofstream(L.object_json(id), std::ios::trunc) << "{ not json";
        expect(persistence::kCorruptFile);
    }
    SECTION("unknown enum name") {
        json o = good_object;
        o["payload"]["structures"][0]["type"] = "triangular";
        write_json_file(L.object_json(id), o);
        expect(persistence::kCorruptFile);
    }
    SECTION("truncated sidecar") {
        Project p2;
        const auto did = add(p2, gwtest::sample_dataset(3), "d");
        const auto dir2 = tmp / "S.gwproj";
        REQUIRE(p2.save_as(dir2));
        const auto f = persistence::Layout{dir2}.column_file(did);
        fs::resize_file(f, fs::file_size(f) - 8);
        auto q = Project::open(dir2);
        REQUIRE_FALSE(q);
        CHECK(detail_code(q.error()) == persistence::kCorruptFile);
    }
    SECTION("unlisted object files are ignored") {
        Project other;
        const auto oid = add(other, gwtest::sample_model(9), "stray");
        write_json_file(L.object_json(oid),
                        persistence::encode_object(*other.info(oid), *other.find(oid)));
        auto q = Project::open(dir);
        REQUIRE(q);
        CHECK_FALSE(q->contains(oid));
        CHECK(q->list_all().size() == 1);
    }
}

TEST_CASE("migrate_payload and schema versions", "[persist]") {
    for (int k = 0; k <= static_cast<int>(ObjectKind::RunRecord); ++k) {
        const auto kind = static_cast<ObjectKind>(k);
        // contracts-v4 (I3): reproduction_check payloads are at version 2; review data
        // D-12: parameter_set payloads too.
        // Leftovers item 3: coregionalization_model payloads too (LMC matrices).
        // D47: dataset and grid (CRS).
        const bool v2 = kind == ObjectKind::ReproductionCheck || kind == ObjectKind::ParameterSet ||
                        kind == ObjectKind::CoregionalizationModel || kind == ObjectKind::Dataset ||
                        kind == ObjectKind::Grid;
        CHECK(persistence::current_schema_version(kind) == (v2 ? 2 : 1));
    }
    // reproduction_check v1 -> v2: realizations = 0 … n-1 (one per stored variogram).
    auto up = persistence::migrate_payload(ObjectKind::ReproductionCheck,
                                           json{{"realization_variograms", json::array({json::object(), json::object()})}}, 1);
    REQUIRE(up);
    CHECK((*up)["realizations"] == json::array({0, 1}));
    auto kept = persistence::migrate_payload(ObjectKind::ReproductionCheck,
                                             json{{"realizations", json::array({4})}}, 1);
    REQUIRE(kept);
    CHECK((*kept)["realizations"] == json::array({4}));
    auto same = persistence::migrate_payload(ObjectKind::Grid, json{{"a", 1}}, 1);
    REQUIRE(same);
    CHECK((*same)["a"] == 1);
    auto newer = persistence::migrate_payload(ObjectKind::Grid, json::object(), 5);
    REQUIRE_FALSE(newer);
    CHECK(detail_code(newer.error()) == persistence::kNewerObject);
    CHECK_FALSE(persistence::migrate_payload(ObjectKind::Grid, json::object(), 0));
}

TEST_CASE("header codec", "[persist]") {
    persistence::ProjectHeader h;
    h.name = "X";
    h.objects = {ObjectId::generate(), ObjectId::generate()};
    h.active.variables = {"a"};
    h.active.model = Ref<VariogramModel>{h.objects[1]};
    h.next_seed = 69071;
    auto j = persistence::encode_header(h);
    CHECK(j["app"] == "0.1.0");
    auto back = persistence::decode_header(j);
    REQUIRE(back);
    CHECK(back->objects == h.objects);
    CHECK(back->active == h.active);
    CHECK(back->next_seed == 69071);
    CHECK(j["active"]["dataset"].is_null());
}

TEST_CASE("incremental save rewrites changed objects and deletes removed ones", "[persist]") {
    gwtest::TempDir tmp("gwproj_inc");
    Project p;
    const auto keep = add(p, gwtest::sample_model(1), "keep");
    const auto edit = add(p, gwtest::sample_model(2), "edit");
    const auto gone = add(p, gwtest::sample_dataset(3), "gone");
    const auto dir = tmp / "I.gwproj";
    REQUIRE(p.save_as(dir));
    const persistence::Layout L{dir};
    // Mark the untouched object's file so a rewrite would be visible.
    json marker = read_json_file(L.object_json(keep));
    marker["payload"]["marker"] = true;
    write_json_file(L.object_json(keep), marker);

    run(p, replace_object(p, edit, gwtest::sample_model(5)));
    run(p, remove_object(p, gone));
    CHECK(p.is_dirty());
    REQUIRE(p.save());
    CHECK(read_json_file(L.object_json(keep))["payload"].contains("marker"));
    CHECK(read_json_file(L.object_json(edit))["revision"] == 2);
    CHECK_FALSE(fs::exists(L.object_json(gone)));
    CHECK_FALSE(fs::exists(L.column_file(gone)));

    // A rename (no revision bump) is still saved.
    run(p, rename_object(p, keep, "kept"));
    REQUIRE(p.save());
    CHECK(read_json_file(L.object_json(keep))["name"] == "kept");

    Project unsaved;
    auto r = unsaved.save();
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == "gw.project.no_location");
}

TEST_CASE("running records become interrupted on open; runs/ travels with save_as", "[persist][runs]") {
    gwtest::TempDir tmp("gwproj_runs");
    Project p;
    const auto dir = tmp / "R.gwproj";
    REQUIRE(p.save_as(dir));
    RunRecord rr;
    rr.operation = "gslib.kt3d";
    const auto id = p.begin_run(rr);
    const persistence::Layout L{dir};
    CHECK(read_json_file(L.run_dir(id) / "run.json")["state"] == "running");   // written before the run starts
    std::ofstream(L.run_dir(id) / "kt3d.par") << "parameters";
    REQUIRE(p.save());

    auto q = Project::open(dir);
    REQUIRE(q);
    CHECK(q->get(Ref<RunRecord>{id})->state == RunRecord::State::Interrupted);
    CHECK(q->is_dirty());
    const auto dir2 = tmp / "R2.gwproj";
    REQUIRE(q->save_as(dir2));
    CHECK(fs::exists(persistence::Layout{dir2}.run_dir(id) / "kt3d.par"));
    CHECK(read_json_file(persistence::Layout{dir2}.object_json(id))["payload"]["state"] == "interrupted");
    CHECK(read_json_file(persistence::Layout{dir2}.run_dir(id) / "run.json")["state"] == "interrupted");

    // save_as refuses a non-empty directory that is not a project.
    const auto junk = tmp / "junk";
    fs::create_directories(junk);
    std::ofstream(junk / "file.txt") << "x";
    auto bad = q->save_as(junk);
    REQUIRE_FALSE(bad);
    CHECK(detail_code(bad.error()) == "gw.persist.target_not_empty");
}

TEST_CASE("gwcol and gwgrid codecs", "[persist]") {
    gwtest::TempDir tmp("gwproj_side");
    const auto ds = gwtest::sample_dataset(4, 10);
    REQUIRE(persistence::write_gwcol(tmp / "a.gwcol", ds.columns));
    auto cols = persistence::read_gwcol(tmp / "a.gwcol");
    REQUIRE(cols);
    REQUIRE(cols->size() == ds.columns.size());
    for (std::size_t c = 0; c < cols->size(); ++c) {
        CHECK((*cols)[c].name == ds.columns[c].name);
        for (std::size_t i = 0; i < 10; ++i) {
            const double a = (*cols)[c].values[i], b = ds.columns[c].values[i];
            CHECK(((std::isnan(a) && std::isnan(b)) || a == b));
        }
    }
    std::vector<Column> ragged{{"a", {1, 2}}, {"b", {1}}};
    CHECK_FALSE(persistence::write_gwcol(tmp / "r.gwcol", ragged));
    REQUIRE(persistence::write_gwcol(tmp / "empty.gwcol", std::vector<Column>{}));
    CHECK(persistence::read_gwcol(tmp / "empty.gwcol")->empty());

    const auto g = gwtest::sample_grid(2);
    REQUIRE(persistence::write_gwgrid(tmp / "g.gwgrid", g));
    auto g2 = persistence::read_gwgrid(tmp / "g.gwgrid");
    REQUIRE(g2);
    CHECK(g2->def == g.def);
    CHECK(g2->band_names == g.band_names);
    CHECK(g2->bands[0][0] == g.bands[0][0]);
    CHECK(std::isnan(g2->bands[0][1]));
    Grid bad = g;
    bad.bands[0].pop_back();
    CHECK_FALSE(persistence::write_gwgrid(tmp / "bad.gwgrid", bad));
    CHECK(detail_code(persistence::read_gwcol(tmp / "g.gwgrid").error()) == persistence::kCorruptFile);   // bad magic
}

TEST_CASE("time stamps keep full clock precision", "[persist]") {
    const auto now = std::chrono::system_clock::now();
    const auto s = codec::format_time(now);
    CHECK(s.back() == 'Z');
    CHECK(codec::parse_time(s) == now);
    CHECK(codec::parse_time("2026-12-28T10:11:12Z") ==
          std::chrono::sys_days{std::chrono::year{2026} / 12 / 28} + std::chrono::hours{10} + std::chrono::minutes{11} +
              std::chrono::seconds{12});
    CHECK_THROWS(codec::parse_time("yesterday"));
}

TEST_CASE("runs of an unsaved project move into the project on first save", "[persist][runs]") {
    gwtest::TempDir tmp("gwproj_runs");
    Project p;
    const auto scratch = p.runs_root();
    CHECK(scratch.filename() == "runs");
    CHECK(scratch.parent_path().filename().string().rfind("unsaved-", 0) == 0);
    fs::create_directories(scratch / "r1");
    { std::ofstream(scratch / "r1" / "out.txt") << "x"; }

    const auto dir = tmp / "R.gwproj";
    REQUIRE(p.save_as(dir).has_value());
    CHECK(p.runs_root() == dir / "runs");
    CHECK(fs::is_regular_file(dir / "runs" / "r1" / "out.txt"));
    CHECK_FALSE(fs::exists(scratch.parent_path()));
}

// N-47: a crafted object file cannot point its sidecar outside the project.
TEST_CASE("sidecar paths may not leave the project directory (N-47)", "[persist]") {
    gwtest::TempDir tmp("gwproj_n47");
    const auto dir = tmp / "p.gwproj";
    Project p;
    const auto d = add(p, gwtest::sample_dataset(1), "data");
    const auto g = add(p, gwtest::sample_grid(1), "grid");
    REQUIRE(p.save_as(dir));
    const persistence::Layout layout{dir};
    fs::copy_file(layout.column_file(d), tmp / "outside.gwcol");

    for (const std::string& bad :
         std::vector<std::string>{"../outside.gwcol", "data/../../outside.gwcol", (tmp / "outside.gwcol").generic_string()}) {
        CAPTURE(bad);
        auto j = read_json_file(layout.object_json(d));
        const auto good = j["payload"]["columns_file"];
        j["payload"]["columns_file"] = bad;
        write_json_file(layout.object_json(d), j);
        auto r = Project::open(dir);
        REQUIRE_FALSE(r);
        CHECK(r.error().detail == "gw.persist.corrupt");
        j["payload"]["columns_file"] = good;
        write_json_file(layout.object_json(d), j);
    }
    auto jg = read_json_file(layout.object_json(g));
    jg["payload"]["file"] = "../x.gwgrid";
    write_json_file(layout.object_json(g), jg);
    CHECK_FALSE(Project::open(dir));
}
