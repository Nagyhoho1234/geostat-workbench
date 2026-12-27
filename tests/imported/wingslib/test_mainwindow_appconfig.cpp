#include <QtTest/QtTest>
#include <QTimer>
#include <QApplication>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QFile>
#include <QDir>
#include "gui/MainWindow.h"
#include "gui/ParameterFormWidget.h"
#include "core/ParFile.h"

// Covers feature-appconfig-wiring.md's items 2-4 to the extent practical
// without a real GUI interaction (see that task brief's verification step
// 3): the two free pure functions factored out of MainWindow specifically
// for this (updateRecentWorkingDirectories, matchParFileToExecutable) get
// direct unit tests, and editParAsText()'s two early-return guard paths are
// driven through a real (but never-shown) MainWindow via the same
// friend-class + "close the modal the instant the event loop starts"
// pattern test_mainwindow_chart_integration.cpp already established for
// exercising a private slot that pops a QMessageBox without a real user
// present. The QProcess::startDetached() call itself (externalEditor
// actually launching) is NOT exercised here -- spawning a real detached
// process from an automated test is fragile/environment-dependent and not
// meaningfully different from the same startDetached() pattern already
// trusted elsewhere in Qt; covered by manual/code review instead, per this
// task's own "reasonable subset, disclose deferrals" guidance.
class TestMainWindowAppConfigWiring : public QObject {
    Q_OBJECT
private slots:
    void dedupsAndBumpsRecentWorkingDirectoriesToFront();
    void capsRecentWorkingDirectoriesAtMaxCount();
    void matchesParFileStemToLoadedSchema();
    void doesNotMatchUnknownParFileStem();
    void editParAsTextInformsWhenExternalEditorUnset();
    void editParAsTextInformsWhenNoParWrittenYet();

    // Code-review fix (re-entrancy guard on runCurrentProgram(), see
    // MainWindow.h's m_runInProgress and MainWindow.cpp's runCurrentProgram()):
    void runCurrentProgramRefusesReentryWhileGuardFlagIsSet();

    // Follow-up item 1 (openParFile() has no dedicated test): openParFile()
    // itself can't be driven headlessly (QFileDialog::getOpenFileName() is
    // modal/blocking, same reason plotChart()'s QFileDialog case is skipped
    // in test_mainwindow_chart_integration.cpp) -- this drives its
    // post-dialog logic (matchParFileToExecutable() + the
    // openProgram()/readParFile()/setValues() sequence) directly instead.
    void openParFileSequenceMatchesLoadsAndPopulatesFormFromRealSchema();

    // Follow-up item 2 (m_currentParPath can dangle after a
    // saveParFile=false run completes): both the finished and failedToStart
    // ProcessRunner handlers must clear m_currentParPath (and mark it
    // stale) once m_tempParDir -- the scratch dir it points into -- is
    // reset, and editParAsText() must then report this distinctly rather
    // than launching an editor on the now-deleted file.
    void finishedHandlerClearsAndMarksStaleATempDirParPath();
    void failedToStartHandlerClearsAndMarksStaleATempDirParPath();
    void editParAsTextInformsDistinctlyWhenTempParFileWasAlreadyCleanedUp();
};

void TestMainWindowAppConfigWiring::dedupsAndBumpsRecentWorkingDirectoriesToFront() {
    QStringList dirs;
    dirs = updateRecentWorkingDirectories(dirs, "C:/work/a");
    QCOMPARE(dirs, QStringList{"C:/work/a"});

    dirs = updateRecentWorkingDirectories(dirs, "C:/work/b");
    QCOMPARE(dirs, (QStringList{"C:/work/b", "C:/work/a"}));

    // Re-using "a" bumps it back to the front rather than appending a
    // duplicate entry.
    dirs = updateRecentWorkingDirectories(dirs, "C:/work/a");
    QCOMPARE(dirs, (QStringList{"C:/work/a", "C:/work/b"}));
}

void TestMainWindowAppConfigWiring::capsRecentWorkingDirectoriesAtMaxCount() {
    QStringList dirs;
    for (int i = 0; i < 15; ++i)
        dirs = updateRecentWorkingDirectories(dirs, QString("C:/work/dir%1").arg(i), /*maxCount=*/10);

    QCOMPARE(dirs.size(), 10);
    // Most-recently-used first, oldest entries dropped off the back.
    QCOMPARE(dirs.first(), QStringLiteral("C:/work/dir14"));
    QCOMPARE(dirs.last(), QStringLiteral("C:/work/dir5"));
}

