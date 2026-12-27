// Workbench tests for the WinGslib schema loader (geostat-workbench, WS3):
//  - loadProgramSchema keeps the "backend" and "bindings" extensions
//    (docs/schema-grammar.md section 1) and accepts native schemas without an
//    executable;
//  - every shipped schema loads and carries a bindings block;
//  - the 8 schemas written for the Workbench (dual3d, newcokb3d, dssim,
//    iksim, fluvsim, addcoord2, backtr2, postsim2) round-trip their reference
//    .par and, where the executable is available, run it.
#include <QtTest/QtTest>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include "core/ParFile.h"
#include "core/ProcessRunner.h"
#include "core/ProgramSchema.h"

namespace {

struct NewSchema {
    const char *program;
    const char *smokePar;   // reference .par in third_party/gslib/smoke_test, or "" = schema defaults
    const char *output;     // output field checked after a live run
};

// fluvsim's smoke .par keeps an extra token the program ignores; the others
// either have a smoke .par or run from their schema defaults.
const NewSchema kNewSchemas[] = {
    {"dual3d", "dual3d.par", "outfl"},
    {"newcokb3d", "newcokb3d.par", "outfl"},
    {"dssim", "dssim.par", "outfl"},
    {"iksim", "iksim.par", "ikoutfl"},
    {"fluvsim", "fluvsim.par", "outfl"},
    {"addcoord2", "", "outfile"},
    {"backtr2", "", "outfile"},
    {"postsim2", "", "outfile"},
};

QString executablePath(const QString &program) {
#ifdef Q_OS_WIN
    return QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/" + program + ".exe";
#else
    return QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/" + program;
#endif
}

QVariantMap defaultValues(const ProgramSchema &schema) {
    QVariantMap values;
    for (const ParameterField &f : schema.fields)
        values.insert(f.name, f.defaultValue);
    return values;
}

bool writeText(const QString &path, const QByteArray &text) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(text) == text.size();
}

bool copyDirFiles(const QString &from, const QString &to) {
    QDir src(from);
    for (const QString &name : src.entryList(QDir::Files)) {
        if (!QFile::copy(src.filePath(name), QDir(to).filePath(name)))
            return false;
    }
    return true;
}

}  // namespace

class TestProgramSchemaGw : public QObject {
    Q_OBJECT
private slots:
    void keepsBackendAndBindings();
    void nativeSchemaNeedsNoExecutable();
    void gslibSchemaStillNeedsExecutable();
    void rejectsUnknownBackend();
    void rejectsNonObjectBindings();
    void everyShippedSchemaHasBindings();
    void newSchemasRoundTrip_data();
    void newSchemasRoundTrip();
    void newSchemasRunLive_data();
    void newSchemasRunLive();
};

void TestProgramSchemaGw::keepsBackendAndBindings() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kt3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->backend, QStringLiteral("gslib"));
    QVERIFY(!schema->bindings.isEmpty());
    QCOMPARE(schema->bindings.value("data").toObject().value("file").toString(), QStringLiteral("datafl"));
    QCOMPARE(schema->bindings.value("variogram").toObject().value("shape").toString(),
             QStringLiteral("gslib3d-2line"));
    const QJsonArray outputs = schema->bindings.value("outputs").toArray();
    QVERIFY(!outputs.isEmpty());
    QCOMPARE(outputs.first().toObject().value("field").toString(), QStringLiteral("outfile"));
}

void TestProgramSchemaGw::nativeSchemaNeedsNoExecutable() {
    QTemporaryDir dir;
    const QString path = dir.filePath("declus.cell.json");
    QVERIFY(writeText(path, R"({"program": "declus.cell", "title": "Cell declustering",
        "backend": "native",
        "fields": [{"name": "datafl", "type": "FilePath", "label": "data", "default": "d.dat"},
                   {"name": "icolvr", "type": "Int", "label": "variable", "default": 3}],
        "bindings": {"data": {"file": "datafl", "variables": ["icolvr"]}}})"));
    QString error;
    auto schema = loadProgramSchema(path, &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("declus.cell"));
    QCOMPARE(schema->backend, QStringLiteral("native"));
    QVERIFY(schema->executable.isEmpty());
    QVERIFY(schema->sequence.isEmpty());
    QCOMPARE(schema->fields.size(), 2);
    QCOMPARE(schema->bindings.value("data").toObject().value("variables").toArray().first().toString(),
             QStringLiteral("icolvr"));
}

void TestProgramSchemaGw::gslibSchemaStillNeedsExecutable() {
    QTemporaryDir dir;
    const QString path = dir.filePath("x.json");
    QVERIFY(writeText(path, R"({"program": "x", "title": "X", "fields": [], "sequence": []})"));
    QString error;
    QVERIFY(!loadProgramSchema(path, &error).has_value());
    QVERIFY(error.contains("executable"));
}

void TestProgramSchemaGw::rejectsUnknownBackend() {
    QTemporaryDir dir;
    const QString path = dir.filePath("x.json");
    QVERIFY(writeText(path, R"({"program": "x", "executable": "x", "backend": "python",
                                "fields": [], "sequence": []})"));
    QString error;
    QVERIFY(!loadProgramSchema(path, &error).has_value());
    QVERIFY(error.contains("backend"));
}

