// Form values: defaults, completion, JSON <-> QVariantMap, .par text.
#include "gslib_test_support.hpp"

#include "core/ParFile.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <fstream>
#include <sstream>

using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
std::string read_all(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string s = ss.str();
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    return s;
}
}  // namespace

TEST_CASE("default values follow count fields, also nested", "[gslib][values]") {
    ensure_qt_application();
    auto kt3d = gwtest::op("kt3d");
    json d = default_values(kt3d);
    CHECK(d["nst"] == 1);
    REQUIRE(d["structures"].is_array());
    CHECK(d["structures"].size() == 1);
    CHECK(d["structures"][0]["aa"] == 10.0);

    auto ik3d = gwtest::op("ik3d");
    json v = default_values(ik3d);
    CHECK(v["ncut"] == 5);
    CHECK(v["thres"].size() == 5);
    CHECK(v["thresholds"].size() == 5);
    CHECK(v["thresholds"][0]["structures"].size() == 1);

    // Completion resizes groups to new counts and keeps given items.
    v["ncut"] = 2;
    v["thresholds"][0]["nst"] = 2;
    v["thresholds"][0]["structures"][0]["cc"] = 0.33;
    auto c = complete_values(ik3d, v);
    REQUIRE(c.has_value());
    CHECK((*c)["thres"].size() == 2);
    CHECK((*c)["gcdf"].size() == 2);
    REQUIRE((*c)["thresholds"].size() == 2);
    REQUIRE((*c)["thresholds"][0]["structures"].size() == 2);
    CHECK((*c)["thresholds"][0]["structures"][1]["cc"] == 0.33);   // padded from the last item

    // Text values are coerced to the field type.
    json k = json::object();
    k["nx"] = "7";
    k["xsiz"] = "2.5";
    auto kc = complete_values(kt3d, k);
    REQUIRE(kc.has_value());
    CHECK((*kc)["nx"] == 7);
    CHECK((*kc)["xsiz"] == 2.5);
}

TEST_CASE("QVariantMap round trip", "[gslib][values]") {
    ensure_qt_application();
    auto ik3d = gwtest::op("ik3d");
    const json v = default_values(ik3d);
    CHECK(from_variant_map(to_variant_map(v)) == v);
}

TEST_CASE("write_par_text matches WinGslib's writeParFile and reads back for every schema", "[gslib][values]") {
    ensure_qt_application();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const fs::path dir = tmp.path().toStdWString();
    int n = 0;
    for (const auto& f : list_operation_files(gwtest::schemas_dir())) {
        INFO(f.filename().string());
        auto op = load_operation(f);
        REQUIRE(op.has_value());
        const json v = default_values(*op);
        auto text = write_par_text(*op, v);
        REQUIRE(text.has_value());
        const fs::path ours = dir / (op->program() + ".ours.par");
        { std::ofstream(ours, std::ios::binary) << *text; }
        const fs::path theirs = dir / (op->program() + ".wg.par");
        QString err;
        REQUIRE(writeParFile(op->schema, to_variant_map(v), QString::fromStdWString(theirs.wstring()), &err));
        // Defaults have at most 6 significant digits, where both writers agree.
        CHECK(read_all(ours) == read_all(theirs));
        auto back = readParFile(op->schema, QString::fromStdWString(ours.wstring()), &err);
        REQUIRE(back.has_value());
        json bj = from_variant_map(*back);
        bj.erase("_title");
        auto bc = complete_values(*op, bj);
        REQUIRE(bc.has_value());
        // WinGslib's reader keeps only the first word of a non-greedy String field.
        json expect = v;
        for (const auto& fld : op->schema.fields)
            if (fld.type == FieldType::String && !fld.greedy) {
                expect.erase(fld.name.toStdString());
                bc->erase(fld.name.toStdString());
            }
        CHECK(*bc == expect);
        ++n;
    }
    CHECK(n >= 48);
}

TEST_CASE("write_par_text keeps float32 precision that writeParFile drops", "[gslib][values]") {
    ensure_qt_application();
    auto kt3d = gwtest::op("kt3d");
    json v = default_values(kt3d);
    v["xmn"] = 1234567.875;
    v["structures"][0]["aa"] = 33.3333333;
    auto text = write_par_text(kt3d, v);
    REQUIRE(text.has_value());
    CHECK(text->find("1234567.88") != std::string::npos);
    CHECK(text->find("33.3333333") != std::string::npos);
    CHECK(text->rfind("Parameters for KT3D\nSTART OF PARAMETERS:\n", 0) == 0);
    auto nocomment = write_par_text(kt3d, v, false);
    REQUIRE(nocomment.has_value());
    CHECK(nocomment->find("    -") == std::string::npos);
}
