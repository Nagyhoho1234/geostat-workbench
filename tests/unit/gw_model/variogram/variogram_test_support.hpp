#pragma once
// Shared helpers of the WS5 variogram tests: random models, lags, tolerances.
#include "gw/model/convention/convert.hpp"
#include "gw/model/variogram.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <numbers>
#include <random>
#include <vector>

namespace gw::test {

inline constexpr std::uint32_t kSeed = 20261228u;

[[nodiscard]] inline bool rel_close(double a, double b, double rel = 1e-12, double abs_tol = 1e-300) {
    if (a == b) return true;
    return std::abs(a - b) <= std::max(rel * std::max(std::abs(a), std::abs(b)), abs_tol);
}

// Difference of two angles modulo 'period', in [0, period/2].
[[nodiscard]] inline double angle_diff(double a, double b, double period = 360.0) {
    double d = std::fmod(std::abs(a - b), period);
    return std::min(d, period - d);
}

struct Rng {
    std::mt19937_64 gen;
    explicit Rng(std::uint64_t seed = kSeed) : gen(seed) {}
    double uniform(double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(gen); }
    int integer(int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(gen); }
    bool coin(double p = 0.5) { return uniform(0.0, 1.0) < p; }
    template <class T>
    T pick(const std::vector<T>& v) {
        return v[static_cast<std::size_t>(integer(0, static_cast<int>(v.size()) - 1))];
    }
};

inline const std::vector<StructureType> kAllTypes = {
    StructureType::Spherical, StructureType::Exponential,       StructureType::Gaussian,
    StructureType::Linear,    StructureType::Power,             StructureType::Logarithmic,
    StructureType::Quadratic, StructureType::RationalQuadratic, StructureType::Wave,
    StructureType::Cubic,     StructureType::Pentaspherical,    StructureType::HoleEffectCos};

// Random anisotropy; 'flat' gives dip = plunge = 0 and anis2 = 1.
inline Anisotropy3 random_aniso(Rng& r, bool flat = false, bool isotropic = false) {
    Anisotropy3 a;
    if (isotropic) {
        a.azimuth = r.uniform(0.0, 360.0);
        return a;
    }
    a.azimuth = r.uniform(0.0, 360.0);
    a.anis1 = r.coin(0.1) ? 1.0 : r.uniform(0.1, r.coin(0.15) ? 3.0 : 1.0);
    if (!flat) {
        a.dip = r.coin(0.2) ? 0.0 : r.uniform(-89.0, 89.0);
        a.plunge = r.coin(0.2) ? 0.0 : r.uniform(-180.0, 180.0);
        a.anis2 = r.uniform(0.05, 1.5);
    }
    return a;
}

inline Structure random_structure(Rng& r, StructureType t, bool flat = false) {
    Structure s;
    s.type = t;
    s.sill = r.uniform(0.01, 5.0);
    s.length = r.uniform(0.5, 200.0);
    s.power = r.uniform(0.05, 1.95);
    s.aniso = random_aniso(r, flat);
    return s;
}

inline VariogramModel random_model(Rng& r, const std::vector<StructureType>& types, int max_structures = 4,
                                   bool flat = false, bool with_error_nugget = false) {
    VariogramModel m;
    m.nugget_micro = r.coin(0.3) ? 0.0 : r.uniform(0.0, 2.0);
    if (with_error_nugget && r.coin(0.5)) m.nugget_error = r.uniform(0.0, 1.0);
    const int n = r.integer(1, max_structures);
    for (int i = 0; i < n; ++i) m.structures.push_back(random_structure(r, r.pick(types), flat));
    return m;
}

// A random direction with a length chosen so every structure's reduced
// distance is >= 0.1 (keeps 1 - exp(-h²)-type cancellation out of the
// relative tolerance) and at most a few lengths.
inline std::array<double, 3> random_lag(Rng& r, const VariogramModel& m, bool horizontal = false) {
    double big = 1e-3;
    for (const auto& s : m.structures)
        big = std::max(big, s.length * std::max({1.0, s.aniso.anis1, s.aniso.anis2}));
    double x, y, z, n;
    do {
        x = r.uniform(-1.0, 1.0);
        y = r.uniform(-1.0, 1.0);
        z = horizontal ? 0.0 : r.uniform(-1.0, 1.0);
        n = std::sqrt(x * x + y * y + z * z);
    } while (n < 0.1 || n > 1.0);
    const double len = r.uniform(0.1, 3.0) * big;
    return {x / n * len, y / n * len, z / n * len};
}

// Lags along a few special directions: the structure axes and the coordinate axes.
inline std::vector<std::array<double, 3>> axis_lags(double len, bool horizontal = false) {
    std::vector<std::array<double, 3>> v = {{len, 0, 0}, {0, len, 0}, {-len, len, 0}, {len, len, 0}};
    if (!horizontal) {
        v.push_back({0, 0, len});
        v.push_back({len, 0, len});
        v.push_back({0, -len, len});
    }
    return v;
}

}  // namespace gw::test
