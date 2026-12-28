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
// =============================================================================

#include <QByteArray>
#include <QDialog>
#include <QString>
#include <QStringList>

class QComboBox;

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
};

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    SettingsDialog(const engines::ServiceRegistry& services, QWidget* parent = nullptr);
    // Writes the dialog's values to AppSettings (also done on accept()).
    void apply();

private:
    QComboBox* engineCombo_;
    QComboBox* fitterCombo_;
};

}  // namespace gw::ui
