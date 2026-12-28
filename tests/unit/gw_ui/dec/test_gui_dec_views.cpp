// m7 decision round, GUI gaps (QtTest, offscreen; label ui):
//   csvDialog / csvImport   Data > Import CSV…: CsvImportDialog options and
//                           re-parse, DataTools::importCsv → active Dataset with roles
//   cvView*                 CrossValidation objects open in a CrossValidationView
//                           (table, statistics, scatter + error map) — E-G-9
//   packedProject           File > Save packed copy / Open packed project (.gwpz)
#include "charts/cross_validation_view.hpp"
#include "data/csv_import.hpp"
#include "data/data_tools.hpp"
#include "krige/krige_dialog.hpp"

#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/session.hpp"

#include "gui/charts/LocationMapChartView.h"
#include "gui/charts/ScatterChartView.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSettings>
#include <QTabWidget>
#include <QTableWidget>
#include <QtTest>

#include <cmath>
#include <limits>

using namespace gw;
using namespace gw::ui;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

QString workDir(const QString& sub) {
    const QString d = QStringLiteral(GW_TEST_WORK_DIR "/dec/") + sub;
    QDir(d).removeRecursively();
    QDir().mkpath(d);
    return d;
}

QString writeFile(const QString& path, const QByteArray& text) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return {};
    f.write(text);
    return path;
}

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 7;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * 20.0);
        y.values.push_back(hash01(static_cast<std::uint64_t>(i + 1000)) * 20.0);
        v.values.push_back(1.0 + hash01(static_cast<std::uint64_t>(i + 7)) + 0.05 * x.values.back());
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

}  // namespace

