// GSLIB ↔ unified converters (docs/plan.md §3.2, §3.4.1, §3.5 rows 1, 2, 4).
#include "variogram_detail.hpp"
#include "variogram_test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <numbers>

using namespace gw;
using namespace gw::convention;
using gw::test::angle_diff;
using gw::test::rel_close;
using gw::test::Rng;

namespace {

constexpr double kPi = std::numbers::pi;

// Independent GSLIB evaluator with cova3/setrot semantics in double precision:
// rotation matrix with the anisotropy factors folded in, gamma = cmax - cov,
// following the method (the power model contributes cc·h^aa; see the vmodel
// parity test for GSLIB's power quirk).
double gslib_gamma(const GslibModel& g, double dx, double dy, double dz) {
    if (dx == 0 && dy == 0 && dz == 0) return 0.0;
    double gam = g.c0;
    for (const auto& s : g.structures) {
        const double deg = kPi / 180.0;
        const double alpha = (s.ang1 >= 0 && s.ang1 < 270 ? 90.0 - s.ang1 : 450.0 - s.ang1) * deg;
        const double beta = -s.ang2 * deg, theta = s.ang3 * deg;
        const double sa = std::sin(alpha), ca = std::cos(alpha), sb = std::sin(beta), cb = std::cos(beta);
        const double st = std::sin(theta), ct = std::cos(theta);
        const double f1 = s.aa_hmax / s.aa_hmin, f2 = s.aa_hmax / s.aa_vert;
        const double r[3][3] = {{cb * ca, cb * sa, -sb},
                                {f1 * (-ct * sa + st * sb * ca), f1 * (ct * ca + st * sb * sa), f1 * (st * cb)},
                                {f2 * (st * sa + ct * sb * ca), f2 * (-st * ca + ct * sb * sa), f2 * (ct * cb)}};
        double hsqd = 0;
        for (const auto& row : r) {
            const double c = row[0] * dx + row[1] * dy + row[2] * dz;
            hsqd += c * c;
        }
        const double h = std::sqrt(hsqd), hr = h / s.aa_hmax;
        switch (s.it) {
            case 1: gam += hr < 1 ? s.cc * hr * (1.5 - 0.5 * hr * hr) : s.cc; break;
            case 2: gam += s.cc * (1 - std::exp(-3 * hr)); break;
            case 3: gam += s.cc * (1 - std::exp(-3 * hr * hr)); break;
            case 4: gam += s.cc * std::pow(h, s.aa_hmax); break;
            case 5: gam += s.cc * (1 - std::cos(hr * kPi)); break;
            default: return NAN;
        }
    }
    return gam;
}

// kb2d's cova2 semantics (2D, angle CW from north, anis = a_min/a_max).
double kb2d_gamma(const GslibModel& g, double dx, double dy) {
    if (dx == 0 && dy == 0) return 0.0;
    double gam = g.c0;
    for (const auto& s : g.structures) {
        const double az = (90.0 - s.ang1) * kPi / 180.0;
        const double dx1 = dx * std::cos(az) + dy * std::sin(az);
        const double dy1 = (-dx * std::sin(az) + dy * std::cos(az)) / (s.aa_hmin / s.aa_hmax);
        const double h = std::sqrt(dx1 * dx1 + dy1 * dy1), hr = h / s.aa_hmax;
        switch (s.it) {
            case 1: gam += hr < 1 ? s.cc * hr * (1.5 - 0.5 * hr * hr) : s.cc; break;
            case 2: gam += s.cc * (1 - std::exp(-3 * hr)); break;
            case 3: gam += s.cc * (1 - std::exp(-3 * hr * hr)); break;
            default: gam += s.cc * std::pow(h, s.aa_hmax); break;
        }
    }
    return gam;
}

GslibModel random_gslib(Rng& r, bool is_2d) {
    GslibModel g;
    g.c0 = r.coin(0.3) ? 0.0 : r.uniform(0.0, 2.0);
    const int n = r.integer(1, 4);
    for (int i = 0; i < n; ++i) {
        GslibStructure s;
        s.it = r.integer(1, is_2d ? 4 : 5);
        s.cc = r.uniform(0.01, 5.0);
        s.aa_hmax = s.it == 4 ? r.uniform(0.05, 1.95) : r.uniform(1.0, 300.0);
        s.aa_hmin = s.aa_hmax * (r.coin(0.1) ? 1.0 : r.uniform(0.1, 1.5));
        s.aa_vert = is_2d ? s.aa_hmax : s.aa_hmax * r.uniform(0.05, 1.5);
        s.ang1 = r.uniform(0.0, 360.0);
        if (!is_2d) {
            s.ang2 = r.coin(0.2) ? 0.0 : r.uniform(-89.0, 89.0);
            s.ang3 = r.coin(0.2) ? 0.0 : r.uniform(-180.0, 180.0);
        }
        g.structures.push_back(s);
    }
    return g;
}

std::array<double, 3> random_gslib_lag(Rng& r, const GslibModel& g, bool horizontal) {
    double big = 1.0;
    for (const auto& s : g.structures)
        if (s.it != 4) big = std::max({big, s.aa_hmax, s.aa_hmin, s.aa_vert});
    double x, y, z, n;
    do {
        x = r.uniform(-1, 1);
        y = r.uniform(-1, 1);
        z = horizontal ? 0.0 : r.uniform(-1, 1);
        n = std::sqrt(x * x + y * y + z * z);
    } while (n < 0.1 || n > 1);
    const double len = r.uniform(0.1, 3.0) * big;
    return {x / n * len, y / n * len, z / n * len};
}

// cos(pi h) of a hole effect far beyond its length amplifies rounding by ~h.
double hole_phase(const VariogramModel& m, const std::array<double, 3>& d) {
    double phase = 1.0;
    for (const auto& s : m.structures)
        if (s.type == StructureType::HoleEffectCos)
            phase = std::max(phase, gw::detail::reduced_distance(s, d[0], d[1], d[2]));
    return phase;
}

void expect_refused(const auto& result, std::string_view code) {
    REQUIRE_FALSE(result.has_value());
    CHECK(detail_code(result.error()) == code);
    CHECK(result.error().code == ErrorCode::InvalidArgument);
}

}  // namespace

