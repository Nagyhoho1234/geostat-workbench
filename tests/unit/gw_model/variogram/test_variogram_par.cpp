// .par variogram blocks in the four schema shapes (docs/plan.md §2.4).
#include "gw/model/convention/par_variogram.hpp"
#include "variogram_test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <clocale>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::convention;
namespace par = gw::convention::par;
using gw::test::Rng;

namespace {

GslibModel random_block(Rng& r, bool is_2d) {
    GslibModel g;
    g.c0 = r.uniform(0, 1);
    const int n = r.integer(0, 4);
    for (int i = 0; i < n; ++i) {
        GslibStructure s;
        s.it = r.integer(1, 5);
        s.cc = r.uniform(0, 3);
        s.aa_hmax = r.uniform(0.1, 500);
        s.aa_hmin = r.uniform(0.1, 500);
        s.aa_vert = is_2d ? s.aa_hmax : r.uniform(0.1, 50);
        s.ang1 = r.uniform(0, 360);
        if (!is_2d) {
            s.ang2 = r.uniform(-90, 90);
            s.ang3 = r.uniform(-90, 90);
        }
        g.structures.push_back(s);
    }
    return g;
}

// Text is written with 9 significant digits (enough for the float GSLIB reads).
bool same_float(double a, double b) { return gw::test::rel_close(a, b, 1e-8, 1e-12); }

void require_same(const GslibModel& a, const GslibModel& b, bool exact) {
    auto eq = [exact](double x, double y) { return exact ? x == y : same_float(x, y); };
    REQUIRE(eq(a.c0, b.c0));
    REQUIRE(a.structures.size() == b.structures.size());
    for (std::size_t i = 0; i < a.structures.size(); ++i) {
        const auto &x = a.structures[i], &y = b.structures[i];
        REQUIRE(x.it == y.it);
        REQUIRE(eq(x.cc, y.cc));
        REQUIRE(eq(x.aa_hmax, y.aa_hmax));
        REQUIRE(eq(x.aa_hmin, y.aa_hmin));
        REQUIRE(eq(x.aa_vert, y.aa_vert));
        REQUIRE(eq(x.ang1, y.ang1));
        REQUIRE(eq(x.ang2, y.ang2));
        REQUIRE(eq(x.ang3, y.ang3));
    }
}

std::vector<std::string> tail_of(const std::string& file, std::size_t n) {
    std::ifstream in(std::filesystem::path(GW_GSLIB_SMOKE_DIR) / file);
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
    }
    while (!lines.empty() && lines.back().find_first_not_of(" \t") == std::string::npos) lines.pop_back();
    if (lines.size() < n) return {};
    return {lines.end() - static_cast<std::ptrdiff_t>(n), lines.end()};
}

}  // namespace

TEST_CASE("shape names", "[variogram][par]") {
    for (auto s : {par::Shape::Gslib3d2Line, par::Shape::Gslib2d1Line, par::Shape::IndicatorNested,
                   par::Shape::CoregFixed})
        REQUIRE(par::shape_from_name(par::shape_name(s)) == s);
    REQUIRE(par::shape_name(par::Shape::Gslib3d2Line) == "gslib3d-2line");
    REQUIRE(par::shape_name(par::Shape::CoregFixed) == "coreg-fixed");
    REQUIRE_FALSE(par::shape_from_name("gslib4d").has_value());
}

TEST_CASE("single-block shapes round-trip through text and values", "[variogram][par]") {
    Rng rng(11);
    for (int k = 0; k < 500; ++k) {
        const bool is_2d = k % 2 == 1;
        const auto shape = is_2d ? par::Shape::Gslib2d1Line : par::Shape::Gslib3d2Line;
        const auto g = random_block(rng, is_2d);
        const auto lines = par::write_lines(g, shape);
        REQUIRE(lines.size() == 1 + g.structures.size() * (is_2d ? 1 : 2));
        std::size_t pos = 0;
        auto back = par::read_lines(lines, pos, shape);
        REQUIRE(back.has_value());
        REQUIRE(pos == lines.size());
        require_same(g, *back, false);

        const auto names = is_2d ? par::FieldNames::gslib2d() : par::FieldNames::gslib3d();
        auto v = par::to_values(g, shape, names);
        REQUIRE(v.has_value());
        auto bv = par::from_values(*v, shape, names);
        REQUIRE(bv.has_value());
        require_same(g, *bv, true);
    }
}

