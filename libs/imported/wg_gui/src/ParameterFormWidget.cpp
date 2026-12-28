#include "ParameterFormWidget.h"
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QLineEdit>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QFileDialog>
#include <QDir>
#include <QFileInfo>
#include <QLocale>    // GW-ADAPT
#include <algorithm>  // GW-ADAPT
#include <cfloat>     // GW-ADAPT
#include <climits>    // GW-ADAPT
#include <cmath>      // GW-ADAPT

// GW-ADAPT (review N-41): a double spin box that neither rounds to a fixed
// number of decimals nor clamps to +-1e9: it shows and accepts any finite
// double in C-locale %g / scientific notation ("5e-7", "1e21"). Values set by
// the binder therefore read back unchanged through value().
namespace {
class ScientificSpinBox : public QDoubleSpinBox {
public:
    explicit ScientificSpinBox(QWidget *parent = nullptr) : QDoubleSpinBox(parent) {
        setDecimals(DBL_MAX_10_EXP + DBL_DIG);   // Qt's maximum: no rounding of the value
        setRange(-DBL_MAX, DBL_MAX);
    }
    QString textFromValue(double v) const override { return QLocale::c().toString(v, 'g', 15); }
    double valueFromText(const QString &text) const override {
        bool ok = false;
        const double v = QLocale::c().toDouble(cleaned(text), &ok);
        return ok ? v : value();
    }
    QValidator::State validate(QString &text, int &) const override {
        const QString t = cleaned(text);
        if (t.isEmpty() || t == QLatin1String("-") || t == QLatin1String("+")) return QValidator::Intermediate;
        bool ok = false;
        const double v = QLocale::c().toDouble(t, &ok);
        if (ok && std::isfinite(v)) return v < minimum() || v > maximum() ? QValidator::Intermediate : QValidator::Acceptable;
        for (QChar c : t)
            if (!c.isDigit() && !QStringLiteral("+-.eE").contains(c)) return QValidator::Invalid;
        return QValidator::Intermediate;   // "1e", "2.5e-" while typing
    }
    void fixup(QString &text) const override { text = textFromValue(value()); }

private:
    QString cleaned(const QString &text) const {
        QString t = text.trimmed();
        if (!prefix().isEmpty() && t.startsWith(prefix())) t = t.mid(prefix().size());
        if (!suffix().isEmpty() && t.endsWith(suffix())) t.chop(suffix().size());
        return t.trimmed();
    }
};
}  // namespace

ParameterFormWidget::ParameterFormWidget(const ProgramSchema &schema, QWidget *parent)
    : QWidget(parent), m_schema(schema) {
    for (const ParameterField &field : m_schema.fields) {
        m_rootScope.fieldsByName.insert(field.name, field);
    }

    auto *outerLayout = new QVBoxLayout(this);
    buildSequenceInto(m_schema.sequence, m_rootScope, outerLayout);
    outerLayout->addStretch();
}

