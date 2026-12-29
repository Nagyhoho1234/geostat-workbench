#include "gw/ui/shell/main_window.hpp"

#include "gw/model/persistence.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"
#include "gw/ui/vario/variogram_studio.hpp"
#include "charts/cross_validation_view.hpp"
#include "charts/session_chart_view.hpp"
#include "rerun/rerun_tools.hpp"
#include "toolbox/toolbox_page.hpp"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBrowser>

#include <algorithm>
#include <filesystem>

namespace gw::ui {

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setObjectName(QStringLiteral("workbenchMainWindow"));
    session_ = new Session(this);

    pages_ = new QTabWidget(this);
    pages_->setObjectName(QStringLiteral("centralPages"));
    pages_->setDocumentMode(true);
    studio_ = new VariogramStudio(session_, pages_);
    pages_->addTab(studio_, QStringLiteral("Variogram Studio"));
    setCentralWidget(pages_);
    // I2: the GSLIB Toolbox page (WS10) on WS8's binder/orchestrator.
    toolbox_ = new ToolboxPage(session_, pages_);
    addPage(toolbox_, QStringLiteral("GSLIB Toolbox"));
    pages_->setTabsClosable(true);
    for (int i = 0; i < pages_->count(); ++i)   // permanent pages have no close button
        pages_->tabBar()->setTabButton(i, QTabBar::RightSide, nullptr);
    connect(pages_, &QTabWidget::tabCloseRequested, this, [this](int index) {
        QWidget* w = pages_->widget(index);
        if (!charts_.contains(w)) return;   // only chart views close
        charts_.removeAll(w);
        pages_->removeTab(index);
        delete w;   // N-25: not deleteLater: the view holds Project& and must not outlive a replace
    });

    createActions();
    createDocks();
    createMenus();
    statusBar()->showMessage(QStringLiteral("Ready"));

    connect(session_, &Session::undoStateChanged, this, &MainWindow::updateUndoActions);
    connect(session_, &Session::documentStateChanged, this, &MainWindow::updateTitle);
    connect(session_, &Session::projectReplaced, this, &MainWindow::updateTitle);
    connect(session_, &Session::projectReplaced, this, &MainWindow::updateProperties);
    connect(session_->events(), &ProjectEvents::changed, this, &MainWindow::updateProperties);
    connect(session_, &Session::message, this, &MainWindow::appendMessage);
    connect(session_, &Session::errorOccurred, this, &MainWindow::appendError);
    connect(tree_, &ProjectTreeWidget::objectSelected, this, &MainWindow::updateProperties);
    connect(tree_, &ProjectTreeWidget::objectActivated, this, &MainWindow::showObject);
    connect(tree_, &ProjectTreeWidget::chartRequested, this, [this](ObjectId id) { openChartView(id); });
    connect(toolbox_, &ToolboxPage::openRequested, this, [this](ObjectId id) { openChartView(id); });
    connect(toolbox_, &ToolboxPage::resultsReady, this, [this](const QVector<ObjectId>& outputs) {
        updateUndoActions();
        if (outputs.isEmpty()) return;
        tree_->selectObject(outputs.front());
        updateProperties();
        session_->reportMessage(QStringLiteral("GSLIB run finished: %1 result(s)").arg(outputs.size()));
    });
    // Chart views hold the project: drop them before it is replaced.
    connect(session_, &Session::projectAboutToBeReplaced, this, [this] {
        for (QWidget* w : charts_) {
            pages_->removeTab(pages_->indexOf(w));
            delete w;
        }
        charts_.clear();
    });

    resize(1280, 860);
    if (const QByteArray g = AppSettings::windowGeometry(); !g.isEmpty()) restoreGeometry(g);
    if (const QByteArray s = AppSettings::windowState(); !s.isEmpty()) restoreState(s);
    updateTitle();
    updateUndoActions();
    updateProperties();
}

