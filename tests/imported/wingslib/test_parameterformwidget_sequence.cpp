#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QGroupBox>
#include <QPushButton>
#include <QLineEdit>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"
#include "gui/ParameterFormWidget.h"

class TestParameterFormWidgetSequence : public QObject {
    Q_OBJECT
private slots:
    void rendersCountedListAndRepeatGroupWithCorrectRowCounts();
    void derivesCountFromActualRowCountNotFromInputCountField();
    void formRoundTripsNestedRepeatGroupWithDifferingStructureCounts();
    void addButtonClickSynchronizesRowCountsAcrossListsSharingCountField();
    void removingNestedRepeatGroupRowSynchronouslyDestroysItsNestedButtons();
    void filePathFieldsGetASiblingBrowseButtonWithoutDisturbingValues();
};

void TestParameterFormWidgetSequence::rendersCountedListAndRepeatGroupWithCorrectRowCounts() {
    ProgramSchema schema;
    schema.program = "synthetic";
    schema.executable = "synthetic";
    schema.title = "SYNTHETIC";
    schema.fields = {{"n", FieldType::Int, "count", 3}};

    SequenceEntry nLine; nLine.kind = SequenceKind::Line; nLine.lineFields = {"n"};
    SequenceEntry countedList;
    countedList.kind = SequenceKind::CountedList;
    countedList.countedListName = "values";
    countedList.countField = "n";
    countedList.itemType = FieldType::Float;
    countedList.itemLabel = "values";
    schema.sequence = {nLine, countedList};

    QVariantMap initial;
    initial["n"] = 3;
    initial["values"] = QVariantList{1.0, 2.0, 3.0};

    ParameterFormWidget form(schema);
    form.setValues(initial);

    QVariantMap result = form.values();
    QVariantList resultValues = result["values"].toList();
    QCOMPARE(resultValues.size(), 3);
    QCOMPARE(resultValues[0].toDouble(), 1.0);
    QCOMPARE(resultValues[2].toDouble(), 3.0);
}

// Regression guard for the actual requirement of Task 4: values() must
// derive a bound count field (e.g. "n") from the ACTUAL number of rows in
// its CountedList/RepeatGroup, not merely echo back whatever value is
// currently sitting in the count field's own (disabled) spinbox.
//
// Those two behaviors produce identical results in every scenario where
// the spinbox and the real row count already agree -- and syncCountFieldWidget
// re-syncs the spinbox to the row count on every add/remove, so naively
// setting a mismatched "n" via setValues() before the list is resized gets
// silently corrected by the time setValues() returns, masking the bug.
//
// To force a genuine, persistent divergence we place the CountedList entry
// *before* its bound count field's Line entry in schema.sequence.
// setValues() processes entries in sequence order: it first resizes the row
// list to match the incoming "values" list (which, via
// syncCountFieldWidget, drives the spinbox to the real row count), and only
// afterward processes the "n" Line entry, which writes the stale/mismatched
// input value directly into the spinbox -- bypassing syncCountFieldWidget
// entirely. After setValues() returns, the spinbox holds 5 while there are
// genuinely only 3 rows. A correct values() must report 3 (derived from the
// row count); an implementation that regressed to spinBox->value() would
// wrongly report 5.
void TestParameterFormWidgetSequence::derivesCountFromActualRowCountNotFromInputCountField() {
    ProgramSchema schema;
    schema.program = "synthetic";
    schema.executable = "synthetic";
    schema.title = "SYNTHETIC";
    schema.fields = {{"n", FieldType::Int, "count", 0}};

    SequenceEntry countedList;
    countedList.kind = SequenceKind::CountedList;
    countedList.countedListName = "values";
    countedList.countField = "n";
    countedList.itemType = FieldType::Float;
    countedList.itemLabel = "values";

    SequenceEntry nLine; nLine.kind = SequenceKind::Line; nLine.lineFields = {"n"};

    // CountedList entry precedes the count field's own Line entry so that
    // setValues()'s in-order processing exposes any spinbox/row-count
    // divergence instead of masking it (see comment above).
    schema.sequence = {countedList, nLine};

    QVariantMap initial;
    initial["n"] = 5;                                 // stale/mismatched count-field input
    initial["values"] = QVariantList{1.0, 2.0, 3.0};   // actual list has 3 items

    ParameterFormWidget form(schema);
    form.setValues(initial);

    QVariantMap result = form.values();

    // The list is resized to the incoming list's real length (3), not to
    // the stated "n" (5).
    QCOMPARE(result["values"].toList().size(), 3);

    // The derived count must reflect the real row count (3), not the
    // stale count-field input (5) that a spinbox-echoing implementation
    // would wrongly return.
    QCOMPARE(result["n"].toInt(), 3);
}

