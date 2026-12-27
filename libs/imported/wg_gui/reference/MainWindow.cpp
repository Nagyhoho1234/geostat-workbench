#include "MainWindow.h"
#include "ParameterFormWidget.h"
#include "DataPreviewWidget.h"
#include "SettingsDialog.h"
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

#include "charts/HistogramChartView.h"
#include "charts/ProbabilityChartView.h"
#include "charts/QuantileChartView.h"
#include "charts/ScatterChartView.h"
#include "charts/BivariatePlotChartView.h"
#include "charts/VariogramChartView.h"
#include "charts/LocationMapChartView.h"
#include "charts/PixelMapChartView.h"

#include <QMenuBar>
#include <QAction>
#include <QDockWidget>
#include <QTextEdit>
#include <QMessageBox>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QInputDialog>
#include <QCoreApplication>
#include <QPushButton>
#include <QVBoxLayout>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSpinBox>
#include <QCheckBox>
#include <QProcess>
#include <QTemporaryDir>

namespace {
QString configFilePath() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return dir + "/config.json";
}
}

QStringList updateRecentWorkingDirectories(const QStringList &existing, const QString &newDir, int maxCount) {
    QStringList updated = existing;
    updated.removeAll(newDir);
    updated.prepend(newDir);
    while (updated.size() > maxCount)
        updated.removeLast();
    return updated;
}