MainWindow::~MainWindow() {
    // Views holding Project& go before the Session (a child created first,
    // hence deleted first by ~QObject) destroys the project.
    for (QWidget* w : charts_) delete w;
    charts_.clear();
    // N-26: a GSLIB re-run in progress is aborted while the Session and the
    // Toolbox (whose binder it uses) still exist; ~QObject would delete the
    // Session first and the re-run tools after it.
    delete rerun::RerunTools::of(this);
    delete toolbox_;
    toolbox_ = nullptr;
}

void MainWindow::createActions() {
    newAct_ = new QAction(QStringLiteral("&New Project"), this);
    newAct_->setShortcut(QKeySequence::New);
    connect(newAct_, &QAction::triggered, this, [this] { newProject(); });

    openAct_ = new QAction(QStringLiteral("&Open Project…"), this);
    openAct_->setShortcut(QKeySequence::Open);
    connect(openAct_, &QAction::triggered, this, &MainWindow::onOpen);

    saveAct_ = new QAction(QStringLiteral("&Save"), this);
    saveAct_->setShortcut(QKeySequence::Save);
    connect(saveAct_, &QAction::triggered, this, [this] { saveProject(); });

    saveAsAct_ = new QAction(QStringLiteral("Save &As…"), this);
    saveAsAct_->setShortcut(QKeySequence::SaveAs);
    connect(saveAsAct_, &QAction::triggered, this, &MainWindow::onSaveAs);

    openPackedAct_ = new QAction(QStringLiteral("Open Pac&ked Project (.gwpz)…"), this);
    openPackedAct_->setObjectName(QStringLiteral("openPackedAction"));
    connect(openPackedAct_, &QAction::triggered, this, &MainWindow::onOpenPacked);

    savePackedAct_ = new QAction(QStringLiteral("Save Packed &Copy (.gwpz)…"), this);
    savePackedAct_->setObjectName(QStringLiteral("savePackedAction"));
    connect(savePackedAct_, &QAction::triggered, this, &MainWindow::onSavePacked);

    importGeoEasAct_ = new QAction(QStringLiteral("Import &GeoEAS Points…"), this);
    importGeoEasAct_->setObjectName(QStringLiteral("importGeoEasAction"));
    connect(importGeoEasAct_, &QAction::triggered, this, &MainWindow::onImportGeoEas);

    importVwAct_ = new QAction(QStringLiteral("Import &VarioWin Project…"), this);
    connect(importVwAct_, &QAction::triggered, this, &MainWindow::onImportVarioWin);

    quitAct_ = new QAction(QStringLiteral("E&xit"), this);
    quitAct_->setShortcut(QKeySequence::Quit);
    connect(quitAct_, &QAction::triggered, this, &QWidget::close);

    undoAct_ = new QAction(QStringLiteral("&Undo"), this);
    undoAct_->setObjectName(QStringLiteral("undoAction"));
    undoAct_->setShortcut(QKeySequence::Undo);
    connect(undoAct_, &QAction::triggered, session_, &Session::undo);

    redoAct_ = new QAction(QStringLiteral("&Redo"), this);
    redoAct_->setObjectName(QStringLiteral("redoAction"));
    redoAct_->setShortcut(QKeySequence::Redo);
    connect(redoAct_, &QAction::triggered, session_, &Session::redo);

    settingsAct_ = new QAction(QStringLiteral("&Settings…"), this);
    connect(settingsAct_, &QAction::triggered, this, &MainWindow::onSettings);

    aboutAct_ = new QAction(QStringLiteral("&About Geostatistics Workbench"), this);
    connect(aboutAct_, &QAction::triggered, this, &MainWindow::onAbout);
}

