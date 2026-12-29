#pragma once
// =============================================================================
//  gw/app/crs_tools.hpp — CRS text through PROJ (D47)
// =============================================================================
//  Turns what a user types or a file carries into a gw::Crs: "EPSG:23700" (or
//  a bare code), WKT1/WKT2, "+proj=..." strings. Built through Gridding
//  Studio's gs_crs (PROJ); without it (no gs_io in the build) "EPSG:n" is kept
//  as a code and WKT verbatim, other text is refused. Nothing is reprojected.
// =============================================================================
#include "gw/model/crs.hpp"
#include "gw/model/ids.hpp"

#include <string>
#include <string_view>

namespace gw::app {

// True when PROJ is built in (gs_crs).
[[nodiscard]] bool crs_tools_available() noexcept;

// "" or "none" → an empty Crs. Errors: InvalidArgument "gw.app.bad_crs" with
// PROJ's reason.
[[nodiscard]] Result<Crs> parse_crs(std::string_view text);

// A file's WKT as a Crs: name and EPSG code from PROJ when it can identify
// them; the WKT itself kept as read (an unreadable WKT is kept too, unnamed).
[[nodiscard]] Crs crs_from_wkt(std::string wkt);

// PROJ's equivalence (axis order of geographic CRSs ignored) when available,
// else gw::same_crs.
[[nodiscard]] bool crs_equivalent(const Crs&, const Crs&);

// WKT to embed in an exported file: the stored WKT, else the EPSG code's WKT2
// (through PROJ); "" for an empty Crs or when nothing can be built.
[[nodiscard]] std::string crs_export_wkt(const Crs&);

}  // namespace gw::app
