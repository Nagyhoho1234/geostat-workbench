#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QApplication>
#include "gui/DataPreviewWidget.h"

class TestDataPreviewWidget : public QObject {
    Q_OBJECT
private slots:
    void loadFilePopulatesDataTitleAndTable();
    void loadFileWithMultipleColumnsPopulatesAllVariableNames();
    void configureColumnPickersControlsSelectionAvailability();
    void loadFileFailureLeavesPreviouslyLoadedDataUntouched();
};

void TestDataPreviewWidget::loadFilePopulatesDataTitleAndTable() {
    DataPreviewWidget widget;
    QVERIFY(!widget.hasData());

    widget.loadFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_geoeas.dat");

    QVERIFY(widget.hasData());
    QCOMPARE(widget.data().title, QStringLiteral("Gridded Realization"));
    QCOMPARE(widget.data().variableNames, QStringList{"value"});
    QCOMPARE(widget.data().rows.size(), 5);
    QCOMPARE(widget.data().rows[0][0], 1.0);
    QCOMPARE(widget.data().rows[4][0], 5.0);
}

void TestDataPreviewWidget::loadFileWithMultipleColumnsPopulatesAllVariableNames() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("synthetic.dat");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "Synthetic Multi-Column\n";
    out << "3\n";
    out << "x\n";
    out << "y\n";
    out << "z\n";
    out << "1.0 10.0 100.0\n";
    out << "2.0 20.0 200.0\n";
    out << "3.0 30.0 300.0\n";
    file.close();

    DataPreviewWidget widget;
    widget.loadFile(path);

    QVERIFY(widget.hasData());
    QCOMPARE(widget.data().variableNames, (QStringList{"x", "y", "z"}));
    QCOMPARE(widget.data().rows.size(), 3);
    QCOMPARE(widget.data().rows[1][2], 200.0);
}

void TestDataPreviewWidget::configureColumnPickersControlsSelectionAvailability() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("synthetic.dat");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "Synthetic\n3\nx\ny\nz\n1.0 10.0 100.0\n2.0 20.0 200.0\n";
    file.close();

    DataPreviewWidget widget;
    // Before any data is loaded, every selection is -1 regardless of
    // picker configuration.
    widget.configureColumnPickers({"Column"});
    QCOMPARE(widget.selectedColumn1(), -1);

    widget.loadFile(path);

    // Single-column-chart configuration: only combo 1 is "active".
    widget.configureColumnPickers({"Column"});
    QVERIFY(widget.selectedColumn1() >= 0);
    QCOMPARE(widget.selectedColumn2(), -1);
    QCOMPARE(widget.selectedColumn3(), -1);

    // Three-column-chart configuration: all three become active, with
    // distinct default selections (0, 1, 2) so e.g. LocationMap doesn't
    // default X/Y/Value all to the same column.
    widget.configureColumnPickers({"X", "Y", "Value"});
    QCOMPARE(widget.selectedColumn1(), 0);
    QCOMPARE(widget.selectedColumn2(), 1);
    QCOMPARE(widget.selectedColumn3(), 2);
}

void TestDataPreviewWidget::loadFileFailureLeavesPreviouslyLoadedDataUntouched() {
    DataPreviewWidget widget;
    widget.loadFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_geoeas.dat");
    QVERIFY(widget.hasData());
    QString titleBefore = widget.data().title;

    // loadFile() on failure reports the error via QMessageBox::warning,
    // which is modal (exec()) -- close it programmatically the instant the
    // event loop starts so this test doesn't hang waiting for a click that
    // will never come (this project has no headless-testable file dialog
    // for the SAME reason; see test_parameterformwidget_sequence.cpp's
    // browse-button test, which sidesteps the analogous QFileDialog
    // instead of trying to drive it).
    QTimer::singleShot(0, [] {
        if (QWidget *modal = QApplication::activeModalWidget())
            modal->close();
    });
    widget.loadFile(QString(WINGSLIB_FIXTURES_DIR) + "/does_not_exist.dat");

    QVERIFY(widget.hasData());
    QCOMPARE(widget.data().title, titleBefore);
}

QTEST_MAIN(TestDataPreviewWidget)
#include "test_datapreviewwidget.moc"