void MainWindow::createMenus() {
    QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
    file->addAction(newAct_);
    file->addAction(openAct_);
    recentMenu_ = file->addMenu(QStringLiteral("Open &Recent"));
    file->addAction(saveAct_);
    file->addAction(saveAsAct_);
    file->addSeparator();
    file->addAction(openPackedAct_);
    file->addAction(savePackedAct_);
    file->addSeparator();
    file->addAction(importGeoEasAct_);
    file->addAction(importVwAct_);
    file->addSeparator();
    file->addAction(quitAct_);
    rebuildRecentMenu();

    QMenu* edit = menuBar()->addMenu(QStringLiteral("&Edit"));
    edit->addAction(undoAct_);
    edit->addAction(redoAct_);

    viewMenu_ = menuBar()->addMenu(QStringLiteral("&View"));
    viewMenu_->addAction(treeDock_->toggleViewAction());
    viewMenu_->addAction(propertiesDock_->toggleViewAction());
    viewMenu_->addAction(logDock_->toggleViewAction());

    QMenu* tools = menuBar()->addMenu(QStringLiteral("&Tools"));
    tools->addAction(settingsAct_);

    QMenu* help = menuBar()->addMenu(QStringLiteral("&Help"));
    help->addAction(aboutAct_);
}

void MainWindow::createDocks() {
    tree_ = new ProjectTreeWidget(session_, this);
    treeDock_ = new QDockWidget(QStringLiteral("Project"), this);
    treeDock_->setObjectName(QStringLiteral("projectDock"));
    treeDock_->setWidget(tree_);
    addDockWidget(Qt::LeftDockWidgetArea, treeDock_);

    properties_ = new QTextBrowser(this);
    properties_->setObjectName(QStringLiteral("propertiesView"));
    propertiesDock_ = new QDockWidget(QStringLiteral("Properties"), this);
    propertiesDock_->setObjectName(QStringLiteral("propertiesDock"));
    propertiesDock_->setWidget(properties_);
    addDockWidget(Qt::RightDockWidgetArea, propertiesDock_);

    log_ = new QPlainTextEdit(this);
    log_->setObjectName(QStringLiteral("messageLog"));
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(2000);
    logDock_ = new QDockWidget(QStringLiteral("Messages"), this);
    logDock_->setObjectName(QStringLiteral("messagesDock"));
    logDock_->setWidget(log_);
    addDockWidget(Qt::BottomDockWidgetArea, logDock_);
    resizeDocks({logDock_}, {110}, Qt::Vertical);
    resizeDocks({treeDock_, propertiesDock_}, {260, 260}, Qt::Horizontal);
}

int MainWindow::addPage(QWidget* page, const QString& title) { return pages_->addTab(page, title); }

void MainWindow::addDock(QDockWidget* dock, Qt::DockWidgetArea area) {
    addDockWidget(area, dock);
    if (viewMenu_) viewMenu_->addAction(dock->toggleViewAction());
}

void MainWindow::rebuildRecentMenu() {
    recentMenu_->clear();
    const QStringList recent = AppSettings::recentProjects();
    for (const QString& path : recent) {
        QAction* a = recentMenu_->addAction(path);
        connect(a, &QAction::triggered, this, [this, path] {
            if (maybeDiscardChanges()) openProject(path);
        });
    }
    if (recent.isEmpty()) recentMenu_->addAction(QStringLiteral("(none)"))->setEnabled(false);
    else {
        recentMenu_->addSeparator();
        connect(recentMenu_->addAction(QStringLiteral("Clear list")), &QAction::triggered, this, [this] {
            AppSettings::clearRecentProjects();
            rebuildRecentMenu();
        });
    }
}

// ---- file actions -------------------------------------------------------------------------------

bool MainWindow::maybeDiscardChanges() {
    if (!session_->isDirty() || !interactive_) return true;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Unsaved changes"),
        QStringLiteral("The project \"%1\" has unsaved changes. Save them first?").arg(session_->displayName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel) return false;
    if (answer == QMessageBox::Save) return saveProject();
    return true;
}

QString MainWindow::askDirectory(const QString& caption, bool forSave) {
    if (!interactive_) return {};
    QString start = AppSettings::lastDirectory();
    if (start.isEmpty()) start = QDir::homePath();
    QString path;
    if (forSave) {
        path = QFileDialog::getSaveFileName(this, caption, start, QStringLiteral("Workbench project (*.gwproj)"));
        if (!path.isEmpty() && !path.endsWith(QStringLiteral(".gwproj"), Qt::CaseInsensitive))
            path += QStringLiteral(".gwproj");
    } else {
        path = QFileDialog::getExistingDirectory(this, caption, start);
    }
    if (!path.isEmpty()) AppSettings::setLastDirectory(QFileInfo(path).absolutePath());
    return path;
}

