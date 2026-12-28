// Leftovers round, GSLIB Toolbox with the real GslibBinder:
//   * Load .par (E-G-10, E-D-3): the file's values become overrides, the data
//     file and its columns stay linked, unbound fields and output names take the
//     file's values, one undoable ParameterSet edit; a file of another program
//     is refused and leaves the form alone;
//   * input GridStack picker (E-G-10): postsim binds the newest stack until one
//     is picked; a pick survives new stacks and falls back when removed;
//   * M9: a Toolbox kt3d run imports native band names and the std-dev note
//     (live, skipped without the GSLIB executables).
#include "toolbox/gslib_toolbox_services.hpp"
#include "toolbox/toolbox_panel.hpp"
#include "toolbox_fakes.hpp"

#include "gui/ParameterFormWidget.h"

#include <QComboBox>
#include <QDir>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest>

#include <filesystem>

using namespace gw;
using namespace gw::ui;
using gw::test::FakeRunner;
using gw::test::Kt3dSession;

namespace {

QString oracle(const char* rel) { return QStringLiteral(GW_REPO_ROOT "/tests/oracle/v1/") + QString::fromLatin1(rel); }

QString workDir(const QString& sub) {
    const QString d = QStringLiteral(GW_TEST_WORK_DIR "/") + sub;
    QDir(d).removeRecursively();
    QDir().mkpath(d);
    return d;
}

ObjectId addStack(Project& p, const QString& dir, const char* name, std::int64_t nx) {
    GridDef g;
    g.nx = nx;
    g.ny = 3;
    g.nz = 1;
    g.xmn = 0.5;
    g.ymn = 0.5;
    g.xsiz = g.ysiz = g.zsiz = 1.0;
    auto st = GridStack::create(g, 2, std::filesystem::path((dir + "/" + name + ".gwgrid").toStdWString()));
    if (!st) qFatal("GridStack::create failed");
    const ObjectId id = ObjectId::generate();
    if (!p.execute(add_object(p, id, ObjectValue{std::move(*st)}, name))) qFatal("add_object failed");
    return id;
}

}  // namespace

class TestToolboxLeftovers : public QObject {
    Q_OBJECT
private slots:
    void loadParOverridesAndKeepsDataLinked();
    void loadParRefusesAnotherProgram();
    void stackPickerChoosesThePostsimInput();
    void kt3dRunHasNativeBandNames();
    void gridInputPickerBindsTheSecondaryGrid();
    void transStackPickerIsExplicit();
};

