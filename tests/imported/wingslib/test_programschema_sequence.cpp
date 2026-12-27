#include <QtTest/QtTest>
#include <QDir>
#include "core/ProgramSchema.h"

class TestProgramSchemaSequence : public QObject {
    Q_OBJECT
private slots:
    void parsesAllThreeSequenceKinds();
    void parsesNestedRepeatGroup();
    void parsesGreedyFieldFlagAndDefaultsToFalse();
    void resolvesItemFieldsRefAgainstFragmentsDirectory();
    void itemFieldsRefAndInlineItemFieldsProduceIdenticalShape();
    void missingFragmentFailsToLoadWithClearError();
    void itemFieldsRefInsideNestedItemSequenceResolvesCorrectly();
    void bothItemFieldsRefAndInlineItemFieldsFailsToLoadWithClearError();
};

void TestProgramSchemaSequence::parsesAllThreeSequenceKinds() {
    // Fixture written by this test itself — no external file needed, this
    // exercises the parser directly against a small synthetic schema.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("synthetic.json");
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(R"({
        "program": "synthetic",
        "executable": "synthetic",
        "title": "SYNTHETIC",
        "fields": [
            {"name": "n", "type": "Int", "label": "count", "default": 2}
        ],
        "sequence": [
            {"kind": "line", "fields": ["n"]},
            {"kind": "countedList", "name": "values", "countField": "n", "itemType": "Float", "itemLabel": "values"},
            {"kind": "repeatGroup", "name": "items", "countField": "n",
             "itemFields": [
                 {"name": "a", "type": "Int", "label": "a", "default": 0},
                 {"name": "b", "type": "Float", "label": "b", "default": 0.0}
             ],
             "itemLines": [["a", "b"]]}
        ]
    })");
    f.close();

    QString error;
    auto schema = loadProgramSchema(path, &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->sequence.size(), 3);
    QCOMPARE(schema->sequence[0].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[0].lineFields, (QVector<QString>{"n"}));
    QCOMPARE(schema->sequence[1].kind, SequenceKind::CountedList);
    QCOMPARE(schema->sequence[1].countedListName, QStringLiteral("values"));
    QCOMPARE(schema->sequence[1].countField, QStringLiteral("n"));
    QCOMPARE(schema->sequence[1].itemType, FieldType::Float);
    QCOMPARE(schema->sequence[2].kind, SequenceKind::RepeatGroup);
    QCOMPARE(schema->sequence[2].repeatGroupName, QStringLiteral("items"));
    QCOMPARE(schema->sequence[2].itemFields.size(), 2);
    QCOMPARE(schema->sequence[2].itemFields[0].name, QStringLiteral("a"));
    QCOMPARE(schema->sequence[2].itemLines.size(), 1);
    QCOMPARE(schema->sequence[2].itemLines[0], (QVector<QString>{"a", "b"}));
}

void TestProgramSchemaSequence::parsesNestedRepeatGroup() {
    // Models IK3D's per-threshold variogram block: an outer repeatGroup
    // (count = ncut) whose own items contain a Line (nst, c0) followed by
    // an INNER repeatGroup (count = nst, i.e. a field local to the outer
    // item, not a top-level schema field) of 2-line structure entries.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("nested.json");
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(R"({
        "program": "nested",
        "executable": "nested",
        "title": "NESTED",
        "fields": [
            {"name": "ncut", "type": "Int", "label": "number of thresholds", "default": 1}
        ],
        "sequence": [
            {"kind": "line", "fields": ["ncut"]},
            {"kind": "repeatGroup", "name": "thresholds", "countField": "ncut",
             "itemFields": [
                 {"name": "nst", "type": "Int", "label": "number of structures", "default": 1},
                 {"name": "c0", "type": "Float", "label": "nugget", "default": 0.0}
             ],
             "itemSequence": [
                 {"kind": "line", "fields": ["nst", "c0"]},
                 {"kind": "repeatGroup", "name": "structures", "countField": "nst",
                  "itemFields": [
                      {"name": "it", "type": "Int", "label": "type", "default": 1},
                      {"name": "cc", "type": "Float", "label": "contribution", "default": 1.0},
                      {"name": "aa", "type": "Float", "label": "range", "default": 10.0}
                  ],
                  "itemLines": [["it", "cc"], ["aa"]]}
             ]}
        ]
    })");
    f.close();

    QString error;
    auto schema = loadProgramSchema(path, &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->sequence.size(), 2);

    const SequenceEntry &outer = schema->sequence[1];
    QCOMPARE(outer.kind, SequenceKind::RepeatGroup);
    QCOMPARE(outer.repeatGroupName, QStringLiteral("thresholds"));
    QCOMPARE(outer.countField, QStringLiteral("ncut"));
    QCOMPARE(outer.itemFields.size(), 2);
    QCOMPARE(outer.itemSequence.size(), 2);
    QCOMPARE(outer.itemSequence[0].kind, SequenceKind::Line);
    QCOMPARE(outer.itemSequence[0].lineFields, (QVector<QString>{"nst", "c0"}));

    const SequenceEntry &inner = outer.itemSequence[1];
    QCOMPARE(inner.kind, SequenceKind::RepeatGroup);
    QCOMPARE(inner.repeatGroupName, QStringLiteral("structures"));
    // Inner count field names a field local to the OUTER item's own
    // itemFields (nst), not a top-level schema field.
    QCOMPARE(inner.countField, QStringLiteral("nst"));
    QCOMPARE(inner.itemFields.size(), 3);
    QCOMPARE(inner.itemLines.size(), 2);
    QCOMPARE(inner.itemLines[0], (QVector<QString>{"it", "cc"}));
    QCOMPARE(inner.itemLines[1], (QVector<QString>{"aa"}));
}

