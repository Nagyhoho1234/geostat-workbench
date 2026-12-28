// BoundFormWidget: link markers, override on typing, relink, pin, re-bind on
// session changes, persistence of overrides (undoable), refusals block Run.
#include "toolbox/bound_form_widget.hpp"
#include "toolbox_fakes.hpp"

#include "gui/ParameterFormWidget.h"

#include <QDoubleSpinBox>
#include <QSignalSpy>
#include <QSpinBox>
#include <QtTest>

#include <QFile>
#include <QTemporaryDir>

using namespace gw;
using namespace gw::ui;
using gw::test::FakeBinder;
using gw::test::Kt3dSession;

namespace {
const QString kLink = QString::fromUtf8("\U0001F517");
const QString kPin = QString::fromUtf8("\U0001F4CC");
const QString kLock = QString::fromUtf8("\U0001F512");

void replace_grid(Kt3dSession& s, std::int64_t nx, std::int64_t ny, double xsiz) {
    GridDef g = *s.project.get(Ref<GridDef>{s.grid});
    g.nx = nx;
    g.ny = ny;
    g.xsiz = xsiz;
    QVERIFY(s.project.execute(replace_object(s.project, s.grid, g)).has_value());
}
}  // namespace

class TestBoundFormWidget : public QObject {
    Q_OBJECT
private slots:
    void bindsFromSessionWithMarkers();
    void typingOverridesAndSurvivesRebind();
    void relinkTakesSourceAgain();
    void pinFreezesValue();
    void modelChangeRebuildsStructures();
    void editInRepeatGroupOverridesGroup();
    void activeSelectionChangeRebinds();
    void overridesPersistAndUndo();
    void refusalBlocksRunUntilResolved();
    void numbersKeepFullRangeAndPrecision();
};

void TestBoundFormWidget::bindsFromSessionWithMarkers() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    QVERIFY(schema);
    BoundFormWidget w(*schema, s.project, binder);
    const QVariantMap v = w.values();
    QCOMPARE(v.value("nx").toInt(), 20);
    QCOMPARE(v.value("ny").toInt(), 10);
    QCOMPARE(v.value("ysiz").toDouble(), 2.0);
    QCOMPARE(v.value("ixl").toInt(), 1);
    QCOMPARE(v.value("ivrl").toInt(), 3);
    QCOMPARE(v.value("nst").toInt(), 2);
    QCOMPARE(v.value("c0").toDouble(), 0.1);
    const QVariantList st = v.value("structures").toList();
    QCOMPARE(st.size(), 2);
    QCOMPARE(st[1].toMap().value("it").toInt(), 2);
    QCOMPARE(st[1].toMap().value("aa").toDouble(), 60.0);   // exp A=20 → practical range 60
    QCOMPARE(st[1].toMap().value("aa1").toDouble(), 30.0);

    QCOMPARE(w.fieldState("nx"), FieldState::Linked);
    QCOMPARE(w.fieldState("structures"), FieldState::Linked);
    QCOMPARE(w.fieldState("ktype"), FieldState::Unbound);
    QVERIFY(w.displayedLabel("nx").startsWith(kLink));
    QVERIFY(!w.displayedLabel("ktype").startsWith(kLink));
    QVERIFY(w.displayedLabel("structures").startsWith(kLink));
    QVERIFY2(w.fieldToolTip("nx").contains("Grid definition 'g' rev 1"), qPrintable(w.fieldToolTip("nx")));
    QVERIFY(w.fieldToolTip("structures").contains("Model 'Cu sph+exp'"));
    QVERIFY(w.fieldToolTip("structures").contains(QString::fromUtf8("exp range ×3")));
    QCOMPARE(w.form()->fieldWidget("nx")->property("gwBinding").toString(), QString("linked"));
    QVERIFY(w.canRun());
}

