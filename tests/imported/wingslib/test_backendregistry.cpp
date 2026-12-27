#include <QtTest/QtTest>
#include "core/BackendRegistry.h"

namespace {
// Mirrors BackendRegistry.cpp's platformExecutableName() so the stub files
// this test creates match what production code actually looks for.
QString stubExeName(const char *name) {
#ifdef Q_OS_WIN
    return QString(name) + ".exe";
#else
    return QString(name);
#endif
}
}

class TestBackendRegistry : public QObject {
    Q_OBJECT
private slots:
    void findsPresentExecutablesAndReportsMissing();
};

void TestBackendRegistry::findsPresentExecutablesAndReportsMissing() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // Create two fake "executables" (content irrelevant — only existence checked).
    QFile addcoordExe(dir.filePath(stubExeName("addcoord")));
    QVERIFY(addcoordExe.open(QIODevice::WriteOnly));
    addcoordExe.write("stub");
    addcoordExe.close();

    QFile kt3dExe(dir.filePath(stubExeName("kt3d")));
    QVERIFY(kt3dExe.open(QIODevice::WriteOnly));
    kt3dExe.write("stub");
    kt3dExe.close();

    BackendRegistry registry({"addcoord", "kt3d", "histplt"});
    registry.rescan(dir.path());

    QVERIFY(registry.isAvailable("addcoord"));
    QVERIFY(registry.isAvailable("kt3d"));
    QVERIFY(!registry.isAvailable("histplt"));

    QCOMPARE(registry.executablePath("addcoord"), dir.filePath(stubExeName("addcoord")));
    QVERIFY(registry.executablePath("histplt").isEmpty());

    QStringList available = registry.availableNames();
    available.sort();
    QCOMPARE(available, (QStringList{"addcoord", "kt3d"}));
    QCOMPARE(registry.missingNames(), (QStringList{"histplt"}));
}

QTEST_MAIN(TestBackendRegistry)
#include "test_backendregistry.moc"
