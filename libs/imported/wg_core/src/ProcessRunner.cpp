#include "ProcessRunner.h"

// GW-ADAPT: process-tree termination (cancel(), destructor).
#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <tlhelp32.h>
#  include <vector>
#else
#  include <signal.h>
#  include <unistd.h>
#endif

namespace {
#ifdef Q_OS_WIN
// Kills every descendant of rootPid (depth first, children before parents),
// for processes started before the job assignment took effect.
void killDescendants(DWORD rootPid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return;
    std::vector<std::pair<DWORD, DWORD>> procs;  // (pid, parent)
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            procs.emplace_back(pe.th32ProcessID, pe.th32ParentProcessID);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    std::vector<DWORD> order;
    std::vector<DWORD> stack{rootPid};
    while (!stack.empty()) {
        DWORD p = stack.back();
        stack.pop_back();
        for (const auto &[pid, parent] : procs) {
            if (parent == p && pid != p && pid != rootPid) {
                order.push_back(pid);
                stack.push_back(pid);
            }
        }
    }
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, *it)) {
            TerminateProcess(h, 1);
            CloseHandle(h);
        }
    }
}
#endif
}

ProcessRunner::ProcessRunner(QObject *parent) : QObject(parent) {
    m_process.setProcessChannelMode(QProcess::MergedChannels);

    // GW-ADAPT: put the child into a job object (Windows) as soon as it runs.
    connect(&m_process, &QProcess::started, this, [this]() { attachToJob(); });
#ifndef Q_OS_WIN
    // GW-ADAPT: own process group, so cancel() can signal the whole tree.
    m_process.setChildProcessModifier([]() { ::setpgid(0, 0); });
#endif

    connect(&m_process, &QProcess::readyReadStandardOutput, this, [this]() {
        while (m_process.canReadLine()) {
            QByteArray line = m_process.readLine();
            emit outputLine(QString::fromUtf8(line).trimmed());
        }
    });

    connect(&m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int exitCode, QProcess::ExitStatus) {
        // GW-ADAPT: (N-67) emit the last output line even when it has no
        // trailing newline; readyRead only drains complete lines.
        const QByteArray rest = m_process.readAll();
        for (const QByteArray &line : rest.split('\n')) {
            const QString t = QString::fromUtf8(line).trimmed();
            if (!t.isEmpty()) emit outputLine(t);
        }
        emit finished(exitCode);
    });

    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart)
            emit failedToStart(m_process.errorString());
    });
}

void ProcessRunner::run(const QString &exePath, const QStringList &args, const QString &cwd) {
    // Clear any stdin-file redirection left over from a prior runViaStdin()
    // call on this runner so an Argv-mode run gets QProcess's normal
    // managed input channel.
    // GW-ADAPT: (N-14) an Argv-mode program that still prompts on stdin gets
    // EOF at once instead of blocking on an open pipe until cancel.
    m_process.setStandardInputFile(QProcess::nullDevice());
    m_stdinFile.reset();

    prepareStart();  // GW-ADAPT
    m_process.setWorkingDirectory(cwd);
    m_process.start(exePath, args);
}

void ProcessRunner::runViaStdin(const QString &exePath, const QString &parFileName, const QString &cwd) {
    // Fortran unit-5 reads for the prompt-and-read .par filename pattern
    // don't reliably see data written down an anonymous pipe (what
    // QProcess::write() uses) — they need a real file handle. So write the
    // filename + newline to a temp file and redirect the child's stdin to
    // it, exactly like the pattern already proven in
    // tests/test_schema_anneal.cpp and tests/test_schema_bicalib.cpp.
    auto stdinFile = std::make_unique<QTemporaryFile>();
    if (!stdinFile->open()) {
        emit failedToStart("Failed to create temporary stdin file for " + parFileName);
        return;
    }
    stdinFile->write(parFileName.toUtf8());
    stdinFile->write("\n");
    stdinFile->close(); // flush to disk so the child sees a complete real file

    m_stdinFile = std::move(stdinFile);

    prepareStart();  // GW-ADAPT
    m_process.setWorkingDirectory(cwd);
    m_process.setStandardInputFile(m_stdinFile->fileName());
    m_process.start(exePath, {});
}

// ---- GW-ADAPT: process-tree termination -------------------------------------

ProcessRunner::~ProcessRunner() {
    if (m_process.state() != QProcess::NotRunning) {
        // Keep the signals of the dying process away from a half-destroyed object.
        m_process.disconnect(this);
        cancel();
        m_process.waitForFinished(5000);
    }
#ifdef Q_OS_WIN
    if (m_job)
        CloseHandle(static_cast<HANDLE>(m_job));  // kill-on-close: nothing survives
#endif
}

bool ProcessRunner::isRunning() const {
    return m_process.state() != QProcess::NotRunning;
}

qint64 ProcessRunner::processId() const {
    return m_process.processId();
}

void ProcessRunner::prepareStart() {
#ifdef Q_OS_WIN
    // One job per run: a fresh job never contains leftovers of a previous run.
    if (m_job) {
        CloseHandle(static_cast<HANDLE>(m_job));
        m_job = nullptr;
    }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
        m_job = job;
    }
#endif
}

void ProcessRunner::attachToJob() {
#ifdef Q_OS_WIN
    if (!m_job)
        return;
    const DWORD pid = static_cast<DWORD>(m_process.processId());
    if (HANDLE h = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, pid)) {
        AssignProcessToJobObject(static_cast<HANDLE>(m_job), h);
        CloseHandle(h);
    }
#endif
}

void ProcessRunner::cancel() {
    if (m_process.state() == QProcess::NotRunning)
        return;
    const qint64 pid = m_process.processId();
#ifdef Q_OS_WIN
    // Sweep descendants while the root still runs (its pid cannot be reused
    // yet), then end the job, which holds everything started after attach.
    if (pid > 0)
        killDescendants(static_cast<DWORD>(pid));
    if (m_job)
        TerminateJobObject(static_cast<HANDLE>(m_job), 1);
#else
    if (pid > 0)
        ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
    m_process.kill();
}
