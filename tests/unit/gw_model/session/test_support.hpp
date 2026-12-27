#pragma once
// Shared helpers for the gw_model session tests.
#include "gw/model/persistence.hpp"
#include "gw/model/project.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <random>
#include <string>

namespace gwtest {

// A fresh, unique directory under the system temp dir; removed on destruction.
class TempDir {
public:
    explicit TempDir(const std::string& tag = "gw") {
        static std::atomic<unsigned> counter{0};
        std::random_device rd;
        path_ = std::filesystem::temp_directory_path() /
                (tag + "_" + std::to_string(rd()) + "_" + std::to_string(counter++));
        std::filesystem::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    [[nodiscard]] const std::filesystem::path& path() const { return path_; }
    [[nodiscard]] std::filesystem::path operator/(const std::string& s) const { return path_ / s; }

private:
    std::filesystem::path path_;
};

inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Executes and REQUIREs success.
inline void run(gw::Project& p, std::unique_ptr<gs::core::ICommand> c) {
    auto r = p.execute(std::move(c));
    INFO((r ? std::string() : r.error().message + " [" + r.error().detail + "]"));
    REQUIRE(r);
}

inline gw::ObjectId add(gw::Project& p, gw::ObjectValue v, const std::string& name,
                        std::vector<gw::Dependency> deps = {}) {
    const auto id = gw::ObjectId::generate();
    run(p, gw::add_object(p, id, std::move(v), name, std::move(deps)));
    return id;
}

// Canonical JSON image of the whole project state (objects in order, with
// name, revision, dependencies, stale flag and payload; bulk data inlined).
nlohmann::json project_image(const gw::Project& p);

// Sample values of every object kind (deterministic for a given seed).
gw::Dataset sample_dataset(unsigned seed, std::size_t rows = 25);
gw::VariogramModel sample_model(unsigned seed);
gw::Grid sample_grid(unsigned seed);
gw::ExperimentalVariogram sample_experimental(unsigned seed);

}  // namespace gwtest