void TestMainWindowAppConfigWiring::matchesParFileStemToLoadedSchema() {
    QMap<QString, ProgramSchema> schemas;
    ProgramSchema addcoord;
    addcoord.executable = "addcoord";
    addcoord.title = "ADDCOORD";
    schemas.insert("addcoord", addcoord);

    auto matched = matchParFileToExecutable(schemas, "C:/work/addcoord.par");
    QVERIFY(matched.has_value());
    QCOMPARE(*matched, QStringLiteral("addcoord"));
}

void TestMainWindowAppConfigWiring::doesNotMatchUnknownParFileStem() {
    QMap<QString, ProgramSchema> schemas;
    ProgramSchema addcoord;
    addcoord.executable = "addcoord";
    schemas.insert("addcoord", addcoord);

    auto matched = matchParFileToExecutable(schemas, "C:/work/mystery_program.par");
    QVERIFY(!matched.has_value());
}

void TestMainWindowAppConfigWiring::editParAsTextInformsWhenExternalEditorUnset() {
    MainWindow window;
    // externalEditor is empty by default (no config.json for WinGslibQt
    // exists on the test machine, so ConfigManager::load() returns
    // AppConfig{} defaults) -- editParAsText() must report this via an
    // information dialog rather than attempt to launch anything. Close it
    // programmatically the instant the event loop starts, same rationale as
    // test_mainwindow_chart_integration.cpp's no-data-loaded test.
    QVERIFY(window.m_config.externalEditor.isEmpty());
    QTimer::singleShot(0, [] {
        if (QWidget *modal = QApplication::activeModalWidget())
            modal->close();
    });
    window.editParAsText();
}

void TestMainWindowAppConfigWiring::editParAsTextInformsWhenNoParWrittenYet() {
    MainWindow window;
    // Non-empty externalEditor so the first guard doesn't fire; m_currentParPath
    // is still empty (no program has been run yet) so the second guard should.
    window.m_config.externalEditor = "notepad.exe";
    QVERIFY(window.m_currentParPath.isEmpty());
    QTimer::singleShot(0, [] {
        if (QWidget *modal = QApplication::activeModalWidget())
            modal->close();
    });
    window.editParAsText();
}

void TestMainWindowAppConfigWiring::runCurrentProgramRefusesReentryWhileGuardFlagIsSet() {
    // Direct unit test of the re-entrancy guard itself (code review fix,
    // see m_runInProgress's declaration in MainWindow.h): with the flag
    // already set -- simulating a prior run's ProcessRunner still being
    // active -- a fresh runCurrentProgram() call must warn and return
    // immediately, before it ever reaches the
    // "m_tempParDir = std::move(tempParDir)" line that (pre-fix) would
    // destroy the prior run's in-flight scratch .par file.
    //
    // Follow-up item 4 (test-isolation gap): a program MUST be open here
    // (m_currentForm/m_currentSchema populated, via a real loaded schema --
    // same "addcoord" schema this file's other tests / the manual
    // real-backend trace referenced below use) before setting the guard
    // flag. Without this, m_currentForm stays null and the function's
    // *other*, pre-existing "!m_currentForm || !m_currentSchema" early
    // return would ALSO produce the exact same "returned before mutating
    // anything" symptom this test asserts on -- making the test pass even
    // if the re-entrancy guard were accidentally moved to after that check,
    // which is not what this test claims to prove. With a form open, that
    // earlier guard no longer fires, so only the re-entrancy guard itself
    // can produce the observed symptom.
    MainWindow window;
    QVERIFY(window.m_loadedSchemas.contains("addcoord"));
    window.openProgram("addcoord");
    QVERIFY(window.m_currentForm != nullptr);
    QVERIFY(window.m_currentSchema.has_value());

    QVERIFY(!window.m_runInProgress);
    window.m_runInProgress = true;

    QTimer::singleShot(0, [] {
        if (QWidget *modal = QApplication::activeModalWidget())
            modal->close();
    });
    window.runCurrentProgram();

    // Proves the call returned via the guard rather than proceeding: nothing
    // that only happens once a run actually starts (m_currentParPath,
    // m_tempParDir) was touched, and the flag -- which only
    // finished/failedToStart clear -- is still set.
    QVERIFY(window.m_currentParPath.isEmpty());
    QVERIFY(window.m_tempParDir == nullptr);
    QVERIFY(window.m_runInProgress);
}

