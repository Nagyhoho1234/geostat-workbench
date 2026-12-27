#pragma once
#include <QMainWindow>
#include <QMap>
#include <QString>
#include <QStringList>
#include <optional>
#include <memory>
#include "core/BackendRegistry.h"
#include "core/ConfigManager.h"
#include "core/ProcessRunner.h"
#include "core/ProgramSchema.h"
#include "charts/PixelMapChartView.h"

#include <QVector>

class QTextEdit;
class QDockWidget;
class QTemporaryDir;
class ParameterFormWidget;
class DataPreviewWidget;

// Appends `newDir` to `existing` (most-recent-first), removing any prior
// occurrence of `newDir` first (dedup -- re-using the same working directory
// just bumps it back to the front rather than creating a duplicate entry),
// and caps the result at `maxCount` entries (oldest dropped first). A free
// pure function -- factored out of MainWindow::runCurrentProgram() (see
// AppConfig::recentWorkingDirectories) specifically so this logic is
// unit-testable without a real GUI interaction, per
// feature-appconfig-wiring.md item 4.
QStringList updateRecentWorkingDirectories(const QStringList &existing, const QString &newDir, int maxCount = 10);

// Matches a .par file's path against the established "<executable>.par"
// filename convention: if the completeBaseName() of `parFilePath` is exactly
// one of `schemas`' keys, returns that key. Returns std::nullopt otherwise --
// callers decide what to do next (MainWindow::openParFile() falls back to an
// interactive QInputDialog::getItem() picker; the defaultParFile startup
// preload, which must never block with a dialog, just logs and gives up).
// A free pure function so this shared piece of matching logic is
// unit-testable without constructing a real MainWindow, per
// feature-appconfig-wiring.md item 3.
std::optional<QString> matchParFileToExecutable(const QMap<QString, ProgramSchema> &schemas, const QString &parFilePath);

// Identifies which of the 8 native chart views (src/gui/charts/*ChartView)
// the Charts menu's plotChart() dispatch should build. Kept here (not in
// charts/) since it's purely a MainWindow-level wiring concept -- the
// chart classes themselves know nothing about this enum.
enum class ChartType {
    Histogram,
    Probability,
    Quantile,
    Scatter,
    BivariatePlot,
    Variogram,
    LocationMap,
    PixelMap,
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    // Declared (and defined as "= default" in the .cpp, where QTemporaryDir
    // is a complete type) purely so m_tempParDir's std::unique_ptr<QTemporaryDir>
    // destructor doesn't need QTemporaryDir's full definition visible here in
    // the header (it's only forward-declared above) -- an implicitly
    // generated destructor would otherwise require that.
    ~MainWindow() override;

private slots:
    void openProgram(const QString &executable);
    void runCurrentProgram();
    void viewOutputFile();
    void openSettingsDialog();
    void openParFile();

    // "Edit .par as Text..." (File menu, see feature-appconfig-wiring.md
    // item 2): launches AppConfig::externalEditor, detached, against
    // m_currentParPath -- the most recently written .par file for the
    // currently open program. Guards both preconditions with an information
    // message rather than disabling the action outright (simpler than
    // keeping a QAction's enabled state in sync with every place m_config /
    // m_currentParPath can change): externalEditor unset -> point at
    // Settings; no .par written yet -> point at running the program first.
    void editParAsText();

    // Builds the ChartView (or, for PixelMap, plain QWidget) matching
    // `type`, populates it from m_dataPreview's currently-loaded GeoEasData
    // and selected column(s) -- or, for Variogram, its own independent
    // gamv.out-format file dialog -- and displays it in m_chartDock,
    // replacing whatever chart was shown previously (same "replace, don't
    // accumulate" pattern openProgram() already uses for m_formDock).
    // A private slot (not a plain private method) purely so
    // TestMainWindowChartIntegration can drive it directly, the same way
    // Qt's own test idiom of QMetaObject::invokeMethod on a private slot
    // would, but via the simpler `friend class` route instead -- see that
    // test file for why: this needs to be exercised without a real
    // QFileDialog/QDialog popping up headlessly.
    void plotChart(ChartType type);

private:
    friend class TestMainWindowChartIntegration;
    friend class TestMainWindowAppConfigWiring;

    void appendOutput(const QString &line);
    // Puts `widget` in m_chartDock (creating it on first use), replacing
    // any previously-shown chart widget. Takes ownership of `widget`.
    void showChartWidget(QWidget *widget, const QString &title);