TEST_CASE("values use the schema field names", "[variogram][par]") {
    GslibModel g;
    g.c0 = 0.2;
    g.structures.push_back({1, 0.8, 10, 5, 2, 30, 0, 0});
    auto kb = par::to_values(g, par::Shape::Gslib2d1Line, par::FieldNames::gslib2d());
    REQUIRE(kb.has_value());
    CHECK((*kb)["nst"] == 1);
    CHECK((*kb)["structures"][0]["ang"] == 30.0);
    CHECK((*kb)["structures"][0]["a2"] == 5.0);
    CHECK_FALSE((*kb)["structures"][0].contains("aa2"));

    par::FieldNames bigaus;  // bindings "item_fields": ahmax ahmin avert
    bigaus.aa = "ahmax";
    bigaus.aa1 = "ahmin";
    bigaus.aa2 = "avert";
    auto bg = par::to_values(g, par::Shape::Gslib3d2Line, bigaus);
    REQUIRE(bg.has_value());
    CHECK((*bg)["structures"][0]["avert"] == 2.0);

    // Form values may carry numbers as text; nst may be smaller than the group.
    nlohmann::json form = {{"nst", "1"}, {"c0", "0.25"},
                           {"structures", {{{"it", 2}, {"cc", "1.5"}, {"ang1", 0}, {"ang2", 0}, {"ang3", 0},
                                            {"aa", 30}, {"aa1", 15}, {"aa2", 3}},
                                           {{"it", 1}}}}};
    auto parsed = par::from_values(form, par::Shape::Gslib3d2Line);
    REQUIRE(parsed.has_value());
    CHECK(parsed->c0 == 0.25);
    CHECK(parsed->structures.size() == 1);
    CHECK(parsed->structures[0].cc == 1.5);

    form["nst"] = 3;
    CHECK(detail_code(par::from_values(form, par::Shape::Gslib3d2Line).error()) == kInvalidModel);
    form["nst"] = 1.5;
    CHECK_FALSE(par::from_values(form, par::Shape::Gslib3d2Line).has_value());
    form["nst"] = 1;
    form["structures"][0].erase("aa2");
    CHECK_FALSE(par::from_values(form, par::Shape::Gslib3d2Line).has_value());
    // The 2D shape does not read ang2, ang3 or aa2.
    CHECK(par::from_values(form, par::Shape::Gslib2d1Line, par::FieldNames::gslib3d()).has_value());
}

TEST_CASE("indicator-nested and coreg-fixed round-trip", "[variogram][par]") {
    Rng rng(12);
    std::vector<GslibModel> set;
    for (int i = 0; i < 5; ++i) set.push_back(random_block(rng, false));
    const auto lines = par::write_lines(set);
    std::size_t pos = 0;
    auto back = par::read_indicator_lines(lines, pos, set.size());
    REQUIRE(back.has_value());
    REQUIRE(pos == lines.size());
    for (std::size_t i = 0; i < set.size(); ++i) require_same(set[i], (*back)[i], false);
    auto v = par::to_values(set);
    REQUIRE(v["thresholds"].size() == 5);
    auto bv = par::indicator_from_values(v);
    REQUIRE(bv.has_value());
    for (std::size_t i = 0; i < set.size(); ++i) require_same(set[i], (*bv)[i], true);

    par::CoregFixed c;
    c.secondary = random_block(rng, false);
    c.residual = random_block(rng, false);
    c.resid_i = 1;
    c.resid_j = 2;
    const auto cl = par::write_lines(c);
    pos = 0;
    auto cb = par::read_coreg_lines(cl, pos);
    REQUIRE(cb.has_value());
    REQUIRE(pos == cl.size());
    CHECK(cb->sec_i == 2);
    CHECK(cb->resid_j == 2);
    require_same(c.secondary, cb->secondary, false);
    require_same(c.residual, cb->residual, false);
    auto cv = par::to_values(c);
    CHECK(cv.contains("secondaryStructures"));
    CHECK(cv.contains("residNst"));
    auto cvb = par::coreg_from_values(cv);
    REQUIRE(cvb.has_value());
    require_same(c.residual, cvb->residual, true);
    CHECK(cvb->resid_j == 2);
}

