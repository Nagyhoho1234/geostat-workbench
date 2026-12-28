#pragma once
// =============================================================================
//  gw/estim/search.hpp — anisotropic neighbourhood search with octants
// =============================================================================
//  GSLIB search semantics (kt3d srchsupr), written from the method:
//    * the search ellipsoid has semi-axes radii = {major, minor, vertical}
//      oriented by the setrot angles sang1..3; a datum is a candidate when its
//      squared anisotropic distance |diag(1, rmaj/rmin, rmaj/rvert)·R·d|² is
//      <= rmaj² (radii >= 1e20 mean "unlimited");
//    * candidates are ordered by that distance; ties are broken by the data
//      index (deterministic; GSLIB's sortem order for exact ties is not
//      reproduced);
//    * with max_per_octant > 0 at most that many data are kept per octant
//      (GSLIB octants: 4 quadrants in x/y, split by the sign of dz, in the
//      unrotated frame), at most 8·max_per_octant in total;
//    * finally at most max_data are kept.
//  Candidates are gathered from a uniform bin grid ("super blocks") covering
//  the data; only bins overlapping the bounding box of the ellipsoid are read.
//  find() is const and thread-safe given one Scratch per thread.
//
//  TieOrder::GslibKt3d / GslibKb2d reproduce GSLIB's own ordering (kt3d's
//  super-block visiting order and unstable sortem, kb2d's insertion list, both
//  in single precision) so that oracle fixtures can be matched exactly where
//  data tie at the max_data boundary. They exist for parity checks; the native
//  order (DataIndex) is the default everywhere else.
// =============================================================================

#include "gw/engines/services.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace gw::estim {

inline constexpr double kUnlimitedRadius = 1e20;

enum class TieOrder : std::uint8_t {
    DataIndex,   // native: (distance, data index)
    GslibKt3d,   // kt3d srchsupr order; needs the super-block grid (kt3d's output grid)
    GslibKb2d,   // kb2d: isotropic radius radii[0], insertion order
};

namespace detail {
class GslibOrder;
}

struct Neighbor {
    std::size_t index = 0;   // into the coordinate arrays given to create()
    double sqdist = 0.0;     // squared anisotropic search distance
};

class NeighborSearch {
public:
    struct Scratch {
        std::vector<Neighbor> candidates;
    };

    NeighborSearch() = default;

    // x, y, z: data coordinates (same length; z may be all zero for 2D data).
    // The arrays are copied.
    [[nodiscard]] static Result<NeighborSearch> create(std::span<const double> x, std::span<const double> y,
                                                       std::span<const double> z, const engines::SearchParams&,
                                                       TieOrder order = TieOrder::DataIndex,
                                                       const GridDef* superblock_grid = nullptr);

    // Neighbours of (x0, y0, z0), sorted by distance (ties by index). Data
    // closer than exclude_tol in L1 norm to the target are skipped when
    // exclude_tol >= 0 (cross-validation). Returns the number found (out.size()).
    std::size_t find(double x0, double y0, double z0, std::vector<Neighbor>& out, Scratch& scratch,
                     double exclude_tol = -1.0) const;

    [[nodiscard]] std::size_t size() const noexcept { return x_.size(); }
    [[nodiscard]] bool unlimited() const noexcept { return unlimited_; }
    // Squared anisotropic search distance of a separation vector.
    [[nodiscard]] double sqdist(double dx, double dy, double dz) const noexcept;

private:
    void gather_all(double x0, double y0, double z0, Scratch&, double exclude_tol) const;
    void gather_bins(double x0, double y0, double z0, Scratch&, double exclude_tol) const;

    std::vector<double> x_, y_, z_;
    std::array<std::array<double, 3>, 3> m_{};   // rows scaled by rmaj / r_k
    double radsqd_ = 0.0;
    bool unlimited_ = true;
    int max_data_ = 0;
    int max_per_octant_ = 0;
    std::array<double, 3> half_extent_{};        // AABB of the ellipsoid
    // bins
    std::array<std::int64_t, 3> nb_{1, 1, 1};
    std::array<double, 3> bmin_{}, bsiz_{1.0, 1.0, 1.0};
    std::vector<std::uint32_t> bin_start_;       // CSR: nbins + 1
    std::vector<std::uint32_t> bin_items_;
    std::shared_ptr<const detail::GslibOrder> gslib_;
};

}  // namespace gw::estim
