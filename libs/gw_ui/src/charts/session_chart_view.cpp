#include "charts/session_chart_view.hpp"

#include "charts/cross_validation_view.hpp"
#include "charts/grid_slice_view.hpp"
#include "gw/ui/shell/angle_display.hpp"

#include "gui/charts/BivariatePlotChartView.h"
#include "gui/charts/HistogramChartView.h"
#include "gui/charts/LocationMapChartView.h"
#include "gui/charts/ProbabilityChartView.h"
#include "gui/charts/QuantileChartView.h"
#include "gui/charts/ScatterChartView.h"
#include "gui/charts/VariogramChartView.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gw::ui::charts {

QString chart_name(ChartKind k) {
    switch (k) {
        case ChartKind::Histogram: return QObject::tr("Histogram");
        case ChartKind::Probability: return QObject::tr("Probability plot");
        case ChartKind::QQ: return QObject::tr("Q-Q plot");
        case ChartKind::PP: return QObject::tr("P-P plot");
        case ChartKind::Scatter: return QObject::tr("Scatter plot");
        case ChartKind::Bivariate: return QObject::tr("Bivariate plot");
        case ChartKind::LocationMap: return QObject::tr("Location map");
        case ChartKind::GridSlice: return QObject::tr("Grid slice");
        case ChartKind::Variogram: return QObject::tr("Variogram plot");
    }
    return {};
}

QVector<ChartKind> charts_for(ObjectKind k) {
    switch (k) {
        case ObjectKind::Dataset:
            return {ChartKind::Histogram, ChartKind::Probability, ChartKind::LocationMap, ChartKind::Scatter,
                    ChartKind::Bivariate, ChartKind::QQ, ChartKind::PP};
        case ObjectKind::Grid:
            return {ChartKind::GridSlice, ChartKind::Histogram, ChartKind::Probability};
        case ObjectKind::GridStack:
        case ObjectKind::VariogramMap:
            return {ChartKind::GridSlice};
        case ObjectKind::ExperimentalVariogram:
        case ObjectKind::VariogramModel:
            return {ChartKind::Variogram};
        case ObjectKind::CrossValidation:
            return {ChartKind::Scatter};
        default:
            return {};
    }
}

int column_count(ChartKind k) {
    switch (k) {
        case ChartKind::Histogram:
        case ChartKind::Probability: return 1;
        case ChartKind::QQ:
        case ChartKind::PP:
        case ChartKind::Scatter:
        case ChartKind::Bivariate: return 2;
        case ChartKind::LocationMap: return 3;
        default: return 0;
    }
}

namespace {

// Default columns of a dataset chart, from the column roles.
std::vector<std::size_t> default_columns(const Dataset& ds, ChartKind k) {
    std::vector<std::size_t> vars;
    if (auto it = ds.roles.find(ColumnRole::Variable); it != ds.roles.end()) vars = it->second;
    if (vars.empty()) {
        for (std::size_t i = 0; i < ds.columns.size(); ++i) {
            bool coord = false;
            for (ColumnRole r : {ColumnRole::X, ColumnRole::Y, ColumnRole::Z})
                if (role_column(ds, r) == i) coord = true;
            if (!coord) vars.push_back(i);
        }
    }
    if (vars.empty())
        for (std::size_t i = 0; i < ds.columns.size(); ++i) vars.push_back(i);
    auto var = [&](std::size_t n) { return vars.empty() ? 0 : vars[std::min(n, vars.size() - 1)]; };
    switch (column_count(k)) {
        case 1: return {var(0)};
        case 2:
            if (vars.size() >= 2) return {var(0), var(1)};
            if (auto x = role_column(ds, ColumnRole::X); x && k != ChartKind::QQ && k != ChartKind::PP)
                return {*x, var(0)};
            return {var(0), var(0)};
        case 3: {
            const auto x = role_column(ds, ColumnRole::X), y = role_column(ds, ColumnRole::Y);
            return {x.value_or(0), y.value_or(std::min<std::size_t>(1, ds.columns.size() - 1)), var(0)};
        }
        default: return {};
    }
}

GeoEasData values_column(const std::vector<double>& v, const QString& name) {
    GeoEasData g;
    g.title = name;
    g.variableNames << name;
    for (double x : v)
        if (std::isfinite(x)) g.rows << QVector<double>{x};
    return g;
}

}  // namespace

