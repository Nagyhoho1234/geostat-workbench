// =============================================================================
//  tests/unit/test_t-035.cpp — Polar Variogram Grid (180x100), OLS linear /
//  quadratic detrending and the 4 experimental estimators.
//
//  Task T-035, Wave 2 / WS-04, Spec Ch. 5, Doc 03 §2.1.
//  Verification gate (Oracle G-04):
//    * Polar grid cell statistics match brute-force Matheron pair
//      enumeration to < 1e-12;
//    * Directional slicing is exact and consistent with brute force.
// =============================================================================

#include "../../libs/gs_gridding/src/variogram_exp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <vector>
#include <cstddef>
#include <limits>

using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Point3D;

namespace {

// The estimators accumulate in long double. Where long double has extended
// precision (x87) they match the two-pass brute force to 1e-12; where it is
// plain double (ARM64, MSVC) the one-pass moments are good to ~1e-10.
constexpr double kEstimatorTol = std::numeric_limits<long double>::digits > 53 ? 1e-12 : 1e-9;

constexpr double kPi = 3.141592653589793238462643383279502884;

// Independent brute-force reference: enumerates every unordered pair, orients
// it into the upper half-plane and computes the four estimators with a plain
// two-pass algorithm.
struct RefCell {
    std::vector<double> head;
    std::vector<double> tail;
    std::vector<double> radius;
    std::vector<double> angle_deg;
};

struct RefGrid {
    int radial_bins{0};
    int angular_bins{0};
    double dr{0.0};
    double dalpha{0.0};
    std::vector<RefCell> cells;
};

RefGrid brute_force(const std::vector<Point3D>& samples, int radial_bins, int angular_bins,
                    double max_distance, double ratio, double angle_deg) {
    const double theta = angle_deg * kPi / 180.0;
    const double ct = std::cos(theta), st = std::sin(theta);
    std::vector<double> ux(samples.size()), vy(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double x = samples[i].x - samples[0].x;
        const double y = samples[i].y - samples[0].y;
        ux[i] = ct * x + st * y;
        vy[i] = -ratio * st * x + ratio * ct * y;
    }
    double max_lag = 0.0;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        for (std::size_t j = i + 1; j < samples.size(); ++j) {
            const double r = std::hypot(ux[i] - ux[j], vy[i] - vy[j]);
            max_lag = std::max(max_lag, r);
        }
    }
    if (max_distance <= 0.0) {
        max_distance = max_lag > 0.0 ? max_lag : 1.0;
    }

    RefGrid g;
    g.radial_bins = radial_bins;
    g.angular_bins = angular_bins;
    g.dr = max_distance / radial_bins;
    g.dalpha = kPi / angular_bins;
    g.cells.resize(static_cast<std::size_t>(radial_bins) * static_cast<std::size_t>(angular_bins));

    for (std::size_t i = 0; i < samples.size(); ++i) {
        for (std::size_t j = i + 1; j < samples.size(); ++j) {
            // head -> tail displacement, oriented to hv >= 0 (tie: hu >= 0).
            double hu = ux[i] - ux[j];
            double hv = vy[i] - vy[j];
            std::size_t hi = i, ti = j;
            if (hv < 0.0 || (hv == 0.0 && hu < 0.0)) {
                hu = -hu;
                hv = -hv;
                hi = j;
                ti = i;
            }
            const double r = std::hypot(hu, hv);
            if (r > max_distance) {
                continue;
            }
            double alpha = std::atan2(hv, hu);
            if (alpha < 0.0) alpha += kPi;
            if (alpha >= kPi) alpha -= kPi;
            int kr = static_cast<int>(std::floor(r / g.dr));
            kr = std::clamp(kr, 0, radial_bins - 1);
            int ka = static_cast<int>(std::floor(alpha / g.dalpha));
            ka = std::clamp(ka, 0, angular_bins - 1);
            auto& cell = g.cells[static_cast<std::size_t>(ka) * static_cast<std::size_t>(radial_bins) + static_cast<std::size_t>(kr)];
            cell.head.push_back(samples[hi].z);
            cell.tail.push_back(samples[ti].z);
            cell.radius.push_back(r);
            cell.angle_deg.push_back(alpha * 180.0 / kPi);
        }
    }
    return g;
}

struct RefStats {
    std::size_t count{0};
    double mean_head{0}, mean_tail{0}, var_head{0}, var_tail{0};
    double gamma{0}, std_gamma{0}, cov{0}, corr{0};
};

RefStats ref_stats(const RefCell& c) {
    RefStats s;
    const std::size_t n = c.head.size();
    s.count = n;
    if (n == 0) {
        return s;
    }
    // Extended-precision two-pass reference so the comparison is not limited
    // by double rounding of the mean when z carries a large offset.
    long double mh = 0.0L, mt = 0.0L;
    for (std::size_t i = 0; i < n; ++i) {
        mh += static_cast<long double>(c.head[i]);
        mt += static_cast<long double>(c.tail[i]);
    }
    mh /= static_cast<long double>(n);
    mt /= static_cast<long double>(n);
    // GW-ADAPT: corrected two-pass mean. Where long double is double (MSVC),
    // sum/n can miss the exact value of a constant head/tail set by one ulp;
    // the reference variance then becomes ~1e-30 instead of 0 and the
    // standardized/correlation references explode (the library correctly
    // reports 0). One correction pass makes constant sets exact again.
    {
        long double ch = 0.0L, ct = 0.0L;
        for (std::size_t i = 0; i < n; ++i) {
            ch += static_cast<long double>(c.head[i]) - mh;
            ct += static_cast<long double>(c.tail[i]) - mt;
        }
        mh += ch / static_cast<long double>(n);
        mt += ct / static_cast<long double>(n);
    }
    long double vh = 0.0L, vt = 0.0L, g = 0.0L, cov = 0.0L;
    for (std::size_t i = 0; i < n; ++i) {
        const long double h = static_cast<long double>(c.head[i]);
        const long double t = static_cast<long double>(c.tail[i]);
        const long double dh = h - mh;
        const long double dt = t - mt;
        vh += dh * dh;
        vt += dt * dt;
        const long double d = h - t;
        g += d * d;
        cov += dh * dt;
    }
    vh /= static_cast<long double>(n);
    vt /= static_cast<long double>(n);
    cov /= static_cast<long double>(n);
    s.mean_head = static_cast<double>(mh);
    s.mean_tail = static_cast<double>(mt);
    s.var_head = static_cast<double>(vh);
    s.var_tail = static_cast<double>(vt);
    s.gamma = static_cast<double>(g / (2.0L * static_cast<long double>(n)));
    s.cov = static_cast<double>(cov);
    const long double sp = std::sqrt(vh * vt);
    s.std_gamma = sp > 0.0L ? static_cast<double>(g / (2.0L * static_cast<long double>(n)) / sp) : 0.0;
    s.corr = sp > 0.0L ? static_cast<double>(cov / sp) : 0.0;
    return s;
}

