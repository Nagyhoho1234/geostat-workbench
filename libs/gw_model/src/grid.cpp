// gw/model/grid.hpp — GridDef/Grid helpers and the memory-mapped GridStack (WS6).
#include "gw/model/grid.hpp"

#include "file_io.hpp"
#include "json_codec.hpp"
#include "persistence_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace gw {

Result<void> GridDef::validate() const {
    if (nx <= 0 || ny <= 0 || nz <= 0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "grid sizes must be > 0");
    if (nx > kMaxCells / ny || nx * ny > kMaxCells / nz)   // N-21
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "grid has too many cells");
    for (double v : {xmn, ymn, zmn, xsiz, ysiz, zsiz})
        if (!std::isfinite(v))
            return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "grid origin/size not finite");
    if (xsiz <= 0 || ysiz <= 0 || zsiz <= 0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "cell sizes must be > 0");
    if (azimuth != 0.0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.rotated", "rotated grids are not supported in v1");
    return {};
}

namespace {
// V-F1 (wave 4): GridGeometry derives its step as (max - min) / (n - 1) and
// its nodes as min + c * step. Choose max so that this step is bit-identical
// to siz, so node c is exactly mn + c * siz (the coordinate native.krige3d,
// Surfer and Gridding Studio use); a datum on a node is then at zero lag.
// mn + (n - 1) * siz is not always such a value: search a few ulps around it.
double exact_max(double mn, double siz, std::int64_t n) {
    const double start = mn + static_cast<double>(n - 1) * siz;
    if (n <= 1) return start;
    const double cells = static_cast<double>(n - 1);
    auto ok = [&](double m) { return (m - mn) / cells == siz; };
    if (ok(start)) return start;
    double up = start, down = start;
    for (int k = 0; k < 64; ++k) {
        up = std::nextafter(up, std::numeric_limits<double>::infinity());
        if (ok(up)) return up;
        down = std::nextafter(down, -std::numeric_limits<double>::infinity());
        if (ok(down)) return down;
    }
    return start;
}
}  // namespace

Result<gs::core::GridGeometry> GridDef::to_gs2d() const {
    if (!is2d())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.not_2d", "grid has nz > 1");
    gs::core::GridGeometry g;
    g.cols = static_cast<std::uint64_t>(nx);
    g.rows = static_cast<std::uint64_t>(ny);
    g.xmin = xmn;
    g.xmax = exact_max(xmn, xsiz, nx);
    g.ymin = ymn;
    g.ymax = exact_max(ymn, ysiz, ny);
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

GridDef GridDef::from_gs2d(const gs::core::GridGeometry& g, double single_xsiz, double single_ysiz, double zmn) {
    GridDef d = from_gs2d(g);
    if (g.cols <= 1 && single_xsiz > 0.0) d.xsiz = single_xsiz;
    if (g.rows <= 1 && single_ysiz > 0.0) d.ysiz = single_ysiz;
    d.zmn = zmn;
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

std::string_view Grid::band_note(std::string_view n) const noexcept {
    const auto it = band_notes.find(n);
    return it == band_notes.end() ? std::string_view{} : std::string_view{it->second};
}

// ---- GridStack: float32 realization stack in a memory-mapped .gwgrid file -------------------
// The object is a handle (definition, count, path). Every access maps only the
// realization it needs and unmaps it again, so no file handle stays open: on
// Windows an open mapping would block the atomic rename/delete done by saves.
namespace {

namespace pd = persistence::detail;

struct StackLayout {
    GridDef def;
    std::int64_t nreal = 0;
    std::uint64_t data_offset = 0;
};

Result<StackLayout> read_stack_layout(const std::filesystem::path& storage) {
    auto h = pd::read_sidecar_header(storage, persistence::kGwgridMagic, pd::kGwgridAlign);
    if (!h) return h.error();
    StackLayout s;
    try {
        if (h->header.value("dtype", std::string{}) != "f32le")
            return pd::corrupt(storage, "not a float32 realization stack");
        s.def = codec::decode_griddef(codec::at(h->header, "grid"));
        const auto& n = codec::at(h->header, "nreal");
        if (!n.is_number_integer() || n.get<std::int64_t>() < 0) return pd::corrupt(storage, "bad nreal");
        s.nreal = n.get<std::int64_t>();
    } catch (const std::exception& e) {
        return pd::corrupt(storage, e.what());
    }
    // N-21: cells * nreal * 4 must not wrap (decode_griddef bounds the cells).
    if (s.nreal > 0 && static_cast<std::uint64_t>(s.def.cell_count()) > UINT64_MAX / 4u / static_cast<std::uint64_t>(s.nreal))
        return pd::corrupt(storage, "realization stack too large");
    const auto need = static_cast<std::uint64_t>(s.def.cell_count()) * static_cast<std::uint64_t>(s.nreal) * 4u;
    if (h->file_size < h->data_offset || h->file_size - h->data_offset != need)
        return pd::corrupt(storage, "data size does not match the header");
    s.data_offset = h->data_offset;
    return s;
}

Error bad_realization(std::int64_t i, std::int64_t n) {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.realization_out_of_range",
                         "realization " + std::to_string(i) + " outside [0, " + std::to_string(n) + ")");
}

}  // namespace

Result<GridStack> GridStack::create(const GridDef& def, std::int64_t nreal, const std::filesystem::path& storage) {
    if (auto v = def.validate(); !v) return v.error();
    if (nreal < 1)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "a realization stack needs nreal >= 1");
    if (static_cast<std::uint64_t>(def.cell_count()) > UINT64_MAX / 4u / static_cast<std::uint64_t>(nreal))   // N-21
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid", "realization stack too large");
    std::error_code ec;
    if (storage.has_parent_path()) std::filesystem::create_directories(storage.parent_path(), ec);
    const std::string prefix = pd::make_sidecar_prefix(persistence::kGwgridMagic, pd::stack_header(def, nreal),
                                                       pd::kGwgridAlign);
    {
        std::ofstream out(storage, std::ios::binary | std::ios::trunc);
        if (!out) return pd::io_error(storage, "cannot create realization stack");
        out.write(prefix.data(), static_cast<std::streamsize>(prefix.size()));
        if (!out) return pd::io_error(storage, "write failed");
    }
    const auto cells = static_cast<std::uint64_t>(def.cell_count());
    const std::uint64_t data = cells * static_cast<std::uint64_t>(nreal) * 4u;
    std::filesystem::resize_file(storage, prefix.size() + data, ec);
    if (ec) return pd::io_error(storage, "cannot size realization stack: " + ec.message());
    // NaN = no data until a realization is written.
    const std::uint64_t chunk = std::uint64_t{16} << 20;   // bytes, multiple of 4
    for (std::uint64_t off = 0; off < data; off += chunk) {
        const std::uint64_t len = std::min(chunk, data - off);
        auto m = pd::MappedRegion::map(storage, prefix.size() + off, len, true);
        if (!m) return m.error();
        float* f = reinterpret_cast<float*>(m->data());
        std::fill(f, f + len / 4, std::numeric_limits<float>::quiet_NaN());
    }
    GridStack s;
    s.def_ = def;
    s.nreal_ = nreal;
    s.storage_ = storage;
    return s;
}

