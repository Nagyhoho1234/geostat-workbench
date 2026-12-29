#include "krige/ik_dialog.hpp"

#include "krige/ik_runner.hpp"

#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace gw::ui::krige {
namespace {

using engines::IndicatorKrigeParams;

std::optional<ObjectId> current_id(const QComboBox* box) {
    if (box->currentIndex() < 0) return std::nullopt;
    return parseId(box->currentData().toString());
}
bool select_id(QComboBox* box, ObjectId id) {
    const int i = box->findData(idString(id));
    if (i < 0) return false;
    box->setCurrentIndex(i);
    return true;
}
bool select_data(QComboBox* box, const QVariant& v) {
    const int i = box->findData(v);
    if (i < 0) return false;
    box->setCurrentIndex(i);
    return true;
}

}  // namespace

IndicatorKrigeDialog::IndicatorKrigeDialog(Session* session, QWidget* parent)
    : QDialog(parent), session_(session), runner_(new IkRunner(session, this)) {
    setObjectName(QStringLiteral("indicatorKrigeDialog"));
    setWindowTitle(tr("Indicator kriging"));
    auto named = [](auto* w, const char* n) {
        w->setObjectName(QLatin1String(n));
        return w;
    };
    engine_ = named(new QComboBox(this), "engineBox");
    for (const auto& s : session_->services().list(engines::ServiceKind::IndicatorKriger))
        engine_->addItem(qstr(s.title), qstr(s.id));
    dataset_ = named(new QComboBox(this), "datasetBox");
    variable_ = named(new QComboBox(this), "variableBox");
    models_ = named(new QComboBox(this), "modelsBox");
    model_info_ = named(new QLabel(this), "modelInfoLabel");
    model_info_->setWordWrap(true);
    grid_ = named(new QComboBox(this), "gridBox");
    type_ = named(new QComboBox(this), "typeBox");
    type_->addItem(tr("Ordinary (ik3d ktype 1)"), int(IndicatorKrigeParams::Type::Ordinary));
    type_->addItem(tr("Simple, global cdf as means (ktype 0)"), int(IndicatorKrigeParams::Type::Simple));
    cdf_ = named(new QLineEdit(this), "globalCdfEdit");
    cdf_->setPlaceholderText(tr("from the data"));
    cdf_->setToolTip(tr("Global cdf F(z_k), one value per cutoff separated by spaces or ';'. Empty: the "
                        "proportion of data at or below each cutoff (declustered with the weight set)."));
    weights_ = named(new QComboBox(this), "weightSetBox");
    radius_ = named(new QDoubleSpinBox(this), "radiusSpin");
    radius_->setRange(0.0, 1e9);
    radius_->setSpecialValueText(tr("from the first model"));
    ndmin_ = named(new QSpinBox(this), "ndminSpin");
    ndmin_->setRange(0, 256);
    ndmin_->setValue(1);
    ndmax_ = named(new QSpinBox(this), "ndmaxSpin");
    ndmax_->setRange(1, 256);
    ndmax_->setValue(16);
    noct_ = named(new QSpinBox(this), "noctSpin");
    noct_->setRange(0, 64);
    noct_->setSpecialValueText(tr("not used"));
    order_ = named(new QCheckBox(tr("Correct order relations (ik3d)"), this), "orderRelationsCheck");
    order_->setChecked(true);
    name_ = named(new QLineEdit(this), "nameEdit");
    name_->setPlaceholderText(tr("<variable> IK probabilities (<engine>)"));
    status_ = named(new QLabel(this), "statusLabel");
    status_->setWordWrap(true);
    run_btn_ = named(new QPushButton(tr("Run"), this), "runButton");
    cancel_btn_ = named(new QPushButton(tr("Cancel run"), this), "cancelButton");
    cancel_btn_->setEnabled(false);

    auto* form = new QFormLayout;
    form->addRow(tr("Engine"), engine_);
    form->addRow(tr("Dataset"), dataset_);
    form->addRow(tr("Variable"), variable_);
    form->addRow(tr("Indicator models"), models_);
    form->addRow(QString(), model_info_);
    form->addRow(tr("Grid definition"), grid_);
    form->addRow(tr("System"), type_);
    form->addRow(tr("Global cdf"), cdf_);
    form->addRow(tr("Weight set"), weights_);
    form->addRow(tr("Search radius"), radius_);
    form->addRow(tr("Min data"), ndmin_);
    form->addRow(tr("Max data"), ndmax_);
    form->addRow(tr("Max per octant"), noct_);
    form->addRow(QString(), order_);
    form->addRow(tr("Output name"), name_);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(run_btn_);
    buttons->addWidget(cancel_btn_);
    auto* close = new QPushButton(tr("Close"), this);
    buttons->addWidget(close);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(status_);
    lay->addLayout(buttons);

    connect(close, &QPushButton::clicked, this, &QDialog::hide);
    connect(run_btn_, &QPushButton::clicked, this, [this] { run(); });
    connect(cancel_btn_, &QPushButton::clicked, this, [this] { cancel(); });
    connect(dataset_, &QComboBox::currentIndexChanged, this, [this] { onDatasetChanged(); });
    connect(models_, &QComboBox::currentIndexChanged, this, [this] { updateModelInfo(); });
    connect(runner_, &IkRunner::started, this, [this] {
        run_btn_->setEnabled(false);
        cancel_btn_->setEnabled(true);
        status_->setText(tr("Indicator kriging…"));
    });
    connect(runner_, &IkRunner::finished, this, [this](ObjectId run, bool ok) {
        run_btn_->setEnabled(true);
        cancel_btn_->setEnabled(false);
        QString text = ok ? tr("Done: %1").arg(qstr(session_->project().name_of(*runner_->lastOutput())))
                          : tr("Not run: %1").arg(runner_->lastError());
        for (const auto& n : runner_->lastServiceNotes()) text += QStringLiteral("\n• ") + n;
        status_->setText(text);
        emit runFinished(run, ok);
    });
    connect(session_->events(), &ProjectEvents::objectAdded, this, [this] { reloadChoices(); });
    connect(session_->events(), &ProjectEvents::objectRemoved, this, [this] { reloadChoices(); });
    connect(session_, &Session::projectReplaced, this, [this] { reloadChoices(); });
    reloadChoices();
}

