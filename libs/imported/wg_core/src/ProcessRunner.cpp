#include "ProcessRunner.h"

ProcessRunner::ProcessRunner(QObject *parent) : QObject(parent) {
    m_process.setProcessChannelMode(QProcess::MergedChannels);

    connect(&m_process, &QProcess::readyReadStandardOutput, this, [this]() {
        while (m_process.canReadLine()) {
            QByteArray line = m_process.readLine();
            emit outputLine(QString::fromUtf8(line).trimmed());
        }
    });

    connect(&m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int exitCode, QProcess::ExitStatus) {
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
    m_process.setStandardInputFile(QString());
    m_stdinFile.reset();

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

    m_process.setWorkingDirectory(cwd);
    m_process.setStandardInputFile(m_stdinFile->fileName());
    m_process.start(exePath, {});
}
