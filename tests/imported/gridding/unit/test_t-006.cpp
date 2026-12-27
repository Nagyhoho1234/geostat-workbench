// =============================================================================
//  tests/unit/test_t-006.cpp — gs_core ICommand, LayerType and the exhaustive
//  16 x 16 layer compatibility truth table (T-006, Doc 01 §4, Doc 02 §2.5).
// =============================================================================

#include <gs/core/command.hpp>
#include <gs/core/layer_compat.hpp>
#include <gs/core/types.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <cstddef>

using namespace gs::core;

namespace {

// Row order == candidate (adding layer), column order == existing layer.
constexpr LayerType kAllLayers[16] = {
    LayerType::BaseVector,      // 0
    LayerType::BaseRaster,      // 1
    LayerType::Contour,         // 2
    LayerType::Post,            // 3
    LayerType::ClassedPost,     // 4
    LayerType::ColorRelief,     // 5
    LayerType::GridValues,      // 6
    LayerType::Watershed,       // 7
    LayerType::Vector1Grid,     // 8
    LayerType::Vector2Grid,     // 9
    LayerType::Viewshed,        // 10
    LayerType::PeaksDepressions,// 11
    LayerType::Surface3D,       // 12
    LayerType::Wireframe3D,     // 13
    LayerType::PointCloud,      // 14
    LayerType::Drillhole,       // 15
};

// Helper to spell out a row of 16 booleans in column order.
using Row = std::array<bool, 16>;

constexpr int layer_index(LayerType t) { return static_cast<int>(t); }

// Reference truth table transcribed directly from Doc 01 §4 and the
// pairwise interpretation of its notes. Build the expected table from the
// written rules so a typo in one cell cannot hide behind a generated matrix.
constexpr Row make_row(LayerType candidate) {
    Row row{};
    for (int e = 0; e < 16; ++e) {
        const LayerType existing = kAllLayers[e];
        bool allowed = false;
        switch (candidate) {
            case LayerType::BaseVector:
            case LayerType::Contour:
            case LayerType::Post:
            case LayerType::ClassedPost:
            case LayerType::GridValues:
            case LayerType::Watershed:
            case LayerType::Vector1Grid:
            case LayerType::Vector2Grid:
            case LayerType::PeaksDepressions:
                allowed = true;
                break;
            case LayerType::BaseRaster:
            case LayerType::ColorRelief:
            case LayerType::Surface3D:
            case LayerType::PointCloud:
            case LayerType::Drillhole:
                allowed = existing != LayerType::Wireframe3D;
                break;
            case LayerType::Wireframe3D:
                allowed = existing != LayerType::BaseRaster &&
                          existing != LayerType::ColorRelief &&
                          existing != LayerType::Viewshed &&
                          existing != LayerType::Surface3D &&
                          existing != LayerType::Wireframe3D &&
                          existing != LayerType::PointCloud &&
                          existing != LayerType::Drillhole;
                break;
            case LayerType::Viewshed:
                // Requires >= 1 grid-backed layer; forbidden with wireframe.
                allowed = existing != LayerType::Wireframe3D &&
                          existing != LayerType::BaseVector &&
                          existing != LayerType::BaseRaster &&
                          existing != LayerType::Post &&
                          existing != LayerType::ClassedPost &&
                          existing != LayerType::PointCloud &&
                          existing != LayerType::Drillhole;
                break;
        }
        row[static_cast<std::size_t>(e)] = allowed;
    }
    return row;
}

class MockCommand final : public ICommand {
public:
    MockCommand(std::string name, int& counter, int delta = 1,
                ErrorCode fail_code = ErrorCode::Ok)
        : name_(std::move(name)), counter_(counter), delta_(delta), fail_code_(fail_code) {}

    [[nodiscard]] std::string label() const override { return name_; }

    Result<void> execute() override {
        if (fail_code_ != ErrorCode::Ok) {
            return make_unexpected(fail_code_, "execute failed", name_);
        }
        counter_ += delta_;
        ++execute_calls;
        return ok_result();
    }

    Result<void> undo() override {
        counter_ -= delta_;
        ++undo_calls;
        return ok_result();
    }

    [[nodiscard]] bool can_merge_with(const ICommand& other) const override {
        const auto* o = dynamic_cast<const MockCommand*>(&other);
        return mergeable_ && o != nullptr && o->mergeable_ && o->name_ == name_;
    }

