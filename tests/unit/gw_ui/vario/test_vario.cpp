// UI tests for the Variogram Studio (QtTest, offscreen, label "ui"):
//   * fit model -> VariogramModel object updated and its dependents stale;
//   * undo of a model edit (Edit > Undo restores object and widgets);
//   * save/load round trip through the UI path (MainWindow file actions).
#include "gw/app/rerun.hpp"
#include "gw/app/vario_ops.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/vario/experimental_tab.hpp"
#include "gw/ui/vario/model_tab.hpp"
#include "gw/ui/vario/variogram_map_tab.hpp"
#include "gw/ui/vario/variogram_studio.hpp"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QtTest>

#include "PixelMapWidget.hpp"

#include <cmath>

using namespace gw;
using namespace gw::ui;

namespace {

QString clusterPath() { return QStringLiteral(GW_REPO_ROOT "/third_party/gslib/data/cluster.dat"); }
QString workDir(const QString& sub) {
    const QString d = QStringLiteral(GW_TEST_WORK_DIR "/vario/") + sub;
    QDir(d).removeRecursively();
    QDir().mkpath(d);
    return d;
}

template <class T>
T* child(QWidget* parent, const char* name) {
    T* w = parent->findChild<T*>(QLatin1String(name));
    if (!w) qWarning("missing child %s", name);
    return w;
}

// Imports cluster.dat and computes an omnidirectional variogram of Primary
// through the Variogram tab's widgets. Returns the ExperimentalVariogram id.
std::optional<ObjectId> prepareVariogram(MainWindow& w) {
    if (!w.importGeoEas(clusterPath())) return std::nullopt;
    VariogramStudio* studio = w.variogramStudio();
    if (!studio->setVariable(QStringLiteral("Primary"))) return std::nullopt;
    ExperimentalTab* tab = studio->experimentalTab();
    child<QDoubleSpinBox>(tab, "lagSpacingSpin")->setValue(5.0);
    child<QSpinBox>(tab, "numLagsSpin")->setValue(8);
    child<QDoubleSpinBox>(tab, "toleranceSpin")->setValue(90.0);   // omnidirectional
    child<QPushButton>(tab, "computeButton")->click();   // E-WS9-2: runs on the Studio's worker
    if (!studio->waitForIdle()) return std::nullopt;
    return tab->currentObject();
}

}  // namespace

