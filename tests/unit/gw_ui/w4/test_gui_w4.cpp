// Wave 4 GUI gaps (QtTest, offscreen; label ui).
#include "data/data_dialogs.hpp"
#include "data/data_tools.hpp"
#include "krige/krige_dialog.hpp"
#include "krige/krige_runner.hpp"
#include "sim/simulate_dialog.hpp"

#include "gw/app/grid_builder.hpp"
#include "gw/app/rerun.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QtTest>

#include <cmath>

using namespace gw;
using namespace gw::ui;

namespace {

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
        const double s = i % 2 == 0 ? 20.0 : 6.0;
        x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * s);
        y.values.push_back(hash01(static_cast<std::uint64_t>(i + 1000)) * s);
        v.values.push_back((i % 2 == 0 ? 1.0 : 2.5) + hash01(static_cast<std::uint64_t>(i + 7)));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

VariogramModel sph(double sill, double range, double nugget_error = 0.0) {
    VariogramModel m;
    m.nugget_error = nugget_error;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures = {s};
    return m;
}

QString workDir(const QString& sub) {
    const QString d = QStringLiteral(GW_TEST_WORK_DIR "/w4/") + sub;
    QDir(d).removeRecursively();
    QDir().mkpath(d);
    return d;
}

}  // namespace

