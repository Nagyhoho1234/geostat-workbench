// UI tests for the leftover review items of the Model tab (QtTest, offscreen,
// label "ui"). No variogram is computed here: the objects are added directly,
// so the tests do not depend on the Studio's compute paths.
//   * review UI L6: "Accept model" clears staleness as one undo step, without
//     touching the model's revision (results built from it stay fresh);
//   * review UI L6 / data D-19: the 3D columns follow model.vertical_defined;
//   * review UI L6: the GSLIB export says it is for use outside the Workbench;
//   * review UI L4: GSLIB forms with angle fields name their (GSLIB azimuth) convention.
#include "toolbox/toolbox_page.hpp"

#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/vario/model_tab.hpp"
#include "gw/ui/vario/variogram_studio.hpp"

#include <QCheckBox>
#include <QDir>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QtTest>

using namespace gw;
using namespace gw::ui;

namespace {

QString clusterPath() { return QStringLiteral(GW_REPO_ROOT "/third_party/gslib/data/cluster.dat"); }

template <class T>
T* child(QWidget* parent, const char* name) {
    T* w = parent->findChild<T*>(QLatin1String(name));
    if (!w) qWarning("missing child %s", name);
    return w;
}

ExperimentalVariogram simpleVariogram() {
    ExperimentalVariogram ev;
    DirectionalCurve c;
    c.head = c.tail = "Primary";
    for (int k = 1; k <= 4; ++k) {
        LagBin b;
        b.lag_center = b.mean_distance = 5.0 * k;
        b.pairs = 10;
        b.value = 0.5 * k;
        c.lags.push_back(b);
    }
    ev.curves.push_back(c);
    ev.lag_spacing = 5.0;
    ev.nlags = 4;
    return ev;
}

VariogramModel sphericalModel(bool vertical) {
    VariogramModel m;
    m.vertical_defined = vertical;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 2.0;
    s.length = 20.0;
    m.structures.push_back(s);
    return m;
}

// Adds `m` built from `ev` (dependency at its current revision) and makes it active.
ObjectId addActiveModel(Session* s, const VariogramModel& m, std::optional<ObjectId> ev) {
    std::vector<Dependency> deps;
    if (ev) deps.push_back(s->dependencyOn(*ev));
    const auto id = s->addObject(ObjectValue{m}, QStringLiteral("fitted"), deps);
    if (!id) return ObjectId{};
    ActiveSelection a = s->project().active();
    a.model = Ref<VariogramModel>{*id};
    s->setActive(std::move(a));
    return *id;
}

}  // namespace

