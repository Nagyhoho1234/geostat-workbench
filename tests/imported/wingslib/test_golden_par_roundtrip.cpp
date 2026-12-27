#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include <QRegularExpression>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

namespace {

// Recursively compares two QVariants for semantic equality across
// QVariantMap/QVariantList nesting (RepeatGroup fields carry nested
// QVariantList<QVariantMap>, which QVariantMap::operator== does not
// recurse into correctly). Numeric leaves compare with a small relative
// tolerance to absorb formatValue's 6-significant-digit float formatting
// (ParFile.cpp: QString::number(value, 'g', 6)) rather than requiring
// bit-identical doubles.
bool variantsEqual(const QVariant &a, const QVariant &b, QString *why) {
    if (a.typeId() == QMetaType::QVariantMap || b.typeId() == QMetaType::QVariantMap) {
        if (a.typeId() != QMetaType::QVariantMap || b.typeId() != QMetaType::QVariantMap) {
            if (why) *why = "type mismatch: map vs non-map";
            return false;
        }
        QVariantMap ma = a.toMap(), mb = b.toMap();
        if (ma.size() != mb.size()) {
            if (why) *why = QString("map key count differs: %1 vs %2").arg(ma.size()).arg(mb.size());
            return false;
        }
        for (auto it = ma.constBegin(); it != ma.constEnd(); ++it) {
            if (!mb.contains(it.key())) {
                if (why) *why = "missing key in second map: " + it.key();
                return false;
            }
            QString nested;
            if (!variantsEqual(it.value(), mb.value(it.key()), &nested)) {
                if (why) *why = it.key() + ": " + nested;
                return false;
            }
        }
        return true;
    }
    if (a.typeId() == QMetaType::QVariantList || b.typeId() == QMetaType::QVariantList) {
        if (a.typeId() != QMetaType::QVariantList || b.typeId() != QMetaType::QVariantList) {
            if (why) *why = "type mismatch: list vs non-list";
            return false;
        }
        QVariantList la = a.toList(), lb = b.toList();
        if (la.size() != lb.size()) {
            if (why) *why = QString("list size differs: %1 vs %2").arg(la.size()).arg(lb.size());
            return false;
        }
        for (int i = 0; i < la.size(); ++i) {
            QString nested;
            if (!variantsEqual(la[i], lb[i], &nested)) {
                if (why) *why = QString("[%1]: %2").arg(i).arg(nested);
                return false;
            }
        }
        return true;
    }
    // Scalars: compare numerically when neither side is a string (Int and
    // Float fields both convert cleanly to double), otherwise as text
    // (String/FilePath fields).
    bool aOk = false, bOk = false;
    double da = a.toDouble(&aOk), db = b.toDouble(&bOk);
    if (aOk && bOk && a.typeId() != QMetaType::QString && b.typeId() != QMetaType::QString) {
        double scale = qMax(1.0, qMax(qAbs(da), qAbs(db)));
        if (qAbs(da - db) > scale * 1e-6) {
            if (why) *why = QString("numeric mismatch: %1 vs %2").arg(da).arg(db);
            return false;
        }
        return true;
    }
    if (a.toString() != b.toString()) {
        if (why) *why = QString("string mismatch: '%1' vs '%2'").arg(a.toString(), b.toString());
        return false;
    }
    return true;
}

// Extracts the lines belonging to one "Parameters for <TITLE>" block from
// p5a2.par: from the header line (matched case-insensitively against the
// trimmed line, since some headers could in principle differ in casing
// from the schema's title) up to, but not including, the next such header
// or end of file. If a program name appears more than once (SGSIM does,
// as two back-to-back duplicate blocks), the FIRST occurrence is used.
QStringList extractBlock(const QStringList &allLines, const QString &title) {
    const QString wantedHeader = "Parameters for " + title;
    int start = -1;
    for (int i = 0; i < allLines.size(); ++i) {
        if (allLines[i].trimmed().compare(wantedHeader, Qt::CaseInsensitive) == 0) {
            start = i;
            break;
        }
    }
    if (start < 0)
        return {};

    static const QRegularExpression headerRe(QStringLiteral("^Parameters for "),
                                               QRegularExpression::CaseInsensitiveOption);
    int end = allLines.size();
    for (int i = start + 1; i < allLines.size(); ++i) {
        if (headerRe.match(allLines[i].trimmed()).hasMatch()) {
            end = i;
            break;
        }
    }
    return allLines.mid(start, end - start);
}

} // namespace

