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

QTEST_MAIN(TestToolboxLeftovers)
#include "test_toolbox_leftovers.moc"