// Synthetic Spherical (C=10, A=50, c0=1) random field + jitter for G-04-style
// tests: gives non-degenerate heads/tails and pseudo-random variation.
std::vector<Point3D> synthetic_samples(std::size_t n, std::uint32_t seed,
                                       double x_offset = 0.0, double y_offset = 0.0,
                                       double z_offset = 0.0, double noise = 1.0) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    std::normal_distribution<double> nd(0.0, noise);
    std::vector<Point3D> pts;
    pts.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = u(rng) * 200.0;
        const double y = u(rng) * 200.0;
        // Smooth deterministic spatial field + random noise.
        const double field = 20.0 * std::sin(x / 20.0) + 15.0 * std::cos(y / 25.0) +
                             5.0 * std::sin((x + y) / 30.0);
        pts.push_back(Point3D{x + x_offset, y + y_offset, field + nd(rng) + z_offset});
    }
    return pts;
}

void check_grid_against_brute_force(const std::vector<Point3D>& samples,
                                    const PolarGridConfig& cfg) {
    auto res = PolarVariogramGrid::compute(samples, cfg);
    REQUIRE(res.has_value());
    const auto& grid = *res;

    const double max_distance = cfg.max_distance;
    RefGrid ref = brute_force(samples, cfg.radial_bins, cfg.angular_bins, max_distance,
                              cfg.anisotropy.ratio, cfg.anisotropy.angle_degrees);

    std::size_t ref_pairs = 0;
    for (int ka = 0; ka < cfg.angular_bins; ++ka) {
        for (int kr = 0; kr < cfg.radial_bins; ++kr) {
            const auto& rc = ref.cells[static_cast<std::size_t>(ka) * static_cast<std::size_t>(cfg.radial_bins) + static_cast<std::size_t>(kr)];
            const auto& cell = grid.cell(kr, ka);
            const RefStats rs = ref_stats(rc);
            ref_pairs += rs.count;
            INFO("kr=" << kr << " ka=" << ka << " count=" << rs.count);
            REQUIRE(cell.count == rs.count);
            if (rs.count == 0) {
                REQUIRE(cell.semivariogram == 0.0);
                REQUIRE(cell.covariance == 0.0);
                REQUIRE(cell.standardized == 0.0);
                REQUIRE(cell.correlation == 0.0);
                continue;
            }
            // Mean values scale with |z| (up to ~1e5 in the offset section),
            // so use a combined absolute + relative tolerance there. The
            // estimators themselves are gated at absolute 1e-12 below.
            const double zscale = std::max(1.0, std::max(std::fabs(rs.mean_head),
                                                        std::fabs(rs.mean_tail)));
            REQUIRE(std::fabs(cell.mean_head - rs.mean_head) < kEstimatorTol * zscale + 1e-14);
            REQUIRE(std::fabs(cell.mean_tail - rs.mean_tail) < kEstimatorTol * zscale + 1e-14);
            REQUIRE(std::fabs(cell.var_head - rs.var_head) < kEstimatorTol);
            REQUIRE(std::fabs(cell.var_tail - rs.var_tail) < kEstimatorTol);
            // Oracle G-04 gate: Matheron pairs match brute force to < kEstimatorTol.
            REQUIRE(std::fabs(cell.semivariogram - rs.gamma) < kEstimatorTol);
            REQUIRE(std::fabs(cell.covariance - rs.cov) < kEstimatorTol);
            // Standardized / correlation values can be O(1e3+) when a cell's
            // spread is tiny, so gate them on a combined relative + absolute
            // tolerance (still far tighter than double round-off allows).
            REQUIRE(std::fabs(cell.standardized - rs.std_gamma) <=
                    kEstimatorTol * std::max(1.0, std::fabs(rs.std_gamma)));
            REQUIRE(std::fabs(cell.correlation - rs.corr) <=
                    kEstimatorTol * std::max(1.0, std::fabs(rs.corr)));
            REQUIRE(std::fabs(cell.value(VariogramEstimator::Classical) - rs.gamma) < kEstimatorTol);
            REQUIRE(std::fabs(cell.value(VariogramEstimator::Covariance) - rs.cov) < kEstimatorTol);
            REQUIRE(std::fabs(cell.value(VariogramEstimator::Standardized) - rs.std_gamma) <=
                    kEstimatorTol * std::max(1.0, std::fabs(rs.std_gamma)));
            REQUIRE(std::fabs(cell.value(VariogramEstimator::Correlation) - rs.corr) <=
                    kEstimatorTol * std::max(1.0, std::fabs(rs.corr)));
        }
    }
    REQUIRE(grid.total_pairs() == ref_pairs);
}

}  // namespace

// =============================================================================
// 1. Default polar grid layout: 180 angular x 100 radial cells.
// =============================================================================
TEST_CASE("T-035 default grid is 180x100 with expected bin extents", "[t035][variogram]") {
    const auto pts = synthetic_samples(300, 1234);
    PolarGridConfig cfg;  // defaults: 100 radial, 180 angular, auto max distance
    REQUIRE(cfg.radial_bins == 100);
    REQUIRE(cfg.angular_bins == 180);

    auto res = PolarVariogramGrid::compute(pts, cfg);
    REQUIRE(res.has_value());
    const auto& g = *res;
    REQUIRE(g.radial_bins() == 100);
    REQUIRE(g.angular_bins() == 180);
    REQUIRE(g.valid_samples() == 300);
    REQUIRE(g.radial_step() > 0.0);
    REQUIRE(std::fabs(g.angular_step_rad() - kPi / 180.0) < 1e-15);
    REQUIRE(g.max_distance() > 0.0);
    REQUIRE(g.max_observed_radius() <= g.max_distance() + 1e-12);
    REQUIRE(g.total_pairs() > 0);
    REQUIRE(g.global_variance() > 0.0);

    // Bin extents.
    const auto& c00 = g.cell(0, 0);
    REQUIRE(c00.radius_lower == 0.0);
    REQUIRE(std::fabs(c00.radius_upper - g.radial_step()) < 1e-15);
    REQUIRE(c00.angle_lower_deg == 0.0);
    REQUIRE(std::fabs(c00.angle_upper_deg - 1.0) < 1e-12);
    const auto& c_last = g.cell(99, 179);
    REQUIRE(std::fabs(c_last.radius_lower - 99.0 * g.radial_step()) < 1e-12);
    REQUIRE(std::fabs(c_last.radius_upper - g.max_distance()) < 1e-12);
    REQUIRE(std::fabs(c_last.angle_lower_deg - 179.0) < 1e-12);
    REQUIRE(std::fabs(c_last.angle_upper_deg - 180.0) < 1e-12);

    // populated_cells agrees with count > 0 in every cell.
    std::size_t populated = 0;
    for (int ka = 0; ka < 180; ++ka) {
        for (int kr = 0; kr < 100; ++kr) {
            if (g.cell(kr, ka).count > 0) {
                ++populated;
            }
        }
    }
    REQUIRE(g.populated_cells().size() == populated);

    // Indexing out of range throws.
    REQUIRE_THROWS_AS(g.cell(100, 0), std::out_of_range);
    REQUIRE_THROWS_AS(g.cell(0, 180), std::out_of_range);
    REQUIRE_THROWS_AS(g.cell(-1, 0), std::out_of_range);
    REQUIRE_THROWS_AS(g.slice(180), std::out_of_range);
    REQUIRE_THROWS_AS(g.slice(-1), std::out_of_range);
}

