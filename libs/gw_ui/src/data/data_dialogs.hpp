#pragma once
// =============================================================================
//  data/data_dialogs.hpp — wave-4 data dialogs (grid definitions, declustering,
//  normal scores, back-transform, indicator model sets)
// =============================================================================
//  Every dialog writes through one undoable command (gw::app::native_ops):
//
//    GridDefDialog          new GridDef from a dataset extent (cell size or
//                           counts, 2D/3D, margin) or typed values; edits an
//                           existing GridDef (replace_object)
//    DeclusDialog           vw.declus.cell / vw.declus.polygon → WeightSet on the
//                           dataset + DeclusterResult (RunRecord)
//    NscoreDialog           vw.nscore → score column + TransformTable (RunRecord)
//    BackTransformDialog    Grid band(s) back-transformed with a TransformTable
//    IndicatorModelsDialog  cutoffs + one VariogramModel per cutoff (or one, median
//                           IK) → IndicatorModelSet, so native SISIM can run
//
//  The computations are fast and run on the UI thread. Controls have object
//  names for tests; setters mirror the controls.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"

#include <QDialog>

#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace gw::ui {
class Session;
}

namespace gw::ui::data {

// ---- grid definition ---------------------------------------------------------------------------
class GridDefDialog : public QDialog {
    Q_OBJECT
public:
    explicit GridDefDialog(Session* session, QWidget* parent = nullptr);

    void reloadChoices();
    bool setDataset(ObjectId id);
    void setThreeD(bool on);
    void setCellSize(double dx, double dy, double dz);
    void setCounts(int nx, int ny, int nz);
    void setByCounts(bool counts);
    void setMargin(double m);
    void setName(const QString& name);
    void setMakeActive(bool on);
    // Fills the geometry fields from the chosen dataset and the spec; false (statusText) on failure.
    bool computeFromDataset();
    // The geometry fields (exact values; nullopt when a field does not parse).
    [[nodiscard]] std::optional<GridDef> gridDef() const;
    void setGridDef(const GridDef& g);
    // Edit mode: the dialog shows and replaces this GridDef; nullopt = create mode.
    bool editGrid(std::optional<ObjectId> id);
    [[nodiscard]] std::optional<ObjectId> editedGrid() const noexcept { return edited_; }
    // Create (or, in edit mode, apply): the GridDef id, nullopt on failure.
    std::optional<ObjectId> accept_grid();
    [[nodiscard]] QString statusText() const;

signals:
    void gridCreated(gw::ObjectId id);

private:
    void updateState();