class TestVarioLeftovers : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
        QCoreApplication::setApplicationName(QStringLiteral("VarioLeftoversTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        const QString d = QStringLiteral(GW_TEST_WORK_DIR "/vario_leftovers/settings");
        QDir(d).removeRecursively();
        QDir().mkpath(d);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, d);
    }

    void acceptModelClearsStaleness() {
        MainWindow w;
        w.setInteractive(false);
        Session* s = w.session();
        const Project& p = s->project();
        const auto ev = s->addObject(ObjectValue{simpleVariogram()}, QStringLiteral("ev"));
        QVERIFY(ev);
        const ObjectId model = addActiveModel(s, sphericalModel(false), ev);
        QVERIFY(!model.is_null());
        ModelTab* tab = w.variogramStudio()->modelTab();
        QCOMPARE(tab->currentModel(), std::optional<ObjectId>(model));
        auto grid = s->addObject(ObjectValue{Grid{}}, QStringLiteral("kriged"), {s->dependencyOn(model)});
        QVERIFY(grid);
        auto* accept = child<QPushButton>(tab, "acceptModelButton");
        auto* stale = child<QLabel>(tab, "staleLabel");
        QVERIFY(accept->isHidden());
        QVERIFY(!tab->acceptModel());   // nothing to accept

        // The experimental variogram changes (e.g. recomputed): the model is stale.
        QVERIFY(s->execute(replace_object(s->project(), *ev, ObjectValue{simpleVariogram()})));
        QVERIFY(p.is_stale(model));
        QVERIFY(!stale->isHidden());
        QVERIFY(!accept->isHidden());
        QVERIFY2(stale->text().contains(QStringLiteral("Accept model")), qPrintable(stale->text()));

        const Revision rev = p.revision_of(model);
        const VariogramModel value = *p.get(Ref<VariogramModel>{model});
        accept->click();
        QVERIFY(!p.is_stale(model));
        QVERIFY(stale->isHidden());
        QVERIFY(accept->isHidden());
        QCOMPARE(p.revision_of(model), rev);                       // the model itself is unchanged ...
        QVERIFY(*p.get(Ref<VariogramModel>{model}) == value);
        QVERIFY(!p.is_stale(*grid));                               // ... so what was built from it stays fresh
        QCOMPARE(p.dependencies_of(model).front().rev, p.revision_of(*ev));
        QCOMPARE(s->undoText(), QStringLiteral("Accept model"));

        // One undo step brings the staleness back; redo accepts again.
        w.undoAction()->trigger();
        QVERIFY(p.is_stale(model));
        QVERIFY(!accept->isHidden());
        w.redoAction()->trigger();
        QVERIFY(!p.is_stale(model));
        QVERIFY(accept->isHidden());
    }

    void verticalColumnsFollowTheModel() {
        MainWindow w;
        w.setInteractive(false);
        QVERIFY(w.importGeoEas(clusterPath()));   // a 2D dataset
        VariogramStudio* studio = w.variogramStudio();
        QVERIFY(studio->setVariable(QStringLiteral("Primary")));
        QVERIFY(!studio->datasetIs3D());
        Session* s = w.session();
        const Project& p = s->project();
        ModelTab* tab = w.variogramStudio()->modelTab();
        QTableWidget* table = tab->structureTable();
        auto* check = child<QCheckBox>(tab, "verticalCheck");

        // A 3D model shown while a 2D dataset is active keeps its vertical columns.
        const ObjectId model = addActiveModel(s, sphericalModel(true), std::nullopt);
        QCOMPARE(tab->currentModel(), std::optional<ObjectId>(model));
        QVERIFY(check->isChecked());
        QVERIFY(!table->isColumnHidden(ModelTab::ColVertRange));
        QVERIFY(!table->isColumnHidden(ModelTab::ColDip));
        QVERIFY(!table->isColumnHidden(ModelTab::ColPlunge));

        // The checkbox edits the flag (undoable) and the columns follow it.
        check->setChecked(false);
        QVERIFY(!p.get(Ref<VariogramModel>{model})->vertical_defined);
        QVERIFY(table->isColumnHidden(ModelTab::ColVertRange));
        QVERIFY(table->isColumnHidden(ModelTab::ColPlunge));
        QCOMPARE(s->undoText(), QStringLiteral("Edit 3D model flag"));
        w.undoAction()->trigger();
        QVERIFY(p.get(Ref<VariogramModel>{model})->vertical_defined);
        QVERIFY(check->isChecked());
        QVERIFY(!table->isColumnHidden(ModelTab::ColVertRange));

        // "<new model>" with a 2D dataset: 2D, and the model the first edit creates is 2D.
        tab->setCurrentModel(std::nullopt);
        QVERIFY(!check->isChecked());
        QVERIFY(table->isColumnHidden(ModelTab::ColVertRange));
        QVERIFY(tab->addStructure());
        const auto created = tab->currentModel();
        QVERIFY(created && *created != model);
        QVERIFY(!p.get(Ref<VariogramModel>{*created})->vertical_defined);
        QVERIFY(table->isColumnHidden(ModelTab::ColDip));
    }

    void exportSaysOutsideTheWorkbench() {
        MainWindow w;
        w.setInteractive(false);
        auto* b = child<QPushButton>(w.variogramStudio()->modelTab(), "exportButton");
        QVERIFY(b);
        QVERIFY2(b->text().contains(QStringLiteral("external")), qPrintable(b->text()));
        QVERIFY(b->toolTip().contains(QStringLiteral("outside the Workbench")));
        QVERIFY(b->toolTip().contains(QStringLiteral("Not needed inside the Workbench")));
    }

    void gslibFormsNameTheirAngleConvention() {
        MainWindow w;
        w.setInteractive(false);
        ToolboxPage* page = w.toolbox();
        if (!page) QSKIP("no GSLIB toolbox in this build");
        auto* note = child<QLabel>(page, "gslibAngleNote");
        QVERIFY(note);
        QVERIFY(note->text().contains(QStringLiteral("GSLIB azimuths")));
        if (!page->openProgram(QStringLiteral("kt3d"))) QSKIP("kt3d schema not available");
        QVERIFY(!note->isHidden());   // kt3d has search angles
        if (page->openProgram(QStringLiteral("declus"))) QVERIFY(note->isHidden());   // no angle fields
        QVERIFY(page->openProgram(QStringLiteral("kt3d")));
        QVERIFY(!note->isHidden());
    }
};

QTEST_MAIN(TestVarioLeftovers)
#include "test_vario_leftovers.moc"
