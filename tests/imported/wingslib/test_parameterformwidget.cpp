#include <QtTest/QtTest>
#include <QComboBox>
#include <QSpinBox>
#include "core/ProgramSchema.h"
#include "gui/ParameterFormWidget.h"

class TestParameterFormWidget : public QObject {
    Q_OBJECT
private slots:
    void buildsOneWidgetPerFieldAndRoundTripsValues();
    void setValuesIsToleriantOfExtraKeysAndMissingFields();
    void optionsFieldRendersAsComboBoxAndRoundTripsValues();
    void fieldWithoutOptionsStillRendersAsSpinBox();
    void helpTextBecomesWidgetTooltip();
};

void TestParameterFormWidget::buildsOneWidgetPerFieldAndRoundTripsValues() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);
    QCOMPARE(form.fieldWidgetCount(), 12);

    QVariantMap defaults = form.values();
    QCOMPARE(defaults["datafile"].toString(), QStringLiteral("addcoord.dat"));
    QCOMPARE(defaults["nx"].toInt(), 10);
    QCOMPARE(defaults["xmn"].toDouble(), 2.5);

    QVariantMap newValues = defaults;
    newValues["nx"] = 4;
    newValues["xmn"] = 5.0;
    newValues["datafile"] = "custom.dat";
    form.setValues(newValues);

    QVariantMap roundTripped = form.values();
    QCOMPARE(roundTripped["nx"].toInt(), 4);
    QCOMPARE(roundTripped["xmn"].toDouble(), 5.0);
    QCOMPARE(roundTripped["datafile"].toString(), QStringLiteral("custom.dat"));
}

void TestParameterFormWidget::setValuesIsToleriantOfExtraKeysAndMissingFields() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);

    // Capture default values before setValues call
    QVariantMap defaults = form.values();
    const int defaultNx = defaults["nx"].toInt();
    const double defaultXmn = defaults["xmn"].toDouble();

    // Create a map with only one field set (nx), plus an extra key not in schema
    QVariantMap partialValues;
    partialValues["nx"] = 7;                          // Set this field
    partialValues["notARealField"] = "extra_value";  // Extra key not in schema
    // Intentionally omit other fields like "xmn", "datafile", etc.

    // Call setValues with partial map (should not crash and should tolerate extra keys)
    form.setValues(partialValues);

    // Verify: the field we set should have changed
    QVariantMap afterSet = form.values();
    QCOMPARE(afterSet["nx"].toInt(), 7);

    // Verify: fields we didn't set should remain at their prior values
    QCOMPARE(afterSet["xmn"].toDouble(), defaultXmn);
}

void TestParameterFormWidget::optionsFieldRendersAsComboBoxAndRoundTripsValues() {
    // kt3d.json's "ktype" field carries an "options" list -- confirm it
    // renders as a QComboBox (not a QSpinBox), that selecting an option and
    // calling values() produces the correct integer, and that setValues()
    // correctly pre-selects the matching combo item for a given integer.
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kt3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);

    auto *combo = qobject_cast<QComboBox*>(form.fieldWidget("ktype"));
    QVERIFY(combo != nullptr);
    QVERIFY(qobject_cast<QSpinBox*>(form.fieldWidget("ktype")) == nullptr);
    QCOMPARE(combo->count(), 4);

    // Default value (1 = Ordinary Kriging) must be pre-selected at construction.
    QCOMPARE(combo->currentData().toInt(), 1);
    QCOMPARE(form.values()["ktype"].toInt(), 1);

    // Selecting a different option (by combo index, as a user click would)
    // must produce the corresponding coded integer via values().
    int idxForLvm = combo->findData(2);
    QVERIFY(idxForLvm >= 0);
    combo->setCurrentIndex(idxForLvm);
    QCOMPARE(form.values()["ktype"].toInt(), 2);

    // setValues() with a raw integer must pre-select the matching combo item.
    QVariantMap values = form.values();
    values["ktype"] = 3;
    form.setValues(values);
    QCOMPARE(combo->currentData().toInt(), 3);
    QCOMPARE(combo->currentText(), QStringLiteral("3: External Drift"));
    QCOMPARE(form.values()["ktype"].toInt(), 3);
}

void TestParameterFormWidget::fieldWithoutOptionsStillRendersAsSpinBox() {
    // kt3d.json's "koption" field has no "options" list -- confirm it still
    // renders as a plain QSpinBox, exactly as every Int field did before
    // this feature existed (zero behavior change for non-opted-in fields).
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kt3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);

    QVERIFY(qobject_cast<QSpinBox*>(form.fieldWidget("koption")) != nullptr);
    QVERIFY(qobject_cast<QComboBox*>(form.fieldWidget("koption")) == nullptr);
}

void TestParameterFormWidget::helpTextBecomesWidgetTooltip() {
    // kt3d.json's "ktype" (options+help) and "iextv" (help only, plain
    // QSpinBox) both carry "help" text -- confirm it becomes the widget's
    // tooltip for both widget types. "datafl" carries no "help" -- confirm
    // its tooltip stays empty (no behavior change for non-opted-in fields).
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kt3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    ParameterFormWidget form(*schema);

    QWidget *ktypeWidget = form.fieldWidget("ktype");
    QVERIFY(ktypeWidget != nullptr);
    QVERIFY(!ktypeWidget->toolTip().isEmpty());

    QWidget *iextvWidget = form.fieldWidget("iextv");
    QVERIFY(iextvWidget != nullptr);
    QVERIFY(qobject_cast<QSpinBox*>(iextvWidget) != nullptr);
    QVERIFY(!iextvWidget->toolTip().isEmpty());

    QWidget *dataflWidget = form.fieldWidget("datafl");
    QVERIFY(dataflWidget != nullptr);
    QVERIFY(dataflWidget->toolTip().isEmpty());
}

QTEST_MAIN(TestParameterFormWidget)
#include "test_parameterformwidget.moc"