std::optional<QString> matchParFileToExecutable(const QMap<QString, ProgramSchema> &schemas, const QString &parFilePath) {
    QString stem = QFileInfo(parFilePath).completeBaseName();
    if (schemas.contains(stem))
        return stem;
    return std::nullopt;
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent),
      m_configManager(configFilePath()),
      m_backendRegistry({}) {
    setWindowTitle("WinGslib Qt");
    resize(1000, 700);

    m_config = m_configManager.load();

    m_console = new QTextEdit(this);
    m_console->setReadOnly(true);
    auto *consoleDock = new QDockWidget("Output", this);
    consoleDock->setWidget(m_console);
    addDockWidget(Qt::BottomDockWidgetArea, consoleDock);

    m_dataPreview = new DataPreviewWidget(this);
    m_dataPreviewDock = new QDockWidget("Data Preview", this);
    m_dataPreviewDock->setWidget(m_dataPreview);
    addDockWidget(Qt::LeftDockWidgetArea, m_dataPreviewDock);

    // Seed "Load Data File..."'s default dialog directory from the most
    // recently used working directory, if any -- see item 4.
    if (!m_config.recentWorkingDirectories.isEmpty())
        m_dataPreview->setDefaultDialogDirectory(m_config.recentWorkingDirectories.first());

    QString schemasDir = QCoreApplication::applicationDirPath() + "/schemas";
    if (!QDir(schemasDir).exists())
        schemasDir = QDir::currentPath() + "/schemas";

    QStringList schemaFiles = QDir(schemasDir).entryList({"*.json"}, QDir::Files);
    QStringList canonicalNames;
    for (const QString &fileName : schemaFiles) {
        QString error;
        auto schema = loadProgramSchema(schemasDir + "/" + fileName, &error);
        if (!schema.has_value()) {
            appendOutput("Failed to load schema " + fileName + ": " + error);
            continue;
        }
        if (m_loadedSchemas.contains(schema->executable)) {
            appendOutput("Warning: duplicate executable '" + schema->executable + "' in schema " + fileName +
                         " overwrites a previously loaded schema.");
        }
        m_loadedSchemas.insert(schema->executable, *schema);
        canonicalNames << schema->executable;
    }

    m_backendRegistry = BackendRegistry(canonicalNames);
    m_backendRegistry.rescan(m_config.gslibPath);

    auto *fileMenu = menuBar()->addMenu("&File");
    QAction *openParAction = fileMenu->addAction("Open .par File...");
    connect(openParAction, &QAction::triggered, this, &MainWindow::openParFile);
    QAction *editParAction = fileMenu->addAction("Edit .par as Text...");
    connect(editParAction, &QAction::triggered, this, &MainWindow::editParAsText);

    auto *programMenu = menuBar()->addMenu("&Programs");
    QStringList sortedExecutables = m_loadedSchemas.keys();
    sortedExecutables.sort();
    for (const QString &executable : sortedExecutables) {
        const ProgramSchema &schema = m_loadedSchemas[executable];
        QAction *action = programMenu->addAction(schema.title);
        connect(action, &QAction::triggered, this, [this, executable]() { openProgram(executable); });
        if (!m_backendRegistry.isAvailable(executable) && m_config.warnIfExecutableMissing)
            action->setEnabled(false);
    }

    auto *settingsMenu = menuBar()->addMenu("&Settings");
    QAction *settingsAction = settingsMenu->addAction("Preferences...");
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openSettingsDialog);

    auto *chartsMenu = menuBar()->addMenu("&Charts");
    struct ChartMenuEntry { QString label; ChartType type; };
    const QVector<ChartMenuEntry> chartMenuEntries = {
        {"Histogram...", ChartType::Histogram},
        {"Probability Plot...", ChartType::Probability},
        {"Quantile (Q-Q / P-P) Plot...", ChartType::Quantile},
        {"Scatter Plot...", ChartType::Scatter},
        {"Bivariate Plot...", ChartType::BivariatePlot},
        {"Variogram...", ChartType::Variogram},
        {"Location Map...", ChartType::LocationMap},
        {"Pixel Map...", ChartType::PixelMap},
    };
    for (const ChartMenuEntry &entry : chartMenuEntries) {
        QAction *action = chartsMenu->addAction(entry.label);
        ChartType type = entry.type;
        connect(action, &QAction::triggered, this, [this, type]() { plotChart(type); });
    }

    connect(&m_processRunner, &ProcessRunner::outputLine, this, &MainWindow::appendOutput);
    connect(&m_processRunner, &ProcessRunner::finished, this, [this](int exitCode) {
        appendOutput(QString("Process finished with exit code %1").arg(exitCode));
        // Drop the scratch .par directory (if any) now that the run that
        // needed it is done -- see item 5 / m_tempParDir's declaration. If
        // it was actually in use (saveParFile==false), m_currentParPath
        // still points inside it -- clear it (and mark it stale) first so
        // it doesn't dangle at a path that's about to stop existing; see
        // m_currentParPathIsStale's declaration.
        if (m_tempParDir) {
            m_currentParPath.clear();
            m_currentParPathIsStale = true;
        }
        m_tempParDir.reset();
        // Clear the re-entrancy guard in lockstep with m_tempParDir -- see
        // m_runInProgress's declaration.
        m_runInProgress = false;
    });
    connect(&m_processRunner, &ProcessRunner::failedToStart, this, [this](const QString &reason) {
        appendOutput("Failed to start: " + reason);
        if (m_tempParDir) {
            m_currentParPath.clear();
            m_currentParPathIsStale = true;
        }
        m_tempParDir.reset();
        m_runInProgress = false;
    });

    // AppConfig::defaultParFile startup preload (item 3): if configured and
    // the file exists, open the program it belongs to and populate its form
    // from the file's values, exactly like manually using "Open .par" would
    // -- but non-interactively: matchParFileToExecutable() only succeeds on
    // the direct "<executable>.par" filename convention (no
    // QInputDialog::getItem() fallback here), and any failure is logged to
    // the console rather than shown in a blocking dialog, since this runs
    // during startup before the window is even shown.
    if (!m_config.defaultParFile.isEmpty()) {
        if (!QFile::exists(m_config.defaultParFile)) {
            appendOutput("Configured default .par file does not exist, skipping preload: " + m_config.defaultParFile);
        } else {
            auto executable = matchParFileToExecutable(m_loadedSchemas, m_config.defaultParFile);
            if (!executable.has_value()) {
                appendOutput("Could not match default .par file to a known program, skipping preload: " + m_config.defaultParFile);
            } else {
                openProgram(*executable);
                QString error;
                auto values = readParFile(*m_currentSchema, m_config.defaultParFile, &error);
                if (!values.has_value()) {
                    appendOutput("Failed to preload default .par file '" + m_config.defaultParFile + "': " + error);
                } else {
                    m_currentForm->setValues(*values);
                    appendOutput("Preloaded default .par file: " + m_config.defaultParFile);
                }
            }
        }
    }
}

MainWindow::~MainWindow() = default;