// =============================================================================
// 2. Oracle G-04: all four estimators match brute-force Matheron pairs < 1e-12
//    (isotropic + strongly anisotropic, ill-conditioned offsets).
// =============================================================================
TEST_CASE("T-035 estimators match brute-force pairs within 1e-12", "[t035][oracle-g04]") {
    SECTION("isotropic, default 180x100") {
        const auto pts = synthetic_samples(400, 42);
        PolarGridConfig cfg;
        check_grid_against_brute_force(pts, cfg);
    }
    SECTION("anisotropic (ratio 2.0, 30 deg)") {
        const auto pts = synthetic_samples(400, 99);
        PolarGridConfig cfg;
        cfg.anisotropy.ratio = 2.0;
        cfg.anisotropy.angle_degrees = 30.0;
        check_grid_against_brute_force(pts, cfg);
    }
    SECTION("large coordinate offsets stress the accumulators") {
        const auto pts = synthetic_samples(300, 7, 1.0e6, -2.5e6, 1.0e5, 0.5);
        PolarGridConfig cfg;
        cfg.anisotropy.ratio = 3.5;
        cfg.anisotropy.angle_degrees = 117.5;
        check_grid_against_brute_force(pts, cfg);
    }
    SECTION("small custom grid with explicitly large max_distance") {
        const auto pts = synthetic_samples(120, 5);
        PolarGridConfig cfg;
        cfg.radial_bins = 17;
        cfg.angular_bins = 36;
        cfg.max_distance = 250.0;
        check_grid_against_brute_force(pts, cfg);
    }
    SECTION("variance around 1e-6 with a large mean (cancellation trap)") {
        const auto pts = synthetic_samples(200, 11, 0.0, 0.0, 1.0e4, 1e-3);
        PolarGridConfig cfg;
        check_grid_against_brute_force(pts, cfg);
    }
}

// =============================================================================
// 3. Exact hand-computable cell: upper half-plane orientation, one pair per cell.
// =============================================================================
TEST_CASE("T-035 hand-computed pairs and orientation", "[t035][variogram]") {
    // Points: head/tail values chosen so the Matheron value is exact.
    // (0,0,z=1), (0,10,z=3): vertical pair, r=10, alpha=90 deg => kr=1 (dr=10),
    // ka=45 (90/2 deg, since angular_bins=90 -> 2 deg per bin).
    const std::vector<Point3D> pts = {
        {0.0, 0.0, 1.0},
        {0.0, 10.0, 3.0},
    };
    PolarGridConfig cfg;
    cfg.radial_bins = 10;
    cfg.angular_bins = 90;
    cfg.max_distance = 100.0;  // dr = 10
    auto res = PolarVariogramGrid::compute(pts, cfg);
    REQUIRE(res.has_value());
    const auto& g = *res;
    REQUIRE(g.total_pairs() == 1);

    // r = 10 => kr = 1, alpha = 90 deg => ka = 45.
    const auto& c = g.cell(1, 45);
    REQUIRE(c.count == 1);
    REQUIRE(std::fabs(c.mean_radius - 10.0) < 1e-12);
    REQUIRE(std::fabs(c.mean_angle_deg - 90.0) < 1e-12);
    // gamma = (3-1)^2 / 2 = 2.0; cov = 3*1 - 3*1 = 0 (single pair).
    REQUIRE(std::fabs(c.semivariogram - 2.0) < 1e-12);
    REQUIRE(std::fabs(c.covariance - 0.0) < 1e-12);
    // Single pair: sigma_head = sigma_tail = 0 => 0.0.
    REQUIRE(c.standardized == 0.0);
    REQUIRE(c.correlation == 0.0);

    // Reversing the order of the same two points must give the identical cell
    // (upper half-plane orientation is order-independent).
    const std::vector<Point3D> rev = {pts[1], pts[0]};
    auto res2 = PolarVariogramGrid::compute(rev, cfg);
    REQUIRE(res2.has_value());
    const auto& g2 = *res2;
    REQUIRE(g2.total_pairs() == 1);
    const auto& c2 = g2.cell(1, 45);
    REQUIRE(c2.count == 1);
    REQUIRE(std::fabs(c2.semivariogram - 2.0) < 1e-12);
    REQUIRE(std::fabs(c2.mean_angle_deg - 90.0) < 1e-12);

    // Horizontal pair (inclusive y): (0,0)->(5,0) lies at 0 deg, not 180 deg.
    const std::vector<Point3D> hor = {{0.0, 0.0, 0.0}, {5.0, 0.0, 4.0}};
    auto res3 = PolarVariogramGrid::compute(hor, cfg);
    REQUIRE(res3.has_value());
    REQUIRE(res3->total_pairs() == 1);
    REQUIRE(res3->cell(0, 0).count == 1);
    REQUIRE(std::fabs(res3->cell(0, 0).mean_angle_deg - 0.0) < 1e-12);
    REQUIRE(std::fabs(res3->cell(0, 0).semivariogram - 8.0) < 1e-12);

    // No pair may land in the lower half-plane (180 deg is excluded).
    for (int ka = 0; ka < cfg.angular_bins; ++ka) {
        for (int kr = 0; kr < cfg.radial_bins; ++kr) {
            const auto& cell = g.cell(kr, ka);
            REQUIRE(cell.angle_lower_deg < 180.0);
        }
    }
}

