#include "krige/grid_data_dialog.hpp"

#include "gw/app/native_ops.hpp"
#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>
#include <cmath>

namespace gw::ui::krige {

namespace {

using json = nlohmann::json;
using PType = engines::InterpolationParam::Type;

std::optional<ObjectId> current_id(const QComboBox* box) {
    if (!box || box->currentIndex() < 0) return std::nullopt;
    return parseId(box->currentData().toString());
}

bool select_id(QComboBox* box, ObjectId id) {
    const int i = box->findData(idString(id));
    if (i < 0) return false;
    box->setCurrentIndex(i);
    return true;
}

QString number_text(double v) { return QString::number(v, 'g', 17); }

}  // namespace

GridDataDialog::GridDataDialog(Session* session, QWidget* parent) : QDialog(parent), session_(session) {
    setWindowTitle(tr("Grid data"));
    setObjectName(QStringLiteral("gridDataDialog"));
    auto* layout = new QVBoxLayout(this);
    auto* inputs = new QGroupBox(tr("Inputs"), this);
    auto* fi = new QFormLayout(inputs);
    dataset_box_ = new QComboBox(inputs);
    dataset_box_->setObjectName(QStringLiteral("datasetBox"));
    variable_box_ = new QComboBox(inputs);
    variable_box_->setObjectName(QStringLiteral("variableBox"));
    grid_box_ = new QComboBox(inputs);
    grid_box_->setObjectName(QStringLiteral("gridBox"));
    fi->addRow(tr("Dataset"), dataset_box_);
    fi->addRow(tr("Variable"), variable_box_);
    fi->addRow(tr("Grid (2D)"), grid_box_);
    layout->addWidget(inputs);

    auto* method = new QGroupBox(tr("Method"), this);
    auto* fm = new QVBoxLayout(method);
    method_box_ = new QComboBox(method);
    method_box_->setObjectName(QStringLiteral("methodBox"));
    for (const auto& info : session_->services().list(engines::ServiceKind::Interpolator))
        method_box_->addItem(QStringLiteral("%1 (%2)").arg(qstr(info.title), qstr(info.id)), qstr(info.id));
    if (auto d = session_->services().default_id(engines::ServiceKind::Interpolator))
        method_box_->setCurrentIndex(std::max(0, method_box_->findData(qstr(*d))));
    method_box_->setToolTip(tr("Deterministic gridding (no variogram model). Kriging: Analysis > Krige…"));
    fm->addWidget(method_box_);
    form_host_ = new QWidget(method);
    form_host_->setObjectName(QStringLiteral("optionsForm"));
    form_ = new QFormLayout(form_host_);
    fm->addWidget(form_host_);
    layout->addWidget(method);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("statusLabel"));
    status_->setWordWrap(true);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    run_button_ = buttons->addButton(tr("Run"), QDialogButtonBox::ActionRole);
    run_button_->setObjectName(QStringLiteral("runButton"));
    open_button_ = buttons->addButton(tr("Open result"), QDialogButtonBox::ActionRole);
    open_button_->setObjectName(QStringLiteral("openButton"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(run_button_, &QPushButton::clicked, this, [this] { run(); });
    connect(open_button_, &QPushButton::clicked, this, [this] {
        if (last_output_) emit openRequested(*last_output_);
    });
    connect(dataset_box_, &QComboBox::currentIndexChanged, this, [this] {
        if (!reloading_) onDatasetChanged();
    });
    connect(grid_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    connect(method_box_, &QComboBox::currentIndexChanged, this, [this] { rebuildForm(); });
    connect(session_, &Session::projectReplaced, this, [this] {
        last_run_.reset();
        last_output_.reset();
        reloadChoices();
    });
    connect(session_->events(), &ProjectEvents::objectAdded, this, [this] { reloadChoices(); });
    connect(session_->events(), &ProjectEvents::objectRemoved, this, [this] { reloadChoices(); });
    rebuildForm();
    reloadChoices();
}

GridDataDialog::~GridDataDialog() = default;

void GridDataDialog::reloadChoices() {
    const Project& p = session_->project();
    const auto keep_ds = current_id(dataset_box_), keep_g = current_id(grid_box_);
    const QString keep_v = variable_box_->currentText();
    reloading_ = true;
    auto fill = [&](QComboBox* box, ObjectKind kind) {
        box->clear();
        for (ObjectId id : p.list(kind)) box->addItem(qstr(p.name_of(id)), idString(id));
    };
    fill(dataset_box_, ObjectKind::Dataset);
    fill(grid_box_, ObjectKind::GridDef);
    const ActiveSelection& a = p.active();
    auto pick = [&](QComboBox* box, std::optional<ObjectId> keep, std::optional<ObjectId> active) {
        if (keep && select_id(box, *keep)) return;
        if (active && select_id(box, *active)) return;
        if (box->count() > 0) box->setCurrentIndex(box->count() - 1);
    };
    pick(dataset_box_, keep_ds, a.dataset ? std::optional(a.dataset->id) : std::nullopt);
    pick(grid_box_, keep_g, a.grid ? std::optional(a.grid->id) : std::nullopt);
    reloading_ = false;
    onDatasetChanged();
    if (!keep_v.isEmpty()) setVariable(keep_v);
}

void GridDataDialog::onDatasetChanged() {
    const Project& p = session_->project();
    variable_box_->clear();
    const auto id = current_id(dataset_box_);
    const Dataset* ds = id ? p.get(Ref<Dataset>{*id}) : nullptr;
    if (ds) {
        std::vector<std::size_t> order;
        if (auto vars = ds->roles.find(ColumnRole::Variable); vars != ds->roles.end()) order = vars->second;
        std::vector<std::size_t> coords;
        for (ColumnRole r : {ColumnRole::X, ColumnRole::Y, ColumnRole::Z})
            if (auto it = ds->roles.find(r); it != ds->roles.end())
                coords.insert(coords.end(), it->second.begin(), it->second.end());
        for (std::size_t i = 0; i < ds->columns.size(); ++i)
            if (std::find(order.begin(), order.end(), i) == order.end() &&
                std::find(coords.begin(), coords.end(), i) == coords.end())
                order.push_back(i);
        for (std::size_t i : order)
            if (i < ds->columns.size()) variable_box_->addItem(qstr(ds->columns[i].name));
        if (!p.active().variables.empty() && p.active().dataset && p.active().dataset->id == *id)
            setVariable(qstr(p.active().variables.front()));
    }
    updateState();
}

void GridDataDialog::saveForm() {
    if (shown_method_.isEmpty()) return;
    json typed = json::object();
    for (const auto& prm : params_) {
        QWidget* w = fields_.value(qstr(prm.key));
        if (!w) continue;
        switch (prm.type) {
            case PType::Number:
                typed[prm.key] = stdstr(static_cast<QLineEdit*>(w)->text());   // text: kept as typed
                break;
            case PType::Integer: typed[prm.key] = static_cast<QSpinBox*>(w)->value(); break;
            case PType::Boolean: typed[prm.key] = static_cast<QCheckBox*>(w)->isChecked(); break;
            case PType::Choice: typed[prm.key] = stdstr(static_cast<QComboBox*>(w)->currentText()); break;
        }
    }
    typed_[shown_method_] = typed;
}

void GridDataDialog::rebuildForm() {
    saveForm();
    while (form_->rowCount() > 0) form_->removeRow(0);
    fields_.clear();
    params_.clear();
    shown_method_ = method();
    auto svc = session_->services().create<engines::IInterpolator>(stdstr(shown_method_));
    if (svc) params_ = svc->parameters();
    const json typed = typed_.value(shown_method_, json::object());
    for (const auto& prm : params_) {
        const json& v = typed.contains(prm.key) ? typed[prm.key] : prm.default_value;
        QWidget* w = nullptr;
        switch (prm.type) {
            case PType::Number: {
                auto* e = new QLineEdit(form_host_);
                e->setText(v.is_string() ? qstr(v.get<std::string>()) : number_text(v.get<double>()));
                w = e;
                break;
            }
            case PType::Integer: {
                auto* s = new QSpinBox(form_host_);
                s->setRange(static_cast<int>(std::max(prm.min, static_cast<double>(INT_MIN))),
                            static_cast<int>(std::min(prm.max, static_cast<double>(INT_MAX))));
                s->setValue(static_cast<int>(v.get<double>()));
                w = s;
                break;
            }
            case PType::Boolean: {
                auto* c = new QCheckBox(form_host_);
                c->setChecked(v.get<bool>());
                w = c;
                break;
            }
            case PType::Choice: {
                auto* c = new QComboBox(form_host_);
                for (const auto& ch : prm.choices) c->addItem(qstr(ch));
                c->setCurrentIndex(std::max(0, c->findText(qstr(v.get<std::string>()))));
                w = c;
                break;
            }
        }
        w->setObjectName(QStringLiteral("param_%1").arg(qstr(prm.key)));
        w->setToolTip(qstr(prm.help));
        fields_.insert(qstr(prm.key), w);
        form_->addRow(qstr(prm.label), w);
    }
    updateState();
}

void GridDataDialog::updateState() {
    const auto g = grid();
    const GridDef* def = g ? session_->project().get(Ref<GridDef>{*g}) : nullptr;
    const bool ok = dataset() && def && !variable().isEmpty() && !method().isEmpty();
    run_button_->setEnabled(ok);
    open_button_->setEnabled(last_output_.has_value() && session_->project().contains(*last_output_));
    if (def && !def->is2d()) status_->setText(tr("The Gridding Studio methods grid 2D grids only (nz = 1)"));
}

bool GridDataDialog::setDataset(ObjectId id) {
    if (!select_id(dataset_box_, id)) return false;
    onDatasetChanged();
    return true;
}
bool GridDataDialog::setVariable(const QString& column) {
    const int i = variable_box_->findText(column);
    if (i < 0) return false;
    variable_box_->setCurrentIndex(i);
    return true;
}
bool GridDataDialog::setGrid(ObjectId id) { return select_id(grid_box_, id); }
bool GridDataDialog::setMethod(const QString& id) {
    const int i = method_box_->findData(id);
    if (i < 0) return false;
    method_box_->setCurrentIndex(i);
    return true;
}
QString GridDataDialog::method() const { return method_box_->currentData().toString(); }
QStringList GridDataDialog::methods() const {
    QStringList out;
    for (int i = 0; i < method_box_->count(); ++i) out << method_box_->itemData(i).toString();
    return out;
}

bool GridDataDialog::setOption(const QString& key, const QVariant& value) {
    QWidget* w = fields_.value(key);
    if (!w) return false;
    if (auto* e = qobject_cast<QLineEdit*>(w)) e->setText(value.typeId() == QMetaType::QString ? value.toString()
                                                                                             : number_text(value.toDouble()));
    else if (auto* s = qobject_cast<QSpinBox*>(w)) s->setValue(value.toInt());
    else if (auto* c = qobject_cast<QCheckBox*>(w)) c->setChecked(value.toBool());
    else if (auto* b = qobject_cast<QComboBox*>(w)) {
        const int i = b->findText(value.toString());
        if (i < 0) return false;
        b->setCurrentIndex(i);
    }
    return true;
}

json GridDataDialog::options(QString* why) const {
    json o = json::object();
    for (const auto& prm : params_) {
        QWidget* w = fields_.value(qstr(prm.key));
        if (!w) continue;
        switch (prm.type) {
            case PType::Number: {
                const auto d = parseUserNumber(static_cast<QLineEdit*>(w)->text());
                if (!d) {
                    if (why) *why = tr("%1: not a number").arg(qstr(prm.label));
                    return json();
                }
                o[prm.key] = *d;
                break;
            }
            case PType::Integer: o[prm.key] = static_cast<std::int64_t>(static_cast<QSpinBox*>(w)->value()); break;
            case PType::Boolean: o[prm.key] = static_cast<QCheckBox*>(w)->isChecked(); break;
            case PType::Choice: o[prm.key] = stdstr(static_cast<QComboBox*>(w)->currentText()); break;
        }
    }
    return o;
}

std::optional<ObjectId> GridDataDialog::dataset() const { return current_id(dataset_box_); }
QString GridDataDialog::variable() const { return variable_box_->currentText(); }
std::optional<ObjectId> GridDataDialog::grid() const { return current_id(grid_box_); }
QString GridDataDialog::statusText() const { return status_->text(); }

bool GridDataDialog::run() {
    const auto ds = dataset();
    const auto g = grid();
    if (!ds || !g || variable().isEmpty() || method().isEmpty()) {
        status_->setText(tr("Choose a dataset, a variable, a grid and a method"));
        return false;
    }
    QString why;
    const json opts = options(&why);
    if (opts.is_null()) {
        status_->setText(why);
        return false;
    }
    app::InterpolateJob job;
    job.dataset = *ds;
    job.grid = *g;
    job.variable = stdstr(variable());
    job.service = stdstr(method());
    job.params.options = opts;
    Project& p = session_->project();
    JobContext ctx;
    auto prepared = app::prepare_interpolation(p, session_->services(), job, ctx);
    Session* s = session_;
    const app::Executor exec = [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
        if (s->execute(std::move(c))) return {};
        return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
    };
    const auto r = app::commit_native(p, job.service, std::move(prepared), exec, app::interpolation_parameters_json(job));
    last_run_ = r.run;
    last_output_ = r.ok && !r.outputs.empty() ? std::optional(r.outputs.front()) : std::nullopt;
    QStringList notes;
    if (r.run)
        if (const auto* rec = p.get(Ref<RunRecord>{*r.run}))
            for (const auto& n : rec->notes) notes << qstr(n);
    const QString tail = notes.isEmpty() ? QString() : tr(" — notes: %1").arg(notes.join(QStringLiteral("; ")));
    status_->setText(r.ok ? tr("Finished: %1%2").arg(qstr(p.name_of(*last_output_)), tail)
                          : tr("Failed: %1").arg(qstr(r.message)));
    updateState();
    if (r.run) emit runFinished(*r.run, r.ok);
    return r.ok;
}

}  // namespace gw::ui::krige