Result<GridStack> GridStack::open(const std::filesystem::path& storage) {
    auto l = read_stack_layout(storage);
    if (!l) return l.error();
    GridStack s;
    s.def_ = l->def;
    s.nreal_ = l->nreal;
    s.storage_ = storage;
    return s;
}

Result<std::vector<float>> GridStack::read(std::int64_t ireal) const {
    if (ireal < 0 || ireal >= nreal_) return bad_realization(ireal, nreal_);
    auto l = read_stack_layout(storage_);
    if (!l) return l.error();
    if (!(l->def == def_) || l->nreal != nreal_)
        return pd::corrupt(storage_, "file no longer matches the stack definition");
    const auto cells = static_cast<std::uint64_t>(def_.cell_count());
    auto m = pd::MappedRegion::map(storage_, l->data_offset + static_cast<std::uint64_t>(ireal) * cells * 4u,
                                   cells * 4u, false);
    if (!m) return m.error();
    std::vector<float> out(static_cast<std::size_t>(cells));
    if (cells) std::memcpy(out.data(), m->data(), static_cast<std::size_t>(cells) * 4u);
    return out;
}

Result<void> GridStack::write(std::int64_t ireal, std::span<const float> values) {
    if (ireal < 0 || ireal >= nreal_) return bad_realization(ireal, nreal_);
    const auto cells = static_cast<std::uint64_t>(def_.cell_count());
    if (values.size() != cells)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.grid.invalid",
                             "realization has " + std::to_string(values.size()) + " values, expected " +
                                 std::to_string(cells));
    auto l = read_stack_layout(storage_);
    if (!l) return l.error();
    if (!(l->def == def_) || l->nreal != nreal_)
        return pd::corrupt(storage_, "file no longer matches the stack definition");
    auto m = pd::MappedRegion::map(storage_, l->data_offset + static_cast<std::uint64_t>(ireal) * cells * 4u,
                                   cells * 4u, true);
    if (!m) return m.error();
    if (cells) std::memcpy(m->data(), values.data(), static_cast<std::size_t>(cells) * 4u);
    return {};
}

Result<Grid> GridStack::summary(JobContext& job) const {
    const auto cells = static_cast<std::size_t>(def_.cell_count());
    std::vector<double> mean(cells, 0.0), m2(cells, 0.0);
    std::vector<std::int64_t> count(cells, 0);
    for (std::int64_t r = 0; r < nreal_; ++r) {
        if (job.is_cancelled()) return cancelled_error("summary");
        auto v = read(r);
        if (!v) return v.error();
        for (std::size_t i = 0; i < cells; ++i) {
            const double x = static_cast<double>((*v)[i]);
            if (std::isnan(x)) continue;
            const auto n = ++count[i];
            const double d = x - mean[i];
            mean[i] += d / static_cast<double>(n);
            m2[i] += d * (x - mean[i]);
        }
        job.report_progress(static_cast<double>(r + 1) / static_cast<double>(nreal_), "summary");
    }
    Grid g;
    g.def = def_;
    g.band_names = {"mean", "variance"};
    std::vector<double> var(cells);
    for (std::size_t i = 0; i < cells; ++i) {
        if (count[i] == 0) {
            mean[i] = std::numeric_limits<double>::quiet_NaN();
            var[i] = std::numeric_limits<double>::quiet_NaN();
        } else {
            var[i] = m2[i] / static_cast<double>(count[i]);   // population variance (GSLIB postsim)
        }
    }
    g.bands = {std::move(mean), std::move(var)};
    return g;
}

}  // namespace gw
