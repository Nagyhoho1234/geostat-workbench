#include "data/data_tools.hpp"

#include "data/csv_import.hpp"
#include "data/data_dialogs.hpp"

#include "gw/app/crs_tools.hpp"
#include "gw/app/grid_export.hpp"
#include "gw/app/grid_import.hpp"
#include "gw/app/vector_import.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"

#include <QAction>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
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
    auto* vectorAct = menu_->addAction(tr("Import &vector points…"));
    vectorAct->setObjectName(QStringLiteral("importVectorAction"));
    vectorAct->setEnabled(app::vector_import_available());
    if (!vectorAct->isEnabled()) vectorAct->setToolTip(tr("Needs GDAL, which is not in this build"));
    connect(vectorAct, &QAction::triggered, this, [this] { importVectorInteractive(); });
    auto* gridAct = menu_->addAction(tr("Import g&rid…"));
    gridAct->setObjectName(QStringLiteral("importGridAction"));
    connect(gridAct, &QAction::triggered, this, [this] { importGridInteractive(); });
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
            add(tr("Set CRS…"), [this, id] { setCrsInteractive(id); });
            break;
        case ObjectKind::GridDef: add(tr("Edit grid definition…"), [this, id] { openGridDefDialog(id); }); break;
        case ObjectKind::Grid:
            add(tr("Back-transform…"), [this, id] { openBackTransformDialog(id); });
            add(tr("Export grid…"), [this, id] { exportGridInteractive(id); });
            add(tr("Set CRS…"), [this, id] { setCrsInteractive(id); });
            break;
        case ObjectKind::TransformTable: add(tr("Back-transform…"), [this, id] { openBackTransformDialog(id); }); break;
        case ObjectKind::IndicatorModelSet:
            add(tr("Edit indicator models…"), [this, id] { openIndicatorModelsDialog(id); });
            break;
        case ObjectKind::VariogramModel: add(tr("Indicator models…"), [this, id] { openIndicatorModelsDialog(id); }); break;
        default: break;
    }
}

bool DataTools::setCrs(ObjectId id, const QString& text) {
    last_error_.clear();
    Session* session = window_->session();
    Project& p = session->project();
    auto crs = app::parse_crs(text.toStdString());
    if (!crs) {
        last_error_ = formatError(crs.error());
        return false;
    }
    std::optional<ObjectValue> value;
    if (const auto* d = p.get(Ref<Dataset>{id})) {
        Dataset copy = *d;
        copy.crs = *crs;
        value = ObjectValue{std::move(copy)};
    } else if (const auto* g = p.get(Ref<Grid>{id})) {
        Grid copy = *g;
        copy.crs = *crs;
        value = ObjectValue{std::move(copy)};
    } else {
        last_error_ = tr("Only datasets and grids store a CRS; other results take their inputs' CRS.");
        return false;
    }
    if (!session->execute(replace_object(p, id, std::move(*value), std::nullopt, "Set CRS"))) {
        last_error_ = session->lastError();
        return false;
    }
    session->reportMessage(tr("CRS of %1: %2").arg(qstr(p.name_of(id)), qstr(crs->label())));
    return true;
}