// Bug 1 (nested itemSequence silently dropped): builds a real
// ParameterFormWidget for schemas/ik3d.json, sets its "thresholds" repeat
// group (countField "ncut") to two rows with DIFFERING nested "structures"
// counts (2 then 1) -- mirroring the exact scenario
// TestSchemaIk3d::roundTripsNestedRepeatGroupWithDifferingNst already proves
// works at the engine (ParFile) level, but exercised through the WIDGET this
// time. Before the fix, addRepeatGroupRow/values() had zero handling for
// entry.itemSequence: the nested "structures" list would never be built or
// read back, so a form-driven Run would write zero variogram-structure
// lines per threshold regardless of "nst". Using DIFFERING structure counts
// per threshold (not the same count everywhere, which p5a2.par's own demo
// data uses and would mask the bug) is the crux of proving genuine nesting,
// not a flat approximation.
void TestParameterFormWidgetSequence::formRoundTripsNestedRepeatGroupWithDifferingStructureCounts() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ik3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);

    // Start from the form's own defaults (already a complete map for every
    // scalar field) and override only what this test cares about.
    QVariantMap values = form.values();
    values["ncut"] = 2;
    values["thres"] = QVariantList{0.5, 1.0};
    values["gcdf"] = QVariantList{0.3, 0.7};

    QVariantList structures1;
    structures1 << QVariantMap{{"it", 1}, {"cc", 0.5}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                {"aa", 10.0}, {"aa1", 10.0}, {"aa2", 10.0}}
                << QVariantMap{{"it", 2}, {"cc", 0.35}, {"ang1", 45.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                {"aa", 25.0}, {"aa1", 15.0}, {"aa2", 20.0}};
    QVariantList structures2;
    structures2 << QVariantMap{{"it", 1}, {"cc", 0.9}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                {"aa", 30.0}, {"aa1", 30.0}, {"aa2", 30.0}};

    QVariantList thresholds;
    thresholds << QVariantMap{{"nst", 2}, {"c0", 0.15}, {"structures", structures1}}
               << QVariantMap{{"nst", 1}, {"c0", 0.10}, {"structures", structures2}};
    values["thresholds"] = thresholds;

    form.setValues(values);

    // Assert the nested list survived the WIDGET round trip before even
    // touching writeParFile/readParFile -- this is the direct assertion
    // that addRepeatGroupRow/setScopeValues/scopeValues now recurse into
    // itemSequence instead of silently dropping it.
    QVariantMap extracted = form.values();
    QVariantList extractedThresholds = extracted["thresholds"].toList();
    QCOMPARE(extractedThresholds.size(), 2);
    QVariantList extractedStructures1 = extractedThresholds[0].toMap()["structures"].toList();
    QVariantList extractedStructures2 = extractedThresholds[1].toMap()["structures"].toList();
    QVERIFY2(!extractedStructures1.isEmpty(), "nested 'structures' list must not be empty (Bug 1)");
    QCOMPARE(extractedStructures1.size(), 2);
    QCOMPARE(extractedStructures2.size(), 1);

    // Now round-trip through the real engine (writeParFile/readParFile) to
    // prove the widget's output is byte-compatible with what ParFile.cpp
    // expects to read back -- the actual end-to-end scenario a user hits by
    // clicking Run on ik3d.json's default form.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("ik3d.par");
    QVERIFY2(writeParFile(*schema, extracted, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ncut"].toInt(), 2);
    QVariantList readThresholds = (*readBack)["thresholds"].toList();
    QCOMPARE(readThresholds.size(), 2);

    QVariantMap t0 = readThresholds[0].toMap();
    QCOMPARE(t0["nst"].toInt(), 2);
    QCOMPARE(t0["c0"].toDouble(), 0.15);
    QVariantList s0 = t0["structures"].toList();
    QCOMPARE(s0.size(), 2);
    QCOMPARE(s0[0].toMap()["it"].toInt(), 1);
    QCOMPARE(s0[0].toMap()["aa"].toDouble(), 10.0);
    QCOMPARE(s0[1].toMap()["it"].toInt(), 2);
    QCOMPARE(s0[1].toMap()["ang1"].toDouble(), 45.0);
    QCOMPARE(s0[1].toMap()["aa"].toDouble(), 25.0);

    QVariantMap t1 = readThresholds[1].toMap();
    QCOMPARE(t1["nst"].toInt(), 1);
    QCOMPARE(t1["c0"].toDouble(), 0.10);
    QVariantList s1 = t1["structures"].toList();
    QCOMPARE(s1.size(), 1);
    QCOMPARE(s1[0].toMap()["it"].toInt(), 1);
    QCOMPARE(s1[0].toMap()["cc"].toDouble(), 0.9);
    QCOMPARE(s1[0].toMap()["aa"].toDouble(), 30.0);
}

// Bug 2 (lists sharing one countField diverge): schemas/ik3d.json binds
// THREE independent entries to countField "ncut" -- the "thres" and "gcdf"
// CountedLists and the "thresholds" RepeatGroup. Before the fix, each had
// its own independent Add/Remove buttons and m_countFieldOwner kept only
// the LAST-registered owner, so clicking one list's Add button grew that
// list alone while its siblings silently stayed behind.
//
// This test finds "thres"'s REAL "Add" QPushButton in the live widget tree
// and drives it with QTest::mouseClick -- exercising the actual
// button-click wiring path (not just the underlying synchronized function
// directly) -- then asserts all three lists' row counts moved together and
// that values()'s derived "ncut" matches every one of them. Repeats for
// Remove.
void TestParameterFormWidgetSequence::addButtonClickSynchronizesRowCountsAcrossListsSharingCountField() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ik3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);

    // ik3d.json's default ncut is 5, so all three ncut-bound entries start
    // with 5 rows each.
    QVariantMap before = form.values();
    QCOMPARE(before["thres"].toList().size(), 5);
    QCOMPARE(before["gcdf"].toList().size(), 5);
    QCOMPARE(before["thresholds"].toList().size(), 5);
    QCOMPARE(before["ncut"].toInt(), 5);

    // Locate the "thres" CountedList's own QGroupBox (titled with its
    // itemLabel, "thresholds / categories" per ik3d.json) and its "Add"
    // button within it.
    QGroupBox *thresBox = nullptr;
    for (QGroupBox *box : form.findChildren<QGroupBox*>()) {
        if (box->title() == QStringLiteral("thresholds / categories")) {
            thresBox = box;
            break;
        }
    }
    QVERIFY2(thresBox != nullptr, "could not find the 'thres' CountedList's QGroupBox");

    QPushButton *addButton = nullptr;
    for (QPushButton *btn : thresBox->findChildren<QPushButton*>()) {
        if (btn->text() == QStringLiteral("Add")) {
            addButton = btn;
            break;
        }
    }
    QVERIFY2(addButton != nullptr, "could not find 'thres's Add button");

    // Click ONLY "thres"'s Add button.
    QTest::mouseClick(addButton, Qt::LeftButton);

    QVariantMap afterAdd = form.values();
    QCOMPARE(afterAdd["thres"].toList().size(), 6);
    QCOMPARE(afterAdd["gcdf"].toList().size(), 6);
    QCOMPARE(afterAdd["thresholds"].toList().size(), 6);
    QCOMPARE(afterAdd["ncut"].toInt(), 6);

    QPushButton *removeButton = nullptr;
    for (QPushButton *btn : thresBox->findChildren<QPushButton*>()) {
        if (btn->text() == QStringLiteral("Remove")) {
            removeButton = btn;
            break;
        }
    }
    QVERIFY2(removeButton != nullptr, "could not find 'thres's Remove button");

    QTest::mouseClick(removeButton, Qt::LeftButton);

    QVariantMap afterRemove = form.values();
    QCOMPARE(afterRemove["thres"].toList().size(), 5);
    QCOMPARE(afterRemove["gcdf"].toList().size(), 5);
    QCOMPARE(afterRemove["thresholds"].toList().size(), 5);
    QCOMPARE(afterRemove["ncut"].toInt(), 5);
}

