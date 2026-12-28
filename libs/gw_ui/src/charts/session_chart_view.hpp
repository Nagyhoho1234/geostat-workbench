#pragma once
// =============================================================================
//  charts/session_chart_view.hpp — WinGslib's chart views fed from project
//  objects (decision D14/D15: the Qt Charts views are kept)
// =============================================================================
//  One widget, one source object, one chart kind:
//    Dataset               histogram, probability plot, Q-Q, P-P, scatter,
//                          bivariate, location map (columns picked from
//                          the dataset; defaults from its column roles)
//    Grid / GridStack /    grid slice (PixelMapChartView via GridSliceView);
//    VariogramMap          Grid also histogram / probability plot of a band
//    ExperimentalVariogram variogram plot (VariogramChartView), with the
//                          active model overlaid along each curve direction
//    VariogramModel        variogram plot of the model (major, minor, vertical)
//    CrossValidation       scatter of true value vs estimate
//  The view follows the project: a Modified source redraws, a Removed one
//  shows a message.
// =============================================================================

#include "charts/session_data.hpp"

#include "gw/model/project.hpp"

#include <QString>
#include <QVector>
#include <QWidget>

#include <optional>
#include <span>
#include <vector>

class QComboBox;
class QLabel;
class QVBoxLayout;

namespace gw::ui::charts {

enum class ChartKind {
    Histogram,      // HistogramChartView (histplt)
    Probability,    // ProbabilityChartView (probplt)
    QQ,             // QuantileChartView, Q-Q (qpplt qqorpp=0)
    PP,             // QuantileChartView, P-P (qpplt qqorpp=1)
    Scatter,        // ScatterChartView (scatplt)
    Bivariate,      // BivariatePlotChartView (bivplt)
    LocationMap,    // LocationMapChartView (locmap)
    GridSlice,      // PixelMapChartView via GridSliceView (pixelplt)
    Variogram,      // VariogramChartView (vargplt)
};

[[nodiscard]] QString chart_name(ChartKind);
// Charts that can show an object of this kind (first = default); empty if none.
[[nodiscard]] QVector<ChartKind> charts_for(ObjectKind);
// Number of data columns a dataset chart needs (1–3; 0 for non-dataset charts).
[[nodiscard]] int column_count(ChartKind);

class GridSliceView;

class SessionChartView : public QWidget {
    Q_OBJECT
public:
    explicit SessionChartView(Project& project, QWidget* parent = nullptr);
    ~SessionChartView() override;

    // Shows `id` with `kind` (default: the first chart for its kind). False
    // when the object cannot be shown that way (the view shows why).
    bool showObject(ObjectId id, std::optional<ChartKind> kind = std::nullopt);
    // Dataset charts: column indices of the dataset (X, Y, value as needed).
    void setColumns(std::vector<std::size_t> columns);
    void refresh();

    [[nodiscard]] std::optional<ObjectId> source() const noexcept { return source_; }
    [[nodiscard]] std::optional<ChartKind> kind() const noexcept { return kind_; }
    [[nodiscard]] const std::vector<std::size_t>& columns() const noexcept { return columns_; }
    // The hosted WinGslib view (or GridSliceView); nullptr when nothing shows.
    [[nodiscard]] QWidget* chartWidget() const noexcept { return chart_; }
    template <class T> [[nodiscard]] T* chartAs() const { return qobject_cast<T*>(chart_); }
    [[nodiscard]] QString message() const;

private:
    void onProjectEvents(std::span<const ChangeEvent> events);
    void rebuildPickers();
    void draw();
    void setMessage(const QString&);
    void replaceChart(QWidget* w);

    Project& project_;
    std::optional<ObjectId> source_;
    std::optional<ChartKind> kind_;
    std::vector<std::size_t> columns_;
    int subscription_ = -1;
    bool updating_ = false;

    QComboBox* kind_box_ = nullptr;
    QComboBox* col_boxes_[3] = {nullptr, nullptr, nullptr};
    QLabel* col_labels_[3] = {nullptr, nullptr, nullptr};
    QLabel* message_ = nullptr;
    QVBoxLayout* body_ = nullptr;
    QWidget* chart_ = nullptr;
};

// Default view for a project object (used to open toolbox results): a
// SessionChartView with its default chart (a CrossValidationView for
// CrossValidation objects), or nullptr if no chart applies.
[[nodiscard]] QWidget* create_view_for(Project& project, ObjectId id, QWidget* parent = nullptr);

}  // namespace gw::ui::charts