    void merge_from(ICommand& other) override {
        auto* o = dynamic_cast<MockCommand*>(&other);
        delta_ += o->delta_;
        ++merged;
    }

    int execute_calls{0};
    int undo_calls{0};
    int merged{0};
    bool mergeable_{false};

private:
    std::string name_;
    int& counter_;
    int delta_;
    ErrorCode fail_code_;
};

} // namespace

TEST_CASE("LayerType has the 16 contract enumerators in declaration order", "[t006][layer]") {
    STATIC_REQUIRE(kLayerTypeCount == 16);
    STATIC_REQUIRE(std::is_same_v<std::underlying_type_t<LayerType>, uint8_t>);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::BaseVector) == 0);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::BaseRaster) == 1);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Contour) == 2);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Post) == 3);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::ClassedPost) == 4);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::ColorRelief) == 5);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::GridValues) == 6);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Watershed) == 7);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Vector1Grid) == 8);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Vector2Grid) == 9);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Viewshed) == 10);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::PeaksDepressions) == 11);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Surface3D) == 12);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Wireframe3D) == 13);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::PointCloud) == 14);
    STATIC_REQUIRE(static_cast<uint8_t>(LayerType::Drillhole) == 15);
    for (int i = 0; i < 16; ++i) {
        REQUIRE(layer_index(kAllLayers[i]) == i);
    }
}

TEST_CASE("exhaustive 16x16 layer compatibility truth table", "[t006][layer]") {
    int checks = 0;
    for (LayerType candidate : kAllLayers) {
        const Row expected = make_row(candidate);
        for (int e = 0; e < 16; ++e) {
            const LayerType existing = kAllLayers[e];
            const bool actual =
                is_layer_compatible(std::vector<LayerType>{existing}, candidate);
            INFO("candidate=" << layer_index(candidate) << " existing=" << e);
            REQUIRE(actual == expected[static_cast<std::size_t>(e)]);
            ++checks;
        }
    }
    REQUIRE(checks == 16 * 16);
}

TEST_CASE("explicit spot checks of the Doc 01 Section 4 matrix", "[t006][layer]") {
    using L = LayerType;
    // Empty map: everything except Viewshed is allowed.
    for (LayerType c : kAllLayers) {
        INFO("candidate=" << layer_index(c));
        REQUIRE(is_layer_compatible({}, c) == (c != L::Viewshed));
    }

    // Base (vector), Contour, Post, Classed Post, Vector: allowed everywhere.
    for (LayerType c : {L::BaseVector, L::Contour, L::Post, L::ClassedPost,
                        L::Vector1Grid, L::Vector2Grid}) {
        for (LayerType e : kAllLayers) {
            INFO("candidate=" << layer_index(c) << " existing=" << layer_index(e));
            REQUIRE(is_layer_compatible({e}, c));
        }
    }

    // Base (raster) & Color Relief: forbidden only with 3D Wireframe.
    for (LayerType c : {L::BaseRaster, L::ColorRelief}) {
        for (LayerType e : kAllLayers) {
            INFO("candidate=" << layer_index(c) << " existing=" << layer_index(e));
            REQUIRE(is_layer_compatible({e}, c) == (e != L::Wireframe3D));
        }
    }

    // 3D Surface: forbidden with wireframe, allowed coincident with surface.
    REQUIRE(is_layer_compatible({L::Surface3D}, L::Surface3D));
    REQUIRE(is_layer_compatible({L::BaseVector}, L::Surface3D));
    REQUIRE_FALSE(is_layer_compatible({L::Wireframe3D}, L::Surface3D));
    REQUIRE(is_layer_compatible({L::PointCloud}, L::Surface3D));

    // 3D Wireframe: max 1, symmetric against raster/color-relief/viewshed/3D layers.
    for (LayerType e : kAllLayers) {
        const bool allowed = e != L::BaseRaster && e != L::ColorRelief &&
                             e != L::Viewshed && e != L::Surface3D &&
                             e != L::Wireframe3D && e != L::PointCloud &&
                             e != L::Drillhole;
        INFO("existing=" << layer_index(e));
        REQUIRE(is_layer_compatible({e}, L::Wireframe3D) == allowed);
    }

    // Point Cloud & Drillhole: forbidden only with wireframe.
    for (LayerType c : {L::PointCloud, L::Drillhole}) {
        for (LayerType e : kAllLayers) {
            INFO("candidate=" << layer_index(c) << " existing=" << layer_index(e));
            REQUIRE(is_layer_compatible({e}, c) == (e != L::Wireframe3D));
        }
    }

    // Viewshed: needs >= 1 grid-backed layer; allowed on 3D Surface and with
    // a grid; forbidden on wireframe.
    REQUIRE(is_layer_compatible({L::Contour}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::ColorRelief}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::GridValues}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::Watershed}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::Vector1Grid}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::Vector2Grid}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::PeaksDepressions}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::Surface3D}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::Viewshed}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::Wireframe3D}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::BaseVector}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::BaseRaster}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::Post}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::ClassedPost}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::PointCloud}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::Drillhole}, L::Viewshed));

    // Watershed, Grid Values, Peaks & Depressions: allowed everywhere,
    // including as vector overlays on a wireframe.
    for (LayerType c : {L::GridValues, L::Watershed, L::PeaksDepressions}) {
        for (LayerType e : kAllLayers) {
            INFO("candidate=" << layer_index(c) << " existing=" << layer_index(e));
            REQUIRE(is_layer_compatible({e}, c));
        }
        REQUIRE(is_layer_compatible({L::Wireframe3D}, c));
    }

    // Drillhole: forbidden with 3D Wireframe.
    for (LayerType e : kAllLayers) {
        INFO("existing=" << layer_index(e));
        REQUIRE(is_layer_compatible({e}, L::Drillhole) == (e != L::Wireframe3D));
    }
}