void TestToolboxLeftovers::loadParOverridesAndKeepsDataLinked() {
    Kt3dSession s;
    GslibBinder binder(GW_SCHEMAS_DIR);
    FakeRunner runner;
    auto schema = test::load_schema("kt3d");
    QVERIFY(schema);
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QVERIFY(panel.loadParButton());
    QVERIFY(!panel.stackBox());   // kt3d has no realizations input
    ParameterSet start;
    start.operation = "gslib.kt3d";
    const ObjectId psid = ObjectId::generate();
    QVERIFY(s.project.execute(add_object(s.project, psid, start, "KT3D parameters")).has_value());
    panel.setParameterSet(psid);
    BoundFormWidget* f = panel.boundForm();
    QCOMPARE(f->fieldState("nx"), FieldState::Linked);
    QCOMPARE(f->values().value("nx").toInt(), 20);

    QVERIFY2(panel.loadParFile(oracle("kt3d_2d_ok/kt3d.par")), qPrintable(panel.lastError()));
    const QVariantMap v = f->values();
    // Bound grid / variogram / search fields: overridden with the file's values.
    QCOMPARE(v.value("nx").toInt(), 25);
    QCOMPARE(f->fieldState("nx"), FieldState::Overridden);
    QCOMPARE(v.value("xsiz").toDouble(), 2.0);
    QCOMPARE(v.value("c0").toDouble(), 20.0);
    QCOMPARE(f->fieldState("structures"), FieldState::Overridden);
    QCOMPARE(v.value("structures").toList().size(), 1);
    QCOMPARE(v.value("radius").toDouble(), 25.0);
    QVERIFY(f->fieldState("radius") != FieldState::Linked);
    // The data file and its columns stay linked to the project dataset.
    QCOMPARE(f->fieldState("datafl"), FieldState::Linked);
    QCOMPARE(f->fieldState("ivrl"), FieldState::Linked);
    QCOMPARE(v.value("ivrl").toInt(), 3);   // the dataset's 'cu' column
    QCOMPARE(v.value("ixl").toInt(), 1);
    // Unbound fields and the output name come from the file.
    QCOMPARE(v.value("jackfl").toString(), QStringLiteral("nojack.dat"));
    QCOMPARE(f->fieldState("jackfl"), FieldState::Unbound);
    QCOMPARE(v.value("ktype").toInt(), 1);
    QCOMPARE(v.value("outfile").toString(), QStringLiteral("kt3d.out"));
    QVERIFY(!f->overrides().count(QStringLiteral("outfile")));
    QVERIFY(panel.runButton()->isEnabled());
    QVERIFY(panel.console()->plainText().contains("Loaded kt3d.par"));
    QVERIFY(panel.console()->plainText().contains("kept linked to the project"));

    // One undoable edit of the parameter set.
    const ParameterSet* ps = s.project.get(Ref<ParameterSet>{psid});
    QVERIFY(ps);
    QCOMPARE(ps->overrides.at("nx").get<int>(), 25);
    QVERIFY(!ps->overrides.count("datafl"));
    QCOMPARE(ps->values.at("jackfl").get<std::string>(), std::string("nojack.dat"));
    QVERIFY(s.project.undo());
    QVERIFY(s.project.get(Ref<ParameterSet>{psid})->overrides.empty());
    QCOMPARE(f->values().value("nx").toInt(), 20);
    QCOMPARE(f->fieldState("nx"), FieldState::Linked);
}

void TestToolboxLeftovers::loadParRefusesAnotherProgram() {
    Kt3dSession s;
    GslibBinder binder(GW_SCHEMAS_DIR);
    FakeRunner runner;
    auto schema = test::load_schema("kt3d");
    QVERIFY(schema);
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QVERIFY(!panel.loadParFile(oracle("sgsim_2d_1real/sgsim.par")));
    QVERIFY(panel.lastError().contains("parameter file for SGSIM, not for kt3d"));
    QCOMPARE(panel.boundForm()->values().value("nx").toInt(), 20);
    QVERIFY(panel.boundForm()->overrides().empty());
    QVERIFY(!panel.loadParFile(QStringLiteral(GW_TEST_WORK_DIR "/no-such.par")));
    QVERIFY(panel.lastError().contains("cannot open"));
}

void TestToolboxLeftovers::stackPickerChoosesThePostsimInput() {
    const QString dir = workDir(QStringLiteral("stack_picker"));
    Kt3dSession s;
    const ObjectId older = addStack(s.project, dir, "older", 4);
    const ObjectId newer = addStack(s.project, dir, "newer", 6);
    GslibBinder binder(GW_SCHEMAS_DIR);
    FakeRunner runner;
    auto schema = test::load_schema("postsim");
    QVERIFY(schema);
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QComboBox* box = panel.stackBox();
    QVERIFY(box);
    QCOMPARE(box->count(), 2);
    QVERIFY(box->itemText(0).startsWith("newer"));
    QCOMPARE(panel.inputStack(), std::optional<ObjectId>(newer));
    auto source = [&] { return panel.boundForm()->freshBinding().binding("datafl")->source; };
    QCOMPARE(source(), newer);
    QCOMPARE(panel.boundForm()->values().value("nx").toInt(), 6);

    // Pick the older stack in the combo.
    box->setCurrentIndex(box->findData(QString::fromStdString(older.to_string())));
    QCOMPARE(panel.inputStack(), std::optional<ObjectId>(older));
    QCOMPARE(source(), older);
    QCOMPARE(panel.boundForm()->values().value("nx").toInt(), 4);
    QCOMPARE(binder.realizationsInput(*schema), std::optional<ObjectId>(older));

    // A newer stack does not move an explicit pick.
    const ObjectId newest = addStack(s.project, dir, "newest", 8);
    QCOMPARE(box->count(), 3);
    QCOMPARE(panel.inputStack(), std::optional<ObjectId>(older));
    QCOMPARE(box->currentData().toString(), QString::fromStdString(older.to_string()));

    // Removing the picked stack falls back to the newest.
    QVERIFY(s.project.execute(remove_object(s.project, older)).has_value());
    QCOMPARE(box->count(), 2);
    QCOMPARE(panel.inputStack(), std::optional<ObjectId>(newest));
    QCOMPARE(source(), newest);
    QCOMPARE(panel.boundForm()->values().value("nx").toInt(), 8);
    QVERIFY(!binder.realizationsInput(*schema));
}