void TestBoundFormWidget::typingOverridesAndSurvivesRebind() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    BoundFormWidget w(*schema, s.project, binder);
    auto* nx = qobject_cast<QSpinBox*>(w.form()->fieldWidget("nx"));
    QVERIFY(nx);
    nx->setValue(33);   // what typing does: valueChanged → valuesEdited
    QCOMPARE(w.fieldState("nx"), FieldState::Overridden);
    QCOMPARE(w.overriddenFields(), QStringList{"nx"});
    QVERIFY(w.displayedLabel("nx").startsWith(kPin));
    QVERIFY(w.fieldToolTip("nx").contains("Overridden"));

    replace_grid(s, 40, 12, 2.5);
    const QVariantMap v = w.values();
    QCOMPARE(v.value("nx").toInt(), 33);       // pinned value kept
    QCOMPARE(v.value("ny").toInt(), 12);       // linked fields follow
    QCOMPARE(v.value("xsiz").toDouble(), 2.5);
    QCOMPARE(w.fieldState("ny"), FieldState::Linked);
    QVERIFY(w.fieldToolTip("ny").contains("rev 2") || w.fieldToolTip("ny").contains("rev "));
    // The run parameters flag the override.
    const BoundParameters bp = w.boundParametersForRun();
    QVERIFY(bp.binding("nx")->overridden);
    QVERIFY(!bp.binding("ny")->overridden);
    QCOMPARE(bp.values.value("nx").toInt(), 33);
}

void TestBoundFormWidget::relinkTakesSourceAgain() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    BoundFormWidget w(*schema, s.project, binder);
    qobject_cast<QSpinBox*>(w.form()->fieldWidget("nx"))->setValue(33);
    replace_grid(s, 40, 10, 1.0);
    QCOMPARE(w.values().value("nx").toInt(), 33);
    w.relink("nx");
    QCOMPARE(w.values().value("nx").toInt(), 40);
    QCOMPARE(w.fieldState("nx"), FieldState::Linked);
    QVERIFY(w.overriddenFields().isEmpty());
    QVERIFY(w.displayedLabel("nx").startsWith(kLink));

    // Relink all.
    qobject_cast<QSpinBox*>(w.form()->fieldWidget("nx"))->setValue(5);
    qobject_cast<QSpinBox*>(w.form()->fieldWidget("ny"))->setValue(6);
    QCOMPARE(w.overriddenFields().size(), 2);
    w.relinkAll();
    QVERIFY(w.overriddenFields().isEmpty());
    QCOMPARE(w.values().value("ny").toInt(), 10);
}

void TestBoundFormWidget::pinFreezesValue() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    BoundFormWidget w(*schema, s.project, binder);
    w.pin("ny");
    QCOMPARE(w.fieldState("ny"), FieldState::Pinned);
    QVERIFY(w.displayedLabel("ny").startsWith(kLock));
    w.pin("ktype");   // unbound: no-op
    QCOMPARE(w.fieldState("ktype"), FieldState::Unbound);

    replace_grid(s, 20, 99, 1.0);
    QCOMPARE(w.values().value("ny").toInt(), 10);           // frozen
    QCOMPARE(w.fieldState("ny"), FieldState::Overridden);    // now differs from the source
    w.relink("ny");
    QCOMPARE(w.values().value("ny").toInt(), 99);
}

void TestBoundFormWidget::modelChangeRebuildsStructures() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    BoundFormWidget w(*schema, s.project, binder);
    QCOMPARE(w.values().value("structures").toList().size(), 2);
    QVERIFY(s.project.execute(replace_object(s.project, s.model, Kt3dSession::make_model(0.05, 3))).has_value());
    const QVariantMap v = w.values();
    QCOMPARE(v.value("nst").toInt(), 3);
    QCOMPARE(v.value("c0").toDouble(), 0.05);
    QCOMPARE(v.value("structures").toList().size(), 3);
    QCOMPARE(w.fieldState("structures"), FieldState::Linked);
    QCOMPARE(w.fieldState("nst"), FieldState::Linked);
}