QWidget *ParameterFormWidget::createFieldWidget(const ParameterField &field) {
    QWidget *widget = nullptr;
    switch (field.type) {
        case FieldType::Int: {
            // Opt-in: an Int field with a non-empty "options" list renders as
            // a QComboBox of coded (value, label) pairs instead of a bare
            // QSpinBox. Absent options (every field on every currently-
            // shipped schema except the few this feature was applied to) ->
            // identical QSpinBox behavior as before this feature existed.
            if (!field.options.isEmpty()) {
                auto *combo = new QComboBox();
                for (const FieldOption &opt : field.options)
                    combo->addItem(opt.label, opt.value);
                int idx = combo->findData(field.defaultValue.toInt());
                combo->setCurrentIndex(idx >= 0 ? idx : 0);
                widget = combo;
            } else {
                auto *spin = new QSpinBox();
                // GW-ADAPT (review N-41): the schema's range, else the full int range
                // (GSLIB seeds go up to 2^31-1).
                auto bound = [](std::optional<double> v, int fallback) {
                    return v ? static_cast<int>(std::clamp(*v, double(INT_MIN), double(INT_MAX))) : fallback;
                };
                spin->setRange(bound(field.minimum, INT_MIN), bound(field.maximum, INT_MAX));
                spin->setValue(field.defaultValue.toInt());
                widget = spin;
            }
            break;
        }
        case FieldType::Float: {
            // GW-ADAPT (review N-41): scientific input, no rounding, schema range.
            auto *spin = new ScientificSpinBox();
            spin->setRange(field.minimum.value_or(-DBL_MAX), field.maximum.value_or(DBL_MAX));
            spin->setValue(field.defaultValue.toDouble());
            widget = spin;
            break;
        }
        case FieldType::String:
        case FieldType::FilePath: {
            auto *edit = new QLineEdit(field.defaultValue.toString());
            widget = edit;
            break;
        }
    }
    if (widget && !field.help.isEmpty())
        widget->setToolTip(field.help);
    // GW-ADAPT: report user edits (connected after the default is set, so
    // construction does not count as an edit).
    if (auto *combo = qobject_cast<QComboBox*>(widget))
        connect(combo, &QComboBox::currentIndexChanged, this, &ParameterFormWidget::notifyEdited);
    else if (auto *spin = qobject_cast<QSpinBox*>(widget))
        connect(spin, &QSpinBox::valueChanged, this, &ParameterFormWidget::notifyEdited);
    else if (auto *dspin = qobject_cast<QDoubleSpinBox*>(widget))
        connect(dspin, &QDoubleSpinBox::valueChanged, this, &ParameterFormWidget::notifyEdited);
    else if (auto *edit = qobject_cast<QLineEdit*>(widget))
        connect(edit, &QLineEdit::textChanged, this, &ParameterFormWidget::notifyEdited);
    return widget;
}

// GW-ADAPT
void ParameterFormWidget::notifyEdited() {
    if (m_suppressEdits == 0)
        emit valuesEdited();
}

QVariant ParameterFormWidget::fieldWidgetValue(FieldType type, QWidget *widget) const {
    switch (type) {
        case FieldType::Int: {
            // An options-bearing Int field's widget is a QComboBox (see
            // createFieldWidget); every other Int field's widget stays a
            // QSpinBox exactly as before. Check QComboBox first since it's
            // the more specific case.
            if (auto *combo = qobject_cast<QComboBox*>(widget))
                return QVariant(combo->currentData().toInt());
            auto *spinBox = qobject_cast<QSpinBox*>(widget);
            return spinBox ? QVariant(spinBox->value()) : QVariant();
        }
        case FieldType::Float: {
            auto *spinBox = qobject_cast<QDoubleSpinBox*>(widget);
            return spinBox ? QVariant(spinBox->value()) : QVariant();
        }
        case FieldType::String:
        case FieldType::FilePath: {
            auto *lineEdit = qobject_cast<QLineEdit*>(widget);
            return lineEdit ? QVariant(lineEdit->text()) : QVariant();
        }
    }
    return QVariant();
}

void ParameterFormWidget::setFieldWidgetValue(FieldType type, QWidget *widget, const QVariant &value) {
    switch (type) {
        case FieldType::Int: {
            if (auto *combo = qobject_cast<QComboBox*>(widget)) {
                int idx = combo->findData(value.toInt());
                if (idx >= 0) combo->setCurrentIndex(idx);
                break;
            }
            auto *spinBox = qobject_cast<QSpinBox*>(widget);
            if (spinBox) spinBox->setValue(value.toInt());
            break;
        }
        case FieldType::Float: {
            auto *spinBox = qobject_cast<QDoubleSpinBox*>(widget);
            if (spinBox) spinBox->setValue(value.toDouble());
            break;
        }
        case FieldType::String:
        case FieldType::FilePath: {
            auto *lineEdit = qobject_cast<QLineEdit*>(widget);
            if (lineEdit) lineEdit->setText(value.toString());
            break;
        }
    }
}