void TestToolboxLeftovers::kt3dRunHasNativeBandNames() {
    gslib::GslibEnvironment env;
    env.bin_dir = std::filesystem::path(QStringLiteral(GW_GSLIB_BIN_TEST).toStdWString());
    std::error_code ec;
    if (env.bin_dir.empty() || !std::filesystem::is_regular_file(env.executable("kt3d"), ec))
        QSKIP("GSLIB executables not available");
    Kt3dSession s;
    GslibBinder binder(GW_SCHEMAS_DIR);
    GslibRunner runner(binder, env);
    auto schema = test::load_schema("kt3d");
    QVERIFY(schema);
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QSignalSpy done(&panel, &ToolboxPanel::resultsReady);
    QVERIFY2(panel.run(), qPrintable(panel.lastError()));
    QVERIFY(done.wait(120000));
    const RunRecord* rec = s.project.get(Ref<RunRecord>{*panel.currentRun()});
    QVERIFY(rec);
    QVERIFY2(rec->state == RunRecord::State::Succeeded, rec->log_tail.c_str());
    QCOMPARE(panel.lastResults().size(), 1);
    const Grid* g = s.project.get(Ref<Grid>{panel.lastResults().front()});
    QVERIFY(g);
    QCOMPARE(g->band_names, (std::vector<std::string>{"estimate", "variance"}));   // as native kriging
    bool note = false;
    for (const auto& n : rec->notes) note = note || n.rfind("std-dev convention: kt3d", 0) == 0;
    QVERIFY(note);
}