void DataTools::setCrsInteractive(ObjectId id) {
    if (!window_->isInteractive()) return;
    const Project& p = window_->session()->project();
    Crs cur;
    if (const auto* d = p.get(Ref<Dataset>{id})) cur = d->crs;
    else if (const auto* g = p.get(Ref<Grid>{id})) cur = g->crs;
    bool ok = false;
    const QString initial = cur.epsg ? QStringLiteral("EPSG:%1").arg(*cur.epsg) : qstr(cur.wkt);
    const QString text = QInputDialog::getText(
        window_, tr("Set CRS"),
        tr("Coordinate reference system of %1 (EPSG:n, WKT or PROJ string; empty = none).\n"
           "A label only: the coordinates are not reprojected.")
            .arg(qstr(p.name_of(id))),
        QLineEdit::Normal, initial, &ok);
    if (!ok) return;
    if (!setCrs(id, text)) QMessageBox::warning(window_, tr("Set CRS"), last_error_);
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

std::optional<ObjectId> DataTools::importVector(const QString& path, const app::VectorImportOptions& options) {
    last_error_.clear();
    Session* session = window_->session();
    auto imp = app::import_vector_points(std::filesystem::path(path.toStdWString()), options);
    if (!imp) {
        session->reportError(tr("Import %1").arg(QFileInfo(path).fileName()), imp.error());
        last_error_ = qstr(imp.error().message);
        return std::nullopt;
    }
    const QString name = qstr(imp->dataset.name);
    const std::size_t rows = imp->dataset.row_count();
    const std::string crs_label = imp->dataset.crs.empty() ? std::string() : imp->dataset.crs.label();
    auto id = session->addObject(ObjectValue{std::move(imp->dataset)}, name);
    if (!id) {
        last_error_ = session->lastError();
        return std::nullopt;
    }
    ActiveSelection a = session->project().active();
    a.dataset = Ref<Dataset>{*id};
    a.variables.clear();
    a.weight_set.reset();
    session->setActive(std::move(a));
    QString msg = tr("Imported %1 (%2 points, layer %3) from %4")
                      .arg(name)
                      .arg(rows)
                      .arg(qstr(imp->layer), QFileInfo(path).fileName());
    if (!crs_label.empty()) msg += tr("; CRS %1").arg(qstr(crs_label));
    if (!imp->text_fields.empty()) msg += tr("; %1 text field(s) left out").arg(imp->text_fields.size());
    session->reportMessage(msg);
    window_->showObject(*id);
    return id;
}

void DataTools::importVectorInteractive() {
    if (!window_->isInteractive()) return;
    const QString path = QFileDialog::getOpenFileName(
        window_, tr("Import vector points"), AppSettings::lastDirectory(),
        tr("Vector files (*.shp *.gpkg *.geojson *.json *.gml *.gpx *.kml *.kmz *.mif *.tab *.dxf);;All files (*)"));
    if (path.isEmpty()) return;
    AppSettings::setLastDirectory(QFileInfo(path).absolutePath());
    auto info = app::inspect_vector(std::filesystem::path(path.toStdWString()));
    if (!info) {
        QMessageBox::warning(window_, tr("Import vector points"), qstr(info.error().message));
        return;
    }
    app::VectorImportOptions options;
    QStringList layers;
    for (const auto& l : info->layers)
        if (l.points > 0 && l.other == 0) layers << qstr(l.name);
    if (layers.isEmpty()) {
        QMessageBox::warning(window_, tr("Import vector points"),
                             tr("The file has no point layer. Lines and polygons are not imported as data."));
        return;
    }
    if (layers.size() > 1) {
        bool ok = false;
        const QString layer = QInputDialog::getItem(window_, tr("Import vector points"), tr("Layer"), layers, 0, false, &ok);
        if (!ok) return;
        options.layer = stdstr(layer);
    } else {
        options.layer = stdstr(layers.front());
    }
    if (!importVector(path, options)) QMessageBox::warning(window_, tr("Import vector points"), last_error_);
}

std::optional<ObjectId> DataTools::importGrid(const QString& path, std::optional<ObjectId> geoeasDef, bool addGridDef) {
    last_error_.clear();
    Session* session = window_->session();
    app::GridImportOptions options;
    if (geoeasDef) {
        const GridDef* def = session->project().get(Ref<GridDef>{*geoeasDef});
        if (!def) {
            last_error_ = tr("Choose a grid definition");
            return std::nullopt;
        }
        options.geoeas_def = *def;
    }
    auto imp = app::import_grid(std::filesystem::path(path.toStdWString()), options);
    if (!imp) {
        session->reportError(tr("Import %1").arg(QFileInfo(path).fileName()), imp.error());
        last_error_ = qstr(imp.error().message);
        return std::nullopt;
    }
    const QString name = QFileInfo(path).completeBaseName();
    const GridDef def = imp->grid.def;
    const Crs crs = imp->grid.crs;
    auto id = session->addObject(ObjectValue{std::move(imp->grid)}, name);
    if (!id) {
        last_error_ = session->lastError();
        return std::nullopt;
    }
    if (addGridDef && !session->addObject(ObjectValue{def}, tr("%1 grid").arg(name))) {
        last_error_ = session->lastError();
        return std::nullopt;
    }
    session->reportMessage(tr("Imported grid %1 (%2 x %3, %4 blank) from %5")
                               .arg(name)
                               .arg(def.nx)
                               .arg(def.ny)
                               .arg(imp->blank_cells)
                               .arg(QFileInfo(path).fileName()) +
                           (crs.empty() ? QString() : tr("; CRS %1").arg(qstr(crs.label()))));
    window_->showObject(*id);
    return id;
}

void DataTools::importGridInteractive() {
    if (!window_->isInteractive()) return;
    const QString path = QFileDialog::getOpenFileName(
        window_, tr("Import grid"), AppSettings::lastDirectory(),
        tr("Grids (*.grd *.tif *.tiff *.asc *.vtk *.dat);;Surfer grid (*.grd);;GeoTIFF (*.tif *.tiff);;"
           "ESRI ASCII (*.asc);;VTK (*.vtk);;GeoEAS (*.dat);;All files (*)"));
    if (path.isEmpty()) return;
    AppSettings::setLastDirectory(QFileInfo(path).absolutePath());
    const Project& p = window_->session()->project();
    std::optional<ObjectId> def;
    auto format = app::export_format_for(std::filesystem::path(path.toStdWString()));
    if (format && *format == app::GridExportFormat::GeoEas) {
        // A GeoEAS file has no geometry: one of the project's grid definitions.
        const auto defs = p.list(ObjectKind::GridDef);
        if (defs.empty()) {
            QMessageBox::warning(window_, tr("Import grid"),
                                 tr("A GeoEAS grid file has no geometry. Create a grid definition first "
                                    "(Data > New grid definition…)."));
            return;
        }
        QStringList names;
        for (ObjectId d : defs) names << qstr(p.name_of(d));
        bool ok = false;
        const QString chosen = QInputDialog::getItem(window_, tr("Import grid"), tr("Grid definition"), names, 0, false, &ok);
        if (!ok) return;
        def = defs[static_cast<std::size_t>(names.indexOf(chosen))];
    }
    const bool addDef = !def && QMessageBox::question(window_, tr("Import grid"),
                                                      tr("Also add the grid's geometry as a grid definition?")) ==
                                    QMessageBox::Yes;
    if (!importGrid(path, def, addDef)) QMessageBox::warning(window_, tr("Import grid"), last_error_);
}

}  // namespace gw::ui::data