TEST_CASE("GSLIB -> unified -> GSLIB parameter round trip (10,000 models)", "[variogram][gslib][property]") {
    Rng rng(1);
    for (int k = 0; k < 10000; ++k) {
        const bool is_2d = k % 5 == 0;
        const auto g = random_gslib(rng, is_2d);
        auto u = from_gslib(g, is_2d);
        REQUIRE(u.has_value());
        REQUIRE(u->value.vertical_defined == !is_2d);
        ToGslibOptions opt;
        opt.target_2d = is_2d;
        auto back = to_gslib(u->value, opt);
        REQUIRE(back.has_value());
        const auto& b = back->value;
        REQUIRE(b.c0 == g.c0);
        REQUIRE(b.structures.size() == g.structures.size());
        for (std::size_t i = 0; i < g.structures.size(); ++i) {
            const auto &x = g.structures[i], &y = b.structures[i];
            INFO("model " << k << " structure " << i << " it=" << x.it);
            REQUIRE(x.it == y.it);
            REQUIRE(rel_close(x.cc, y.cc));
            REQUIRE(rel_close(x.aa_hmax, y.aa_hmax));
            REQUIRE(rel_close(x.aa_hmin, y.aa_hmin));
            REQUIRE(rel_close(x.aa_vert, y.aa_vert));
            REQUIRE(angle_diff(x.ang1, y.ang1) <= 1e-12 * 360);
            REQUIRE(x.ang2 == y.ang2);
            REQUIRE(x.ang3 == y.ang3);
        }
    }
}

