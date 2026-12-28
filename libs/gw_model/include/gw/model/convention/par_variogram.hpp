#pragma once
// =============================================================================
//  gw/model/convention/par_variogram.hpp — contract C3 (contracts-v2): read/write the variogram blocks of GSLIB .par files in
//  the four shapes found in the schemas (docs/plan.md §2.4):
//
//    gslib3d-2line     nst c0 / per structure: it cc ang1 ang2 ang3 / aa aa1 aa2
//    gslib2d-1line     nst c0 / per structure: it cc ang aa a2            (kb2d)
//    indicator-nested  per cutoff: one gslib3d-2line block               (ik3d, sisim…)
//    coreg-fixed       i j / gslib3d-2line block, twice (secondary, residual)  (cokb3d MM2)
//
//  Two representations are offered:
//    * "values": nlohmann::json objects shaped like the WinGslib form values
//      (scalars plus repeat-group arrays of item objects), with field names
//      taken from the schema binding (`item_fields`);
//    * text lines exactly as GSLIB's list-directed reads consume them.
//
//  Part of contract C3 since contracts-v2 (E21; promoted from src/convention/
//  so the binder, WS8, can include it).
// =============================================================================

#include "gw/model/convention/convert.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gw::convention::par {

enum class Shape : std::uint8_t { Gslib3d2Line, Gslib2d1Line, IndicatorNested, CoregFixed };
[[nodiscard]] std::string_view shape_name(Shape) noexcept;   // "gslib3d-2line", …
[[nodiscard]] std::optional<Shape> shape_from_name(std::string_view) noexcept;

// Field names of one variogram block (binding keys "nst", "nugget",
// "structures" and the optional "item_fields" map).
struct FieldNames {
    std::string nst = "nst";
    std::string c0 = "c0";
    std::string structures = "structures";
    // Item fields. For gslib2d-1line only it, cc, ang1 (→ "ang"), aa, aa1 (→ "a2") are used.
    std::string it = "it", cc = "cc", ang1 = "ang1", ang2 = "ang2", ang3 = "ang3";
    std::string aa = "aa", aa1 = "aa1", aa2 = "aa2";

    [[nodiscard]] static FieldNames gslib3d() { return {}; }
    [[nodiscard]] static FieldNames gslib2d();   // kb2d: it cc ang aa a2
    [[nodiscard]] static FieldNames cokb3d_secondary();  // secNst, secC0, secondaryStructures
    [[nodiscard]] static FieldNames cokb3d_residual();   // residNst, residC0, residualStructures
};

// cokb3d (MM2 branch): two fixed blocks, each preceded by its "i j" line.
struct CoregFixed {
    int sec_i = 2, sec_j = 2;
    GslibModel secondary;
    int resid_i = 1, resid_j = 1;
    GslibModel residual;
};

// ---- values (form/QVariantMap-shaped JSON) ------------------------------------------
// shape must be Gslib3d2Line or Gslib2d1Line.
[[nodiscard]] Result<nlohmann::json> to_values(const GslibModel&, Shape, const FieldNames& = {});
[[nodiscard]] Result<GslibModel> from_values(const nlohmann::json&, Shape, const FieldNames& = {});
// indicator-nested: {"<group>": [ {nst, c0, structures:[…]}, … ]}
[[nodiscard]] nlohmann::json to_values(const std::vector<GslibModel>&, const FieldNames& = {},
                                       std::string_view group = "thresholds");
[[nodiscard]] Result<std::vector<GslibModel>> indicator_from_values(const nlohmann::json&, const FieldNames& = {},
                                                                    std::string_view group = "thresholds");
// coreg-fixed: secI, secJ, secNst, secC0, secondaryStructures, residI, residJ, residNst, residC0,
// residualStructures.
[[nodiscard]] nlohmann::json to_values(const CoregFixed&);
[[nodiscard]] Result<CoregFixed> coreg_from_values(const nlohmann::json&);

// ---- text lines -----------------------------------------------------------------------
// Each line carries a GSLIB-style trailing comment; readers ignore everything
// after the values a list-directed READ consumes, accept ',' separators and
// Fortran 'D' exponents.
[[nodiscard]] std::vector<std::string> write_lines(const GslibModel&, Shape);  // 3d-2line or 2d-1line
[[nodiscard]] std::vector<std::string> write_lines(const std::vector<GslibModel>&);  // indicator-nested
[[nodiscard]] std::vector<std::string> write_lines(const CoregFixed&);

// Readers start at lines[pos] and advance pos past the block.
[[nodiscard]] Result<GslibModel> read_lines(std::span<const std::string> lines, std::size_t& pos, Shape);
[[nodiscard]] Result<std::vector<GslibModel>> read_indicator_lines(std::span<const std::string> lines,
                                                                   std::size_t& pos, std::size_t ncut);
[[nodiscard]] Result<CoregFixed> read_coreg_lines(std::span<const std::string> lines, std::size_t& pos);

}  // namespace gw::convention::par
