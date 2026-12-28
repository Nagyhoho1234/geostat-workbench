// .par import (E-G-10, E-D-3: Toolbox "Load .par...", gwb gslib run --par) on
// the repository's real parameter files, and the M5 realizations inputs of
// gtsim / pixelplt / addcoord (binder only; the live runs are in
// test_gslib_m5_live.cpp).
#include "gslib_test_support.hpp"

#include "gw/gslib/par_import.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

fs::path write_file(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary);
    out << text;
    return p;
}

std::string replace_once(std::string s, const std::string& a, const std::string& b) {
    const auto pos = s.find(a);
    REQUIRE(pos != std::string::npos);
    return s.replace(pos, a.size(), b);
}

GridStack small_stack(const fs::path& storage, std::int64_t nreal = 3) {
    GridDef g;
    g.nx = 4;
    g.ny = 3;
    g.nz = 2;
    g.xmn = 105.0;
    g.ymn = 210.0;
    g.zmn = 1.0;
    g.xsiz = 10.0;
    g.ysiz = 20.0;
    g.zsiz = 2.0;
    auto st = GridStack::create(g, nreal, storage);
    REQUIRE(st.has_value());
    return std::move(*st);
}

}  // namespace

TEST_CASE("par import: every repository .par file of a program reads with its schema", "[gslib][par]") {
    ensure_qt_application();
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(gwtest::repo_root() / "third_party/gslib/smoke_test"))
        if (e.path().extension() == ".par") files.push_back(e.path());
    for (const auto& e : fs::recursive_directory_iterator(gwtest::oracle_dir()))
        if (e.path().extension() == ".par") files.push_back(e.path());
    int read = 0;
    for (const auto& f : files) {
        const std::string program = f.stem().string();
        if (!fs::is_regular_file(gwtest::schemas_dir() / "gslib" / (program + ".json"))) continue;   // *_old, *_dbg, ...
        INFO(f.string());
        auto op = gwtest::op(program);
        auto r = read_par_file(op, f);
        INFO((r ? std::string() : r.error().message));
        if (f.parent_path().filename() == "cokb3d_coloc_mm1") {
            // MM1 makes cokb3d skip the residual variogram block the schema always has:
            // shorter than the schema, refused with the reason.
            REQUIRE_FALSE(r.has_value());
            CHECK(r.error().message.find("the file ends at line 35 but cokb3d expects more parameter lines") == 0);
            continue;
        }
        REQUIRE(r.has_value());
        CHECK_FALSE(r->values.contains("_title"));
        CHECK(r->title.find("Parameters for") != std::string::npos);
        ++read;
    }
    CHECK(read >= 60);
}

