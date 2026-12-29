#include "checks/analysis_tools.hpp"

#include "checks/reproduction_panel.hpp"
#include "krige/cokrige_dialog.hpp"
#include "krige/ik_dialog.hpp"
#include "krige/grid_data_dialog.hpp"
#include "krige/krige_dialog.hpp"
#include "sim/simulate_dialog.hpp"
#include "view3d/volume_view.hpp"

#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QTabWidget>

namespace gw::ui::checks {

AnalysisTools* AnalysisTools::of(MainWindow* window) {
    return window ? window->findChild<AnalysisTools*>(QStringLiteral("analysisTools"), Qt::FindDirectChildrenOnly)
                  : nullptr;
}

AnalysisTools* AnalysisTools::install(MainWindow* window) {
    if (auto* existing = of(window)) return existing;
    return new AnalysisTools(window);
}

AnalysisTools::AnalysisTools(MainWindow* window) : QObject(window), window_(window) {
    setObjectName(QStringLiteral("analysisTools"));
    menu_ = new QMenu(tr("&Analysis"), window_);
    menu_->setObjectName(QStringLiteral("analysisMenu"));
    krige_act_ = menu_->addAction(tr("&Krige…"));
    cokrige_act_ = menu_->addAction(tr("C&okriging…"));
    cokrige_act_->setObjectName(QStringLiteral("cokrigeAction"));
    ik_act_ = menu_->addAction(tr("&Indicator kriging…"));
    ik_act_->setObjectName(QStringLiteral("indicatorKrigeAction"));
    grid_data_act_ = menu_->addAction(tr("&Grid data…"));
    sim_act_ = menu_->addAction(tr("&Simulate…"));
    postsim_act_ = menu_->addAction(tr("&Postsim…"));
    menu_->addSeparator();
    repro_act_ = menu_->addAction(tr("Check &reproduction…"));
    view3d_act_ = menu_->addAction(tr("&3D view"));
    QAction* help = nullptr;
    for (QAction* a : window_->menuBar()->actions())
        if (a->text().remove(QLatin1Char('&')) == QStringLiteral("Help")) help = a;
    if (help) window_->menuBar()->insertMenu(help, menu_);
    else window_->menuBar()->addMenu(menu_);

    connect(krige_act_, &QAction::triggered, this, [this] { openKrigeDialog(); });
    connect(grid_data_act_, &QAction::triggered, this, [this] { openGridDataDialog(); });
    connect(cokrige_act_, &QAction::triggered, this, [this] { openCokrigeDialog(); });
    connect(ik_act_, &QAction::triggered, this, [this] { openIndicatorKrigeDialog(); });
    connect(sim_act_, &QAction::triggered, this, [this] { openSimulateDialog(); });
    connect(postsim_act_, &QAction::triggered, this, [this] { openPostsimDialog(); });
    window_->projectTree()->addContextMenuHook(
        [this](QMenu& menu, ObjectId id, ObjectKind kind) { addTreeEntries(menu, id, kind); });
    connect(repro_act_, &QAction::triggered, this, [this] { openReproduction(selectedOrLatest(false)); });
    connect(view3d_act_, &QAction::triggered, this, [this] {
        if (auto id = selectedOrLatest(true)) open3DView(*id);
    });
    connect(window_->projectTree(), &ProjectTreeWidget::objectActivated, this, [this](ObjectId id) {
        if (window_->session()->project().get(Ref<ReproductionCheck>{id})) openReproduction(id);
    });
    connect(window_->pages(), &QTabWidget::tabCloseRequested, this, [this](int index) {
        QWidget* w = window_->pages()->widget(index);
        if (!pages_.contains(w)) return;
        pages_.removeAll(w);
        if (w == repro_) repro_ = nullptr;
        window_->pages()->removeTab(index);
        w->deleteLater();
    });
    connect(window_->session(), &Session::projectAboutToBeReplaced, this, [this] { dropPages(); });
}

void AnalysisTools::addTab(QWidget* page, const QString& title) {
    pages_.append(page);
    const int i = window_->addPage(page, title);
    window_->pages()->setCurrentIndex(i);
}

void AnalysisTools::dropPages() {
    for (QWidget* w : pages_) {
        window_->pages()->removeTab(window_->pages()->indexOf(w));
        delete w;
    }
    pages_.clear();
    repro_ = nullptr;
}

std::optional<ObjectId> AnalysisTools::selectedOrLatest(bool grids) const {
    const Project& p = window_->session()->project();
    auto fits = [&](ObjectId id) {
        const auto info = p.info(id);
        if (!info) return false;
        if (grids) return info->kind == ObjectKind::Grid || info->kind == ObjectKind::GridStack;
        return info->kind == ObjectKind::GridStack || info->kind == ObjectKind::ReproductionCheck;
    };
    if (auto s = window_->projectTree()->selectedObject(); s && fits(*s)) return s;
    std::optional<ObjectId> latest;
    for (ObjectId id : p.list_all())
        if (fits(id) && (grids || p.info(id)->kind == ObjectKind::GridStack)) latest = id;
    return latest;
}

void AnalysisTools::addTreeEntries(QMenu& menu, ObjectId id, ObjectKind kind) {
    auto add = [&](const QString& text, auto fn) {
        QAction* a = menu.addAction(text);
        connect(a, &QAction::triggered, this, fn);
    };
    switch (kind) {
        case ObjectKind::Dataset:
        case ObjectKind::VariogramModel:
        case ObjectKind::GridDef:
            add(tr("Krige…"), [this, id] { openKrigeDialog(id); });
            if (kind != ObjectKind::VariogramModel) add(tr("Grid data…"), [this, id] { openGridDataDialog(id); });
            add(tr("Simulate…"), [this, id] { openSimulateDialog(id); });
            break;
        case ObjectKind::CoregionalizationModel: add(tr("Cokrige…"), [this, id] { openCokrigeDialog(id); }); break;
        case ObjectKind::IndicatorModelSet:
            add(tr("Indicator kriging…"), [this, id] { openIndicatorKrigeDialog(id); });
            add(tr("Simulate…"), [this, id] { openSimulateDialog(id); });
            break;
        case ObjectKind::TransformTable: add(tr("Simulate…"), [this, id] { openSimulateDialog(id); }); break;
        case ObjectKind::GridStack:
            add(tr("Check reproduction…"), [this, id] { openReproduction(id); });
            add(tr("Postsim…"), [this, id] { openPostsimDialog(id); });
            add(tr("3D view"), [this, id] { open3DView(id); });
            break;
        case ObjectKind::Grid: add(tr("3D view"), [this, id] { open3DView(id); }); break;
        default: break;
    }
}

void AnalysisTools::openResult(ObjectId id) {
    const Project& p = window_->session()->project();
    if (p.get(Ref<GridStack>{id})) {
        open3DView(id);
        return;
    }
    const Grid* g = p.get(Ref<Grid>{id});
    if (g && !g->def.is2d()) open3DView(id);
    else window_->openChartView(id);
}

sim::SimulateDialog* AnalysisTools::openSimulateDialog(std::optional<ObjectId> preselect) {
    if (!sim_) {
        sim_ = new sim::SimulateDialog(window_->session(), window_->toolbox(), window_);
        connect(sim_, &sim::SimulateDialog::openRequested, this, [this](ObjectId id) { openResult(id); });
        connect(sim_, &sim::SimulateDialog::runFinished, this, [this](ObjectId, bool ok) {
            if (ok && sim_->lastOutput()) window_->projectTree()->selectObject(*sim_->lastOutput());
        });
    } else {
        sim_->reloadChoices();
    }
    if (preselect) sim_->preselect(*preselect);
    if (window_->isInteractive()) {
        sim_->show();
        sim_->raise();
    }
    return sim_;
}

sim::PostsimDialog* AnalysisTools::openPostsimDialog(std::optional<ObjectId> stack) {
    if (!postsim_) {
        postsim_ = new sim::PostsimDialog(window_->session(), window_);
        connect(postsim_, &sim::PostsimDialog::openRequested, this, [this](ObjectId id) { openResult(id); });
        connect(postsim_, &sim::PostsimDialog::runFinished, this, [this](ObjectId, bool ok) {
            if (ok && postsim_->lastOutput()) window_->projectTree()->selectObject(*postsim_->lastOutput());
        });
    } else {
        postsim_->reloadChoices();
    }
    if (!stack) {
        const auto s = window_->projectTree()->selectedObject();
        if (s && window_->session()->project().get(Ref<GridStack>{*s})) stack = s;
    }
    if (stack) postsim_->setStack(*stack);
    if (window_->isInteractive()) {
        postsim_->show();
        postsim_->raise();
    }
    return postsim_;
}

krige::CokrigeDialog* AnalysisTools::openCokrigeDialog(std::optional<ObjectId> preselect) {
    if (!cokrige_) {
        cokrige_ = new krige::CokrigeDialog(window_->session(), window_);
        connect(cokrige_, &krige::CokrigeDialog::runFinished, this, [this](ObjectId, bool ok) {
            if (ok && cokrige_->lastOutput()) window_->projectTree()->selectObject(*cokrige_->lastOutput());
        });
    } else {
        cokrige_->reloadChoices();
    }
    if (preselect) {
        if (const auto info = window_->session()->project().info(*preselect)) {
            if (info->kind == ObjectKind::Dataset) cokrige_->setDataset(*preselect);
            else if (info->kind == ObjectKind::GridDef) cokrige_->setGrid(*preselect);
            else if (info->kind == ObjectKind::CoregionalizationModel) cokrige_->setCoregionalization(*preselect);
        }
    }
    if (window_->isInteractive()) {
        cokrige_->show();
        cokrige_->raise();
    }
    return cokrige_;
}

krige::IndicatorKrigeDialog* AnalysisTools::openIndicatorKrigeDialog(std::optional<ObjectId> preselect) {
    if (!ik_) {
        ik_ = new krige::IndicatorKrigeDialog(window_->session(), window_);
        connect(ik_, &krige::IndicatorKrigeDialog::runFinished, this, [this](ObjectId, bool ok) {
            if (ok && ik_->lastOutput()) window_->projectTree()->selectObject(*ik_->lastOutput());
        });
    } else {
        ik_->reloadChoices();
    }
    if (preselect) {
        if (const auto info = window_->session()->project().info(*preselect)) {
            if (info->kind == ObjectKind::Dataset) ik_->setDataset(*preselect);
            else if (info->kind == ObjectKind::GridDef) ik_->setGrid(*preselect);
            else if (info->kind == ObjectKind::IndicatorModelSet) ik_->setIndicatorModels(*preselect);
        }
    }
    if (window_->isInteractive()) {
        ik_->show();
        ik_->raise();
    }
    return ik_;
}

krige::KrigeDialog* AnalysisTools::openKrigeDialog(std::optional<ObjectId> preselect) {
    if (!krige_) {
        krige_ = new krige::KrigeDialog(window_->session(), window_->toolbox(), window_);
        connect(krige_, &krige::KrigeDialog::openRequested, this, [this](ObjectId id) { openResult(id); });
        connect(krige_, &krige::KrigeDialog::cokrigingRequested, this, [this] { openCokrigeDialog(); });
        connect(krige_, &krige::KrigeDialog::indicatorKrigingRequested, this, [this] { openIndicatorKrigeDialog(); });
        connect(krige_, &krige::KrigeDialog::runFinished, this, [this](ObjectId, bool ok) {
            if (ok && krige_->lastOutput()) window_->projectTree()->selectObject(*krige_->lastOutput());
        });
    } else {
        krige_->reloadChoices();
    }
    if (preselect) {
        if (const auto info = window_->session()->project().info(*preselect)) {
            if (info->kind == ObjectKind::Dataset) krige_->setDataset(*preselect);
            else if (info->kind == ObjectKind::VariogramModel) krige_->setModel(*preselect);
            else if (info->kind == ObjectKind::GridDef) krige_->setGrid(*preselect);
        }
    }
    if (window_->isInteractive()) {
        krige_->show();
        krige_->raise();
    }
    return krige_;
}

krige::GridDataDialog* AnalysisTools::openGridDataDialog(std::optional<ObjectId> preselect) {
    if (!grid_data_) {
        grid_data_ = new krige::GridDataDialog(window_->session(), window_);
        connect(grid_data_, &krige::GridDataDialog::openRequested, this, [this](ObjectId id) { openResult(id); });
        connect(grid_data_, &krige::GridDataDialog::runFinished, this, [this](ObjectId, bool ok) {
            if (ok && grid_data_->lastOutput()) window_->projectTree()->selectObject(*grid_data_->lastOutput());
        });
    } else {
        grid_data_->reloadChoices();
    }
    if (preselect) {
        if (const auto info = window_->session()->project().info(*preselect)) {
            if (info->kind == ObjectKind::Dataset) grid_data_->setDataset(*preselect);
            else if (info->kind == ObjectKind::GridDef) grid_data_->setGrid(*preselect);
        }
    }
    if (window_->isInteractive()) {
        grid_data_->show();
        grid_data_->raise();
    }
    return grid_data_;
}

ReproductionPanel* AnalysisTools::openReproduction(std::optional<ObjectId> id) {
    if (!repro_) {
        repro_ = new ReproductionPanel(window_->session(), window_->pages());
        addTab(repro_, tr("Reproduction check"));
    } else {
        repro_->reloadChoices();
        window_->pages()->setCurrentWidget(repro_);
    }
    if (id) {
        const Project& p = window_->session()->project();
        if (p.get(Ref<ReproductionCheck>{*id})) repro_->showCheck(*id);
        else if (p.get(Ref<GridStack>{*id})) repro_->setStack(*id);
    }
    return repro_;
}

view3d::VolumeView* AnalysisTools::open3DView(ObjectId id) {
    const Project& p = window_->session()->project();
    if (!p.get(Ref<Grid>{id}) && !p.get(Ref<GridStack>{id})) return nullptr;
    for (QWidget* w : pages_)
        if (auto* v = qobject_cast<view3d::VolumeView*>(w); v && v->source() == id) {
            window_->pages()->setCurrentWidget(w);
            return v;
        }
    auto* view = new view3d::VolumeView(window_->session(), window_->pages());
    view->setSource(id);
    addTab(view, tr("3D: %1").arg(qstr(p.name_of(id))));
    return view;
}

}  // namespace gw::ui::checks
