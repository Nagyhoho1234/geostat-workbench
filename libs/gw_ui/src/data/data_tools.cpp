#include "data/data_tools.hpp"

#include "data/csv_import.hpp"
#include "data/data_dialogs.hpp"

#include "gw/app/grid_export.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"

#include <QAction>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>

#include <filesystem>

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
    auto* csvAct = menu_->addAction(tr("Import &CSV points…"));
    csvAct->setObjectName(QStringLiteral("importCsvAction"));
    connect(csvAct, &QAction::triggered, this, [this] { importCsvInteractive(); });
    menu_->addSeparator();
    connect(menu_->addAction(tr("New &grid definition…")), &QAction::triggered, this, [this] { openGridDefDialog(); });
    menu_->addSeparator();
    connect(menu_->addAction(tr("&Decluster…")), &QAction::triggered, this, [this] { openDeclusDialog(); });
    connect(menu_->addAction(tr("&Normal score…")), &QAction::triggered, this, [this] { openNscoreDialog(); });
    connect(menu_->addAction(tr("&Back-transform…")), &QAction::triggered, this, [this] { openBackTransformDialog(); });
    menu_->addSeparator();
    connect(menu_->addAction(tr("&Indicator models…")), &QAction::triggered, this,
            [this] { openIndicatorModelsDialog(); });
    menu_->addSeparator();
    connect(menu_->addAction(tr("&Export grid…")), &QAction::triggered, this, [this] { exportGridInteractive(); });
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
            add(tr("Back-transform…"), [this, id] { openBackTransformDialog(id); });
            add(tr("Export grid…"), [this, id] { exportGridInteractive(id); });
            break;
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

bool DataTools::exportGrid(ObjectId grid, const QString& path, const QString& band) {
    last_error_.clear();
    const Grid* g = window_->session()->project().get(Ref<Grid>{grid});
    if (!g) {
        last_error_ = tr("Choose a grid");
        return false;
    }
    auto r = app::export_grid(*g, std::filesystem::path(path.toStdWString()), stdstr(band));
    if (!r) {
        last_error_ = qstr(r.error().message);
        return false;
    }
    window_->session()->reportMessage(tr("Exported %1 to %2").arg(qstr(window_->session()->project().name_of(grid)), path));
    return true;
}

void DataTools::exportGridInteractive(std::optional<ObjectId> grid) {
    const Project& p = window_->session()->project();
    if (!grid) {
        if (auto s = window_->projectTree()->selectedObject(); s && p.get(Ref<Grid>{*s})) grid = s;
        else {
            const auto all = p.list(ObjectKind::Grid);
            if (!all.empty()) grid = all.back();
        }
    }
    const Grid* g = grid ? p.get(Ref<Grid>{*grid}) : nullptr;
    if (!g || !window_->isInteractive()) return;
    const QString path = QFileDialog::getSaveFileName(
        window_, tr("Export grid"), qstr(p.name_of(*grid)),
        tr("GeoEAS (*.dat);;Surfer 7 grid (*.grd);;GeoTIFF (*.tif);;ESRI ASCII (*.asc);;VTK (*.vtk)"));
    if (path.isEmpty()) return;
    QString band;
    if (!path.endsWith(QStringLiteral(".dat"), Qt::CaseInsensitive) && g->band_names.size() > 1) {
        QStringList names;
        for (const auto& b : g->band_names) names << qstr(b);
        bool ok = false;
        band = QInputDialog::getItem(window_, tr("Export grid"), tr("Band"), names, 0, false, &ok);
        if (!ok) return;
    }
    if (!exportGrid(*grid, path, band)) QMessageBox::warning(window_, tr("Export grid"), last_error_);
}

std::optional<ObjectId> DataTools::importCsv(const QString& path, const csv::ReadOptions& read,
                                             const geoeas::PointSpec& spec) {
    last_error_.clear();
    Session* session = window_->session();
    geoeas::PointSpec s = spec;
    if (s.name.empty()) s.name = stdstr(QFileInfo(path).completeBaseName());
    auto ds = csv::read_points(std::filesystem::path(path.toStdWString()), s, read);
    if (!ds) {
        session->reportError(tr("Import %1").arg(QFileInfo(path).fileName()), ds.error());
        last_error_ = qstr(ds.error().message);
        return std::nullopt;
    }
    const QString name = qstr(ds->name);
    const std::size_t rows = ds->row_count();
    auto id = session->addObject(ObjectValue{std::move(*ds)}, name);
    if (!id) {
        last_error_ = session->lastError();
        return std::nullopt;
    }
    ActiveSelection a = session->project().active();
    a.dataset = Ref<Dataset>{*id};
    a.variables.clear();
    a.weight_set.reset();
    session->setActive(std::move(a));
    session->reportMessage(tr("Imported %1 (%2 points) from %3").arg(name).arg(rows).arg(QFileInfo(path).fileName()));
    window_->showObject(*id);
    return id;
}

void DataTools::importCsvInteractive() {
    if (!window_->isInteractive()) return;
    const QString path = QFileDialog::getOpenFileName(window_, tr("Import CSV points"), AppSettings::lastDirectory(),
                                                      tr("Delimited text (*.csv *.txt *.tsv *.dat);;All files (*)"));
    if (path.isEmpty()) return;
    AppSettings::setLastDirectory(QFileInfo(path).absolutePath());
    CsvImportDialog dlg(path, window_);
    if (dlg.exec() != QDialog::Accepted || !dlg.isValid()) return;
    if (!importCsv(path, dlg.readOptions(), dlg.pointSpec()))
        QMessageBox::warning(window_, tr("Import CSV"), last_error_);
}

}  // namespace gw::ui::data
