#include "gw/ui/shell/settings.hpp"

#include "gw/engines/services.hpp"
#include "gw/ui/shell/qt_types.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QSettings>
#include <QVBoxLayout>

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

void SettingsDialog::apply() {
    AppSettings::setDefaultEngine(engineCombo_->currentData().toString());
    AppSettings::setDefaultFitter(fitterCombo_->currentData().toString());
}

}  // namespace gw::ui
