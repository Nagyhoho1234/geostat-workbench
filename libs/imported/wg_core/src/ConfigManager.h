#pragma once
#include <QString>
#include <QStringList>

struct AppConfig {
    QString gslibPath;
    QString defaultParFile;
    QString externalEditor;
    bool saveParFile = true;
    bool warnIfExecutableMissing = true;
    bool showComments = true;
    QStringList recentWorkingDirectories;
};

// Persists AppConfig as JSON at a caller-supplied path. Production callers
// pass QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
// + "/config.json"; tests pass a QTemporaryDir path. No registry usage.
class ConfigManager {
public:
    explicit ConfigManager(QString configPath);

    // Returns AppConfig{} (all defaults) if the file doesn't exist or is malformed.
    AppConfig load() const;
    bool save(const AppConfig &config, QString *errorOut = nullptr) const;

private:
    QString m_configPath;
};
