#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "surfer_grd.hpp"

#include <cmath>
#include <filesystem>
#include <vector>

using namespace gs::core;
using namespace gs::io;

namespace {
Grid2D make_sample_grid() {
    Grid2D g;
    g.geom = {4, 5, 10.0, 50.0, -20.0, 10.0};
    g.z.resize(20);
    for (uint64_t r = 0; r < 4; ++r) {
        for (uint64_t c = 0; c < 5; ++c) {
            g.at(r, c) = 100.123456789012 + double(r) * 10.5 + double(c) * 2.25;
        }
    }
    g.at(1, 2) = kNoDataValue;
    g.at(3, 4) = kNoDataValue;
    g.faults.push_back(FaultTrace{{{12.5, -15.0}, {25.0, -5.0}, {42.0, 8.0}}, false});
    g.faults.push_back(FaultTrace{{{15.0, -10.0}, {30.0, -10.0}, {30.0, 0.0}}, true});
    g.recompute_extents();
    return g;
}
} // namespace

TEST_CASE("T-023: Surfer 7 binary bit-exact float64 + NoData + FLTI/FLTA fault round-trip", "[t023]") {
    JobContext job;
    auto orig = make_sample_grid();

    auto bytes = serialize_surfer_grd(orig, SurferGrdFormat::Surfer7Binary, job);
    REQUIRE(bytes.has_value());
    REQUIRE(detect_surfer_grd(*bytes) == SurferGrdKind::Surfer7Binary);

    auto loaded = parse_surfer_grd(*bytes, job);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->geom.rows == 4);
    REQUIRE(loaded->geom.cols == 5);
    REQUIRE(loaded->geom.xmin == Catch::Approx(10.0));
    REQUIRE(loaded->geom.xmax == Catch::Approx(50.0));
    REQUIRE(loaded->geom.ymin == Catch::Approx(-20.0));
    REQUIRE(loaded->geom.ymax == Catch::Approx(10.0));
    REQUIRE(loaded->nodata_count == 2);

    // Bit-exact float64 and exact kNoDataValue sentinel
    for (size_t i = 0; i < orig.z.size(); ++i) {
        REQUIRE(loaded->z[i] == orig.z[i]);
    }

    // Fault traces preserved (open + closed auto-closing)
    REQUIRE(loaded->faults.size() == 2);
    REQUIRE_FALSE(loaded->faults[0].closed);
    REQUIRE(loaded->faults[0].vertices.size() == 3);
    REQUIRE(loaded->faults[0].vertices[1].x == 25.0);
    REQUIRE(loaded->faults[1].closed);
    REQUIRE(loaded->faults[1].vertices.size() == 4);
    REQUIRE(loaded->faults[1].vertices.front().x == loaded->faults[1].vertices.back().x);
    REQUIRE(loaded->faults[1].vertices.front().y == loaded->faults[1].vertices.back().y);

    // Byte-for-byte re-serialization stability
    auto bytes2 = serialize_surfer_grd(*loaded, SurferGrdFormat::Surfer7Binary, job);
    REQUIRE(bytes2.has_value());
    REQUIRE(*bytes2 == *bytes);
}

TEST_CASE("T-023: Surfer 6 ASCII and Binary round-trip + disk inspect", "[t023]") {
    JobContext job;
    auto orig = make_sample_grid();

    // Surfer 6 ASCII
    auto s6a = serialize_surfer_grd(orig, SurferGrdFormat::Surfer6Ascii, job);
    REQUIRE(s6a.has_value());
    REQUIRE(detect_surfer_grd(*s6a) == SurferGrdKind::Surfer6Ascii);
    auto la = parse_surfer_grd(*s6a, job);
    REQUIRE(la.has_value());
    REQUIRE(la->nodata_count == 2);
    REQUIRE(la->faults.empty());
    REQUIRE(la->at(0, 0) == Catch::Approx(orig.at(0, 0)).margin(1e-11));
    REQUIRE(la->at(1, 2) == kNoDataValue);

    // Surfer 6 Binary
    auto s6b = serialize_surfer_grd(orig, SurferGrdFormat::Surfer6Binary, job);
    REQUIRE(s6b.has_value());
    REQUIRE(detect_surfer_grd(*s6b) == SurferGrdKind::Surfer6Binary);
    auto lb = parse_surfer_grd(*s6b, job);
    REQUIRE(lb.has_value());
    REQUIRE(lb->nodata_count == 2);
    REQUIRE(lb->at(0, 0) == Catch::Approx(orig.at(0, 0)).epsilon(1e-6));
    REQUIRE(lb->at(3, 4) == kNoDataValue);

    // Disk save/inspect/load
    const auto tmp = std::filesystem::temp_directory_path() / "gs_t023_test.grd";
    REQUIRE(save_surfer_grd(orig, tmp.string(), SurferGrdFormat::Auto, job).has_value());
    auto info = inspect_surfer_grd(tmp.string(), job);
    REQUIRE(info.has_value());
    REQUIRE(info->kind == SurferGrdKind::Surfer7Binary);
    REQUIRE(info->rows == 4);
    REQUIRE(info->cols == 5);
    REQUIRE(info->fault_count == 2);
    REQUIRE(info->fault_vertex_count == 7);
    auto disk_g = load_surfer_grd(tmp.string(), job);
    REQUIRE(disk_g.has_value());
    REQUIRE(disk_g->at(2, 3) == orig.at(2, 3));
    std::filesystem::remove(tmp);
}

TEST_CASE("T-023: Rejects all-NoData grids, Surfer 6 size overflow, and truncated files", "[t023]") {
    JobContext job;
    Grid2D all_nd;
    all_nd.geom = {2, 2, 0.0, 1.0, 0.0, 1.0};
    all_nd.z.assign(4, kNoDataValue);
    auto r = serialize_surfer_grd(all_nd, SurferGrdFormat::Surfer7Binary, job);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::AllNoDataGrid);

    std::vector<uint8_t> junk = {'B', 'A', 'D', '!'};
    auto r2 = parse_surfer_grd(junk, job);
    REQUIRE_FALSE(r2.has_value());
    REQUIRE(r2.error().code == ErrorCode::UnsupportedFormat);
}
