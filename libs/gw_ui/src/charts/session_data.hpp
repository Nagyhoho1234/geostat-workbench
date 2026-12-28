#pragma once
// =============================================================================
//  charts/session_data.hpp — session objects in the shapes WinGslib's chart
//  views consume (GeoEasData columns, nx×ny rasters, variogram series)
// =============================================================================
//  The views stay as imported; these converters are the only place that knows
//  both gw_model and the WinGslib data shapes.
// =============================================================================

#include "data/GeoEasData.h"
#include "gui/charts/VariogramChartView.h"

#include "gw/model/dataset.hpp"
#include "gw/model/experimental.hpp"
#include "gw/model/grid.hpp"
#include "gw/model/variogram.hpp"

#include <QString>
#include <QVector>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace gw::ui::charts {

// Columns of a dataset as a GeoEasData (variable names = column names, in the
// order given). Rows with NaN in any selected column are dropped, because the
// WinGslib views treat every row as valid. Unknown column indices are skipped.
[[nodiscard]] GeoEasData to_geoeas(const Dataset& data, const std::vector<std::size_t>& columns,
                                   const QString& title = {});
// All columns.
[[nodiscard]] GeoEasData to_geoeas(const Dataset& data);

// Column index of a role (first X/Y/Z, or the first Variable), if any.
[[nodiscard]] std::optional<std::size_t> role_column(const Dataset& data, ColumnRole role);

// ---- grid slices ------------------------------------------------------------------------
enum class SliceAxis { XY, XZ, YZ };   // plane shown: XY = constant z (a level), …

struct GridSlice {
    std::int64_t width = 0, height = 0;   // cells across (first axis) and up (second axis)
    double origin_u = 0, origin_v = 0;    // centre of the first cell along the two axes
    double step_u = 1, step_v = 1;
    std::vector<double> values;           // width*height, first axis fastest, NaN = no data
};

// Number of slices along the axis normal to the plane (nz for XY, ny for XZ, nx for YZ).
[[nodiscard]] std::int64_t slice_count(const GridDef& def, SliceAxis axis) noexcept;
// One plane of a band (def.cell_count() values, GSLIB order). Fails with
// InvalidArgument for a band of the wrong size or an index out of range.
[[nodiscard]] Result<GridSlice> extract_slice(const GridDef& def, std::span<const double> band,
                                              SliceAxis axis, std::int64_t index);
[[nodiscard]] Result<GridSlice> extract_slice(const GridDef& def, std::span<const float> band,
                                              SliceAxis axis, std::int64_t index);
// One-column GeoEasData ("value") in PixelMapChartView's x-fastest order.
[[nodiscard]] GeoEasData to_geoeas(const GridSlice& slice, const QString& name = QStringLiteral("value"));

// ---- variograms --------------------------------------------------------------------------
// One series per directional curve: (mean lag distance, value) for bins with pairs > 0.
// azimuth_angles: the Project setting the names follow (review UI L4, angle_display.hpp).
[[nodiscard]] QVector<VariogramChartView::Series> experimental_series(const ExperimentalVariogram& ev,
                                                                      bool azimuth_angles = true);
// Model curve along a direction (azimuth/dip in degrees, GSLIB convention),
// gamma at `samples` points from 0 to max_lag.
[[nodiscard]] VariogramChartView::Series model_series(const VariogramModel& model, double azimuth_deg,
                                                      double dip_deg, double max_lag, int samples,
                                                      const QString& name);
// The same along a unit vector (x east, y north, z up), e.g. a principal axis.
[[nodiscard]] VariogramChartView::Series model_series_along(const VariogramModel& model,
                                                            const std::array<double, 3>& unit, double max_lag,
                                                            int samples, const QString& name);
// Name of a curve: "<est> az 45 dip 0 (Cu)", or "<est> angle 45 CCW from E dip 0 (Cu)"
// when azimuth_angles is false (review UI L4).
[[nodiscard]] QString curve_name(const DirectionalCurve& curve, bool azimuth_angles = true);

}  // namespace gw::ui::charts
