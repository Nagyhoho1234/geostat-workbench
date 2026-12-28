#include "toolbox/bound_form_widget.hpp"

#include "gui/ParameterFormWidget.h"

#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <set>
#include <utility>

namespace gw::ui {

namespace {

constexpr const char* kLinkedMark = "\U0001F517 ";      // 🔗
constexpr const char* kOverriddenMark = "\U0001F4CC ";  // 📌
constexpr const char* kPinnedMark = "\U0001F512 ";      // 🔒

QString qs(const std::string& s) { return QString::fromStdString(s); }

QString state_name(FieldState s) {
    switch (s) {
        case FieldState::Linked: return QStringLiteral("linked");
        case FieldState::Overridden: return QStringLiteral("overridden");
        case FieldState::Pinned: return QStringLiteral("pinned");
        case FieldState::Unbound: break;
    }
    return QStringLiteral("unbound");
}

QString marker(FieldState s) {
    switch (s) {
        case FieldState::Linked: return QString::fromUtf8(kLinkedMark);
        case FieldState::Overridden: return QString::fromUtf8(kOverriddenMark);
        case FieldState::Pinned: return QString::fromUtf8(kPinnedMark);
        case FieldState::Unbound: break;
    }
    return {};
}

QString error_text(const Error& e) {
    QString t = qs(e.detail.empty() ? e.message : e.detail);
    if (!e.detail.empty() && !e.message.empty() && e.detail.find(e.message) == std::string::npos)
        t += QStringLiteral(" (") + qs(e.message) + QStringLiteral(")");
    return t;
}

}  // namespace

struct BoundFormWidget::Target {
    QLabel* label = nullptr;      // Line field
    QWidget* widget = nullptr;    // Line field input
    QGroupBox* box = nullptr;     // counted list / repeat group
};

BoundFormWidget::BoundFormWidget(const ProgramSchema& schema, Project& project, IBinder& binder, QWidget* parent)
    : QWidget(parent), schema_(schema), project_(project), binder_(binder) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* bar = new QHBoxLayout();
    messages_ = new QLabel(this);
    messages_->setWordWrap(true);
    messages_->setTextFormat(Qt::RichText);
    messages_->setVisible(false);
    relink_all_ = new QPushButton(tr("Relink all"), this);
    relink_all_->setToolTip(tr("Drop every override; all bound fields follow their session objects again"));
    relink_all_->setEnabled(false);
    bar->addWidget(messages_, 1);
    bar->addWidget(relink_all_, 0, Qt::AlignTop);
    layout->addLayout(bar);

    form_ = new ParameterFormWidget(schema_, this);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setWidget(form_);
    layout->addWidget(scroll, 1);

    // Remember the original label text of every top-level field and group,
    // and offer Pin/Relink on the label.
    const auto layouts = form_->findChildren<QFormLayout*>();
    for (const ParameterField& f : schema_.fields) {
        QWidget* w = form_->fieldWidget(f.name);
        if (!w) continue;
        for (QFormLayout* fl : layouts) {
            QWidget* lw = fl->labelForField(w);
            if (!lw && w->parentWidget() != form_) lw = fl->labelForField(w->parentWidget());
            if (auto* label = qobject_cast<QLabel*>(lw)) {
                original_labels_[f.name] = label->text();
                label->setContextMenuPolicy(Qt::CustomContextMenu);
                const QString name = f.name;
                connect(label, &QWidget::customContextMenuRequested, this,
                        [this, label, name](const QPoint& p) { showLabelMenu(name, label->mapToGlobal(p)); });
                break;
            }
        }
    }
    for (const SequenceEntry& e : schema_.sequence) {
        if (e.kind == SequenceKind::Line) continue;
        const QString name = e.kind == SequenceKind::RepeatGroup ? e.repeatGroupName : e.countedListName;
        const QString title = e.kind == SequenceKind::RepeatGroup ? e.repeatGroupName : e.itemLabel;
        for (QGroupBox* box : form_->findChildren<QGroupBox*>(Qt::FindDirectChildrenOnly)) {
            if (box->title() != title || box->property("gwField").isValid()) continue;
            box->setProperty("gwField", name);
            original_labels_[name] = title;
            box->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(box, &QWidget::customContextMenuRequested, this,
                    [this, box, name](const QPoint& p) { showLabelMenu(name, box->mapToGlobal(p)); });
            break;
        }
    }