    // nx/ny (plus an optional categorical flag) for PixelMapChartView --
    // see the task brief's Part 3. Prefills from the currently-open
    // program's form if m_currentSchema/m_currentForm are set and the
    // schema has "nx"/"ny" fields (true for most gridded GSLIB programs,
    // e.g. pixelplt.json itself); otherwise starts blank and requires
    // manual entry. Returns std::nullopt if the user cancels the dialog.
    struct PixelGridParams {
        int nx = 1;
        int ny = 1;
        bool categorical = false;
    };
    std::optional<PixelGridParams> promptPixelMapGrid();

    // Asks the user whether the Quantile chart should be built in P-P mode
    // (CDF vs CDF) instead of the default Q-Q mode (quantile vs quantile).
    // Returns false (Q-Q, the pre-existing behavior) if the dialog is
    // cancelled or closed without an explicit choice, so dismissing it
    // never blocks chart creation the way promptPixelMapGrid()'s cancel
    // does -- P-P is an opt-in refinement, not a required input.
    bool promptQuantileMode();

    // Reads the currently-open form's "categories" repeat-group values (see
    // ParameterFormWidget::values()), if any, and converts them to
    // PixelMapChartView::Category entries. Returns an empty vector if no
    // form is open or its schema has no "categories" list -- callers get
    // continuous (non-categorical) rendering in that case, same as before
    // this method existed.
    QVector<PixelMapChartView::Category> currentPixelMapCategories() const;

    ConfigManager m_configManager;
    AppConfig m_config;
    BackendRegistry m_backendRegistry;
    ProcessRunner m_processRunner;

    QDockWidget *m_formDock = nullptr;
    ParameterFormWidget *m_currentForm = nullptr;
    QTextEdit *m_console = nullptr;
    QString m_currentWorkDir;
    QMap<QString, ProgramSchema> m_loadedSchemas; // keyed by schema.executable, populated by scanning schemas/ at startup
    std::optional<ProgramSchema> m_currentSchema; // schema for the program whose form is currently open; reused by runCurrentProgram() to avoid a divergent re-resolution of the schema path.

    // Path of the most recently written .par file for the currently open
    // program (real, in-workDir path if AppConfig::saveParFile, or a
    // scratch QTemporaryDir path otherwise -- see m_tempParDir). Empty until
    // runCurrentProgram() succeeds at least once. Consumed by
    // editParAsText().
    //
    // When AppConfig::saveParFile is false, this points into m_tempParDir --
    // once that run's ProcessRunner reports finished/failedToStart,
    // m_tempParDir is reset (deleting the file on disk) and, in lockstep,
    // this is cleared back to empty and m_currentParPathIsStale is set (see
    // below), rather than being left dangling at a now-deleted path.
    QString m_currentParPath;
    // True once a saveParFile==false run's scratch .par file has been
    // cleaned up out from under m_currentParPath (see above), until the next
    // runCurrentProgram() call sets a fresh m_currentParPath. Lets
    // editParAsText() tell "never run yet" apart from "was run, but the
    // temp .par file it wrote is already gone" and show an accurate message
    // for each rather than reusing the former's misleading wording for the
    // latter.
    bool m_currentParPathIsStale = false;
    // Kept alive only for the duration of a saveParFile==false run -- holds
    // the scratch .par file written by that run so the backend process can
    // still read it despite it living outside the working directory. Reset
    // (deleting the temp file/dir) once that run's ProcessRunner reports
    // finished/failedToStart. See feature-appconfig-wiring.md item 5.
    std::unique_ptr<QTemporaryDir> m_tempParDir;
    // Re-entrancy guard: true from the moment runCurrentProgram() commits to
    // starting a run until m_processRunner reports finished/failedToStart for
    // it (set/cleared at the exact same points as m_tempParDir above, so the
    // two stay in lockstep). Without this, a second runCurrentProgram() call
    // while a prior run's ProcessRunner is still active would std::move a
    // fresh QTemporaryDir into m_tempParDir, destroying the PRIOR run's
    // scratch .par file out from under its still-running backend process
    // (only reachable when AppConfig::saveParFile is false -- the in-workDir
    // path is never deleted). runCurrentProgram() checks this first and
    // refuses to start a second run rather than let that happen.
    bool m_runInProgress = false;

    QDockWidget *m_dataPreviewDock = nullptr;
    DataPreviewWidget *m_dataPreview = nullptr;
    QDockWidget *m_chartDock = nullptr;
};
