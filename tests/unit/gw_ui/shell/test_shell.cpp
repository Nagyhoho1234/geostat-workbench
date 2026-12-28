// UI tests for the Workbench shell (QtTest, offscreen, label "ui").
#include "gw/ui/shell/geoeas_import.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"

#include <QAction>
#include <QPointer>
#include <QTabWidget>
#include <QDir>
#include <QSettings>
#include <QSignalSpy>
#include <QTreeView>
#include <QtTest>

using namespace gw;
using namespace gw::ui;

namespace {

QString clusterPath() { return QStringLiteral(GW_REPO_ROOT "/third_party/gslib/data/cluster.dat"); }
QString workDir(const QString& sub) {
    const QString d = QStringLiteral(GW_TEST_WORK_DIR "/shell/") + sub;
    QDir(d).removeRecursively();
    QDir().mkpath(d);
    return d;
}

Dataset tinyDataset() {
    Dataset d;
    d.name = "tiny";
    d.columns = {{"X", {0, 1, 2}}, {"Y", {0, 0, 1}}, {"V", {1, 2, 3}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

}  // namespace

class TestShell : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
        QCoreApplication::setApplicationName(QStringLiteral("ShellTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, workDir(QStringLiteral("settings")));
    }

    void eventsAreBatchedPerCommand() {
        Session s;
        QSignalSpy changed(s.events(), &ProjectEvents::changed);
        QSignalSpy added(s.events(), &ProjectEvents::objectAdded);
        const ObjectId a = ObjectId::generate(), b = ObjectId::generate();
        std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
        cmds.push_back(add_object(s.project(), a, ObjectValue{tinyDataset()}, "a"));
        cmds.push_back(add_object(s.project(), b, ObjectValue{tinyDataset()}, "b"));
        QVERIFY(s.executeMacro(QStringLiteral("Add two"), std::move(cmds)));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.first().first().value<QList<ChangeEvent>>().size(), 2);
        QCOMPARE(added.count(), 2);
        QCOMPARE(s.undoText(), QStringLiteral("Add two"));
    }

    void stalenessSignal() {
        Session s;
        auto ds = s.addObject(ObjectValue{tinyDataset()}, QStringLiteral("d"));
        QVERIFY(ds);
        auto ev = s.addObject(ObjectValue{ExperimentalVariogram{}}, QStringLiteral("e"), {s.dependencyOn(*ds)});
        QVERIFY(ev);
        QSignalSpy stale(s.events(), &ProjectEvents::stalenessChanged);
        Dataset edited = tinyDataset();
        edited.columns[2].values[0] = 10;
        QVERIFY(s.execute(replace_object(s.project(), *ds, ObjectValue{edited})));
        QCOMPARE(stale.count(), 1);
        QCOMPARE(stale.first().at(0).value<ObjectId>(), *ev);
        QCOMPARE(stale.first().at(1).toBool(), true);
        QSignalSpy undoState(&s, &Session::undoStateChanged);
        QVERIFY(s.undo());
        QVERIFY(undoState.count() >= 1);
        QCOMPARE(stale.count(), 2);
        QCOMPARE(stale.last().at(1).toBool(), false);
        QVERIFY(s.canRedo());
    }

    void treeShowsStaleMarkersAndRenames() {
        Session s;
        ProjectTreeWidget tree(&s);
        auto ds = s.addObject(ObjectValue{tinyDataset()}, QStringLiteral("data"));
        auto ev = s.addObject(ObjectValue{ExperimentalVariogram{}}, QStringLiteral("vario"), {s.dependencyOn(*ds)});
        QVERIFY(ds && ev);
        ProjectTreeModel* m = tree.model();
        QCOMPARE(m->rowCount(), 2);   // Datasets, Experimental variograms
        QModelIndex ei = m->indexOf(*ev);
        QVERIFY(ei.isValid());
        QCOMPARE(m->data(ei, ProjectTreeModel::StaleRole).toBool(), false);

        Dataset edited = tinyDataset();
        edited.columns[2].values[1] = 7;
        QVERIFY(s.execute(replace_object(s.project(), *ds, ObjectValue{edited})));
        ei = m->indexOf(*ev);
        QCOMPARE(m->data(ei, ProjectTreeModel::StaleRole).toBool(), true);
        QVERIFY(m->data(ei, Qt::DisplayRole).toString().contains(QStringLiteral("stale")));
        QVERIFY(m->data(ei, Qt::ToolTipRole).toString().contains(QStringLiteral("data")));
        QVERIFY(!m->data(ei, Qt::DecorationRole).isNull());

        // Rename through the model = undoable command; the object stays fresh/stale as before.
        QVERIFY(m->setData(m->indexOf(*ds), QStringLiteral("renamed"), Qt::EditRole));
        QCOMPARE(QString::fromStdString(s.project().name_of(*ds)), QStringLiteral("renamed"));
        QVERIFY(s.undo());
        QCOMPARE(QString::fromStdString(s.project().name_of(*ds)), QStringLiteral("data"));

        // Set active -> bold; delete -> gone, undo -> back.
        QVERIFY(tree.setActiveObject(*ds));
        QCOMPARE(m->data(m->indexOf(*ds), ProjectTreeModel::ActiveRole).toBool(), true);
        QVERIFY(tree.deleteObject(*ev));
        QVERIFY(!m->indexOf(*ev).isValid());
        QVERIFY(s.undo());
        QVERIFY(m->indexOf(*ev).isValid());
    }

    void detectColumns() {
        auto d = detectCoordinateColumns({QStringLiteral("Xlocation"), QStringLiteral("Ylocation"),
                                          QStringLiteral("Primary"), QStringLiteral("Secondary")});
        QCOMPARE(d.x, 0);
        QCOMPARE(d.y, 1);
        QCOMPARE(d.z, -1);
        d = detectCoordinateColumns({QStringLiteral("Au"), QStringLiteral("Easting"), QStringLiteral("Northing"),
                                     QStringLiteral("Elevation")});
        QCOMPARE(d.x, 1);
        QCOMPARE(d.y, 2);
        QCOMPARE(d.z, 3);
        // D-14: the GeoEAS dialog uses the CSV detector ("x(m)" style names, a lone Z kept as variable).
        d = detectCoordinateColumns({QStringLiteral("x(m)"), QStringLiteral("y(m)"), QStringLiteral("Au")});
        QCOMPARE(d.x, 0);
        QCOMPARE(d.y, 1);
        d = detectCoordinateColumns({QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("elevation")});
        QCOMPARE(d.z, -1);
    }

    void importGeoEasWithUndoRedo() {
        MainWindow w;
        w.setInteractive(false);
        auto id = w.importGeoEas(clusterPath());
        QVERIFY2(id.has_value(), qPrintable(w.session()->lastError()));
        const Project& p = w.session()->project();
        const Dataset* ds = p.get(Ref<Dataset>{*id});
        QVERIFY(ds);
        QCOMPARE(ds->row_count(), std::size_t{140});
        QVERIFY(ds->column("Primary"));
        QVERIFY(p.active().dataset && p.active().dataset->id == *id);
        QVERIFY(w.projectTree()->model()->indexOf(*id).isValid());
        QVERIFY(w.undoAction()->isEnabled());
        QVERIFY(w.isWindowModified());

        w.undoAction()->trigger();
        QVERIFY(!p.contains(*id));
        QVERIFY(!w.projectTree()->model()->indexOf(*id).isValid());
        QVERIFY(w.redoAction()->isEnabled());
        w.redoAction()->trigger();
        QVERIFY(p.contains(*id));
        QVERIFY(w.projectTree()->model()->indexOf(*id).isValid());
    }

    void saveOpenAndRecentList() {
        AppSettings::clearRecentProjects();
        const QString dir = workDir(QStringLiteral("save")) + QStringLiteral("/one.gwproj");
        ObjectId id;
        {
            MainWindow w;
            w.setInteractive(false);
            auto imported = w.importGeoEas(clusterPath());
            QVERIFY(imported);
            id = *imported;
            QVERIFY2(w.saveProjectAs(dir), qPrintable(w.session()->lastError()));
            QVERIFY(!w.session()->isDirty());
            QVERIFY(!w.isWindowModified());
        }
        QCOMPARE(AppSettings::recentProjects().value(0), QDir::toNativeSeparators(dir));
        MainWindow w;
        w.setInteractive(false);
        QSignalSpy replaced(w.session(), &Session::projectReplaced);
        QVERIFY2(w.openProject(dir), qPrintable(w.session()->lastError()));
        QCOMPARE(replaced.count(), 1);
        QVERIFY(w.session()->project().contains(id));
        QVERIFY(w.projectTree()->model()->indexOf(id).isValid());
        QVERIFY(!w.session()->canUndo());
        QVERIFY(w.newProject());
        QVERIFY(!w.session()->project().contains(id));
        QCOMPARE(w.projectTree()->model()->rowCount(), 0);
        QVERIFY(!w.openProject(workDir(QStringLiteral("missing")) + QStringLiteral("/nothing.gwproj")));
        QVERIFY(!w.session()->lastError().isEmpty());
    }

    // N-25: closing a chart tab destroys the view at once (it holds Project&),
    // so a project replaced before the next event loop pass cannot reach it.
    void closingChartTabDeletesViewNow() {
        MainWindow w;
        w.setInteractive(false);
        Grid g;
        g.def.nx = 4;
        g.def.ny = 3;
        g.band_names = {"estimate"};
        g.bands = {std::vector<double>(12, 1.0)};
        auto gid = w.session()->addObject(ObjectValue{g}, QStringLiteral("grid"));
        QVERIFY(gid);
        QPointer<QWidget> view = w.openChartView(*gid);
        if (!view) QSKIP("no chart view for grids in this build");
        const int index = w.pages()->indexOf(view);
        QVERIFY(index >= 0);
        emit w.pages()->tabCloseRequested(index);
        QVERIFY(view.isNull());
        QVERIFY(w.chartViews().isEmpty());
        w.session()->newProject();
    }

    void settingsRoundTrip() {
        AppSettings::setDefaultEngine(QStringLiteral("gs.polar_grid"));
        QCOMPARE(AppSettings::defaultEngine(), QStringLiteral("gs.polar_grid"));
        AppSettings::setDefaultEngine(QStringLiteral("vw.directional"));
        for (int i = 0; i < 12; ++i) AppSettings::addRecentProject(QStringLiteral("C:/p%1.gwproj").arg(i));
        QCOMPARE(AppSettings::recentProjects().size(), AppSettings::kMaxRecent);
        QCOMPARE(AppSettings::recentProjects().first(), QDir::toNativeSeparators(QStringLiteral("C:/p11.gwproj")));
    }
};

QTEST_MAIN(TestShell)
#include "test_shell.moc"