void TestMainWindowAppConfigWiring::openParFileSequenceMatchesLoadsAndPopulatesFormFromRealSchema() {
    // Mirrors openParFile()'s own body exactly, *post*-dialog -- parPath
    // below stands in for whatever QFileDialog::getOpenFileName() would
    // have returned. matchParFileToExecutable() is already covered above in
    // isolation; this proves the rest of the chain
    // (openProgram()/readParFile()/setValues()) it feeds into actually
    // wires together end to end, using the real "addcoord" schema
    // MainWindow loads from schemas/ at construction (see WINGSLIB_SCHEMAS_DIR
    // wiring in tests/CMakeLists.txt / src/CMakeLists.txt's schemas-next-to-
    // exe copy step).
    MainWindow window;
    QVERIFY(window.m_loadedSchemas.contains("addcoord"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString parPath = dir.filePath("addcoord.par");

    QVariantMap writtenValues;
    writtenValues["datafile"] = "custom_input.dat";
    writtenValues["outfile"] = "custom_output.out";
    writtenValues["realization"] = 3;
    writtenValues["nx"] = 42; writtenValues["xmn"] = 1.5; writtenValues["xsiz"] = 2.5;
    writtenValues["ny"] = 17; writtenValues["ymn"] = 3.5; writtenValues["ysiz"] = 4.5;
    writtenValues["nz"] = 6;  writtenValues["zmn"] = 5.5; writtenValues["zsiz"] = 6.5;

    QString writeError;
    QVERIFY2(writeParFile(window.m_loadedSchemas["addcoord"], writtenValues, parPath, &writeError),
              qPrintable(writeError));

    // 1. The filename-stem match openParFile() tries first.
    auto matched = matchParFileToExecutable(window.m_loadedSchemas, parPath);
    QVERIFY(matched.has_value());
    QCOMPARE(*matched, QStringLiteral("addcoord"));

    // 2. openProgram(executable) -- builds m_currentForm/m_currentSchema.
    window.openProgram(*matched);
    QVERIFY(window.m_currentForm != nullptr);
    QVERIFY(window.m_currentSchema.has_value());
    QCOMPARE(window.m_currentSchema->executable, QStringLiteral("addcoord"));

    // 3. readParFile() + setValues() -- populates the form from the file.
    QString readError;
    auto values = readParFile(*window.m_currentSchema, parPath, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    window.m_currentForm->setValues(*values);

    QVariantMap formValues = window.m_currentForm->values();
    QCOMPARE(formValues["datafile"].toString(), QStringLiteral("custom_input.dat"));
    QCOMPARE(formValues["outfile"].toString(), QStringLiteral("custom_output.out"));
    QCOMPARE(formValues["realization"].toInt(), 3);
    QCOMPARE(formValues["nx"].toInt(), 42);
    QCOMPARE(formValues["ny"].toInt(), 17);
    QCOMPARE(formValues["nz"].toInt(), 6);
}

void TestMainWindowAppConfigWiring::finishedHandlerClearsAndMarksStaleATempDirParPath() {
    // Follow-up item 2: simulates the exact mid-run state a saveParFile==
    // false runCurrentProgram() call leaves behind (m_tempParDir holding a
    // real scratch dir, m_currentParPath pointing at a .par file inside
    // it) via friend-class access -- cheaper and just as faithful to the
    // handler code under test as driving the full runCurrentProgram() ->
    // real backend process pipeline (which needs GSLIB Reborn binaries not
    // guaranteed present on every dev machine; see
    // runsRealAddcoordExecutable() in test_processrunner.cpp for that
    // already-covered path). Only m_processRunner's finished signal itself
    // is real here (triggered by actually starting a trivial, always-
    // present Windows process), so the lambda connected to it in
    // MainWindow's constructor runs for real.
    MainWindow window;
    auto tempDir = std::make_unique<QTemporaryDir>();
    QVERIFY(tempDir->isValid());
    QString scratchParPath = tempDir->filePath("addcoord.par");
    QVERIFY(QFile(scratchParPath).open(QIODevice::WriteOnly)); // just needs to exist on disk

    window.m_tempParDir = std::move(tempDir);
    window.m_currentParPath = scratchParPath;
    window.m_currentParPathIsStale = false;

    QSignalSpy finishedSpy(&window.m_processRunner, &ProcessRunner::finished);
#ifdef Q_OS_WIN
    window.m_processRunner.run("cmd.exe", {"/c", "exit", "0"}, QDir::tempPath());
#else
    window.m_processRunner.run("/bin/sh", {"-c", "exit 0"}, QDir::tempPath());
#endif
    QVERIFY(finishedSpy.wait(10000));

    QVERIFY(window.m_currentParPath.isEmpty());
    QVERIFY(window.m_currentParPathIsStale);
    QVERIFY(window.m_tempParDir == nullptr);
}

void TestMainWindowAppConfigWiring::failedToStartHandlerClearsAndMarksStaleATempDirParPath() {
    // Same as above but for the failedToStart handler -- triggered by
    // starting a guaranteed-nonexistent executable path rather than a real
    // process, which QProcess reports asynchronously via errorOccurred
    // (FailedToStart), deterministically and without depending on any real
    // GSLIB backend being installed.
    MainWindow window;
    auto tempDir = std::make_unique<QTemporaryDir>();
    QVERIFY(tempDir->isValid());
    QString scratchParPath = tempDir->filePath("addcoord.par");
    QVERIFY(QFile(scratchParPath).open(QIODevice::WriteOnly));

    window.m_tempParDir = std::move(tempDir);
    window.m_currentParPath = scratchParPath;
    window.m_currentParPathIsStale = false;

    QSignalSpy failedSpy(&window.m_processRunner, &ProcessRunner::failedToStart);
    QString nonexistentExe = window.m_tempParDir->filePath("definitely_does_not_exist_12345.exe");
    window.m_processRunner.run(nonexistentExe, {}, QDir::tempPath());
    // Unlike a real process's finished signal (necessarily asynchronous --
    // the OS process has to actually run and exit first), QProcess can
    // report FailedToStart synchronously, inside start() itself, for an
    // outright nonexistent path -- i.e. possibly already emitted by the
    // time execution reaches here, before QSignalSpy::wait()'s "wait for a
    // signal newer than right now" baseline would ever see it. Check the
    // already-captured count first and only actually wait if it hasn't
    // fired yet.
    if (failedSpy.isEmpty())
        failedSpy.wait(10000);
    QVERIFY(!failedSpy.isEmpty());

    QVERIFY(window.m_currentParPath.isEmpty());
    QVERIFY(window.m_currentParPathIsStale);
    QVERIFY(window.m_tempParDir == nullptr);
}

void TestMainWindowAppConfigWiring::editParAsTextInformsDistinctlyWhenTempParFileWasAlreadyCleanedUp() {
    // Follow-up item 2: once a temp-dir .par path has been cleared and
    // marked stale (as the two tests above prove the finished/failedToStart
    // handlers do), editParAsText() must report this with distinct,
    // accurate wording -- not the generic "never run yet" message (which
    // would be misleading: the program WAS run) and not silently attempt
    // QProcess::startDetached() against the now-deleted path.
    MainWindow window;
    window.m_config.externalEditor = "notepad.exe";
    window.m_currentParPath.clear();
    window.m_currentParPathIsStale = true;

    QString modalTitle;
    QTimer::singleShot(0, [&modalTitle] {
        if (QWidget *modal = QApplication::activeModalWidget()) {
            modalTitle = modal->windowTitle();
            modal->close();
        }
    });
    window.editParAsText();

    QCOMPARE(modalTitle, QStringLiteral("Temporary .par file no longer available"));
}

// A real-backend (addcoord.exe), saveParFile==false, "second call while the
// first run is genuinely still executing" end-to-end variant of the above
// was also written and manually run against this worktree's real GSLIB
// Reborn addcoord.exe (WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR), reproducing the
// reviewer's exact scenario: it confirmed the refused second call's
// QCOMPARE(window.m_currentParPath, firstRunParPath) held on every run --
// i.e. the guard fires and returns before ever reaching the
// "m_tempParDir = std::move(tempParDir)" line, exactly as the deterministic
// test above already proves in isolation. It was NOT kept in this file: on
// this fast, heavily-parallel dev machine, the real addcoord.exe subprocess
// occasionally (~1 in 16 runs observed) took upwards of 15s to report
// completion back through QProcess -- an OS/process-scheduling/AV-scanning
// characteristic of spawning real child processes repeatedly in a tight
// test loop, unrelated to and unaffected by this guard (the guard's own
// assertion never failed, only the unrelated "wait for the real process to
// finish" step did) -- so it would have made this suite flaky. The
// deterministic test above already exercises the identical guard code path
// (same early-return, same fields touched/untouched) without that
// dependency, and is judged sufficient coverage; the real-backend scenario
// is covered by this manual trace plus code review instead.

QTEST_MAIN(TestMainWindowAppConfigWiring)
#include "test_mainwindow_appconfig.moc"
