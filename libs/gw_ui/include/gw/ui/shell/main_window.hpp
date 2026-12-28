#pragma once
// =============================================================================
//  gw/ui/shell/main_window.hpp — the Workbench main window
// =============================================================================
//  Central area: a tab widget of pages (Variogram Studio; the GSLIB Toolbox,
//  added through addPage() at I2; chart views of project objects as closable
//  tabs). Docks: project tree (left), object properties
//  (right), messages (bottom). Edit > Undo/Redo are bound to the project's
//  undo stack. File: New, Open/Save/Save As (.gwproj directories), recent
//  projects, Open/Save packed project (.gwpz, m7), Import GeoEAS…, Import
//  VarioWin project…; Tools > Settings.
//
//  Every file action has a dialog-free entry point (openProject(path), …) used
//  by tests and scripting; setInteractive(false) suppresses every modal
//  dialog (unsaved-changes prompts are then answered "discard").
// =============================================================================

#include "gw/ui/shell/geoeas_import.hpp"
#include "gw/ui/shell/qt_types.hpp"

#include <QMainWindow>

#include <optional>

class QAction;
class QDockWidget;
class QMenu;
class QPlainTextEdit;
class QTabWidget;
class QTextBrowser;

namespace gw::ui {

class ProjectTreeWidget;
class Session;
class ToolboxPage;
class VariogramStudio;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    [[nodiscard]] Session* session() const noexcept { return session_; }
    [[nodiscard]] VariogramStudio* variogramStudio() const noexcept { return studio_; }
    [[nodiscard]] ProjectTreeWidget* projectTree() const noexcept { return tree_; }
    [[nodiscard]] QAction* undoAction() const noexcept { return undoAct_; }
    [[nodiscard]] QAction* redoAction() const noexcept { return redoAct_; }
    [[nodiscard]] QTabWidget* pages() const noexcept { return pages_; }
    [[nodiscard]] ToolboxPage* toolbox() const noexcept { return toolbox_; }

    // Adds a central page (e.g. the GSLIB Toolbox) and returns its tab index.
    int addPage(QWidget* page, const QString& title);
    void addDock(QDockWidget* dock, Qt::DockWidgetArea area);

    void setInteractive(bool interactive) noexcept { interactive_ = interactive; }
    [[nodiscard]] bool isInteractive() const noexcept { return interactive_; }

    // ---- dialog-free file actions ----
    bool newProject();
    bool openProject(const QString& gwprojDir);
    bool saveProject();                       // Save As dialog if the project has no location
    bool saveProjectAs(const QString& gwprojDir);
    // m7 (.gwpz single-file projects, persistence::pack_gwpz/unpack_gwpz):
    // openPackedProject unpacks into 'targetDir' ("" = a new folder named after
    // the file next to it: <dir>/<stem>, <dir>/<stem> (2), …) and opens the
    // .gwproj found there (its location is the unpacked folder).
    // savePackedCopy saves the project (Save As dialog if it has no location)
    // and writes a .gwpz copy; the project keeps its .gwproj location.
    bool openPackedProject(const QString& gwpzFile, const QString& targetDir = {});
    bool savePackedCopy(const QString& gwpzFile, bool includeRuns = true);
    // Adds the dataset and makes it active; returns its id.
    std::optional<ObjectId> importGeoEas(const QString& path, const GeoEasImportOptions& options = {});
    bool importVarioWinProject(const QString& vwprojPath);

    // Shows the object (tree selection, properties, matching Studio tab; a
    // chart view for objects the Studio has no view for).
    void showObject(ObjectId id);
    // Opens (or raises) a chart view tab of the object; nullptr if no chart applies.
    QWidget* openChartView(ObjectId id);
    // Open chart view tabs (in tab order).
    [[nodiscard]] QList<QWidget*> chartViews() const;

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onOpen();
    void onSaveAs();
    void onOpenPacked();
    void onSavePacked();
    void onImportGeoEas();
    void onImportVarioWin();
    void onSettings();
    void onAbout();
    void updateTitle();
    void updateUndoActions();
    void updateProperties();
    void appendMessage(const QString& text);
    void appendError(const QString& text);

private:
    void createActions();
    void createMenus();
    void createDocks();
    void rebuildRecentMenu();
    bool maybeDiscardChanges();
    QString askDirectory(const QString& caption, bool forSave);

    Session* session_ = nullptr;
    VariogramStudio* studio_ = nullptr;
    ProjectTreeWidget* tree_ = nullptr;
    QTabWidget* pages_ = nullptr;
    ToolboxPage* toolbox_ = nullptr;
    QList<QWidget*> charts_;
    [[nodiscard]] QString objectDetailsText(ObjectId id) const;   // review UI L5
    QTextBrowser* properties_ = nullptr;
    QPlainTextEdit* log_ = nullptr;
    QDockWidget* treeDock_ = nullptr;
    QDockWidget* propertiesDock_ = nullptr;
    QDockWidget* logDock_ = nullptr;
    QMenu* viewMenu_ = nullptr;
    QMenu* recentMenu_ = nullptr;
    QAction* newAct_ = nullptr;
    QAction* openAct_ = nullptr;
    QAction* saveAct_ = nullptr;
    QAction* saveAsAct_ = nullptr;
    QAction* openPackedAct_ = nullptr;
    QAction* savePackedAct_ = nullptr;
    QAction* importGeoEasAct_ = nullptr;
    QAction* importVwAct_ = nullptr;
    QAction* quitAct_ = nullptr;
    QAction* undoAct_ = nullptr;
    QAction* redoAct_ = nullptr;
    QAction* settingsAct_ = nullptr;
    QAction* aboutAct_ = nullptr;
    bool interactive_ = true;
};

}  // namespace gw::ui