void ParameterFormWidget::buildSequenceInto(const QVector<SequenceEntry> &sequence, RowScope &scope, QVBoxLayout *layout) {
    for (const SequenceEntry &entry : sequence) {
        switch (entry.kind) {
            case SequenceKind::Line:
                buildLineInto(entry, scope, layout);
                break;
            case SequenceKind::CountedList:
                buildCountedListInto(entry, scope, layout);
                break;
            case SequenceKind::RepeatGroup:
                buildRepeatGroupInto(entry, scope, layout);
                break;
        }
    }

    // Disable every count field's own spinbox now that this scope's whole
    // sequence is built: once a CountedList/RepeatGroup within this scope is
    // bound to a count field, its row list becomes the source of truth,
    // regardless of whether the field's Line entry appeared before or after
    // the list in the sequence. Applies per-scope so a nested RepeatGroup's
    // own local count field (e.g. IK3D's per-threshold "nst") gets the same
    // treatment as a top-level one.
    for (auto it = scope.countFieldOwners.constBegin(); it != scope.countFieldOwners.constEnd(); ++it) {
        if (scope.fieldWidgets.contains(it.key()))
            scope.fieldWidgets[it.key()]->setEnabled(false);
    }
}

void ParameterFormWidget::buildLineInto(const SequenceEntry &entry, RowScope &scope, QVBoxLayout *layout) {
    auto *formLayout = new QFormLayout();
    for (const QString &fieldName : entry.lineFields) {
        if (!scope.fieldsByName.contains(fieldName))
            continue;
        const ParameterField &field = scope.fieldsByName[fieldName];
        QWidget *widget = createFieldWidget(field);
        scope.fieldWidgets.insert(fieldName, widget);

        if (field.type == FieldType::FilePath) {
            // Composite container: the SAME QLineEdit object (already
            // registered in scope.fieldWidgets above, so values()/
            // setValues() keep finding it by name) plus a "..." browse
            // button, laid out side by side and placed into the form row
            // as a single widget.
            auto *lineEdit = qobject_cast<QLineEdit*>(widget);
            auto *container = new QWidget();
            auto *rowLayout = new QHBoxLayout(container);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            rowLayout->addWidget(widget);

            auto *browseButton = new QPushButton(QStringLiteral("…"), container);
            rowLayout->addWidget(browseButton);

            // The schema-wide convention (non-negotiable across every
            // schema) is that a program's one output file field is always
            // named exactly "outfile" -- use a save dialog (file need not
            // exist yet) for that field, and an open dialog (file should
            // already exist) for every other FilePath field.
            const bool isOutputField = (fieldName == QStringLiteral("outfile"));
            connect(browseButton, &QPushButton::clicked, this, [this, lineEdit, isOutputField]() {
                QString startDir = QDir::currentPath();
                if (lineEdit && !lineEdit->text().isEmpty()) {
                    QFileInfo info(lineEdit->text());
                    QDir candidateDir = info.isDir() ? QDir(info.filePath()) : info.dir();
                    if (candidateDir.exists())
                        startDir = candidateDir.absolutePath();
                }

                const QString selected = isOutputField
                    ? QFileDialog::getSaveFileName(this, QString(), startDir)
                    : QFileDialog::getOpenFileName(this, QString(), startDir);

                if (!selected.isEmpty() && lineEdit)
                    lineEdit->setText(selected);
            });

            formLayout->addRow(field.label, container);
        } else {
            formLayout->addRow(field.label, widget);
        }
    }
    layout->addLayout(formLayout);
}

void ParameterFormWidget::buildCountedListInto(const SequenceEntry &entry, RowScope &scope, QVBoxLayout *layout) {
    auto *box = new QGroupBox(entry.itemLabel);
    auto *boxLayout = new QVBoxLayout(box);
    auto *rowsLayout = new QVBoxLayout();
    boxLayout->addLayout(rowsLayout);

    auto *buttonsLayout = new QHBoxLayout();
    auto *addButton = new QPushButton("Add", box);
    auto *removeButton = new QPushButton("Remove", box);
    buttonsLayout->addWidget(addButton);
    buttonsLayout->addWidget(removeButton);
    buttonsLayout->addStretch();
    boxLayout->addLayout(buttonsLayout);

    layout->addWidget(box);

    ListState state;
    state.countField = entry.countField;
    state.rowsLayout = rowsLayout;
    state.itemType = entry.itemType;
    scope.countedLists.insert(entry.countedListName, state);
    scope.countFieldOwners[entry.countField].append(entry.countedListName);

    RowScope *scopePtr = &scope;
    const QString countField = entry.countField;
    connect(addButton, &QPushButton::clicked, this, [this, scopePtr, countField]() {
        addRowForCountField(*scopePtr, countField);
    });
    connect(removeButton, &QPushButton::clicked, this, [this, scopePtr, countField]() {
        removeRowForCountField(*scopePtr, countField);
    });

    // Initial rows are seeded per-entry (not via the synchronized
    // add-for-countField path): at this point in construction, sibling
    // entries sharing the same countField may not be registered yet, and
    // since every owner reads the SAME field's default value, seeding each
    // independently already produces matching row counts.
    const QString listName = entry.countedListName;
    int defaultCount = scope.fieldsByName.contains(entry.countField)
        ? scope.fieldsByName[entry.countField].defaultValue.toInt() : 0;
    for (int i = 0; i < defaultCount; ++i)
        addCountedListRow(scope, listName);
}