IndicatorKrigeDialog::~IndicatorKrigeDialog() = default;

void IndicatorKrigeDialog::reloadChoices() {
    const Project& p = session_->project();
    const auto keep_ds = current_id(dataset_), keep_g = current_id(grid_), keep_m = current_id(models_);
    const QString keep_var = variable_->currentText();
    reloading_ = true;
    auto fill = [&](QComboBox* box, ObjectKind kind, std::optional<ObjectId> keep, std::optional<ObjectId> active) {
        box->clear();
        for (ObjectId id : p.list(kind)) box->addItem(qstr(p.name_of(id)), idString(id));
        if (keep && select_id(box, *keep)) return;
        if (active && select_id(box, *active)) return;
        if (box->count() > 0) box->setCurrentIndex(box->count() - 1);
    };
    const ActiveSelection& a = p.active();
    fill(dataset_, ObjectKind::Dataset, keep_ds, a.dataset ? std::optional(a.dataset->id) : std::nullopt);
    fill(grid_, ObjectKind::GridDef, keep_g, a.grid ? std::optional(a.grid->id) : std::nullopt);
    fill(models_, ObjectKind::IndicatorModelSet, keep_m,
         a.indicator_models ? std::optional(a.indicator_models->id) : std::nullopt);
    reloading_ = false;
    onDatasetChanged();
    if (!keep_var.isEmpty()) setVariable(keep_var);
    updateModelInfo();
}

void IndicatorKrigeDialog::onDatasetChanged() {
    if (reloading_) return;
    const auto id = current_id(dataset_);
    const Dataset* ds = id ? session_->project().get(Ref<Dataset>{*id}) : nullptr;
    const QString keep = variable_->currentText();
    const QString keep_w = weights_->currentData().toString();
    variable_->clear();
    weights_->clear();
    weights_->addItem(tr("equal weights"), QString());
    if (ds) {
        auto isCoord = [&](std::size_t c) {
            for (ColumnRole r : {ColumnRole::X, ColumnRole::Y, ColumnRole::Z})
                if (auto it = ds->roles.find(r); it != ds->roles.end())
                    for (std::size_t k : it->second)
                        if (k == c) return true;
            return false;
        };
        for (std::size_t c = 0; c < ds->columns.size(); ++c)
            if (!isCoord(c)) variable_->addItem(qstr(ds->columns[c].name));
        for (const auto& w : ds->weights) weights_->addItem(qstr(w.name), qstr(w.name));
        if (auto it = ds->roles.find(ColumnRole::Variable); keep.isEmpty() && it != ds->roles.end() && !it->second.empty())
            variable_->setCurrentText(qstr(ds->columns[it->second.front()].name));
        else if (!keep.isEmpty())
            variable_->setCurrentText(keep);
        select_data(weights_, keep_w);
    }
}

