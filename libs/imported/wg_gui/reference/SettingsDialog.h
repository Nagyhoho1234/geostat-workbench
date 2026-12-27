#pragma once
#include <QDialog>
#include "core/ConfigManager.h"

class QLineEdit;
class QCheckBox;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(const AppConfig &initial, QWidget *parent = nullptr);

    AppConfig result() const;

    // Test-only convenience setter (avoids driving the QLineEdit via QTest
    // mouse/keyboard simulation just to verify the results() wiring).
    void setGslibPathForTesting(const QString &path);

private:
    // NOTE: m_defaultParFileEdit, m_externalEditorEdit, m_saveParFileCheck, and
    // m_showCommentsCheck are collected here and persisted via ConfigManager, but
    // no current app behavior reads or acts on them yet (writeParFile always emits
    // comments regardless of showComments; runCurrentProgram always writes the
    // .par file regardless of saveParFile). They are placeholders for a later
    // phase (native charting, more programs) where they become relevant.
    QLineEdit *m_gslibPathEdit;
    QLineEdit *m_defaultParFileEdit;
    QLineEdit *m_externalEditorEdit;
    QCheckBox *m_saveParFileCheck;
    QCheckBox *m_warnIfExecutableMissingCheck;
    QCheckBox *m_showCommentsCheck;
};