// Golden-file round-trip tests: for each shipped schema with a
// corresponding "Parameters for <NAME>" block in the bundled WinGslib demo
// reference file Statios/WinGslib/p5a2.par, prove that readParFile-ing that
// block, writing it back out via writeParFile, and reading THAT back again
// yields the same values -- i.e. a schema's read/write round trip is
// stable against the actual reference file its defaults were derived from,
// not just against synthetic hand-built QVariantMaps (see
// test_parfile_roundtrip.cpp and the individual test_schema_*.cpp files
// for those). This is the practical, text-normalization-free form of
// "faithfully reproduces the reference file's structure" described in
// .superpowers/sdd/feature-golden-file-roundtrip-tests.md.
//
// Statios/ is proprietary WinGslib demo installer output (see .gitignore:
// "not ours to redistribute") and is therefore never committed to the
// repo -- it only exists on a dev machine that has it checked out
// alongside the source tree. initTestCase() QSKIPs the entire suite if
// it's absent, the same convention this project already uses for other
// machine-local-only reference assets (see
// WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR / the *.exe integration tests in
// test_schema_gam.cpp and friends).
//
// Scope note (verified empirically, see report): the A==B read/write/read
// stability check is, by construction, self-referential -- if a schema
// misparses the reference block in a self-consistent way (the stray
// "size of covariance lookup table" lines this file strips are exactly
// that: every token still gets bound to SOME field, just the wrong one),
// A and B will still agree with each other even though neither reflects
// the reference file's real, intended values. This test therefore
// verifies two genuinely independent things: (1) readParFile succeeds at
// all on the reference block (a real check -- a schema whose field/line
// count drifts out of sync with p5a2.par's block will fail here with too
// few tokens), and (2) read/write/read stability (catches asymmetric
// writeParFile/readParFile bugs). Neither, nor their combination, can
// prove the parsed VALUES are semantically correct for genuinely
// ambiguous or misaligned reference content -- that class of bug can only
// be caught by cross-referencing the actual Fortran source, exactly as
// the stray-line/extra-token schemas' own "_note" fields already
// document doing by hand.
class TestGoldenParRoundtrip : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void roundTripsAgainstReference_data();
    void roundTripsAgainstReference();

private:
    QStringList m_lines;
};

void TestGoldenParRoundtrip::initTestCase() {
    const QString path = QString(WINGSLIB_SOURCE_DIR) + "/Statios/WinGslib/p5a2.par";
    if (!QFile::exists(path))
        QSKIP(qPrintable("Reference file not found (Statios/ is a proprietary, gitignored, "
                          "machine-local asset) -- skipping golden-file suite: " + path));

    QFile file(path);
    QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable("Cannot open " + path));
    m_lines = QString::fromUtf8(file.readAll()).split('\n');
    QVERIFY2(m_lines.size() > 100, "p5a2.par read but suspiciously short -- wrong file?");
}