bool MainWindow::newProject() {
    if (!maybeDiscardChanges()) return false;
    session_->newProject();
    return true;
}

bool MainWindow::openProject(const QString& gwprojDir) {
    if (!session_->open(gwprojDir)) {
        if (interactive_) QMessageBox::warning(this, QStringLiteral("Open project"), session_->lastError());
        return false;
    }
    AppSettings::addRecentProject(gwprojDir);
    rebuildRecentMenu();
    return true;
}

bool MainWindow::saveProject() {
    if (session_->location().isEmpty()) {
        const QString path = askDirectory(QStringLiteral("Save project as"), true);
        return !path.isEmpty() && saveProjectAs(path);
    }
    if (!session_->save()) {
        if (interactive_) QMessageBox::warning(this, QStringLiteral("Save project"), session_->lastError());
        return false;
    }
    return true;
}

bool MainWindow::saveProjectAs(const QString& gwprojDir) {
    if (!session_->saveAs(gwprojDir)) {
        if (interactive_) QMessageBox::warning(this, QStringLiteral("Save project"), session_->lastError());
        return false;
    }
    AppSettings::addRecentProject(gwprojDir);
    rebuildRecentMenu();
    return true;
}

bool MainWindow::openPackedProject(const QString& gwpzFile, const QString& targetDir) {
    if (!maybeDiscardChanges()) return false;
    const QFileInfo fi(gwpzFile);
    QString target = targetDir;
    if (target.isEmpty()) {
        const QString base = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName();
        target = base;
        for (int k = 2; QFileInfo::exists(target); ++k) target = QStringLiteral("%1 (%2)").arg(base).arg(k);
    }
    auto dir = persistence::unpack_gwpz(std::filesystem::path(QDir::toNativeSeparators(gwpzFile).toStdWString()),
                                        std::filesystem::path(QDir::toNativeSeparators(target).toStdWString()));
    if (!dir) {
        session_->reportError(QStringLiteral("Open %1").arg(fi.fileName()), dir.error());
        if (interactive_) QMessageBox::warning(this, QStringLiteral("Open packed project"), session_->lastError());
        return false;
    }
    const QString gwproj = QString::fromStdWString(dir->wstring());
    if (!openProject(gwproj)) return false;
    session_->reportMessage(QStringLiteral("Unpacked %1 into %2").arg(fi.fileName(), QDir::toNativeSeparators(gwproj)));
    return true;
}

bool MainWindow::savePackedCopy(const QString& gwpzFile, bool includeRuns) {
    if (session_->location().isEmpty() || session_->isDirty())
        if (!saveProject()) return false;
    auto r = persistence::pack_gwpz(std::filesystem::path(QDir::toNativeSeparators(session_->location()).toStdWString()),
                                    std::filesystem::path(QDir::toNativeSeparators(gwpzFile).toStdWString()),
                                    includeRuns);
    if (!r) {
        session_->reportError(QStringLiteral("Save %1").arg(QFileInfo(gwpzFile).fileName()), r.error());
        if (interactive_) QMessageBox::warning(this, QStringLiteral("Save packed copy"), session_->lastError());
        return false;
    }
    session_->reportMessage(QStringLiteral("Packed %1 into %2").arg(session_->displayName(), gwpzFile));
    return true;
}

std::optional<ObjectId> MainWindow::importGeoEas(const QString& path, const GeoEasImportOptions& options) {
    auto ds = loadGeoEasDataset(path, options);
    if (!ds) {
        session_->reportError(QStringLiteral("Import %1").arg(QFileInfo(path).fileName()), ds.error());
        if (interactive_) QMessageBox::warning(this, QStringLiteral("Import GeoEAS"), session_->lastError());
        return std::nullopt;
    }
    const QString name = qstr(ds->name);
    const std::size_t rows = ds->row_count();
    auto id = session_->addObject(ObjectValue{std::move(*ds)}, name);
    if (!id) return std::nullopt;
    ActiveSelection a = session_->project().active();
    a.dataset = Ref<Dataset>{*id};
    a.variables.clear();
    a.weight_set.reset();
    session_->setActive(std::move(a));
    session_->reportMessage(QStringLiteral("Imported %1 (%2 points)").arg(name).arg(rows));
    showObject(*id);
    return id;
}