TEST_CASE("unified -> GSLIB -> unified round trip (10,000 models)", "[variogram][gslib][property]") {
    Rng rng(2);
    const std::vector<StructureType> exact = {StructureType::Spherical, StructureType::Exponential,
                                              StructureType::Gaussian, StructureType::HoleEffectCos,
                                              StructureType::Power};
    const std::vector<StructureType> by_value = {StructureType::Linear, StructureType::Power};
    for (int k = 0; k < 10000; ++k) {
        const bool value_only = k % 4 == 0;  // Linear, and Power with A != 1: compared by gamma
        auto m = gw::test::random_model(rng, value_only ? by_value : exact);
        for (auto& s : m.structures)
            if (!value_only && s.type == StructureType::Power) s.length = 1.0;
        auto g = to_gslib(m);
        REQUIRE(g.has_value());
        auto u = from_gslib(g->value);
        REQUIRE(u.has_value());
        const auto& b = u->value;
        INFO("model " << k);
        if (!value_only) {
            REQUIRE(b.nugget_micro == m.nugget_micro);
            REQUIRE(b.structures.size() == m.structures.size());
            for (std::size_t i = 0; i < m.structures.size(); ++i) {
                const auto &x = m.structures[i], &y = b.structures[i];
                REQUIRE(x.type == y.type);
                REQUIRE(rel_close(x.sill, y.sill));
                REQUIRE(rel_close(x.length, y.length));
                if (x.type == StructureType::Power) REQUIRE(rel_close(x.power, y.power));
                REQUIRE(angle_diff(x.aniso.azimuth, y.aniso.azimuth) <= 1e-12 * 360);
                REQUIRE(x.aniso.dip == y.aniso.dip);
                REQUIRE(x.aniso.plunge == y.aniso.plunge);
                REQUIRE(rel_close(x.aniso.anis1, y.aniso.anis1));
                REQUIRE(rel_close(x.aniso.anis2, y.aniso.anis2));
            }
        }
        for (int j = 0; j < 8; ++j) {
            const auto d = gw::test::random_lag(rng, m);
            REQUIRE(rel_close(m.gamma(d[0], d[1], d[2]), b.gamma(d[0], d[1], d[2]), 1e-12 * hole_phase(m, d)));
        }
    }
}

TEST_CASE("from_gslib equals an independent cova3-semantics evaluator", "[variogram][gslib][value]") {
    Rng rng(3);
    for (int k = 0; k < 2000; ++k) {
        const bool is_2d = k % 4 == 0;
        const auto g = random_gslib(rng, is_2d);
        auto u = from_gslib(g, is_2d);
        REQUIRE(u.has_value());
        auto check = [&](const std::array<double, 3>& d) {
            const double want = is_2d ? kb2d_gamma(g, d[0], d[1]) : gslib_gamma(g, d[0], d[1], d[2]);
            INFO("model " << k << " lag " << d[0] << "," << d[1] << "," << d[2]);
            REQUIRE(rel_close(u->value.gamma(d[0], d[1], d[2]), want, 1e-12 * hole_phase(u->value, d)));
        };
        for (int j = 0; j < 10; ++j) check(random_gslib_lag(rng, g, is_2d));
        for (const auto& d : gw::test::axis_lags(37.5, is_2d)) check(d);
    }
}

TEST_CASE("GSLIB range factors (plan 3.2)", "[variogram][gslib]") {
    GslibModel g;
    g.c0 = 0.1;
    g.structures = {{1, 1.0, 30, 15, 6, 10, 0, 0}, {2, 2.0, 30, 30, 30, 0, 0, 0}, {3, 0.5, 30, 30, 30, 0, 0, 0},
                    {4, 0.2, 1.5, 1.5, 1.5, 0, 0, 0}};
    auto u = from_gslib(g);
    REQUIRE(u.has_value());
    const auto& s = u->value.structures;
    CHECK(s[0].type == StructureType::Spherical);
    CHECK(s[0].length == 30);
    CHECK(s[0].aniso.anis1 == 0.5);
    CHECK(rel_close(s[0].aniso.anis2, 0.2));
    CHECK(s[1].type == StructureType::Exponential);
    CHECK(rel_close(s[1].length, 10));
    CHECK(s[2].type == StructureType::Gaussian);
    CHECK(rel_close(s[2].length, 30 / std::sqrt(3.0)));
    CHECK(s[3].type == StructureType::Power);
    CHECK(s[3].length == 1.0);
    CHECK(s[3].power == 1.5);
    CHECK(u->value.nugget_micro == 0.1);
    CHECK(u->value.nugget_error == 0.0);

    // Linear (GS) → power with exponent 1 and cc = C/A.
    VariogramModel lin;
    lin.structures.push_back({StructureType::Linear, 4.0, 8.0, 1.5, {}});
    auto gl = to_gslib(lin);
    REQUIRE(gl.has_value());
    CHECK(gl->value.structures[0].it == 4);
    CHECK(gl->value.structures[0].aa_hmax == 1.0);
    CHECK(gl->value.structures[0].cc == 0.5);
    CHECK_FALSE(gl->notes.empty());
}

