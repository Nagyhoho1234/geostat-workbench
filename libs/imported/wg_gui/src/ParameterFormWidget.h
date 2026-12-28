#pragma once
#include <QWidget>
#include <QMap>
#include <QVector>
#include <QVariantMap>
#include <memory>
#include "core/ProgramSchema.h"

class QVBoxLayout;
class QPushButton;

// A form generated entirely from a ProgramSchema, walking schema.sequence in
// order:
//   - Line entries render exactly as Plan A did: one labeled input widget
//     per field (QLineEdit for FilePath/String, QSpinBox for Int,
//     QDoubleSpinBox for Float), laid out with QFormLayout.
//   - CountedList/RepeatGroup entries render as a QGroupBox containing a
//     dynamic list of rows (one per current item) plus Add/Remove buttons.
//     The row count is seeded from the bound countField's value at
//     construction/setValues() time and can be changed at runtime; the
//     countField's own spinbox (rendered by its Line entry) is disabled
//     once a list is bound to it, since the row list becomes the source of
//     truth for the count while the form is open. values() derives the
//     count field's value from the actual current row count so the written
//     .par file stays internally consistent.
//   - A RepeatGroup's per-repetition body can itself be an arbitrarily
//     nested sub-sequence (SequenceEntry::itemSequence -- Line/CountedList/
//     RepeatGroup entries scoped to that group's own itemFields, e.g.
//     IK3D's per-threshold structure list whose OWN count field, "nst", is
//     local to that repetition, not a top-level schema field). Each row of
//     such a group gets its own RowScope (see below) so nested count
//     fields resolve against that row's own values, mirroring how
//     ParFile.cpp's writeSequence/readSequence recurse with a fresh
//     (sequence, fieldIndex, scope) triple per repetition.
// No per-program code exists anywhere else -- this widget is what makes the
// engine schema-driven.
class ParameterFormWidget : public QWidget {
    Q_OBJECT
public:
    explicit ParameterFormWidget(const ProgramSchema &schema, QWidget *parent = nullptr);

    QVariantMap values() const;
    void setValues(const QVariantMap &values);

    // Number of Line-entry field widgets (matches Plan A's meaning: one
    // widget per flat field). Counted-list/repeat-group item widgets are
    // not included since their count varies at runtime. Only counts the
    // top-level scope, same as before nested-scope support was added.
    int fieldWidgetCount() const;

    // Adds/removes one row to/from EVERY top-level CountedList/RepeatGroup
    // entry bound to countField, keeping them synchronized -- this is what
    // every Add/Remove button belonging to such an entry calls internally.
    // Exposed publicly so callers (and tests) can trigger the same
    // synchronized behavior without simulating a button click; a no-op if
    // countField isn't bound to anything in the top-level sequence.
    void addRowForCountField(const QString &countField);
    void removeRowForCountField(const QString &countField);

    // Test/introspection hook: the live widget for a top-level (root-scope)
    // field by name, or nullptr if no such field has a widget there (unknown
    // name, or a nested RepeatGroup row's own field, which lives in that
    // row's own RowScope instead). Lets tests verify widget TYPE choices
    // (e.g. QComboBox vs QSpinBox for an options-bearing Int field, or
    // toolTip() for a field with "help") without reimplementing
    // buildSequenceInto's private RowScope traversal.
    QWidget *fieldWidget(const QString &name) const;

signals:
    // GW-ADAPT: emitted after the user changed any value of the form (a field
    // widget, the browse button, or Add/Remove of a list/group row). Not
    // emitted for setValues() or construction. The Workbench's
    // BoundFormWidget uses it to mark bound fields as overridden.
    void valuesEdited();

private:
    // GW-ADAPT: emits valuesEdited() unless a programmatic update is running.
    void notifyEdited();
    int m_suppressEdits = 0;   // GW-ADAPT: > 0 inside setValues()/count sync

    // Creates (but does not place) the appropriate input widget for a single
    // field, per its FieldType (QLineEdit for FilePath/String, QSpinBox for
    // Int, QDoubleSpinBox for Float -- except an Int field with a non-empty
    // options list, which gets a QComboBox of its (value, label) pairs
    // instead), seeded with field.defaultValue. Applies field.help as the
    // widget's tooltip when non-empty. Shared by Line rendering and by each
    // row of a CountedList/RepeatGroup; the caller reparents it by adding it
    // to a layout.
    QWidget *createFieldWidget(const ParameterField &field);
    QVariant fieldWidgetValue(FieldType type, QWidget *widget) const;
    void setFieldWidgetValue(FieldType type, QWidget *widget, const QVariant &value);

