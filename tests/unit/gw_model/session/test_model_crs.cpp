// D47: coordinate reference system on Dataset and Grid — persistence (schema 2,
// schema 1 migration), inheritance by results, warnings for mixed inputs,
// staleness when a dataset's CRS changes.
#include "test_support.hpp"

#include "json_codec.hpp"

#include "gw/model/crs.hpp"
#include "gw/model/persistence.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>

using namespace gw;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
const Crs kEov{"HD72 / EOV", 23700, "PROJCRS[\"HD72 / EOV\",BASEGEOGCRS[\"HD72\"]]"};
const Crs kUtm{"WGS 84 / UTM zone 34N", 32634, "PROJCRS[\"WGS 84 / UTM zone 34N\"]"};

json read_json(const fs::path& f) {
    std::ifstream in(f);
    return json::parse(in);
}
void write_json(const fs::path& f, const json& j) {
    std::ofstream out(f, std::ios::binary | std::ios::trunc);
    out << j.dump(2);
}
}  // namespace

TEST_CASE("Crs label and same_crs", "[crs]") {
    CHECK(Crs{}.empty());
    CHECK(Crs{}.label() == "none");
    CHECK(kEov.label() == "HD72 / EOV (EPSG:23700)");
    CHECK(Crs{"", 4326, ""}.label() == "EPSG:4326");
    CHECK(Crs{"", std::nullopt, "LOCAL_CS[\"x\"]"}.label() == "(unnamed CRS)");
    CHECK(same_crs(Crs{}, Crs{}));
    CHECK_FALSE(same_crs(kEov, Crs{}));
    CHECK(same_crs(kEov, Crs{"other name", 23700, ""}));   // codes decide
    CHECK_FALSE(same_crs(kEov, kUtm));
    CHECK(same_crs(Crs{"", std::nullopt, "A[ \"x\",\n  B[1]]"}, Crs{"", std::nullopt, "A[ \"x\", B[1]]"}));
    CHECK(codec::decode_crs(codec::encode_crs(kEov)) == kEov);
    CHECK(codec::encode_crs(Crs{}).is_null());
    CHECK(codec::decode_crs(json(nullptr)).empty());
}

TEST_CASE("dataset and grid CRS survive save and open (schema 2)", "[crs][persist]") {
    gwtest::TempDir tmp("gw_crs_persist");
    Project p;
    Dataset ds = gwtest::sample_dataset(1);
    ds.crs = kEov;
    Grid g = gwtest::sample_grid(2);
    g.crs = kUtm;
    const ObjectId did = gwtest::add(p, ObjectValue{ds}, "data");
    const ObjectId gid = gwtest::add(p, ObjectValue{g}, "grid");
    const ObjectId plain = gwtest::add(p, ObjectValue{gwtest::sample_dataset(3)}, "no crs");
    const fs::path dir = tmp / "crs.gwproj";
    REQUIRE(p.save_as(dir));
    const persistence::Layout layout{dir};
    const json dj = read_json(layout.object_json(did));
    CHECK(dj["schema_version"] == 2);
    CHECK(dj["payload"]["crs"]["epsg"] == 23700);
    CHECK(read_json(layout.object_json(gid))["schema_version"] == 2);
    CHECK(read_json(layout.object_json(plain))["payload"]["crs"].is_null());

    auto q = Project::open(dir);
    REQUIRE(q);
    CHECK(q->get(Ref<Dataset>{did})->crs == kEov);
    CHECK(q->get(Ref<Grid>{gid})->crs == kUtm);
    CHECK(q->get(Ref<Dataset>{plain})->crs.empty());
}

TEST_CASE("a schema-1 dataset and grid open without a CRS and are saved at schema 2", "[crs][persist]") {
    gwtest::TempDir tmp("gw_crs_v1");
    Project p;
    const ObjectId did = gwtest::add(p, ObjectValue{gwtest::sample_dataset(4)}, "data");
    const ObjectId gid = gwtest::add(p, ObjectValue{gwtest::sample_grid(5)}, "grid");
    const fs::path dir = tmp / "v1.gwproj";
    REQUIRE(p.save_as(dir));
    // Turn the files into what a version-1 writer produced: no "crs" key anywhere.
    const persistence::Layout layout{dir};
    for (ObjectId id : {did, gid}) {
        json o = read_json(layout.object_json(id));
        o["schema_version"] = 1;
        o["payload"].erase("crs");
        write_json(layout.object_json(id), o);
    }
    auto q = Project::open(dir);
    REQUIRE(q);
    CHECK(q->get(Ref<Dataset>{did})->crs.empty());
    CHECK(q->get(Ref<Grid>{gid})->crs.empty());
    auto up = persistence::migrate_payload(ObjectKind::Dataset, json{{"name", "x"}}, 1);
    REQUIRE(up);
    CHECK(up->contains("crs"));
    CHECK((*up)["crs"].is_null());
    const fs::path dir2 = tmp / "v2.gwproj";
    REQUIRE(q->save_as(dir2));
    CHECK(read_json(persistence::Layout{dir2}.object_json(did))["schema_version"] == 2);
}