bool MainWindow::importVarioWinProject(const QString& vwprojPath) {
    auto r = persistence::import_vwproj(session_->project(),
                           std::filesystem::path(QDir::toNativeSeparators(vwprojPath).toStdWString()));
    if (!r) {
        session_->reportError(QStringLiteral("Import %1").arg(QFileInfo(vwprojPath).fileName()), r.error());
        if (interactive_) QMessageBox::warning(this, QStringLiteral("Import VarioWin project"), session_->lastError());
        return false;
    }
    updateUndoActions();
    session_->reportMessage(
        QStringLiteral("Imported %1 object(s) from %2").arg(r->size()).arg(QFileInfo(vwprojPath).fileName()));
    return true;
}

void MainWindow::onOpen() {
    if (!maybeDiscardChanges()) return;
    const QString path = askDirectory(QStringLiteral("Open project (.gwproj folder)"), false);
    if (!path.isEmpty()) openProject(path);
}

void MainWindow::onSaveAs() {
    const QString path = askDirectory(QStringLiteral("Save project as"), true);
    if (!path.isEmpty()) saveProjectAs(path);
}

void MainWindow::onOpenPacked() {
    if (!interactive_) return;
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open packed project"),
                                                      AppSettings::lastDirectory(),
                                                      QStringLiteral("Packed Workbench project (*.gwpz)"));
    if (path.isEmpty()) return;
    AppSettings::setLastDirectory(QFileInfo(path).absolutePath());
    openPackedProject(path);
}

void MainWindow::onSavePacked() {
    if (!interactive_) return;
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save packed copy"), AppSettings::lastDirectory(),
                                                QStringLiteral("Packed Workbench project (*.gwpz)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QStringLiteral(".gwpz"), Qt::CaseInsensitive)) path += QStringLiteral(".gwpz");
    AppSettings::setLastDirectory(QFileInfo(path).absolutePath());
    const bool runs = QMessageBox::question(this, QStringLiteral("Save packed copy"),
                                            QStringLiteral("Include the run directories (GSLIB inputs and outputs)?"),
                                            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes;
    savePackedCopy(path, runs);
}

void MainWindow::onImportGeoEas() {
    if (!interactive_) return;
    QString start = AppSettings::lastDirectory();
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import GeoEAS points"), start,
                                                      QStringLiteral("GeoEAS / GSLIB data (*.dat *.txt *.out);;All files (*)"));
    if (path.isEmpty()) return;
    AppSettings::setLastDirectory(QFileInfo(path).absolutePath());
    GeoEasImportDialog dlg(path, this);
    if (dlg.exec() != QDialog::Accepted || !dlg.isValid()) return;
    importGeoEas(path, dlg.options());
}

void MainWindow::onImportVarioWin() {
    if (!interactive_) return;
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import VarioWin project"),
                                                      AppSettings::lastDirectory(),
                                                      QStringLiteral("VarioWin project (*.vwproj);;All files (*)"));
    if (!path.isEmpty()) importVarioWinProject(path);
}

void MainWindow::onSettings() {
    SettingsDialog dlg(session_->services(), this);
    if (dlg.exec() == QDialog::Accepted) studio_->reloadSettings();
}

void MainWindow::onAbout() {
    QMessageBox::about(this, QStringLiteral("Geostatistics Workbench"),
                       QStringLiteral("<b>Geostatistics Workbench</b> %1<br>"
                                      "VarioWin views, GSLIB programs and Gridding Studio engines on one session.")
                           .arg(QApplication::applicationVersion()));
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!maybeDiscardChanges()) {
        event->ignore();
        return;
    }
    AppSettings::setWindowLayout(saveGeometry(), saveState());
    event->accept();
}