TEST_CASE("layer compatibility with multiple existing layers", "[t006][layer]") {
    using L = LayerType;

    // Compatible layers compose: vector + contour + post map.
    REQUIRE(is_layer_compatible({L::BaseVector, L::Contour, L::Post}, L::ColorRelief));
    REQUIRE(is_layer_compatible({L::BaseVector, L::Contour}, L::Viewshed));

    // One incompatible existing layer blocks the candidate.
    REQUIRE_FALSE(is_layer_compatible({L::BaseVector, L::Wireframe3D}, L::Surface3D));
    REQUIRE_FALSE(is_layer_compatible({L::Contour, L::Wireframe3D}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::Contour, L::Wireframe3D}, L::Wireframe3D));
    REQUIRE_FALSE(is_layer_compatible({L::Surface3D, L::Wireframe3D}, L::BaseRaster));

    // Viewshed is a whole-map rule: a map that holds a Point Cloud AND a
    // grid-backed layer satisfies "requires >= 1 grid".
    REQUIRE(is_layer_compatible({L::PointCloud, L::Contour}, L::Viewshed));
    REQUIRE(is_layer_compatible({L::Drillhole, L::Surface3D}, L::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({L::PointCloud, L::BaseVector}, L::Viewshed));

    // Order of existing layers does not matter.
    REQUIRE(is_layer_compatible({L::Contour, L::PointCloud}, L::Viewshed) ==
            is_layer_compatible({L::PointCloud, L::Contour}, L::Viewshed));

    // Duplicates of compatible layers remain compatible.
    REQUIRE(is_layer_compatible({L::BaseVector, L::BaseVector, L::BaseVector}, L::Contour));
    REQUIRE(is_layer_compatible({L::Surface3D, L::Surface3D}, L::Surface3D));
}

TEST_CASE("Wireframe3D compatibility is symmetric regardless of insertion order",
          "[t006][layer][f01]") {
    using L = LayerType;
    for (LayerType t : kAllLayers) {
        INFO("layer=" << layer_index(t));
        REQUIRE(is_layer_compatible({L::Wireframe3D}, t) ==
                is_layer_compatible({t}, L::Wireframe3D));
    }
    REQUIRE_FALSE(is_layer_compatible({L::BaseRaster}, L::Wireframe3D));
    REQUIRE_FALSE(is_layer_compatible({L::ColorRelief}, L::Wireframe3D));
    REQUIRE_FALSE(is_layer_compatible({L::Viewshed}, L::Wireframe3D));
    REQUIRE_FALSE(is_layer_compatible({L::Contour, L::BaseRaster}, L::Wireframe3D));
    REQUIRE_FALSE(is_layer_compatible({L::Contour, L::ColorRelief}, L::Wireframe3D));
    REQUIRE_FALSE(is_layer_compatible({L::Contour, L::Viewshed}, L::Wireframe3D));
}

