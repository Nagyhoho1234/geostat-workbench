// Leftovers round, item 3: coregionalization_model schema 1 -> 2 (LMC matrices).
// Opens the checked-in schema-1 fixture tests/data/gwproj/lmc_schema1.gwproj.
#include "test_support.hpp"

#include "json_codec.hpp"

#include "gw/model/convention/convert.hpp"
#include "gw/model/persistence.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>

using namespace gw;
using nlohmann::json;
namespace fs = std::filesystem;

TEST_CASE("a schema-1 coregionalization model opens as an LMC and is saved at schema 2", "[persist][lmc]") {
    gwtest::TempDir tmp("gw_lmc_mig");
    const fs::path dir = tmp / "lmc.gwproj";
    fs::copy(fs::path(GW_GWPROJ_FIXTURES) / "lmc_schema1.gwproj", dir, fs::copy_options::recursive);
    auto p = Project::open(dir);
    REQUIRE(p);
    const ObjectId id = *ObjectId::parse("5d0c1a2e-8f3b-4c6d-9e7a-1b2c3d4e5f60");
    const auto* c = p->get(Ref<CoregionalizationModel>{id});
    REQUIRE(c);
    CHECK(c->variables == std::vector<std::string>{"Cu", "Au"});
    REQUIRE(c->size() == 2);
    REQUIRE(c->models[1].size() == 2);   // full layout after the migration
    CHECK(c->member(1, 0)->nugget_micro == 5.0);
    CHECK(c->member(1, 1)->structures.at(0).sill == 14.0);
    CHECK(c->notes == "Cu direct");
    REQUIRE(c->validate().has_value());
    auto m = c->matrices();
    REQUIRE(m);
    REQUIRE(m->basic.size() == 1);
    CHECK(m->sills[0] == std::vector<std::vector<double>>{{30.0, 12.0}, {12.0, 14.0}});
    CHECK(p->active().coregionalization == std::optional<Ref<CoregionalizationModel>>{Ref<CoregionalizationModel>{id}});

    // Saved again: schema 2, matrices in the payload; reopened unchanged.
    const fs::path dir2 = tmp / "resaved.gwproj";
    REQUIRE(p->save_as(dir2));
    std::ifstream in(persistence::Layout{dir2}.object_json(id));
    const json o = json::parse(in);
    CHECK(o["schema_version"] == 2);
    CHECK(o["payload"]["sills"][0] == json::array({json::array({30.0, 12.0}), json::array({12.0, 14.0})}));
    CHECK(o["payload"]["nugget_micro"] == json::array({json::array({15.0, 5.0}), json::array({5.0, 6.0})}));
    CHECK_FALSE(o["payload"].contains("models"));
    auto q = Project::open(dir2);
    REQUIRE(q);
    const auto* c2 = q->get(Ref<CoregionalizationModel>{id});
    REQUIRE(c2);
    CHECK(codec::encode_coregionalization(*c2) == codec::encode_coregionalization(*c));
}

TEST_CASE("migrate_payload converts a schema-1 LMC and keeps a non-LMC layout", "[persist][lmc]") {
    json member = codec::encode_variogram_model(gwtest::sample_model(1));
    json v1{{"variables", json::array({"a", "b"})},
            {"models", json::array({json::array({member, member}), json::array({member})})}};
    auto up = persistence::migrate_payload(ObjectKind::CoregionalizationModel, v1, 1);
    REQUIRE(up);
    CHECK(up->contains("sills"));
    CHECK((*up)["structures"].size() == 2);
    CHECK((*up)["vertical_defined"] == true);
    // Rows of the wrong length are not an LMC layout: kept as members (decoded, then refused by validate()).
    json bad = v1;
    bad["models"][1].push_back(member);
    bad["models"][1].push_back(member);
    auto kept = persistence::migrate_payload(ObjectKind::CoregionalizationModel, bad, 1);
    REQUIRE(kept);
    CHECK(kept->contains("models"));
    const auto c = codec::decode_coregionalization(*kept);
    CHECK(c.models[1].size() == 3);
    CHECK(detail_code(c.validate().error()) == convention::kLmcLayout);
}