void IndicatorKrigeDialog::updateModelInfo() {
    const auto id = current_id(models_);
    const IndicatorModelSet* s = id ? session_->project().get(Ref<IndicatorModelSet>{*id}) : nullptr;
    if (!s) {
        model_info_->setText(tr("No indicator model set (Variogram Studio > Indicator model set…)"));
        return;
    }
    QStringList cuts;
    for (double c : s->cutoffs) cuts << QLocale::c().toString(c, 'g', 6);
    model_info_->setText((s->median_ik ? tr("Median IK, %1 cutoffs: %2") : tr("Full IK, %1 cutoffs: %2"))
                             .arg(s->cutoffs.size())
                             .arg(cuts.join(QStringLiteral(", "))));
}

bool IndicatorKrigeDialog::setDataset(ObjectId id) { return select_id(dataset_, id); }
bool IndicatorKrigeDialog::setGrid(ObjectId id) { return select_id(grid_, id); }
bool IndicatorKrigeDialog::setIndicatorModels(ObjectId id) { return select_id(models_, id); }
bool IndicatorKrigeDialog::setVariable(const QString& c) {
    const int i = variable_->findText(c);
    if (i < 0) return false;
    variable_->setCurrentIndex(i);
    return true;
}
bool IndicatorKrigeDialog::setEngine(const QString& service) { return select_data(engine_, service); }
void IndicatorKrigeDialog::setType(IndicatorKrigeParams::Type t) { select_data(type_, int(t)); }
void IndicatorKrigeDialog::setGlobalCdf(const QString& text) { cdf_->setText(text); }
bool IndicatorKrigeDialog::setWeightSet(const QString& name) { return select_data(weights_, name); }
void IndicatorKrigeDialog::setOrderRelations(bool on) { order_->setChecked(on); }
void IndicatorKrigeDialog::setSearchRadius(double r) { radius_->setValue(r); }

std::optional<app::IndicatorKrigeJob> IndicatorKrigeDialog::request(QString* error) const {
    auto fail = [&](const QString& e) -> std::optional<app::IndicatorKrigeJob> {
        if (error) *error = e;
        return std::nullopt;
    };
    const Project& p = session_->project();
    app::IndicatorKrigeJob job;
    const auto ds = current_id(dataset_), g = current_id(grid_), m = current_id(models_);
    if (!ds) return fail(tr("Choose a dataset"));
    if (!m) return fail(tr("Choose an indicator model set"));
    if (!g) return fail(tr("Choose a grid definition"));
    if (engine_->currentIndex() < 0) return fail(tr("No indicator kriging engine is registered"));
    job.dataset = *ds;
    job.models = *m;
    job.grid = *g;
    job.service = stdstr(engine_->currentData().toString());
    auto& kp = job.params;
    kp.variable = stdstr(variable_->currentText());
    if (kp.variable.empty()) return fail(tr("Choose the variable"));
    kp.type = static_cast<IndicatorKrigeParams::Type>(type_->currentData().toInt());
    if (!cdf_->text().trimmed().isEmpty()) {
        QString t = cdf_->text();
        t.replace(QLatin1Char(';'), QLatin1Char(' '));
        for (const auto& s : t.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
            bool ok = false;
            const double v = QLocale::c().toDouble(s, &ok);
            if (!ok) return fail(tr("Global cdf: '%1' is not a number").arg(s));
            kp.global_cdf.push_back(v);
        }
    }
    if (const QString w = weights_->currentData().toString(); !w.isEmpty()) kp.weight_set = stdstr(w);
    kp.search.radii = {radius_->value(), radius_->value(), radius_->value()};
    kp.search.min_data = ndmin_->value();
    kp.search.max_data = ndmax_->value();
    kp.search.max_per_octant = noct_->value();
    if (radius_->value() <= 0.0) {
        kp.search.radii = {0.0, 0.0, 0.0};
        if (const auto* set = p.get(Ref<IndicatorModelSet>{*m}); set && !set->models.empty())
            app::fill_search_from_model(kp.search, set->models.front(), false);
    }
    kp.order_relations = order_->isChecked();
    job.output_name = stdstr(name_->text().trimmed());
    return job;
}

bool IndicatorKrigeDialog::run() {
    error_.clear();
    QString why;
    auto job = request(&why);
    if (!job) {
        error_ = why;
        status_->setText(why);
        return false;
    }
    if (!runner_->start(*job)) {
        error_ = runner_->lastError();
        status_->setText(tr("Not run: %1").arg(error_));
        return false;
    }
    return true;
}

void IndicatorKrigeDialog::cancel() { runner_->cancel(); }
bool IndicatorKrigeDialog::waitForFinished(int timeout_ms) { return runner_->waitForFinished(timeout_ms); }
std::optional<ObjectId> IndicatorKrigeDialog::lastOutput() const { return runner_->lastOutput(); }
QString IndicatorKrigeDialog::lastError() const { return error_.isEmpty() ? runner_->lastError() : error_; }

}  // namespace gw::ui::krige