    struct RowScope; // defined below ListState; the two are mutually recursive.

    // Bookkeeping shared by CountedList and RepeatGroup so Add/Remove and
    // the bound count field's spinbox can stay in sync. One ListState lives
    // per CountedList/RepeatGroup entry, keyed by name within whichever
    // RowScope it was built into (top-level or a specific repetition row).
    struct ListState {
        QString countField;           // name of the scalar Int field holding N, resolved against the OWNING scope
        QVBoxLayout *rowsLayout = nullptr;
        // CountedList: one widget per row (the row *is* the widget).
        QVector<QWidget*> countedListRowWidgets;
        FieldType itemType = FieldType::Float;        // CountedList only
        // RepeatGroup: itemFields seed each new row's own RowScope, and
        // itemSequence (already resolved via effectiveItemSequence -- either
        // the schema's explicit itemSequence, or itemLines translated into
        // an equivalent flat Line-entry sequence) is what gets built/read/
        // written per row, recursively.
        QVector<ParameterField> itemFields;            // RepeatGroup only
        QVector<SequenceEntry> itemSequence;           // RepeatGroup only, resolved
        QVector<QWidget*> repeatGroupRowContainers;    // one container widget per row
        QVector<std::shared_ptr<RowScope>> repeatGroupRowScopes; // one scope per row (recursive)
    };

    // A per-row (or top-level) rendering scope: the field pool this level of
    // the sequence resolves names against, plus the widgets/lists built for
    // it. countFieldOwners tracks ALL CountedList/RepeatGroup entries bound
    // to a given countField WITHIN THIS SCOPE (a QVector, not a single
    // owner) so lists sharing one countField can be kept synchronized
    // instead of silently overwriting each other's registration.
    struct RowScope {
        QMap<QString, ParameterField> fieldsByName;
        QMap<QString, QWidget*> fieldWidgets;              // this scope's own Line widgets
        QMap<QString, ListState> countedLists;             // keyed by countedListName, this scope only
        QMap<QString, ListState> repeatGroups;             // keyed by repeatGroupName, this scope only
        QMap<QString, QVector<QString>> countFieldOwners;  // countField -> owner list/group names, this scope only
    };

    // Builds widgets for `sequence` into `scope`/`layout`, recursing into
    // RepeatGroup entries' own itemSequence with a fresh per-row RowScope.
    // Mirrors ParFile.cpp's writeSequence/readSequence recursive shape.
    void buildSequenceInto(const QVector<SequenceEntry> &sequence, RowScope &scope, QVBoxLayout *layout);
    void buildLineInto(const SequenceEntry &entry, RowScope &scope, QVBoxLayout *layout);
    void buildCountedListInto(const SequenceEntry &entry, RowScope &scope, QVBoxLayout *layout);
    void buildRepeatGroupInto(const SequenceEntry &entry, RowScope &scope, QVBoxLayout *layout);

    void addCountedListRow(RowScope &scope, const QString &listName, const QVariant &value = QVariant());
    void removeCountedListRow(RowScope &scope, const QString &listName);
    void addRepeatGroupRow(RowScope &scope, const QString &groupName, const QVariantMap &values = QVariantMap());
    void removeRepeatGroupRow(RowScope &scope, const QString &groupName);
    void syncCountFieldWidget(RowScope &scope, const QString &countField, int rowCount);

    // Synchronized add/remove: given a countField, adds/removes one row to
    // EVERY CountedList/RepeatGroup bound to it within `scope`. Every
    // Add/Remove button for an entry sharing a countField calls this (via
    // its own scope) instead of touching its own list alone, so sibling
    // lists/groups can never drift apart.
    void addRowForCountField(RowScope &scope, const QString &countField);
    void removeRowForCountField(RowScope &scope, const QString &countField);

    // Recursive value extraction/application mirroring ParFile.cpp's
    // writeSequence/readSequence, but reading from/writing to this widget's
    // live widgets instead of a .par file.
    QVariantMap scopeValues(const QVector<SequenceEntry> &sequence, const RowScope &scope) const;
    void setScopeValues(const QVector<SequenceEntry> &sequence, RowScope &scope, const QVariantMap &values);

    ProgramSchema m_schema;
    RowScope m_rootScope;
};
