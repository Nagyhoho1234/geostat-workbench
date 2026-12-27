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
// use defaultConfigPath() (or the default constructor); tests pass a
// QTemporaryDir path. No registry usage.
class ConfigManager {
public:
    explicit ConfigManager(QString configPath);
    // GW-ADAPT: the Workbench's own location instead of WinGslib's
    // AppConfigLocation + "/config.json", so the GSLIB toolbox settings do
    // not depend on the host application's organization/application name
    // and never collide with a standalone WinGslib install.
    ConfigManager();
    // <GenericConfigLocation>/GeostatWorkbench/gslib-toolbox.json, or the
    // file named by the GW_GSLIB_TOOLBOX_CONFIG environment variable when set.
    static QString defaultConfigPath();
    QString configPath() const { return m_configPath; }
    // GW-ADAPT: WinGslib had no usable default for gslibPath (its tests and
    // docs pointed at a developer's C:/Codename_EpicFury/... tree). The
    // Workbench bundles the GSLIB executables in <application dir>/gslib;
    // an empty gslibPath means "use the bundled ones".
    static QString bundledGslibPath();
    static QString resolvedGslibPath(const AppConfig &config);

    // Returns AppConfig{} (all defaults) if the file doesn't exist or is malformed.
    AppConfig load() const;
    bool save(const AppConfig &config, QString *errorOut = nullptr) const;

private:
    QString m_configPath;
};
