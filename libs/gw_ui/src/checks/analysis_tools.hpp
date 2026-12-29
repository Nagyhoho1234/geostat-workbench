#pragma once
// =============================================================================
//  checks/analysis_tools.hpp — WS12 GUI entry points on the main window
// =============================================================================
//  install(window) adds an "Analysis" menu (before Help) with
//    Krige…                 KrigeDialog (native.krige3d / gs.kriging2d / GSLIB kt3d)
//    Grid data…             GridDataDialog (gs.idw, gs.rbf, gs.min_curvature, … ; E-G-10)
//    Simulate…              SimulateDialog (I3: native.sgsim / native.sisim /
//                           GSLIB sgsim / sisim)
//    Postsim…               PostsimDialog (I3: E-type, probability, quantile,
//                           interval of a GridStack)
//    Check reproduction…    ReproductionPanel page (realization stack, or the
//                           stack selected in the project tree)
//    3D view                VolumeView page of the Grid / GridStack selected in
//                           the project tree (else the most recent one)
//  and opens a stored ReproductionCheck when it is activated in the tree.
//  I3: project-tree context-menu entries (ProjectTreeWidget hook):
//    Dataset, VariogramModel, GridDef      Krige…, Simulate… (Dataset, GridDef: Grid data…)
//    IndicatorModelSet, TransformTable     Simulate…
//    GridStack                             Check reproduction…, Postsim…, 3D view
//    Grid                                  3D view
//  The dialogs open with the object preselected.
//  The pages are closable tabs of MainWindow::pages() and are dropped before
//  the project is replaced (they show project objects).
//
//  Uses only MainWindow's public API (addPage, pages(), menuBar(),
//  projectTree(), toolbox()), so the shell does not depend on it; the
//  application calls install() once (apps/workbench, E-WS12-4). Installing
//  twice returns the existing instance.
// =============================================================================

#include "gw/model/ids.hpp"

#include <QList>
#include <QObject>

#include <optional>

class QAction;
class QMenu;
class QWidget;

namespace gw::ui {
class MainWindow;
}

namespace gw::ui::krige {
class KrigeDialog;
class CokrigeDialog;
class IndicatorKrigeDialog;
class GridDataDialog;
}
namespace gw::ui::checks {
class ReproductionPanel;
}
namespace gw::ui::sim {
class SimulateDialog;
class PostsimDialog;
}
namespace gw::ui::view3d {
class VolumeView;
}

namespace gw::ui::checks {

class AnalysisTools : public QObject {
    Q_OBJECT
public:
    static AnalysisTools* install(MainWindow* window);
    [[nodiscard]] static AnalysisTools* of(MainWindow* window);

    [[nodiscard]] QMenu* menu() const noexcept { return menu_; }
    [[nodiscard]] QAction* krigeAction() const noexcept { return krige_act_; }
    [[nodiscard]] QAction* gridDataAction() const noexcept { return grid_data_act_; }
    [[nodiscard]] QAction* cokrigeAction() const noexcept { return cokrige_act_; }
    [[nodiscard]] QAction* indicatorKrigeAction() const noexcept { return ik_act_; }
    [[nodiscard]] QAction* simulateAction() const noexcept { return sim_act_; }
    [[nodiscard]] QAction* postsimAction() const noexcept { return postsim_act_; }
    [[nodiscard]] QAction* reproductionAction() const noexcept { return repro_act_; }
    [[nodiscard]] QAction* view3dAction() const noexcept { return view3d_act_; }

    // Creates (once) and shows the dialog (shown only when the window is interactive).
    // preselect: an input object (dataset, model, grid definition, …) to choose.
    krige::KrigeDialog* openKrigeDialog(std::optional<ObjectId> preselect = std::nullopt);
    [[nodiscard]] krige::KrigeDialog* krigeDialog() const noexcept { return krige_; }
    // Leftovers item 3: cokriging (preselect: dataset, grid definition, coregionalization model).
    krige::CokrigeDialog* openCokrigeDialog(std::optional<ObjectId> preselect = std::nullopt);
    [[nodiscard]] krige::CokrigeDialog* cokrigeDialog() const noexcept { return cokrige_; }
    // D46: Analysis > Indicator kriging… (also on indicator model sets in the tree).
    krige::IndicatorKrigeDialog* openIndicatorKrigeDialog(std::optional<ObjectId> preselect = std::nullopt);
    [[nodiscard]] krige::IndicatorKrigeDialog* indicatorKrigeDialog() const noexcept { return ik_; }
    // Leftovers round (E-G-10): deterministic gridding (gs.idw, gs.rbf, …).
    krige::GridDataDialog* openGridDataDialog(std::optional<ObjectId> preselect = std::nullopt);
    [[nodiscard]] krige::GridDataDialog* gridDataDialog() const noexcept { return grid_data_; }
    sim::SimulateDialog* openSimulateDialog(std::optional<ObjectId> preselect = std::nullopt);
    [[nodiscard]] sim::SimulateDialog* simulateDialog() const noexcept { return sim_; }
    // stack: the GridStack to preselect (else the tree selection / the most recent one).
    sim::PostsimDialog* openPostsimDialog(std::optional<ObjectId> stack = std::nullopt);
    [[nodiscard]] sim::PostsimDialog* postsimDialog() const noexcept { return postsim_; }
    // id: a GridStack (preselected) or a ReproductionCheck (shown); nullopt = the panel as is.
    ReproductionPanel* openReproduction(std::optional<ObjectId> id = std::nullopt);
    // Opens (or raises) a 3D view of a Grid or GridStack; nullptr for other kinds.
    view3d::VolumeView* open3DView(ObjectId id);
    [[nodiscard]] QList<QWidget*> pages() const { return pages_; }

private:
    explicit AnalysisTools(MainWindow* window);
    void addTab(QWidget* page, const QString& title);
    void dropPages();
    [[nodiscard]] std::optional<ObjectId> selectedOrLatest(bool grids) const;
    void addTreeEntries(QMenu& menu, ObjectId id, ObjectKind kind);
    void openResult(ObjectId id);

    MainWindow* window_;
    QMenu* menu_ = nullptr;
    QAction* krige_act_ = nullptr;
    QAction* grid_data_act_ = nullptr;
    QAction* cokrige_act_ = nullptr;
    QAction* ik_act_ = nullptr;
    QAction* sim_act_ = nullptr;
    QAction* postsim_act_ = nullptr;
    QAction* repro_act_ = nullptr;
    QAction* view3d_act_ = nullptr;
    krige::KrigeDialog* krige_ = nullptr;
    krige::CokrigeDialog* cokrige_ = nullptr;
    krige::IndicatorKrigeDialog* ik_ = nullptr;
    krige::GridDataDialog* grid_data_ = nullptr;
    sim::SimulateDialog* sim_ = nullptr;
    sim::PostsimDialog* postsim_ = nullptr;
    ReproductionPanel* repro_ = nullptr;
    QList<QWidget*> pages_;
};

}  // namespace gw::ui::checks