void TestProgramSchemaSequence::parsesGreedyFieldFlagAndDefaultsToFalse() {
    // Item 3: an explicit "greedy": true on one field is parsed into
    // ParameterField::greedy, while a field with no "greedy" key at all
    // (the case for every one of the ~48 shipped schemas today) defaults
    // to false -- this must be strictly additive, zero behavior change
    // unless a schema explicitly opts in.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("greedy.json");
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(R"({
        "program": "greedy-test",
        "executable": "greedy-test",
        "title": "GREEDY TEST",
        "fields": [
            {"name": "id", "type": "Int", "label": "id", "default": 0},
            {"name": "title", "type": "String", "label": "title", "default": "", "greedy": true}
        ],
        "sequence": [
            {"kind": "line", "fields": ["id", "title"]}
        ]
    })");
    f.close();

    QString error;
    auto schema = loadProgramSchema(path, &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->fields.size(), 2);
    QCOMPARE(schema->fields[0].name, QStringLiteral("id"));
    QCOMPARE(schema->fields[0].greedy, false);
    QCOMPARE(schema->fields[1].name, QStringLiteral("title"));
    QCOMPARE(schema->fields[1].greedy, true);
}

void TestProgramSchemaSequence::resolvesItemFieldsRefAgainstFragmentsDirectory() {
    // feature-schema-fragment-reuse: a repeatGroup entry may supply
    // "itemFieldsRef": "<name>" instead of inline "itemFields"/"itemLines".
    // This is resolved against a "_fragments" directory that sits ALONGSIDE
    // the schema file itself (schemas/foo.json -> schemas/_fragments/<name>.json),
    // per loadProgramSchema's QFileInfo(jsonPath).dir().filePath("_fragments")
    // convention -- so the fixture below must lay out the same shape: the
    // schema file directly in the temp dir, the fragment in a "_fragments"
    // subdirectory next to it.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("_fragments"));

    QString fragmentPath = dir.filePath("_fragments/synthetic_structure.json");
    QFile fragFile(fragmentPath);
    QVERIFY(fragFile.open(QIODevice::WriteOnly));
    fragFile.write(R"({
        "itemFields": [
            {"name": "it", "type": "Int", "label": "structure type", "default": 1},
            {"name": "cc", "type": "Float", "label": "contribution", "default": 0.7},
            {"name": "aa", "type": "Float", "label": "range", "default": 12.5}
        ],
        "itemLines": [["it", "cc"], ["aa"]]
    })");
    fragFile.close();

    QString schemaPath = dir.filePath("synthetic_ref.json");
    QFile schemaFile(schemaPath);
    QVERIFY(schemaFile.open(QIODevice::WriteOnly));
    schemaFile.write(R"({
        "program": "synthetic_ref",
        "executable": "synthetic_ref",
        "title": "SYNTHETIC REF",
        "fields": [
            {"name": "nst", "type": "Int", "label": "count", "default": 1}
        ],
        "sequence": [
            {"kind": "line", "fields": ["nst"]},
            {"kind": "repeatGroup", "name": "structures", "countField": "nst",
             "itemFieldsRef": "synthetic_structure"}
        ]
    })");
    schemaFile.close();

    QString error;
    auto schema = loadProgramSchema(schemaPath, &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->sequence.size(), 2);

    const SequenceEntry &group = schema->sequence[1];
    QCOMPARE(group.kind, SequenceKind::RepeatGroup);
    QCOMPARE(group.repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(group.countField, QStringLiteral("nst"));

    // The exact shape the fragment file describes, spliced in as if it had
    // been written inline.
    QCOMPARE(group.itemFields.size(), 3);
    QCOMPARE(group.itemFields[0].name, QStringLiteral("it"));
    QCOMPARE(group.itemFields[0].type, FieldType::Int);
    QCOMPARE(group.itemFields[0].defaultValue.toInt(), 1);
    QCOMPARE(group.itemFields[1].name, QStringLiteral("cc"));
    QCOMPARE(group.itemFields[1].type, FieldType::Float);
    QCOMPARE(group.itemFields[1].defaultValue.toDouble(), 0.7);
    QCOMPARE(group.itemFields[2].name, QStringLiteral("aa"));
    QCOMPARE(group.itemFields[2].defaultValue.toDouble(), 12.5);
    QCOMPARE(group.itemLines.size(), 2);
    QCOMPARE(group.itemLines[0], (QVector<QString>{"it", "cc"}));
    QCOMPARE(group.itemLines[1], (QVector<QString>{"aa"}));
}

