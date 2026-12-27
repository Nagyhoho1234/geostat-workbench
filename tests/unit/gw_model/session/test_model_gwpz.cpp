// .gwpz: zip of a .gwproj directory.
#include "test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>

using namespace gw;
using gwtest::add;
namespace fs = std::filesystem;

TEST_CASE("pack and unpack a project", "[persist][gwpz]") {
    gwtest::TempDir tmp("gwpz");
    Project p;
    add(p, gwtest::sample_dataset(1), "data");
    add(p, gwtest::sample_grid(1), "grid");
    const auto dir = tmp / "Share.gwproj";
    REQUIRE(p.save_as(dir));
    const auto run_id = p.begin_run(RunRecord{});
    std::ofstream(persistence::Layout{dir}.run_dir(run_id) / "big.out") << std::string(100000, 'x');
    REQUIRE(p.finish_run(run_id, RunRecord::State::Succeeded, {}));
    REQUIRE(p.save());

    REQUIRE(persistence::pack_gwpz(dir, tmp / "share.gwpz"));
    auto out = persistence::unpack_gwpz(tmp / "share.gwpz", tmp / "unpacked");
    REQUIRE(out);
    CHECK(out->filename() == "Share.gwproj");
    auto q = Project::open(*out);
    REQUIRE(q);
    CHECK(gwtest::project_image(*q) == gwtest::project_image(p));
    CHECK(fs::file_size(persistence::Layout{*out}.run_dir(run_id) / "big.out") == 100000);

    REQUIRE(persistence::pack_gwpz(dir, tmp / "noruns.gwpz", false));
    auto out2 = persistence::unpack_gwpz(tmp / "noruns.gwpz", tmp / "unpacked2");
    REQUIRE(out2);
    CHECK_FALSE(fs::exists(persistence::Layout{*out2}.run_dir(run_id)));
    // Without run.json the run record still loads from its object file.
    REQUIRE(Project::open(*out2));

    CHECK_FALSE(persistence::pack_gwpz(tmp / "nothing", tmp / "x.gwpz"));
    std::ofstream(tmp / "junk.gwpz") << "not a zip";
    CHECK_FALSE(persistence::unpack_gwpz(tmp / "junk.gwpz", tmp / "u3"));
}
