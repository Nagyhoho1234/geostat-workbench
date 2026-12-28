#include "gw/app/grid_builder.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gw::app {

namespace {

// N-54: upper bound on the cells along one axis of a built grid.
constexpr double kMaxCellsPerAxis = 1e7;

Error bad_spec(std::string message) {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.app.bad_grid_spec", std::move(message));
}

const Column* role_column(const Dataset& ds, ColumnRole r) {
    auto it = ds.roles.find(r);
    if (it == ds.roles.end() || it->second.empty()) return nullptr;
    const std::size_t i = it->second.front();
    return i < ds.columns.size() ? &ds.columns[i] : nullptr;
}

bool range_of(const Column* c, double& lo, double& hi) {
    if (!c) return false;
    lo = std::numeric_limits<double>::infinity();
    hi = -lo;
    for (double v : c->values)
        if (std::isfinite(v)) {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    return lo <= hi;
}

}  // namespace

Result<Extent3> dataset_extent(const Dataset& ds) {
    Extent3 e;
    if (!range_of(role_column(ds, ColumnRole::X), e.min[0], e.max[0]) ||
        !range_of(role_column(ds, ColumnRole::Y), e.min[1], e.max[1]))
        return make_gw_error(ErrorCode::InvalidArgument, "gw.app.no_coordinates",
                             "the dataset has no X and Y coordinates with values");
    e.has_z = range_of(role_column(ds, ColumnRole::Z), e.min[2], e.max[2]);
    if (!e.has_z) e.min[2] = e.max[2] = 0.0;
    return e;
}

Result<GridDef> grid_from_extent(const Extent3& e, const GridSpec& s) {
    if (!(s.margin >= 0.0) || !std::isfinite(s.margin)) return bad_spec("the margin must be >= 0");
    for (std::size_t a = 0; a < 3; ++a)
        if (!std::isfinite(e.min[a]) || !std::isfinite(e.max[a]) || e.max[a] < e.min[a])
            return bad_spec("the extent is not valid");
    const std::size_t axes = s.three_d ? 3 : 2;
    GridDef g;
    std::int64_t* n[3] = {&g.nx, &g.ny, &g.nz};
    double* mn[3] = {&g.xmn, &g.ymn, &g.zmn};
    double* siz[3] = {&g.xsiz, &g.ysiz, &g.zsiz};
    for (std::size_t a = 0; a < axes; ++a) {
        const double lo = e.min[a] - s.margin, hi = e.max[a] + s.margin;
        const double width = hi - lo;
        if (s.mode == GridSpec::Mode::CellSize) {
            const double size = s.cell_size[a];
            if (!(size > 0.0) || !std::isfinite(size)) return bad_spec("cell sizes must be > 0");
            // Tolerate rounding: a width of exactly k cells gives k cells.
            const double cells = width / size;
            // N-54: range-check before the cast (UB for cells >= 2^63, and absurd sizes).
            if (!std::isfinite(cells) || cells > kMaxCellsPerAxis)
                return bad_spec("too many cells along an axis (more than 10 million); use a larger cell size");
            std::int64_t k = static_cast<std::int64_t>(std::ceil(cells - 1e-9 * std::max(1.0, cells)));
            k = std::max<std::int64_t>(1, k);
            *n[a] = k;
            *siz[a] = size;
            *mn[a] = 0.5 * (lo + hi) - 0.5 * static_cast<double>(k - 1) * size;
        } else {
            const std::int64_t k = s.counts[a];
            if (k < 1) return bad_spec("node counts must be >= 1");
            if (static_cast<double>(k) > kMaxCellsPerAxis)
                return bad_spec("too many cells along an axis (more than 10 million)");
            const double size = width > 0.0 ? width / static_cast<double>(k) : 1.0;
            *n[a] = k;
            *siz[a] = size;
            *mn[a] = width > 0.0 ? lo + 0.5 * size : lo - 0.5 * size * static_cast<double>(k - 1);
        }
    }
    if (!s.three_d) {
        g.nz = 1;
        g.zsiz = 1.0;
        g.zmn = e.has_z ? 0.5 * (e.min[2] + e.max[2]) : 0.0;
    }
    if (auto v = g.validate(); !v) return v.error();
    return g;
}

}  // namespace gw::app
