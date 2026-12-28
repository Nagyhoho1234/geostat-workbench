// Bindings parsing (contract C5) against every schema, and "when" conditions.
#include "gslib_test_support.hpp"

#include "gw/gslib/roles.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace gw;
using namespace gw::gslib;
using nlohmann::json;

TEST_CASE("every schema's bindings parse, name existing fields and round-trip", "[gslib][roles]") {
    gw::gslib::ensure_qt_application();
    const auto files = list_operation_files(gwtest::schemas_dir());
    REQUIRE(files.size() >= 48);
    int with_variogram = 0;
    for (const auto& f : files) {
        INFO(f.filename().string());
        auto op = load_operation(f);
        REQUIRE(op.has_value());
        CHECK(op->backend == Backend::Gslib);
        const json enc = encode_bindings(op->bindings);
        auto again = parse_bindings(enc);
        REQUIRE(again.has_value());
        CHECK(encode_bindings(*again) == enc);
        if (op->bindings.variogram) ++with_variogram;
    }
    // 12 single-block + 5 indicator-nested + 2 coreg-fixed schemas.
    CHECK(with_variogram == 19);
}

TEST_CASE("bindings parser rejects unknown keys and malformed values", "[gslib][roles]") {
    auto code = [](const json& j) {
        auto r = parse_bindings(j);
        return r ? std::string() : std::string(detail_code(r.error()));
    };
    CHECK(code(json{{"nonsense", 1}}) == "gw.gslib.bad_binding");
    CHECK(code(json{{"data", {{"file", "datafl"}, {"colour", "x"}}}}) == "gw.gslib.bad_binding");
    CHECK(code(json{{"grid", {{"x", {"nx", "xmn"}}}}}) == "gw.gslib.bad_binding");
    CHECK(code(json{{"variogram", {{"shape", "gslib3d-2line"}, {"nst", "nst"}}}}) == "gw.gslib.bad_binding");
    CHECK(code(json{{"variogram", {{"shape", "round"}}}}) == "gw.gslib.bad_binding");
    CHECK(code(json{{"outputs", {{{"field", "outfl"}, {"kind", "realizations"}}}}}) == "gw.gslib.bad_binding");
    CHECK(code(json{{"outputs", {{{"field", "outfl"}, {"kind", "grid"}, {"when", "a =! 1"}}}}}) == "gw.gslib.bad_condition");
    CHECK(code(json{{"data", {{"file", "bad name"}}}}) == "gw.gslib.bad_binding");
    // Comment keys are accepted anywhere.
    CHECK(code(json{{"_note", "x"}, {"data", {{"_c", 1}, {"file", "datafl"}}}}).empty());
}

TEST_CASE("when conditions", "[gslib][roles]") {
    const json v = {{"itrans", 1}, {"koption", 0}, {"x", 2.5}};
    CHECK(*evaluate_condition("", v));
    CHECK(*evaluate_condition("itrans==1", v));
    CHECK_FALSE(*evaluate_condition("itrans == 0", v));
    CHECK(*evaluate_condition("koption<1 && x>=2.5", v));
    CHECK_FALSE(*evaluate_condition("koption<1 && x>2.5", v));
    CHECK(*evaluate_condition(" x != 3 ", v));
    CHECK(*evaluate_condition("x<=2.5&&itrans>0", v));
    auto unknown = evaluate_condition("missing==1", v);
    REQUIRE_FALSE(unknown.has_value());
    CHECK(detail_code(unknown.error()) == "gw.gslib.unknown_field");
    for (const char* bad : {"itrans=1", "==1", "itrans==", "itrans==1 || x>1", "itrans==1 &&", "1==itrans"}) {
        INFO(bad);
        auto r = evaluate_condition(bad, v);
        REQUIRE_FALSE(r.has_value());
        CHECK(detail_code(r.error()) == "gw.gslib.bad_condition");
    }
}
