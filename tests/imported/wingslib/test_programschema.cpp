#include <QtTest/QtTest>
#include "core/ProgramSchema.h"

class TestProgramSchema : public QObject {
    Q_OBJECT
private slots:
    void loadsAddcoordSchema();
    void reportsErrorOnMissingFile();
    void defaultsInvocationToArgv();
    void parsesExplicitStdinInvocation();
    void optionsAndHelpDefaultToEmptyWhenAbsent();
    void parsesOptionsAndHelpWhenPresent();
};

void TestProgramSchema::loadsAddcoordSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("addcoord"));
    QCOMPARE(schema->executable, QStringLiteral("addcoord"));
    QCOMPARE(schema->title, QStringLiteral("ADDCOORD"));
    QCOMPARE(schema->fields.size(), 12);
    QCOMPARE(schema->fields[0].name, QStringLiteral("datafile"));
    QCOMPARE(schema->fields[0].type, FieldType::FilePath);
    QCOMPARE(schema->fields[0].label, QStringLiteral("file with data"));
    QCOMPARE(schema->fields[0].defaultValue.toString(), QStringLiteral("addcoord.dat"));
    QCOMPARE(schema->fields[4].name, QStringLiteral("xmn"));
    QCOMPARE(schema->fields[4].type, FieldType::Float);
    QCOMPARE(schema->fields[4].defaultValue.toDouble(), 2.5);
    QCOMPARE(schema->sequence.size(), 6);
    QCOMPARE(schema->sequence[3].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[3].lineFields, (QVector<QString>{"nx", "xmn", "xsiz"}));
}

void TestProgramSchema::reportsErrorOnMissingFile() {
    QString error;
    auto schema = loadProgramSchema("does/not/exist.json", &error);
    QVERIFY(!schema.has_value());
    QVERIFY(!error.isEmpty());
}

void TestProgramSchema::defaultsInvocationToArgv() {
    // addcoord.json has no "invocation" key (addcoord.f calls getarg(1,...)
    // so it takes its .par filename as a CLI argument) — confirm the
    // absent-key default is Argv, so all pre-existing schema JSON files
    // need zero changes.
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->invocation, InvocationMode::Argv);
}

void TestProgramSchema::parsesExplicitStdinInvocation() {
    // anneal.json is explicitly marked "invocation": "stdin" (anneal.f has
    // no getarg call — it prompts and reads the .par filename from stdin).
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/anneal.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->invocation, InvocationMode::Stdin);
}

void TestProgramSchema::optionsAndHelpDefaultToEmptyWhenAbsent() {
    // addcoord.json has no "options"/"help" keys on any field -- confirm the
    // absent-key default is empty for both, so every pre-existing schema
    // JSON file (every field on every schema this feature doesn't touch)
    // needs zero changes and renders identically to before this feature.
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    for (const ParameterField &f : schema->fields) {
        QVERIFY2(f.options.isEmpty(), qPrintable(f.name));
        QVERIFY2(f.help.isEmpty(), qPrintable(f.name));
    }
}

void TestProgramSchema::parsesOptionsAndHelpWhenPresent() {
    // kt3d.json's "ktype" field opts into both "options" and "help" (Part 1/
    // Part 2 of the enum-field-and-tooltips feature) -- verify the parsed
    // values/labels match kt3d.f's own valid ktype range (0-3, no
    // collocated cosimulation) and that help text is non-empty.
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kt3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    const ParameterField *ktype = nullptr;
    for (const ParameterField &f : schema->fields)
        if (f.name == "ktype") ktype = &f;
    QVERIFY(ktype != nullptr);

    QVERIFY(!ktype->help.isEmpty());
    QCOMPARE(ktype->options.size(), 4);
    QCOMPARE(ktype->options[0].value, 0);
    QCOMPARE(ktype->options[0].label, QStringLiteral("0: Simple Kriging (SK)"));
    QCOMPARE(ktype->options[1].value, 1);
    QCOMPARE(ktype->options[1].label, QStringLiteral("1: Ordinary Kriging (OK)"));
    QCOMPARE(ktype->options[2].value, 2);
    QCOMPARE(ktype->options[2].label, QStringLiteral("2: Non-stationary SK (LVM)"));
    QCOMPARE(ktype->options[3].value, 3);
    QCOMPARE(ktype->options[3].label, QStringLiteral("3: External Drift"));

    // A field with no "options" key on the SAME schema (kt3d.json's own
    // "koption") still parses to an empty vector -- options is opt-in
    // per-field, not per-schema.
    const ParameterField *koption = nullptr;
    for (const ParameterField &f : schema->fields)
        if (f.name == "koption") koption = &f;
    QVERIFY(koption != nullptr);
    QVERIFY(koption->options.isEmpty());
}

QTEST_MAIN(TestProgramSchema)
#include "test_programschema.moc"
