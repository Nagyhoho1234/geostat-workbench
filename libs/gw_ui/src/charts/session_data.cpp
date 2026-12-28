#include "charts/session_data.hpp"

#include "gw/ui/shell/angle_display.hpp"

#include <cmath>
#include <numbers>

namespace gw::ui::charts {

GeoEasData to_geoeas(const Dataset& data, const std::vector<std::size_t>& columns, const QString& title) {
    GeoEasData g;
    g.title = title.isEmpty() ? QString::fromStdString(data.name) : title;
    std::vector<const Column*> cols;
    for (std::size_t c : columns) {
        if (c >= data.columns.size()) continue;
        cols.push_back(&data.columns[c]);
        g.variableNames << QString::fromStdString(data.columns[c].name);
    }
    const std::size_t n = data.row_count();
    g.rows.reserve(static_cast<qsizetype>(n));
    for (std::size_t r = 0; r < n; ++r) {
        QVector<double> row;
        row.reserve(static_cast<qsizetype>(cols.size()));
        bool ok = true;
        for (const Column* c : cols) {
            const double v = r < c->values.size() ? c->values[r] : std::nan("");
            if (std::isnan(v)) { ok = false; break; }
            row << v;
        }
        if (ok) g.rows << row;
    }
    return g;
}

GeoEasData to_geoeas(const Dataset& data) {
    std::vector<std::size_t> all(data.columns.size());
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = i;
    return to_geoeas(data, all);
}

std::optional<std::size_t> role_column(const Dataset& data, ColumnRole role) {
    auto it = data.roles.find(role);
    if (it == data.roles.end() || it->second.empty()) return std::nullopt;
    return it->second.front();
}

// ---- grid slices ------------------------------------------------------------------------

std::int64_t slice_count(const GridDef& def, SliceAxis axis) noexcept {
    switch (axis) {
        case SliceAxis::XY: return def.nz;
        case SliceAxis::XZ: return def.ny;
        case SliceAxis::YZ: return def.nx;
    }
    return 0;
}

namespace {
template <class T>
Result<GridSlice> extract(const GridDef& def, std::span<const T> band, SliceAxis axis, std::int64_t index) {
    if (static_cast<std::int64_t>(band.size()) != def.cell_count())
        return make_gw_error(gs::core::ErrorCode::InvalidArgument, "gw.ui.bad_band",
                             "band size does not match the grid definition");
    if (index < 0 || index >= slice_count(def, axis))
        return make_gw_error(gs::core::ErrorCode::InvalidArgument, "gw.ui.bad_slice", "slice index out of range");
    GridSlice s;
    switch (axis) {
        case SliceAxis::XY:
            s.width = def.nx; s.height = def.ny;
            s.origin_u = def.xmn; s.origin_v = def.ymn; s.step_u = def.xsiz; s.step_v = def.ysiz;
            break;
        case SliceAxis::XZ:
            s.width = def.nx; s.height = def.nz;
            s.origin_u = def.xmn; s.origin_v = def.zmn; s.step_u = def.xsiz; s.step_v = def.zsiz;
            break;
        case SliceAxis::YZ:
            s.width = def.ny; s.height = def.nz;
            s.origin_u = def.ymn; s.origin_v = def.zmn; s.step_u = def.ysiz; s.step_v = def.zsiz;
            break;
    }
    s.values.resize(static_cast<std::size_t>(s.width * s.height));
    for (std::int64_t v = 0; v < s.height; ++v) {
        for (std::int64_t u = 0; u < s.width; ++u) {
            std::int64_t ix = 0, iy = 0, iz = 0;
            switch (axis) {
                case SliceAxis::XY: ix = u; iy = v; iz = index; break;
                case SliceAxis::XZ: ix = u; iy = index; iz = v; break;
                case SliceAxis::YZ: ix = index; iy = u; iz = v; break;
            }
            s.values[static_cast<std::size_t>(u + s.width * v)] =
                static_cast<double>(band[static_cast<std::size_t>(def.index(ix, iy, iz))]);
        }
    }
    return s;
}
}  // namespace

Result<GridSlice> extract_slice(const GridDef& def, std::span<const double> band, SliceAxis axis,
                                std::int64_t index) {
    return extract(def, band, axis, index);
}

Result<GridSlice> extract_slice(const GridDef& def, std::span<const float> band, SliceAxis axis,
                                std::int64_t index) {
    return extract(def, band, axis, index);
}

GeoEasData to_geoeas(const GridSlice& slice, const QString& name) {
    GeoEasData g;
    g.title = name;
    g.variableNames << name;
    g.rows.reserve(static_cast<qsizetype>(slice.values.size()));
    for (double v : slice.values) g.rows << QVector<double>{v};
    return g;
}

// ---- variograms --------------------------------------------------------------------------

namespace {
QString estimator_name(Estimator e) {
    switch (e) {
        case Estimator::Semivariogram: return QStringLiteral("semivariogram");
        case Estimator::CrossSemivariogram: return QStringLiteral("cross semivariogram");
        case Estimator::Covariance: return QStringLiteral("covariance");
        case Estimator::Correlogram: return QStringLiteral("correlogram");
        case Estimator::GeneralRelative: return QStringLiteral("general relative");
        case Estimator::PairwiseRelative: return QStringLiteral("pairwise relative");
        case Estimator::Logarithmic: return QStringLiteral("logarithmic");
        case Estimator::Madogram: return QStringLiteral("madogram");
        case Estimator::Indicator: return QStringLiteral("indicator");
        case Estimator::StandardizedSemivariogram: return QStringLiteral("standardized");
    }
    return {};
}
}  // namespace

QString curve_name(const DirectionalCurve& c, bool azimuth_angles) {
    QString vars = QString::fromStdString(c.head);
    if (c.tail != c.head) vars += QStringLiteral("–") + QString::fromStdString(c.tail);
    QString name = QStringLiteral("%1 %2 dip %3")
                       .arg(estimator_name(c.est))
                       .arg(angleText(azimuth_angles, c.dir.azimuth))
                       .arg(c.dir.dip, 0, 'g', 4);
    if (c.est == Estimator::Indicator) name += QStringLiteral(" cutoff %1").arg(c.cutoff, 0, 'g', 6);
    if (!vars.isEmpty()) name += QStringLiteral(" (%1)").arg(vars);
    return name;
}

QVector<VariogramChartView::Series> experimental_series(const ExperimentalVariogram& ev, bool azimuth_angles) {
    QVector<VariogramChartView::Series> out;
    for (const DirectionalCurve& c : ev.curves) {
        VariogramChartView::Series s;
        s.name = curve_name(c, azimuth_angles);
        for (const LagBin& b : c.lags) {
            if (b.pairs <= 0 || !std::isfinite(b.value)) continue;
            const double d = b.mean_distance > 0 ? b.mean_distance : b.lag_center;
            s.points << QPointF(d, b.value);
        }
        out << s;
    }
    return out;
}

VariogramChartView::Series model_series(const VariogramModel& model, double azimuth_deg, double dip_deg,
                                        double max_lag, int samples, const QString& name) {
    constexpr double deg = std::numbers::pi / 180.0;
    // GSLIB gamv direction: (sin az cos dip, cos az cos dip, sin dip), z up.
    return model_series_along(model,
                              {std::sin(azimuth_deg * deg) * std::cos(dip_deg * deg),
                               std::cos(azimuth_deg * deg) * std::cos(dip_deg * deg), std::sin(dip_deg * deg)},
                              max_lag, samples, name);
}

VariogramChartView::Series model_series_along(const VariogramModel& model, const std::array<double, 3>& unit,
                                              double max_lag, int samples, const QString& name) {
    VariogramChartView::Series s;
    s.name = name;
    s.model = true;
    if (samples < 2 || !(max_lag > 0)) return s;
    const double ux = unit[0], uy = unit[1], uz = unit[2];
    for (int i = 0; i < samples; ++i) {
        const double h = max_lag * static_cast<double>(i) / static_cast<double>(samples - 1);
        // gamma(0) = 0 but the nugget shows as a jump: start just after 0.
        const double hh = i == 0 ? max_lag * 1e-9 : h;
        s.points << QPointF(h, model.gamma(ux * hh, uy * hh, uz * hh));
    }
    return s;
}

}  // namespace gw::ui::charts