// ---- state -------------------------------------------------------------------------------------

void MainWindow::updateTitle() {
    setWindowTitle(QStringLiteral("%1[*] \u2014 Geostatistics Workbench").arg(session_->displayName()));
    setWindowModified(session_->isDirty());
}

void MainWindow::updateUndoActions() {
    undoAct_->setEnabled(session_->canUndo());
    redoAct_->setEnabled(session_->canRedo());
    const QString u = session_->undoText();
    const QString r = session_->redoText();
    undoAct_->setText(u.isEmpty() ? QStringLiteral("&Undo") : QStringLiteral("&Undo %1").arg(u));
    redoAct_->setText(r.isEmpty() ? QStringLiteral("&Redo") : QStringLiteral("&Redo %1").arg(r));
}

static QString runPropertiesHtml(const RunRecord& rec);   // M3, defined below

void MainWindow::updateProperties() {
    const auto id = tree_ ? tree_->selectedObject() : std::nullopt;
    const Project& p = session_->project();
    if (!id || !p.contains(*id)) {
        properties_->setHtml(QStringLiteral("<p><b>%1</b></p><p>%2 object(s)</p>")
                                 .arg(session_->displayName().toHtmlEscaped())
                                 .arg(p.list_all().size()));
        return;
    }
    const auto info = p.info(*id);
    QString html = QStringLiteral("<p><b>%1</b><br>%2</p><table>")
                       .arg(qstr(info->name).toHtmlEscaped(), kindLabel(info->kind));
    html += QStringLiteral("<tr><td>Id</td><td><tt>%1</tt></td></tr>").arg(idString(*id));
    html += QStringLiteral("<tr><td>Revision</td><td>%1</td></tr>").arg(info->rev);
    html += QStringLiteral("<tr><td>State</td><td>%1</td></tr>")
                .arg(info->stale ? QStringLiteral("<span style='color:#c06000'>stale</span>")
                                 : QStringLiteral("up to date"));
    // D47: the coordinate reference system (own, or inherited through the inputs).
    if (info->kind == ObjectKind::Dataset || info->kind == ObjectKind::Grid || info->kind == ObjectKind::GridStack) {
        const Crs* own = nullptr;
        if (const auto* d = p.get(Ref<Dataset>{*id})) own = &d->crs;
        if (const auto* g = p.get(Ref<Grid>{*id})) own = &g->crs;
        const Crs eff = own ? *own : effective_crs(p, *id);
        QString text = eff.empty() ? QStringLiteral("none") : qstr(eff.label()).toHtmlEscaped();
        if (!own && !eff.empty()) text += QStringLiteral(" (from the inputs)");
        html += QStringLiteral("<tr><td>CRS</td><td>%1</td></tr>").arg(text);
    }
    html += QStringLiteral("</table>");
    if (!info->dependencies.empty()) {
        html += QStringLiteral("<p><b>Built from</b></p><ul>");
        for (const Dependency& d : info->dependencies) {
            if (!p.contains(d.id)) {
                html += QStringLiteral("<li>(removed object)</li>");
                continue;
            }
            const Revision cur = p.revision_of(d.id);
            const QString part = d.part.empty() ? QString() : QStringLiteral(" [%1]").arg(qstr(d.part).toHtmlEscaped());
            html += QStringLiteral("<li>%1%4 rev %2%3</li>")
                        .arg(qstr(p.name_of(d.id)).toHtmlEscaped())
                        .arg(d.rev)
                        .arg(p.is_dependency_stale(d) ? QStringLiteral(" (changed, now %1)").arg(cur) : QString())
                        .arg(part);
        }
        html += QStringLiteral("</ul>");
    }
    const auto dependents = p.dependents_of(*id);
    if (!dependents.empty()) {
        html += QStringLiteral("<p><b>Used by</b></p><ul>");
        for (ObjectId d : dependents) html += QStringLiteral("<li>%1</li>").arg(qstr(p.name_of(d)).toHtmlEscaped());
        html += QStringLiteral("</ul>");
    }
    if (const auto* ds = p.get(Ref<Dataset>{*id})) {
        html += QStringLiteral("<p><b>Data</b>: %1 rows, %2 columns%3</p><ul>")
                    .arg(ds->row_count())
                    .arg(ds->columns.size())
                    .arg(ds->is3d() ? QStringLiteral(", 3D") : QStringLiteral(", 2D"));
        for (const Column& c : ds->columns) html += QStringLiteral("<li>%1</li>").arg(qstr(c.name).toHtmlEscaped());
        html += QStringLiteral("</ul>");
        for (const WeightSet& w : ds->weights)
            html += QStringLiteral("<p>Weight set: %1</p>").arg(qstr(w.name).toHtmlEscaped());
    } else if (const auto* m = p.get(Ref<VariogramModel>{*id})) {
        html += QStringLiteral("<p><b>Model</b>: nugget %1").arg(m->nugget());
        for (std::size_t i = 0; i < m->structures.size(); ++i) {
            const Structure& s = m->structures[i];
            html += QStringLiteral("<br>%1 sill %2, A %3").arg(qstr(structure_type_name(s.type))).arg(s.sill).arg(s.length);
        }
        html += QStringLiteral("</p>");
    } else if (const auto* g = p.get(Ref<Grid>{*id})) {
        // M3: geometry and band metadata (e.g. the std-dev convention of a variance band).
        html += QStringLiteral("<p><b>Grid</b>: %1 x %2 x %3, cell %4 x %5 x %6</p><ul>")
                    .arg(g->def.nx)
                    .arg(g->def.ny)
                    .arg(g->def.nz)
                    .arg(g->def.xsiz)
                    .arg(g->def.ysiz)
                    .arg(g->def.zsiz);
        for (const auto& b : g->band_names) {
            const auto note = g->band_note(b);
            html += note.empty() ? QStringLiteral("<li>%1</li>").arg(qstr(b).toHtmlEscaped())
                                 : QStringLiteral("<li>%1: <i>%2</i></li>")
                                       .arg(qstr(b).toHtmlEscaped(), qstr(std::string(note)).toHtmlEscaped());
        }
        html += QStringLiteral("</ul>");
    }
    // M3: the run's parameters and notes, for a run record and for the objects it made.
    const RunRecord* run = p.get(Ref<RunRecord>{*id});
    if (!run) {
        const auto runs = p.runs();
        for (auto it = runs.rbegin(); it != runs.rend() && !run; ++it) {
            const RunRecord* rec = p.get(Ref<RunRecord>{*it});
            if (rec && std::find(rec->outputs.begin(), rec->outputs.end(), *id) != rec->outputs.end()) run = rec;
        }
    }
    if (run) html += runPropertiesHtml(*run);
    properties_->setHtml(html);
}