void MainWindow::openProgram(const QString &executable) {
    if (!m_loadedSchemas.contains(executable))
        return;
    m_currentSchema = m_loadedSchemas[executable];

    if (m_formDock) {
        removeDockWidget(m_formDock);
        delete m_formDock;
    }

    m_currentForm = new ParameterFormWidget(*m_currentSchema, this);

    auto *container = new QWidget(this);
    auto *layout = new QVBoxLayout(container);
    layout->addWidget(m_currentForm);
    auto *runButton = new QPushButton("Run", container);
    connect(runButton, &QPushButton::clicked, this, &MainWindow::runCurrentProgram);
    layout->addWidget(runButton);
    auto *viewOutputButton = new QPushButton("View Output", container);
    connect(viewOutputButton, &QPushButton::clicked, this, &MainWindow::viewOutputFile);
    layout->addWidget(viewOutputButton);

    m_formDock = new QDockWidget(m_currentSchema->title, this);
    m_formDock->setWidget(container);
    addDockWidget(Qt::LeftDockWidgetArea, m_formDock);
}

void MainWindow::runCurrentProgram() {
    // Re-entrancy guard (see m_runInProgress's declaration): a prior run's
    // ProcessRunner may still be active -- most importantly, that prior run
    // may have written its .par file to a scratch QTemporaryDir held in
    // m_tempParDir (AppConfig::saveParFile == false), which the backend
    // process may still be reading from disk. Letting a second invocation
    // proceed here would std::move a fresh QTemporaryDir into m_tempParDir
    // below, destroying that in-flight file out from under the still-running
    // process. Refuse instead and tell the user to wait.
    if (m_runInProgress) {
        QMessageBox::warning(this, "Run already in progress",
            "A previous run is still in progress. Please wait for it to finish (or fail) before starting another run.");
        return;
    }
    if (!m_currentForm || !m_currentSchema.has_value())
        return;
    QString executable = m_currentSchema->executable;
    if (!m_backendRegistry.isAvailable(executable)) {
        QMessageBox::warning(this, "Executable not available",
            executable + " was not found under the configured GSLIB backend path.");
        return;
    }

    QString workDir = QDir::currentPath();
    QString parFileName = executable + ".par";

    // AppConfig::saveParFile (item 5): when false, don't leave a .par file
    // behind in the working directory -- write it to a scratch
    // QTemporaryDir instead (m_tempParDir, kept alive until this run's
    // ProcessRunner reports finished/failedToStart -- see those connections
    // in the constructor) and invoke the backend with that file's *absolute*
    // path rather than the usual bare "<executable>.par" name. This still
    // leaves the process's own working directory (and therefore every OTHER
    // relative path in the .par -- datafile, outfile, etc) completely
    // unaffected: Fortran's OPEN accepts an absolute path exactly as readily
    // as a cwd-relative one, so only the .par file itself moves.
    //
    // Known caveat (not fully solved here, see feature-appconfig-wiring.md's
    // permitted-deferral note): a handful of backends invoked via
    // InvocationMode::Stdin read the .par filename itself with a Fortran
    // fixed-width format (e.g. anneal.f's `read (*,'(a40)') str`, a hard
    // 40-character limit -- see tests/test_schema_anneal.cpp's "Gotcha #1"
    // comment for the analogous issue with data filenames). A QTemporaryDir
    // path is comfortably longer than 40 characters on most machines, so
    // saveParFile=false could silently truncate the filename such backends
    // receive. Argv-mode backends (the majority) are unaffected -- they
    // receive the full argument string via getarg(), no fixed-width read
    // involved.
    std::unique_ptr<QTemporaryDir> tempParDir;
    QString parPath, parArg;
    if (m_config.saveParFile) {
        parPath = workDir + "/" + parFileName;
        parArg = parFileName;
    } else {
        tempParDir = std::make_unique<QTemporaryDir>();
        if (!tempParDir->isValid()) {
            QMessageBox::warning(this, "Failed to create temporary directory for .par file", tempParDir->errorString());
            return;
        }
        parPath = tempParDir->filePath(parFileName);
        parArg = parPath;
    }

    QString error;
    if (!writeParFile(*m_currentSchema, m_currentForm->values(), parPath, &error, m_config.showComments)) {
        QMessageBox::warning(this, "Failed to write .par file", error);
        return;
    }

    m_currentWorkDir = workDir;
    m_currentParPath = parPath;
    // Fresh path just set above -- no longer stale (see
    // m_currentParPathIsStale's declaration), even if a prior run had
    // marked it so.
    m_currentParPathIsStale = false;
    m_tempParDir = std::move(tempParDir);
    // Set in lockstep with m_tempParDir, right before we commit to actually
    // starting the process below -- cleared by the finished/failedToStart
    // handlers in the constructor. See m_runInProgress's declaration.
    m_runInProgress = true;

    // AppConfig::recentWorkingDirectories (item 4): record this run's
    // working directory, persist it, and refresh the file dialogs' default
    // starting directory.
    m_config.recentWorkingDirectories = updateRecentWorkingDirectories(m_config.recentWorkingDirectories, workDir);
    QString saveError;
    if (!m_configManager.save(m_config, &saveError))
        appendOutput("Warning: failed to persist recent working directories: " + saveError);
    m_dataPreview->setDefaultDialogDirectory(m_config.recentWorkingDirectories.first());

    appendOutput("Running " + executable + "...");
    if (m_currentSchema->invocation == InvocationMode::Stdin) {
        m_processRunner.runViaStdin(m_backendRegistry.executablePath(executable), parArg, workDir);
    } else {
        m_processRunner.run(m_backendRegistry.executablePath(executable), {parArg}, workDir);
    }
}