TEST_CASE("results inherit their inputs' CRS; a stack reports it through its inputs", "[crs]") {
    Project p;
    Dataset ds = gwtest::sample_dataset(6);
    ds.crs = kEov;
    const ObjectId did = gwtest::add(p, ObjectValue{ds}, "data");
    const ObjectId def = gwtest::add(p, ObjectValue{gwtest::sample_grid(7).def}, "def");
    // A grid made from the dataset and a grid definition (no CRS) takes the dataset's.
    const ObjectId out = gwtest::add(p, ObjectValue{gwtest::sample_grid(8)}, "estimate",
                                     {dataset_dependencies(p, did, {}, std::nullopt, true).front(),
                                      Dependency{def, p.revision_of(def)}});
    CHECK(p.get(Ref<Grid>{out})->crs == kEov);
    // A result of that grid (two levels down) too; an explicit CRS is kept.
    const ObjectId out2 = gwtest::add(p, ObjectValue{gwtest::sample_grid(9)}, "derived", {Dependency{out, p.revision_of(out)}});
    CHECK(p.get(Ref<Grid>{out2})->crs == kEov);
    Grid own = gwtest::sample_grid(10);
    own.crs = kUtm;
    const ObjectId out3 = gwtest::add(p, ObjectValue{own}, "own", {Dependency{did, p.revision_of(did)}});
    CHECK(p.get(Ref<Grid>{out3})->crs == kUtm);
    // effective_crs of an object without a CRS field: through its dependencies.
    const ObjectId vm = gwtest::add(p, ObjectValue{gwtest::sample_model(1)}, "model", {Dependency{out, p.revision_of(out)}});
    CHECK(effective_crs(p, vm) == kEov);
    CHECK(effective_crs(p, def).empty());
    // An edit that clears the CRS is kept (replace without new dependencies);
    // a re-run (new dependencies) inherits again.
    Grid cleared = *p.get(Ref<Grid>{out});
    cleared.crs = {};
    gwtest::run(p, replace_object(p, out, ObjectValue{cleared}));
    CHECK(p.get(Ref<Grid>{out})->crs.empty());
    gwtest::run(p, replace_object(p, out, ObjectValue{cleared}, std::vector<Dependency>{Dependency{did, p.revision_of(did)}}));
    CHECK(p.get(Ref<Grid>{out})->crs == kEov);
}

TEST_CASE("mixed input CRSs give a warning in inputs_crs and in the run record", "[crs]") {
    Project p;
    Dataset a = gwtest::sample_dataset(11);
    a.crs = kEov;
    Grid b = gwtest::sample_grid(12);
    b.crs = kUtm;
    const ObjectId aid = gwtest::add(p, ObjectValue{a}, "eov data");
    const ObjectId bid = gwtest::add(p, ObjectValue{b}, "utm grid");
    const ObjectId nid = gwtest::add(p, ObjectValue{gwtest::sample_dataset(13)}, "unknown");
    const std::vector<Dependency> deps{{aid, p.revision_of(aid)}, {nid, p.revision_of(nid)}, {bid, p.revision_of(bid)}};
    const auto ic = inputs_crs(p, deps);
    CHECK(ic.crs == kEov);
    REQUIRE(ic.warnings.size() == 1);
    CHECK(ic.warnings[0].find("'eov data' is HD72 / EOV (EPSG:23700)") != std::string::npos);
    CHECK(ic.warnings[0].find("'utm grid' is WGS 84 / UTM zone 34N (EPSG:32634)") != std::string::npos);
    CHECK(ic.warnings[0].find("nothing is reprojected") != std::string::npos);
    // Same CRS or no CRS: no warning.
    CHECK(inputs_crs(p, {{aid, p.revision_of(aid)}, {nid, p.revision_of(nid)}}).warnings.empty());

    RunRecord rec;
    rec.operation = "test.op";
    const ObjectId run = p.begin_run(rec);
    const ObjectId out = gwtest::add(p, ObjectValue{gwtest::sample_grid(14)}, "out", deps);
    CHECK(p.get(Ref<Grid>{out})->crs == kEov);
    Project::RunCompletion done;
    done.state = RunRecord::State::Succeeded;
    done.outputs = {out};
    done.notes = {"service note"};
    REQUIRE(p.finish_run(run, std::move(done)));
    const auto* r = p.get(Ref<RunRecord>{run});
    REQUIRE(r);
    REQUIRE(r->notes.size() == 2);
    CHECK(r->notes[0] == "service note");
    CHECK(r->notes[1] == ic.warnings[0]);
}

TEST_CASE("changing a dataset's CRS makes results of its coordinates stale", "[crs]") {
    Project p;
    Dataset ds = gwtest::sample_dataset(15);
    ds.crs = kEov;
    const ObjectId did = gwtest::add(p, ObjectValue{ds}, "data");
    const ObjectId out = gwtest::add(p, ObjectValue{gwtest::sample_grid(16)}, "estimate",
                                     dataset_dependencies(p, did, {}, std::nullopt, true));
    const ObjectId vals = gwtest::add(p, ObjectValue{gwtest::sample_model(2)}, "values only",
                                      dataset_dependencies(p, did, {ds.columns.back().name}, std::nullopt, false));
    CHECK_FALSE(p.is_stale(out));
    Dataset moved = *p.get(Ref<Dataset>{did});
    moved.crs = kUtm;
    gwtest::run(p, replace_object(p, did, ObjectValue{moved}));
    CHECK(p.is_stale(out));
    CHECK_FALSE(p.is_stale(vals));   // depends on a value column only
    // A dataset without a CRS has no "crs" part (old projects keep their parts).
    const ObjectId plain = gwtest::add(p, ObjectValue{gwtest::sample_dataset(17)}, "plain");
    for (const auto& d : dataset_dependencies(p, plain, {}, std::nullopt, true)) CHECK(d.part != "crs");
}
