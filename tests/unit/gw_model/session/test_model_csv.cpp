// CSV point import: delimiter / decimal / header detection, quotes, missing
// tokens, text columns, coordinate detection, dataset roles.
#include "test_support.hpp"

#include "gw/model/csv.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>

using namespace gw;
namespace fs = std::filesystem;

TEST_CASE("csv: comma file with header, auto detection", "[csv]") {
    const char* text =
        "X,Y,Cu,Pb\n"
        "1.5,2,0.3,10\n"
        "3,4.25,NA,20\n"
        "\n"
        "5,6,0.5,\n";
    auto p = csv::parse(text);
    REQUIRE(p);
    CHECK(p->delimiter == csv::Delimiter::Comma);
    CHECK(p->decimal == csv::DecimalPoint::Dot);
    CHECK(p->header);
    CHECK(p->table.names == std::vector<std::string>{"X", "Y", "Cu", "Pb"});
    REQUIRE(p->table.rows() == 3);
    CHECK(p->table.columns[0][0] == 1.5);
    CHECK(p->table.columns[1][1] == 4.25);
    CHECK(std::isnan(p->table.columns[2][1]));
    CHECK(std::isnan(p->table.columns[3][2]));
    CHECK(p->missing_cells == 2);
}

TEST_CASE("csv: semicolon + decimal comma (European export)", "[csv]") {
    const char* text =
        "\xEF\xBB\xBF" "Easting;Northing;Elev;Au\r\n"
        "100,5;200,25;10;1,5\r\n"
        "101;201;11;-999\r\n";
    auto p = csv::parse(text);
    REQUIRE(p);
    CHECK(p->delimiter == csv::Delimiter::Semicolon);
    CHECK(p->decimal == csv::DecimalPoint::Comma);
    CHECK(p->table.names.front() == "Easting");
    CHECK(p->table.columns[0][0] == 100.5);
    CHECK(p->table.columns[3][0] == 1.5);
    CHECK(std::isnan(p->table.columns[3][1]));   // default missing token -999

    auto det = csv::detect_coordinates(p->table.names);
    CHECK(det.x == 0u);
    CHECK(det.y == 1u);
    CHECK(det.z == 2u);
}

TEST_CASE("csv: tab and whitespace delimiters, no header", "[csv]") {
    auto t = csv::parse("1\t2\t3\n4\t5\t6\n");
    REQUIRE(t);
    CHECK(t->delimiter == csv::Delimiter::Tab);
    CHECK_FALSE(t->header);
    CHECK(t->table.names == std::vector<std::string>{"col1", "col2", "col3"});
    CHECK(t->table.columns[2][1] == 6.0);

    auto w = csv::parse("  x   y  v\n 1  2   3.5D+01\n 4 5 6\n");
    REQUIRE(w);
    CHECK(w->delimiter == csv::Delimiter::Whitespace);
    CHECK(w->header);
    CHECK(w->table.columns[2][0] == 35.0);
}

TEST_CASE("csv: quoted fields, text columns, explicit options", "[csv]") {
    const char* text =
        "\"id\",\"X, m\",\"Y\",\"note\",\"V\"\n"
        "\"A1\",1,2,\"says \"\"hi\"\", ok\",3\n"
        "\"A2\",4,5,\"two\nlines\",6\n";
    auto p = csv::parse(text);
    REQUIRE(p);
    CHECK(p->delimiter == csv::Delimiter::Comma);
    CHECK(p->text_columns == std::vector<std::string>{"id", "note"});
    CHECK(p->table.names == std::vector<std::string>{"X, m", "Y", "V"});
    REQUIRE(p->table.rows() == 2);
    CHECK(p->table.columns[2][1] == 6.0);

    csv::ReadOptions o;
    o.delimiter = csv::Delimiter::Semicolon;
    o.decimal = csv::DecimalPoint::Dot;
    o.header = false;
    o.missing = {"x"};
    o.skip_lines = 1;
    auto q = csv::parse("comment line\n1.5;x;3\n", o);
    REQUIRE(q);
    CHECK_FALSE(q->header);
    CHECK(q->table.columns[0][0] == 1.5);
    CHECK(std::isnan(q->table.columns[1][0]));

    o.delimiter = csv::Delimiter::Comma;
    o.decimal = csv::DecimalPoint::Comma;
    CHECK_FALSE(csv::parse("1,2\n", o));
}

TEST_CASE("csv: errors", "[csv]") {
    CHECK_FALSE(csv::parse(""));
    CHECK_FALSE(csv::parse("a,b\n1,2,3\n"));            // more fields than the header
    CHECK_FALSE(csv::parse("a,b\n\"open,1\n"));         // unterminated quote
    CHECK_FALSE(csv::parse("a,b\nx,y\n"));              // no numeric column
}