void ParameterFormWidget::buildRepeatGroupInto(const SequenceEntry &entry, RowScope &scope, QVBoxLayout *layout) {
    auto *box = new QGroupBox(entry.repeatGroupName);
    auto *boxLayout = new QVBoxLayout(box);
    auto *rowsLayout = new QVBoxLayout();
    boxLayout->addLayout(rowsLayout);

    auto *buttonsLayout = new QHBoxLayout();
    auto *addButton = new QPushButton("Add", box);
    auto *removeButton = new QPushButton("Remove", box);
    buttonsLayout->addWidget(addButton);
    buttonsLayout->addWidget(removeButton);
    buttonsLayout->addStretch();
    boxLayout->addLayout(buttonsLayout);

    layout->addWidget(box);

    ListState state;
    state.countField = entry.countField;
    state.rowsLayout = rowsLayout;
    state.itemFields = entry.itemFields;
    state.itemSequence = effectiveItemSequence(entry);
    scope.repeatGroups.insert(entry.repeatGroupName, state);
    scope.countFieldOwners[entry.countField].append(entry.repeatGroupName);

    RowScope *scopePtr = &scope;
    const QString countField = entry.countField;
    connect(addButton, &QPushButton::clicked, this, [this, scopePtr, countField]() {
        addRowForCountField(*scopePtr, countField);
    });
    connect(removeButton, &QPushButton::clicked, this, [this, scopePtr, countField]() {
        removeRowForCountField(*scopePtr, countField);
    });

    // See buildCountedListInto's comment: seeding per-entry (not via the
    // synchronized path) is safe because every owner of a shared countField
    // reads the same field's default value.
    const QString groupName = entry.repeatGroupName;
    int defaultCount = scope.fieldsByName.contains(entry.countField)
        ? scope.fieldsByName[entry.countField].defaultValue.toInt() : 0;
    for (int i = 0; i < defaultCount; ++i)
        addRepeatGroupRow(scope, groupName);
}

void ParameterFormWidget::addCountedListRow(RowScope &scope, const QString &listName, const QVariant &value) {
    if (!scope.countedLists.contains(listName))
        return;
    ListState &state = scope.countedLists[listName];

    ParameterField itemField{listName, state.itemType, QString(), QVariant()};
    QWidget *rowWidget = createFieldWidget(itemField);
    if (value.isValid())
        setFieldWidgetValue(state.itemType, rowWidget, value);

    state.rowsLayout->addWidget(rowWidget);
    state.countedListRowWidgets.append(rowWidget);

    syncCountFieldWidget(scope, state.countField, state.countedListRowWidgets.size());
}

void ParameterFormWidget::removeCountedListRow(RowScope &scope, const QString &listName) {
    if (!scope.countedLists.contains(listName))
        return;
    ListState &state = scope.countedLists[listName];
    if (state.countedListRowWidgets.isEmpty())
        return;

    QWidget *last = state.countedListRowWidgets.takeLast();
    state.rowsLayout->removeWidget(last);
    last->deleteLater();

    syncCountFieldWidget(scope, state.countField, state.countedListRowWidgets.size());
}

void ParameterFormWidget::addRepeatGroupRow(RowScope &scope, const QString &groupName, const QVariantMap &rowValues) {
    if (!scope.repeatGroups.contains(groupName))
        return;
    ListState &state = scope.repeatGroups[groupName];

    auto *rowContainer = new QWidget();
    auto *rowLayout = new QVBoxLayout(rowContainer);
    rowLayout->setContentsMargins(0, 0, 0, 0);

    auto rowScope = std::make_shared<RowScope>();
    for (const ParameterField &field : state.itemFields)
        rowScope->fieldsByName.insert(field.name, field);

    buildSequenceInto(state.itemSequence, *rowScope, rowLayout);

    if (!rowValues.isEmpty())
        setScopeValues(state.itemSequence, *rowScope, rowValues);

    state.rowsLayout->addWidget(rowContainer);
    state.repeatGroupRowContainers.append(rowContainer);
    state.repeatGroupRowScopes.append(rowScope);

    syncCountFieldWidget(scope, state.countField, state.repeatGroupRowContainers.size());
}