    connect(form_, &ParameterFormWidget::valuesEdited, this, &BoundFormWidget::onFormEdited);
    connect(relink_all_, &QPushButton::clicked, this, &BoundFormWidget::relinkAll);

    subscription_ = project_.subscribe([this](std::span<const ChangeEvent> ev) { onProjectEvents(ev); });
    rebind();
}

BoundFormWidget::~BoundFormWidget() {
    if (subscription_ >= 0) project_.unsubscribe(subscription_);
}

QVariantMap BoundFormWidget::values() const { return form_->values(); }

nlohmann::json BoundFormWidget::overridesJson() const {
    nlohmann::json o = nlohmann::json::object();
    for (const auto& [k, v] : overrides_) o[k.toStdString()] = to_json(v);
    return o;
}

// ---- state ---------------------------------------------------------------------------

namespace {
// Count field -> the top-level list/group it counts (the count follows the rows).
QString counted_by(const ProgramSchema& schema, const QString& field) {
    for (const SequenceEntry& e : schema.sequence) {
        if (e.kind == SequenceKind::RepeatGroup && e.countField == field) return e.repeatGroupName;
        if (e.kind == SequenceKind::CountedList && e.countField == field) return e.countedListName;
    }
    return {};
}
}  // namespace

FieldState BoundFormWidget::fieldState(const QString& field) const {
    const std::string f = field.toStdString();
    const FieldBinding* b = fresh_.binding(f);
    if (const QString group = counted_by(schema_, field); !group.isEmpty() && fresh_.binding(group.toStdString())) {
        if (overrides_.count(group)) return fieldState(group);
    }
    auto ov = overrides_.find(field);
    if (ov != overrides_.end()) {
        if (b && fresh_.values.contains(field) && same_value(ov->second, fresh_.values.value(field)))
            return FieldState::Pinned;
        return FieldState::Overridden;
    }
    return b ? FieldState::Linked : FieldState::Unbound;
}

QString BoundFormWidget::fieldToolTip(const QString& field) const {
    const FieldState state = fieldState(field);
    if (state == FieldState::Unbound) return {};
    const FieldBinding* b = fresh_.binding(field.toStdString());
    QString src = b ? describe_source(project_, b->source, b->rev) : QString();
    if (b && !b->notes.empty()) {
        QStringList notes;
        for (const auto& n : b->notes) notes << qs(n);
        src += QStringLiteral(", converted: ") + notes.join(QStringLiteral("; "));
    }
    switch (state) {
        case FieldState::Linked:
            return tr("Linked to %1.\nRight-click to pin the current value.").arg(src);
        case FieldState::Overridden:
            return src.isEmpty() ? tr("Overridden: your value is kept (the source is no longer bound).\nRight-click to relink.")
                                 : tr("Overridden: your value is kept.\nSource: %1.\nRight-click to relink.").arg(src);
        case FieldState::Pinned:
            return tr("Pinned: frozen at the current value of %1; it does not follow later changes.\nRight-click to relink.").arg(src);
        case FieldState::Unbound: break;
    }
    return {};
}

QStringList BoundFormWidget::boundFields() const {
    QStringList out;
    for (const auto& b : fresh_.bindings) out << qs(b.field);
    return out;
}

QStringList BoundFormWidget::overriddenFields() const {
    QStringList out;
    for (const auto& [k, v] : overrides_) out << k;
    return out;
}

QStringList BoundFormWidget::warnings() const {
    QStringList out;
    for (const auto& w : effective_.warnings) out << qs(w);
    return out;
}

