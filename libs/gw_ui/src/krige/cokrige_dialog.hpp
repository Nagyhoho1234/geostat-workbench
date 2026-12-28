#pragma once
// =============================================================================
//  krige/cokrige_dialog.hpp — the Cokriging dialog (leftovers item 3)
// =============================================================================
//  Analysis > Cokriging… (also from the Krige dialog and on coregionalization
//  models in the project tree). Builds the app::CokrigeJob of gwb cokrige:
//  engine (native.cokrige3d / gslib.cokb3d), full cokriging (secondary columns
//  of the dataset) or collocated (a secondary Grid on the target grid
//  definition), the coregionalization model or Markov model 1 (primary model,
//  ρ, secondary variance), the system (simple / ordinary / ordinary-traditional),
//  search and output. Runs through CokrigeRunner (snapshot / compute / commit;
//  Cancel leaves no record). Stale results re-run from the project tree
//  (rerun/rerun_tools.hpp: the recorded request, on the UI thread).
// =============================================================================

#include "gw/app/cokrige_ops.hpp"

#include <QDialog>

#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

namespace gw::ui {
class Session;
}

namespace gw::ui::krige {

class CokrigeRunner;

class CokrigeDialog : public QDialog {
    Q_OBJECT
public:
    explicit CokrigeDialog(Session* session, QWidget* parent = nullptr);
    ~CokrigeDialog() override;

    void reloadChoices();
    bool setDataset(ObjectId id);
    bool setGrid(ObjectId id);
    bool setCoregionalization(ObjectId id);
    bool setPrimary(const QString& column);
    bool setSecondaries(const QStringList& columns);   // full cokriging
    void setCollocated(bool on);
    bool setSecondaryGrid(ObjectId id);
    void setMarkovModel1(bool on);
    bool setPrimaryModel(ObjectId id);
    void setCorrelation(double rho);
    bool setEngine(const QString& service);           // "native.cokrige3d" / "gslib.cokb3d"
    void setType(engines::CokrigeParams::Type type);

    // The request the dialog would run (refusal text in error when incomplete).
    [[nodiscard]] std::optional<app::CokrigeJob> request(QString* error = nullptr) const;
    bool run();                                       // starts the runner; false (lastError())
    void cancel();
    bool waitForFinished(int timeout_ms = 120000);
    [[nodiscard]] CokrigeRunner* runner() const noexcept { return runner_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const;
    [[nodiscard]] QString lastError() const;

signals:
    void runFinished(gw::ObjectId run, bool succeeded);

private:
    void onDatasetChanged();
    void updateModeWidgets();

    Session* session_;
    CokrigeRunner* runner_;
    QComboBox *engine_, *dataset_, *primary_, *grid_, *mode_, *model_kind_, *lmc_, *primary_model_, *secondary_grid_,
        *secondary_band_, *type_;
    QListWidget* secondaries_;
    QLineEdit *means_, *name_;
    QDoubleSpinBox *rho_, *sec_var_, *radius_;
    QSpinBox *ndmax_, *ndmax_sec_;
    QCheckBox* stddev_;
    QLabel* status_;
    QPushButton *run_btn_, *cancel_btn_;
    bool reloading_ = false;
    QString error_;
};

}  // namespace gw::ui::krige
