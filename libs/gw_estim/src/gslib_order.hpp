#pragma once
// GSLIB-compatible neighbour ordering (kt3d super-block search + sortem, kb2d
// insertion search), used when Krige3DOptions::tie_order asks for it. Native
// results differ from GSLIB only in which datum is kept among data at exactly
// the same search distance at the max_data boundary; these modes reproduce
// GSLIB's choice for oracle parity. Internal to gw_estim.
#include "gw/estim/search.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace gw::estim::detail {

class GslibOrder {
public:
    // kt3d: super-block grid of srchsupr/setsupr built from 'grid'.
    static std::unique_ptr<GslibOrder> kt3d(std::span<const double> x, std::span<const double> y,
                                            std::span<const double> z, const engines::SearchParams& p,
                                            const GridDef& grid);
    // kb2d: isotropic radius radii[0], data visited in index order.
    static std::unique_ptr<GslibOrder> kb2d(std::span<const double> x, std::span<const double> y,
                                            const engines::SearchParams& p);

    // Selection for a target; candidates (any order) must contain every datum
    // within the search radius. Writes the selected data (sorted as GSLIB
    // would) into out. exclude_tol >= 0: data within that L1 distance are
    // dropped after the octant selection (kt3d cross-validation).
    void select(double x0, double y0, double z0, std::vector<Neighbor>& candidates, std::vector<Neighbor>& out,
                double exclude_tol) const;

private:
    void select_kt3d(float x0, float y0, float z0, std::vector<Neighbor>& cand, std::vector<Neighbor>& out,
                     double exclude_tol) const;
    void select_kb2d(float x0, float y0, std::vector<Neighbor>& cand, std::vector<Neighbor>& out) const;

    bool kb2d_ = false;
    std::vector<float> xf_, yf_, zf_;
    int max_data_ = 1, noct_ = 0;
    float radius_ = 0.0f, radsqd_ = 0.0f;
    std::array<std::array<double, 3>, 3> rot_{};   // setrot of the search ellipsoid (single-precision trig)
    // super blocks
    std::int64_t nxsup_ = 1, nysup_ = 1, nzsup_ = 1;
    float xmnsup_ = 0, ymnsup_ = 0, zmnsup_ = 0, xsizsup_ = 1, ysizsup_ = 1, zsizsup_ = 1;
    std::vector<std::int64_t> bx_, by_, bz_;         // super block of each datum (1-based)
    std::vector<std::uint64_t> seq_;                 // srchsupr visiting order key of each datum
    std::vector<std::uint8_t> offset_ok_;            // picksup: offsets to search
};

}  // namespace gw::estim::detail