class TestGuiW4 : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
        QCoreApplication::setApplicationName(QStringLiteral("GuiW4Test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, workDir(QStringLiteral("settings")));
        qputenv("GW_GSLIB_TOOLBOX_CONFIG", (workDir(QStringLiteral("config")) + "/gslib-toolbox.json").toUtf8());
    }

    // Gap 1: grid definitions from the dataset extent, created and edited by command.
    void gridDefinition() {
        Session s;
        auto did = s.addObject(ObjectValue{points(40)}, QStringLiteral("pts"));
        QVERIFY(did);
        data::GridDefDialog dlg(&s);
        QVERIFY(dlg.setDataset(*did));
        dlg.setCellSize(2.0, 2.5, 1.0);
        dlg.setMargin(1.0);
        QVERIFY2(dlg.computeFromDataset(), qPrintable(dlg.statusText()));
        auto ext = app::dataset_extent(points(40));
        app::GridSpec spec;
        spec.cell_size = {2.0, 2.5, 1.0};
        spec.margin = 1.0;
        const auto expect = app::grid_from_extent(*ext, spec);
        QVERIFY(expect);
        QCOMPARE(*dlg.gridDef(), *expect);   // exact values (no spin-box rounding)
        dlg.setName(QStringLiteral("g"));
        const auto id = dlg.accept_grid();
        QVERIFY2(id, qPrintable(dlg.statusText()));
        QCOMPARE(*s.project().get(Ref<GridDef>{*id}), *expect);
        QVERIFY(s.project().active().grid);
        QCOMPARE(s.project().active().grid->id, *id);
        QVERIFY(s.project().dependencies_of(*id).empty());

        // Counts, 3D.
        dlg.setByCounts(true);
        dlg.setThreeD(true);
        dlg.setCounts(10, 8, 3);
        QVERIFY(dlg.computeFromDataset());
        QCOMPARE(dlg.gridDef()->nz, std::int64_t{3});   // counts honoured on a zero Z width (unit cells)
        QCOMPARE(dlg.gridDef()->nx, std::int64_t{10});

        // Edit mode replaces the same object; one undo restores it.
        QVERIFY(dlg.editGrid(*id));
        GridDef g = *expect;
        g.nx = 3;
        dlg.setGridDef(g);
        QCOMPARE(dlg.accept_grid(), std::optional<ObjectId>(*id));
        QCOMPARE(s.project().get(Ref<GridDef>{*id})->nx, std::int64_t{3});
        QVERIFY(s.undo());
        QCOMPARE(*s.project().get(Ref<GridDef>{*id}), *expect);
        // Invalid values are refused.
        auto* siz = dlg.findChild<QLineEdit*>(QStringLiteral("sizXEdit"));
        QVERIFY(siz);
        siz->setText(QStringLiteral("abc"));
        QVERIFY(!dlg.accept_grid());
    }

    // Gaps 3 and 9: std-dev convention in the Krige dialog; cross-validation.
    void krigeConvention() {
        Session s;
        auto did = s.addObject(ObjectValue{points(40)}, QStringLiteral("pts"));
        auto mid = s.addObject(ObjectValue{sph(1.0, 10.0, 0.3)}, QStringLiteral("m"));
        GridDef g;
        g.nx = g.ny = 5;
        g.xmn = g.ymn = 2.0;
        g.xsiz = g.ysiz = 4.0;
        auto gid = s.addObject(ObjectValue{g}, QStringLiteral("g"));
        QVERIFY(did && mid && gid);
        krige::KrigeDialog dlg(&s, nullptr);
        QVERIFY(dlg.setDataset(*did));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.setModel(*mid));
        QVERIFY(dlg.setGrid(*gid));
        QVERIFY(dlg.setEngine(krige::KrigeEngine::Native3D));
        QVERIFY(dlg.varianceIncludesErrorNugget());   // Surfer by default
        QVERIFY(dlg.request()->params.variance_includes_error_nugget);
        dlg.setVarianceIncludesErrorNugget(false);
        QVERIFY(!dlg.request()->params.variance_includes_error_nugget);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(60000));
        const RunRecord* rec = s.project().get(Ref<RunRecord>{*dlg.lastRun()});
        QVERIFY(rec && rec->state == RunRecord::State::Succeeded);
        QVERIFY(!rec->notes.empty());
        QVERIFY2(rec->notes.front().find("noise-free") != std::string::npos, rec->notes.front().c_str());
        QCOMPARE(rec->parameters["variance_includes_error_nugget"].get<bool>(), false);
        const auto noise_free = dlg.lastOutput();
        dlg.setVarianceIncludesErrorNugget(true);
        QVERIFY(dlg.run());
        QVERIFY(dlg.waitForFinished(60000));
        const RunRecord* rec2 = s.project().get(Ref<RunRecord>{*dlg.lastRun()});
        QVERIFY(rec2->notes.front().find("Surfer") != std::string::npos);
        const auto* a = s.project().get(Ref<Grid>{*noise_free})->band("variance");
        const auto* b = s.project().get(Ref<Grid>{*dlg.lastOutput()})->band("variance");
        QVERIFY(a && b);
        QVERIFY(std::abs((*b)[0] - (*a)[0] - 0.3) < 1e-9);

        QVERIFY2(dlg.crossValidate(), qPrintable(dlg.statusText()));
        QVERIFY(s.project().get(Ref<CrossValidation>{*dlg.lastOutput()}));
        QCOMPARE(s.project().get(Ref<CrossValidation>{*dlg.lastOutput()})->rows.size(), std::size_t{40});
    }

    // Block rule (findings V-F8): gs.kriging2d block kriging only; recorded and noted.
    void krigeBlockRule() {
        using R = engines::KrigeParams::BlockRule;
        Session s;
        auto did = s.addObject(ObjectValue{points(40)}, QStringLiteral("pts"));
        auto mid = s.addObject(ObjectValue{sph(1.0, 10.0, 0.0)}, QStringLiteral("m"));
        GridDef g;
        g.nx = g.ny = 5;
        g.xmn = g.ymn = 2.0;
        g.xsiz = g.ysiz = 4.0;
        auto gid = s.addObject(ObjectValue{g}, QStringLiteral("g"));
        QVERIFY(did && mid && gid);
        krige::KrigeDialog dlg(&s, nullptr);
        QVERIFY(dlg.setDataset(*did));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.setModel(*mid));
        QVERIFY(dlg.setGrid(*gid));
        auto* box = dlg.findChild<QComboBox*>(QStringLiteral("blockRuleBox"));
        QVERIFY(box);
        QCOMPARE(dlg.blockRule(), R::GaussLegendre);   // default
        QVERIFY(dlg.setEngine(krige::KrigeEngine::Native3D));
        dlg.setBlockDiscretization(3, 3, 1);
        QVERIFY(!box->isEnabled());                     // native.krige3d: kt3d discretisation
        QVERIFY(box->toolTip().contains(QStringLiteral("native.krige3d")));
        QVERIFY(dlg.setEngine(krige::KrigeEngine::Gs2D));
        QVERIFY(box->isEnabled());
        dlg.setBlockDiscretization(1, 1, 1);
        QVERIFY(!box->isEnabled());                     // point kriging
        dlg.setBlockDiscretization(3, 3, 1);
        QVERIFY(box->isEnabled());
        dlg.setBlockRule(R::Surfer);
        QCOMPARE(box->currentText(), QStringLiteral("Surfer-compatible"));
        QCOMPARE(dlg.request()->params.block_rule, R::Surfer);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(60000));
        const RunRecord* rec = s.project().get(Ref<RunRecord>{*dlg.lastRun()});
        QVERIFY(rec && rec->state == RunRecord::State::Succeeded);
        QCOMPARE(rec->parameters["block_rule"].get<std::string>(), std::string("surfer"));
        bool noted = false;
        for (const auto& n : rec->notes) noted = noted || n.rfind("block rule: Surfer-compatible", 0) == 0;
        QVERIFY(noted);
        // Re-run reads the recorded rule back.
        const auto job = app::krige_job_from_run(*rec);
        QVERIFY(job.has_value());
        QCOMPARE(job->params.block_rule, R::Surfer);
        QCOMPARE(job->service, std::string(engines::ids::kGsKriging));
        // The rule is gs.kriging2d's: native.krige3d records the default.
        QVERIFY(dlg.setEngine(krige::KrigeEngine::Native3D));
        QCOMPARE(dlg.request()->params.block_rule, R::GaussLegendre);
    }

    // Gap 4: native declustering, normal score and back-transform dialogs.
    void declusNscoreBacktr() {
        Session s;
        auto did = s.addObject(ObjectValue{points(50)}, QStringLiteral("pts"));
        QVERIFY(did);
        data::DeclusDialog dd(&s);
        QVERIFY(dd.setDataset(*did));
        QVERIFY(dd.setVariable(QStringLiteral("v")));
        dd.setCellSearch(10, 1.0, 10.0, 4);
        dd.setWeightSetName(QStringLiteral("cells"));
        QVERIFY2(dd.run(), qPrintable(dd.statusText()));
        QVERIFY(dd.lastResult());
        const Dataset* ds = s.project().get(Ref<Dataset>{*did});
        QVERIFY(ds->weight_set("cells"));
        QCOMPARE(s.project().active().weight_set, std::optional<std::string>("cells"));
        QCOMPARE(s.project().get(Ref<RunRecord>{*dd.lastRun()})->operation, std::string("vw.declus.cell"));
        QVERIFY(s.canUndo());

        data::NscoreDialog nd(&s);
        QVERIFY(nd.setDataset(*did));
        QVERIFY(nd.setVariable(QStringLiteral("v")));
        QVERIFY(nd.setWeightSet(QStringLiteral("cells")));   // the declustered weights
        nd.setTails(1, 1.0, 4, 1.5);
        QVERIFY2(nd.run(), qPrintable(nd.statusText()));
        QVERIFY(nd.lastTable());
        const TransformTable* t = s.project().get(Ref<TransformTable>{*nd.lastTable()});
        QCOMPARE(t->weight_set, std::optional<std::string>("cells"));
        QCOMPARE(t->upper.option, 4);
        QCOMPARE(s.project().active().transform->id, *nd.lastTable());
        ds = s.project().get(Ref<Dataset>{*did});
        QVERIFY(ds->column("v_ns"));

        // Back-transform a grid of scores 0 (the median) → a value inside the data range.
        Grid g;
        g.def.nx = 3;
        g.band_names = {"estimate"};
        g.bands = {{0.0, -1.0, 1.0}};
        auto gid = s.addObject(ObjectValue{g}, QStringLiteral("scores"));
        data::BackTransformDialog bd(&s);
        QVERIFY(bd.setTable(*nd.lastTable()));
        QVERIFY(bd.setGrid(*gid));
        QVERIFY(bd.setBand(QStringLiteral("estimate")));
        QVERIFY2(bd.run(), qPrintable(bd.statusText()));
        const Grid* out = s.project().get(Ref<Grid>{*bd.lastOutput()});
        QVERIFY(out);
        const auto& z = out->bands.front();
        QVERIFY(z[1] < z[0] && z[0] < z[2]);
        QVERIFY(z[0] > 1.0 && z[0] < 3.5);
    }

    // N-77: typed limits accept a decimal comma; text that does not parse is
    // reported instead of silently using the data limit.
    void nscoreLimitParsing() {
        QCOMPARE(parseUserNumber(QStringLiteral(" 0,5 ")), std::optional<double>(0.5));
        QCOMPARE(parseUserNumber(QStringLiteral("1e-3")), std::optional<double>(1e-3));
        QVERIFY(!parseUserNumber(QStringLiteral("1,000.5")));
        QVERIFY(!parseUserNumber(QStringLiteral("10a")));
        QVERIFY(!parseUserNumber(QStringLiteral("inf")));
        Session s;
        auto did = s.addObject(ObjectValue{points(50)}, QStringLiteral("pts"));
        QVERIFY(did);
        data::NscoreDialog nd(&s);
        QVERIFY(nd.setDataset(*did));
        QVERIFY(nd.setVariable(QStringLiteral("v")));
        auto* zmin = nd.findChild<QLineEdit*>(QStringLiteral("zminEdit"));
        QVERIFY(zmin);
        zmin->setText(QStringLiteral("0,5"));
        QCOMPARE(nd.params().zmin, std::optional<double>(0.5));
        zmin->setText(QStringLiteral("10a"));
        QVERIFY(!nd.run());
        QVERIFY(nd.statusText().contains(QStringLiteral("not a number")));
        QVERIFY(!nd.lastTable());
    }

    // Gap 5: indicator model set editor → native SISIM from the GUI.
    void indicatorModelsAndSisim() {
        Session s;
        auto did = s.addObject(ObjectValue{points(60)}, QStringLiteral("pts"));
        auto mid = s.addObject(ObjectValue{sph(1.0, 8.0)}, QStringLiteral("m"));
        GridDef g;
        g.nx = g.ny = 10;
        g.xmn = g.ymn = 1.0;
        g.xsiz = g.ysiz = 2.0;
        auto gid = s.addObject(ObjectValue{g}, QStringLiteral("g"));
        QVERIFY(did && mid && gid);
        data::IndicatorModelsDialog dlg(&s);
        QVERIFY(dlg.setDataset(*did));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.fillQuantiles(3));
        QCOMPARE(dlg.rowCount(), 3);
        QVERIFY(dlg.setModelForAll(*mid));
        dlg.setScaleSills(true);
        auto set = dlg.buildSet();
        QVERIFY(set);
        QCOMPARE(set->models.size(), std::size_t{3});
        QVERIFY(set->cutoffs[0] < set->cutoffs[1] && set->cutoffs[1] < set->cutoffs[2]);
        for (const auto& m : set->models) QVERIFY(m.total_sill() > 0.1 && m.total_sill() <= 0.25 + 1e-12);
        dlg.setMedianIk(true);
        QCOMPARE(dlg.buildSet()->models.size(), std::size_t{1});
        dlg.setMedianIk(false);
        const auto iid = dlg.accept_set();
        QVERIFY2(iid, qPrintable(dlg.statusText()));
        QCOMPARE(s.project().active().indicator_models->id, *iid);
        QVERIFY(!s.project().dependencies_of(*iid).empty());
        // Review UI M7: opening the set for editing and pressing OK keeps every
        // per-cutoff model; picking a model for one row replaces only that row.
        {
            const IndicatorModelSet before = *s.project().get(Ref<IndicatorModelSet>{*iid});
            VariogramModel other = *s.project().get(Ref<VariogramModel>{*mid});
            for (auto& st : other.structures) st.length *= 3.0;
            auto oid = s.addObject(ObjectValue{other}, QStringLiteral("other"));
            QVERIFY(oid);
            data::IndicatorModelsDialog ed(&s);
            QVERIFY(ed.setModelForAll(*oid));   // the model box's choice must not leak into the rows
            QVERIFY(ed.editSet(*iid));
            QVERIFY2(ed.accept_set(), qPrintable(ed.statusText()));
            const IndicatorModelSet* after = s.project().get(Ref<IndicatorModelSet>{*iid});
            QCOMPARE(after->models.size(), before.models.size());
            for (std::size_t i = 0; i < before.models.size(); ++i) QVERIFY(after->models[i] == before.models[i]);
            QVERIFY(ed.editSet(*iid));
            ed.setScaleSills(false);
            QVERIFY(ed.setRowModel(1, *oid));
            QVERIFY(ed.accept_set());
            after = s.project().get(Ref<IndicatorModelSet>{*iid});
            QVERIFY(after->models[0] == before.models[0]);
            QVERIFY(after->models[2] == before.models[2]);
            QVERIFY(after->models[1] == other);
        }
        // Decreasing cutoffs are refused.
        dlg.setCutoffs({2.0, 1.0});
        QVERIFY(!dlg.buildSet());

        sim::SimulateDialog sd(&s, nullptr);
        QVERIFY(sd.setDataset(*did));
        QVERIFY(sd.setVariable(QStringLiteral("v")));
        QVERIFY(sd.setGrid(*gid));
        QVERIFY(sd.setEngine(sim::SimEngine::NativeSisim));
        QVERIFY(sd.setIndicatorModels(*iid));
        sd.setRealizations(2);
        QVERIFY2(sd.run(), qPrintable(sd.statusText()));
        QVERIFY(sd.waitForFinished(120000));
        const RunRecord* rec = s.project().get(Ref<RunRecord>{*sd.lastRun()});
        QVERIFY2(rec->state == RunRecord::State::Succeeded, qPrintable(sd.statusText()));
        QVERIFY(s.project().get(Ref<GridStack>{*sd.lastOutput()}));
    }

    // Gap 6: GSLIB executable folder in Settings (Toolbox config, E17).
    void gslibFolderSetting() {
        if (!AppSettings::gslibSupported()) QSKIP("no GSLIB support in this build");
        const QByteArray saved = qgetenv("GW_GSLIB_BIN_DIR");
        qunsetenv("GW_GSLIB_BIN_DIR");
        Session s;
        const QString dir = workDir(QStringLiteral("gslibbin"));
        {
            SettingsDialog dlg(s.services());
            auto* edit = dlg.findChild<QLineEdit*>(QStringLiteral("gslibFolderEdit"));
            auto* status = dlg.findChild<QLabel*>(QStringLiteral("gslibStatusLabel"));
            QVERIFY(edit && status);
            edit->setText(QDir::toNativeSeparators(dir));
            QVERIFY(status->text().contains(QStringLiteral("gslib-toolbox.json")));
            dlg.apply();
        }
        QCOMPARE(AppSettings::gslibFolder(), dir);
        QCOMPARE(AppSettings::effectiveGslibFolder(), dir);
        {
            qputenv("GW_GSLIB_BIN_DIR", "C:/somewhere/else");
            SettingsDialog dlg(s.services());
            auto* status = dlg.findChild<QLabel*>(QStringLiteral("gslibStatusLabel"));
            QVERIFY(status->text().contains(QStringLiteral("GW_GSLIB_BIN_DIR")));
            QCOMPARE(dlg.findChild<QLineEdit*>(QStringLiteral("gslibFolderEdit"))->text(), QDir::toNativeSeparators(dir));
        }
        QVERIFY(AppSettings::setGslibFolder(QString()));
        QVERIFY(AppSettings::gslibFolder().isEmpty());
        if (saved.isEmpty()) qunsetenv("GW_GSLIB_BIN_DIR");
        else qputenv("GW_GSLIB_BIN_DIR", saved);
    }

    // The Data menu on the main window.
    void dataMenu() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = data::DataTools::install(&w);
        QCOMPARE(data::DataTools::install(&w), tools);
        bool found = false;
        for (QAction* a : w.menuBar()->actions()) found = found || a->text().remove(QLatin1Char('&')) == QStringLiteral("Data");
        QVERIFY(found);
        QCOMPARE(tools->menu()->actions().size(), 13);   // 9 entries (m7: Import CSV; leftovers: vector, grid) + 4 separators
        auto did = w.session()->addObject(ObjectValue{points(20)}, QStringLiteral("pts"));
        QVERIFY(did);
        auto* gd = tools->openGridDefDialog(*did);
        QVERIFY(gd && !gd->editedGrid());
        QVERIFY(gd->computeFromDataset());
        const auto gid = gd->accept_grid();
        QVERIFY(gid);
        QCOMPARE(tools->openGridDefDialog(*gid)->editedGrid(), gid);
        QVERIFY(tools->openDeclusDialog(*did));
        QVERIFY(tools->openNscoreDialog(*did));
        QVERIFY(tools->openBackTransformDialog());
        QVERIFY(tools->openIndicatorModelsDialog());
        // Export grid (GeoEAS; every band).
        Grid g;
        g.def.nx = 3;
        g.def.ny = 2;
        g.band_names = {"estimate", "variance"};
        g.bands = {{1, 2, 3, 4, 5, std::nan("")}, {0.1, 0.2, 0.3, 0.4, 0.5, 0.6}};
        auto kid = w.session()->addObject(ObjectValue{g}, QStringLiteral("k"));
        const QString out = workDir(QStringLiteral("export")) + QStringLiteral("/k.dat");
        QVERIFY2(tools->exportGrid(*kid, out), qPrintable(tools->lastError()));
        QVERIFY(QFileInfo(out).size() > 0);
        QVERIFY(!tools->exportGrid(*kid, out + QStringLiteral(".xyz")));
        QVERIFY(tools->lastError().contains(QStringLiteral("unknown grid format")));
    }
};

QTEST_MAIN(TestGuiW4)
#include "test_gui_w4.moc"