TEST_CASE("csv: dataset roles like the GeoEAS import", "[csv]") {
    gwtest::TempDir tmp("csv_dataset");
    const fs::path dir = tmp.path();
    const fs::path file = dir / "samples.csv";
    {
        std::ofstream out(file, std::ios::binary);
        out << "Sample;Cu;North;East;Depth\nS1;0,5;200;100;5\nS2;0,7;210;110;6\n";
    }
    geoeas::PointSpec spec;
    auto ds = csv::read_points(file, spec);
    REQUIRE(ds);
    CHECK(ds->name == "samples");
    CHECK(ds->columns.size() == 4);   // Sample is a text column
    CHECK(ds->roles.at(ColumnRole::X) == std::vector<std::size_t>{2});
    CHECK(ds->roles.at(ColumnRole::Y) == std::vector<std::size_t>{1});
    CHECK_FALSE(ds->roles.contains(ColumnRole::Z));   // Z only when chosen
    CHECK(ds->roles.at(ColumnRole::Variable) == std::vector<std::size_t>{0, 3});

    auto names = csv::read(file)->table.names;
    spec.x = csv::find_column(names, "east");
    spec.y = csv::find_column(names, "2");
    spec.z = csv::find_column(names, "Depth");
    spec.variables = {*csv::find_column(names, "Cu"), *spec.x};   // a coordinate listed as variable is dropped
    spec.name = "copper";
    auto ds2 = csv::read_points(file, spec);
    REQUIRE(ds2);
    CHECK(ds2->name == "copper");
    CHECK(ds2->roles.at(ColumnRole::Y) == std::vector<std::size_t>{1});
    CHECK(ds2->roles.at(ColumnRole::Z) == std::vector<std::size_t>{3});
    CHECK(ds2->roles.at(ColumnRole::Variable) == std::vector<std::size_t>{0});
    CHECK(ds2->is3d());

    spec.y = spec.x;
    CHECK_FALSE(csv::read_points(file, spec));
    CHECK_FALSE(csv::find_column(names, "nope"));
    CHECK_FALSE(csv::read_points(dir / "missing.csv", {}));
}

TEST_CASE("csv: a Z-named column that is the only non-coordinate column stays a variable (D-14)", "[csv]") {
    auto d = csv::detect_coordinates({"x", "y", "elevation"});
    CHECK(d.x == 0u);
    CHECK(d.y == 1u);
    CHECK_FALSE(d.z.has_value());
    d = csv::detect_coordinates({"x", "y", "z", "Au"});
    CHECK(d.z == 2u);
}

// N-19: headerless decimal-comma lines have more commas than semicolons; the
// semicolon is still the delimiter.
TEST_CASE("csv: headerless semicolon file with decimal commas (N-19)", "[csv]") {
    auto p = csv::parse("1,5;2,5;3,5\n4,5;5,5;6,5\n");
    REQUIRE(p);
    CHECK(p->delimiter == csv::Delimiter::Semicolon);
    CHECK(p->decimal == csv::DecimalPoint::Comma);
    REQUIRE(p->table.columns.size() == 3);
    CHECK(p->table.columns[0][0] == 1.5);
    CHECK(p->table.columns[2][1] == 6.5);
}

// N-20: an absurd column number is "not found", not an uncaught exception.
TEST_CASE("csv: find_column with an out-of-range number (N-20)", "[csv]") {
    const std::vector<std::string> names{"X", "Y", "Cu"};
    CHECK(csv::find_column(names, "3") == std::size_t{2});
    CHECK_FALSE(csv::find_column(names, "99999999999999999999999"));
    CHECK_FALSE(csv::find_column(names, "0"));
}

// N-50: gaps in a text column that is dropped are not counted as missing cells.
TEST_CASE("csv: missing cells of dropped text columns are not counted (N-50)", "[csv]") {
    auto p = csv::parse("X,Y,Name,Cu\n1,2,a,0.5\n3,4,,NA\n5,6,c,0.7\n");
    REQUIRE(p);
    CHECK(p->text_columns == std::vector<std::string>{"Name"});
    CHECK(p->missing_cells == 1);
}

// N-49 (csv side): a file name outside the ANSI code page names the dataset.
TEST_CASE("csv: dataset name from a non-ANSI file name", "[csv][unicode]") {
    gwtest::TempDir tmp("csv_unicode");
    const auto path = tmp.path() / fs::path(u8"Δείγμα_ő.csv");
    std::ofstream(path) << "X,Y,Cu\n1,2,3\n4,5,6\n";
    auto ds = csv::read_points(path, {});
    REQUIRE(ds);
    CHECK(ds->name == std::string(reinterpret_cast<const char*>(u8"Δείγμα_ő")));
}