// Regression test for a review-caught hazard: removing an outer nested
// RepeatGroup row used to schedule the row container's deletion via
// deleteLater(), leaving its inner "structures" Add/Remove buttons alive
// and clickable (with a dangling RowScope*) until the next event-loop
// iteration. The fix deletes the container synchronously instead. This
// test proves the nested buttons are genuinely gone immediately after
// removal, not merely detached/pending deletion.
void TestParameterFormWidgetSequence::removingNestedRepeatGroupRowSynchronouslyDestroysItsNestedButtons() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ik3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);

    // ik3d.json defaults to ncut=5: 5 "thresholds" rows, each containing
    // its own nested "structures" repeatGroup with its own Add/Remove
    // button pair -- 10 nested buttons total, on top of the outer
    // ncut-bound groups' own buttons.
    int buttonCountBefore = form.findChildren<QPushButton*>().size();

    QGroupBox *thresholdsBox = nullptr;
    for (QGroupBox *box : form.findChildren<QGroupBox*>()) {
        if (box->title() == QStringLiteral("thresholds")) {
            thresholdsBox = box;
            break;
        }
    }
    QVERIFY2(thresholdsBox != nullptr, "could not find the outer 'thresholds' RepeatGroup's QGroupBox");

    QPushButton *removeButton = nullptr;
    for (QPushButton *btn : thresholdsBox->findChildren<QPushButton*>()) {
        if (btn->text() == QStringLiteral("Remove") && btn->parent() == thresholdsBox) {
            removeButton = btn;
            break;
        }
    }
    QVERIFY2(removeButton != nullptr, "could not find the outer 'thresholds' group's own Remove button");

    QTest::mouseClick(removeButton, Qt::LeftButton);

    // The removed row's own nested "structures" Add+Remove pair must be
    // gone immediately -- not merely scheduled for deletion -- so the
    // total live QPushButton count drops by exactly 2 right after the
    // click returns, with no event-loop spin required.
    int buttonCountAfter = form.findChildren<QPushButton*>().size();
    QCOMPARE(buttonCountAfter, buttonCountBefore - 2);

    QCOMPARE(form.values()["thresholds"].toList().size(), 4);
}