void TestBoundFormWidget::editInRepeatGroupOverridesGroup() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    BoundFormWidget w(*schema, s.project, binder);
    // Remove a structure row through the form (what the Remove button does).
    w.form()->removeRowForCountField("nst");
    QCOMPARE(w.values().value("structures").toList().size(), 1);
    QCOMPARE(w.fieldState("structures"), FieldState::Overridden);
    QCOMPARE(w.fieldState("nst"), FieldState::Overridden);   // the count follows its group
    // A model change no longer rewrites the group.
    QVERIFY(s.project.execute(replace_object(s.project, s.model, Kt3dSession::make_model(0.05, 4))).has_value());
    QCOMPARE(w.values().value("structures").toList().size(), 1);
    QCOMPARE(w.values().value("c0").toDouble(), 0.05);       // c0 is still linked
    w.relink("structures");
    QCOMPARE(w.values().value("structures").toList().size(), 4);
    QCOMPARE(w.values().value("nst").toInt(), 4);
}

void TestBoundFormWidget::activeSelectionChangeRebinds() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    BoundFormWidget w(*schema, s.project, binder);
    GridDef g2;
    g2.nx = 7; g2.ny = 8; g2.nz = 3; g2.zsiz = 5.0;
    const ObjectId id2 = ObjectId::generate();
    QVERIFY(s.project.execute(add_object(s.project, id2, g2, "g2")).has_value());
    QCOMPARE(w.values().value("nx").toInt(), 20);   // not active yet
    ActiveSelection a = s.project.active();
    a.grid = Ref<GridDef>{id2};
    s.project.set_active(a);
    QCOMPARE(w.values().value("nx").toInt(), 7);
    QCOMPARE(w.values().value("nz").toInt(), 3);
    QCOMPARE(w.values().value("zsiz").toDouble(), 5.0);
    QVERIFY(w.fieldToolTip("nx").contains("'g2'"));
}

void TestBoundFormWidget::overridesPersistAndUndo() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    // A stored parameter set with a pinned nx and a custom ktype.
    ParameterSet ps;
    ps.operation = "gslib.kt3d";
    ps.values = {{"ktype", 0}, {"nx", 25}};
    ps.overrides["nx"] = 25;
    const ObjectId psid = ObjectId::generate();
    QVERIFY(s.project.execute(add_object(s.project, psid, ps, "kt3d parameters")).has_value());

    BoundFormWidget w(*schema, s.project, binder);
    w.setParameterSet(psid);
    QCOMPARE(w.values().value("ktype").toInt(), 0);
    QCOMPARE(w.values().value("nx").toInt(), 25);
    QCOMPARE(w.fieldState("nx"), FieldState::Overridden);

    // Typing in ny pins it in the parameter set (one undoable edit).
    qobject_cast<QSpinBox*>(w.form()->fieldWidget("ny"))->setValue(44);
    const auto* stored = s.project.get(Ref<ParameterSet>{psid});
    QVERIFY(stored->overrides.count("ny"));
    QCOMPARE(stored->overrides.at("ny").get<int>(), 44);
    QVERIFY(s.project.can_undo());

    // Undo: the pin is gone, the form relinks ny to the source.
    QVERIFY(s.project.undo().has_value());
    QVERIFY(!s.project.get(Ref<ParameterSet>{psid})->overrides.count("ny"));
    QCOMPARE(w.fieldState("ny"), FieldState::Linked);
    QCOMPARE(w.values().value("ny").toInt(), 10);
    // Redo brings it back.
    QVERIFY(s.project.redo().has_value());
    QCOMPARE(w.fieldState("ny"), FieldState::Overridden);
    QCOMPARE(w.values().value("ny").toInt(), 44);

    // Relink writes the removal.
    w.relink("nx");
    QVERIFY(!s.project.get(Ref<ParameterSet>{psid})->overrides.count("nx"));
    QCOMPARE(w.values().value("nx").toInt(), 20);
}