TEST_CASE("invalid LayerType values are rejected", "[t006][layer]") {
    const auto bogus = static_cast<LayerType>(16);
    const auto bogus2 = static_cast<LayerType>(255);

    REQUIRE_FALSE(is_layer_compatible({}, bogus));
    REQUIRE_FALSE(is_layer_compatible({LayerType::BaseVector}, bogus));
    REQUIRE_FALSE(is_layer_compatible({bogus}, LayerType::Contour));
    REQUIRE_FALSE(is_layer_compatible({bogus}, LayerType::Viewshed));
    REQUIRE_FALSE(is_layer_compatible({bogus2}, LayerType::BaseVector));
    REQUIRE_FALSE(is_layer_compatible({LayerType::BaseVector, bogus}, LayerType::Contour));
    REQUIRE_FALSE(is_layer_compatible({bogus}, bogus));
}

TEST_CASE("ICommand contract: execute, undo, label and Result errors", "[t006][command]") {
    STATIC_REQUIRE(std::has_virtual_destructor_v<ICommand>);
    STATIC_REQUIRE(std::is_same_v<decltype(&ICommand::label), std::string (ICommand::*)() const>);

    int counter = 10;
    MockCommand cmd("Set value", counter, 5);
    REQUIRE(cmd.label() == "Set value");

    Result<void> r = cmd.execute();
    REQUIRE(r.has_value());
    REQUIRE(counter == 15);
    REQUIRE(cmd.execute_calls == 1);

    Result<void> u = cmd.undo();
    REQUIRE(u.has_value());
    REQUIRE(counter == 10);
    REQUIRE(cmd.undo_calls == 1);

    // Failure path propagates the Error and leaves the document unchanged.
    MockCommand failing("Bad layer", counter, 100, ErrorCode::LayerIncompatible);
    Result<void> fr = failing.execute();
    REQUIRE_FALSE(fr.has_value());
    REQUIRE(fr.error().code == ErrorCode::LayerIncompatible);
    REQUIRE(fr.error().message == "execute failed");
    REQUIRE(counter == 10);
}

TEST_CASE("ICommand default merge behaviour is non-merging", "[t006][command]") {
    int counter = 0;
    MockCommand a("plain", counter, 1);
    MockCommand b("plain", counter, 1);

    // Default implementations.
    REQUIRE_FALSE(a.can_merge_with(b));
    a.merge_from(b);  // no-op by default
    REQUIRE(counter == 0);
}

TEST_CASE("ICommand supports polymorphism, merge and stack-style undo", "[t006][command]") {
    int counter = 0;
    MockCommand a("Brush", counter, 2);
    a.mergeable_ = true;
    MockCommand b("Brush", counter, 3);
    b.mergeable_ = true;
    MockCommand other("Eraser", counter, 4);
    other.mergeable_ = true;

    ICommand& ia = a;
    ICommand& ib = b;
    ICommand& io = other;

    REQUIRE(ia.execute().has_value());
    REQUIRE(counter == 2);
    REQUIRE(ia.can_merge_with(ib));
    REQUIRE_FALSE(ia.can_merge_with(io));

    ia.merge_from(ib);
    REQUIRE(a.merged == 1);
    // The absorbed delta is now part of the merged command: undo releases the
    // combined delta (2 applied by execute, 5 = 2 + 3 reverted by undo).
    REQUIRE(ia.undo().has_value());
    REQUIRE(counter == 2 - 5);

    // Non-mergeable pair never folds.
    MockCommand c("Brush", counter, 1);
    c.mergeable_ = false;
    REQUIRE_FALSE(ia.can_merge_with(c));

    // Stack-style LIFO undo/redo through base-class pointers.
    counter = 0;
    std::vector<std::unique_ptr<ICommand>> stack;
    auto push = [&](std::unique_ptr<ICommand> command) {
        REQUIRE(command->execute().has_value());
        stack.push_back(std::move(command));
    };
    push(std::make_unique<MockCommand>("op1", counter, 1));
    push(std::make_unique<MockCommand>("op2", counter, 2));
    push(std::make_unique<MockCommand>("op3", counter, 3));
    REQUIRE(counter == 6);

    while (!stack.empty()) {
        REQUIRE(stack.back()->undo().has_value());
        stack.pop_back();
    }
    REQUIRE(counter == 0);
}
