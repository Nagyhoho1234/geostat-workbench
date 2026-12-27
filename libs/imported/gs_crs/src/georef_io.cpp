// =============================================================================
//  gs_crs/georef_io.cpp — .georef JSON codec & unified 10-method SpatialWarp
//  (Task T-022, Doc 04 §5.4).
// =============================================================================

#include "georef_io.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>

namespace gs::crs {

using core::ErrorCode;
using core::Point2D;
using core::Result;
using json = nlohmann::json;

Result<SpatialWarp> SpatialWarp::fit_impl(const GeorefDoc& doc, bool invert) {
    const auto poly_m = parse_poly_warp_method(doc.warp_method);
    const auto rbf_m = parse_rbf_warp_method(doc.warp_method);
    if (!poly_m.has_value() && !rbf_m.has_value()) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "unknown warp_method in .georef", doc.warp_method);
    }

    if (poly_m.has_value()) {
        std::vector<PolyControlPoint> gcps;
        gcps.reserve(doc.points.size());
        for (const GeorefPoint& p : doc.points) {
            if (!p.enabled) continue;
            if (invert) {
                gcps.push_back(PolyControlPoint{p.dst_x, p.dst_y, p.src_x, p.src_y});
            } else {
                gcps.push_back(PolyControlPoint{p.src_x, p.src_y, p.dst_x, p.dst_y});
            }
        }
        auto fitted = fit_poly_warp_with_report(*poly_m, gcps);
        if (!fitted) return fitted.error();
        return SpatialWarp(std::move(fitted->warp), std::move(fitted->report));
    }

    std::vector<RbfControlPoint> gcps;
    gcps.reserve(doc.points.size());
    for (const GeorefPoint& p : doc.points) {
        if (!p.enabled) continue;
        if (invert) {
            gcps.push_back(RbfControlPoint{p.dst_x, p.dst_y, p.src_x, p.src_y});
        } else {
            gcps.push_back(RbfControlPoint{p.src_x, p.src_y, p.dst_x, p.dst_y});
        }
    }
    auto fitted = fit_rbf_warp(*rbf_m, gcps);
    if (!fitted) return fitted.error();
    return SpatialWarp(std::move(*fitted));
}

Result<GeorefDoc> parse_georef_json(std::string_view json_text) {
    json j;
    try {
        j = json::parse(json_text.begin(), json_text.end());
    } catch (const std::exception& ex) {
        return core::make_error(ErrorCode::ParseError, "malformed .georef JSON", ex.what());
    }
    if (!j.is_object()) {
        return core::make_error(ErrorCode::ParseError, ".georef root must be a JSON object");
    }

    GeorefDoc doc;
    if (j.contains("format")) {
        if (!j["format"].is_string() || j["format"].get<std::string>() != "georef") {
            return core::make_error(ErrorCode::UnsupportedFormat,
                                    "expected .georef format == 'georef'");
        }
        doc.format = j["format"].get<std::string>();
    }
    if (j.contains("version")) {
        if (!j["version"].is_number_integer() || j["version"].get<int>() != 1) {
            return core::make_error(ErrorCode::UnsupportedFormat,
                                    "unsupported .georef version");
        }
        doc.version = j["version"].get<int>();
    }
    if (j.contains("warp_method") && j["warp_method"].is_string()) {
        doc.warp_method = j["warp_method"].get<std::string>();
    }
    if (j.contains("source_units") && j["source_units"].is_string()) {
        doc.source_units = j["source_units"].get<std::string>();
    }
    if (j.contains("target_crs_wkt2") && j["target_crs_wkt2"].is_string()) {
        doc.target_crs_wkt2 = j["target_crs_wkt2"].get<std::string>();
    }

    if (!j.contains("points") || !j["points"].is_array()) {
        return core::make_error(ErrorCode::ParseError, ".georef missing 'points' array");
    }

    doc.points.reserve(j["points"].size());
    for (std::size_t i = 0; i < j["points"].size(); ++i) {
        const json& jp = j["points"][i];
        if (!jp.is_object() ||
            !jp.contains("src_x") || !jp.contains("src_y") ||
            !jp.contains("dst_x") || !jp.contains("dst_y") ||
            !jp["src_x"].is_number() || !jp["src_y"].is_number() ||
            !jp["dst_x"].is_number() || !jp["dst_y"].is_number()) {
            return core::make_error(ErrorCode::ParseError,
                                    "invalid control point in .georef",
                                    "index " + std::to_string(i));
        }
        GeorefPoint pt;
        pt.id = (jp.contains("id") && jp["id"].is_string())
                    ? jp["id"].get<std::string>()
                    : ("P" + std::to_string(i + 1));
        pt.src_x = jp["src_x"].get<double>();
        pt.src_y = jp["src_y"].get<double>();
        pt.dst_x = jp["dst_x"].get<double>();
        pt.dst_y = jp["dst_y"].get<double>();
        if (!std::isfinite(pt.src_x) || !std::isfinite(pt.src_y) ||
            !std::isfinite(pt.dst_x) || !std::isfinite(pt.dst_y)) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "non-finite control point coordinate in .georef", pt.id);
        }
        pt.enabled = (!jp.contains("enabled") || !jp["enabled"].is_boolean())
                         ? true
                         : jp["enabled"].get<bool>();
        doc.points.push_back(std::move(pt));
    }

    return doc;
}

