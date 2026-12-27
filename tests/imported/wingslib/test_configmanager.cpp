#include <QtTest/QtTest>
#include "core/ConfigManager.h"

class TestConfigManager : public QObject {
    Q_OBJECT
private slots:
    void returnsDefaultsWhenFileMissing();
    void savesAndReloadsValues();
    void savingToDirectoryFails();
};

void TestConfigManager::returnsDefaultsWhenFileMissing() {
    QTemporaryDir dir;
    ConfigManager manager(dir.filePath("does_not_exist.json"));
    AppConfig config = manager.load();
    QVERIFY(config.gslibPath.isEmpty());
    QVERIFY(config.saveParFile);
    QVERIFY(config.warnIfExecutableMissing);
    QVERIFY(config.showComments);
    QVERIFY(config.recentWorkingDirectories.isEmpty());
}

void TestConfigManager::savesAndReloadsValues() {
    QTemporaryDir dir;
    QString path = dir.filePath("config.json");
    ConfigManager manager(path);

    AppConfig config;
    config.gslibPath = "C:/Codename_EpicFury/gslib2_opt/bin_opt";
    config.defaultParFile = "addcoord.par";
    config.externalEditor = "notepad.exe";
    config.saveParFile = false;
    config.warnIfExecutableMissing = true;
    config.showComments = false;
    config.recentWorkingDirectories = {"C:/work/project1", "C:/work/project2"};

    QString error;
    QVERIFY2(manager.save(config, &error), qPrintable(error));

    AppConfig reloaded = manager.load();
    QCOMPARE(reloaded.gslibPath, config.gslibPath);
    QCOMPARE(reloaded.defaultParFile, config.defaultParFile);
    QCOMPARE(reloaded.externalEditor, config.externalEditor);
    QCOMPARE(reloaded.saveParFile, config.saveParFile);
    QCOMPARE(reloaded.warnIfExecutableMissing, config.warnIfExecutableMissing);
    QCOMPARE(reloaded.showComments, config.showComments);
    QCOMPARE(reloaded.recentWorkingDirectories, config.recentWorkingDirectories);
}

void TestConfigManager::savingToDirectoryFails() {
    // Test that save() returns false and sets errorOut when write fails.
    // This simulates a write failure by attempting to save to a directory path,
    // which will fail when trying to open/write (QFile::open or QFile::write returns error).
    QTemporaryDir dir;
    QString dirPath = dir.filePath("subdir");
    QDir().mkpath(dirPath);  // Create the directory

    // Now try to use that directory as the config file path
    ConfigManager manager(dirPath);

    AppConfig config;
    config.gslibPath = "some/path";

    QString error;
    bool result = manager.save(config, &error);

    QVERIFY(!result);
    QVERIFY(!error.isEmpty());
}

QTEST_MAIN(TestConfigManager)
#include "test_configmanager.moc"