void TestProgramSchemaSequence::itemFieldsRefAndInlineItemFieldsProduceIdenticalShape() {
    // Direct proof of the brief's core correctness claim: an itemFieldsRef
    // entry and the equivalent inline itemFields/itemLines entry resolve to
    // an IDENTICAL in-memory SequenceEntry -- same field names, types,
    // labels, defaults, and line grouping, in the same order. This is the
    // synthetic analogue of "before vs after conversion" for a real schema.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("_fragments"));

    QString fragmentPath = dir.filePath("_fragments/shared_structure.json");
    QFile fragFile(fragmentPath);
    QVERIFY(fragFile.open(QIODevice::WriteOnly));
    fragFile.write(R"JSON({
        "itemFields": [
            {"name": "it", "type": "Int", "label": "structure type", "default": 1},
            {"name": "cc", "type": "Float", "label": "contribution (c)", "default": 0.8},
            {"name": "ang1", "type": "Float", "label": "angle 1", "default": 0.0},
            {"name": "aa", "type": "Float", "label": "a_hmax", "default": 10.0},
            {"name": "aa1", "type": "Float", "label": "a_hmin", "default": 10.0}
        ],
        "itemLines": [["it", "cc", "ang1"], ["aa", "aa1"]]
    })JSON");
    fragFile.close();

    QString refPath = dir.filePath("ref.json");
    QFile refFile(refPath);
    QVERIFY(refFile.open(QIODevice::WriteOnly));
    refFile.write(R"({
        "program": "ref",
        "executable": "ref",
        "title": "REF",
        "fields": [{"name": "nst", "type": "Int", "label": "count", "default": 1}],
        "sequence": [
            {"kind": "line", "fields": ["nst"]},
            {"kind": "repeatGroup", "name": "structures", "countField": "nst",
             "itemFieldsRef": "shared_structure"}
        ]
    })");
    refFile.close();

    QString inlinePath = dir.filePath("inline.json");
    QFile inlineFile(inlinePath);
    QVERIFY(inlineFile.open(QIODevice::WriteOnly));
    inlineFile.write(R"JSON({
        "program": "inline",
        "executable": "inline",
        "title": "INLINE",
        "fields": [{"name": "nst", "type": "Int", "label": "count", "default": 1}],
        "sequence": [
            {"kind": "line", "fields": ["nst"]},
            {"kind": "repeatGroup", "name": "structures", "countField": "nst",
             "itemFields": [
                 {"name": "it", "type": "Int", "label": "structure type", "default": 1},
                 {"name": "cc", "type": "Float", "label": "contribution (c)", "default": 0.8},
                 {"name": "ang1", "type": "Float", "label": "angle 1", "default": 0.0},
                 {"name": "aa", "type": "Float", "label": "a_hmax", "default": 10.0},
                 {"name": "aa1", "type": "Float", "label": "a_hmin", "default": 10.0}
             ],
             "itemLines": [["it", "cc", "ang1"], ["aa", "aa1"]]}
        ]
    })JSON");
    inlineFile.close();

    QString error;
    auto refSchema = loadProgramSchema(refPath, &error);
    QVERIFY2(refSchema.has_value(), qPrintable(error));
    auto inlineSchema = loadProgramSchema(inlinePath, &error);
    QVERIFY2(inlineSchema.has_value(), qPrintable(error));

    const SequenceEntry &refGroup = refSchema->sequence[1];
    const SequenceEntry &inlineGroup = inlineSchema->sequence[1];

    QCOMPARE(refGroup.kind, inlineGroup.kind);
    QCOMPARE(refGroup.repeatGroupName, inlineGroup.repeatGroupName);
    QCOMPARE(refGroup.countField, inlineGroup.countField);
    QCOMPARE(refGroup.itemFields.size(), inlineGroup.itemFields.size());
    for (int i = 0; i < refGroup.itemFields.size(); ++i) {
        QCOMPARE(refGroup.itemFields[i].name, inlineGroup.itemFields[i].name);
        QCOMPARE(refGroup.itemFields[i].type, inlineGroup.itemFields[i].type);
        QCOMPARE(refGroup.itemFields[i].label, inlineGroup.itemFields[i].label);
        QCOMPARE(refGroup.itemFields[i].defaultValue, inlineGroup.itemFields[i].defaultValue);
    }
    QCOMPARE(refGroup.itemLines, inlineGroup.itemLines);
}