std::string serialize_georef_json(const GeorefDoc& doc) {
    json pts = json::array();
    for (const GeorefPoint& p : doc.points) {
        pts.push_back(json{
            {"id", p.id},
            {"src_x", p.src_x},
            {"src_y", p.src_y},
            {"dst_x", p.dst_x},
            {"dst_y", p.dst_y},
            {"enabled", p.enabled},
        });
    }
    json root{
        {"format", doc.format.empty() ? "georef" : doc.format},
        {"version", doc.version},
        {"warp_method", doc.warp_method},
        {"source_units", doc.source_units},
        {"target_crs_wkt2", doc.target_crs_wkt2},
        {"points", std::move(pts)},
    };
    return root.dump(2);
}

Result<GeorefDoc> load_georef_file(const std::filesystem::path& path) {
    std::ifstream ifs(path);
    if (!ifs) {
        return core::make_error(ErrorCode::FileNotFound,
                                "cannot open .georef file", path.string());
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return parse_georef_json(oss.str());
}

Result<void> save_georef_file(const std::filesystem::path& path, const GeorefDoc& doc) {
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs) {
        return core::make_error(ErrorCode::FileNotFound,
                                "cannot write .georef file", path.string());
    }
    ofs << serialize_georef_json(doc);
    if (!ofs.good()) {
        return core::make_error(ErrorCode::ParseError,
                                "write error saving .georef file", path.string());
    }
    return core::ok_result();
}

// =============================================================================
//  SpatialWarp
// =============================================================================

Point2D SpatialWarp::apply(double x, double y) const noexcept {
    if (const auto* pw = std::get_if<PolyWarp>(&impl_)) {
        return pw->apply(x, y);
    }
    return std::get<RbfWarp>(impl_).apply(x, y);
}

void SpatialWarp::apply(std::span<const Point2D> src, std::span<Point2D> dst) const {
    if (const auto* pw = std::get_if<PolyWarp>(&impl_)) {
        pw->apply(src, dst);
    } else {
        std::get<RbfWarp>(impl_).apply(src, dst);
    }
}

std::string SpatialWarp::method_name() const {
    if (const auto* pw = std::get_if<PolyWarp>(&impl_)) {
        return poly_warp_method_name(pw->method());
    }
    return rbf_warp_method_name(std::get<RbfWarp>(impl_).method());
}

Result<SpatialWarp> SpatialWarp::fit_forward(const GeorefDoc& doc) {
    return fit_impl(doc, /*invert=*/false);
}

Result<SpatialWarp> SpatialWarp::fit_inverse(const GeorefDoc& doc) {
    return fit_impl(doc, /*invert=*/true);
}

}  // namespace gs::crs
