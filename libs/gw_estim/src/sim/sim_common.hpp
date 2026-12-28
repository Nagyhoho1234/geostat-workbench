#pragma once
// Internals shared by native sgsim / sisim (WS11). Written from the method;
// see gw/estim/sim.hpp for the algorithm description.
#include "gw/estim/covariance.hpp"
#include "gw/estim/krige3d.hpp"
#include "gw/estim/search.hpp"
#include "gw/estim/sim.hpp"

#include <Eigen/Core>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace gw::estim::sim {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// ---- random numbers ----------------------------------------------------------------------
// xoshiro256** seeded through splitmix64. Fully specified (no std:: distributions),
// so streams are identical on every platform and compiler.
class Rng {
public:
    // Stream 'stream' of seed 'seed' (one stream per realization).
    Rng(std::uint64_t seed, std::uint64_t stream) noexcept;
    std::uint64_t next() noexcept;
    // Uniform in the open interval (0, 1).
    double uniform() noexcept;
    // Standard normal (inverse cdf of uniform()).
    double normal() noexcept;
    // Uniform integer in [0, n).
    std::uint64_t below(std::uint64_t n) noexcept;

private:
    std::uint64_t s_[4];
};

// ---- conditioning data ---------------------------------------------------------------------
struct Samples {
    std::vector<double> x, y, z, v, w;   // w: weights (1 when none)
    std::vector<std::size_t> rows;       // dataset rows
};
// Rows with finite x/y/(z)/value inside [tmin, tmax). weight_set: optional weights.
// Data without a Z column lie at z_default (the grid's first layer, so that 2D
// data and a 2D grid share one plane).
Result<Samples> extract_samples(const Dataset&, const std::string& variable, double tmin, double tmax,
                                const std::optional<std::string>& weight_set, double z_default);

// ---- grid geometry, data assignment, random path ---------------------------------------------
struct NodeGrid {
    GridDef def;
    std::int64_t nx = 1, ny = 1, nz = 1, n = 1;
    [[nodiscard]] double xc(std::int64_t ix) const noexcept { return def.xmn + static_cast<double>(ix) * def.xsiz; }
    [[nodiscard]] double yc(std::int64_t iy) const noexcept { return def.ymn + static_cast<double>(iy) * def.ysiz; }
    [[nodiscard]] double zc(std::int64_t iz) const noexcept { return def.zmn + static_cast<double>(iz) * def.zsiz; }
    void coords(std::int64_t node, std::int64_t& ix, std::int64_t& iy, std::int64_t& iz) const noexcept {
        ix = node % nx;
        iy = (node / nx) % ny;
        iz = node / (nx * ny);
    }
};
NodeGrid make_node_grid(const GridDef&);

struct Assignment {
    std::vector<std::int64_t> node_datum;   // per node: datum index or -1
    std::vector<std::size_t> free_data;     // data not placed on a node (outside the grid)
    std::size_t dropped = 0;                // data that lost a node to a closer datum
};
// assign = false: every datum stays free.
Assignment assign_data(const NodeGrid&, const Samples&, bool assign);

// Grid offsets inside the search ellipsoid, nearest first (search metric, then
// offset order), at most 'cap' of them, (0,0,0) excluded.
struct NodeTemplate {
    std::vector<std::array<std::int32_t, 3>> off;
    bool truncated = false;
};
Result<NodeTemplate> build_template(const NodeGrid&, const engines::SearchParams&, std::size_t cap);

// Visiting order classes for the multiple-grid search: nodes of level L first.
// Returns the nodes to simulate (those without an assigned datum) grouped by
// level, coarse first.
std::vector<std::vector<std::int64_t>> path_levels(const NodeGrid&, const Assignment&, int levels);
// A random path drawn from the level groups.
void draw_path(const std::vector<std::vector<std::int64_t>>& levels, Rng&, std::vector<std::int64_t>& path);

// ---- neighbourhood ------------------------------------------------------------------------------
struct Neigh {
    double x, y, z;
    std::int64_t data = -1;   // datum index, or -1 for a simulated node
    std::int64_t node = -1;   // node index (simulated node or node holding a datum)
    double d2 = 0.0;          // squared anisotropic search distance to the target node
};

class Neighbourhood {
public:
    struct Config {
        int max_data = 32;
        int max_nodes = 16;
        int min_data = 0;
    };
    Neighbourhood(const NodeGrid& g, const Samples& s, const Assignment& a, const NodeTemplate& t,
                  const NeighborSearch* free_search, std::vector<std::size_t> free_index, Config c)
        : g_(g), s_(s), a_(a), t_(t), search_(free_search), free_index_(std::move(free_index)), c_(c) {}

    // known[node] != 0: the node holds a datum or a simulated value.
    void gather(std::int64_t node, const std::vector<char>& known, std::vector<Neigh>& out,
                NeighborSearch::Scratch& scratch, std::vector<Neighbor>& tmp) const;

private:
    const NodeGrid& g_;
    const Samples& s_;
    const Assignment& a_;
    const NodeTemplate& t_;
    const NeighborSearch* search_;
    std::vector<std::size_t> free_index_;   // search index -> datum index
    Config c_;
};

// ---- kriging --------------------------------------------------------------------------------------
struct KrigeWork {
    Eigen::MatrixXd a;
    Eigen::VectorXd r, w;
};
// Solves the SK (ordinary = false) or OK system for the neighbours and the
// target (x0, y0, z0). Returns false when the system cannot be solved (the
// caller falls back). w (size n) receives the weights; variance the kriging
// variance (not clipped).
bool krige(const CovarianceModel& cov, const std::vector<Neigh>& nb, double x0, double y0, double z0,
           bool ordinary, KrigeWork& work, double& variance);

// ---- realization driver ------------------------------------------------------------------------------
// Runs body(r, worker) for r in [0, nreal) on min(threads, nreal) workers.
// Workers take whole realizations; body polls cancellation itself and returns
// an error to stop. progress(r_fraction) is reported from the calling thread.
using RealizationBody = std::function<Result<void>(std::int64_t r, std::size_t worker,
                                                   const std::function<void(double)>& progress)>;
Result<void> run_realizations(std::int64_t nreal, JobContext& ctx, std::string_view stage,
                              const RealizationBody& body);

}  // namespace gw::estim::sim