TEST_CASE("reads the variogram blocks of the GSLIB smoke-test .par files", "[variogram][par]") {
    {
        const auto l = tail_of("kt3d.par", 3);
        REQUIRE(l.size() == 3);
        std::size_t pos = 0;
        auto g = par::read_lines(l, pos, par::Shape::Gslib3d2Line);
        REQUIRE(g.has_value());
        CHECK(g->c0 == 0.2);
        REQUIRE(g->structures.size() == 1);
        CHECK(g->structures[0].it == 1);
        CHECK(g->structures[0].cc == 0.8);
        CHECK(g->structures[0].aa_vert == 10.0);
    }
    {
        const auto l = tail_of("kb2d.par", 2);
        std::size_t pos = 0;
        auto g = par::read_lines(l, pos, par::Shape::Gslib2d1Line);
        REQUIRE(g.has_value());
        CHECK(g->structures[0].aa_hmin == 10.0);
        auto u = from_gslib(*g, true);
        REQUIRE(u.has_value());
        CHECK_FALSE(u->value.vertical_defined);
    }
    {
        const auto l = tail_of("ik3d.par", 15);
        std::size_t pos = 0;
        auto s = par::read_indicator_lines(l, pos, 5);
        REQUIRE(s.has_value());
        CHECK(s->size() == 5);
        CHECK(pos == 15);
    }
    {
        const auto l = tail_of("cokb3d.par", 8);
        std::size_t pos = 0;
        auto c = par::read_coreg_lines(l, pos);
        REQUIRE(c.has_value());
        CHECK(c->sec_i == 2);
        CHECK(c->resid_i == 1);
        CHECK(c->residual.structures[0].cc == 0.8);
    }
}

TEST_CASE("text reader: separators, Fortran exponents, errors", "[variogram][par]") {
    const std::vector<std::string> ok = {"1, 1.0D-1   -nst, c0", "2 0.5,10.,20.,30.", " 1.5e+1  +7.5  3"};
    std::size_t pos = 0;
    auto g = par::read_lines(ok, pos, par::Shape::Gslib3d2Line);
    REQUIRE(g.has_value());
    CHECK(g->c0 == 0.1);
    CHECK(g->structures[0].ang3 == 30.0);
    CHECK(g->structures[0].aa_hmax == 15.0);
    CHECK(g->structures[0].aa_hmin == 7.5);

    const std::vector<std::vector<std::string>> bad = {
        {"1"},                              // too few values
        {"1.5 0.2", "1 1 0 0 0", "1 1 1"},  // nst not an integer
        {"2 0.2", "1 1 0 0 0", "1 1 1"},    // truncated
        {"1 0.2", "x 1 0 0 0", "1 1 1"},    // not a number
        {"-1 0.2"},
    };
    for (const auto& b : bad) {
        std::size_t p = 0;
        auto r = par::read_lines(b, p, par::Shape::Gslib3d2Line);
        REQUIRE_FALSE(r.has_value());
        CHECK(detail_code(r.error()) == kInvalidModel);
        CHECK(p == 0);  // position untouched on error
    }
}

// N-45: lines read from a CRLF file keep their '\r'; with exactly the values
// on a line (no trailing comment), it must still read as a separator.
TEST_CASE("par block lines with a trailing CR (N-45)", "[variogram][par]") {
    const std::vector<std::string> lines = {"1 0.1\r", "1 0.9 30 0 0\r", "10 5 2\r"};
    std::size_t pos = 0;
    auto r = par::read_lines(lines, pos, par::Shape::Gslib3d2Line);
    REQUIRE(r.has_value());
    CHECK(r->c0 == 0.1);
    REQUIRE(r->structures.size() == 1);
    CHECK(r->structures[0].aa_vert == 2.0);
    CHECK(pos == 3);
}

// N-18: the .par writer does not follow LC_NUMERIC.
TEST_CASE("par block numbers ignore a comma-decimal C locale (N-18)", "[variogram][par]") {
    struct Restore {
        ~Restore() { std::setlocale(LC_ALL, "C"); }
    } restore;
    if (!std::setlocale(LC_ALL, "de-DE") && !std::setlocale(LC_ALL, "de_DE.UTF-8")) SKIP("no German locale");
    GslibModel g;
    g.c0 = 0.25;
    g.structures.push_back(GslibStructure{1, 0.75, 12.5, 6.5, 1.5, 0.0, 0.0, 0.0});
    const auto lines = par::write_lines(g, par::Shape::Gslib3d2Line);
    CHECK(lines.at(0).find("0.25") != std::string::npos);
    CHECK(lines.at(0).find("0,25") == std::string::npos);
}