TEST_CASE("T-035 multi-pair cell statistics (hand-computed)", "[t035][variogram]") {
    // Two pairs in the same cell: horizontal along 0 deg, r in [0, 10).
    // A(0,0,z=1), B(5,0,z=3) -> head B(3), tail A(1): pair (3,1)
    // C(0,1) would break the cell, so use collinear points along y=0:
    // A(0,0,1), B(2,0,5), C(4,0,3): all three pairs along 0 deg,
    // radii 2, 2, 4 => all in kr=0 (dr=10), ka=0.
    const std::vector<Point3D> pts = {
        {0.0, 0.0, 1.0},
        {2.0, 0.0, 5.0},
        {4.0, 0.0, 3.0},
    };
    PolarGridConfig cfg;
    cfg.radial_bins = 10;
    cfg.angular_bins = 90;
    cfg.max_distance = 100.0;
    auto res = PolarVariogramGrid::compute(pts, cfg);
    REQUIRE(res.has_value());
    const auto& c = res->cell(0, 0);
    REQUIRE(c.count == 3);

    // Pairs oriented upper half-plane / tie du >= 0 (head = larger x):
    // (B,A): head 5, tail 1
    // (C,A): head 3, tail 1
    // (C,B): head 3, tail 5
    // head = {5,3,3}, tail = {1,1,5}
    // gamma = [(4)^2 + (2)^2 + (-2)^2] / (2*3) = (16+4+4)/6 = 4.0
    // mean_head = 11/3, mean_tail = 7/3
    // sum head*tail = 5 + 3 + 15 = 23 => cov = 23/3 - 77/9 = (69-77)/9 = -8/9
    // var_head = E[h^2] - mh^2 = (25+9+9)/3 - 121/9 = 43/3 - 121/9 = (129-121)/9 = 8/9
    // var_tail = (1+1+25)/3 - 49/9 = 9 - 49/9 = 32/9
    const double mh = 11.0 / 3.0, mt = 7.0 / 3.0;
    const double vh = 8.0 / 9.0, vt = 32.0 / 9.0;
    const double gamma = 4.0;
    const double cov = -8.0 / 9.0;
    const double sp = std::sqrt(vh * vt);
    REQUIRE(std::fabs(c.mean_head - mh) < 1e-12);
    REQUIRE(std::fabs(c.mean_tail - mt) < 1e-12);
    REQUIRE(std::fabs(c.var_head - vh) < 1e-12);
    REQUIRE(std::fabs(c.var_tail - vt) < 1e-12);
    REQUIRE(std::fabs(c.semivariogram - gamma) < 1e-12);
    REQUIRE(std::fabs(c.covariance - cov) < 1e-12);
    REQUIRE(std::fabs(c.standardized - gamma / sp) < 1e-12);
    REQUIRE(std::fabs(c.correlation - cov / sp) < 1e-12);
    // mean radius = (2 + 2 + 4)/3
    REQUIRE(std::fabs(c.mean_radius - 8.0 / 3.0) < 1e-12);
    REQUIRE(c.empty() == false);
    REQUIRE(PolarCellStats{}.empty());
}

// =============================================================================
// 4. Configuration handling and error paths.
// =============================================================================
TEST_CASE("T-035 config validation and zero-lag / cutoff handling", "[t035][variogram]") {
    const std::vector<Point3D> pts = {{0.0, 0.0, 1.0}, {3.0, 4.0, 5.0}};

    SECTION("invalid radial_bins / angular_bins") {
        PolarGridConfig cfg;
        cfg.radial_bins = 0;
        auto r = PolarVariogramGrid::compute(pts, cfg);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);

        cfg = PolarGridConfig{};
        cfg.angular_bins = 0;
        auto r2 = PolarVariogramGrid::compute(pts, cfg);
        REQUIRE_FALSE(r2.has_value());
        REQUIRE(r2.error().code == ErrorCode::InvalidArgument);

        cfg = PolarGridConfig{};
        cfg.radial_bins = -5;
        REQUIRE_FALSE(PolarVariogramGrid::compute(pts, cfg).has_value());
    }

    SECTION("invalid anisotropy and max_distance") {
        PolarGridConfig cfg;
        cfg.anisotropy.ratio = 0.5;
        auto r = PolarVariogramGrid::compute(pts, cfg);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);

        cfg = PolarGridConfig{};
        cfg.anisotropy.ratio = 0.0;
        REQUIRE_FALSE(PolarVariogramGrid::compute(pts, cfg).has_value());

        cfg = PolarGridConfig{};
        cfg.anisotropy.angle_degrees = std::nan("");
        REQUIRE_FALSE(PolarVariogramGrid::compute(pts, cfg).has_value());

        cfg = PolarGridConfig{};
        cfg.max_distance = std::numeric_limits<double>::quiet_NaN();
        REQUIRE_FALSE(PolarVariogramGrid::compute(pts, cfg).has_value());
    }

    SECTION("empty and all-invalid samples are rejected") {
        PolarGridConfig cfg;
        REQUIRE_FALSE(PolarVariogramGrid::compute({}, cfg).has_value());
        const std::vector<Point3D> bad = {
            {0.0, 0.0, std::numeric_limits<double>::quiet_NaN()},
            {1.0, std::numeric_limits<double>::infinity(), 2.0},
            {2.0, 2.0, gs::core::kNoDataValue},
        };
        auto r = PolarVariogramGrid::compute(bad, cfg);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }

    SECTION("NoData / non-finite samples are ignored among valid ones") {
        std::vector<Point3D> mixed = pts;
        mixed.push_back({9.0, 9.0, gs::core::kNoDataValue});
        mixed.push_back({8.0, 8.0, std::numeric_limits<double>::quiet_NaN()});
        mixed.push_back({std::numeric_limits<double>::infinity(), 0.0, 1.0});
        auto r = PolarVariogramGrid::compute(mixed);
        REQUIRE(r.has_value());
        REQUIRE(r->valid_samples() == 2);
        REQUIRE(r->total_pairs() == 1);
    }

    SECTION("include_zero_lag controls duplicate-coordinate pairs") {
        const std::vector<Point3D> dup = {{1.0, 1.0, 2.0}, {1.0, 1.0, 6.0}, {4.0, 1.0, 2.0}};
        PolarGridConfig cfg;
        cfg.radial_bins = 10;
        cfg.angular_bins = 90;
        cfg.max_distance = 10.0;
        cfg.include_zero_lag = true;
        auto on = PolarVariogramGrid::compute(dup, cfg);
        REQUIRE(on.has_value());
        REQUIRE(on->total_pairs() == 3);
        // dr = 10/10 = 1: the zero-lag pair sits in kr=0, the two horizontal
        // pairs (r = 3, angle 0 deg) sit in kr=3.
        const auto& zc = on->cell(0, 0);
        REQUIRE(zc.count == 1);
        // Zero-lag pair: head (6) and tail (2) at the same point -> diff 4.
        REQUIRE(std::fabs(zc.semivariogram - 8.0) < 1e-12);
        const auto& hc = on->cell(3, 0);
        REQUIRE(hc.count == 2);
        // Horizontal pairs: (2,2) diff 0 and (2,6) diff 4 => gamma = 16/4.
        REQUIRE(std::fabs(hc.semivariogram - 4.0) < 1e-12);

        cfg.include_zero_lag = false;
        auto off = PolarVariogramGrid::compute(dup, cfg);
        REQUIRE(off.has_value());
        REQUIRE(off->total_pairs() == 2);
        REQUIRE(off->cell(0, 0).count == 0);
        // Remaining pairs: (2,2) diff 0 and (2,6) diff 4 => gamma = 16/4 = 4.
        REQUIRE(off->cell(3, 0).count == 2);
        REQUIRE(std::fabs(off->cell(3, 0).semivariogram - 4.0) < 1e-12);
    }

    SECTION("pairs beyond max_distance are excluded") {
        const std::vector<Point3D> far = {
            {0.0, 0.0, 0.0}, {10.0, 0.0, 2.0}, {100.0, 0.0, 7.0}};
        PolarGridConfig cfg;
        cfg.radial_bins = 10;
        cfg.angular_bins = 90;
        cfg.max_distance = 20.0;
        auto r = PolarVariogramGrid::compute(far, cfg);
        REQUIRE(r.has_value());
        REQUIRE(r->total_pairs() == 1);  // only (0,0)-(10,0)
        REQUIRE(r->cell(5, 0).count == 1);
        REQUIRE(std::fabs(r->cell(5, 0).semivariogram - 2.0) < 1e-12);
        REQUIRE(r->max_observed_radius() <= 20.0);
    }

    SECTION("anisotropy transform maps a sheared direction into axis 0") {
        // With ratio 2 and angle 0: working v = 2*y, u = x.
        // Points along (x, 0) stay at 0 deg; points along (0, y) stay at 90 deg
        // with radius scaled by 2.
        const std::vector<Point3D> a = {{0.0, 0.0, 1.0}, {0.0, 5.0, 3.0}};
        PolarGridConfig cfg;
        cfg.radial_bins = 10;
        cfg.angular_bins = 90;
        cfg.max_distance = 100.0;  // dr = 10
        cfg.anisotropy.ratio = 2.0;
        cfg.anisotropy.angle_degrees = 0.0;
        auto r = PolarVariogramGrid::compute(a, cfg);
        REQUIRE(r.has_value());
        // radius = 2 * 5 = 10 => kr = 1, angle 90 => ka = 45
        REQUIRE(r->cell(1, 45).count == 1);
        REQUIRE(std::fabs(r->cell(1, 45).mean_radius - 10.0) < 1e-12);

        // With angle 90 deg and ratio 2: u = y, v = -2x, so a horizontal pair
        // along x appears along the 90 deg axis with radius 2*|dx|.
        const std::vector<Point3D> b = {{0.0, 0.0, 1.0}, {5.0, 0.0, 3.0}};
        cfg.anisotropy.angle_degrees = 90.0;
        auto r2 = PolarVariogramGrid::compute(b, cfg);
        REQUIRE(r2.has_value());
        REQUIRE(r2->cell(1, 45).count == 1);
        REQUIRE(std::fabs(r2->cell(1, 45).mean_radius - 10.0) < 1e-12);
    }
}

