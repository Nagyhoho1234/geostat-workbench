#pragma once
// gw_engines/src/vw/vw_common.hpp — helpers shared by the VarioWin adapters
// (internal; only included when GW_HAVE_VW_CORE is defined).

#include "vw_adapters.hpp"

#include "vw/types/dataset.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw::engines::vw_adapters {

// Points of one variable taken from a gw::Dataset for a VarioWin routine.
struct PointSet {
    ::vw::Dataset data;              // one variable (index 0), weights from the weight set (or 1)
    std::vector<std::size_t> rows;   // dataset row of each vw point
    bool is3d = false;
};

struct PointRequest {
    std::string_view variable;
    std::optional<std::string> weight_set;   // nullopt: weight 1 for every point
    double tmin = -1e21, tmax = 1e21;        // keep tmin <= v < tmax (GSLIB)
    double min_weight = -1e300;              // drop rows with weight <= min_weight
    // Optional transform of the kept values (indicator coding).
    std::function<double(double)> value_transform;
};

// Rows with a non-finite coordinate, value or weight, or a value outside
// [tmin, tmax), are skipped.
[[nodiscard]] Result<PointSet> extract_points(const Dataset&, const PointRequest&);

// Error helpers.
[[nodiscard]] Error bad_input(std::string message);
[[nodiscard]] Error cancelled_error(std::string_view what);

// VarioWin angle convention (CCW from +X) <-> GSLIB azimuth (CW from north).
[[nodiscard]] double azimuth_to_math_deg(double azimuth) noexcept;
[[nodiscard]] double math_deg_to_azimuth(double math_deg) noexcept;

}  // namespace gw::engines::vw_adapters