class TestVario : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
        QCoreApplication::setApplicationName(QStringLiteral("VarioTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, workDir(QStringLiteral("settings")));
    }

    void computeCreatesExperimentalObject() {
        MainWindow w;
        w.setInteractive(false);
        auto ev = prepareVariogram(w);
        QVERIFY2(ev, qPrintable(w.variogramStudio()->experimentalTab()->statusText()));
        const Project& p = w.session()->project();
        const auto* e = p.get(Ref<ExperimentalVariogram>{*ev});
        QVERIFY(e);
        QCOMPARE(e->curves.size(), std::size_t{1});
        QVERIFY(e->curves[0].lags.size() >= 8);
        QCOMPARE(e->lag_spacing, 5.0);
        QCOMPARE(e->curves[0].head, std::string("Primary"));
        // Review UI H1 / services H4: depends on the dataset parts it read
        // (coordinates and the variable) and has a producing run.
        const auto deps = p.dependencies_of(*ev);
        QCOMPARE(deps.size(), std::size_t{3});
        for (const auto& d : deps) QVERIFY(p.get(Ref<Dataset>{d.id}) && !d.part.empty());
        QVERIFY(app::producing_record(p, *ev));

        // Recompute overwrites the same object (one undo entry), no new object.
        ExperimentalTab* tab = w.variogramStudio()->experimentalTab();
        const Revision r0 = p.revision_of(*ev);
        child<QSpinBox>(tab, "numLagsSpin")->setValue(6);
        QVERIFY(tab->compute());
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{1});
        QVERIFY(p.revision_of(*ev) > r0);
        QCOMPARE(w.session()->undoText(), QStringLiteral("Compute variogram"));

        // Editing the dataset marks the variogram stale and the tab says so.
        Dataset edited = *p.get(Ref<Dataset>{deps[0].id});
        edited.columns[2].values[0] += 1.0;
        QVERIFY(w.session()->execute(replace_object(w.session()->project(), deps[0].id, ObjectValue{edited})));
        QVERIFY(p.is_stale(*ev));
        QVERIFY(!child<QLabel>(tab, "staleLabel")->isHidden());
        QVERIFY(tab->compute());   // recompute with current inputs -> fresh
        QVERIFY(!p.is_stale(*ev));
        QVERIFY(child<QLabel>(tab, "staleLabel")->isHidden());
    }

    void fitUpdatesModelAndMarksDependentsStale() {
        MainWindow w;
        w.setInteractive(false);
        auto ev = prepareVariogram(w);
        QVERIFY(ev);
        Session* s = w.session();
        const Project& p = s->project();
        ModelTab* tab = w.variogramStudio()->modelTab();
        QCOMPARE(tab->fitTarget(), ev);

        // A hand-built start model: the first edit creates the model object.
        QVERIFY(tab->addStructure());
        const auto modelId = tab->currentModel();
        QVERIFY(modelId);
        QVERIFY(p.active().model && p.active().model->id == *modelId);
        QCOMPARE(tab->structureTable()->rowCount(), 1);
        const VariogramModel before = *p.get(Ref<VariogramModel>{*modelId});

        // Something built from the model (e.g. a kriged grid).
        Grid g;
        g.def.nx = 2;
        g.band_names = {"estimate"};
        g.bands = {{1.0, 2.0}};
        auto gridId = s->addObject(ObjectValue{g}, QStringLiteral("kriged"), {s->dependencyOn(*modelId)});
        QVERIFY(gridId);
        QVERIFY(!p.is_stale(*gridId));
        const Revision r0 = p.revision_of(*modelId);

        QVERIFY(tab->setFitterId(QStringLiteral("gs.powell")));
        child<QPushButton>(tab, "autoFitButton")->click();
        QVERIFY(w.variogramStudio()->waitForIdle());
        QVERIFY2(tab->statusText().startsWith(QStringLiteral("Auto-fit (gs.powell)")), qPrintable(tab->statusText()));

        // The same object was updated through a command ...
        QCOMPARE(p.list(ObjectKind::VariogramModel).size(), std::size_t{1});
        QVERIFY(p.revision_of(*modelId) > r0);
        const VariogramModel after = *p.get(Ref<VariogramModel>{*modelId});
        QVERIFY(!(after == before));
        QVERIFY(after.validate().has_value());
        QVERIFY(after.total_sill() > 1.0 && after.total_sill() < 100.0);   // Primary variance is O(10)
        QCOMPARE(s->undoText(), QStringLiteral("Auto-fit variogram model"));
        // ... recording the variogram it was fitted to ...
        const auto deps = p.dependencies_of(*modelId);
        QCOMPARE(deps.size(), std::size_t{1});
        QCOMPARE(deps[0].id, *ev);
        // ... and what was built from it is stale, in the project and in the tree.
        QVERIFY(p.is_stale(*gridId));
        ProjectTreeModel* tm = w.projectTree()->model();
        QCOMPARE(tm->data(tm->indexOf(*gridId), ProjectTreeModel::StaleRole).toBool(), true);
        QCOMPARE(tm->data(tm->indexOf(*modelId), ProjectTreeModel::StaleRole).toBool(), false);
        // The widgets show the fitted values.
        auto* sill = qobject_cast<QDoubleSpinBox*>(tab->structureTable()->cellWidget(0, ModelTab::ColSill));
        QVERIFY(std::abs(sill->value() - after.structures[0].sill) < 1e-3);
        QVERIFY(std::abs(tab->nuggetSpin()->value() - after.nugget_micro) < 1e-3);

        // Undo the fit: model back to the start values, the grid fresh again.
        w.undoAction()->trigger();
        QVERIFY(*p.get(Ref<VariogramModel>{*modelId}) == before);
        QVERIFY(!p.is_stale(*gridId));

        // The VarioWin LM fitter is selectable too.
        if (tab->setFitterId(QStringLiteral("vw.lm"))) {
            QVERIFY2(tab->runAutoFit(), qPrintable(tab->statusText()));
            QVERIFY(p.is_stale(*gridId));
        }
    }

    void undoOfModelEdit() {
        MainWindow w;
        w.setInteractive(false);
        auto ev = prepareVariogram(w);
        QVERIFY(ev);
        const Project& p = w.session()->project();
        ModelTab* tab = w.variogramStudio()->modelTab();
        QVERIFY(tab->addStructure());
        const ObjectId id = *tab->currentModel();
        const VariogramModel original = *p.get(Ref<VariogramModel>{id});

        // Edit the nugget through its spin box (one command per finished edit).
        tab->nuggetSpin()->setValue(1.25);
        QCOMPARE(p.get(Ref<VariogramModel>{id})->nugget_micro, 1.25);
        QCOMPARE(w.session()->undoText(), QStringLiteral("Edit nugget"));

        // Edit a structure cell: the sill of row 0.
        auto* sill = qobject_cast<QDoubleSpinBox*>(tab->structureTable()->cellWidget(0, ModelTab::ColSill));
        sill->setValue(3.5);
        QCOMPARE(p.get(Ref<VariogramModel>{id})->structures[0].sill, 3.5);
        QCOMPARE(w.session()->undoText(), QStringLiteral("Edit variogram structure"));

        // Edit > Undo twice: object and widgets back to the original model.
        w.undoAction()->trigger();
        QCOMPARE(p.get(Ref<VariogramModel>{id})->structures[0].sill, original.structures[0].sill);
        QCOMPARE(p.get(Ref<VariogramModel>{id})->nugget_micro, 1.25);
        w.undoAction()->trigger();
        QVERIFY(*p.get(Ref<VariogramModel>{id}) == original);
        QCOMPARE(tab->nuggetSpin()->value(), original.nugget_micro);
        sill = qobject_cast<QDoubleSpinBox*>(tab->structureTable()->cellWidget(0, ModelTab::ColSill));
        QVERIFY(std::abs(sill->value() - original.structures[0].sill) < 1e-4);

        // Redo brings the nugget edit back.
        w.redoAction()->trigger();
        QCOMPARE(p.get(Ref<VariogramModel>{id})->nugget_micro, 1.25);
        QCOMPARE(tab->nuggetSpin()->value(), 1.25);

        // Type change keeps the displayed (practical) range.
        auto* type = qobject_cast<QComboBox*>(tab->structureTable()->cellWidget(0, ModelTab::ColType));
        const double shown =
            qobject_cast<QDoubleSpinBox*>(tab->structureTable()->cellWidget(0, ModelTab::ColRange))->value();
        type->setCurrentIndex(type->findData(static_cast<int>(StructureType::Exponential)));
        const auto& s0 = p.get(Ref<VariogramModel>{id})->structures[0];
        QCOMPARE(s0.type, StructureType::Exponential);
        QVERIFY(std::abs(s0.length * 3.0 - shown) < 1e-3);
    }

    // Review UI M1: the Model tab follows the model made active elsewhere.
    void modelTabFollowsActiveModel() {
        MainWindow w;
        w.setInteractive(false);
        auto ev = prepareVariogram(w);
        QVERIFY(ev);
        Session* s = w.session();
        ModelTab* tab = w.variogramStudio()->modelTab();
        QVERIFY(tab->addStructure());
        const ObjectId a = *tab->currentModel();
        VariogramModel mb = *s->project().get(Ref<VariogramModel>{a});
        mb.nugget_micro = 0.75;
        auto b = s->addObject(ObjectValue{mb}, QStringLiteral("B"));
        QVERIFY(b);
        QVERIFY(w.projectTree()->setActiveObject(*b));
        QCOMPARE(tab->currentModel(), std::optional<ObjectId>(*b));
        tab->nuggetSpin()->setValue(1.5);   // edits B, the active model
        QCOMPARE(s->project().get(Ref<VariogramModel>{*b})->nugget_micro, 1.5);
        QVERIFY(s->project().get(Ref<VariogramModel>{a})->nugget_micro != 1.5);
    }

    // Review UI L6: spin-box steps of one field are one undo entry.
    void nuggetStepsMergeIntoOneUndo() {
        MainWindow w;
        w.setInteractive(false);
        auto ev = prepareVariogram(w);
        QVERIFY(ev);
        const Project& p = w.session()->project();
        ModelTab* tab = w.variogramStudio()->modelTab();
        QVERIFY(tab->addStructure());
        const ObjectId id = *tab->currentModel();
        const double original = p.get(Ref<VariogramModel>{id})->nugget_micro;
        for (double v : {1.0, 1.5, 2.0}) tab->nuggetSpin()->setValue(v);
        QCOMPARE(p.get(Ref<VariogramModel>{id})->nugget_micro, 2.0);
        QCOMPARE(w.session()->undoText(), QStringLiteral("Edit nugget"));
        w.undoAction()->trigger();
        QCOMPARE(p.get(Ref<VariogramModel>{id})->nugget_micro, original);
    }

    void saveLoadRoundTripThroughUi() {
        const QString dir = workDir(QStringLiteral("roundtrip")) + QStringLiteral("/study.gwproj");
        ObjectId evId, modelId, datasetId;
        VariogramModel fitted;
        {
            MainWindow w;
            w.setInteractive(false);
            auto ev = prepareVariogram(w);
            QVERIFY(ev);
            evId = *ev;
            datasetId = *w.variogramStudio()->datasetId();
            ModelTab* tab = w.variogramStudio()->modelTab();
            QVERIFY(tab->addStructure());
            QVERIFY2(tab->runAutoFit(), qPrintable(tab->statusText()));
            modelId = *tab->currentModel();
            fitted = *w.session()->project().get(Ref<VariogramModel>{modelId});
            child<QDoubleSpinBox>(w.variogramStudio()->mapTab(), "mapLagSpacingSpin")->setValue(4.0);
            child<QSpinBox>(w.variogramStudio()->mapTab(), "mapNumLagsSpin")->setValue(8);
            QVERIFY(w.variogramStudio()->mapTab()->compute());
            QVERIFY2(w.saveProjectAs(dir), qPrintable(w.session()->lastError()));
            QVERIFY(!w.session()->isDirty());
        }
        MainWindow w;
        w.setInteractive(false);
        QVERIFY2(w.openProject(dir), qPrintable(w.session()->lastError()));
        const Project& p = w.session()->project();
        QVERIFY(p.contains(datasetId) && p.contains(evId) && p.contains(modelId));
        QCOMPARE(p.list(ObjectKind::VariogramMap).size(), std::size_t{1});
        QVERIFY(*p.get(Ref<VariogramModel>{modelId}) == fitted);
        QVERIFY(!p.is_stale(modelId));
        // The views reload from the opened project.
        ProjectTreeModel* tm = w.projectTree()->model();
        QVERIFY(tm->indexOf(modelId).isValid());
        QVERIFY(tm->indexOf(evId).isValid());
        VariogramStudio* studio = w.variogramStudio();
        QCOMPARE(studio->datasetId(), std::optional<ObjectId>(datasetId));
        QCOMPARE(studio->variable(), QStringLiteral("Primary"));
        QCOMPARE(studio->modelTab()->currentModel(), std::optional<ObjectId>(modelId));   // active model
        QCOMPARE(studio->modelTab()->structureTable()->rowCount(), static_cast<int>(fitted.structures.size()));
        QVERIFY(std::abs(studio->modelTab()->nuggetSpin()->value() - fitted.nugget_micro) < 1e-3);
        w.showObject(evId);
        QCOMPARE(studio->experimentalTab()->currentObject(), std::optional<ObjectId>(evId));
        QCOMPARE(child<QListWidget>(studio->experimentalTab(), "directionList")->count(), 1);
        QCOMPARE(child<QDoubleSpinBox>(studio->experimentalTab(), "lagSpacingSpin")->value(), 5.0);

        // Screenshots of the three Studio tabs (inspection aid; not compared).
        w.resize(1500, 950);
        w.show();
        for (int t = 0; t < studio->tabs()->count(); ++t) {
            studio->tabs()->setCurrentIndex(t);
            QVERIFY(w.grab().save(QStringLiteral(GW_TEST_WORK_DIR "/vario/roundtrip/studio_tab%1.png").arg(t)));
        }

        // Editing after reopening is undoable and saves again.
        studio->modelTab()->nuggetSpin()->setValue(0.5);
        QVERIFY(w.session()->isDirty());
        QVERIFY(w.saveProject());
        auto reopened = Project::open(std::filesystem::path(dir.toStdWString()));
        QVERIFY(reopened.has_value());
        QCOMPARE(reopened->get(Ref<VariogramModel>{modelId})->nugget_micro, 0.5);
    }

    void variogramMapRaster() {
        MainWindow w;
        w.setInteractive(false);
        QVERIFY(w.importGeoEas(clusterPath()));
        VariogramStudio* studio = w.variogramStudio();
        QVERIFY(studio->setVariable(QStringLiteral("Primary")));
        VariogramMapTab* tab = studio->mapTab();
        child<QDoubleSpinBox>(tab, "mapLagSpacingSpin")->setValue(4.0);
        child<QSpinBox>(tab, "mapNumLagsSpin")->setValue(6);
        child<QSpinBox>(tab, "sectorsSpin")->setValue(18);
        QVERIFY2(tab->compute(), qPrintable(tab->statusText()));
        const auto id = tab->currentObject();
        QVERIFY(id);
        const auto* map = w.session()->project().get(Ref<VariogramMap>{*id});
        QVERIFY(map);
        QCOMPARE(map->lag_grid.nx, std::int64_t{25});
        QCOMPARE(map->values.size(), std::size_t{625});
        int finite = 0;
        for (double v : map->values) finite += std::isfinite(v) ? 1 : 0;
        QVERIFY(finite > 400);
        // Point symmetry of a variogram map: gamma(h) = gamma(-h).
        const std::size_t n = 25;
        for (std::size_t i = 0; i < map->values.size(); ++i) {
            const std::size_t j = (n * n - 1) - i;
            if (std::isfinite(map->values[i]) && std::isfinite(map->values[j]))
                QVERIFY(std::abs(map->values[i] - map->values[j]) < 1e-9 * (1.0 + std::abs(map->values[i])));
        }
        QVERIFY(!tab->pixelMap()->grab().isNull());
        QVERIFY(tab->pixelMap()->renderToImage().width() == 25);
        // Review services H4: the map is a recorded run.
        const RunRecord* rec = app::producing_record(w.session()->project(), *id);
        QVERIFY(rec);
        QVERIFY(app::is_variogram_map_operation(rec->operation));
        QCOMPARE(rec->parameters.value("polar_angle_sectors", 0), 18);
    }

    // Review services H4, UI H4 / M2: Studio results are recorded runs; Compute
    // after a variable switch creates a new object; stale Studio results re-run.
    void studioRunsRecordedAndVariableSwitch() {
        MainWindow w;
        w.setInteractive(false);
        auto ev = prepareVariogram(w);
        QVERIFY(ev);
        Session* s = w.session();
        Project& p = s->project();
        const RunRecord* rec = app::producing_record(p, *ev);
        QVERIFY(rec);
        QVERIFY(app::is_experimental_operation(rec->operation));
        QCOMPARE(rec->parameters["variables"][0]["head"].get<std::string>(), std::string("Primary"));
        QCOMPARE(rec->parameters["nlags"].get<int>(), 8);
        QVERIFY(rec->bindings.contains("data"));

        // Auto-fit: fitter, options and notes in the record.
        ModelTab* mt = w.variogramStudio()->modelTab();
        QVERIFY(mt->addStructure());
        QVERIFY(mt->setFitterId(QStringLiteral("gs.powell")));
        child<QPushButton>(mt, "autoFitButton")->click();
        QVERIFY(w.variogramStudio()->waitForIdle());
        const auto model = mt->currentModel();
        QVERIFY(model);
        const RunRecord* fit = app::producing_record(p, *model);
        QVERIFY2(fit, qPrintable(mt->statusText()));
        QCOMPARE(fit->operation, std::string("gs.powell"));
        QVERIFY(fit->parameters.contains("fix_angles"));
        QVERIFY(fit->parameters.contains("weighting"));
        QVERIFY(!fit->notes.empty());
        QCOMPARE(fit->bindings["experimental"]["source"].get<std::string>(), ev->to_string());

        // Variable switch, then Compute: a new object; the Primary variogram is kept.
        ExperimentalTab* tab = w.variogramStudio()->experimentalTab();
        QVERIFY(w.variogramStudio()->setVariable(QStringLiteral("Secondary")));
        QCOMPARE(tab->currentObject(), ev);
        QVERIFY(tab->compute());
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{2});
        QCOMPARE(p.get(Ref<ExperimentalVariogram>{*ev})->curves[0].head, std::string("Primary"));
        QCOMPARE(p.name_of(*ev), std::string("Variogram Primary"));
        const auto second = tab->currentObject();
        QVERIFY(second && *second != *ev);
        QCOMPARE(p.get(Ref<ExperimentalVariogram>{*second})->curves[0].head, std::string("Secondary"));
        QCOMPARE(p.name_of(*second), std::string("Variogram Secondary"));
        QVERIFY(!p.is_stale(*model));
        // Selecting the first object restores its variable in the top bar.
        tab->setCurrentObject(*ev);
        QCOMPARE(w.variogramStudio()->variable(), QStringLiteral("Primary"));

        // The data change: the Primary variogram is stale (Secondary's is not);
        // re-running all stale runs refreshes the variogram, then the model.
        const ObjectId ds = *w.variogramStudio()->datasetId();
        Dataset edited = *p.get(Ref<Dataset>{ds});
        edited.columns[*edited.column_index("Primary")].values[0] += 1.0;
        QVERIFY(s->execute(replace_object(p, ds, ObjectValue{edited})));
        QVERIFY(p.is_stale(*ev));
        QVERIFY(!p.is_stale(*second));
        QVERIFY(app::plan_rerun_for(p, s->services(), *ev).supported);
        const app::Executor exec = [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
            if (s->execute(std::move(c))) return {};
            return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
        };
        for (int pass = 0; pass < 2; ++pass)
            for (ObjectId run : app::stale_runs(p)) {
                JobContext ctx;
                const auto r = app::rerun(p, s->services(), run, exec, ctx);
                QVERIFY2(r.ok, r.message.c_str());
            }
        QVERIFY(!p.is_stale(*ev));
        QVERIFY(!p.is_stale(*model));
        QCOMPARE(app::producing_record(p, *model)->operation, std::string("gs.powell"));

        // Review UI L5: a run record opens as a details page (it has no chart).
        const auto fit_run = app::producing_run(p, *model);
        QVERIFY(fit_run);
        w.showObject(*fit_run);
        auto* details = qobject_cast<QPlainTextEdit*>(w.pages()->currentWidget());
        QVERIFY(details);
        QCOMPARE(details->objectName(), QStringLiteral("detailsView"));
        QVERIFY(details->toPlainText().contains(QStringLiteral("gs.powell")));
        QVERIFY(details->toPlainText().contains(QStringLiteral("fix_angles")));
    }

    // N-80: a 3D curve with dip_tol >= 90 (gamv atol 22.5, dtol 90) loads with
    // its dip and its own dip tolerance, and Compute accepts it.
    void loaded3dCurveWithWideDipTolerance() {
        MainWindow w;
        w.setInteractive(false);
        Dataset ds;
        ds.name = "pts3d";
        Column x{"X", {}}, y{"Y", {}}, z{"Z", {}}, v{"v", {}};
        for (int i = 0; i < 60; ++i) {
            x.values.push_back(std::fmod(i * 7.3, 50.0));
            y.values.push_back(std::fmod(i * 3.1, 40.0));
            z.values.push_back(std::fmod(i * 1.7, 10.0));
            v.values.push_back(std::sin(i * 0.37) + 0.01 * i);
        }
        ds.columns = {x, y, z, v};
        ds.roles[ColumnRole::X] = {0};
        ds.roles[ColumnRole::Y] = {1};
        ds.roles[ColumnRole::Z] = {2};
        ds.roles[ColumnRole::Variable] = {3};
        auto did = w.session()->addObject(ObjectValue{ds}, QStringLiteral("pts3d"));
        QVERIFY(did);
        VariogramStudio* studio = w.variogramStudio();
        QVERIFY(studio->setDataset(*did));
        QVERIFY(studio->setVariable(QStringLiteral("v")));
        QVERIFY(studio->datasetIs3D());

        ExperimentalVariogram ev;
        ev.lag_spacing = 5.0;
        ev.nlags = 4;
        DirectionalCurve c;
        c.dir.azimuth = 0.0;
        c.dir.az_tol = 22.5;
        c.dir.dip = 0.0;
        c.dir.dip_tol = 90.0;
        c.head = c.tail = "v";
        c.lags = {LagBin{5.0, 5.0, 10, 10.0, 0.5}};
        ev.curves = {c};
        auto eid = w.session()->addObject(ObjectValue{ev}, QStringLiteral("gamv import"));
        QVERIFY(eid);
        ExperimentalTab* tab = studio->experimentalTab();
        tab->setCurrentObject(*eid);
        QVERIFY2(tab->compute(), qPrintable(tab->statusText()));
        const auto out = tab->currentObject();
        QVERIFY(out);
        const auto* e = w.session()->project().get(Ref<ExperimentalVariogram>{*out});
        QVERIFY(e);
        QCOMPARE(e->curves.size(), std::size_t{1});
        QCOMPARE(e->curves[0].dir.az_tol, 22.5);
        QCOMPARE(e->curves[0].dir.dip_tol, 90.0);
    }

    void angleConventionToggle() {
        MainWindow w;
        w.setInteractive(false);
        VariogramStudio* studio = w.variogramStudio();
        studio->setUseAzimuth(false);
        QCOMPARE(studio->toDisplayAngle(0.0), 90.0);    // north = 90 deg CCW from east
        QCOMPARE(studio->fromDisplayAngle(0.0), 90.0);  // east = azimuth 90
        studio->setUseAzimuth(true);
        QCOMPARE(studio->toDisplayAngle(30.0), 30.0);
        // Fix round B (UI L4): a Project setting, saved with it; a new project
        // starts from the default, a project write is followed by the Studio.
        QVERIFY(w.session()->project().settings().azimuth_angles);
        QVERIFY(w.newProject());
        QVERIFY(!studio->useAzimuth());
        auto st = w.session()->project().settings();
        st.azimuth_angles = true;
        w.session()->project().set_settings(st);
        QVERIFY(studio->useAzimuth());
        studio->setUseAzimuth(false);
        QVERIFY(!w.session()->project().settings().azimuth_angles);
    }
};

QTEST_MAIN(TestVario)
#include "test_vario.moc"
