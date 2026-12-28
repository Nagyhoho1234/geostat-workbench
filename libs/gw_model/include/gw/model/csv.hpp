#pragma once
// =============================================================================
//  gw/model/csv.hpp — delimited text (CSV) import of point data
// =============================================================================
//  The second point-file path next to the GeoEAS codec (geoeas.hpp): a CSV,
//  semicolon or tab separated file is parsed into a geoeas::Table, so the
//  dataset is built by the same geoeas::to_dataset (X/Y/Z and Variable roles)
//  as the GeoEAS import. Used by the GUI (Data > Import CSV…) and by
//  `gwb data import-csv`.
//
//  Parsing rules:
//    * delimiter: comma, semicolon, tab or runs of blanks; Auto picks the
//      character with the same non-zero count on the first lines (outside
//      quotes), preferring tab, then semicolon, then comma; none = blanks;
//    * fields may be quoted with "…" ("" inside a quoted field is one quote;
//      a quoted field may hold the delimiter or a line break);
//    * decimal point '.' or ','; Auto chooses ',' when the delimiter is not a
//      comma and some value is written like 1,5 with no value like 1.5;
//    * header row: Auto = the first row has a non-empty field that is not a
//      number and not a missing token; without a header the columns are named
//      col1, col2, …;
//    * missing values: a field equal (after trimming, case-insensitive) to one
//      of the tokens, or numerically equal to a token that is a number, reads
//      as NaN; an empty field is always missing;
//    * a column with a value that is neither a number nor a missing token is a
//      text column: it is left out of the table and listed in text_columns;
//    * a UTF-8 byte-order mark is skipped; blank lines are skipped; a row with
//      fewer fields is padded with NaN, extra fields are an error.
// =============================================================================

#include "gw/model/dataset.hpp"
#include "gw/model/geoeas.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw::csv {

enum class Delimiter : std::uint8_t { Auto, Comma, Semicolon, Tab, Whitespace };
enum class DecimalPoint : std::uint8_t { Auto, Dot, Comma };

[[nodiscard]] std::string_view delimiter_name(Delimiter) noexcept;          // "auto", "comma", …
[[nodiscard]] std::optional<Delimiter> delimiter_from_name(std::string_view) noexcept;   // also ",", ";", "tab", "space"
[[nodiscard]] std::string_view decimal_name(DecimalPoint) noexcept;         // "auto", "dot", "comma"
[[nodiscard]] std::optional<DecimalPoint> decimal_from_name(std::string_view) noexcept;  // also ".", ","

struct ReadOptions {
    Delimiter delimiter = Delimiter::Auto;
    DecimalPoint decimal = DecimalPoint::Auto;
    std::optional<bool> header;                    // nullopt = detect
    std::vector<std::string> missing = {"NA", "N/A", "NaN", "null", "-999"};
    std::size_t skip_lines = 0;                    // lines skipped before the header / first row
};

struct Parsed {
    geoeas::Table table;                           // numeric columns only; title = ""
    Delimiter delimiter = Delimiter::Comma;        // as used (never Auto)
    DecimalPoint decimal = DecimalPoint::Dot;      // as used (never Auto)
    bool header = false;                           // as used
    std::vector<std::string> text_columns;         // left out (non-numeric values)
    std::size_t missing_cells = 0;                 // fields read as NaN
};

[[nodiscard]] Result<Parsed> parse(std::string_view text, const ReadOptions& = {});
[[nodiscard]] Result<Parsed> read(const std::filesystem::path&, const ReadOptions& = {});

// Coordinate columns guessed from header names (x/east…, y/north…, z/elev/depth…);
// without a match on X and Y and with >= 3 columns: the first two columns.
struct DetectedColumns {
    std::optional<std::size_t> x, y, z;
};
[[nodiscard]] DetectedColumns detect_coordinates(const std::vector<std::string>& names);

// Index of a column by name (case-insensitive) or by 1-based number ("3").
[[nodiscard]] std::optional<std::size_t> find_column(const std::vector<std::string>& names, std::string_view key);

// Builds the dataset: X/Y from the spec or detected (required), Z from the
// spec or none, variables from the spec or every other column. The name
// defaults to the file stem for read_points.
[[nodiscard]] Result<Dataset> to_dataset(const Parsed&, const geoeas::PointSpec&);
[[nodiscard]] Result<Dataset> read_points(const std::filesystem::path&, geoeas::PointSpec, const ReadOptions& = {});

}  // namespace gw::csv