class TestGuiDecViews : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
        QCoreApplication::setApplicationName(QStringLiteral("GuiDecTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, workDir(QStringLiteral("settings")));
        qputenv("GW_GSLIB_TOOLBOX_CONFIG", (workDir(QStringLiteral("config")) + "/gslib-toolbox.json").toUtf8());
    }

    void csvDialog() {
        const QString path = writeFile(workDir(QStringLiteral("csv1")) + "/wells.csv",
                                       "Name;Easting;Northing;Depth;Au;Cu\n"
                                       "W1;100,5;200;5;1,5;NA\n"
                                       "W2;110;210,25;6;2;0,3\n"
                                       "W3;120;220;7;-999;0,4\n");
        QVERIFY(!path.isEmpty());
        data::CsvImportDialog dlg(path);
        QVERIFY2(dlg.isValid(), qPrintable(dlg.errorText()));
        QCOMPARE(dlg.parsed()->delimiter, csv::Delimiter::Semicolon);
        QCOMPARE(dlg.parsed()->decimal, csv::DecimalPoint::Comma);
        QCOMPARE(dlg.parsed()->table.rows(), std::size_t{3});
        auto* summary = dlg.findChild<QLabel*>(QStringLiteral("summaryLabel"));
        QVERIFY(summary->text().contains(QStringLiteral("Name")));   // text column reported
        auto* preview = dlg.findChild<QTableWidget*>(QStringLiteral("previewTable"));
        QCOMPARE(preview->columnCount(), 5);
        QCOMPARE(preview->item(0, 0)->text(), QStringLiteral("100.5"));

        // Detected coordinates: Easting / Northing, Z = Depth; variables = the rest.
        auto spec = dlg.pointSpec();
        QCOMPARE(spec.x, std::optional<std::size_t>{0});
        QCOMPARE(spec.y, std::optional<std::size_t>{1});
        QCOMPARE(spec.z, std::optional<std::size_t>{2});
        QCOMPARE(spec.variables, (std::vector<std::size_t>{3, 4}));
        QCOMPARE(spec.name, std::string("wells"));

        // A different delimiter re-parses (one column of text → error), and back.
        auto* delim = dlg.findChild<QComboBox*>(QStringLiteral("delimiterCombo"));
        delim->setCurrentIndex(delim->findData(static_cast<int>(csv::Delimiter::Tab)));
        QVERIFY(!dlg.isValid());
        delim->setCurrentIndex(0);
        QVERIFY(dlg.isValid());
        QCOMPARE(dlg.pointSpec().z, std::optional<std::size_t>{2});   // detected again

        // Z none, one variable, and an extra missing token.
        auto* z = dlg.findChild<QComboBox*>(QStringLiteral("zCombo"));
        z->setCurrentIndex(0);
        auto* vars = dlg.findChild<QListWidget*>(QStringLiteral("variableList"));
        for (int i = 0; i < vars->count(); ++i)
            vars->item(i)->setCheckState(vars->item(i)->text() == QStringLiteral("Cu") ? Qt::Checked : Qt::Unchecked);
        auto* missing = dlg.findChild<QLineEdit*>(QStringLiteral("missingEdit"));
        missing->setText(QStringLiteral("NA -999 2"));
        emit missing->editingFinished();
        spec = dlg.pointSpec();
        QVERIFY(!spec.z);
        QCOMPARE(spec.variables, (std::vector<std::size_t>{4}));
        const auto ro = dlg.readOptions();
        QCOMPARE(ro.missing.size(), std::size_t{3});
        QCOMPARE(ro.delimiter, csv::Delimiter::Auto);
    }

    void csvImport() {
        const QString path = writeFile(workDir(QStringLiteral("csv2")) + "/pts.csv",
                                       "x,y,grade\n1,2,0.5\n3,4,\n5,6,0.7\n");
        MainWindow w;
        w.setInteractive(false);
        auto* tools = data::DataTools::install(&w);
        bool hasAction = false;
        for (QAction* a : tools->menu()->actions()) hasAction = hasAction || a->objectName() == QStringLiteral("importCsvAction");
        QVERIFY(hasAction);
        const auto id = tools->importCsv(path);
        QVERIFY2(id, qPrintable(tools->lastError()));
        const Project& p = w.session()->project();
        const auto* ds = p.get(Ref<Dataset>{*id});
        QVERIFY(ds);
        QCOMPARE(ds->name, std::string("pts"));
        QCOMPARE(ds->row_count(), std::size_t{3});
        QCOMPARE(ds->roles.at(ColumnRole::X), std::vector<std::size_t>{0});
        QCOMPARE(ds->roles.at(ColumnRole::Variable), std::vector<std::size_t>{2});
        QVERIFY(std::isnan(ds->columns[2].values[1]));
        QVERIFY(p.active().dataset);
        QCOMPARE(p.active().dataset->id, *id);
        QVERIFY(w.session()->undo());   // one undoable add
        QVERIFY(!p.contains(*id));

        // Failure: no file.
        QVERIFY(!tools->importCsv(path + QStringLiteral(".missing")));
        QVERIFY(!tools->lastError().isEmpty());
    }

    // Hand-made object: statistics and table columns.
    void cvViewTable() {
        Project p;
        Dataset ds = points(3);
        const ObjectId did = ObjectId::generate();
        QVERIFY(p.execute(add_object(p, did, ObjectValue{ds}, "pts")).has_value());
        CrossValidation cv;
        cv.rows = {0, 1, 2};
        cv.true_value = {1.0, 2.0, 3.0};
        cv.estimate = {1.5, kNaN, 2.0};
        cv.variance = {0.25, 0.5, 0.0};
        const ObjectId id = ObjectId::generate();
        QVERIFY(p.execute(add_object(p, id, ObjectValue{cv}, "xval", {Dependency{did, p.revision_of(did)}})).has_value());

        charts::CrossValidationView view(p, id);
        const auto& s = view.summary();
        QCOMPARE(s.total, std::size_t{3});
        QCOMPARE(s.n, std::size_t{2});
        QVERIFY(std::abs(s.me - (0.5 - 1.0) / 2.0) < 1e-12);
        QVERIFY(std::abs(s.mse - (0.25 + 1.0) / 2.0) < 1e-12);
        QVERIFY(std::abs(s.msse - (0.25 / 0.25) / 2.0) < 1e-12);   // zero variance skipped
        QVERIFY(std::abs(s.r - 1.0) < 1e-12);                      // two points: r = 1
        QVERIFY(view.summaryText().contains(QStringLiteral("n = 2 of 3")));

        QTableWidget* t = view.table();
        QCOMPARE(t->rowCount(), 3);
        QStringList headers;
        for (int c = 0; c < t->columnCount(); ++c) headers << t->horizontalHeaderItem(c)->text();
        QCOMPARE(headers, (QStringList{"Row", "X", "Y", "True", "Estimate", "Error", "Std. dev.", "Std. error"}));
        QCOMPARE(t->item(0, 1)->text(), QString::number(ds.columns[0].values[0], 'g', 6));
        QCOMPARE(t->item(0, 5)->text(), QStringLiteral("0.5"));
        QCOMPARE(t->item(0, 6)->text(), QStringLiteral("0.5"));
        QCOMPARE(t->item(0, 7)->text(), QStringLiteral("1"));
        QCOMPARE(t->item(1, 4)->text(), QStringLiteral("—"));    // not estimated
        QCOMPARE(t->item(2, 7)->text(), QStringLiteral("—"));    // zero variance
        QCOMPARE(view.scatter()->pointCount(), 2);
        QCOMPARE(view.errorMap()->pointCount(), 2);
        QVERIFY(view.chartTabs()->isTabEnabled(1));

        // Without the dataset: no coordinates, no error map; removal shows a message.
        QVERIFY(p.execute(remove_object(p, did)).has_value());
        QCOMPARE(view.table()->columnCount(), 6);
        QVERIFY(!view.chartTabs()->isTabEnabled(1));
        QVERIFY(view.message().contains(QStringLiteral("not in the project")));
        QVERIFY(p.execute(remove_object(p, id)).has_value());
        QVERIFY(view.message().contains(QStringLiteral("removed")));
        QVERIFY(p.undo().has_value());
        QCOMPARE(view.summary().n, std::size_t{2});
    }

    // A real native cross-validation opened from the main window (project tree path).
    void cvViewFromMainWindow() {
        MainWindow w;
        w.setInteractive(false);
        Session* s = w.session();
        auto did = s->addObject(ObjectValue{points(40)}, QStringLiteral("pts"));
        VariogramModel m;
        Structure st;
        st.type = StructureType::Spherical;
        st.sill = 1.0;
        st.length = 10.0;
        m.structures = {st};
        m.nugget_micro = 0.1;
        auto mid = s->addObject(ObjectValue{m}, QStringLiteral("m"));
        GridDef g;
        g.nx = g.ny = 5;
        g.xmn = g.ymn = 2.0;
        g.xsiz = g.ysiz = 4.0;
        auto gid = s->addObject(ObjectValue{g}, QStringLiteral("g"));
        QVERIFY(did && mid && gid);
        krige::KrigeDialog dlg(s, nullptr);
        QVERIFY(dlg.setDataset(*did));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.setModel(*mid));
        QVERIFY(dlg.setGrid(*gid));
        QVERIFY(dlg.setEngine(krige::KrigeEngine::Native3D));
        QVERIFY2(dlg.crossValidate(), qPrintable(dlg.statusText()));
        const ObjectId cvid = *dlg.lastOutput();
        const auto* cv = s->project().get(Ref<CrossValidation>{cvid});
        QVERIFY(cv);

        w.showObject(cvid);
        auto* view = qobject_cast<charts::CrossValidationView*>(w.pages()->currentWidget());
        QVERIFY(view);
        QCOMPARE(view->source(), cvid);
        QCOMPARE(w.openChartView(cvid), static_cast<QWidget*>(view));   // raised, not duplicated
        QCOMPARE(view->table()->rowCount(), 40);
        const auto& sum = view->summary();
        QVERIFY(sum.n > 30);
        QVERIFY(std::abs(sum.me - cv->mean_error) < 1e-9);
        QVERIFY(std::abs(sum.mse - cv->mean_squared_error) < 1e-9);
        QVERIFY(std::abs(sum.msse - cv->mean_standardized_squared_error) < 1e-9);
        QVERIFY(std::abs(sum.r - cv->correlation) < 1e-9);
        QCOMPARE(view->scatter()->pointCount(), static_cast<int>(sum.n));
    }

    void packedProject() {
        const QString dir = workDir(QStringLiteral("gwpz"));
        MainWindow w;
        w.setInteractive(false);
        auto did = w.session()->addObject(ObjectValue{points(5)}, QStringLiteral("pts"));
        QVERIFY(did);
        QVERIFY(!w.savePackedCopy(dir + "/early.gwpz"));   // no location, no dialog
        QVERIFY(w.saveProjectAs(dir + "/Share.gwproj"));
        w.session()->addObject(ObjectValue{points(7)}, QStringLiteral("more"));   // dirty: saved before packing
        QVERIFY2(w.savePackedCopy(dir + "/share.gwpz"), qPrintable(w.session()->lastError()));
        QVERIFY(!w.session()->isDirty());
        QVERIFY(QFileInfo::exists(dir + "/share.gwpz"));

        QVERIFY(w.newProject());
        QVERIFY2(w.openPackedProject(dir + "/share.gwpz"), qPrintable(w.session()->lastError()));
        QCOMPARE(QDir::fromNativeSeparators(w.session()->location()), dir + "/share/Share.gwproj");
        QCOMPARE(w.session()->project().list(ObjectKind::Dataset).size(), std::size_t{2});
        QVERIFY(w.session()->project().contains(*did));
        QVERIFY(w.openPackedProject(dir + "/share.gwpz"));   // the folder exists: a new one
        QCOMPARE(QDir::fromNativeSeparators(w.session()->location()), dir + "/share (2)/Share.gwproj");
        QVERIFY(!w.openPackedProject(dir + "/missing.gwpz"));
    }
};

QTEST_MAIN(TestGuiDecViews)
#include "test_gui_dec_views.moc"
