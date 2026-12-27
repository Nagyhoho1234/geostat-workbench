#pragma once
#include <QString>
#include <QStringList>
#include <QMap>

// Tracks which of a fixed universe of canonical program names (e.g.
// "addcoord", "kt3d") have a matching executable in a given backend
// directory. Platform-aware: looks for "<name>.exe" on Windows, "<name>"
// elsewhere.
class BackendRegistry {
public:
    explicit BackendRegistry(QStringList canonicalNames);

    // Re-checks every canonical name against backendDir. Safe to call
    // repeatedly (e.g. after the user changes the backend path in Settings).
    void rescan(const QString &backendDir);

    bool isAvailable(const QString &canonicalName) const;
    QString executablePath(const QString &canonicalName) const; // empty if unavailable
    QStringList availableNames() const;
    QStringList missingNames() const;

private:
    QStringList m_canonicalNames;
    QMap<QString, QString> m_resolvedPaths;
};