SessionChartView::SessionChartView(Project& project, QWidget* parent) : QWidget(parent), project_(project) {
    auto* layout = new QVBoxLayout(this);
    auto* bar = new QHBoxLayout();
    kind_box_ = new QComboBox(this);
    bar->addWidget(kind_box_);
    for (int i = 0; i < 3; ++i) {
        col_labels_[i] = new QLabel(this);
        col_boxes_[i] = new QComboBox(this);
        bar->addWidget(col_labels_[i]);
        bar->addWidget(col_boxes_[i]);
        connect(col_boxes_[i], &QComboBox::currentIndexChanged, this, [this, i](int idx) {
            if (updating_ || idx < 0 || static_cast<std::size_t>(i) >= columns_.size()) return;
            columns_[static_cast<std::size_t>(i)] = static_cast<std::size_t>(col_boxes_[i]->itemData(idx).toULongLong());
            draw();
        });
    }
    bar->addStretch();
    layout->addLayout(bar);
    message_ = new QLabel(this);
    message_->setWordWrap(true);
    message_->setVisible(false);
    layout->addWidget(message_);
    body_ = new QVBoxLayout();
    layout->addLayout(body_, 1);

    connect(kind_box_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (updating_ || idx < 0 || !source_) return;
        showObject(*source_, static_cast<ChartKind>(kind_box_->itemData(idx).toInt()));
    });
    subscription_ = project_.subscribe([this](std::span<const ChangeEvent> ev) { onProjectEvents(ev); });
    rebuildPickers();
}

SessionChartView::~SessionChartView() {
    if (subscription_ >= 0) project_.unsubscribe(subscription_);
}

QString SessionChartView::message() const { return message_->text(); }

void SessionChartView::setMessage(const QString& m) {
    message_->setText(m);
    message_->setVisible(!m.isEmpty());
}

void SessionChartView::replaceChart(QWidget* w) {
    if (chart_) {
        body_->removeWidget(chart_);
        delete chart_;
    }
    chart_ = w;
    if (chart_) body_->addWidget(chart_, 1);
}

bool SessionChartView::showObject(ObjectId id, std::optional<ChartKind> kind) {
    source_ = id;
    const auto info = project_.info(id);
    const QVector<ChartKind> kinds = info ? charts_for(info->kind) : QVector<ChartKind>{};
    if (kinds.isEmpty()) {
        kind_.reset();
        columns_.clear();
        replaceChart(nullptr);
        rebuildPickers();
        setMessage(info ? tr("No chart for this kind of object") : tr("Unknown object"));
        return false;
    }
    const ChartKind k = kind.value_or(kinds.front());
    if (!kinds.contains(k)) {
        setMessage(tr("%1 cannot show this object").arg(chart_name(k)));
        return false;
    }
    const bool kind_changed = kind_ != k;
    kind_ = k;
    if (const auto* ds = project_.get(Ref<Dataset>{id}); ds && (kind_changed || columns_.empty()))
        columns_ = default_columns(*ds, k);
    else if (!project_.get(Ref<Dataset>{id}))
        columns_.clear();
    replaceChart(nullptr);
    rebuildPickers();
    draw();
    return message().isEmpty();
}

void SessionChartView::setColumns(std::vector<std::size_t> columns) {
    columns_ = std::move(columns);
    rebuildPickers();
    draw();
}

void SessionChartView::refresh() { draw(); }

void SessionChartView::rebuildPickers() {
    updating_ = true;
    kind_box_->clear();
    if (source_) {
        if (auto info = project_.info(*source_))
            for (ChartKind k : charts_for(info->kind)) kind_box_->addItem(chart_name(k), static_cast<int>(k));
    }
    if (kind_) kind_box_->setCurrentIndex(kind_box_->findData(static_cast<int>(*kind_)));
    kind_box_->setVisible(kind_box_->count() > 1);

    const Dataset* ds = source_ ? project_.get(Ref<Dataset>{*source_}) : nullptr;
    const int n = (ds && kind_) ? column_count(*kind_) : 0;
    static const char* names2[] = {"X", "Y"};
    static const char* names3[] = {"X", "Y", "Value"};
    for (int i = 0; i < 3; ++i) {
        const bool on = i < n;
        col_labels_[i]->setVisible(on);
        col_boxes_[i]->setVisible(on);
        col_boxes_[i]->clear();
        if (!on) continue;
        col_labels_[i]->setText(n == 1 ? tr("Column") : QLatin1String(n == 2 ? names2[i] : names3[i]));
        for (std::size_t c = 0; c < ds->columns.size(); ++c)
            col_boxes_[i]->addItem(QString::fromStdString(ds->columns[c].name), static_cast<qulonglong>(c));
        if (static_cast<std::size_t>(i) < columns_.size())
            col_boxes_[i]->setCurrentIndex(col_boxes_[i]->findData(static_cast<qulonglong>(columns_[static_cast<std::size_t>(i)])));
    }
    updating_ = false;
}