TEST_CASE("to_gslib refusals carry the documented detail codes", "[variogram][gslib][refusal]") {
    VariogramModel base;
    base.nugget_micro = 0.1;
    base.structures.push_back({StructureType::Spherical, 1.0, 10.0, 1.5, {}});

    for (auto t : {StructureType::Logarithmic, StructureType::Quadratic, StructureType::RationalQuadratic,
                   StructureType::Wave, StructureType::Cubic, StructureType::Pentaspherical}) {
        auto m = base;
        m.structures.push_back({t, 1.0, 5.0, 1.5, {}});
        expect_refused(to_gslib(m), kUnsupportedType);
    }
    {  // kb2d has no hole effect
        auto m = base;
        m.structures.push_back({StructureType::HoleEffectCos, 1.0, 5.0, 1.5, {}});
        REQUIRE(to_gslib(m).has_value());
        ToGslibOptions o;
        o.target_2d = true;
        expect_refused(to_gslib(m, o), kUnsupportedType);
    }
    {  // error nugget: refused, or folded on request as an approximation
        auto m = base;
        m.nugget_error = 0.05;
        expect_refused(to_gslib(m), kErrorNugget);
        ToGslibOptions o;
        o.fold_error_nugget_into_c0 = true;
        auto r = to_gslib(m, o);
        REQUIRE(r.has_value());
        CHECK(rel_close(r->value.c0, 0.15));
        bool approx = false;
        for (const auto& n : r->notes) approx = approx || n.kind == ConversionNote::Kind::Approximation;
        CHECK(approx);
    }
    {  // MAXNST
        auto m = base;
        for (int i = 0; i < 4; ++i) m.structures.push_back(base.structures[0]);
        expect_refused(to_gslib(m), kTooManyStructures);
        ToGslibOptions o;
        o.max_structures = 5;
        CHECK(to_gslib(m, o).has_value());
    }
    {  // kb2d with dip/plunge
        auto m = base;
        m.structures[0].aniso.dip = 10;
        ToGslibOptions o;
        o.target_2d = true;
        expect_refused(to_gslib(m, o), kNot2D);
        m.structures[0].aniso.dip = 0;
        m.structures[0].aniso.plunge = 5;
        expect_refused(to_gslib(m, o), kNot2D);
        CHECK(to_gslib(m).has_value());
    }
    {  // invalid model
        auto m = base;
        m.structures[0].length = -1;
        expect_refused(to_gslib(m), kInvalidModel);
    }
    {  // unit sill for normal-score simulation
        ToGslibOptions o;
        o.normalize_sill_to_one = true;
        auto r = to_gslib(base, o);
        REQUIRE(r.has_value());
        double total = r->value.c0;
        for (const auto& s : r->value.structures) total += s.cc;
        CHECK(rel_close(total, 1.0, 1e-14));
        CHECK(rel_close(r->value.c0, 0.1 / 1.1));
        auto m = base;
        m.structures.push_back({StructureType::Power, 1.0, 1.0, 1.0, {}});
        expect_refused(to_gslib(m, o), kSillNotNormalized);
        ToGslibOptions o2;  // contracts-v2 name, same behaviour
        o2.rescale_to_unit_sill = true;
        auto r2 = to_gslib(base, o2);
        REQUIRE(r2.has_value());
        CHECK(rel_close(r2->value.c0, 0.1 / 1.1));
    }
    {  // require_unit_sill refuses instead of rescaling
        ToGslibOptions o;
        o.require_unit_sill = true;
        expect_refused(to_gslib(base, o), kSillNotNormalized);
        ToGslibOptions res;
        res.rescale_to_unit_sill = true;
        auto unit = from_gslib(to_gslib(base, res)->value);
        REQUIRE(unit.has_value());
        auto r = to_gslib(unit->value, o);
        REQUIRE(r.has_value());
        for (const auto& n : r->notes) CHECK(n.kind != ConversionNote::Kind::Approximation);
    }
}

