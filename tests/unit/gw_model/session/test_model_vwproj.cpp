// One-way import of VarioWin .vwproj sessions. The projects below are the
// ones VarioWin's own test_project.cpp writes and reads (same keys, same
// fixtures), saved as Project::saveToFile() would.
#include "test_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <numbers>

using namespace gw;
using nlohmann::json;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

const fs::path kFixtures{GW_VARIOWIN_FIXTURES};

fs::path write_vwproj(const fs::path& p, const json& j) {
    std::ofstream(p) << j.dump(4);
    return p;
}

json gossan_dataset(int z = -2, std::string source = (kFixtures / "GOSSAN.DAT").generic_string()) {
    json cols{{"x", 1}, {"y", 2}, {"value", 5}};
    if (z != -2) cols["z"] = z;
    return json{{"sourcePath", source}, {"loader", "geoeas"}, {"geoEasColumns", cols}};
}

const VariogramModel* only_model(const Project& p) {
    auto ms = p.list(ObjectKind::VariogramModel);
    REQUIRE(ms.size() == 1);
    return p.get(Ref<VariogramModel>{ms[0]});
}

const ParameterSet* param_set(const Project& p, std::string_view op) {
    for (const auto& id : p.list(ObjectKind::ParameterSet)) {
        const auto* ps = p.get(Ref<ParameterSet>{id});
        if (ps->operation == op) return ps;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("full session: dataset, cell declustering, transform, variogram, model", "[vwproj]") {
    gwtest::TempDir tmp("vwproj_full");
    const json root{
        {"formatVersion", 1},
        {"dataset", gossan_dataset(-1)},
        {"decluster",
         {{"method", "cell"},
          {"cellParams",
           {{"numCellSizes", 10}, {"minCellSize", 50.0}, {"maxCellSize", 500.0}, {"numOffsets", 4},
            {"anisotropyY", 1.0}, {"anisotropyZ", 1.0}, {"minimize", true}}}}},
        {"transform", {{"kind", "log"}, {"logShift", 1.0}}},
        {"variogram",
         {{"lagSpacing", 50.0},
          {"lagTolerance", 25.0},
          {"numLags", 12},
          {"directions", json::array({json{{"directionDeg", 0.0}, {"angleToleranceDeg", 22.5}},
                                      json{{"directionDeg", 90.0}, {"angleToleranceDeg", 22.5}}})}}},
        {"model",
         {{"nugget", 0.2},
          {"structures", json::array({json{{"type", "spherical"}, {"sill", 3.0}, {"rangeMajor", 100.0},
                                           {"rangeMinor", 50.0}, {"angleDeg", 20.0}, {"rangeVert", 65.0},
                                           {"ang2", 12.5}, {"ang3", 40.0}},
                                      json{{"type", "exponential"}, {"sill", 1.0}, {"rangeMajor", 300.0},
                                           {"rangeMinor", 300.0}, {"angleDeg", 0.0}, {"rangeVert", 300.0},
                                           {"ang2", 0.0}, {"ang3", 0.0}},
                                      json{{"type", "gaussian"}, {"sill", 0.5}, {"rangeMajor", 30.0},
                                           {"rangeMinor", 0.0}, {"angleDeg", 135.0}, {"rangeVert", 30.0},
                                           {"ang2", 0.0}, {"ang3", 0.0}}})}}}};
    const auto file = write_vwproj(tmp / "session.vwproj", root);

    Project p;
    auto ids = persistence::import_vwproj(p, file);
    INFO((ids ? std::string() : ids.error().message));
    REQUIRE(ids);
    CHECK(ids->size() == 5);
    CHECK(p.list_all() == *ids);

    // Dataset: every file column, roles from the recorded indices, 2D (z = -1).
    auto ds_ids = p.list(ObjectKind::Dataset);
    REQUIRE(ds_ids.size() == 1);
    const auto* ds = p.get(Ref<Dataset>{ds_ids[0]});
    CHECK(ds->columns.size() == 7);
    CHECK(ds->row_count() == 546);
    CHECK(ds->roles.at(ColumnRole::X) == std::vector<std::size_t>{1});
    CHECK(ds->roles.at(ColumnRole::Variable) == std::vector<std::size_t>{5});
    CHECK_FALSE(ds->is3d());
    CHECK(p.name_of(ds_ids[0]) == "GOSSAN");

    // Model: practical ranges → A, VarioWin angle → GSLIB azimuth.
    const auto* m = only_model(p);
    CHECK(m->nugget_micro == 0.2);
    CHECK(m->nugget_error == 0.0);
    REQUIRE(m->structures.size() == 3);
    CHECK(m->vertical_defined);
    const auto& s0 = m->structures[0];
    CHECK(s0.type == StructureType::Spherical);
    CHECK(s0.length == 100.0);
    CHECK(s0.aniso.azimuth == Approx(70.0));
    CHECK(s0.aniso.anis1 == Approx(0.5));
    CHECK(s0.aniso.anis2 == Approx(0.65));
    CHECK(s0.aniso.dip == 12.5);
    CHECK(s0.aniso.plunge == 40.0);
    CHECK(m->structures[1].type == StructureType::Exponential);
    CHECK(m->structures[1].length == Approx(100.0));
    CHECK(m->structures[2].type == StructureType::Gaussian);
    CHECK(m->structures[2].length == Approx(30.0 / std::numbers::sqrt3));
    CHECK(m->structures[2].aniso.anis1 == Approx(1.0));   // rangeMinor 0 = isotropic
    CHECK(m->structures[2].aniso.azimuth == Approx(315.0));

    // Recipes become parameter sets that depend on the imported dataset, in the
    // Workbench vocabulary (review data D-12): service ids, run-record keys,
    // GSLIB azimuths, nlags = VarioWin numLags - 1.
    const std::string var = ds->columns[5].name;
    const auto* cell = param_set(p, "vw.declus.cell");
    REQUIRE(cell);
    CHECK(cell->values == json{{"method", "cell"}, {"ncell", 10}, {"cmin", 50.0}, {"cmax", 500.0}, {"noff", 4},
                               {"anis_y", 1.0}, {"anis_z", 1.0}, {"minimize_mean", true}, {"variable", var},
                               {"_source", "vwproj"}});
    const auto* tr = param_set(p, "native.transform.log");
    REQUIRE(tr);
    CHECK(tr->values["shift"] == 1.0);
    CHECK_FALSE(tr->values.contains("logShift"));
    const auto* vario = param_set(p, "vw.directional");
    REQUIRE(vario);
    CHECK(vario->values["nlags"] == 11);
    CHECK(vario->values["lag_spacing"] == 50.0);
    CHECK(vario->values["lag_tol"] == 25.0);
    CHECK(vario->values["variables"][0]["head"] == var);
    CHECK(vario->values["directions"][0]["azimuth"] == 90.0);
    CHECK(vario->values["directions"][0]["az_tol"] == 22.5);
    CHECK(vario->values["directions"][1]["azimuth"] == 0.0);
    CHECK_FALSE(vario->values["directions"][0].contains("directionDeg"));
    CHECK_FALSE(vario->values.contains("numLags"));
    for (const auto& id : p.list(ObjectKind::ParameterSet)) CHECK_FALSE(p.is_stale(id));

    // One undo entry removes the whole import.
    CHECK(p.undo_label() == "Import session.vwproj");
    REQUIRE(p.undo());
    CHECK(p.list_all().empty());

    // The import survives a .gwproj round trip.
    REQUIRE(p.redo());
    REQUIRE(p.save_as(tmp / "imported.gwproj"));
    auto q = Project::open(tmp / "imported.gwproj");
    REQUIRE(q);
    CHECK(gwtest::project_image(*q) == gwtest::project_image(p));
}

TEST_CASE("3D dataset with dip directions", "[vwproj]") {
    gwtest::TempDir tmp("vwproj_3d");
    const json root{{"formatVersion", 1},
                    {"dataset", gossan_dataset(3)},
                    {"decluster", {{"method", "polygonal"}}},
                    {"transform", {{"kind", "normalScore"}}},
                    {"variogram",
                     {{"lagSpacing", 10.0},
                      {"numLags", 5},
                      {"directions", json::array({json{{"directionDeg", 45.0}, {"angleToleranceDeg", 10.0},
                                                       {"dipDeg", -30.0}}})}}}};
    Project p;
    auto ids = persistence::import_vwproj(p, write_vwproj(tmp / "session_dip.vwproj", root));
    REQUIRE(ids);
    const auto* ds = p.get(Ref<Dataset>{p.list(ObjectKind::Dataset)[0]});
    CHECK(ds->is3d());
    CHECK(ds->roles.at(ColumnRole::Z) == std::vector<std::size_t>{3});
    REQUIRE(param_set(p, "vw.declus.polygon"));
    REQUIRE(param_set(p, "vw.nscore"));
    const auto* v = param_set(p, "vw.directional");
    REQUIRE(v);
    CHECK(v->values["directions"][0]["dip"] == -30.0);
    CHECK(v->values["directions"][0]["azimuth"] == 45.0);
    CHECK(v->values["lag_tol"] == 5.0);   // VarioWin default -1: lagSpacing / 2
    CHECK(v->values["nlags"] == 4);
}

TEST_CASE("pre-3D and pre-phase-2 files", "[vwproj]") {
    gwtest::TempDir tmp("vwproj_old");
    SECTION("no z key → 2D dataset") {
        Project p;
        REQUIRE(persistence::import_vwproj(
            p, write_vwproj(tmp / "pre_3d.vwproj", json{{"formatVersion", 1}, {"dataset", gossan_dataset()}})));
        CHECK_FALSE(p.get(Ref<Dataset>{p.list(ObjectKind::Dataset)[0]})->is3d());
    }
    SECTION("model without rangeVert/ang2/ang3 → 2D model") {
        const json root{{"formatVersion", 1},
                        {"model",
                         {{"nugget", 0.5},
                          {"structures", json::array({json{{"type", "spherical"}, {"sill", 3.0}, {"rangeMajor", 100.0},
                                                           {"rangeMinor", 50.0}, {"angleDeg", 20.0}},
                                                      json{{"type", "power"}, {"sill", 0.1}, {"rangeMajor", 1.5},
                                                           {"rangeMinor", 0.0}, {"angleDeg", 0.0}}})}}}};
        Project p;
        REQUIRE(persistence::import_vwproj(p, write_vwproj(tmp / "pre_phase2_model.vwproj", root)));
        const auto* m = only_model(p);
        CHECK_FALSE(m->vertical_defined);
        CHECK(m->nugget_micro == 0.5);
        CHECK(m->structures[0].aniso.anis2 == 1.0);
        CHECK(m->structures[0].aniso.dip == 0.0);
        CHECK(m->structures[1].type == StructureType::Power);
        CHECK(m->structures[1].power == 1.5);
        CHECK(m->structures[1].sill == Approx(0.1));
    }
}

// Review data D-03: the importer uses the rule set of vw.lm (convention::from_variowin):
// a nugget-type structure is evaluated as 0 by VarioWin, so it is not added to
// the nugget; a non-positive minor range makes a 3D structure isotropic; the
// conversion notes are kept in the model notes.
TEST_CASE("D-03: .vwproj models follow VarioWin's own evaluation rules", "[vwproj][d03]") {
    gwtest::TempDir tmp("vwproj_d03");
    const json root{{"formatVersion", 1},
                    {"model",
                     {{"nugget", 0.5},
                      {"structures", json::array({json{{"type", "nugget"}, {"sill", 2.0}, {"rangeMajor", 1.0}},
                                                  json{{"type", "spherical"}, {"sill", 3.0}, {"rangeMajor", 100.0},
                                                       {"rangeMinor", 0.0}, {"angleDeg", 20.0}, {"rangeVert", 40.0},
                                                       {"ang2", 0.0}, {"ang3", 0.0}}})}}}};
    Project p;
    REQUIRE(persistence::import_vwproj(p, write_vwproj(tmp / "d03.vwproj", root)));
    const auto* m = only_model(p);
    CHECK(m->vertical_defined);
    CHECK(m->nugget_micro == 0.5);   // not 2.5
    REQUIRE(m->structures.size() == 1);
    CHECK(m->structures[0].aniso.anis1 == 1.0);
    CHECK(m->structures[0].aniso.anis2 == 1.0);   // VarioWin's 3D evaluation is isotropic here
    CHECK(m->notes.find("nugget-type structure ignored") != std::string::npos);
}

TEST_CASE("data file resolution and failures", "[vwproj]") {
    gwtest::TempDir tmp("vwproj_err");
    SECTION("data file next to the .vwproj") {
        fs::copy_file(kFixtures / "GOSSAN.DAT", tmp / "GOSSAN.DAT");
        Project p;
        REQUIRE(persistence::import_vwproj(
            p, write_vwproj(tmp / "moved.vwproj",
                            json{{"formatVersion", 1}, {"dataset", gossan_dataset(-1, "C:/old/place/GOSSAN.DAT")}})));
        CHECK(p.list(ObjectKind::Dataset).size() == 1);
    }
    SECTION("missing data file: nothing imported") {
        Project p;
        auto r = persistence::import_vwproj(
            p, write_vwproj(tmp / "missing.vwproj",
                            json{{"formatVersion", 1},
                                 {"dataset", gossan_dataset(-1, "fixtures/DOES_NOT_EXIST.DAT")},
                                 {"model", {{"nugget", 1.0}, {"structures", json::array()}}}}));
        REQUIRE_FALSE(r);
        CHECK(detail_code(r.error()) == persistence::kMissingFile);
        CHECK(p.list_all().empty());
        CHECK_FALSE(p.can_undo());
    }
    SECTION("vector loader is skipped with a note") {
        Project p;
        auto r = persistence::import_vwproj(
            p, write_vwproj(tmp / "vector_session.vwproj",
                            json{{"formatVersion", 1},
                                 {"dataset", {{"sourcePath", "points.shp"}, {"loader", "vector"}, {"vectorValueField", "Cu"}}},
                                 {"model", {{"nugget", 1.0}, {"structures", json::array()}}}}));
        REQUIRE(r);
        CHECK(p.list(ObjectKind::Dataset).empty());
        const auto* notes = param_set(p, "native.variowin.session");
        REQUIRE(notes);
        CHECK(notes->values["notes"][0].get<std::string>().find("points.shp") != std::string::npos);
        CHECK(only_model(p)->nugget_micro == 1.0);
    }
    SECTION("bad version, malformed JSON, bad structures") {
        Project p;
        CHECK(detail_code(persistence::import_vwproj(p, write_vwproj(tmp / "v2.vwproj", json{{"formatVersion", 2}}))
                              .error()) == "gw.import.vwproj_version");
        std::ofstream(tmp / "bad.vwproj") << "{ nope";
        CHECK(detail_code(persistence::import_vwproj(p, tmp / "bad.vwproj").error()) == persistence::kCorruptFile);
        const json badtype{{"formatVersion", 1},
                           {"model", {{"structures", json::array({json{{"type", "cubic"}, {"rangeMajor", 1.0}}})}}}};
        CHECK(detail_code(persistence::import_vwproj(p, write_vwproj(tmp / "t.vwproj", badtype)).error()) ==
              "gw.import.vwproj_model");
        CHECK(p.list_all().empty());
    }
}

// Review data D-12: parameter_set schema 1 objects written by the importer of
// earlier versions (VarioWin vocabulary) are migrated on open; other sets and
// the notes set are unchanged; the result survives a save / open round trip.
TEST_CASE("D-12: old .vwproj parameter sets are migrated to the Workbench vocabulary", "[vwproj][d12]") {
    gwtest::TempDir tmp("vwproj_d12");
    Project p;
    const ObjectId ds = gwtest::add(p, gwtest::sample_dataset(3), "d");
    auto old_set = [](std::string op, json values) {
        ParameterSet ps;
        ps.operation = std::move(op);
        values["_source"] = "vwproj";
        ps.values = std::move(values);
        return ps;
    };
    // Exactly what the importer wrote before parameter_set schema 2.
    const ObjectId vario = gwtest::add(
        p,
        old_set("native.vario.directional",
                json{{"lagSpacing", 10.0},
                     {"lagTolerance", -1.0},
                     {"numLags", 6},
                     {"directions", json::array({json{{"directionDeg", 30.0}, {"angleToleranceDeg", 15.0},
                                                      {"azimuth", 60.0}, {"dipDeg", 5.0}}})}}),
        "old vario", {Dependency{ds, p.revision_of(ds)}});
    const ObjectId cell = gwtest::add(
        p,
        old_set("native.declus.cell", json{{"numCellSizes", 0}, {"minCellSize", 7.0}, {"maxCellSize", 70.0},
                                           {"numOffsets", 2}, {"anisotropyY", 2.0}, {"anisotropyZ", 1.0},
                                           {"minimize", false}}),
        "old cell");
    const ObjectId nscore = gwtest::add(p, old_set("native.transform.normal_score", json::object()), "old ns");
    const ObjectId notes = gwtest::add(p, old_set("native.variowin.session", json{{"notes", json::array({"n"})}}),
                                       "notes");
    ParameterSet gslib;
    gslib.operation = "gslib.gamv";
    gslib.values = json{{"nlag", 6}};
    const ObjectId other = gwtest::add(p, gslib, "gamv");
    const auto dir = tmp / "old.gwproj";
    REQUIRE(p.save_as(dir));
    // Turn the saved files into the old format (schema_version 1).
    const persistence::Layout L{dir};
    for (const ObjectId& id : {vario, cell, nscore, notes, other}) {
        json o;
        std::ifstream(L.object_json(id)) >> o;
        CHECK(o["schema_version"] == 2);
        o["schema_version"] = 1;
        std::ofstream(L.object_json(id), std::ios::trunc) << o.dump(2);
    }

    auto q = Project::open(dir);
    REQUIRE(q);
    const auto* v = q->get(Ref<ParameterSet>{vario});
    REQUIRE(v);
    CHECK(v->operation == "vw.directional");
    CHECK(v->values == json{{"directions", json::array({json{{"azimuth", 60.0}, {"az_tol", 15.0}, {"bandh", 1e21},
                                                             {"dip", 5.0}, {"dip_tol", 90.0}, {"bandv", 1e21}}})},
                            {"lag_spacing", 10.0},
                            {"lag_tol", 5.0},
                            {"nlags", 5},
                            {"_source", "vwproj"}});
    CHECK_FALSE(q->is_stale(vario));   // dependencies and revisions are untouched
    const auto* c = q->get(Ref<ParameterSet>{cell});
    CHECK(c->operation == "vw.declus.cell");
    CHECK(c->values["ncell"] == 1);
    CHECK(c->values["cmin"] == 7.0);
    CHECK(c->values["cmax"] == 7.0);
    CHECK(c->values["noff"] == 2);
    CHECK(c->values["anis_y"] == 2.0);
    CHECK(c->values["minimize_mean"] == false);
    CHECK(q->get(Ref<ParameterSet>{nscore})->operation == "vw.nscore");
    for (const ObjectId& id : {notes, other}) {   // not VarioWin settings: unchanged
        CHECK(q->get(Ref<ParameterSet>{id})->operation == p.get(Ref<ParameterSet>{id})->operation);
        CHECK(q->get(Ref<ParameterSet>{id})->values == p.get(Ref<ParameterSet>{id})->values);
    }

    // Round trip of the migrated project: saved at schema 2, read back unchanged.
    REQUIRE(q->save_as(tmp / "new.gwproj"));
    auto r = Project::open(tmp / "new.gwproj");
    REQUIRE(r);
    CHECK(gwtest::project_image(*r) == gwtest::project_image(*q));
    json o;
    std::ifstream(persistence::Layout{tmp / "new.gwproj"}.object_json(vario)) >> o;
    CHECK(o["schema_version"] == 2);
    CHECK(o["payload"]["operation"] == "vw.directional");

    // migrate_payload is idempotent on converted payloads.
    auto again = persistence::migrate_payload(ObjectKind::ParameterSet, o["payload"], 1);
    REQUIRE(again);
    CHECK(*again == o["payload"]);
}