void TestProgramSchemaSequence::missingFragmentFailsToLoadWithClearError() {
    // A dangling itemFieldsRef (no such fragment file) MUST hard-fail
    // loadProgramSchema. A schema author who writes "itemFieldsRef" is
    // explicitly opting into the fragment mechanism; silently falling back
    // to an empty itemFields/itemLines body would leave the owning
    // repeatGroup's countField written/read normally while zero lines are
    // emitted/consumed per repetition -- a silently truncated/misaligned
    // .par file with no load-time error at all. The error message must
    // identify both the schema and the missing/bad fragment name.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QString schemaPath = dir.filePath("dangling_ref.json");
    QFile schemaFile(schemaPath);
    QVERIFY(schemaFile.open(QIODevice::WriteOnly));
    schemaFile.write(R"({
        "program": "dangling_ref",
        "executable": "dangling_ref",
        "title": "DANGLING REF",
        "fields": [{"name": "nst", "type": "Int", "label": "count", "default": 1}],
        "sequence": [
            {"kind": "line", "fields": ["nst"]},
            {"kind": "repeatGroup", "name": "structures", "countField": "nst",
             "itemFieldsRef": "does_not_exist"}
        ]
    })");
    schemaFile.close();

    QString error;
    auto schema = loadProgramSchema(schemaPath, &error);
    QVERIFY(!schema.has_value());
    QVERIFY2(error.contains("does_not_exist"), qPrintable(error));
    QVERIFY2(error.contains(schemaPath), qPrintable(error));
}

