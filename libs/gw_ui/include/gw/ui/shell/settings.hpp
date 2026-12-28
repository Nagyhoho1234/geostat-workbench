#pragma once
// =============================================================================
//  gw/ui/shell/settings.hpp — persistent application settings (QSettings)
// =============================================================================
//  Organization/application names come from QCoreApplication (the app sets
//  "GeostatWorkbench"/"Workbench"; tests use their own). Keys:
//    vario/engine        default experimental-variogram engine id
//    vario/fitter        default fitter id ("" = the registry's default)
//    files/recent        recently opened projects (most recent first)
//    files/lastDir       last directory used in file dialogs
//    window/geometry, window/state
//  Wave 4: the GSLIB executable folder is not a QSettings key. It is
//  `gslibPath` of the GSLIB Toolbox config file (E17, ConfigManager:
//  <GenericConfigLocation>/GeostatWorkbench/gslib-toolbox.json or
//  $GW_GSLIB_TOOLBOX_CONFIG), so the GUI, gwb and the Toolbox read the same
//  value. GW_GSLIB_BIN_DIR still wins over it (the dialog says so).
// =============================================================================

#include <QByteArray>
#include <QDialog>
#include <QString>
#include <QStringList>

class QComboBox;
class QLabel;
class QLineEdit;

namespace gw::engines { class ServiceRegistry; }

namespace gw::ui {

class AppSettings {
public:
    static constexpr int kMaxRecent = 8;

    [[nodiscard]] static QString defaultEngine();     // "vw.directional" when unset
    static void setDefaultEngine(const QString& id);
    [[nodiscard]] static QString defaultFitter();     // "" when unset
    static void setDefaultFitter(const QString& id);

    [[nodiscard]] static QStringList recentProjects();
    static void addRecentProject(const QString& path);
    static void clearRecentProjects();

    [[nodiscard]] static QString lastDirectory();
    static void setLastDirectory(const QString& dir);

    [[nodiscard]] static QByteArray windowGeometry();
    [[nodiscard]] static QByteArray windowState();
    static void setWindowLayout(const QByteArray& geometry, const QByteArray& state);

    // GSLIB executable folder in the Toolbox config file ("" = the bundled
    // <application dir>/gslib). False (and *error) when the build has no GSLIB
    // support or the file cannot be written.
    [[nodiscard]] static QString gslibFolder();
    static bool setGslibFolder(const QString& dir, QString* error = nullptr);
    // The folder GSLIB runs use now (GW_GSLIB_BIN_DIR, else the config, else bundled).
    [[nodiscard]] static QString effectiveGslibFolder();
    [[nodiscard]] static bool gslibSupported();
};

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    SettingsDialog(const engines::ServiceRegistry& services, QWidget* parent = nullptr);
    // Writes the dialog's values to AppSettings (also done on accept()).
    void apply();

private:
    void updateGslibStatus();
    static QString ConfigManagerPath();

    QComboBox* engineCombo_;
    QComboBox* fitterCombo_;
    QLineEdit* gslibEdit_ = nullptr;     // objectName "gslibFolderEdit"
    QLabel* gslibStatus_ = nullptr;      // objectName "gslibStatusLabel"
};

}  // namespace gw::ui
