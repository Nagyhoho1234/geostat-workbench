// gw_engines/src/vw/declusterers.cpp — vw.declus.cell (VarioWin's port of
// GSLIB declus) and vw.declus.polygon (VarioWin Voronoi declustering, GEOS).
#include "vw_adapters.hpp"

#if defined(GW_HAVE_VW_CORE)

#include "vw_common.hpp"

#include "vw/geometry/cell_declustering.hpp"
#if defined(GW_HAVE_VW_POLYGON_DECLUSTERING)
#include "vw/geometry/polygon_declustering.hpp"
#endif

#include <cmath>
#include <exception>
#include <limits>
#include <string>
#include <utility>

namespace gw::engines::vw_adapters {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

double plain_mean(const ::vw::Dataset& d) {
    double s = 0.0;
    for (const auto& p : d.points()) s += p.values[0];
    return d.pointCount() ? s / static_cast<double>(d.pointCount()) : kNaN;
}

double weighted_mean(const ::vw::Dataset& d, const std::vector<double>& w) {
    double s = 0.0, sw = 0.0;
    for (std::size_t i = 0; i < d.pointCount(); ++i) {
        s += w[i] * d.points()[i].values[0];
        sw += w[i];
    }
    return sw > 0.0 ? s / sw : kNaN;
}

// Weights per kept point -> WeightSet over all dataset rows (NaN where trimmed).
WeightSet to_weight_set(const Dataset& ds, const PointSet& pts, const std::vector<double>& w,
                        const std::string& name) {
    WeightSet ws;
    ws.name = name;
    ws.w.assign(ds.row_count(), kNaN);
    for (std::size_t k = 0; k < w.size(); ++k) ws.w[pts.rows[k]] = w[k];
    return ws;
}

Result<PointSet> points_for(const Dataset& ds, const DeclusParams& p) {
    PointRequest req;
    req.variable = p.variable;
    req.tmin = p.tmin;
    req.tmax = p.tmax;
    auto pts = extract_points(ds, req);
    if (!pts) return pts.error();
    if (pts->data.pointCount() == 0)
        return make_gw_error(ErrorCode::InvalidArgument, kTooFewData,
                             "declustering: no usable data for '" + p.variable + "'");
    return pts;
}

class CellDeclusterer final : public IDeclusterer {
public:
    [[nodiscard]] std::string_view id() const override { return ids::kCellDeclus; }

