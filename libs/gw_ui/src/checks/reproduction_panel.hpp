#pragma once
// =============================================================================
//  checks/reproduction_panel.hpp — "Check reproduction" (link 2, WS12)
// =============================================================================
//  Setup: a GridStack (sgsim/sisim/native realizations), which realizations
//  (all, or the first N, or an explicit list), the conditioning dataset and
//  variable, an optional declustering weight set (declustered histogram), the
//  data's experimental variogram (any engine: VarioWin, gamv, …; or "compute
//  along the grid axes" with the session's default directional engine) and
//  the model to compare with.
//
//  Run: the gridded engine on every chosen realization along the data
//  variogram's directions (gw::engines::reproduction::build_check) on a
//  worker thread; the result is a ReproductionCheck project object depending
//  on the stack, the dataset, the data variogram (when it is a project
//  object) and the model, so it is re-opened (showCheck) and marked stale
//  like any result.
//
//  Display: variogram reproduction per data curve (data points, realization
//  P05 / P50 / P95, model) in WinGslib's VariogramChartView; histogram
//  reproduction as cumulative distributions (declustered data vs realization
//  P05 / P50 / P95 quantiles) in a Qt Charts view; and the summary statistics
//  (reproduction::summarize).
// =============================================================================

#include "gw/engines/reproduction.hpp"
#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"

#include <QList>
#include <QWidget>

#include <memory>
#include <optional>
#include <vector>

class QChartView;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTextBrowser;
class QThread;
class VariogramChartView;

namespace gw::ui {
class Session;
}

namespace gw::ui::checks {

class ReproductionPanel : public QWidget {
    Q_OBJECT
public:
    explicit ReproductionPanel(Session* session, QWidget* parent = nullptr);
    ~ReproductionPanel() override;

    void reloadChoices();
    bool setStack(ObjectId id);
    // 0 = all realizations; otherwise the first n.
    void setRealizationCount(int n);
    // Explicit 1-based list ("1-10, 15"); empty = use the count.
    void setRealizationList(const QString& text);
    bool setDataset(ObjectId id);
    bool setVariable(const QString& column);
    bool setWeightSet(const QString& name);           // "" = none
    bool setDataVariogram(std::optional<ObjectId> id); // nullopt = compute along the grid axes
    bool setModel(std::optional<ObjectId> id);
    void setLags(int nlags);                           // data variogram computed here

    // Starts the check; false (statusText()) when the inputs are incomplete.
    bool run();
    [[nodiscard]] bool isRunning() const noexcept { return thread_ != nullptr; }
    // Leftovers: cancels the running check (also its data variogram, computed on
    // the worker); nothing is added. The Cancel button.
    void cancel();
    bool waitForFinished(int timeout_ms);
    // Shows a stored ReproductionCheck (its model = a VariogramModel dependency).
    bool showCheck(ObjectId id);

    [[nodiscard]] std::optional<ObjectId> currentCheck() const noexcept { return check_id_; }
    [[nodiscard]] const engines::reproduction::ReproductionStats& stats() const noexcept { return stats_; }
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] QString statsText() const;
    [[nodiscard]] VariogramChartView* variogramChart() const noexcept { return vario_chart_; }
    [[nodiscard]] QChartView* histogramChart() const noexcept { return hist_chart_; }
    [[nodiscard]] QComboBox* curveBox() const noexcept { return curve_box_; }
    [[nodiscard]] QPushButton* runButton() const noexcept { return run_button_; }
    // Realizations a run would use (0-based), from the count / list controls.
    [[nodiscard]] std::vector<std::int64_t> chosenRealizations() const;

signals:
    void checkFinished(gw::ObjectId check, bool succeeded);

private:
    struct Job;
    void onStackChanged();
    void onDatasetChanged();
    void onCommit();
    void redraw();
    void setStatus(const QString&);

    Session* session_;
    QThread* thread_ = nullptr;
    std::unique_ptr<Job> job_;
    std::optional<ObjectId> check_id_;
    std::shared_ptr<const ReproductionCheck> shown_;
    std::optional<VariogramModel> shown_model_;
    engines::reproduction::ReproductionStats stats_;
    bool reloading_ = false;

    QComboBox* stack_box_ = nullptr;
    QSpinBox* count_spin_ = nullptr;
    QLineEdit* list_edit_ = nullptr;
    QComboBox* dataset_box_ = nullptr;
    QComboBox* variable_box_ = nullptr;
    QComboBox* weight_box_ = nullptr;
    QComboBox* ev_box_ = nullptr;
    QComboBox* model_box_ = nullptr;
    QSpinBox* lags_spin_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* cancel_button_ = nullptr;
    QLabel* status_ = nullptr;
    QComboBox* curve_box_ = nullptr;
    VariogramChartView* vario_chart_ = nullptr;
    QChartView* hist_chart_ = nullptr;
    QTextBrowser* stats_view_ = nullptr;
};

// Parses "1-5, 8" (1-based) into 0-based indices below nreal; empty on error.
[[nodiscard]] std::vector<std::int64_t> parse_realization_list(const QString& text, std::int64_t nreal);

}  // namespace gw::ui::checks