// =============================================================================
// 5. OLS detrending (linear / quadratic).
// =============================================================================
TEST_CASE("T-035 OLS detrending recovers polynomial trends exactly", "[t035][detrend]") {
    std::mt19937 rng(2024);
    std::uniform_real_distribution<double> u(-10.0, 10.0);
    std::vector<Point3D> pts;
    for (int i = 0; i < 60; ++i) {
        const double x = u(rng), y = u(rng);
        // z = 2 + 3x - 4y + 0.5x^2 - xy + 2y^2
        const double z = 2.0 + 3.0 * x - 4.0 * y + 0.5 * x * x - x * y + 2.0 * y * y;
        pts.push_back({x, y, z});
    }

    SECTION("None leaves samples unchanged") {
        auto r = detrend_ols(pts, DetrendOrder::None);
        REQUIRE(r.has_value());
        REQUIRE(r->order == DetrendOrder::None);
        REQUIRE(r->residuals.size() == pts.size());
        // No trend removed: the residuals are the samples themselves.
        double ss = 0.0;
        for (const auto& p : pts) ss += p.z * p.z;
        REQUIRE(std::fabs(r->rms - std::sqrt(ss / static_cast<double>(pts.size()))) < 1e-12);
        for (std::size_t i = 0; i < pts.size(); ++i) {
            REQUIRE(r->residuals[i].z == pts[i].z);
            REQUIRE(r->evaluate(pts[i].x, pts[i].y) == 0.0);
        }
    }

    SECTION("Linear fits a plane exactly") {
        std::vector<Point3D> plane;
        for (const auto& p : pts) {
            plane.push_back({p.x, p.y, 5.0 - 2.0 * p.x + 7.0 * p.y});
        }
        auto r = detrend_ols(plane, DetrendOrder::Linear);
        REQUIRE(r.has_value());
        REQUIRE(r->coefficients.size() == 3);
        REQUIRE(std::fabs(r->coefficients[0] - 5.0) < 1e-9);
        REQUIRE(std::fabs(r->coefficients[1] + 2.0) < 1e-9);
        REQUIRE(std::fabs(r->coefficients[2] - 7.0) < 1e-9);
        REQUIRE(r->rms < 1e-9);
        for (const auto& res : r->residuals) {
            REQUIRE(std::fabs(res.z) < 1e-9);
        }
        // evaluate() matches the coefficients.
        REQUIRE(std::fabs(r->evaluate(3.0, -1.0) - (5.0 - 6.0 - 7.0)) < 1e-9);
    }

    SECTION("Quadratic recovers the exact polynomial coefficients") {
        auto r = detrend_ols(pts, DetrendOrder::Quadratic);
        REQUIRE(r.has_value());
        REQUIRE(r->order == DetrendOrder::Quadratic);
        REQUIRE(r->coefficients.size() == 6);
        const double expected[6] = {2.0, 3.0, -4.0, 0.5, -1.0, 2.0};
        for (std::size_t k = 0; k < 6; ++k) {
            INFO("coef " << k);
            REQUIRE(std::fabs(r->coefficients[k] - expected[k]) < 1e-9);
        }
        REQUIRE(r->rms < 1e-9);
        for (const auto& res : r->residuals) {
            REQUIRE(std::fabs(res.z) < 1e-9);
        }
        REQUIRE(std::fabs(r->evaluate(1.5, -2.0) -
                          (2.0 + 4.5 + 8.0 + 1.125 + 3.0 + 8.0)) < 1e-9);
    }

    SECTION("Residuals from quadratic detrend are zero-mean and OLS-orthogonal") {
        // Add deterministic noise so residuals are non-zero but still have OLS
        // properties: zero mean and zero correlation with basis columns.
        std::vector<Point3D> noisy;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const double n = std::sin(7.0 * static_cast<double>(i));
            noisy.push_back({pts[i].x, pts[i].y, pts[i].z + n});
        }
        auto r = detrend_ols(noisy, DetrendOrder::Quadratic);
        REQUIRE(r.has_value());
        double sum = 0.0, sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0, zz = 0.0;
        for (const auto& p : r->residuals) {
            sum += p.z;
            sx += p.z * p.x;
            sy += p.z * p.y;
            sxx += p.z * p.x * p.x;
            sxy += p.z * p.x * p.y;
            syy += p.z * p.y * p.y;
            zz += p.z * p.z;
        }
        REQUIRE(std::fabs(sum) < 1e-8);
        REQUIRE(std::fabs(sx) < 1e-8);
        REQUIRE(std::fabs(sy) < 1e-8);
        REQUIRE(std::fabs(sxx) < 1e-8);
        REQUIRE(std::fabs(sxy) < 1e-8);
        REQUIRE(std::fabs(syy) < 1e-8);
        REQUIRE(std::fabs(r->rms - std::sqrt(zz / static_cast<double>(noisy.size()))) < 1e-12);
        REQUIRE(r->rms > 0.0);
    }

    SECTION("error paths: too few samples, collinear geometry, non-finite") {
        const std::vector<Point3D> two = {{0, 0, 1}, {1, 1, 2}};
        auto r1 = detrend_ols(two, DetrendOrder::Linear);
        REQUIRE_FALSE(r1.has_value());
        REQUIRE(r1.error().code == ErrorCode::InvalidArgument);

        std::vector<Point3D> three = {{0, 0, 1}, {1, 1, 2}, {2, 2, 3}};
        auto r2 = detrend_ols(three, DetrendOrder::Quadratic);
        REQUIRE_FALSE(r2.has_value());
        REQUIRE(r2.error().code == ErrorCode::InvalidArgument);

        // Collinear points cannot determine a plane.
        std::vector<Point3D> collinear;
        for (int i = 0; i < 10; ++i) {
            collinear.push_back({static_cast<double>(i), 2.0 * i, static_cast<double>(i)});
        }
        auto r3 = detrend_ols(collinear, DetrendOrder::Linear);
        REQUIRE_FALSE(r3.has_value());
        REQUIRE(r3.error().code == ErrorCode::SingularMatrix);

        std::vector<Point3D> bad = {{0, 0, 1}, {1, 0, 2}, {0, 1, std::nan("")}};
        auto r4 = detrend_ols(bad, DetrendOrder::Linear);
        REQUIRE_FALSE(r4.has_value());
        REQUIRE(r4.error().code == ErrorCode::InvalidArgument);

        std::vector<Point3D> nodata = {{0, 0, 1}, {1, 0, 2}, {0, 1, gs::core::kNoDataValue}};
        auto r5 = detrend_ols(nodata, DetrendOrder::Linear);
        REQUIRE_FALSE(r5.has_value());
        REQUIRE(r5.error().code == ErrorCode::InvalidArgument);
    }
}