void TestGoldenParRoundtrip::roundTripsAgainstReference_data() {
    QTest::addColumn<QString>("schemaFile");
    QTest::addColumn<QString>("skipReason");
    QTest::addColumn<QStringList>("strayLineMarkers");

    // COKB3D: cokb3d.json's own "_note" fields document that this schema
    // deliberately targets a DIFFERENT, newer .par field layout (verified
    // against gslib2_opt/smoke_test/cokb3d.par's icoloc==1/imodel==2
    // branches) than the one p5a2.par's COKB3D block was written for
    // (p5a2.par has icoloc=0 and an older mean(i)/imodel-less layout this
    // schema does not model at all). This is a genuine, disclosed
    // parameter-format version mismatch, not a bug -- no valid golden
    // comparison against p5a2.par exists for this schema.
    const QString cokb3dSkip =
        "cokb3d.json's own _note documents a genuine parameter-format version "
        "mismatch: this schema targets gslib2_opt/smoke_test/cokb3d.par's newer "
        "field layout (icoloc==1/imodel==2 branches), not the older layout "
        "p5a2.par's COKB3D block uses (icoloc=0, no imodel) -- disclosed, not a bug.";

    // SGSIM/SISIM/SISIM_GS/SISIM_LM: each has a stray "NN NN NN -size of
    // covariance lookup table" line in p5a2.par (between the search-angles
    // line and the next real line) that none of their actual gslib2_opt
    // Fortran sources read -- confirmed dead legacy-format content per
    // each schema's own "_note" (see schemas/sgsim.json, sisim.json,
    // sisim_gs.json, sisim_lm.json). Stripped here before parsing so the
    // extracted block matches what these schemas' readParFile/writeParFile
    // actually model, exactly as their own _note fields already document.
    const QStringList covarianceLookupTable = {"size of covariance lookup table"};

    struct Row { const char *file; QString skip; QStringList strays; };
    const QVector<Row> rows = {
        {"accplt", "", {}},
        {"addcoord", "", {}},
        {"anneal", "", {}},
        {"backtr", "", {}},
        {"bicalib", "", {}},
        {"bigaus", "", {}},
        {"bivplt", "", {}},
        {"bootavg", "", {}},
        {"bootcorr", "", {}},
        {"cokb3d", cokb3dSkip, {}},
        {"declus", "", {}},
        {"draw", "", {}},
        {"ellipsim", "", {}},
        {"gam", "", {}},
        {"gammabar", "", {}},
        {"gamv", "", {}},
        {"getdata", "", {}},
        {"gtsim", "", {}},
        {"histplt", "", {}},
        {"histscale", "", {}},
        {"histsmth", "", {}},
        {"ik3d", "", {}},
        {"kb2d", "", {}},
        {"kt3d", "", {}},
        {"locmap", "", {}},
        {"lusim", "", {}},
        {"maps", "", {}},
        {"nscore", "", {}},
        {"pfsim", "", {}},
        {"pixelplt", "", {}},
        {"plotem", "", {}},
        {"postik", "", {}},
        {"postsim", "", {}},
        {"probplt", "", {}},
        {"qpplt", "", {}},
        {"rotcoord", "", {}},
        {"sasim", "", {}},
        {"scatplt", "", {}},
        {"scatsmth", "", {}},
        {"sgsim", "", covarianceLookupTable},
        {"sisim", "", covarianceLookupTable},
        {"sisim_gs", "", covarianceLookupTable},
        {"sisim_lm", "", covarianceLookupTable},
        {"trans", "", {}},
        {"vargplt", "", {}},
        {"varmap", "", {}},
        {"varscale", "", {}},
        {"vmodel", "", {}},
    };
    for (const Row &r : rows)
        QTest::newRow(r.file) << QString(r.file) << r.skip << r.strays;
}

void TestGoldenParRoundtrip::roundTripsAgainstReference() {
    QFETCH(QString, schemaFile);
    QFETCH(QString, skipReason);
    QFETCH(QStringList, strayLineMarkers);

    if (!skipReason.isEmpty())
        QSKIP(qPrintable(skipReason));

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/" + schemaFile + ".json", &error);
    QVERIFY2(schema.has_value(), qPrintable(schemaFile + ".json: " + error));

    QStringList block = extractBlock(m_lines, schema->title);
    QVERIFY2(!block.isEmpty(),
             qPrintable("No 'Parameters for " + schema->title + "' block found in p5a2.par"));

    if (!strayLineMarkers.isEmpty()) {
        QStringList filtered;
        filtered.reserve(block.size());
        for (const QString &line : std::as_const(block)) {
            bool isStray = false;
            for (const QString &marker : strayLineMarkers) {
                if (line.contains(marker)) { isStray = true; break; }
            }
            if (!isStray)
                filtered << line;
        }
        block = filtered;
    }

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString originalPath = dir.filePath(schemaFile + "_original.par");
    {
        QFile f(originalPath);
        QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Text), qPrintable("Cannot write " + originalPath));
        QTextStream out(&f);
        out << block.join('\n');
    }

    // A = the reference file's own values, as our schema understands them.
    auto valuesA = readParFile(*schema, originalPath, &error);
    QVERIFY2(valuesA.has_value(),
             qPrintable(schemaFile + ": readParFile of extracted p5a2.par block failed: " + error));

    const QString rewrittenPath = dir.filePath(schemaFile + "_rewritten.par");
    QVERIFY2(writeParFile(*schema, *valuesA, rewrittenPath, &error),
             qPrintable(schemaFile + ": writeParFile failed: " + error));

    // B = A written out and read back in. If read->write->read is stable,
    // A and B carry the same values -- the practical, formatting-agnostic
    // proof that this schema faithfully round-trips the reference file's
    // actual content.
    auto valuesB = readParFile(*schema, rewrittenPath, &error);
    QVERIFY2(valuesB.has_value(),
             qPrintable(schemaFile + ": readParFile of rewritten .par failed: " + error));

    QString why;
    QVERIFY2(variantsEqual(*valuesA, *valuesB, &why),
             qPrintable(schemaFile + ": read->write->read produced different values (" + why + ")"));
}

QTEST_MAIN(TestGoldenParRoundtrip)
#include "test_golden_par_roundtrip.moc"