void SessionChartView::draw() {
    setMessage({});
    if (!source_ || !kind_) return;
    const ObjectValue* value = project_.find(*source_);
    if (!value) {
        replaceChart(nullptr);
        setMessage(tr("The object was removed from the project"));
        return;
    }
    const QString objName = QString::fromStdString(project_.name_of(*source_));

    if (*kind_ == ChartKind::GridSlice) {
        auto* view = qobject_cast<GridSliceView*>(chart_);
        if (view && view->source() == source_) {
            view->refresh();
        } else {
            view = new GridSliceView(project_, this);
            replaceChart(view);
            view->setSource(*source_);
        }
        setMessage(view->errorText());
        return;
    }

    if (const auto* ds = std::get_if<Dataset>(value)) {
        if (columns_.size() < static_cast<std::size_t>(column_count(*kind_))) {
            setMessage(tr("Pick the columns to plot"));
            return;
        }
        const GeoEasData geo = to_geoeas(*ds, columns_, objName);
        if (geo.variableNames.size() < column_count(*kind_)) {
            setMessage(tr("Column out of range"));
            return;
        }
        switch (*kind_) {
            case ChartKind::Histogram: { auto* v = new HistogramChartView(this); replaceChart(v); v->setData(geo, 0); break; }
            case ChartKind::Probability: { auto* v = new ProbabilityChartView(this); replaceChart(v); v->setData(geo, 0); break; }
            case ChartKind::QQ: { auto* v = new QuantileChartView(this); replaceChart(v); v->setData(geo, 0, 1, false); break; }
            case ChartKind::PP: { auto* v = new QuantileChartView(this); replaceChart(v); v->setData(geo, 0, 1, true); break; }
            case ChartKind::Scatter: { auto* v = new ScatterChartView(this); replaceChart(v); v->setData(geo, 0, 1); break; }
            case ChartKind::Bivariate: { auto* v = new BivariatePlotChartView(this); replaceChart(v); v->setData(geo, 0, 1); break; }
            case ChartKind::LocationMap: { auto* v = new LocationMapChartView(this); replaceChart(v); v->setData(geo, 0, 1, 2); break; }
            default: break;
        }
        if (geo.rows.isEmpty()) setMessage(tr("No rows without missing values in the selected columns"));
        return;
    }

    if (const auto* g = std::get_if<Grid>(value)) {
        if (g->bands.empty()) { setMessage(tr("The grid has no bands")); return; }
        const QString band = g->band_names.empty() ? QStringLiteral("value") : QString::fromStdString(g->band_names[0]);
        const GeoEasData geo = values_column(g->bands[0], band);
        if (*kind_ == ChartKind::Histogram) { auto* v = new HistogramChartView(this); replaceChart(v); v->setData(geo, 0); }
        else { auto* v = new ProbabilityChartView(this); replaceChart(v); v->setData(geo, 0); }
        return;
    }

    if (const auto* ev = std::get_if<ExperimentalVariogram>(value)) {
        // Review UI L4: angles follow the Project setting azimuth_angles.
        const bool az = showsAzimuths(project_);
        QVector<VariogramChartView::Series> series = experimental_series(*ev, az);
        double max_lag = 0;
        for (const auto& s : series)
            for (const QPointF& p : s.points) max_lag = std::max(max_lag, p.x());
        if (project_.active().model) {
            if (const auto* m = project_.get(*project_.active().model)) {
                const QString mname = QString::fromStdString(project_.name_of(project_.active().model->id));
                for (const DirectionalCurve& c : ev->curves)
                    series << model_series(*m, c.dir.azimuth, c.dir.dip, max_lag * 1.05, 100,
                                           tr("model '%1' %2 dip %3")
                                               .arg(mname, angleText(az, c.dir.azimuth))
                                               .arg(c.dir.dip));
            }
        }
        auto* v = new VariogramChartView(this);
        replaceChart(v);
        v->setVariogramSeries(tr("Variogram: %1").arg(objName), series);
        if (v->seriesCount() == 0) setMessage(tr("The experimental variogram has no lags with pairs"));
        return;
    }

    if (const auto* m = std::get_if<VariogramModel>(value)) {
        double range = 0;
        for (std::size_t i = 0; i < m->structures.size(); ++i)
            if (std::isfinite(m->practical_range(i))) range = std::max(range, m->practical_range(i));
        if (!(range > 0)) range = 1;
        const Anisotropy3 a = m->structures.empty() ? Anisotropy3{} : m->structures.front().aniso;
        // N-60: the curves follow the first structure's principal axes (setrot),
        // labelled with each axis's own azimuth and dip.
        const auto axes = principal_axes(a);
        const bool az_angles = showsAzimuths(project_);   // review UI L4
        auto label = [az_angles](const QString& what, const std::array<double, 3>& u) {
            constexpr double deg = 180.0 / std::numbers::pi;
            const double az = std::atan2(u[0], u[1]) * deg;
            const double dip = std::asin(std::clamp(u[2], -1.0, 1.0)) * deg;
            auto r = [](double v) { return std::round(v * 100.0) / 100.0 + 0.0; };
            return SessionChartView::tr("%1 (%2, dip %3)").arg(what, angleText(az_angles, az)).arg(r(dip));
        };
        QVector<VariogramChartView::Series> series;
        series << model_series_along(*m, axes[0], range * 1.5, 100, label(tr("major"), axes[0]));
        series << model_series_along(*m, axes[1], range * 1.5, 100, label(tr("minor"), axes[1]));
        if (m->vertical_defined)
            series << model_series_along(*m, axes[2], range * 1.5, 100, label(tr("third axis"), axes[2]));
        auto* v = new VariogramChartView(this);
        replaceChart(v);
        v->setVariogramSeries(tr("Model: %1").arg(objName), series);
        return;
    }

    if (const auto* cv = std::get_if<CrossValidation>(value)) {
        GeoEasData geo;
        geo.title = objName;
        geo.variableNames << tr("true value") << tr("estimate");
        for (std::size_t i = 0; i < cv->true_value.size() && i < cv->estimate.size(); ++i)
            if (std::isfinite(cv->true_value[i]) && std::isfinite(cv->estimate[i]))
                geo.rows << QVector<double>{cv->true_value[i], cv->estimate[i]};
        auto* v = new ScatterChartView(this);
        replaceChart(v);
        v->setData(geo, 0, 1);
        return;
    }
    setMessage(tr("No chart for this kind of object"));
}

