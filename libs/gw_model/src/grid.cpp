// gw/model/grid.hpp — GridDef/Grid helpers; GridStack storage is stubbed (WS6).
#include "gw/model/grid.hpp"

#include <cmath>

namespace gw {

Result<void> GridDef::validate() const {
    if (nx <= 0 || ny <= 0 || nz <= 0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "grid sizes must be > 0");
    for (double v : {xmn, ymn, zmn, xsiz, ysiz, zsiz})
        if (!std::isfinite(v))
            return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "grid origin/size not finite");
    if (xsiz <= 0 || ysiz <= 0 || zsiz <= 0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "cell sizes must be > 0");
    if (azimuth != 0.0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.rotated", "rotated grids are not supported in v1");
    return {};
}

Result<gs::core::GridGeometry> GridDef::to_gs2d() const {
    if (!is2d())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.not_2d", "grid has nz > 1");
    gs::core::GridGeometry g;
    g.cols = static_cast<std::uint64_t>(nx);
    g.rows = static_cast<std::uint64_t>(ny);
    g.xmin = xmn;
    g.xmax = xmn + static_cast<double>(nx - 1) * xsiz;
    g.ymin = ymn;
    g.ymax = ymn + static_cast<double>(ny - 1) * ysiz;
    return g;
}

GridDef GridDef::from_gs2d(const gs::core::GridGeometry& g) {
    GridDef d;
    d.nx = static_cast<std::int64_t>(g.cols);
    d.ny = static_cast<std::int64_t>(g.rows);
    d.xmn = g.xmin;
    d.ymn = g.ymin;
    // A single column/row has no spacing in GridGeometry; keep 1.
    d.xsiz = g.cols > 1 ? g.dx() : 1.0;
    d.ysiz = g.rows > 1 ? g.dy() : 1.0;
    return d;
}

Result<void> Grid::validate() const {
    if (auto r = def.validate(); !r) return r;
    if (band_names.size() != bands.size())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "band names and bands differ in count");
    for (const auto& b : bands)
        if (static_cast<std::int64_t>(b.size()) != def.cell_count())
            return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "band size != cell count");
    return {};
}

const std::vector<double>* Grid::band(std::string_view n) const noexcept {
    for (std::size_t i = 0; i < band_names.size() && i < bands.size(); ++i)
        if (band_names[i] == n) return &bands[i];
    return nullptr;
}

Result<GridStack> GridStack::create(const GridDef&, std::int64_t, const std::filesystem::path&) {
    return not_implemented("GridStack::create");
}
Result<GridStack> GridStack::open(const std::filesystem::path&) {
    return not_implemented("GridStack::open");
}
Result<std::vector<float>> GridStack::read(std::int64_t) const {
    return not_implemented("GridStack::read");
}
Result<void> GridStack::write(std::int64_t, std::span<const float>) {
    return not_implemented("GridStack::write");
}
Result<Grid> GridStack::summary(JobContext&) const {
    return not_implemented("GridStack::summary");
}

}  // namespace gw
