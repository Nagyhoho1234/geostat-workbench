#include <QtTest/QtTest>
#include "gui/SettingsDialog.h"

class TestSettingsDialog : public QObject {
    Q_OBJECT
private slots:
    void reflectsInitialConfigAndReturnsEditedResult();
};

void TestSettingsDialog::reflectsInitialConfigAndReturnsEditedResult() {
    AppConfig initial;
    initial.gslibPath = "C:/Codename_EpicFury/gslib2_opt/bin_opt";
    initial.saveParFile = true;
    initial.warnIfExecutableMissing = false;

    SettingsDialog dialog(initial);

    AppConfig unchanged = dialog.result();
    QCOMPARE(unchanged.gslibPath, initial.gslibPath);
    QCOMPARE(unchanged.warnIfExecutableMissing, initial.warnIfExecutableMissing);

    dialog.setGslibPathForTesting("D:/other/bin_opt");
    AppConfig edited = dialog.result();
    QCOMPARE(edited.gslibPath, QStringLiteral("D:/other/bin_opt"));
}

QTEST_MAIN(TestSettingsDialog)
#include "test_settingsdialog.moc"