static QString runPropertiesHtml(const RunRecord& rec) {
    QString html = QStringLiteral("<p><b>Run</b>: %1 (%2, %3)</p>")
                       .arg(qstr(rec.operation).toHtmlEscaped(), qstr(std::string(backend_name(rec.backend))),
                            qstr(std::string(run_state_name(rec.state))));
    if (rec.parameters.is_object() && !rec.parameters.empty()) {
        html += QStringLiteral("<p><b>Parameters</b></p><table>");
        for (const auto& [key, value] : rec.parameters.items()) {
            // replace: a GSLIB parameter may hold text that is not valid UTF-8 (dump() would throw).
            QString text = qstr(value.is_string() ? value.get<std::string>()
                                                  : value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
            if (text.size() > 160) text = text.left(157) + QStringLiteral("...");
            html += QStringLiteral("<tr><td>%1</td><td><tt>%2</tt></td></tr>")
                        .arg(qstr(key).toHtmlEscaped(), text.toHtmlEscaped());
        }
        html += QStringLiteral("</table>");
    }
    if (!rec.notes.empty()) {
        html += QStringLiteral("<p><b>Notes</b></p><ul>");
        for (const auto& n : rec.notes) html += QStringLiteral("<li>%1</li>").arg(qstr(n).toHtmlEscaped());
        html += QStringLiteral("</ul>");
    }
    return html;
}

void MainWindow::appendMessage(const QString& text) {
    log_->appendPlainText(QStringLiteral("[%1] %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), text));
    statusBar()->showMessage(text, 5000);
}

void MainWindow::appendError(const QString& text) {
    log_->appendPlainText(
        QStringLiteral("[%1] ERROR: %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), text));
    statusBar()->showMessage(text, 8000);
}

void MainWindow::showObject(ObjectId id) {
    if (!session_->project().contains(id)) return;
    tree_->selectObject(id);
    updateProperties();
    if (studio_->showObject(id)) pages_->setCurrentWidget(studio_);
    else openChartView(id);
}

QWidget* MainWindow::openChartView(ObjectId id) {
    if (!session_->project().contains(id)) return nullptr;
    for (QWidget* w : charts_)
        if (auto* v = qobject_cast<charts::SessionChartView*>(w); (v && v->source() == id) ||
            (qobject_cast<charts::CrossValidationView*>(w) &&
             qobject_cast<charts::CrossValidationView*>(w)->source() == id)) {
            pages_->setCurrentWidget(w);
            return w;
        }
    QWidget* view = charts::create_view_for(session_->project(), id, pages_);
    if (!view) {
        // Review UI L5: kinds without a chart (run records, parameter sets,
        // transform tables, declustering summaries, indicator model sets, ...)
        // open as a read-only details page instead of doing nothing.
        for (QWidget* w : charts_)
            if (w->property("gwDetailsOf").toString() == idString(id)) {
                if (auto* text = qobject_cast<QPlainTextEdit*>(w)) text->setPlainText(objectDetailsText(id));
                pages_->setCurrentWidget(w);
                return w;
            }
        auto* text = new QPlainTextEdit(pages_);
        text->setReadOnly(true);
        text->setObjectName(QStringLiteral("detailsView"));
        text->setProperty("gwDetailsOf", idString(id));
        text->setLineWrapMode(QPlainTextEdit::NoWrap);
        text->setPlainText(objectDetailsText(id));
        charts_.append(text);
        const int index = addPage(text, QStringLiteral("Details: %1").arg(qstr(session_->project().name_of(id))));
        pages_->setCurrentIndex(index);
        return text;
    }
    view->setObjectName(QStringLiteral("chartView"));
    charts_.append(view);
    const int index = addPage(view, QStringLiteral("Chart: %1").arg(qstr(session_->project().name_of(id))));
    pages_->setCurrentIndex(index);
    return view;
}

QList<QWidget*> MainWindow::chartViews() const { return charts_; }

QString MainWindow::objectDetailsText(ObjectId id) const {
    const Project& p = session_->project();
    const auto info = p.info(id);
    const ObjectValue* v = p.find(id);
    if (!info || !v) return {};
    QString out = QStringLiteral("%1 (%2), revision %3%4\n")
                      .arg(qstr(info->name), qstr(std::string(object_kind_name(info->kind))))
                      .arg(info->rev)
                      .arg(info->stale ? QStringLiteral(", stale") : QString());
    if (const auto* rec = std::get_if<RunRecord>(v)) {
        out += QStringLiteral("operation %1 (%2), state %3\n")
                   .arg(qstr(rec->operation), qstr(std::string(backend_name(rec->backend))),
                        qstr(std::string(run_state_name(rec->state))));
        for (const auto& n : rec->notes) out += QStringLiteral("note: %1\n").arg(qstr(n));
        if (!rec->par_text.empty()) out += QStringLiteral("\n.par file:\n%1\n").arg(qstr(rec->par_text));
        if (!rec->log_tail.empty()) out += QStringLiteral("\nlog:\n%1\n").arg(qstr(rec->log_tail));
    }
    out += QStringLiteral("\n");
    // Not-UTF-8 text (e.g. a GSLIB path in the ANSI code page) is replaced, not thrown on.
    out += qstr(persistence::encode_object(*info, *v)
                    .value("payload", nlohmann::json::object())
                    .dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
    return out;
}

}  // namespace gw::ui