TEST_CASE("par import: kt3d values, project inputs and outputs", "[gslib][par]") {
    ensure_qt_application();
    auto op = gwtest::op("kt3d");
    auto r = read_par_file(op, gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par");
    REQUIRE(r.has_value());
    const json& v = r->values;
    CHECK(v["datafl"] == "cluster.dat");   // not next to the file: kept as written
    CHECK(v["ivrl"] == 3);
    CHECK(v["nx"] == 25);
    CHECK(v["xmn"].get<double>() == Approx(1.0));
    CHECK(v["ktype"] == 1);
    CHECK(v["c0"].get<double>() == Approx(20.0));
    REQUIRE(v["structures"].size() == 1);
    CHECK(v["structures"][0]["cc"].get<double>() == Approx(25.0));
    CHECK(v["structures"][0]["aa"].get<double>() == Approx(15.0));
    CHECK(r->fields.front() == "datafl");
    CHECK(r->notes.empty());

    CHECK(par_project_inputs(op) == std::set<std::string>{"datafl", "ixl", "iyl", "izl", "ivrl", "iextv"});
    CHECK(par_output_fields(op) == std::set<std::string>{"outfile"});
    CHECK(par_project_inputs(gwtest::op("postsim")) == std::set<std::string>{"datafl", "nx", "ny", "nz"});
}

TEST_CASE("par import: a relative input file next to the .par becomes its absolute path", "[gslib][par]") {
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("par_import_files");
    fs::copy_file(gwtest::repo_root() / "third_party/gslib/data/cluster.dat", dir / "cluster.dat");
    const fs::path par = write_file(dir / "kt3d.par", slurp(gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par"));
    auto r = read_par_file(gwtest::op("kt3d"), par);
    REQUIRE(r.has_value());
    const std::string datafl = r->values["datafl"].get<std::string>();
    CHECK(fs::equivalent(fs::path(datafl), dir / "cluster.dat"));
    CHECK(r->values["outfile"] == "kt3d.out");      // outputs are kept
    CHECK(r->values["jackfl"] == "nojack.dat");     // absent: kept as written
    REQUIRE(r->notes.size() == 1);
    CHECK(r->notes[0].find("datafl") == 0);
}

TEST_CASE("par import: clear errors for another program, too few lines and bad numbers", "[gslib][par]") {
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("par_import_errors");
    auto kt3d = gwtest::op("kt3d");

    SECTION("a file of another program") {
        auto r = read_par_file(kt3d, gwtest::oracle_dir() / "sgsim_2d_1real/sgsim.par");
        REQUIRE_FALSE(r.has_value());
        CHECK(detail_code(r.error()) == kBadParFile);
        CHECK(r.error().message.find("parameter file for SGSIM, not for kt3d") != std::string::npos);
    }
    SECTION("family titles are accepted") {
        // newvarmap.par says "Parameters for VARMAP", sgsim_fc.par "SGSIM".
        CHECK(read_par_file(gwtest::op("newvarmap"), gwtest::repo_root() / "third_party/gslib/smoke_test/newvarmap.par").has_value());
        // sasim.par writes the Int maxswap as "10.0": accepted as 10 (readParFile alone reads 0).
        auto sasim = read_par_file(gwtest::op("sasim"), gwtest::repo_root() / "third_party/gslib/smoke_test/sasim.par");
        REQUIRE(sasim.has_value());
        CHECK(sasim->values["maxswap"] == 10);
        CHECK(read_par_file(gwtest::op("sgsim_fc"), gwtest::repo_root() / "third_party/gslib/smoke_test/sgsim_fc.par").has_value());
    }
    SECTION("a free title is not a program name") {
        std::string text = slurp(gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par");
        text = replace_once(text, "Parameters for KT3D", "Parameters for my survey");
        CHECK(read_par_file(kt3d, write_file(dir / "free.par", text)).has_value());
    }
    SECTION("the file ends too early") {
        std::string text = slurp(gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par");
        text = text.substr(0, text.find("1  20 "));   // drop nst/c0 and the structure
        auto r = read_par_file(kt3d, write_file(dir / "short.par", text));
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(detail_code(r.error()) == kBadParFile);
        CHECK(r.error().message.find("expects more parameter lines (next: nst, c0)") != std::string::npos);
    }
    SECTION("a line with too few values") {
        std::string text = slurp(gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par");
        text = replace_once(text, "25  1.0  2.0                      \\nx,xmn,xsiz", "25  1.0");
        auto r = read_par_file(kt3d, write_file(dir / "few.par", text));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("line 14: kt3d expects 3 value(s) (nx, xmn, xsiz), found 2") != std::string::npos);
    }
    SECTION("a value that is not a number") {
        std::string text = slurp(gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par");
        text = replace_once(text, "25  1.0  2.0                      \\nx,xmn,xsiz", "25  abc  2.0");
        auto r = read_par_file(kt3d, write_file(dir / "nan.par", text));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("line 14: 'abc' is not a number (xmn") != std::string::npos);
        text = slurp(gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par");
        text = replace_once(text, "25  1.0  2.0                      \\nx,xmn,xsiz", "25.5  1.0  2.0");
        r = read_par_file(kt3d, write_file(dir / "int.par", text));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("'25.5' is not an integer (nx") != std::string::npos);
    }
    SECTION("no START line") {
        auto r = read_par_file(kt3d, write_file(dir / "nostart.par", "just text\n1 2 3\n"));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("no line starting with 'START'") != std::string::npos);
    }
}

TEST_CASE("par import: lines after the last parameter are a note (gtsim, iprop = 0)", "[gslib][par]") {
    ensure_qt_application();
    auto r = read_par_file(gwtest::op("gtsim"), gwtest::repo_root() / "third_party/gslib/smoke_test/gtsim.par");
    REQUIRE(r.has_value());
    CHECK(r->values["ncat"] == 3);
    REQUIRE(r->values["categories"].size() == 3);
    CHECK(r->values["categories"][2]["proportion"].get<double>() == Approx(0.5));
    bool trailing = false;
    for (const auto& n : r->notes) trailing = trailing || n.find("6 line(s) after the last gtsim parameter ignored") == 0;
    CHECK(trailing);
}

TEST_CASE("M5: gtsim, pixelplt and addcoord bind the input GridStack", "[gslib][binder][M5]") {
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("m5_binder");
    Project p;
    const ObjectId sid = gwtest::add(p, small_stack(dir / "s.gwgrid"), "gauss");
    const GridDef g = p.get(Ref<GridStack>{sid})->def();
    BindingContext ctx = BindingContext::from_active(p);
    REQUIRE(ctx.realizations_input);

    {
        auto b = Binder{}.bind(gwtest::op("gtsim"), ctx, p, json::object(), {});
        REQUIRE(b.has_value());
        CHECK(b->values_json["infile"] == "realiz.dat");
        CHECK(b->values_json["nx"] == 4);
        CHECK(b->values_json["ny"] == 3);
        CHECK(b->values_json["nz"] == 2);
        CHECK(b->values_json["nsim"] == 3);
        REQUIRE(b->realizations_export);
        CHECK(b->realizations_export->stack == sid);
        REQUIRE(b->grid);
        CHECK(*b->grid == g);   // geometry of the realizations output
        CHECK(b->binding("infile")->source == sid);
    }
    for (const char* program : {"pixelplt", "addcoord"}) {
        INFO(program);
        auto op = gwtest::op(program);
        auto b = Binder{}.bind(op, ctx, p, json::object(), {});
        REQUIRE(b.has_value());
        const std::string file = op.bindings.realizations->file;
        CHECK(b->values_json[file] == "realiz.dat");
        CHECK(b->values_json["nx"] == 4);
        CHECK(b->values_json["xmn"].get<double>() == Approx(105.0));
        CHECK(b->values_json["zsiz"].get<double>() == Approx(2.0));
        CHECK(b->binding("nx")->source == sid);
        // A pinned file of the user's: nothing is taken from the stack.
        auto pinned = Binder{}.bind(op, ctx, p, json{{file, "mine.dat"}}, {file});
        REQUIRE(pinned.has_value());
        CHECK(pinned->values_json[file] == "mine.dat");
        CHECK_FALSE(pinned->realizations_export);
    }
}
