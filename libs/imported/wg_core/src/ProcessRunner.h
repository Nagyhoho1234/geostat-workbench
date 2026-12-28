#pragma once
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTemporaryFile>
#include <memory>

// Runs an external GSLIB executable, streaming stdout/stderr as they arrive
// and reporting the exit code when done. Replaces the original WinGslib's
// conspawn.exe mechanism.
class ProcessRunner : public QObject {
    Q_OBJECT
public:
    explicit ProcessRunner(QObject *parent = nullptr);
    // GW-ADAPT: a runner destroyed while its process runs kills the whole
    // process tree (no orphaned GSLIB executables).
    ~ProcessRunner() override;

    // GW-ADAPT: process-tree termination. Kills the running executable and
    // every process it started (Windows: a kill-on-close job object plus a
    // descendant sweep; POSIX: the child's own process group). finished()
    // is still emitted afterwards with QProcess's exit code for a killed
    // process. No-op when nothing is running.
    void cancel();
    bool isRunning() const;
    qint64 processId() const;

    // Non-blocking. exePath must be an absolute path. args are passed as-is
    // (e.g. {"addcoord.par"}). cwd is the working directory the process runs
    // in — relative paths inside the .par file resolve against it. Use this
    // for the common case: backends that read their .par filename as a CLI
    // argument (ProgramSchema::InvocationMode::Argv).
    void run(const QString &exePath, const QStringList &args, const QString &cwd);

    // Non-blocking, for backends that prompt-and-read their .par filename
    // from stdin instead of taking it as a CLI argument (no `getarg` call in
    // their Fortran source — ProgramSchema::InvocationMode::Stdin). exePath
    // must be absolute; parFileName is the bare filename (e.g. "anneal.par",
    // resolved against cwd, matching what the prompt expects) written to a
    // real temp file plus a trailing newline and wired up via
    // QProcess::setStandardInputFile() — an anonymous pipe does not
    // reliably satisfy these Fortran runtimes' unit-5 reads, a real file
    // handle does (see tests/test_schema_anneal.cpp / test_schema_bicalib.cpp
    // for the pattern this mirrors). cwd is the working directory the
    // process runs in.
    void runViaStdin(const QString &exePath, const QString &parFileName, const QString &cwd);

    // GW-ADAPT: (N-13) environment of the next run() / runViaStdin(), so a
    // caller can set e.g. OMP_NUM_THREADS per process instead of changing
    // the shared process environment around start().
    void setProcessEnvironment(const QProcessEnvironment &env) { m_process.setProcessEnvironment(env); }

signals:
    void outputLine(const QString &line);
    void finished(int exitCode);
    void failedToStart(const QString &reason);

private:
    void prepareStart();          // GW-ADAPT
    void attachToJob();           // GW-ADAPT (Windows job object)

    QProcess m_process;
    std::unique_ptr<QTemporaryFile> m_stdinFile;
    void *m_job = nullptr;        // GW-ADAPT: Windows job HANDLE, null elsewhere
};