QStringList BoundFormWidget::blockingRefusals() const {
    QStringList out;
    for (const auto& r : effective_.refusals) {
        bool resolved = !r.fields.empty();
        for (const auto& f : r.fields)
            if (!overrides_.count(qs(f))) resolved = false;
        if (!resolved) out << qs(r.message);
    }
    return out;
}

bool BoundFormWidget::canRun() const { return bind_error_.isEmpty() && blockingRefusals().isEmpty(); }

BoundParameters BoundFormWidget::boundParametersForRun() const {
    BoundParameters bp = effective_;
    bp.values = form_->values();
    for (auto& b : bp.bindings) b.overridden = overrides_.count(qs(b.field)) > 0;
    return bp;
}

QString BoundFormWidget::displayedLabel(const QString& field) const {
    const Target t = targetFor(field);
    if (t.label) return t.label->text();
    if (t.box) return t.box->title();
    return {};
}

BoundFormWidget::Target BoundFormWidget::targetFor(const QString& field) const {
    Target t;
    if (QWidget* w = form_->fieldWidget(field)) {
        t.widget = w;
        for (QFormLayout* fl : form_->findChildren<QFormLayout*>()) {
            QWidget* lw = fl->labelForField(w);
            if (!lw && w->parentWidget() != form_) lw = fl->labelForField(w->parentWidget());
            if ((t.label = qobject_cast<QLabel*>(lw))) break;
        }
        return t;
    }
    for (QGroupBox* box : form_->findChildren<QGroupBox*>(Qt::FindDirectChildrenOnly))
        if (box->property("gwField").toString() == field) { t.box = box; break; }
    return t;
}

// ---- binding -------------------------------------------------------------------------

void BoundFormWidget::rebind() {
    QVariantMap user = form_->values();
    for (const auto& [k, v] : overrides_) user.insert(k, v);

    auto fresh = binder_.bind(schema_, project_, user, {});
    if (!fresh) {
        bind_error_ = error_text(fresh.error());
        fresh_ = {};
        effective_ = {};
        linked_values_.clear();
        applyMarkers();
        updateMessages();
        emit bindingStateChanged();
        return;
    }
    bind_error_.clear();
    fresh_ = std::move(fresh).value();
    if (overrides_.empty()) {
        effective_ = fresh_;
    } else {
        std::set<std::string> ov;
        for (const auto& [k, v] : overrides_) ov.insert(k.toStdString());
        auto eff = binder_.bind(schema_, project_, user, ov);
        if (eff) effective_ = std::move(eff).value();
        else { bind_error_ = error_text(eff.error()); effective_ = fresh_; }
    }

    // Write linked fields (and kept overrides); touch only what differs so a
    // field being typed in keeps its cursor.
    const QVariantMap current = form_->values();
    QVariantMap apply;
    for (const auto& b : fresh_.bindings) {
        const QString f = qs(b.field);
        if (overrides_.count(f) || !fresh_.values.contains(f)) continue;
        if (!same_value(current.value(f), fresh_.values.value(f))) apply.insert(f, fresh_.values.value(f));
    }
    for (const auto& [k, v] : overrides_)
        if (!same_value(current.value(k), v)) apply.insert(k, v);
    if (!apply.isEmpty()) {
        applying_ = true;
        form_->setValues(apply);
        applying_ = false;
    }
    const QVariantMap now = apply.isEmpty() ? current : form_->values();
    linked_values_.clear();
    for (const auto& b : fresh_.bindings) {
        const QString f = qs(b.field);
        if (!overrides_.count(f)) linked_values_[f] = now.value(f);
    }
    applyMarkers();
    updateMessages();
    emit bindingStateChanged();
}