void MainWindow::viewOutputFile() {
    if (!m_currentForm)
        return;
    QString outFile = m_currentWorkDir + "/" + m_currentForm->values()["outfile"].toString();
    QFile file(outFile);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::information(this, "No output yet", "Run the program first.");
        return;
    }
    QMessageBox::information(this, "Output: " + outFile, QString::fromUtf8(file.readAll()).left(2000));
}

void MainWindow::appendOutput(const QString &line) {
    m_console->append(line);
}

void MainWindow::openSettingsDialog() {
    SettingsDialog dialog(m_config, this);
    if (dialog.exec() == QDialog::Accepted) {
        // SettingsDialog::result() builds a fresh AppConfig from its own
        // form fields only -- it has no UI for recentWorkingDirectories
        // (that field is populated purely by runCurrentProgram(), not user-
        // editable in Settings), so preserve it across the assignment below
        // rather than losing every recorded directory on the next "OK".
        QStringList preservedRecentDirs = m_config.recentWorkingDirectories;
        m_config = dialog.result();
        m_config.recentWorkingDirectories = preservedRecentDirs;
        QString error;
        if (!m_configManager.save(m_config, &error))
            QMessageBox::warning(this, "Failed to save settings", error);
        m_backendRegistry.rescan(m_config.gslibPath);
    }
}

void MainWindow::openParFile() {
    QString defaultDir = m_config.recentWorkingDirectories.isEmpty()
        ? QString() : m_config.recentWorkingDirectories.first();
    QString path = QFileDialog::getOpenFileName(this, "Open .par File", defaultDir, "Parameter files (*.par)");
    if (path.isEmpty())
        return;

    // Established convention: a .par file is named "<executable>.par" --
    // try matching the filename's stem against m_loadedSchemas' keys first.
    auto matched = matchParFileToExecutable(m_loadedSchemas, path);
    QString executable;
    if (matched.has_value()) {
        executable = *matched;
    } else {
        QString stem = QFileInfo(path).completeBaseName();
        // Fallback: ask the user to pick the owning program from the same
        // list the Programs menu offers (schema title -> executable).
        QStringList sortedExecutables = m_loadedSchemas.keys();
        sortedExecutables.sort();
        QStringList titles;
        for (const QString &exe : sortedExecutables)
            titles << m_loadedSchemas[exe].title;

        if (titles.isEmpty()) {
            QMessageBox::warning(this, "Cannot determine program",
                "Couldn't determine which program '" + stem + ".par' belongs to (no schemas loaded).");
            return;
        }

        bool ok = false;
        QString chosenTitle = QInputDialog::getItem(this, "Select Program",
            "Couldn't determine which program '" + stem + ".par' belongs to from its filename.\n"
            "Select the program it belongs to:",
            titles, 0, false, &ok);
        if (!ok)
            return;
        int idx = titles.indexOf(chosenTitle);
        executable = sortedExecutables[idx];
    }

    openProgram(executable);
    if (!m_currentForm || !m_currentSchema.has_value())
        return;

    QString error;
    auto values = readParFile(*m_currentSchema, path, &error);
    if (!values.has_value()) {
        QMessageBox::warning(this, "Failed to read .par file", error);
        return;
    }
    m_currentForm->setValues(*values);
}

