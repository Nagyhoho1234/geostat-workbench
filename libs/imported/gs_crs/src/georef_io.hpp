#pragma once
// =============================================================================
//  gs_crs/georef_io.hpp — .georef control-point file I/O (Doc 04 §5.4) &
//  unified 10-method SpatialWarp dispatcher (Task T-022, Ch. 26).
// =============================================================================

#include "warp_poly.hpp"
#include "warp_rbf.hpp"

#include <gs/core/types.hpp>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <utility>

namespace gs::crs {

// Single ground-control point in a .georef document (Doc 04 §5.4).
struct GeorefPoint {
    std::string id;
    double src_x{0.0};
    double src_y{0.0};
    double dst_x{0.0};
    double dst_y{0.0};
    bool enabled{true};
};

// Canonical .georef JSON document (Doc 04 §5.4).
struct GeorefDoc {
    std::string format{"georef"};
    int version{1};
    std::string warp_method{"Affine"};  // any of the 10 Poly/RBF names (incl. "Marcov")
    std::string source_units{"pixel"};
    std::string target_crs_wkt2{"EPSG:4326"};
    std::vector<GeorefPoint> points;
};

[[nodiscard]] core::Result<GeorefDoc> parse_georef_json(std::string_view json_text);
[[nodiscard]] std::string serialize_georef_json(const GeorefDoc& doc);

[[nodiscard]] core::Result<GeorefDoc> load_georef_file(const std::filesystem::path& path);
[[nodiscard]] core::Result<void> save_georef_file(const std::filesystem::path& path,
                                                  const GeorefDoc& doc);

// Unified 10-method warp wrapper combining PolyWarp (T-020) and RbfWarp (T-021).
class SpatialWarp {
public:
    [[nodiscard]] core::Point2D apply(double x, double y) const noexcept;
    [[nodiscard]] core::Point2D apply(const core::Point2D& p) const noexcept {
        return apply(p.x, p.y);
    }
    void apply(std::span<const core::Point2D> src, std::span<core::Point2D> dst) const;

    [[nodiscard]] bool is_polynomial() const noexcept {
        return std::holds_alternative<PolyWarp>(impl_);
    }
    [[nodiscard]] std::string method_name() const;
    // Populated for polynomial methods; nullopt for exact RBF/IDW interpolators.
    [[nodiscard]] const std::optional<PolyWarpReport>& rms_report() const noexcept {
        return rms_report_;
    }

    // Fit forward (src -> dst) warp from enabled points in `doc`.
    [[nodiscard]] static core::Result<SpatialWarp> fit_forward(const GeorefDoc& doc);
    // Fit inverse (dst -> src) warp by swapping source/target of enabled points
    // (used for backward-mapped raster resampling across all 10 methods).
    [[nodiscard]] static core::Result<SpatialWarp> fit_inverse(const GeorefDoc& doc);

private:
    std::variant<PolyWarp, RbfWarp> impl_;
    std::optional<PolyWarpReport> rms_report_;

    [[nodiscard]] static core::Result<SpatialWarp> fit_impl(const GeorefDoc& doc, bool invert);
    SpatialWarp(PolyWarp w, PolyWarpReport rep)
        : impl_(std::move(w)), rms_report_(std::move(rep)) {}
    explicit SpatialWarp(RbfWarp w) : impl_(std::move(w)) {}
};

}  // namespace gs::crs