void ParameterFormWidget::removeRepeatGroupRow(RowScope &scope, const QString &groupName) {
    if (!scope.repeatGroups.contains(groupName))
        return;
    ListState &state = scope.repeatGroups[groupName];
    if (state.repeatGroupRowContainers.isEmpty())
        return;

    QWidget *container = state.repeatGroupRowContainers.takeLast();
    state.repeatGroupRowScopes.removeLast();
    state.rowsLayout->removeWidget(container);
    // Deleted synchronously (not deleteLater()): a nested RepeatGroup's own
    // Add/Remove buttons can live inside this container, and their click
    // lambdas capture a raw pointer into the RowScope just destructed
    // above. deleteLater() would leave those buttons alive and clickable
    // (dangling RowScope*) until the next event-loop iteration; this call
    // happens in response to a DIFFERENT widget's click (the outer
    // group's own Add/Remove button, never this container's own
    // descendants), so an immediate delete here is safe -- it's not
    // re-entering the currently-executing slot's own object.
    delete container;

    syncCountFieldWidget(scope, state.countField, state.repeatGroupRowContainers.size());
}

void ParameterFormWidget::syncCountFieldWidget(RowScope &scope, const QString &countField, int rowCount) {
    if (!scope.fieldWidgets.contains(countField))
        return;
    auto *spinBox = qobject_cast<QSpinBox*>(scope.fieldWidgets[countField]);
    ++m_suppressEdits;   // GW-ADAPT: the row change itself is the edit
    if (spinBox)
        spinBox->setValue(rowCount);
    --m_suppressEdits;   // GW-ADAPT
}

void ParameterFormWidget::addRowForCountField(RowScope &scope, const QString &countField) {
    const QVector<QString> owners = scope.countFieldOwners.value(countField);
    for (const QString &owner : owners) {
        if (scope.countedLists.contains(owner))
            addCountedListRow(scope, owner);
        else if (scope.repeatGroups.contains(owner))
            addRepeatGroupRow(scope, owner);
    }
    notifyEdited();   // GW-ADAPT
}

void ParameterFormWidget::removeRowForCountField(RowScope &scope, const QString &countField) {
    const QVector<QString> owners = scope.countFieldOwners.value(countField);
    for (const QString &owner : owners) {
        if (scope.countedLists.contains(owner))
            removeCountedListRow(scope, owner);
        else if (scope.repeatGroups.contains(owner))
            removeRepeatGroupRow(scope, owner);
    }
    notifyEdited();   // GW-ADAPT
}

void ParameterFormWidget::addRowForCountField(const QString &countField) {
    addRowForCountField(m_rootScope, countField);
}

void ParameterFormWidget::removeRowForCountField(const QString &countField) {
    removeRowForCountField(m_rootScope, countField);
}

int ParameterFormWidget::fieldWidgetCount() const {
    return m_rootScope.fieldWidgets.size();
}

QWidget *ParameterFormWidget::fieldWidget(const QString &name) const {
    return m_rootScope.fieldWidgets.value(name, nullptr);
}