// Structural (non-modal-safe) coverage for the FilePath browse-button
// feature: QFileDialog is modal and would block a headless/offscreen test
// run if actually triggered, so this test never clicks the "..." button --
// it only proves the button exists, sits alongside the right QLineEdit
// inside a shared container, and that the underlying QLineEdit object
// identity (and therefore values()/setValues() round-tripping) is
// undisturbed by being wrapped in that container.
void TestParameterFormWidgetSequence::filePathFieldsGetASiblingBrowseButtonWithoutDisturbingValues() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/declus.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);

    // declus.json's three FilePath fields ("datafl", "sumfile", "outfile")
    // each have a distinct default text, letting the test find each one's
    // QLineEdit unambiguously without any access to private bookkeeping.
    QMap<QString, QString> expectedDefaults = {
        {"datafl", "cluster.dat"},
        {"sumfile", "declus.sum"},
        {"outfile", "declus.out"},
    };

    for (auto it = expectedDefaults.constBegin(); it != expectedDefaults.constEnd(); ++it) {
        const QString &fieldName = it.key();
        const QString &defaultText = it.value();

        QLineEdit *lineEdit = nullptr;
        for (QLineEdit *edit : form.findChildren<QLineEdit*>()) {
            if (edit->text() == defaultText) {
                lineEdit = edit;
                break;
            }
        }
        QVERIFY2(lineEdit != nullptr,
                 qPrintable(QStringLiteral("could not find QLineEdit for field '%1'").arg(fieldName)));

        QWidget *container = lineEdit->parentWidget();
        QVERIFY2(container != nullptr, "FilePath QLineEdit must have a parent container widget");

        QPushButton *browseButton = nullptr;
        for (QPushButton *btn : container->findChildren<QPushButton*>()) {
            if (btn->text() == QStringLiteral("…")) {
                browseButton = btn;
                break;
            }
        }
        QVERIFY2(browseButton != nullptr,
                 qPrintable(QStringLiteral("no '...' browse button found alongside field '%1'").arg(fieldName)));
        QVERIFY(browseButton->isEnabled());
        // The button must be a direct sibling of the line edit within the
        // SAME small container, not merely somewhere else in the form.
        QCOMPARE(browseButton->parentWidget(), container);
    }

    // Plain String fields must NOT get a browse button -- only FilePath
    // does. declus.json has no String fields, so a tiny synthetic schema
    // proves the distinction directly.
    ProgramSchema stringSchema;
    stringSchema.program = "synthetic_string";
    stringSchema.executable = "synthetic_string";
    stringSchema.title = "SYNTHETIC_STRING";
    stringSchema.fields = {{"label", FieldType::String, "a label", QVariant(QStringLiteral("hello"))}};
    SequenceEntry labelLine; labelLine.kind = SequenceKind::Line; labelLine.lineFields = {"label"};
    stringSchema.sequence = {labelLine};

    ParameterFormWidget stringForm(stringSchema);
    QCOMPARE(stringForm.findChildren<QPushButton*>().size(), 0);

    // Confirm values()/setValues() still round-trip correctly through the
    // SAME QLineEdit objects for FilePath fields after wrapping them in a
    // container -- the identity the button's placement must not disturb.
    QVariantMap values;
    values["datafl"] = QStringLiteral("newdata.dat");
    values["sumfile"] = QStringLiteral("newsum.sum");
    values["outfile"] = QStringLiteral("newout.out");
    values["icolx"] = 1; values["icoly"] = 2; values["icolz"] = 0; values["icolvr"] = 3;
    values["tmin"] = -1e21; values["tmax"] = 1e21;
    values["anisy"] = 1.0; values["anisz"] = 1.0;
    values["iminmax"] = 0; values["ncell"] = 50; values["cellmin"] = 1.0; values["cellmax"] = 25.0;
    values["noff"] = 5;

    form.setValues(values);
    QVariantMap result = form.values();
    QCOMPARE(result["datafl"].toString(), QStringLiteral("newdata.dat"));
    QCOMPARE(result["sumfile"].toString(), QStringLiteral("newsum.sum"));
    QCOMPARE(result["outfile"].toString(), QStringLiteral("newout.out"));
}

QTEST_MAIN(TestParameterFormWidgetSequence)
#include "test_parameterformwidget_sequence.moc"
