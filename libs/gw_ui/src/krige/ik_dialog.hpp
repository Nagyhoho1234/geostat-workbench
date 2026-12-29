#pragma once
// =============================================================================
//  krige/ik_dialog.hpp — the Indicator kriging dialog (D46)
// =============================================================================
//  Analysis > Indicator kriging… (also from the Krige dialog and on indicator
//  model sets in the project tree). Builds the app::IndicatorKrigeJob of gwb ik:
//  engine (native.ik3d / gslib.ik3d), dataset and variable, indicator model set
//  (full or median IK, as the set says), grid definition, simple / ordinary IK,
//  global cdf (typed, or from the data with an optional weight set), search,
//  order-relation correction and output name. Runs through IkRunner (snapshot /
//  compute / commit; Cancel leaves no record). The result is a Grid with one
//  probability band per cutoff; stale results re-run from the project tree.
// =============================================================================

#include "gw/app/ik_ops.hpp"

#include <QDialog>

#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace gw::ui {
class Session;
}

namespace gw::ui::krige {

class IkRunner;

class IndicatorKrigeDialog : public QDialog {
    Q_OBJECT
public:
    explicit IndicatorKrigeDialog(Session* session, QWidget* parent = nullptr);
    ~IndicatorKrigeDialog() override;

    void reloadChoices();
    bool setDataset(ObjectId id);
    bool setGrid(ObjectId id);
    bool setIndicatorModels(ObjectId id);
    bool setVariable(const QString& column);
    bool setEngine(const QString& service);           // "native.ik3d" / "gslib.ik3d"
    void setType(engines::IndicatorKrigeParams::Type type);
    void setGlobalCdf(const QString& text);           // "" = from the data
    bool setWeightSet(const QString& name);           // "" = equal weights
    void setOrderRelations(bool on);
    void setSearchRadius(double r);                   // 0 = from the first model

    // The request the dialog would run (refusal text in error when incomplete).
    [[nodiscard]] std::optional<app::IndicatorKrigeJob> request(QString* error = nullptr) const;
    bool run();
    void cancel();
    bool waitForFinished(int timeout_ms = 120000);
    [[nodiscard]] IkRunner* runner() const noexcept { return runner_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const;
    [[nodiscard]] QString lastError() const;

signals:
    void runFinished(gw::ObjectId run, bool succeeded);

private:
    void onDatasetChanged();
    void updateModelInfo();

    Session* session_;
    IkRunner* runner_;
    QComboBox *engine_, *dataset_, *variable_, *models_, *grid_, *type_, *weights_;
    QLineEdit *cdf_, *name_;
    QDoubleSpinBox* radius_;
    QSpinBox *ndmin_, *ndmax_, *noct_;
    QCheckBox* order_;
    QLabel *model_info_, *status_;
    QPushButton *run_btn_, *cancel_btn_;
    bool reloading_ = false;
    QString error_;
};

}  // namespace gw::ui::krige
