#pragma once
// =============================================================================
//  charts/cross_validation_view.hpp — read-only view of a CrossValidation
//  object (E-G-9)
// =============================================================================
//  Opened from the project tree (MainWindow::openChartView). Shows
//    * summary statistics recomputed from the object: n (estimated / total),
//      ME, MSE, MSSE (over points with a positive variance), r — the
//      definitions of native.krige3d / gs.kriging2d, error = estimate - true;
//    * a table per validated point: dataset row, X, Y, (Z), true value,
//      estimate, error, std. dev. = sqrt(variance), standardized error =
//      error / std. dev. Coordinates come from the dataset the object was
//      built from (its Dataset dependency; X/Y/Z roles); without it they are
//      left out;
//    * charts: estimate vs true (ScatterChartView) and an error map
//      (LocationMapChartView, X/Y coloured by error; needs coordinates).
//  The view follows the project: Modified redraws, Removed shows a message.
// =============================================================================

#include "gw/model/project.hpp"

#include <QString>
#include <QWidget>

#include <optional>
#include <span>
#include <vector>

class QLabel;
class QTableWidget;
class QTabWidget;
class ScatterChartView;
class LocationMapChartView;

namespace gw::ui::charts {

struct CvRow {
    std::size_t row = 0;                         // dataset row
    std::optional<double> x, y, z;               // from the dataset
    double truth = 0.0, estimate = 0.0, error = 0.0;   // NaN estimate / error when not estimated
    double std_dev = 0.0, std_error = 0.0;       // NaN when the variance is missing or <= 0
};
struct CvSummary {
    std::size_t total = 0, n = 0;                // validated / estimated points
    double me = 0.0, mse = 0.0, msse = 0.0, r = 0.0;
};

// Rows of the table; `dataset` may be null (no coordinates).
[[nodiscard]] std::vector<CvRow> cv_rows(const CrossValidation& cv, const Dataset* dataset);
[[nodiscard]] CvSummary cv_summary(const std::vector<CvRow>& rows);
// The dataset of a CrossValidation object (first Dataset dependency), or nullptr.
[[nodiscard]] const Dataset* cv_dataset(const Project& project, ObjectId cv);

class CrossValidationView : public QWidget {
    Q_OBJECT
public:
    CrossValidationView(Project& project, ObjectId id, QWidget* parent = nullptr);
    ~CrossValidationView() override;

    [[nodiscard]] ObjectId source() const noexcept { return source_; }
    void refresh();

    [[nodiscard]] QTableWidget* table() const noexcept { return table_; }
    [[nodiscard]] QTabWidget* chartTabs() const noexcept { return tabs_; }
    [[nodiscard]] ScatterChartView* scatter() const noexcept { return scatter_; }
    [[nodiscard]] LocationMapChartView* errorMap() const noexcept { return map_; }
    [[nodiscard]] const CvSummary& summary() const noexcept { return summary_; }
    [[nodiscard]] QString summaryText() const;
    [[nodiscard]] QString message() const;

private:
    void onProjectEvents(std::span<const ChangeEvent> events);

    Project& project_;
    ObjectId source_;
    int subscription_ = -1;
    CvSummary summary_;
    QLabel* title_ = nullptr;
    QLabel* stats_ = nullptr;
    QLabel* message_ = nullptr;
    QTableWidget* table_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    ScatterChartView* scatter_ = nullptr;
    LocationMapChartView* map_ = nullptr;
};

}  // namespace gw::ui::charts