void BoundFormWidget::onFormEdited() {
    if (applying_) return;
    const QVariantMap cur = form_->values();
    bool changed = false;
    for (const auto& b : fresh_.bindings) {
        const QString f = qs(b.field);
        if (const QString group = counted_by(schema_, f); !group.isEmpty() && fresh_.binding(group.toStdString()))
            continue;   // follows its list/group
        auto ov = overrides_.find(f);
        if (ov != overrides_.end()) {
            if (!same_value(ov->second, cur.value(f))) { ov->second = cur.value(f); changed = true; }
            continue;
        }
        auto lv = linked_values_.find(f);
        if (lv != linked_values_.end() && !same_value(lv->second, cur.value(f))) {
            setOverride(f, cur.value(f));
            changed = true;
        }
    }
    if (changed) rebind();
}

void BoundFormWidget::setOverride(const QString& field, std::optional<QVariant> value) {
    const bool had = overrides_.count(field) > 0;
    if (value) overrides_[field] = *value;
    else overrides_.erase(field);
    if (!parameter_set_) return;
    // Persist the pin/relink (one undo entry). Later value changes of an
    // already pinned field are written with the parameter set (ToolboxPanel).
    if (value && had) return;
    if (!value && !had) return;
    self_edit_ = true;
    auto r = project_.execute(set_binding_override(
        project_, *parameter_set_, field.toStdString(),
        value ? std::optional<nlohmann::json>(to_json(*value)) : std::nullopt));
    self_edit_ = false;
    (void)r;   // a removed parameter set is detached by onProjectEvents
}

void BoundFormWidget::relink(const QString& field) {
    if (!overrides_.count(field)) return;
    setOverride(field, std::nullopt);
    rebind();
}

void BoundFormWidget::relinkAll() {
    const QStringList fields = overriddenFields();
    for (const QString& f : fields) setOverride(f, std::nullopt);
    rebind();
}

void BoundFormWidget::pin(const QString& field) {
    if (overrides_.count(field) || !fresh_.binding(field.toStdString())) return;
    setOverride(field, form_->values().value(field));
    rebind();
}

BoundFormWidget::ImportSummary BoundFormWidget::importValues(const QVariantMap& values,
                                                             const QSet<QString>& keepLinked,
                                                             const QSet<QString>& plain) {
    ImportSummary s;
    QVariantMap apply;
    std::map<QString, QVariant> ov = overrides_;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        const QString& f = it.key();
        const bool bound = fresh_.binding(f.toStdString()) != nullptr && !plain.contains(f);
        if (bound && keepLinked.contains(f)) {
            s.keptLinked << f;
            continue;
        }
        apply.insert(f, it.value());
        if (bound) {
            ov[f] = it.value();
            s.overridden << f;
        } else {
            s.set << f;
        }
    }
    // The count of an overridden list/group is kept with it (the binder keeps
    // the user's lists only when their count is pinned too).
    for (const SequenceEntry& e : schema_.sequence) {
        if (e.kind == SequenceKind::Line) continue;
        const QString group = e.kind == SequenceKind::RepeatGroup ? e.repeatGroupName : e.countedListName;
        if (!s.overridden.contains(group) || e.countField.isEmpty() || !apply.contains(e.countField)) continue;
        if (s.overridden.contains(e.countField)) continue;
        ov[e.countField] = apply.value(e.countField);
        s.set.removeAll(e.countField);
        s.overridden << e.countField;
    }
    overrides_ = std::move(ov);
    if (!apply.isEmpty()) {
        applying_ = true;
        form_->setValues(apply);
        applying_ = false;
    }
    if (parameter_set_) {
        if (const auto* cur = project_.get(Ref<ParameterSet>{*parameter_set_})) {
            ParameterSet ps = *cur;
            ps.values = to_json(form_->values());
            ps.overrides.clear();
            for (const auto& [k, v] : overrides_) ps.overrides[k.toStdString()] = to_json(v);
            self_edit_ = true;
            (void)project_.execute(replace_object(project_, *parameter_set_, ps));
            self_edit_ = false;
        }
    }
    rebind();
    return s;
}

// ---- parameter set / project events ----------------------------------------------------

void BoundFormWidget::setParameterSet(std::optional<ObjectId> parameter_set) {
    parameter_set_ = parameter_set;
    if (parameter_set_) loadFromParameterSet();
}