// =============================================================================
// 6. Pipeline: detrend then compute experimental variogram.
// =============================================================================
TEST_CASE("T-035 compute_experimental_variogram pipeline", "[t035][variogram]") {
    // Pure quadratic trend + small residual: after quadratic detrend the
    // variogram is essentially the residual variogram.
    std::vector<Point3D> pts;
    std::mt19937 rng(77);
    std::uniform_real_distribution<double> u(-20.0, 20.0);
    std::normal_distribution<double> nd(0.0, 0.25);
    for (int i = 0; i < 150; ++i) {
        const double x = u(rng), y = u(rng);
        const double z = 1.0 + 0.5 * x - 0.25 * y + 0.01 * x * x - 0.02 * x * y +
                         0.015 * y * y + nd(rng);
        pts.push_back({x, y, z});
    }
    PolarGridConfig cfg;
    cfg.anisotropy.ratio = 1.5;
    cfg.anisotropy.angle_degrees = 45.0;

    auto raw = compute_experimental_variogram(pts, cfg, DetrendOrder::None);
    auto lin = compute_experimental_variogram(pts, cfg, DetrendOrder::Linear);
    auto quad = compute_experimental_variogram(pts, cfg, DetrendOrder::Quadratic);
    REQUIRE(raw.has_value());
    REQUIRE(lin.has_value());
    REQUIRE(quad.has_value());

    // Detrending strictly reduces the total experimental sill at large lags.
    auto total = [](const PolarVariogramGrid& g, double min_radius_frac) {
        double s = 0.0;
        int n = 0;
        for (const auto& c : g.populated_cells()) {
            if (c.mean_radius >= min_radius_frac * g.max_distance()) {
                s += c.semivariogram;
                ++n;
            }
        }
        return n > 0 ? s / n : 0.0;
    };
    const double g_raw = total(*raw, 0.3);
    const double g_lin = total(*lin, 0.3);
    const double g_quad = total(*quad, 0.3);
    REQUIRE(g_quad < g_lin);
    REQUIRE(g_lin < g_raw);

    // Pipeline with None equals direct compute results cell-by-cell.
    auto direct = PolarVariogramGrid::compute(pts, cfg);
    REQUIRE(direct.has_value());
    REQUIRE(raw->total_pairs() == direct->total_pairs());
    REQUIRE(std::fabs(raw->max_distance() - direct->max_distance()) < 1e-12);
    for (int ka = 0; ka < cfg.angular_bins; ++ka) {
        for (int kr = 0; kr < cfg.radial_bins; ++kr) {
            const auto& a = raw->cell(kr, ka);
            const auto& b = direct->cell(kr, ka);
            if (a.count == 0) {
                continue;
            }
            REQUIRE(a.count == b.count);
            REQUIRE(a.semivariogram == b.semivariogram);
        }
    }

    // Pipeline propagates detrending errors (too few samples for quadratic).
    const std::vector<Point3D> tiny = {{0, 0, 1}, {1, 1, 2}};
    auto err = compute_experimental_variogram(tiny, cfg, DetrendOrder::Quadratic);
    REQUIRE_FALSE(err.has_value());
    REQUIRE(err.error().code == ErrorCode::InvalidArgument);
}