    [[nodiscard]] Result<DeclusOutput> run(const Dataset& ds, const DeclusParams& p, JobContext& ctx) override {
        if (p.method != DeclusParams::Method::Cell) return bad_input("vw.declus.cell: method must be Cell");
        if (ctx.is_cancelled()) return cancelled_error("vw.declus.cell");
        if (p.noff < 1) return bad_input("vw.declus.cell: noff must be >= 1");
        // N-36: anisotropy 0 or negative collapses every cell (all weights 0).
        if (!(std::isfinite(p.anis_y) && p.anis_y > 0.0) || !(std::isfinite(p.anis_z) && p.anis_z > 0.0))
            return bad_input("vw.declus.cell: the cell anisotropy factors must be finite and > 0");
        if (!std::isfinite(p.fixed_cell_size) || !std::isfinite(p.cmin) || !std::isfinite(p.cmax))
            return bad_input("vw.declus.cell: cell sizes must be finite");
        auto pts = points_for(ds, p);
        if (!pts) return pts.error();

        ::vw::geometry::CellDeclusterParams cp;
        cp.numOffsets = p.noff;
        cp.anisotropyY = p.anis_y;
        cp.anisotropyZ = p.anis_z;
        cp.minimize = p.minimize_mean;
        if (p.fixed_cell_size > 0.0) {
            cp.numCellSizes = 0;
            cp.minCellSize = cp.maxCellSize = p.fixed_cell_size;
        } else {
            if (p.ncell < 1 || !(p.cmin > 0.0) || p.cmax < p.cmin)
                return bad_input("vw.declus.cell: need ncell >= 1 and 0 < cmin <= cmax");
            // GSLIB declus: ncell = 1 means a single cell size cmin.
            cp.numCellSizes = p.ncell == 1 ? 0 : p.ncell;
            cp.minCellSize = p.cmin;
            cp.maxCellSize = p.ncell == 1 ? p.cmin : p.cmax;
        }

        ::vw::geometry::CellDeclusterResult r;
        try {
            r = ::vw::geometry::declusterCell(pts->data, 0, cp);
        } catch (const std::exception& e) {
            return bad_input(std::string("vw.declus.cell: ") + e.what());
        }
        if (ctx.is_cancelled()) return cancelled_error("vw.declus.cell");
        {
            double wsum = 0.0;
            bool finite = std::isfinite(r.declusteredMean);
            for (double x : r.weights) {
                finite = finite && std::isfinite(x);
                wsum += x;
            }
            if (!finite || !(wsum > 0.0))
                return bad_input("vw.declus.cell: cell declustering gave no usable weights");
        }

        DeclusOutput out;
        out.summary.method = DeclusterResult::Method::Cell;
        out.summary.variable = p.variable;
        out.summary.weight_set = p.weight_set_name;
        out.summary.naive_mean = plain_mean(pts->data);
        for (const auto& [size, mean] : r.curve) {
            out.summary.cell_sizes.push_back(size);
            out.summary.declustered_means.push_back(mean);
        }
        // GSLIB declus keeps equal weights (best size 0) unless some cell size
        // improves on the naive mean; VarioWin always picks a size.
        const bool improves = p.fixed_cell_size > 0.0 || cp.numCellSizes == 0 ||
                              (p.minimize_mean ? r.declusteredMean < out.summary.naive_mean
                                               : r.declusteredMean > out.summary.naive_mean);
        std::vector<double> w = r.weights;
        if (improves) {
            out.summary.chosen_cell_size = r.bestCellSize;
            out.summary.declustered_mean = r.declusteredMean;
        } else {
            w.assign(w.size(), 1.0);
            out.summary.chosen_cell_size = 0.0;
            out.summary.declustered_mean = out.summary.naive_mean;
        }
        out.weights = to_weight_set(ds, *pts, w, p.weight_set_name);
        ctx.report_progress(1.0, "vw.declus.cell");
        return out;
    }
};

#if defined(GW_HAVE_VW_POLYGON_DECLUSTERING)
class PolygonDeclusterer final : public IDeclusterer {
public:
    [[nodiscard]] std::string_view id() const override { return ids::kPolygonDeclus; }

    [[nodiscard]] Result<DeclusOutput> run(const Dataset& ds, const DeclusParams& p, JobContext& ctx) override {
        if (p.method != DeclusParams::Method::Polygon)
            return bad_input("vw.declus.polygon: method must be Polygon");
        if (ds.is3d()) return not_implemented("polygon declustering of 3D data");
        if (ctx.is_cancelled()) return cancelled_error("vw.declus.polygon");
        auto pts = points_for(ds, p);
        if (!pts) return pts.error();
        std::vector<double> w;
        try {
            w = ::vw::geometry::declusterPolygon(pts->data);
        } catch (const std::exception& e) {
            return bad_input(std::string("vw.declus.polygon: ") + e.what());
        }
        DeclusOutput out;
        out.summary.method = DeclusterResult::Method::Polygon;
        out.summary.variable = p.variable;
        out.summary.weight_set = p.weight_set_name;
        out.summary.naive_mean = plain_mean(pts->data);
        out.summary.declustered_mean = weighted_mean(pts->data, w);
        out.weights = to_weight_set(ds, *pts, w, p.weight_set_name);
        ctx.report_progress(1.0, "vw.declus.polygon");
        return out;
    }
};
#endif

}  // namespace

std::unique_ptr<IDeclusterer> make_cell_declusterer() { return std::make_unique<CellDeclusterer>(); }

std::unique_ptr<IDeclusterer> make_polygon_declusterer() {
#if defined(GW_HAVE_VW_POLYGON_DECLUSTERING)
    return std::make_unique<PolygonDeclusterer>();
#else
    return nullptr;
#endif
}

}  // namespace gw::engines::vw_adapters

#else

namespace gw::engines::vw_adapters {
std::unique_ptr<IDeclusterer> make_cell_declusterer() { return nullptr; }
std::unique_ptr<IDeclusterer> make_polygon_declusterer() { return nullptr; }
}  // namespace gw::engines::vw_adapters

#endif  // GW_HAVE_VW_CORE
