#include "charts/cross_validation_view.hpp"

#include "gui/charts/LocationMapChartView.h"
#include "gui/charts/ScatterChartView.h"

#include <QHeaderView>
#include <QLabel>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>
#include <limits>

namespace gw::ui::charts {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::optional<double> role_value(const Dataset& ds, ColumnRole role, std::size_t row) {
    auto it = ds.roles.find(role);
    if (it == ds.roles.end() || it->second.empty()) return std::nullopt;
    const std::size_t c = it->second.front();
    if (c >= ds.columns.size() || row >= ds.columns[c].values.size()) return std::nullopt;
    return ds.columns[c].values[row];
}

QString num(double v) { return std::isfinite(v) ? QString::number(v, 'g', 6) : QStringLiteral("—"); }

}  // namespace

std::vector<CvRow> cv_rows(const CrossValidation& cv, const Dataset* ds) {
    const std::size_t n = cv.true_value.size();
    std::vector<CvRow> out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        CvRow r;
        r.row = i < cv.rows.size() ? cv.rows[i] : i;
        r.truth = cv.true_value[i];
        r.estimate = i < cv.estimate.size() ? cv.estimate[i] : kNaN;
        r.error = std::isfinite(r.estimate) ? r.estimate - r.truth : kNaN;
        const double var = i < cv.variance.size() ? cv.variance[i] : kNaN;
        r.std_dev = std::isfinite(var) && var > 0.0 ? std::sqrt(var) : kNaN;
        r.std_error = std::isfinite(r.error) && std::isfinite(r.std_dev) ? r.error / r.std_dev : kNaN;
        if (ds) {
            r.x = role_value(*ds, ColumnRole::X, r.row);
            r.y = role_value(*ds, ColumnRole::Y, r.row);
            r.z = role_value(*ds, ColumnRole::Z, r.row);
        }
        out.push_back(r);
    }
    return out;
}

CvSummary cv_summary(const std::vector<CvRow>& rows) {
    CvSummary s;
    s.total = rows.size();
    double se = 0.0, sse = 0.0, ssse = 0.0, mt = 0.0, me = 0.0;
    for (const CvRow& r : rows) {
        if (!std::isfinite(r.estimate)) continue;
        ++s.n;
        se += r.error;
        sse += r.error * r.error;
        if (std::isfinite(r.std_error)) ssse += r.std_error * r.std_error;
        mt += r.truth;
        me += r.estimate;
    }
    if (s.n == 0) return s;
    const double k = static_cast<double>(s.n);
    s.me = se / k;
    s.mse = sse / k;
    s.msse = ssse / k;
    mt /= k;
    me /= k;
    double stt = 0.0, see = 0.0, ste = 0.0;
    for (const CvRow& r : rows) {
        if (!std::isfinite(r.estimate)) continue;
        stt += (r.truth - mt) * (r.truth - mt);
        see += (r.estimate - me) * (r.estimate - me);
        ste += (r.truth - mt) * (r.estimate - me);
    }
    s.r = stt > 0.0 && see > 0.0 ? ste / std::sqrt(stt * see) : 0.0;
    return s;
}

const Dataset* cv_dataset(const Project& p, ObjectId cv) {
    for (const Dependency& d : p.dependencies_of(cv))
        if (const auto* ds = p.get(Ref<Dataset>{d.id})) return ds;
    return nullptr;
}

CrossValidationView::CrossValidationView(Project& project, ObjectId id, QWidget* parent)
    : QWidget(parent), project_(project), source_(id) {
    setObjectName(QStringLiteral("crossValidationView"));
    auto* layout = new QVBoxLayout(this);
    title_ = new QLabel(this);
    title_->setObjectName(QStringLiteral("cvTitle"));
    stats_ = new QLabel(this);
    stats_->setObjectName(QStringLiteral("cvStats"));
    stats_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    message_ = new QLabel(this);
    message_->setObjectName(QStringLiteral("cvMessage"));
    message_->setWordWrap(true);
    layout->addWidget(title_);
    layout->addWidget(stats_);
    layout->addWidget(message_);
    auto* split = new QSplitter(Qt::Horizontal, this);
    table_ = new QTableWidget(split);
    table_->setObjectName(QStringLiteral("cvTable"));
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->verticalHeader()->setVisible(false);
    tabs_ = new QTabWidget(split);
    tabs_->setObjectName(QStringLiteral("cvCharts"));
    scatter_ = new ScatterChartView(tabs_);
    map_ = new LocationMapChartView(tabs_);
    tabs_->addTab(scatter_, tr("Estimate vs true"));
    tabs_->addTab(map_, tr("Error map"));
    split->addWidget(table_);
    split->addWidget(tabs_);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    layout->addWidget(split, 1);
    subscription_ = project_.subscribe([this](std::span<const ChangeEvent> ev) { onProjectEvents(ev); });
    refresh();
}

