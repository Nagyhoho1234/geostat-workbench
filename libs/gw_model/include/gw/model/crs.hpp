#pragma once
// =============================================================================
//  gw/model/crs.hpp — coordinate reference system of datasets and grids (D47)
// =============================================================================
//  A label, not a transformation: the Workbench never reprojects. Datasets and
//  grids carry the CRS their coordinates are in; results inherit the CRS of
//  their inputs (add_object / replace_object, gw/model/project.hpp), and a run
//  whose inputs disagree gets a warning note. The WKT (WKT2 when the CRS was
//  built through PROJ, else as read from the file) is authoritative; the EPSG
//  code and the name are for display and comparison. gw_model does not link
//  PROJ: parsing user text and identifying a WKT happen in gw_app
//  (gw/app/crs_tools.hpp).
// =============================================================================
#include <optional>
#include <string>

namespace gw {

struct Crs {
    std::string name;          // "ETRS89 / EOV"; "" = unnamed
    std::optional<int> epsg;   // authority code when known
    std::string wkt;           // WKT (WKT2 preferred); "" with an EPSG code = that code's definition

    [[nodiscard]] bool empty() const noexcept { return wkt.empty() && !epsg; }
    // "ETRS89 / EOV (EPSG:23700)", "EPSG:23700", "(unnamed CRS)" or "none".
    [[nodiscard]] std::string label() const;
    friend bool operator==(const Crs&, const Crs&) = default;
};

// Same CRS for the Workbench's checks: both empty; or both with an EPSG code and
// the codes equal; otherwise equal WKT after collapsing white space. (PROJ's
// equivalence test is gw::app::crs_equivalent; this one needs no PROJ.)
[[nodiscard]] bool same_crs(const Crs&, const Crs&);

}  // namespace gw
