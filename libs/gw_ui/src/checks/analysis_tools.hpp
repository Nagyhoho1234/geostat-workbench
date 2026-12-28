#pragma once
// =============================================================================
//  checks/analysis_tools.hpp — WS12 GUI entry points on the main window
// =============================================================================
//  install(window) adds an "Analysis" menu (before Help) with
//    Krige…                 KrigeDialog (native.krige3d / gs.kriging2d / GSLIB kt3d)
//    Check reproduction…    ReproductionPanel page (realization stack, or the
//                           stack selected in the project tree)
//    3D view                VolumeView page of the Grid / GridStack selected in
//                           the project tree (else the most recent one)
//  and opens a stored ReproductionCheck when it is activated in the tree.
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
}
namespace gw::ui::checks {
class ReproductionPanel;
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
    [[nodiscard]] QAction* reproductionAction() const noexcept { return repro_act_; }
    [[nodiscard]] QAction* view3dAction() const noexcept { return view3d_act_; }

    // Creates (once) and shows the dialog (shown only when the window is interactive).
    krige::KrigeDialog* openKrigeDialog();
    [[nodiscard]] krige::KrigeDialog* krigeDialog() const noexcept { return krige_; }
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

    MainWindow* window_;
    QMenu* menu_ = nullptr;
    QAction* krige_act_ = nullptr;
    QAction* repro_act_ = nullptr;
    QAction* view3d_act_ = nullptr;
    krige::KrigeDialog* krige_ = nullptr;
    ReproductionPanel* repro_ = nullptr;
    QList<QWidget*> pages_;
};

}  // namespace gw::ui::checks
