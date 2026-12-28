#pragma once
// Helpers shared by the Variogram Studio tabs (private to gw_ui/src/vario).

#include "gw/app/native_ops.hpp"
#include "gw/engines/services.hpp"
#include "gw/model/experimental.hpp"
#include "gw/model/project.hpp"
#include "gw/ui/shell/qt_types.hpp"

#include <QColor>
#include <QComboBox>
#include <QStandardItemModel>
#include <QString>
#include <QVector>

#include <array>
#include <cmath>
#include <optional>

namespace gw::ui::vario {

inline constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] inline double wrap360(double a) {
    double r = std::fmod(a, 360.0);
    if (r < 0.0) r += 360.0;
    if (r >= 360.0) r -= 360.0;
    return r;
}

// Unit separation vector of a GSLIB direction (azimuth CW from north, dip up).
[[nodiscard]] inline std::array<double, 3> unitVector(const Direction3& d) {
    const double az = d.azimuth * kPi / 180.0;
    const double dip = d.dip * kPi / 180.0;
    return {std::sin(az) * std::cos(dip), std::cos(az) * std::cos(dip), std::sin(dip)};
}

[[nodiscard]] inline bool isOmni(const Direction3& d) { return d.az_tol >= 90.0 && d.dip_tol >= 90.0; }

// The measures VarioWin's Variogram tab offers, in its order (Indicator added last).
struct EstimatorItem {
    Estimator est;
    const char* label;
};
inline constexpr EstimatorItem kEstimators[] = {
    {Estimator::Semivariogram, "Variogram"},
    {Estimator::StandardizedSemivariogram, "Std. Variogram"},
    {Estimator::Correlogram, "Correlogram"},
    {Estimator::Covariance, "Covariance"},
    {Estimator::Madogram, "Madogram"},
    {Estimator::Indicator, "Indicator"},   // services M10: with the tab's cutoff (v <= cutoff -> 1)
};

[[nodiscard]] inline QString estimatorLabel(Estimator e) {
    for (const auto& item : kEstimators)
        if (item.est == e) return QString::fromLatin1(item.label);
    return QStringLiteral("Estimator");
}

[[nodiscard]] inline const QVector<QColor>& palette() {
    static const QVector<QColor> p = {Qt::blue, Qt::red, Qt::darkGreen, Qt::magenta, Qt::darkYellow, Qt::cyan};
    return p;
}

// Fills an object combo: optional "<new>" entry (data = "") then every object
// of `kind` (data = id string, stale ones marked). Keeps `select` selected.
inline void fillObjectCombo(QComboBox* combo, const Project& p, ObjectKind kind, const QString& newLabel,
                            std::optional<ObjectId> select) {
    const QSignalBlocker block(combo);
    combo->clear();
    if (!newLabel.isEmpty()) combo->addItem(newLabel, QString());
    int index = newLabel.isEmpty() ? -1 : 0;
    for (ObjectId id : p.list(kind)) {
        QString text = qstr(p.name_of(id));
        if (p.is_stale(id)) text += QStringLiteral("  (stale)");
        combo->addItem(text, idString(id));
        if (select && *select == id) index = combo->count() - 1;
    }
    if (index < 0 && combo->count() > 0) index = 0;
    combo->setCurrentIndex(index);
}

// Fills a service combo from the registry (title, data = service id). Services
// that cannot run here (a gslib.* program whose executable is missing) are
// listed disabled with a tooltip (services M4: choice from the registry).
inline void fillServiceCombo(QComboBox* combo, const engines::ServiceRegistry& reg, engines::ServiceKind kind) {
    const QSignalBlocker block(combo);
    combo->clear();
    auto* model = qobject_cast<QStandardItemModel*>(combo->model());
    for (const auto& info : reg.list(kind)) {
        combo->addItem(qstr(info.title), qstr(info.id));
        if (!app::service_runnable(reg, info.id) && model) {
            QStandardItem* item = model->item(combo->count() - 1);
            item->setEnabled(false);
            item->setToolTip(QStringLiteral("%1 cannot run here (its program is not installed)").arg(qstr(info.id)));
        }
    }
    if (auto d = reg.default_id(kind)) {
        const int i = combo->findData(qstr(*d));
        if (i >= 0) combo->setCurrentIndex(i);
    }
}

// Selects the service `id` when the combo lists it enabled.
inline bool selectService(QComboBox* combo, const QString& id) {
    const int i = combo->findData(id);
    if (i < 0) return false;
    if (auto* model = qobject_cast<QStandardItemModel*>(combo->model()); model && !model->item(i)->isEnabled())
        return false;
    combo->setCurrentIndex(i);
    return true;
}

[[nodiscard]] inline std::optional<ObjectId> comboObject(const QComboBox* combo) {
    const QString s = combo->currentData().toString();
    if (s.isEmpty()) return std::nullopt;
    return parseId(s);
}

// Pairs-weighted mean squared residual of the model on one curve (VarioWin fit score).
[[nodiscard]] inline double fitScore(const VariogramModel& m, const DirectionalCurve& c) {
    const auto u = unitVector(c.dir);
    double sum = 0.0, wsum = 0.0;
    for (const LagBin& b : c.lags) {
        if (b.pairs <= 0 || !std::isfinite(b.value)) continue;
        const double h = b.mean_distance;
        const double r = m.gamma(h * u[0], h * u[1], h * u[2]) - b.value;
        sum += static_cast<double>(b.pairs) * r * r;
        wsum += static_cast<double>(b.pairs);
    }
    return wsum > 0.0 ? sum / wsum : 0.0;
}

}  // namespace gw::ui::vario