void TestProgramSchemaGw::rejectsNonObjectBindings() {
    QTemporaryDir dir;
    const QString path = dir.filePath("x.json");
    QVERIFY(writeText(path, R"({"program": "x", "executable": "x", "bindings": [1, 2],
                                "fields": [], "sequence": []})"));
    QString error;
    QVERIFY(!loadProgramSchema(path, &error).has_value());
    QVERIFY(error.contains("bindings"));
}

void TestProgramSchemaGw::everyShippedSchemaHasBindings() {
    QDir dir(WINGSLIB_SCHEMAS_DIR);
    const QStringList files = dir.entryList({"*.json"}, QDir::Files, QDir::Name);
    QVERIFY(files.size() >= 58);
    for (const QString &name : files) {
        QString error;
        auto schema = loadProgramSchema(dir.filePath(name), &error);
        QVERIFY2(schema.has_value(), qPrintable(name + ": " + error));
        QVERIFY2(schema->program + ".json" == name, qPrintable(name));
        QCOMPARE(schema->backend, QStringLiteral("gslib"));
        QVERIFY2(!schema->bindings.isEmpty(), qPrintable(name + ": no bindings block"));
        QVERIFY2(!schema->sequence.isEmpty(), qPrintable(name + ": no sequence"));
    }
}

void TestProgramSchemaGw::newSchemasRoundTrip_data() {
    QTest::addColumn<QString>("program");
    QTest::addColumn<QString>("smokePar");
    for (const NewSchema &s : kNewSchemas)
        QTest::newRow(s.program) << QString(s.program) << QString(s.smokePar);
}

void TestProgramSchemaGw::newSchemasRoundTrip() {
    QFETCH(QString, program);
    QFETCH(QString, smokePar);
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/" + program + ".json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->executable, program);

    QVariantMap values;
    if (smokePar.isEmpty()) {
        values = defaultValues(*schema);
    } else {
        auto read = readParFile(*schema, QString(WINGSLIB_GSLIB_SMOKE_DIR) + "/" + smokePar, &error);
        QVERIFY2(read.has_value(), qPrintable(error));
        values = *read;
        // Every scalar of the reference file equals the schema default.
        for (const ParameterField &f : schema->fields) {
            QVERIFY2(values.contains(f.name), qPrintable(f.name));
            QCOMPARE(values.value(f.name).toString(), f.defaultValue.toString());
        }
    }

    QTemporaryDir dir;
    const QString parPath = dir.filePath(program + ".par");
    QVERIFY2(writeParFile(*schema, values, parPath, &error), qPrintable(error));
    auto reread = readParFile(*schema, parPath, &error);
    QVERIFY2(reread.has_value(), qPrintable(error));
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (it.key() == "_title")
            continue;
        QVERIFY2(reread->contains(it.key()), qPrintable(it.key()));
        QCOMPARE(reread->value(it.key()), it.value());
    }
}

void TestProgramSchemaGw::newSchemasRunLive_data() {
    QTest::addColumn<QString>("program");
    QTest::addColumn<QString>("smokePar");
    QTest::addColumn<QString>("output");
    for (const NewSchema &s : kNewSchemas)
        QTest::newRow(s.program) << QString(s.program) << QString(s.smokePar) << QString(s.output);
}

void TestProgramSchemaGw::newSchemasRunLive() {
    QFETCH(QString, program);
    QFETCH(QString, smokePar);
    QFETCH(QString, output);
    const QString exe = executablePath(program);
    if (!QFile::exists(exe))
        QSKIP(qPrintable(program + " executable not found in WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR — skipping live run"));

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/" + program + ".json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QVariantMap values = defaultValues(*schema);
    if (!smokePar.isEmpty()) {
        auto read = readParFile(*schema, QString(WINGSLIB_GSLIB_SMOKE_DIR) + "/" + smokePar, &error);
        QVERIFY2(read.has_value(), qPrintable(error));
        values = *read;
    }

    // Run in a copy of smoke_test/ so the relative input names resolve and
    // stay under GSLIB's 40-character file name limit.
    QTemporaryDir work;
    QVERIFY(work.isValid());
    QVERIFY(copyDirFiles(WINGSLIB_GSLIB_SMOKE_DIR, work.path()));
    const QString outName = values.value(output).toString();
    QVERIFY(!outName.isEmpty());
    QFile::remove(QDir(work.path()).filePath(outName));
    const QString parName = "gw_" + program + ".par";
    QVERIFY2(writeParFile(*schema, values, QDir(work.path()).filePath(parName), &error), qPrintable(error));

    ProcessRunner runner;
    QSignalSpy finished(&runner, &ProcessRunner::finished);
    QSignalSpy failed(&runner, &ProcessRunner::failedToStart);
    QStringList log;
    connect(&runner, &ProcessRunner::outputLine, this, [&log](const QString &l) { log << l; });
    if (schema->invocation == InvocationMode::Stdin)
        runner.runViaStdin(exe, parName, work.path());
    else
        runner.run(exe, {parName}, work.path());
    QVERIFY2(finished.wait(300000) || !failed.isEmpty(), "timed out");
    QVERIFY2(failed.isEmpty(), qPrintable(failed.isEmpty() ? QString() : failed.first().first().toString()));

    // GSLIB exit codes are informative only (docs/schema-grammar.md 5.2):
    // success = the declared output exists and is not empty.
    QFileInfo out(QDir(work.path()).filePath(outName));
    QVERIFY2(out.exists() && out.size() > 0,
             qPrintable(program + ": no output " + outName + "\n" + log.join('\n')));
}

QTEST_MAIN(TestProgramSchemaGw)
#include "test_programschema_gw.moc"