void MainWindow::editParAsText() {
    if (m_config.externalEditor.isEmpty()) {
        QMessageBox::information(this, "No external editor configured",
            "Set an external editor path in Settings > Preferences to use this feature.");
        return;
    }
    if (m_currentParPath.isEmpty()) {
        // Distinguish "never run yet" from "was run, but its scratch .par
        // file has already been cleaned up" (see m_currentParPathIsStale's
        // declaration) rather than showing the former's misleading wording
        // in both cases.
        if (m_currentParPathIsStale) {
            QMessageBox::information(this, "Temporary .par file no longer available",
                "The last run's .par file was written to a temporary location because "
                "\"Save .par file\" is disabled in Settings, and has already been cleaned up "
                "now that the run finished. Enable \"Save .par file\" in Settings, or run the "
                "program again, to edit its .par file as text.");
        } else {
            QMessageBox::information(this, "No .par file yet",
                "Run the current program at least once to write its .par file before editing it as text.");
        }
        return;
    }
    QProcess::startDetached(m_config.externalEditor, {m_currentParPath});
}

void MainWindow::showChartWidget(QWidget *widget, const QString &title) {
    if (m_chartDock) {
        removeDockWidget(m_chartDock);
        delete m_chartDock;
    }
    m_chartDock = new QDockWidget(title, this);
    m_chartDock->setWidget(widget);
    addDockWidget(Qt::RightDockWidgetArea, m_chartDock);
}