    Session* session_;
    std::optional<ObjectId> edited_;
    QComboBox* dataset_box_ = nullptr;
    QCheckBox* three_d_check_ = nullptr;
    QComboBox* mode_box_ = nullptr;
    QDoubleSpinBox* cell_spin_[3] = {};
    QSpinBox* count_spin_[3] = {};
    QDoubleSpinBox* margin_spin_ = nullptr;
    QSpinBox* n_spin_[3] = {};
    QLineEdit* mn_edit_[3] = {};
    QLineEdit* siz_edit_[3] = {};
    QLineEdit* name_edit_ = nullptr;
    QCheckBox* active_check_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* ok_button_ = nullptr;
};

// ---- declustering ------------------------------------------------------------------------------
class DeclusDialog : public QDialog {
    Q_OBJECT
public:
    explicit DeclusDialog(Session* session, QWidget* parent = nullptr);
    void reloadChoices();
    bool setDataset(ObjectId id);
    bool setVariable(const QString& column);
    bool setPolygon(bool polygon);   // false when vw.declus.polygon is not built
    void setCellSearch(int ncell, double cmin, double cmax, int noff, bool minimize = true);
    void setFixedCellSize(double size);   // 0 = search
    void setAnisotropy(double y, double z);
    void setWeightSetName(const QString& name);
    void setMakeActive(bool on);
    [[nodiscard]] engines::DeclusParams params() const;
    // Runs the declusterer; true on success (lastRun(), the summary in statusText()).
    bool run();
    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastResult() const noexcept { return last_result_; }
    [[nodiscard]] QString statusText() const;

private:
    void onDatasetChanged();
    void updateState();
    Session* session_;
    std::optional<ObjectId> last_run_, last_result_;
    QComboBox* dataset_box_ = nullptr;
    QComboBox* variable_box_ = nullptr;
    QComboBox* method_box_ = nullptr;
    QSpinBox* ncell_spin_ = nullptr;
    QDoubleSpinBox* cmin_spin_ = nullptr;
    QDoubleSpinBox* cmax_spin_ = nullptr;
    QSpinBox* noff_spin_ = nullptr;
    QComboBox* objective_box_ = nullptr;
    QDoubleSpinBox* fixed_spin_ = nullptr;
    QDoubleSpinBox* anis_spin_[2] = {};
    QLineEdit* name_edit_ = nullptr;
    QCheckBox* active_check_ = nullptr;
    QLabel* status_ = nullptr;
};

// ---- normal score ------------------------------------------------------------------------------
class NscoreDialog : public QDialog {
    Q_OBJECT
public:
    explicit NscoreDialog(Session* session, QWidget* parent = nullptr);
    void reloadChoices();
    bool setDataset(ObjectId id);
    bool setVariable(const QString& column);
    bool setWeightSet(const QString& name);   // "" = equal weights
    void setOutputColumn(const QString& name);
    void setTails(int ltail, double ltpar, int utail, double utpar);
    void setLimits(std::optional<double> zmin, std::optional<double> zmax);
    void setMakeActive(bool on);
    [[nodiscard]] engines::NscoreParams params() const;
    bool run();
    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastTable() const noexcept { return last_table_; }
    [[nodiscard]] QString statusText() const;

private:
    void onDatasetChanged();
    Session* session_;
    std::optional<ObjectId> last_run_, last_table_;
    QComboBox* dataset_box_ = nullptr;
    QComboBox* variable_box_ = nullptr;
    QComboBox* weight_box_ = nullptr;
    QLineEdit* column_edit_ = nullptr;
    QLineEdit* zmin_edit_ = nullptr;
    QLineEdit* zmax_edit_ = nullptr;
    QComboBox* ltail_box_ = nullptr;
    QDoubleSpinBox* ltpar_spin_ = nullptr;
    QComboBox* utail_box_ = nullptr;
    QDoubleSpinBox* utpar_spin_ = nullptr;
    QCheckBox* active_check_ = nullptr;
    QLabel* status_ = nullptr;
};

// ---- back-transform ----------------------------------------------------------------------------
class BackTransformDialog : public QDialog {
    Q_OBJECT
public:
    explicit BackTransformDialog(Session* session, QWidget* parent = nullptr);
    void reloadChoices();
    bool setTable(ObjectId id);
    bool setGrid(ObjectId id);
    bool setBand(const QString& band);
    bool run();
    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const noexcept { return last_output_; }
    [[nodiscard]] QString statusText() const;

private:
    void onGridChanged();
    Session* session_;
    std::optional<ObjectId> last_run_, last_output_;
    QComboBox* table_box_ = nullptr;
    QComboBox* grid_box_ = nullptr;
    QComboBox* band_box_ = nullptr;
    QLabel* status_ = nullptr;
};

// ---- indicator model set -------------------------------------------------------------------------
class IndicatorModelsDialog : public QDialog {
    Q_OBJECT
public:
    explicit IndicatorModelsDialog(Session* session, QWidget* parent = nullptr);
    void reloadChoices();
    bool setDataset(ObjectId id);
    bool setVariable(const QString& column);
    void setCutoffs(const std::vector<double>& cutoffs);
    // Cutoffs at the data quantiles k/(n+1), k = 1..n (needs a dataset and variable).
    bool fillQuantiles(int n);
    bool setModelForAll(ObjectId model);
    bool setRowModel(int row, ObjectId model);
    void setMedianIk(bool on);
    void setScaleSills(bool on);
    void setName(const QString& name);
    void setMakeActive(bool on);
    [[nodiscard]] int rowCount() const;
    // The set from the table (models rescaled when "scale sills" is on).
    [[nodiscard]] Result<IndicatorModelSet> buildSet() const;
    // Edit mode: shows and replaces this set; nullopt = create mode.
    bool editSet(std::optional<ObjectId> id);
    std::optional<ObjectId> accept_set();
    [[nodiscard]] QString statusText() const;

private:
    void onDatasetChanged();
    void addRow(double cutoff, std::optional<ObjectId> model);
    void fillModelCombo(QComboBox* box) const;
    [[nodiscard]] std::vector<double> dataValues() const;
    Session* session_;
    std::optional<ObjectId> edited_;
    // Review UI M7: the models of the edited set; rows start on "(stored model k)".
    std::vector<VariogramModel> stored_models_;
    QComboBox* dataset_box_ = nullptr;
    QComboBox* variable_box_ = nullptr;
    QComboBox* model_box_ = nullptr;
    QTableWidget* table_ = nullptr;
    QSpinBox* quantile_spin_ = nullptr;
    QCheckBox* median_check_ = nullptr;
    QCheckBox* scale_check_ = nullptr;
    QLineEdit* name_edit_ = nullptr;
    QCheckBox* active_check_ = nullptr;
    QLabel* status_ = nullptr;
};

}  // namespace gw::ui::data