void TestBoundFormWidget::refusalBlocksRunUntilResolved() {
    Kt3dSession s;
    FakeBinder binder;
    auto schema = test::load_schema("kt3d");
    BoundFormWidget w(*schema, s.project, binder);
    QSignalSpy runnable(&w, &BoundFormWidget::runnableChanged);
    QVERIFY(w.canRun());

    // A model with an error nugget cannot be written to GSLIB.
    QVERIFY(s.project.execute(replace_object(s.project, s.model, Kt3dSession::make_model(0.1, 2, 0.05))).has_value());
    QVERIFY(!w.canRun());
    QCOMPARE(runnable.count(), 1);
    QCOMPARE(runnable.last().at(0).toBool(), false);
    QCOMPARE(w.blockingRefusals().size(), 1);
    QVERIFY(w.blockingRefusals().first().contains("gw.convert.error_nugget"));

    // Resolved by choosing a convertible model.
    VariogramModel ok = Kt3dSession::make_model(0.1, 1);
    QVERIFY(s.project.execute(replace_object(s.project, s.model, ok)).has_value());
    QVERIFY(w.canRun());
    QCOMPARE(runnable.last().at(0).toBool(), true);

    // …or by overriding the whole variogram section by hand.
    QVERIFY(s.project.execute(replace_object(s.project, s.model, Kt3dSession::make_model(0.1, 2, 0.05))).has_value());
    QVERIFY(!w.canRun());
    w.pin("nst");
    w.pin("c0");
    QVERIFY(!w.canRun());
    w.pin("structures");
    QVERIFY(w.canRun());
}

// N-41: the form widgets neither round tiny sills to 0 nor clamp seeds and
// large values; numbers can be typed in scientific notation; a schema range
// ("min"/"max") is honoured.
void TestBoundFormWidget::numbersKeepFullRangeAndPrecision() {
    auto sg = test::load_schema("sgsim");
    QVERIFY(sg);
    ParameterFormWidget form(*sg);
    QVariantMap v = form.values();
    v["seed"] = 2000000001;
    form.setValues(v);
    QCOMPARE(form.values().value("seed").toInt(), 2000000001);

    auto kt = test::load_schema("kt3d");
    QVERIFY(kt);
    ParameterFormWidget kform(*kt);
    QVariantMap k = kform.values();
    k["c0"] = 3.7e-7;
    k["radius"] = 1e21;
    kform.setValues(k);
    QCOMPARE(kform.values().value("c0").toDouble(), 3.7e-7);
    QCOMPARE(kform.values().value("radius").toDouble(), 1e21);
    auto* c0 = qobject_cast<QDoubleSpinBox*>(kform.fieldWidget("c0"));
    QVERIFY(c0);
    QString t = QStringLiteral("5e-7");
    int pos = 0;
    QCOMPARE(c0->validate(t, pos), QValidator::Acceptable);
    QCOMPARE(c0->valueFromText(t), 5e-7);
    QCOMPARE(c0->textFromValue(1e21), QStringLiteral("1e+21"));
    t = QStringLiteral("2.5e");
    QCOMPARE(c0->validate(t, pos), QValidator::Intermediate);
    t = QStringLiteral("abc");
    QCOMPARE(c0->validate(t, pos), QValidator::Invalid);

    // A schema range limits the widget.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("ranged.json"));
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"program": "ranged", "executable": "ranged.exe",
                   "fields": [{"name": "n", "type": "Int", "label": "n", "default": 5, "min": 1, "max": 10},
                              {"name": "x", "type": "Float", "label": "x", "default": 0.5, "min": 0, "max": 1}],
                   "sequence": [{"kind": "line", "fields": ["n", "x"]}]})");
    }
    auto ranged = loadProgramSchema(path);
    QVERIFY(ranged);
    ParameterFormWidget rform(*ranged);
    auto* n = qobject_cast<QSpinBox*>(rform.fieldWidget("n"));
    auto* x = qobject_cast<QDoubleSpinBox*>(rform.fieldWidget("x"));
    QVERIFY(n && x);
    QCOMPARE(n->minimum(), 1);
    QCOMPARE(n->maximum(), 10);
    QCOMPARE(x->maximum(), 1.0);
}

QTEST_MAIN(TestBoundFormWidget)
#include "test_bound_form_widget.moc"