std::optional<MainWindow::PixelGridParams> MainWindow::promptPixelMapGrid() {
    QDialog dialog(this);
    dialog.setWindowTitle("Pixel Map Grid Geometry");
    auto *formLayout = new QFormLayout(&dialog);

    auto *nxSpin = new QSpinBox(&dialog);
    nxSpin->setRange(1, 1000000);
    auto *nySpin = new QSpinBox(&dialog);
    nySpin->setRange(1, 1000000);
    auto *categoricalCheck = new QCheckBox("Categorical (integer category codes)", &dialog);

    // Prefill from the currently-open program's form if its schema has
    // "nx"/"ny" fields (true for most gridded GSLIB programs, e.g.
    // pixelplt.json itself) -- otherwise leave the 1/1 defaults above for
    // manual entry, per the task brief's Part 3.
    if (m_currentForm && m_currentSchema.has_value()) {
        bool hasNx = false, hasNy = false;
        for (const ParameterField &field : m_currentSchema->fields) {
            if (field.name == "nx") hasNx = true;
            if (field.name == "ny") hasNy = true;
        }
        if (hasNx && hasNy) {
            QVariantMap values = m_currentForm->values();
            if (values.contains("nx")) nxSpin->setValue(values["nx"].toInt());
            if (values.contains("ny")) nySpin->setValue(values["ny"].toInt());
        }
    }

    formLayout->addRow("nx", nxSpin);
    formLayout->addRow("ny", nySpin);
    formLayout->addRow(categoricalCheck);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    formLayout->addRow(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;

    PixelGridParams params;
    params.nx = nxSpin->value();
    params.ny = nySpin->value();
    params.categorical = categoricalCheck->isChecked();
    return params;
}

bool MainWindow::promptQuantileMode() {
    QDialog dialog(this);
    dialog.setWindowTitle("Quantile Plot Mode");
    auto *formLayout = new QFormLayout(&dialog);

    auto *ppModeCheck = new QCheckBox(
        "P-P mode (CDF vs CDF) instead of Q-Q (quantile vs quantile)", &dialog);
    formLayout->addRow(ppModeCheck);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    formLayout->addRow(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return false; // cancelled/closed: default to Q-Q, the pre-existing behavior

    return ppModeCheck->isChecked();
}

QVector<PixelMapChartView::Category> MainWindow::currentPixelMapCategories() const {
    QVector<PixelMapChartView::Category> categories;
    if (!m_currentForm)
        return categories;
    QVariantMap values = m_currentForm->values();
    if (!values.contains("categories"))
        return categories;
    for (const QVariant &item : values["categories"].toList()) {
        QVariantMap row = item.toMap();
        PixelMapChartView::Category category;
        category.code = row.value("code").toInt();
        category.colorNum = row.value("colorNum").toInt();
        category.label = row.value("label").toString();
        categories << category;
    }
    return categories;
}

void MainWindow::plotChart(ChartType type) {
    // VariogramChartView consumes a completely different file format
    // (gamv.out-style fixed-column text, not GeoEasData) via its own
    // loadVariogramFile() entry point -- it deliberately does NOT go
    // through m_dataPreview's loaded GeoEasData/column-picker path at all.
    if (type == ChartType::Variogram) {
        QString path = QFileDialog::getOpenFileName(this, "Open Variogram Output File (gamv.out format)");
        if (path.isEmpty())
            return;
        auto *view = new VariogramChartView(this);
        view->loadVariogramFile(path);
        showChartWidget(view, "Variogram");
        return;
    }

    if (!m_dataPreview->hasData()) {
        QMessageBox::warning(this, "No data loaded",
            "Load a Geo-EAS data file first (Data Preview dock's \"Load Data File...\" button).");
        return;
    }
    const GeoEasData &data = m_dataPreview->data();

    switch (type) {
        case ChartType::Histogram: {
            m_dataPreview->configureColumnPickers({"Column"});
            auto *view = new HistogramChartView(this);
            view->setData(data, m_dataPreview->selectedColumn1());
            showChartWidget(view, "Histogram");
            break;
        }
        case ChartType::Probability: {
            m_dataPreview->configureColumnPickers({"Column"});
            auto *view = new ProbabilityChartView(this);
            view->setData(data, m_dataPreview->selectedColumn1());
            showChartWidget(view, "Probability Plot");
            break;
        }
        case ChartType::Quantile: {
            m_dataPreview->configureColumnPickers({"Column 1 (X)", "Column 2 (Y)"});
            bool ppMode = promptQuantileMode();
            auto *view = new QuantileChartView(this);
            view->setData(data, m_dataPreview->selectedColumn1(), m_dataPreview->selectedColumn2(), ppMode);
            showChartWidget(view, ppMode ? "Quantile Plot (P-P)" : "Quantile Plot (Q-Q)");
            break;
        }
        case ChartType::Scatter: {
            m_dataPreview->configureColumnPickers({"Column 1 (X)", "Column 2 (Y)"});
            auto *view = new ScatterChartView(this);
            view->setData(data, m_dataPreview->selectedColumn1(), m_dataPreview->selectedColumn2());
            showChartWidget(view, "Scatter Plot");
            break;
        }
        case ChartType::BivariatePlot: {
            m_dataPreview->configureColumnPickers({"Column 1 (X)", "Column 2 (Y)"});
            auto *view = new BivariatePlotChartView(this);
            view->setData(data, m_dataPreview->selectedColumn1(), m_dataPreview->selectedColumn2());
            showChartWidget(view, "Bivariate Plot");
            break;
        }
        case ChartType::LocationMap: {
            m_dataPreview->configureColumnPickers({"X", "Y", "Value"});
            auto *view = new LocationMapChartView(this);
            view->setData(data, m_dataPreview->selectedColumn1(), m_dataPreview->selectedColumn2(),
                          m_dataPreview->selectedColumn3());
            showChartWidget(view, "Location Map");
            break;
        }
        case ChartType::PixelMap: {
            // Not a ChartView subclass (deliberately -- see its header) and
            // needs grid geometry (nx/ny) a flat GeoEasData column doesn't
            // carry, so it's handled as its own case rather than folded
            // into the switch's otherwise-uniform ChartView dispatch.
            m_dataPreview->configureColumnPickers({"Column"});
            int column = m_dataPreview->selectedColumn1();
            auto gridParams = promptPixelMapGrid();
            if (!gridParams.has_value())
                return;
            auto *view = new PixelMapChartView(this);
            view->setData(data, column, gridParams->nx, gridParams->ny, gridParams->categorical,
                          currentPixelMapCategories());
            showChartWidget(view, "Pixel Map");
            break;
        }
        case ChartType::Variogram:
            break; // handled above, unreachable here
    }
}