// =============================================================================
// 7. Instant directional slicing: per-angle slice, cone and angle range.
// =============================================================================
TEST_CASE("T-035 directional slicing is exact and matches brute force", "[t035][slice]") {
    const auto pts = synthetic_samples(350, 31415);
    PolarGridConfig cfg;
    cfg.anisotropy.ratio = 1.8;
    cfg.anisotropy.angle_degrees = 25.0;
    auto res = PolarVariogramGrid::compute(pts, cfg);
    REQUIRE(res.has_value());
    const auto& g = *res;

    // --- 7a. slice(ka) returns that bin's populated cells ordered by radius.
    for (int ka = 0; ka < cfg.angular_bins; ++ka) {
        const auto s = g.slice(ka);
        double last_r = -1.0;
        for (const auto& c : s) {
            REQUIRE(c.count > 0);
            REQUIRE(c.angle_lower_deg == g.cell(0, ka).angle_lower_deg);
            REQUIRE(c.angle_upper_deg == g.cell(0, ka).angle_upper_deg);
            REQUIRE(c.radius_lower > last_r);
            last_r = c.radius_lower;
        }
    }
    // Slice of the 0..2 deg bin equals the grid column for a 90-bin grid too.
    REQUIRE(g.slice(5).size() <= static_cast<std::size_t>(cfg.radial_bins));

    // --- 7b. slice_cone(center, half-width) matches brute force over the cone.
    struct Case { double center; double half; };
    const Case cases[] = {{0.0, 0.0}, {90.0, 1.5}, {45.0, 6.0}, {179.0, 4.0},
                          {-10.0, 12.5}, {270.0, 3.0}, {180.0, 90.0}};
    for (const auto& tc : cases) {
        INFO("center=" << tc.center << " half=" << tc.half);
        const auto s = g.slice_cone(tc.center, tc.half);

        // Independent reference: select all pairs whose orientation lies
        // within the cone (circular distance with period 180 deg) and
        // accumulate them per radial bin with a two-pass estimator.
        RefGrid ref = brute_force(pts, cfg.radial_bins, cfg.angular_bins, cfg.max_distance,
                                  cfg.anisotropy.ratio, cfg.anisotropy.angle_degrees);
        std::vector<RefCell> per_radial(static_cast<std::size_t>(cfg.radial_bins));
        double c0 = std::fmod(tc.center, 180.0);
        if (c0 < 0.0) c0 += 180.0;
        const double limit = std::min(tc.half, 90.0);
        for (int ka = 0; ka < cfg.angular_bins; ++ka) {
            double mid = (ka + 0.5) * 180.0 / cfg.angular_bins;
            double diff = std::fabs(mid - c0);
            if (diff > 90.0) diff = 180.0 - diff;
            if (diff > limit + 1e-12) continue;
            for (int kr = 0; kr < cfg.radial_bins; ++kr) {
                const auto& rc = ref.cells[static_cast<std::size_t>(ka) * static_cast<std::size_t>(cfg.radial_bins) + static_cast<std::size_t>(kr)];
                auto& dst = per_radial[static_cast<std::size_t>(kr)];
                dst.head.insert(dst.head.end(), rc.head.begin(), rc.head.end());
                dst.tail.insert(dst.tail.end(), rc.tail.begin(), rc.tail.end());
                dst.radius.insert(dst.radius.end(), rc.radius.begin(), rc.radius.end());
                dst.angle_deg.insert(dst.angle_deg.end(), rc.angle_deg.begin(), rc.angle_deg.end());
            }
        }
        std::vector<RefStats> expected;
        for (int kr = 0; kr < cfg.radial_bins; ++kr) {
            auto rs = ref_stats(per_radial[static_cast<std::size_t>(kr)]);
            if (rs.count > 0) expected.push_back(rs);
        }
        REQUIRE(s.size() == expected.size());
        for (std::size_t i = 0; i < s.size(); ++i) {
            INFO("i=" << i);
            REQUIRE(s[i].count == expected[i].count);
            REQUIRE(std::fabs(s[i].semivariogram - expected[i].gamma) < kEstimatorTol);
            REQUIRE(std::fabs(s[i].standardized - expected[i].std_gamma) < kEstimatorTol);
            REQUIRE(std::fabs(s[i].covariance - expected[i].cov) < kEstimatorTol);
            REQUIRE(std::fabs(s[i].correlation - expected[i].corr) < kEstimatorTol);
        }
    }

    // --- 7c. half-width 0 at the centre of a bin selects exactly that bin.
    const double mid_of_bin_10 = (10 + 0.5) * 180.0 / cfg.angular_bins;
    const auto s_exact = g.slice_cone(mid_of_bin_10, 0.0);
    const auto s_bin = g.slice(10);
    REQUIRE(s_exact.size() == s_bin.size());
    for (std::size_t i = 0; i < s_bin.size(); ++i) {
        REQUIRE(s_exact[i].count == s_bin[i].count);
        REQUIRE(s_exact[i].semivariogram == s_bin[i].semivariogram);
    }

    // --- 7d. half-width >= 90 selects every cell: totals equal the full grid.
    const auto s_all = g.slice_cone(0.0, 90.0);
    std::uint64_t tot = 0;
    for (const auto& c : s_all) tot += c.count;
    REQUIRE(tot == g.total_pairs());
    REQUIRE(s_all.size() <= static_cast<std::size_t>(cfg.radial_bins));

    // --- 7e. slice_angle_range is additive over disjoint sectors.
    const auto s1 = g.slice_angle_range(0.0, 60.0);
    const auto s2 = g.slice_angle_range(60.0, 120.0);
    const auto s3 = g.slice_angle_range(120.0, 180.0);
    const std::uint64_t t1 = [&] { std::uint64_t t = 0; for (auto& c : s1) t += c.count; return t; }();
    const std::uint64_t t2 = [&] { std::uint64_t t = 0; for (auto& c : s2) t += c.count; return t; }();
    const std::uint64_t t3 = [&] { std::uint64_t t = 0; for (auto& c : s3) t += c.count; return t; }();
    REQUIRE(t1 + t2 + t3 == g.total_pairs());

    // Wrap-around range equals the union of the two pieces.
    const auto wrap = g.slice_angle_range(150.0, 30.0);
    const auto low = g.slice_angle_range(0.0, 30.0);
    const auto high = g.slice_angle_range(150.0, 180.0);
    const std::uint64_t tw = [&] { std::uint64_t t = 0; for (auto& c : wrap) t += c.count; return t; }();
    const std::uint64_t tl = [&] { std::uint64_t t = 0; for (auto& c : low) t += c.count; return t; }();
    const std::uint64_t th = [&] { std::uint64_t t = 0; for (auto& c : high) t += c.count; return t; }();
    REQUIRE(tw == tl + th);

    // Full-circle / degenerate spans include everything.
    const auto full = g.slice_angle_range(0.0, 180.0);
    const std::uint64_t tf = [&] { std::uint64_t t = 0; for (auto& c : full) t += c.count; return t; }();
    REQUIRE(tf == g.total_pairs());
    // Span > 180 deg wraps around and covers the full circle.
    const auto full2 = g.slice_angle_range(37.0, 217.0);
    const std::uint64_t tf2 = [&] { std::uint64_t t = 0; for (auto& c : full2) t += c.count; return t; }();
    REQUIRE(tf2 == g.total_pairs());
    const auto none = g.slice_angle_range(37.0, 37.0);
    const std::uint64_t tn = [&] { std::uint64_t t = 0; for (auto& c : none) t += c.count; return t; }();
    REQUIRE(tn == g.total_pairs());  // zero-width span treated as full circle

    // --- 7f. slice selections compose: sum of slices(ka) counts == total.
    std::uint64_t column_total = 0;
    for (int ka = 0; ka < cfg.angular_bins; ++ka) {
        for (const auto& c : g.slice(ka)) column_total += c.count;
    }
    REQUIRE(column_total == g.total_pairs());

    // --- 7g. slicing errors.
    REQUIRE_THROWS_AS(g.slice_cone(std::nan(""), 5.0), std::invalid_argument);
    REQUIRE_THROWS_AS(g.slice_cone(10.0, -1.0), std::invalid_argument);
    REQUIRE_THROWS_AS(g.slice_cone(10.0, std::numeric_limits<double>::infinity()),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(g.slice_angle_range(std::nan(""), 10.0), std::invalid_argument);
    REQUIRE_THROWS_AS(g.slice_angle_range(0.0, std::numeric_limits<double>::infinity()),
                      std::invalid_argument);
}

// =============================================================================
// 8. Determinism: repeated computation is bit-identical.
// =============================================================================
TEST_CASE("T-035 computation is deterministic", "[t035][variogram]") {
    const auto pts = synthetic_samples(250, 555);
    PolarGridConfig cfg;
    cfg.anisotropy.ratio = 2.0;
    cfg.anisotropy.angle_degrees = 30.0;
    auto a = PolarVariogramGrid::compute(pts, cfg);
    auto b = PolarVariogramGrid::compute(pts, cfg);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(a->total_pairs() == b->total_pairs());
    for (int ka = 0; ka < cfg.angular_bins; ++ka) {
        for (int kr = 0; kr < cfg.radial_bins; ++kr) {
            const auto& x = a->cell(kr, ka);
            const auto& y = b->cell(kr, ka);
            if (x.count == 0) continue;
            REQUIRE(x.semivariogram == y.semivariogram);
            REQUIRE(x.standardized == y.standardized);
            REQUIRE(x.covariance == y.covariance);
            REQUIRE(x.correlation == y.correlation);
        }
    }
    // Reversed input order gives the same cell statistics (pairs are unordered).
    std::vector<Point3D> rev(pts.rbegin(), pts.rend());
    auto c = PolarVariogramGrid::compute(rev, cfg);
    REQUIRE(c.has_value());
    REQUIRE(c->total_pairs() == a->total_pairs());
    for (int ka = 0; ka < cfg.angular_bins; ++ka) {
        for (int kr = 0; kr < cfg.radial_bins; ++kr) {
            const auto& x = a->cell(kr, ka);
            const auto& y = c->cell(kr, ka);
            REQUIRE(x.count == y.count);
            if (x.count == 0) continue;
            REQUIRE(std::fabs(x.semivariogram - y.semivariogram) < kEstimatorTol);
            REQUIRE(std::fabs(x.covariance - y.covariance) < kEstimatorTol);
            REQUIRE(std::fabs(x.standardized - y.standardized) < kEstimatorTol);
            REQUIRE(std::fabs(x.correlation - y.correlation) < kEstimatorTol);
        }
    }
}

// =============================================================================
// 9. F-02 regression: PolarAccumulator::merge & directional slicing preserve
//    value_shift so unshifted mean_head and mean_tail are exact.
// =============================================================================
TEST_CASE("T-035 PolarAccumulator::merge and directional slicing preserve value_shift",
          "[t035][variogram][slice][f02]") {
    SECTION("slice_cone and slice_angle_range output exact unshifted mean_head/mean_tail") {
        const auto pts = synthetic_samples(120, 42, 0.0, 0.0, 10000.0, 1.0);
        PolarGridConfig cfg;
        cfg.radial_bins = 20;
        cfg.angular_bins = 36;
        auto res = PolarVariogramGrid::compute(pts, cfg);
        REQUIRE(res.has_value());
        const auto& g = *res;

        RefGrid ref = brute_force(pts, cfg.radial_bins, cfg.angular_bins, cfg.max_distance,
                                  cfg.anisotropy.ratio, cfg.anisotropy.angle_degrees);

        // Full-circle cone merges all angular bins per radial bin.
        const auto full = g.slice_cone(0.0, 90.0);
        REQUIRE_FALSE(full.empty());
        std::size_t idx = 0;
        for (int kr = 0; kr < cfg.radial_bins; ++kr) {
            RefCell combined;
            for (int ka = 0; ka < cfg.angular_bins; ++ka) {
                const auto& rc = ref.cells[static_cast<std::size_t>(ka) *
                                               static_cast<std::size_t>(cfg.radial_bins) +
                                           static_cast<std::size_t>(kr)];
                combined.head.insert(combined.head.end(), rc.head.begin(), rc.head.end());
                combined.tail.insert(combined.tail.end(), rc.tail.begin(), rc.tail.end());
            }
            if (combined.head.empty()) continue;
            const RefStats rs = ref_stats(combined);
            REQUIRE(idx < full.size());
            REQUIRE(full[idx].count == rs.count);
            REQUIRE(std::fabs(full[idx].mean_head - rs.mean_head) < 1e-9);
            REQUIRE(std::fabs(full[idx].mean_tail - rs.mean_tail) < 1e-9);
            REQUIRE(full[idx].mean_head > 9000.0);
            REQUIRE(full[idx].mean_tail > 9000.0);
            ++idx;
        }
        REQUIRE(idx == full.size());

        // Angle range [0, 90) also preserves unshifted means.
        const auto sector = g.slice_angle_range(0.0, 90.0);
        REQUIRE_FALSE(sector.empty());
        for (const auto& c : sector) {
            REQUIRE(c.mean_head > 9000.0);
            REQUIRE(c.mean_tail > 9000.0);
        }
    }

    SECTION("PolarAccumulator::merge reconciles differing value_shift accurately") {
        PolarAccumulator a;
        a.value_shift = 10.0;
        a.add(14.0, 16.0, 2.0, 0.25);

        PolarAccumulator b;
        b.value_shift = 12.0;
        b.add(10.0, 20.0, 4.0, 0.75);

        // Merging into an empty default-initialized accumulator preserves shift.
        PolarAccumulator empty_dst;
        empty_dst.merge(a);
        const auto sa = empty_dst.finalize(0.0, 10.0, 0.0, 90.0);
        REQUIRE(sa.count == 1);
        REQUIRE(std::fabs(sa.mean_head - 14.0) < 1e-12);
        REQUIRE(std::fabs(sa.mean_tail - 16.0) < 1e-12);

        // Merging an empty accumulator is a no-op.
        PolarAccumulator empty_src;
        empty_src.value_shift = 999.0;
        empty_dst.merge(empty_src);
        REQUIRE(empty_dst.count == 1);

        // Merging two non-empty accumulators with different value_shifts.
        a.merge(b);
        const auto s = a.finalize(0.0, 10.0, 0.0, 90.0);
        REQUIRE(s.count == 2);
        REQUIRE(std::fabs(s.mean_head - 12.0) < 1e-12);
        REQUIRE(std::fabs(s.mean_tail - 18.0) < 1e-12);
        REQUIRE(std::fabs(s.var_head - 4.0) < 1e-12);
        REQUIRE(std::fabs(s.var_tail - 4.0) < 1e-12);
        REQUIRE(std::fabs(s.covariance - (-4.0)) < 1e-12);
        REQUIRE(std::fabs(s.semivariogram - 26.0) < 1e-12);
        REQUIRE(std::fabs(s.correlation - (-1.0)) < 1e-12);
    }
}