void TestProgramSchemaSequence::itemFieldsRefInsideNestedItemSequenceResolvesCorrectly() {
    // Item 5: the real production schemas (ik3d, sisim, sisim_gs, sisim_lm)
    // combine two features at once -- a nested itemSequence (outer
    // repeatGroup's own per-item sub-sequence) whose INNER repeatGroup uses
    // itemFieldsRef instead of inline itemFields/itemLines -- but that
    // combination is only exercised there via 50-field production schemas.
    // This is a minimal, purpose-built synthetic schema isolating exactly
    // that shape: outer repeatGroup (count=ncut) with inline itemFields
    // (nst, c0) and an itemSequence of [line(nst,c0), inner
    // repeatGroup(count=nst, itemFieldsRef="synthetic_structure")].
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("_fragments"));

    QString fragmentPath = dir.filePath("_fragments/synthetic_structure.json");
    QFile fragFile(fragmentPath);
    QVERIFY(fragFile.open(QIODevice::WriteOnly));
    fragFile.write(R"({
        "itemFields": [
            {"name": "it", "type": "Int", "label": "structure type", "default": 1},
            {"name": "cc", "type": "Float", "label": "contribution", "default": 0.7},
            {"name": "aa", "type": "Float", "label": "range", "default": 12.5}
        ],
        "itemLines": [["it", "cc"], ["aa"]]
    })");
    fragFile.close();

    QString path = dir.filePath("nested_ref.json");
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(R"({
        "program": "nested_ref",
        "executable": "nested_ref",
        "title": "NESTED REF",
        "fields": [
            {"name": "ncut", "type": "Int", "label": "number of thresholds", "default": 1}
        ],
        "sequence": [
            {"kind": "line", "fields": ["ncut"]},
            {"kind": "repeatGroup", "name": "thresholds", "countField": "ncut",
             "itemFields": [
                 {"name": "nst", "type": "Int", "label": "number of structures", "default": 1},
                 {"name": "c0", "type": "Float", "label": "nugget", "default": 0.0}
             ],
             "itemSequence": [
                 {"kind": "line", "fields": ["nst", "c0"]},
                 {"kind": "repeatGroup", "name": "structures", "countField": "nst",
                  "itemFieldsRef": "synthetic_structure"}
             ]}
        ]
    })");
    f.close();

    QString error;
    auto schema = loadProgramSchema(path, &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->sequence.size(), 2);

    const SequenceEntry &outer = schema->sequence[1];
    QCOMPARE(outer.kind, SequenceKind::RepeatGroup);
    QCOMPARE(outer.repeatGroupName, QStringLiteral("thresholds"));
    QCOMPARE(outer.countField, QStringLiteral("ncut"));
    QCOMPARE(outer.itemFields.size(), 2);
    QCOMPARE(outer.itemFields[0].name, QStringLiteral("nst"));
    QCOMPARE(outer.itemFields[1].name, QStringLiteral("c0"));
    QCOMPARE(outer.itemSequence.size(), 2);
    QCOMPARE(outer.itemSequence[0].kind, SequenceKind::Line);
    QCOMPARE(outer.itemSequence[0].lineFields, (QVector<QString>{"nst", "c0"}));

    // The inner repeatGroup's shape must come entirely from the resolved
    // fragment -- exactly as if it had been written inline -- even though
    // it is nested inside another repeatGroup's itemSequence rather than
    // sitting at the top-level schema sequence.
    const SequenceEntry &inner = outer.itemSequence[1];
    QCOMPARE(inner.kind, SequenceKind::RepeatGroup);
    QCOMPARE(inner.repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(inner.countField, QStringLiteral("nst"));
    QCOMPARE(inner.itemFields.size(), 3);
    QCOMPARE(inner.itemFields[0].name, QStringLiteral("it"));
    QCOMPARE(inner.itemFields[0].type, FieldType::Int);
    QCOMPARE(inner.itemFields[0].defaultValue.toInt(), 1);
    QCOMPARE(inner.itemFields[1].name, QStringLiteral("cc"));
    QCOMPARE(inner.itemFields[1].defaultValue.toDouble(), 0.7);
    QCOMPARE(inner.itemFields[2].name, QStringLiteral("aa"));
    QCOMPARE(inner.itemFields[2].defaultValue.toDouble(), 12.5);
    QCOMPARE(inner.itemLines.size(), 2);
    QCOMPARE(inner.itemLines[0], (QVector<QString>{"it", "cc"}));
    QCOMPARE(inner.itemLines[1], (QVector<QString>{"aa"}));
    QCOMPARE(inner.itemSequence.size(), 0);
}

void TestProgramSchemaSequence::bothItemFieldsRefAndInlineItemFieldsFailsToLoadWithClearError() {
    // Item 3: a repeatGroup that specifies BOTH "itemFieldsRef" AND inline
    // "itemFields"/"itemLines" is a schema-authoring mistake -- e.g. a
    // copy-pasted inline repeatGroup that had itemFieldsRef added to
    // convert it to a shared fragment, with the now-dead inline fields left
    // behind by accident. Previously this silently resolved via the ref
    // and threw away the inline fields with no warning; it must now be a
    // hard load failure identifying the repeatGroup and the schema.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("_fragments"));

    QString fragmentPath = dir.filePath("_fragments/synthetic_structure.json");
    QFile fragFile(fragmentPath);
    QVERIFY(fragFile.open(QIODevice::WriteOnly));
    fragFile.write(R"({
        "itemFields": [
            {"name": "it", "type": "Int", "label": "structure type", "default": 1}
        ],
        "itemLines": [["it"]]
    })");
    fragFile.close();

    QString schemaPath = dir.filePath("both_ref_and_inline.json");
    QFile schemaFile(schemaPath);
    QVERIFY(schemaFile.open(QIODevice::WriteOnly));
    schemaFile.write(R"({
        "program": "both_ref_and_inline",
        "executable": "both_ref_and_inline",
        "title": "BOTH REF AND INLINE",
        "fields": [{"name": "nst", "type": "Int", "label": "count", "default": 1}],
        "sequence": [
            {"kind": "line", "fields": ["nst"]},
            {"kind": "repeatGroup", "name": "structures", "countField": "nst",
             "itemFieldsRef": "synthetic_structure",
             "itemFields": [
                 {"name": "a", "type": "Int", "label": "a", "default": 0}
             ],
             "itemLines": [["a"]]}
        ]
    })");
    schemaFile.close();

    QString error;
    auto schema = loadProgramSchema(schemaPath, &error);
    QVERIFY(!schema.has_value());
    QVERIFY2(error.contains("structures"), qPrintable(error));
    QVERIFY2(error.contains(schemaPath), qPrintable(error));
}

QTEST_MAIN(TestProgramSchemaSequence)
#include "test_programschema_sequence.moc"