TEST_CASE("from_gslib refuses invalid GSLIB parameters", "[variogram][gslib][refusal]") {
    auto one = [](GslibStructure s) {
        GslibModel g;
        g.structures.push_back(s);
        return g;
    };
    expect_refused(from_gslib(one({6, 1, 10, 10, 10, 0, 0, 0})), kInvalidModel);
    expect_refused(from_gslib(one({1, 1, 0, 10, 10, 0, 0, 0})), kInvalidModel);
    expect_refused(from_gslib(one({1, 1, 10, 0, 10, 0, 0, 0})), kInvalidModel);
    expect_refused(from_gslib(one({1, 1, 10, 10, 0, 0, 0, 0})), kInvalidModel);
    CHECK(from_gslib(one({1, 1, 10, 10, 0, 0, 0, 0}), true).has_value());  // a_vert unused in 2D
    expect_refused(from_gslib(one({4, 1, 2.0, 2.0, 2.0, 0, 0, 0})), kInvalidModel);
    expect_refused(from_gslib(one({1, -1, 10, 10, 10, 0, 0, 0})), kInvalidModel);
    expect_refused(from_gslib(one({5, 1, 10, 10, 10, 0, 0, 0}), true), kUnsupportedType);
    GslibModel neg;
    neg.c0 = -0.1;
    expect_refused(from_gslib(neg), kInvalidModel);
}

TEST_CASE("indicator sets convert per member", "[variogram][gslib][indicator]") {
    IndicatorModelSet set;
    set.cutoffs = {0.5, 1.0, 2.0};
    for (int i = 0; i < 3; ++i) {
        VariogramModel m;
        m.nugget_micro = 0.05 * (i + 1);
        m.structures.push_back({StructureType::Exponential, 0.2, 10.0 + i, 1.5, {}});
        set.models.push_back(m);
    }
    auto r = to_gslib(set);
    REQUIRE(r.has_value());
    REQUIRE(r->value.size() == 3);
    CHECK(rel_close(r->value[2].structures[0].aa_hmax, 36.0));
    CHECK(rel_close(r->value[1].c0, 0.1));
    CHECK(r->notes.front().text.rfind("cutoff 1: ", 0) == 0);

    auto bad = set;
    bad.models[1].structures[0].type = StructureType::Wave;
    auto e = to_gslib(bad);
    expect_refused(e, kUnsupportedType);
    CHECK(e.error().message.find("cutoff 2") != std::string::npos);

    bad = set;
    bad.models.pop_back();
    expect_refused(to_gslib(bad), kInvalidModel);
    bad = set;
    bad.cutoffs = {1.0, 0.5, 2.0};
    expect_refused(to_gslib(bad), kInvalidModel);

    IndicatorModelSet median;
    median.median_ik = true;
    median.cutoffs = {0.5, 1.0};
    median.models = {set.models[0]};
    auto mr = to_gslib(median);
    REQUIRE(mr.has_value());
    CHECK(mr->value.size() == 1);
    median.models.push_back(set.models[1]);
    expect_refused(to_gslib(median), kInvalidModel);
}

// N-44: a pure-nugget model still gives GSLIB one structure (nst >= 1).
TEST_CASE("to_gslib of a pure nugget model emits one zero structure (N-44)", "[variogram][gslib]") {
    VariogramModel m;
    m.nugget_micro = 0.7;
    auto g = to_gslib(m);
    REQUIRE(g.has_value());
    CHECK(g->value.c0 == 0.7);
    REQUIRE(g->value.structures.size() == 1);
    CHECK(g->value.structures[0].cc == 0.0);
    CHECK(g->value.structures[0].aa_hmax > 0.0);
    auto back = from_gslib(g->value);
    REQUIRE(back.has_value());
    CHECK(back->value.gamma(5.0, 0.0, 0.0) == 0.7);
}

// N-72: NaN minor/vertical VarioWin ranges are refused.
TEST_CASE("from_variowin refuses non-finite minor or vertical ranges (N-72)", "[variogram][gslib][refusal]") {
    VarioWinModel v;
    v.structures.push_back({VarioWinStructure::Type::Spherical, 1.0, 10.0, std::nan(""), 5.0, 0.0, 0.0, 0.0});
    expect_refused(from_variowin(v), kInvalidModel);
    v.structures[0].range_minor = 5.0;
    v.structures[0].range_vert = std::numeric_limits<double>::infinity();
    expect_refused(from_variowin(v), kInvalidModel);
    v.structures[0].range_vert = 2.0;
    CHECK(from_variowin(v).has_value());
}
