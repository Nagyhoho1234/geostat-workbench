#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QApplication>
#include <QDockWidget>
#include "gui/MainWindow.h"
#include "gui/DataPreviewWidget.h"
#include "gui/charts/HistogramChartView.h"
#include "gui/charts/ProbabilityChartView.h"
#include "gui/charts/QuantileChartView.h"
#include "gui/charts/ScatterChartView.h"
#include "gui/charts/BivariatePlotChartView.h"
#include "gui/charts/LocationMapChartView.h"
#include "gui/charts/PixelMapChartView.h"
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QPushButton>

// A friend of MainWindow (see MainWindow.h) so it can drive
// plotChart(ChartType) and read back m_dataPreview/m_chartDock directly --
// end-to-end "load data -> pick chart type -> widget appears" coverage
// without a real QFileDialog anywhere in the loop, per the task brief's
// Part 2/verification-step-3 guidance. VariogramChartView (its own
// gamv.out file dialog) and PixelMapChartView (its own grid-geometry
// QDialog) are deliberately NOT exercised here since both would pop a
// real modal dialog mid-test; their code paths are covered by manual
// review instead (see the task's final report).
class TestMainWindowChartIntegration : public QObject {
    Q_OBJECT
private slots:
    void init();
    void cleanup();

    void plotsHistogramFromLoadedData();
    void switchingChartTypeReplacesThePreviousChartDockRatherThanAccumulating();
    void plotsTwoColumnChartsFromSelectedColumns();
    void quantilePPModeIsReachableViaDialogCheckbox();
    void plotsLocationMapFromThreeSelectedColumns();
    void warnsAndBuildsNothingWhenNoDataIsLoadedYet();
    void pixelMapCategoriesAreSourcedFromTheOpenPixelplotForm();

private:
    QString writeSyntheticGeoEasFile();
    QTemporaryDir m_dir;
};

void TestMainWindowChartIntegration::init() {
    QVERIFY(m_dir.isValid());
}

void TestMainWindowChartIntegration::cleanup() {
}

QString TestMainWindowChartIntegration::writeSyntheticGeoEasFile() {
    QString path = m_dir.filePath("synthetic.dat");
    QFile file(path);
    file.open(QIODevice::WriteOnly | QIODevice::Text);
    QTextStream out(&file);
    out << "Synthetic Multi-Column\n";
    out << "3\n";
    out << "x\n";
    out << "y\n";
    out << "value\n";
    out << "1.0 10.0 5.0\n";
    out << "2.0 20.0 7.0\n";
    out << "3.0 30.0 2.0\n";
    out << "4.0 40.0 9.0\n";
    out << "5.0 50.0 4.0\n";
    file.close();
    return path;
}

void TestMainWindowChartIntegration::plotsHistogramFromLoadedData() {
    MainWindow window;
    window.m_dataPreview->loadFile(writeSyntheticGeoEasFile());
    QVERIFY(window.m_dataPreview->hasData());

    window.plotChart(ChartType::Histogram);

    QVERIFY(window.m_chartDock != nullptr);
    auto *view = qobject_cast<HistogramChartView*>(window.m_chartDock->widget());
    QVERIFY(view != nullptr);
    QVERIFY(view->binCount() > 0);
}

void TestMainWindowChartIntegration::switchingChartTypeReplacesThePreviousChartDockRatherThanAccumulating() {
    MainWindow window;
    window.m_dataPreview->loadFile(writeSyntheticGeoEasFile());

    window.plotChart(ChartType::Histogram);
    QVERIFY(qobject_cast<HistogramChartView*>(window.m_chartDock->widget()) != nullptr);

    window.plotChart(ChartType::Probability);

    // Only one chart dock should exist -- the Histogram one was replaced,
    // not left behind alongside the new Probability one (mirrors
    // openProgram()'s existing m_formDock replace-not-accumulate pattern).
    int dockCount = 0;
    for (QDockWidget *dock : window.findChildren<QDockWidget*>()) {
        if (dock->windowTitle() == "Histogram" || dock->windowTitle() == "Probability Plot")
            ++dockCount;
    }
    QCOMPARE(dockCount, 1);
    auto *view = qobject_cast<ProbabilityChartView*>(window.m_chartDock->widget());
    QVERIFY(view != nullptr);
    QVERIFY(view->pointCount() > 0);
    QCOMPARE(view->axisCount(), 2);
}

