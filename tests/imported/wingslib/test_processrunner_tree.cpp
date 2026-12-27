// Workbench test for ProcessRunner's process-tree termination (WS3,
// GW-ADAPT in ProcessRunner.*): cancel() and the destructor must kill the
// started executable and every process it spawned.
#include <QtTest/QtTest>
#include <QElapsedTimer>
#include <QSignalSpy>
#include "core/ProcessRunner.h"

#ifdef Q_OS_WIN
#  include <windows.h>
#  include <tlhelp32.h>
#else
#  include <QProcess>
#  include <cerrno>
#  include <signal.h>
#endif

namespace {

// First direct child of parentPid, or 0.
qint64 findChild(qint64 parentPid) {
#ifdef Q_OS_WIN
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    qint64 found = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ParentProcessID == static_cast<DWORD>(parentPid)
                && _wcsicmp(pe.szExeFile, L"conhost.exe") != 0) {
                found = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
#else
    QProcess pgrep;
    pgrep.start("pgrep", {"-P", QString::number(parentPid)});
    if (!pgrep.waitForFinished(5000))
        return 0;
    const QString out = QString::fromUtf8(pgrep.readAllStandardOutput()).trimmed();
    return out.isEmpty() ? 0 : out.split('\n').first().toLongLong();
#endif
}

qint64 waitForChild(qint64 parentPid) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 10000) {
        if (qint64 c = findChild(parentPid))
            return c;
        QTest::qWait(50);
    }
    return 0;
}

// True once the process is gone (waits up to 10 s).
bool waitForExit(qint64 pid) {
#ifdef Q_OS_WIN
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!h)
        return true;  // already gone
    const DWORD r = WaitForSingleObject(h, 10000);
    CloseHandle(h);
    return r == WAIT_OBJECT_0;
#else
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 10000) {
        if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH)
            return true;
        QTest::qWait(50);
    }
    return false;
#endif
}

void startTree(ProcessRunner &runner) {
#ifdef Q_OS_WIN
    // cmd.exe -> PING.EXE (about a minute)
    runner.run(QStringLiteral("C:/Windows/System32/cmd.exe"),
               {"/c", "C:/Windows/System32/PING.EXE -n 60 127.0.0.1 > nul"}, QDir::tempPath());
#else
    runner.run(QStringLiteral("/bin/sh"), {"-c", "sleep 60 & wait"}, QDir::tempPath());
#endif
}

}  // namespace

class TestProcessRunnerTree : public QObject {
    Q_OBJECT
private slots:
    void cancelKillsWholeTree();
    void destructorKillsWholeTree();
    void cancelWhenIdleIsNoop();
};

void TestProcessRunnerTree::cancelKillsWholeTree() {
    ProcessRunner runner;
    QSignalSpy started(&runner, &ProcessRunner::failedToStart);
    QSignalSpy finished(&runner, &ProcessRunner::finished);
    startTree(runner);
    QTRY_VERIFY_WITH_TIMEOUT(runner.processId() > 0 || !started.isEmpty(), 5000);
    QVERIFY(started.isEmpty());
    const qint64 root = runner.processId();
    const qint64 child = waitForChild(root);
    QVERIFY2(child > 0, "the shell did not start its child process");
    QVERIFY(runner.isRunning());

    runner.cancel();
    QVERIFY(finished.wait(10000) || !finished.isEmpty());
    QVERIFY(!runner.isRunning());
    QVERIFY2(waitForExit(child), "grandchild survived cancel()");
}

void TestProcessRunnerTree::destructorKillsWholeTree() {
    qint64 child = 0;
    {
        ProcessRunner runner;
        startTree(runner);
        QTRY_VERIFY_WITH_TIMEOUT(runner.processId() > 0, 5000);
        child = waitForChild(runner.processId());
        QVERIFY2(child > 0, "the shell did not start its child process");
    }
    QVERIFY2(waitForExit(child), "grandchild survived the runner's destruction");
}

void TestProcessRunnerTree::cancelWhenIdleIsNoop() {
    ProcessRunner runner;
    QSignalSpy finished(&runner, &ProcessRunner::finished);
    runner.cancel();
    QVERIFY(!runner.isRunning());
    QCOMPARE(finished.count(), 0);
}

QTEST_MAIN(TestProcessRunnerTree)
#include "test_processrunner_tree.moc"
