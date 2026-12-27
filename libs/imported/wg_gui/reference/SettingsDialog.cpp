#include "SettingsDialog.h"
#include <QFormLayout>
#include <QLineEdit>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QVBoxLayout>

SettingsDialog::SettingsDialog(const AppConfig &initial, QWidget *parent) : QDialog(parent) {
    setWindowTitle("Settings");

    m_gslibPathEdit = new QLineEdit(initial.gslibPath, this);
    m_defaultParFileEdit = new QLineEdit(initial.defaultParFile, this);
    m_externalEditorEdit = new QLineEdit(initial.externalEditor, this);
    m_saveParFileCheck = new QCheckBox(this);
    m_saveParFileCheck->setChecked(initial.saveParFile);
    m_warnIfExecutableMissingCheck = new QCheckBox(this);
    m_warnIfExecutableMissingCheck->setChecked(initial.warnIfExecutableMissing);
    m_showCommentsCheck = new QCheckBox(this);
    m_showCommentsCheck->setChecked(initial.showComments);

    auto *form = new QFormLayout;
    form->addRow("GSLIB backend directory", m_gslibPathEdit);
    form->addRow("Default .par file", m_defaultParFileEdit);
    form->addRow("External editor", m_externalEditorEdit);
    form->addRow("Save .par file", m_saveParFileCheck);
    form->addRow("Warn if executable missing", m_warnIfExecutableMissingCheck);
    form->addRow("Show comments", m_showCommentsCheck);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->addLayout(form);
    mainLayout->addWidget(buttons);
}

AppConfig SettingsDialog::result() const {
    AppConfig config;
    config.gslibPath = m_gslibPathEdit->text();
    config.defaultParFile = m_defaultParFileEdit->text();
    config.externalEditor = m_externalEditorEdit->text();
    config.saveParFile = m_saveParFileCheck->isChecked();
    config.warnIfExecutableMissing = m_warnIfExecutableMissingCheck->isChecked();
    config.showComments = m_showCommentsCheck->isChecked();
    return config;
}

void SettingsDialog::setGslibPathForTesting(const QString &path) {
    m_gslibPathEdit->setText(path);
}
