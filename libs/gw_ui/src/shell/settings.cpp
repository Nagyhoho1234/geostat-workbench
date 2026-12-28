#include "gw/ui/shell/settings.hpp"

#include "gw/engines/services.hpp"
#include "gw/ui/shell/qt_types.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#if defined(GW_UI_HAVE_GSLIB)
#include "gw/gslib/operation.hpp"
#include "ConfigManager.h"
#endif

namespace gw::ui {

QString AppSettings::defaultEngine() {
    return QSettings().value(QStringLiteral("vario/engine"), qstr(engines::ids::kDirectional)).toString();
}
void AppSettings::setDefaultEngine(const QString& id) { QSettings().setValue(QStringLiteral("vario/engine"), id); }

QString AppSettings::defaultFitter() { return QSettings().value(QStringLiteral("vario/fitter")).toString(); }
void AppSettings::setDefaultFitter(const QString& id) { QSettings().setValue(QStringLiteral("vario/fitter"), id); }

QStringList AppSettings::recentProjects() {
    return QSettings().value(QStringLiteral("files/recent")).toStringList();
}

void AppSettings::addRecentProject(const QString& path) {
    const QString p = QDir::toNativeSeparators(path);
    QStringList list = recentProjects();
    list.removeAll(p);
    list.prepend(p);
    while (list.size() > kMaxRecent) list.removeLast();
    QSettings().setValue(QStringLiteral("files/recent"), list);
}

void AppSettings::clearRecentProjects() { QSettings().remove(QStringLiteral("files/recent")); }

QString AppSettings::lastDirectory() { return QSettings().value(QStringLiteral("files/lastDir")).toString(); }
void AppSettings::setLastDirectory(const QString& dir) { QSettings().setValue(QStringLiteral("files/lastDir"), dir); }

QByteArray AppSettings::windowGeometry() { return QSettings().value(QStringLiteral("window/geometry")).toByteArray(); }
QByteArray AppSettings::windowState() { return QSettings().value(QStringLiteral("window/state")).toByteArray(); }
void AppSettings::setWindowLayout(const QByteArray& geometry, const QByteArray& state) {
    QSettings s;
    s.setValue(QStringLiteral("window/geometry"), geometry);
    s.setValue(QStringLiteral("window/state"), state);
}

bool AppSettings::gslibSupported() {
#if defined(GW_UI_HAVE_GSLIB)
    return true;
#else
    return false;
#endif
}

QString AppSettings::gslibFolder() {
#if defined(GW_UI_HAVE_GSLIB)
    return ConfigManager().load().gslibPath;
#else
    return {};
#endif
}

bool AppSettings::setGslibFolder(const QString& dir, QString* error) {
#if defined(GW_UI_HAVE_GSLIB)
    ConfigManager cfg;
    AppConfig c = cfg.load();
    c.gslibPath = dir.trimmed().isEmpty() ? QString() : QDir::fromNativeSeparators(dir.trimmed());
    return cfg.save(c, error);
#else
    (void)dir;
    if (error) *error = QStringLiteral("this build has no GSLIB support");
    return false;
#endif
}

QString AppSettings::effectiveGslibFolder() {
#if defined(GW_UI_HAVE_GSLIB)
    return QDir::fromNativeSeparators(QString::fromStdWString(gslib::default_gslib_bin_dir().wstring()));
#else
    return {};
#endif
}

SettingsDialog::SettingsDialog(const engines::ServiceRegistry& services, QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Settings"));
    engineCombo_ = new QComboBox(this);
    engineCombo_->setObjectName(QStringLiteral("engineCombo"));
    for (const auto& info : services.list(engines::ServiceKind::ExperimentalEngine))
        engineCombo_->addItem(qstr(info.title), qstr(info.id));
    engineCombo_->setCurrentIndex(std::max(0, engineCombo_->findData(AppSettings::defaultEngine())));

    fitterCombo_ = new QComboBox(this);
    fitterCombo_->setObjectName(QStringLiteral("fitterCombo"));
    fitterCombo_->addItem(QStringLiteral("(registry default)"), QString());
    for (const auto& info : services.list(engines::ServiceKind::VariogramFitter))
        fitterCombo_->addItem(qstr(info.title), qstr(info.id));
    fitterCombo_->setCurrentIndex(std::max(0, fitterCombo_->findData(AppSettings::defaultFitter())));

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Experimental variogram engine:"), engineCombo_);
    form->addRow(QStringLiteral("Variogram fitter:"), fitterCombo_);

    // Wave 4: GSLIB executable folder (Toolbox config file, E17).
    gslibEdit_ = new QLineEdit(this);
    gslibEdit_->setObjectName(QStringLiteral("gslibFolderEdit"));
    gslibEdit_->setPlaceholderText(QStringLiteral("(bundled: <application folder>/gslib)"));
    gslibEdit_->setText(QDir::toNativeSeparators(AppSettings::gslibFolder()));
    auto* browse = new QPushButton(QStringLiteral("Browse…"), this);
    browse->setObjectName(QStringLiteral("gslibBrowseButton"));
    auto* row = new QHBoxLayout;
    row->addWidget(gslibEdit_, 1);
    row->addWidget(browse);
    form->addRow(QStringLiteral("GSLIB executables folder:"), row);
    gslibStatus_ = new QLabel(this);
    gslibStatus_->setObjectName(QStringLiteral("gslibStatusLabel"));
    gslibStatus_->setWordWrap(true);
    form->addRow(QString(), gslibStatus_);
    const bool gslib = AppSettings::gslibSupported();
    gslibEdit_->setEnabled(gslib);
    browse->setEnabled(gslib);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("GSLIB executables folder"),
                                                            gslibEdit_->text());
        if (!d.isEmpty()) gslibEdit_->setText(QDir::toNativeSeparators(d));
    });
    connect(gslibEdit_, &QLineEdit::textChanged, this, [this] { updateGslibStatus(); });
    updateGslibStatus();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        apply();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);
}

void SettingsDialog::updateGslibStatus() {
    if (!AppSettings::gslibSupported()) {
        gslibStatus_->setText(QStringLiteral("This build has no GSLIB support."));
        return;
    }
    QString text;
    const QString typed = gslibEdit_->text().trimmed();
    if (!typed.isEmpty() && !QFileInfo(typed).isDir()) text = QStringLiteral("The folder does not exist. ");
    const QString env = qEnvironmentVariable("GW_GSLIB_BIN_DIR");
    if (!env.isEmpty())
        text += QStringLiteral("GW_GSLIB_BIN_DIR is set (%1) and is used instead of this folder.")
                    .arg(QDir::toNativeSeparators(env));
    else
        text += QStringLiteral("Saved in %1.").arg(QDir::toNativeSeparators(ConfigManagerPath()));
    gslibStatus_->setText(text);
}

QString SettingsDialog::ConfigManagerPath() {
#if defined(GW_UI_HAVE_GSLIB)
    return ConfigManager::defaultConfigPath();
#else
    return {};
#endif
}

void SettingsDialog::apply() {
    AppSettings::setDefaultEngine(engineCombo_->currentData().toString());
    AppSettings::setDefaultFitter(fitterCombo_->currentData().toString());
    if (AppSettings::gslibSupported() &&
        QDir::fromNativeSeparators(gslibEdit_->text().trimmed()) != AppSettings::gslibFolder())
        (void)AppSettings::setGslibFolder(gslibEdit_->text());
}

}  // namespace gw::ui