void TestMainWindowChartIntegration::plotsTwoColumnChartsFromSelectedColumns() {
    MainWindow window;
    window.m_dataPreview->loadFile(writeSyntheticGeoEasFile());

    window.plotChart(ChartType::Scatter);
    auto *scatter = qobject_cast<ScatterChartView*>(window.m_chartDock->widget());
    QVERIFY(scatter != nullptr);
    QCOMPARE(scatter->pointCount(), 5);

    window.plotChart(ChartType::BivariatePlot);
    auto *bivariate = qobject_cast<BivariatePlotChartView*>(window.m_chartDock->widget());
    QVERIFY(bivariate != nullptr);
    QCOMPARE(bivariate->pointCount(), 5);

    QTimer::singleShot(0, [] {
        if (QWidget *modal = QApplication::activeModalWidget())
            modal->close(); // dismiss without checking the box: defaults to Q-Q
    });
    window.plotChart(ChartType::Quantile);
    auto *quantile = qobject_cast<QuantileChartView*>(window.m_chartDock->widget());
    QVERIFY(quantile != nullptr);
    QCOMPARE(quantile->pointCount(), 5);
}

void TestMainWindowChartIntegration::quantilePPModeIsReachableViaDialogCheckbox() {
    MainWindow window;
    window.m_dataPreview->loadFile(writeSyntheticGeoEasFile());

    QTimer::singleShot(0, [] {
        QWidget *modal = QApplication::activeModalWidget();
        if (!modal)
            return;
        if (auto *checkBox = modal->findChild<QCheckBox*>())
            checkBox->setChecked(true);
        if (auto *buttons = modal->findChild<QDialogButtonBox*>()) {
            if (auto *okButton = buttons->button(QDialogButtonBox::Ok))
                okButton->click();
        }
    });
    window.plotChart(ChartType::Quantile);

    auto *quantile = qobject_cast<QuantileChartView*>(window.m_chartDock->widget());
    QVERIFY(quantile != nullptr);
    // P-P mode evaluates CDFs at the union of both columns' sorted values --
    // 10 points for this 5-row two-column fixture (Q-Q would give 5, see the
    // sibling test), proving ppMode genuinely reached true through the
    // dialog checkbox rather than the menu being stuck on Q-Q.
    QCOMPARE(quantile->pointCount(), 10);
}

void TestMainWindowChartIntegration::plotsLocationMapFromThreeSelectedColumns() {
    MainWindow window;
    window.m_dataPreview->loadFile(writeSyntheticGeoEasFile());

    window.plotChart(ChartType::LocationMap);

    auto *view = qobject_cast<LocationMapChartView*>(window.m_chartDock->widget());
    QVERIFY(view != nullptr);
    QCOMPARE(view->pointCount(), 5);
    QVERIFY(view->bucketCount() > 0);
}

void TestMainWindowChartIntegration::warnsAndBuildsNothingWhenNoDataIsLoadedYet() {
    MainWindow window;
    QVERIFY(!window.m_dataPreview->hasData());
    QVERIFY(window.m_chartDock == nullptr);

    // plotChart() reports "no data loaded" via a modal QMessageBox::warning
    // -- close it programmatically the instant the event loop starts
    // rather than trying to drive it, same rationale as
    // test_datapreviewwidget.cpp's failure-path test.
    QTimer::singleShot(0, [] {
        if (QWidget *modal = QApplication::activeModalWidget())
            modal->close();
    });
    window.plotChart(ChartType::Histogram);

    QVERIFY(window.m_chartDock == nullptr);
}

void TestMainWindowChartIntegration::pixelMapCategoriesAreSourcedFromTheOpenPixelplotForm() {
    MainWindow window;
    window.openProgram("pixelplt");
    QVERIFY(window.m_currentForm != nullptr);

    QVector<PixelMapChartView::Category> categories = window.currentPixelMapCategories();

    // schemas/pixelplt.json's `categories` repeatGroup defaults to ncat=4
    // rows, each identical to the schema's own itemFields defaults
    // (code=1, colorNum=3, label="Code_1" for the first row) since no user
    // edit has happened -- proving currentPixelMapCategories() genuinely
    // reads the open form's real repeat-group rows rather than returning
    // {} the way MainWindow::plotChart()'s PixelMap case used to.
    QCOMPARE(categories.size(), 4);
    QCOMPARE(categories[0].code, 1);
    QCOMPARE(categories[0].colorNum, 3);
    QCOMPARE(categories[0].label, QString("Code_1"));
}

QTEST_MAIN(TestMainWindowChartIntegration)
#include "test_mainwindow_chart_integration.moc"
