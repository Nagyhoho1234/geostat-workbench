#include "data/data_tools.hpp"

#include "data/data_dialogs.hpp"

#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"

#include <QAction>
#include <QMenu>
#include <QMenuBar>

namespace gw::ui::data {

DataTools* DataTools::of(MainWindow* window) {
    return window ? window->findChild<DataTools*>(QStringLiteral("dataTools"), Qt::FindDirectChildrenOnly) : nullptr;
}

DataTools* DataTools::install(MainWindow* window) {
    if (auto* existing = of(window)) return existing;
    return new DataTools(window);
}

DataTools::DataTools(MainWindow* window) : QObject(window), window_(window) {
    setObjectName(QStringLiteral("dataTools"));
    menu_ = new QMenu(tr("&Data"), window_);
    menu_->setObjectName(QStringLiteral("dataMenu"));
    connect(menu_->addAction(tr("New &grid definition…")), &QAction::triggered, this, [this] { openGridDefDialog(); });
    menu_->addSeparator();
    connect(menu_->addAction(tr("&Decluster…")), &QAction::triggered, this, [this] { openDeclusDialog(); });
    connect(menu_->addAction(tr("&Normal score…")), &QAction::triggered, this, [this] { openNscoreDialog(); });
    connect(menu_->addAction(tr("&Back-transform…")), &QAction::triggered, this, [this] { openBackTransformDialog(); });
    menu_->addSeparator();
    connect(menu_->addAction(tr("&Indicator models…")), &QAction::triggered, this,
            [this] { openIndicatorModelsDialog(); });
    // Before "Analysis" when installed, else before "Help".
    QAction* before = nullptr;
    for (QAction* a : window_->menuBar()->actions()) {
        const QString t = a->text().remove(QLatin1Char('&'));
        if (t == QStringLiteral("Analysis")) {
            before = a;
            break;
        }
        if (t == QStringLiteral("Help")) before = a;
    }
    if (before) window_->menuBar()->insertMenu(before, menu_);
    else window_->menuBar()->addMenu(menu_);
    window_->projectTree()->addContextMenuHook(
        [this](QMenu& menu, ObjectId id, ObjectKind kind) { addTreeEntries(menu, id, kind); });
}

template <class D>
void DataTools::present(D* dialog) {
    if (window_->isInteractive()) {
        dialog->show();
        dialog->raise();
    }
}

void DataTools::addTreeEntries(QMenu& menu, ObjectId id, ObjectKind kind) {
    auto add = [&](const QString& text, auto fn) { connect(menu.addAction(text), &QAction::triggered, this, fn); };
    switch (kind) {
        case ObjectKind::Dataset:
            add(tr("New grid definition…"), [this, id] { openGridDefDialog(id); });
            add(tr("Decluster…"), [this, id] { openDeclusDialog(id); });
            add(tr("Normal score…"), [this, id] { openNscoreDialog(id); });
            break;
        case ObjectKind::GridDef: add(tr("Edit grid definition…"), [this, id] { openGridDefDialog(id); }); break;
        case ObjectKind::Grid:
        case ObjectKind::TransformTable: add(tr("Back-transform…"), [this, id] { openBackTransformDialog(id); }); break;
        case ObjectKind::IndicatorModelSet:
            add(tr("Edit indicator models…"), [this, id] { openIndicatorModelsDialog(id); });
            break;
        case ObjectKind::VariogramModel: add(tr("Indicator models…"), [this, id] { openIndicatorModelsDialog(id); }); break;
        default: break;
    }
}

GridDefDialog* DataTools::openGridDefDialog(std::optional<ObjectId> id) {
    if (!grid_) grid_ = new GridDefDialog(window_->session(), window_);
    else grid_->reloadChoices();
    const Project& p = window_->session()->project();
    grid_->editGrid(std::nullopt);
    if (id && p.get(Ref<Dataset>{*id})) grid_->setDataset(*id);
    else if (id && p.get(Ref<GridDef>{*id})) grid_->editGrid(*id);
    present(grid_);
    return grid_;
}

DeclusDialog* DataTools::openDeclusDialog(std::optional<ObjectId> dataset) {
    if (!declus_) declus_ = new DeclusDialog(window_->session(), window_);
    else declus_->reloadChoices();
    if (dataset) declus_->setDataset(*dataset);
    present(declus_);
    return declus_;
}

NscoreDialog* DataTools::openNscoreDialog(std::optional<ObjectId> dataset) {
    if (!nscore_) nscore_ = new NscoreDialog(window_->session(), window_);
    else nscore_->reloadChoices();
    if (dataset) nscore_->setDataset(*dataset);
    present(nscore_);
    return nscore_;
}

BackTransformDialog* DataTools::openBackTransformDialog(std::optional<ObjectId> id) {
    if (!backtr_) backtr_ = new BackTransformDialog(window_->session(), window_);
    else backtr_->reloadChoices();
    if (id) {
        if (!backtr_->setGrid(*id)) backtr_->setTable(*id);
    }
    present(backtr_);
    return backtr_;
}

IndicatorModelsDialog* DataTools::openIndicatorModelsDialog(std::optional<ObjectId> id) {
    if (!ims_) ims_ = new IndicatorModelsDialog(window_->session(), window_);
    else ims_->reloadChoices();
    const Project& p = window_->session()->project();
    ims_->editSet(std::nullopt);
    if (id && p.get(Ref<IndicatorModelSet>{*id})) ims_->editSet(*id);
    else if (id && p.get(Ref<VariogramModel>{*id})) ims_->setModelForAll(*id);
    present(ims_);
    return ims_;
}

}  // namespace gw::ui::data
