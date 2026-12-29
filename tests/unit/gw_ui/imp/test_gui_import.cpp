// Leftovers round (import), GUI (QtTest, offscreen; label ui):
//   vectorImport     Data > Import vector points…: DataTools::importVector → active
//                    Dataset (E-G-10, E-D-3); polygons refused
//   gridImport       Data > Import grid…: DataTools::importGrid → Grid (+ GridDef),
//                    band note shown in the properties panel (review D-10)
//   runProperties    the properties panel shows the RunRecord parameters and notes
//                    for the run and for its output grid, and the std-dev
//                    convention on the variance band (review M3)
//   crsProperties    D47: CRS of a vector import, Set CRS… (DataTools::setCrs) on a
//                    dataset and a grid, refusals, the CRS row of the properties
//                    panel (own and inherited), and a GeoTIFF export/import round trip
#include "data/data_tools.hpp"

#include "gw/app/native_ops.hpp"
#include "gw/app/services.hpp"
#include "gw/app/vector_import.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/model/crs.hpp"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QRegularExpression>
#include <QTextBrowser>
#include <QtTest>

#include <cmath>

using namespace gw;
using namespace gw::ui;

namespace {

QString workDir(const QString& sub) {
    const QString d = QStringLiteral(GW_TEST_WORK_DIR "/imp/") + sub;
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

QString propertiesText(MainWindow& w) {
    auto* view = w.findChild<QTextBrowser*>(QStringLiteral("propertiesView"));
    return view ? view->toPlainText() : QString();
}

bool hasAction(data::DataTools* tools, const char* name) {
    for (QAction* a : tools->menu()->actions())
        if (a->objectName() == QLatin1String(name)) return true;
    return false;
}

}  // namespace

class TestGuiImport : public QObject {
    Q_OBJECT
private slots:
    void vectorImport() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = data::DataTools::install(&w);
        QVERIFY(hasAction(tools, "importVectorAction"));
        if (!app::vector_import_available()) QSKIP("no GDAL in this build");
        const QString dir = workDir(QStringLiteral("vector"));
        const QString path = writeFile(dir + "/wells.geojson", R"({"type":"FeatureCollection","features":[
{"type":"Feature","properties":{"id":"W1","au":1.5},"geometry":{"type":"Point","coordinates":[100.5,200.0]}},
{"type":"Feature","properties":{"id":"W2","au":2.5},"geometry":{"type":"Point","coordinates":[110.0,210.0]}}
]})");
        const auto id = tools->importVector(path);
        QVERIFY2(id, qPrintable(tools->lastError()));
        const Project& p = w.session()->project();
        const Dataset* ds = p.get(Ref<Dataset>{*id});
        QVERIFY(ds);
        QCOMPARE(ds->name, std::string("wells"));
        QCOMPARE(ds->row_count(), std::size_t{2});
        QVERIFY(!ds->is3d());
        QCOMPARE(ds->roles.at(ColumnRole::Variable), std::vector<std::size_t>{2});
        QVERIFY(p.active().dataset);
        QCOMPARE(p.active().dataset->id, *id);
        QVERIFY(w.session()->undo());   // one undoable add
        QVERIFY(!p.contains(*id));

        const QString poly = writeFile(dir + "/zones.geojson", R"({"type":"FeatureCollection","features":[
{"type":"Feature","properties":{"k":1},"geometry":{"type":"Polygon","coordinates":[[[0,0],[1,0],[1,1],[0,0]]]}}
]})");
        QVERIFY(!tools->importVector(poly));
        QVERIFY(tools->lastError().contains(QStringLiteral("no point features")));
    }

    void gridImport() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = data::DataTools::install(&w);
        QVERIFY(hasAction(tools, "importGridAction"));
        const QString dir = workDir(QStringLiteral("grid"));
        const QString path = writeFile(dir + "/dem.grd", "DSAA\n3 2\n10 14\n20 23\n1 6\n1 2 3\n4 1.70141e38 6\n");
        const auto id = tools->importGrid(path, std::nullopt, true);
        QVERIFY2(id, qPrintable(tools->lastError()));
        const Project& p = w.session()->project();
        const Grid* g = p.get(Ref<Grid>{*id});
        QVERIFY(g);
        QCOMPARE(g->def.nx, std::int64_t{3});
        QCOMPARE(g->def.ny, std::int64_t{2});
        QVERIFY(std::isnan(g->bands[0][4]));
        QCOMPARE(p.list(ObjectKind::GridDef).size(), std::size_t{1});
        w.showObject(*id);
        const QString props = propertiesText(w);
        QVERIFY2(props.contains(QStringLiteral("3 x 2 x 1")), qPrintable(props));
        QVERIFY2(props.contains(QStringLiteral("imported from dem.grd")), qPrintable(props));

        // GeoEAS needs a grid definition.
        const QString dat = writeFile(dir + "/est.dat", "est\n1\nestimate\n1\n2\n3\n4\n5\n6\n");
        QVERIFY(!tools->importGrid(dat));
        QVERIFY(tools->lastError().contains(QStringLiteral("grid definition")));
        const auto gid = tools->importGrid(dat, p.list(ObjectKind::GridDef).front());
        QVERIFY2(gid, qPrintable(tools->lastError()));
        QCOMPARE(p.get(Ref<Grid>{*gid})->bands[0][5], 6.0);
    }

    void crsProperties() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = data::DataTools::install(&w);
        Session* s = w.session();
        const Project& p = s->project();
        Dataset ds;
        ds.name = "pts";
        ds.columns = {Column{"X", {1, 2, 3}}, Column{"Y", {1, 2, 3}}, Column{"V", {1, 2, 3}}};
        ds.roles[ColumnRole::X] = {0};
        ds.roles[ColumnRole::Y] = {1};
        const auto did = s->addObject(ObjectValue{ds}, QStringLiteral("pts"));
        QVERIFY(did);
        w.showObject(*did);
        QVERIFY2(propertiesText(w).contains(QRegularExpression(QStringLiteral("CRS\\s+none"))),
                 qPrintable(propertiesText(w)));
        QVERIFY2(tools->setCrs(*did, QStringLiteral("EPSG:23700")), qPrintable(tools->lastError()));
        QCOMPARE(p.get(Ref<Dataset>{*did})->crs.epsg, std::optional<int>{23700});
        QVERIFY(s->canUndo());
        w.showObject(*did);
        QVERIFY2(propertiesText(w).contains(QStringLiteral("EPSG:23700")), qPrintable(propertiesText(w)));

        // A grid made from the dataset inherits the CRS; the panel says it is its own value.
        Grid g;
        g.def.nx = g.def.ny = 2;
        g.def.xsiz = g.def.ysiz = 1.0;
        g.band_names = {"v"};
        g.bands = {std::vector<double>{1, 2, 3, 4}};
        const auto gid = s->addObject(ObjectValue{g}, QStringLiteral("est"), {s->dependencyOn(*did)});
        QVERIFY(gid);
        QCOMPARE(p.get(Ref<Grid>{*gid})->crs.epsg, std::optional<int>{23700});
        // A variogram model has no CRS field: no CRS row.
        const auto mid = s->addObject(ObjectValue{VariogramModel{}}, QStringLiteral("m"), {s->dependencyOn(*gid)});
        QVERIFY(mid);
        w.showObject(*mid);
        QVERIFY(!propertiesText(w).contains(QStringLiteral("CRS")));

        // Refusals: bad text, an object without a CRS field.
        QVERIFY(!tools->setCrs(*did, QStringLiteral("no such crs")));
        QVERIFY(tools->lastError().contains(QStringLiteral("not a coordinate reference system")));
        QVERIFY(!tools->setCrs(*mid, QStringLiteral("EPSG:4326")));
        QCOMPARE(p.get(Ref<Dataset>{*did})->crs.epsg, std::optional<int>{23700});
        // Clearing.
        QVERIFY(tools->setCrs(*gid, QString()));
        QVERIFY(p.get(Ref<Grid>{*gid})->crs.empty());
        QVERIFY(tools->setCrs(*gid, QStringLiteral("EPSG:32634")));

        // GeoTIFF export carries the CRS; import reads it back.
        if (app::vector_import_available()) {
            const QString dir = workDir(QStringLiteral("crs"));
            QVERIFY2(tools->exportGrid(*gid, dir + "/est.tif"), qPrintable(tools->lastError()));
            const auto back = tools->importGrid(dir + "/est.tif");
            QVERIFY2(back, qPrintable(tools->lastError()));
            QCOMPARE(p.get(Ref<Grid>{*back})->crs.epsg, std::optional<int>{32634});
            w.showObject(*back);
            QVERIFY2(propertiesText(w).contains(QStringLiteral("EPSG:32634")), qPrintable(propertiesText(w)));

            // A GeoJSON point file is WGS 84 (RFC 7946): the dataset stores it.
            const QString path = writeFile(dir + "/pt.geojson", R"({"type":"FeatureCollection","features":[
{"type":"Feature","properties":{"au":1.5},"geometry":{"type":"Point","coordinates":[19.0,47.5]}}]})");
            const auto vid = tools->importVector(path);
            QVERIFY2(vid, qPrintable(tools->lastError()));
            QVERIFY(!p.get(Ref<Dataset>{*vid})->crs.empty());
        }
    }

    void runProperties() {
        MainWindow w;
        w.setInteractive(false);
        Session* s = w.session();
        Dataset d;
        d.name = "pts";
        Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
        for (int i = 0; i < 30; ++i) {
            x.values.push_back((i * 37 % 41) * 1.0);
            y.values.push_back((i * 17 % 43) * 1.0);
            v.values.push_back(1.0 + std::sin(0.3 * i));
        }
        d.columns = {x, y, v};
        d.roles[ColumnRole::X] = {0};
        d.roles[ColumnRole::Y] = {1};
        d.roles[ColumnRole::Variable] = {2};
        VariogramModel m;
        m.nugget_error = 0.2;
        Structure st;
        st.type = StructureType::Spherical;
        st.sill = 1.0;
        st.length = 20.0;
        m.structures = {st};
        GridDef g;
        g.nx = g.ny = 4;
        g.xsiz = g.ysiz = 10.0;
        const auto ds = s->addObject(ObjectValue{d}, QStringLiteral("pts"));
        const auto mid = s->addObject(ObjectValue{m}, QStringLiteral("m"));
        const auto gid = s->addObject(ObjectValue{g}, QStringLiteral("g"));
        QVERIFY(ds && mid && gid);
        engines::ServiceRegistry reg;
        app::register_all_services(reg);
        app::KrigeJob job;
        job.dataset = *ds;
        job.model = *mid;
        job.grid = *gid;
        job.variable = "v";
        job.params.search.max_data = 12;
        app::fill_search_from_model(job.params.search, m);
        JobContext ctx;
        app::Executor exec = [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
            if (s->execute(std::move(c))) return {};
            return make_error(ErrorCode::InvalidArgument, s->lastError().toStdString());
        };
        Project& p = s->project();
        const auto run = app::commit_native(p, job.service, app::prepare_krige(p, reg, job, ctx), exec);
        QVERIFY(run.ok);
        QVERIFY(run.run);

        w.showObject(run.outputs.front());
        QString props = propertiesText(w);
        QVERIFY2(props.contains(QStringLiteral("Parameters")), qPrintable(props));
        QVERIFY2(props.contains(QStringLiteral("variance_includes_error_nugget")), qPrintable(props));
        QVERIFY2(props.contains(QStringLiteral("std-dev convention: Surfer")), qPrintable(props));
        // The band note on the variance band.
        QVERIFY2(props.contains(QStringLiteral("variance: std-dev convention")), qPrintable(props));

        w.showObject(*run.run);
        props = propertiesText(w);
        QVERIFY2(props.contains(QStringLiteral("Run")), qPrintable(props));
        QVERIFY2(props.contains(QString::fromStdString(job.service)), qPrintable(props));
        QVERIFY2(props.contains(QStringLiteral("Notes")), qPrintable(props));

        // A parameter with bytes that are not UTF-8 (a GSLIB path in the ANSI code
        // page) is shown with replacement characters; json::dump() would throw.
        RunRecord bad;
        bad.operation = "gslib.kt3d";
        bad.parameters["paths"] = nlohmann::json::array({std::string("C:\\data\\M\xfcller.dat")});
        const ObjectId bid = s->project().begin_run(bad);
        w.showObject(bid);
        QVERIFY(propertiesText(w).contains(QStringLiteral("paths")));
    }
};

QTEST_MAIN(TestGuiImport)
#include "test_gui_import.moc"
