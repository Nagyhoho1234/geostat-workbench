#pragma once
#include <QString>
#include <QVector>
#include <QVariant>
#include <QJsonObject>  // GW-ADAPT: raw "bindings" block (docs/schema-grammar.md section 5)
#include <optional>

enum class FieldType { Int, Float, String, FilePath };

// One entry of an Int field's optional "options" list: a coded integer value
// paired with a human-readable label, e.g. {0, "0: Simple Kriging"}.
struct FieldOption {
    int value;
    QString label;
};

struct ParameterField {
    QString name;
    FieldType type;
    QString label;
    QVariant defaultValue;
    // Opt-in, only meaningful when this field is the LAST field of a Line
    // sequence entry: on read, consume all remaining whitespace-separated
    // tokens on that physical line (rejoined with single spaces, trimmed)
    // instead of just the next single token. Lets a trailing String/
    // FilePath field (e.g. a "title" field) hold a multi-word value like
    // "Location map" without losing everything after the first space.
    // Defaults to false for every field unless a schema opts in via
    // "greedy": true in its JSON definition (see loadProgramSchema).
    bool greedy = false;
    // Opt-in, only meaningful for FieldType::Int fields: an ordered list of
    // (value, label) pairs. When non-empty, ParameterFormWidget renders a
    // QComboBox populated with the labels instead of a bare QSpinBox,
    // writing the corresponding coded integer value. Defaults to empty for
    // every field unless a schema opts in via an "options" array in its
    // JSON definition (see loadProgramSchema) -- purely presentational,
    // does not affect .par file content.
    QVector<FieldOption> options;
    // Opt-in tooltip text shown on the field's widget (any widget type) via
    // setToolTip(), when non-empty. Defaults to empty for every field unless
    // a schema opts in via a "help" string in its JSON definition (see
    // loadProgramSchema) -- purely presentational, does not affect .par file
    // content.
    QString help;
    // GW-ADAPT (review N-41): optional "min"/"max" of an Int/Float field. When
    // absent the form widget does not restrict the value (full int / double
    // range); the .par writer and the binder never clamp.
    std::optional<double> minimum;
    std::optional<double> maximum;
};

enum class SequenceKind { Line, CountedList, RepeatGroup };

struct SequenceEntry {
    SequenceKind kind;
    // Line: field names on this one line, e.g. {"nx","xmn","xsiz"}.
    QVector<QString> lineFields;
    // CountedList: N values of one type on one line, N = int value of countField.
    QString countedListName;    // key values are stored under in QVariantMap, e.g. "thresholds"
    QString countField;         // name of an earlier scalar Int field holding N
    FieldType itemType;         // type of each value in the list
    QString itemLabel;          // label for the whole list, e.g. "threshold values"
    // RepeatGroup: N repetitions of itemLines, N = int value of countField.
    QString repeatGroupName;    // key under which the list-of-maps is stored
    QVector<ParameterField> itemFields;      // fields per repetition
    QVector<QVector<QString>> itemLines;     // line grouping within one repetition
    // RepeatGroup, nested form: an ordered sub-sequence executed once per
    // repetition, scoped to this entry's own itemFields (so a nested
    // RepeatGroup's countField can name a field read earlier within the
    // SAME repetition, e.g. IK3D's per-threshold structure count). When
    // non-empty this is used instead of itemLines; itemLines stays
    // available as the flat, single-level shorthand every existing schema
    // uses (loadProgramSchema does not synthesize one from the other --
    // ParFile derives the equivalent flat itemSequence at read/write time).
    QVector<SequenceEntry> itemSequence;
    // GW-ADAPT (cokb3d MM1, docs/schema-grammar.md section 3): optional "when"
    // condition ("imodel==2", "a>=1 && b==0"); the entry is read and written
    // only when it holds for the values read so far. Empty = always.
    QString when;
};

// GW-ADAPT: true when entry.when is empty or holds for 'scope' (comparisons of
// a scalar field with a number joined by "&&"). A field absent from scope or a
// malformed condition counts as true (the entry is kept).
bool sequenceEntryActive(const SequenceEntry &entry, const QVariantMap &scope);

// A RepeatGroup's per-repetition body is either the explicit nested
// itemSequence (arbitrary depth) or, for every pre-itemSequence schema, the
// legacy itemLines shorthand translated into an equivalent sequence of Line
// entries. Shared by ParFile (read/write) and ParameterFormWidget (form
// building) so both interpret a given schema's RepeatGroup identically.
QVector<SequenceEntry> effectiveItemSequence(const SequenceEntry &entry);

// How the backend expects its .par filename to be supplied. Most GSLIB
// programs call getarg(1,...) and accept it as a CLI argument (Argv, the
// default). Some (no getarg call in their Fortran source) instead prompt
// and read the filename from stdin (Stdin) — see ProcessRunner for how
// each is invoked.
enum class InvocationMode { Argv, Stdin };

struct ProgramSchema {
    QString program;
    QString executable;
    QString title;
    QVector<ParameterField> fields;
    QVector<SequenceEntry> sequence;
    InvocationMode invocation = InvocationMode::Argv;
    // GW-ADAPT: Workbench extensions (docs/schema-grammar.md section 1). The .par
    // engine ignores both. backend is "gslib" (default, key absent) or
    // "native"; native schemas have no executable and no sequence.
    // bindings is the raw "bindings" object, kept verbatim for the binder
    // (gw::gslib::parse_bindings); empty when the schema has none.
    QString backend = QStringLiteral("gslib");
    QJsonObject bindings;
};

// Loads a schema JSON file. On failure returns std::nullopt and, if errorOut
// is non-null, writes a human-readable reason (bad path, malformed JSON,
// missing required field, or a repeatGroup's "itemFieldsRef" naming a
// fragment that does not exist / fails to parse under schemas/_fragments/).
std::optional<ProgramSchema> loadProgramSchema(const QString &jsonPath, QString *errorOut = nullptr);
