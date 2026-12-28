// .gwpz: zip of a .gwproj directory.
#include "test_support.hpp"

#include "file_io.hpp"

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

// N-48: a failed write while extracting (full disk) is an error, not a
// truncated file reported as success.
TEST_CASE("unpack reports a failed entry write (N-48)", "[persist][gwpz]") {
    namespace pd = gw::persistence::detail;
    struct Disarm {
        ~Disarm() { pd::set_write_fault(-1); }
    } disarm;
    gwtest::TempDir tmp("gwpz_n48");
    Project p;
    add(p, gwtest::sample_dataset(1), "data");
    const auto dir = tmp / "P.gwproj";
    REQUIRE(p.save_as(dir));
    REQUIRE(persistence::pack_gwpz(dir, tmp / "p.gwpz"));
    pd::set_write_fault(0);
    auto out = persistence::unpack_gwpz(tmp / "p.gwpz", tmp / "unpacked");
    pd::set_write_fault(-1);
    REQUIRE_FALSE(out);
    CHECK(out.error().detail == "gw.persist.io");
}

// N-49: a project path outside the ANSI code page saves, opens and packs.
TEST_CASE("projects under non-ANSI paths (N-49)", "[persist][gwpz][unicode]") {
    gwtest::TempDir tmp("gwpz_n49");
    Project p;
    add(p, gwtest::sample_dataset(1), "data");
    const auto dir = tmp.path() / fs::path(u8"Δοκιμή őű 测试.gwproj");
    REQUIRE(p.save_as(dir));
    REQUIRE(p.save());
    auto q = Project::open(dir);
    REQUIRE(q);
    CHECK(q->name() == std::string(reinterpret_cast<const char*>(u8"Δοκιμή őű 测试")));
    REQUIRE(persistence::pack_gwpz(dir, tmp.path() / fs::path(u8"Δ.gwpz")));
    auto out = persistence::unpack_gwpz(tmp.path() / fs::path(u8"Δ.gwpz"), tmp.path() / fs::path(u8"κ"));
    REQUIRE(out);
    REQUIRE(Project::open(*out));
}