// M5: the grid input picker (object + band) binds newcokb3d's collocated
// secondary grid; a grid of another size blocks Run; removing it unbinds.
void TestToolboxLeftovers::gridInputPickerBindsTheSecondaryGrid() {
    Kt3dSession s;
    const GridDef def = *s.project.get(Ref<GridDef>{s.grid});
    auto grid_of = [](const GridDef& g) {
        Grid out;
        out.def = g;
        out.band_names = {"b1", "b2"};
        out.bands = {std::vector<double>(static_cast<std::size_t>(g.cell_count()), 1.0),
                     std::vector<double>(static_cast<std::size_t>(g.cell_count()), 2.0)};
        return out;
    };
    const ObjectId sec = ObjectId::generate();
    QVERIFY(s.project.execute(add_object(s.project, sec, ObjectValue{grid_of(def)}, "secondary grid")).has_value());
    GridDef other = def;
    other.nx = 7;
    const ObjectId wrong = ObjectId::generate();
    QVERIFY(s.project.execute(add_object(s.project, wrong, ObjectValue{grid_of(other)}, "small grid")).has_value());

    GslibBinder binder(GW_SCHEMAS_DIR);
    FakeRunner runner;
    auto kt3d = test::load_schema("kt3d");
    QVERIFY(kt3d);
    ToolboxPanel kpanel(*kt3d, s.project, binder, runner);
    QVERIFY(kpanel.gridInputBox("drift"));   // the external drift / local mean grid
    QVERIFY(!kpanel.gridInputBox("secondary"));

    auto schema = test::load_schema("newcokb3d");   // icoloc = 1 by default: secfl is read
    QVERIFY(schema);
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QComboBox* box = panel.gridInputBox("secondary");
    QComboBox* item = panel.gridInputItemBox("secondary");
    QVERIFY(box && item);
    QVERIFY(panel.gridInputBox("lvm"));
    QCOMPARE(box->count(), 4);   // (file named in the form), two grids, the dataset
    QCOMPARE(box->currentIndex(), 0);
    QVERIFY(!item->isEnabled());
    QVERIFY(panel.boundForm()->freshBinding().binding("secfl") == nullptr ||
            panel.boundForm()->freshBinding().binding("secfl")->source.is_null());

    box->setCurrentIndex(box->findData(QString::fromStdString(sec.to_string())));
    QCOMPARE(item->count(), 2);
    item->setCurrentIndex(item->findData(QStringLiteral("b2")));
    const auto* fb = panel.boundForm()->freshBinding().binding("secfl");
    QVERIFY(fb);
    QCOMPARE(fb->source, sec);
    QCOMPARE(panel.boundForm()->values().value("secfl").toString(), QStringLiteral("secondary.dat"));
    QCOMPARE(panel.boundForm()->values().value("icoll").toInt(), 1);
    QVERIFY(binder.gridInput(*schema, "secondary"));
    QCOMPARE(binder.gridInput(*schema, "secondary")->band, std::string("b2"));
    QVERIFY(panel.boundForm()->freshBinding().refusals.empty());

    // Another geometry: refused, Run is disabled.
    box->setCurrentIndex(box->findData(QString::fromStdString(wrong.to_string())));
    QVERIFY(!panel.boundForm()->freshBinding().refusals.empty());
    QVERIFY(!panel.runButton()->isEnabled());

    // Back to the matching grid; then it is removed: the slot falls back to the form's file.
    panel.setGridInput("secondary", gslib::GridInputSource{sec, "b1", 0});
    QCOMPARE(box->currentData().toString(), QString::fromStdString(sec.to_string()));
    QCOMPARE(item->currentText(), QStringLiteral("b1"));
    QVERIFY(panel.boundForm()->freshBinding().refusals.empty());
    QVERIFY(s.project.execute(remove_object(s.project, sec)).has_value());
    QCOMPARE(box->count(), 3);
    QCOMPARE(box->currentIndex(), 0);
    QVERIFY(!binder.gridInput(*schema, "secondary"));
}

// M5: trans's realizations input is "explicit": its usual input is the dataset, so
// the picker starts at "(none)" and a stack replaces the dataset only when picked.
void TestToolboxLeftovers::transStackPickerIsExplicit() {
    const QString dir = workDir(QStringLiteral("trans_stack_picker"));
    Kt3dSession s;
    const ObjectId st = addStack(s.project, dir, "realizations", 4);
    GslibBinder binder(GW_SCHEMAS_DIR);
    FakeRunner runner;
    auto schema = test::load_schema("trans");
    QVERIFY(schema);
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QComboBox* box = panel.stackBox();
    QVERIFY(box);
    QCOMPARE(box->count(), 2);   // (none), the stack
    QCOMPARE(box->currentIndex(), 0);
    QVERIFY(!panel.inputStack());
    auto datafl = [&] { return panel.boundForm()->freshBinding().binding("datafl"); };
    QVERIFY(datafl());
    QCOMPARE(datafl()->role, gslib::Role::DataFile);
    QCOMPARE(datafl()->source, s.data);

    box->setCurrentIndex(box->findData(QString::fromStdString(st.to_string())));
    QCOMPARE(panel.inputStack(), std::optional<ObjectId>(st));
    QCOMPARE(datafl()->role, gslib::Role::RealizationsFile);
    QCOMPARE(datafl()->source, st);
    const QVariantMap v = panel.boundForm()->values();
    QCOMPARE(v.value("ivrd").toInt(), 1);
    QCOMPARE(v.value("nxyz").toInt(), 12);
    QCOMPARE(v.value("nsim").toInt(), 2);

    box->setCurrentIndex(0);
    QVERIFY(!panel.inputStack());
    QCOMPARE(datafl()->role, gslib::Role::DataFile);
}

QTEST_MAIN(TestToolboxLeftovers)
#include "test_toolbox_leftovers.moc"