QVariantMap ParameterFormWidget::scopeValues(const QVector<SequenceEntry> &sequence, const RowScope &scope) const {
    QVariantMap result;

    for (const SequenceEntry &entry : sequence) {
        switch (entry.kind) {
            case SequenceKind::Line: {
                for (const QString &fieldName : entry.lineFields) {
                    if (!scope.fieldWidgets.contains(fieldName) || !scope.fieldsByName.contains(fieldName))
                        continue;
                    if (scope.countFieldOwners.contains(fieldName)) {
                        // Count fields are derived from the bound lists'
                        // actual row count, not read back from the (now
                        // disabled) spinbox, so the .par stays consistent.
                        // All owners of a shared countField are kept equal
                        // by the synchronized add/remove wiring, so reading
                        // from any one of them (the first, in declaration
                        // order) is safe.
                        const QVector<QString> &owners = scope.countFieldOwners[fieldName];
                        int rowCount = 0;
                        if (!owners.isEmpty()) {
                            const QString &ownerName = owners.first();
                            rowCount = scope.countedLists.contains(ownerName)
                                ? scope.countedLists[ownerName].countedListRowWidgets.size()
                                : scope.repeatGroups.contains(ownerName)
                                    ? scope.repeatGroups[ownerName].repeatGroupRowContainers.size()
                                    : 0;
                        }
                        result[fieldName] = rowCount;
                    } else {
                        const ParameterField &field = scope.fieldsByName[fieldName];
                        result[fieldName] = fieldWidgetValue(field.type, scope.fieldWidgets[fieldName]);
                    }
                }
                break;
            }
            case SequenceKind::CountedList: {
                if (!scope.countedLists.contains(entry.countedListName))
                    break;
                const ListState &state = scope.countedLists[entry.countedListName];
                QVariantList list;
                for (QWidget *widget : state.countedListRowWidgets)
                    list << fieldWidgetValue(state.itemType, widget);
                result[entry.countedListName] = list;
                break;
            }
            case SequenceKind::RepeatGroup: {
                if (!scope.repeatGroups.contains(entry.repeatGroupName))
                    break;
                const ListState &state = scope.repeatGroups[entry.repeatGroupName];
                QVariantList items;
                for (const auto &rowScope : state.repeatGroupRowScopes)
                    items << scopeValues(state.itemSequence, *rowScope);
                result[entry.repeatGroupName] = items;
                break;
            }
        }
    }

    return result;
}

void ParameterFormWidget::setScopeValues(const QVector<SequenceEntry> &sequence, RowScope &scope, const QVariantMap &values) {
    for (const SequenceEntry &entry : sequence) {
        switch (entry.kind) {
            case SequenceKind::Line: {
                for (const QString &fieldName : entry.lineFields) {
                    if (!values.contains(fieldName) || !scope.fieldWidgets.contains(fieldName)
                        || !scope.fieldsByName.contains(fieldName))
                        continue;
                    const ParameterField &field = scope.fieldsByName[fieldName];
                    setFieldWidgetValue(field.type, scope.fieldWidgets[fieldName], values[fieldName]);
                }
                break;
            }
            case SequenceKind::CountedList: {
                if (!values.contains(entry.countedListName) || !scope.countedLists.contains(entry.countedListName))
                    break;
                QVariantList list = values[entry.countedListName].toList();
                ListState &state = scope.countedLists[entry.countedListName];
                while (state.countedListRowWidgets.size() < list.size())
                    addCountedListRow(scope, entry.countedListName);
                while (state.countedListRowWidgets.size() > list.size())
                    removeCountedListRow(scope, entry.countedListName);
                for (int i = 0; i < list.size(); ++i)
                    setFieldWidgetValue(state.itemType, state.countedListRowWidgets[i], list[i]);
                break;
            }
            case SequenceKind::RepeatGroup: {
                if (!values.contains(entry.repeatGroupName) || !scope.repeatGroups.contains(entry.repeatGroupName))
                    break;
                QVariantList items = values[entry.repeatGroupName].toList();
                ListState &state = scope.repeatGroups[entry.repeatGroupName];
                while (state.repeatGroupRowScopes.size() < items.size())
                    addRepeatGroupRow(scope, entry.repeatGroupName);
                while (state.repeatGroupRowScopes.size() > items.size())
                    removeRepeatGroupRow(scope, entry.repeatGroupName);
                for (int i = 0; i < items.size(); ++i) {
                    QVariantMap item = items[i].toMap();
                    setScopeValues(state.itemSequence, *state.repeatGroupRowScopes[i], item);
                }
                break;
            }
        }
    }
}

QVariantMap ParameterFormWidget::values() const {
    return scopeValues(m_schema.sequence, m_rootScope);
}

void ParameterFormWidget::setValues(const QVariantMap &values) {
    ++m_suppressEdits;   // GW-ADAPT: programmatic, not a user edit
    setScopeValues(m_schema.sequence, m_rootScope, values);
    --m_suppressEdits;   // GW-ADAPT
}
