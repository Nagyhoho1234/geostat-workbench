#include "BackendRegistry.h"
#include <QFileInfo>
#include <QDir>

namespace {
QString platformExecutableName(const QString &canonicalName) {
#ifdef Q_OS_WIN
    return canonicalName + ".exe";
#else
    return canonicalName;
#endif
}
}

BackendRegistry::BackendRegistry(QStringList canonicalNames)
    : m_canonicalNames(std::move(canonicalNames)) {}

void BackendRegistry::rescan(const QString &backendDir) {
    m_resolvedPaths.clear();
    QDir dir(backendDir);
    for (const QString &name : m_canonicalNames) {
        QString candidate = dir.filePath(platformExecutableName(name));
        QFileInfo info(candidate);
        if (info.exists() && info.isFile())
            m_resolvedPaths.insert(name, candidate);
    }
}

bool BackendRegistry::isAvailable(const QString &canonicalName) const {
    return m_resolvedPaths.contains(canonicalName);
}

QString BackendRegistry::executablePath(const QString &canonicalName) const {
    return m_resolvedPaths.value(canonicalName);
}

QStringList BackendRegistry::availableNames() const {
    return m_resolvedPaths.keys();
}

QStringList BackendRegistry::missingNames() const {
    QStringList missing;
    for (const QString &name : m_canonicalNames)
        if (!m_resolvedPaths.contains(name))
            missing << name;
    return missing;
}