CrossValidationView::~CrossValidationView() {
    if (subscription_ >= 0) project_.unsubscribe(subscription_);
}

QString CrossValidationView::summaryText() const { return stats_->text(); }
QString CrossValidationView::message() const { return message_->text(); }

void CrossValidationView::refresh() {
    const auto* cv = project_.get(Ref<CrossValidation>{source_});
    table_->clearContents();
    table_->setRowCount(0);
    if (!cv) {
        title_->setText(tr("Cross-validation"));
        stats_->clear();
        message_->setText(tr("The cross-validation object was removed from the project."));
        message_->setVisible(true);
        tabs_->setEnabled(false);
        summary_ = {};
        return;
    }
    tabs_->setEnabled(true);
    const QString name = QString::fromStdString(project_.name_of(source_));
    title_->setText(tr("<b>%1</b>").arg(name.toHtmlEscaped()));
    const Dataset* ds = cv_dataset(project_, source_);
    const auto rows = cv_rows(*cv, ds);
    summary_ = cv_summary(rows);
    stats_->setText(tr("n = %1 of %2   ME = %3   MSE = %4   MSSE = %5   r = %6")
                        .arg(summary_.n)
                        .arg(summary_.total)
                        .arg(num(summary_.me), num(summary_.mse), num(summary_.msse))
                        .arg(QString::number(summary_.r, 'f', 4)));
    QStringList notes;
    if (!ds) notes << tr("The dataset it was built from is not in the project: no coordinates.");
    else if (project_.is_stale(source_))
        notes << tr("Stale: an input changed after the cross-validation was run (coordinates are the current ones).");
    message_->setText(notes.join(QLatin1Char(' ')));
    message_->setVisible(!notes.isEmpty());

    bool hasXY = false, hasZ = false;
    for (const CvRow& r : rows) {
        hasXY = hasXY || (r.x && r.y);
        hasZ = hasZ || r.z.has_value();
    }
    QStringList headers{tr("Row")};
    if (hasXY) headers << tr("X") << tr("Y");
    if (hasZ) headers << tr("Z");
    headers << tr("True") << tr("Estimate") << tr("Error") << tr("Std. dev.") << tr("Std. error");
    table_->setColumnCount(static_cast<int>(headers.size()));
    table_->setHorizontalHeaderLabels(headers);
    table_->setRowCount(static_cast<int>(rows.size()));
    GeoEasData scatter, map;
    scatter.title = name;
    scatter.variableNames << tr("true value") << tr("estimate");
    map.title = name;
    map.variableNames << tr("X") << tr("Y") << tr("error");
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const CvRow& r = rows[static_cast<std::size_t>(i)];
        int c = 0;
        auto put = [&](const QString& text) {
            auto* item = new QTableWidgetItem(text);
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            table_->setItem(i, c++, item);
        };
        put(QString::number(r.row + 1));
        if (hasXY) {
            put(num(r.x.value_or(kNaN)));
            put(num(r.y.value_or(kNaN)));
        }
        if (hasZ) put(num(r.z.value_or(kNaN)));
        put(num(r.truth));
        put(num(r.estimate));
        put(num(r.error));
        put(num(r.std_dev));
        put(num(r.std_error));
        if (std::isfinite(r.truth) && std::isfinite(r.estimate)) scatter.rows << QVector<double>{r.truth, r.estimate};
        if (r.x && r.y && std::isfinite(*r.x) && std::isfinite(*r.y) && std::isfinite(r.error))
            map.rows << QVector<double>{*r.x, *r.y, r.error};
    }
    table_->resizeColumnsToContents();
    scatter_->setData(scatter, 0, 1);
    map_->setData(map, 0, 1, 2);
    tabs_->setTabEnabled(1, !map.rows.isEmpty());
}

void CrossValidationView::onProjectEvents(std::span<const ChangeEvent> events) {
    for (const ChangeEvent& e : events) {
        if (e.change == ChangeKind::ActiveChanged || e.change == ChangeKind::RunStateChanged) continue;
        // The object itself, or its dataset (coordinates) changed or went away.
        if (e.id == source_ || e.kind == ObjectKind::Dataset) {
            refresh();
            return;
        }
    }
}

}  // namespace gw::ui::charts