void BoundFormWidget::loadFromParameterSet() {
    const auto* ps = project_.get(Ref<ParameterSet>{*parameter_set_});
    if (!ps) { parameter_set_.reset(); return; }
    const QVariantMap stored = to_qvariant_map(ps->values);
    if (!stored.isEmpty()) {
        applying_ = true;
        form_->setValues(stored);
        applying_ = false;
    }
    overrides_.clear();
    for (const auto& [k, v] : ps->overrides) overrides_[qs(k)] = to_qvariant(v);
    rebind();
}

void BoundFormWidget::onProjectEvents(std::span<const ChangeEvent> events) {
    bool reload = false, need = false;
    for (const ChangeEvent& e : events) {
        if (parameter_set_ && e.id == *parameter_set_) {
            if (self_edit_) continue;
            if (e.change == ChangeKind::Removed) parameter_set_.reset();
            else if (e.change == ChangeKind::Modified || e.change == ChangeKind::Added) reload = true;
            continue;
        }
        switch (e.change) {
            case ChangeKind::ActiveChanged:
            case ChangeKind::SettingsChanged:   // fix round B: binding options are project settings
                need = true;
                break;
            case ChangeKind::Modified:
            case ChangeKind::Removed:
            case ChangeKind::Added:
                for (const auto& b : fresh_.bindings)
                    if (b.source == e.id) { need = true; break; }
                break;
            default:
                break;
        }
    }
    if (reload) loadFromParameterSet();
    else if (need) rebind();
}

// ---- presentation ------------------------------------------------------------------------

void BoundFormWidget::applyMarkers() {
    for (const auto& [field, original] : original_labels_) {
        const FieldState s = fieldState(field);
        const Target t = targetFor(field);
        const QString text = marker(s) + original;
        const QString tip = fieldToolTip(field);
        if (t.label) {
            t.label->setText(text);
            t.label->setToolTip(tip);
        }
        if (t.box) {
            t.box->setTitle(text);
            t.box->setToolTip(tip);
            t.box->setProperty("gwBinding", state_name(s));
        }
        if (t.widget) t.widget->setProperty("gwBinding", state_name(s));
    }
    relink_all_->setEnabled(!overrides_.empty());
}

void BoundFormWidget::updateMessages() {
    QStringList lines;
    if (!bind_error_.isEmpty())
        lines << QStringLiteral("<span style='color:#b00020'>%1</span>").arg(bind_error_.toHtmlEscaped());
    for (const QString& r : blockingRefusals())
        lines << QStringLiteral("<span style='color:#b00020'>%1</span>").arg(r.toHtmlEscaped());
    for (const QString& w : warnings())
        lines << QStringLiteral("<span style='color:#9a6700'>%1</span>").arg(w.toHtmlEscaped());
    messages_->setText(lines.join(QStringLiteral("<br>")));
    messages_->setVisible(!lines.isEmpty());
    // Refusals also show on the blocked group (variogram section).
    for (const auto& r : effective_.refusals)
        for (const auto& f : r.fields)
            if (QGroupBox* box = targetFor(qs(f)).box)
                box->setToolTip(box->toolTip() + QStringLiteral("\n") + qs(r.message));
    const bool can = canRun();
    if (can != last_can_run_) {
        last_can_run_ = can;
        emit runnableChanged(can);
    }
}

void BoundFormWidget::showLabelMenu(const QString& field, const QPoint& globalPos) {
    const FieldState s = fieldState(field);
    if (s == FieldState::Unbound) return;
    QMenu menu(this);
    QAction* pinAct = menu.addAction(tr("Pin current value"));
    pinAct->setEnabled(s == FieldState::Linked);
    QAction* relinkAct = menu.addAction(tr("Relink to source"));
    relinkAct->setEnabled(s == FieldState::Overridden || s == FieldState::Pinned);
    QAction* chosen = menu.exec(globalPos);
    if (chosen == pinAct) pin(field);
    else if (chosen == relinkAct) relink(field);
}

}  // namespace gw::ui