void SessionChartView::onProjectEvents(std::span<const ChangeEvent> events) {
    if (!source_) return;
    bool redraw = false;
    for (const ChangeEvent& e : events) {
        if (e.id == *source_ && (e.change == ChangeKind::Modified || e.change == ChangeKind::Removed ||
                                 e.change == ChangeKind::Added))
            redraw = true;
        // Review UI L4: angle labels follow the Project's angle convention.
        if (e.change == ChangeKind::SettingsChanged)
            if (const auto info = project_.info(*source_);
                info && (info->kind == ObjectKind::ExperimentalVariogram || info->kind == ObjectKind::VariogramModel))
                redraw = true;
        // The model overlay of a variogram plot follows the active model.
        if (kind_ == ChartKind::Variogram &&
            (e.change == ChangeKind::ActiveChanged ||
             (project_.active().model && e.id == project_.active().model->id &&
              e.change == ChangeKind::Modified)))
            redraw = true;
    }
    if (redraw) {
        rebuildPickers();
        draw();
    }
}

QWidget* create_view_for(Project& project, ObjectId id, QWidget* parent) {
    const auto info = project.info(id);
    if (!info || charts_for(info->kind).isEmpty()) return nullptr;
    if (info->kind == ObjectKind::CrossValidation) {   // E-G-9: table + statistics + charts
        auto* cv = new CrossValidationView(project, id, parent);
        cv->setWindowTitle(QString::fromStdString(project.name_of(id)));
        return cv;
    }
    auto* view = new SessionChartView(project, parent);
    view->showObject(id);
    view->setWindowTitle(QString::fromStdString(project.name_of(id)));
    return view;
}

}  // namespace gw::ui::charts
