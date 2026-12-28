#include "krige/cokrige_dialog.hpp"

#include "krige/cokrige_runner.hpp"

#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace gw::ui::krige {
namespace {

using engines::CokrigeParams;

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

CokrigeDialog::CokrigeDialog(Session* session, QWidget* parent)
    : QDialog(parent), session_(session), runner_(new CokrigeRunner(session, this)) {
    setObjectName(QStringLiteral("cokrigeDialog"));
    setWindowTitle(tr("Cokriging"));
    auto named = [](auto* w, const char* n) {
        w->setObjectName(QLatin1String(n));
        return w;
    };
    engine_ = named(new QComboBox(this), "engineBox");
    for (const auto& s : session_->services().list(engines::ServiceKind::Cokriger))
        engine_->addItem(qstr(s.title), qstr(s.id));
    dataset_ = named(new QComboBox(this), "datasetBox");
    primary_ = named(new QComboBox(this), "primaryBox");
    grid_ = named(new QComboBox(this), "gridBox");
    mode_ = named(new QComboBox(this), "modeBox");
    mode_->addItem(tr("Full (secondary data at the samples)"), QStringLiteral("full"));
    mode_->addItem(tr("Collocated (secondary grid at the nodes)"), QStringLiteral("collocated"));
    secondaries_ = named(new QListWidget(this), "secondaryList");
    secondaries_->setMaximumHeight(90);
    secondaries_->setToolTip(tr("Secondary columns of the dataset (at most two; cokb3d allows three variables)"));
    secondary_grid_ = named(new QComboBox(this), "secondaryGridBox");
    secondary_band_ = named(new QComboBox(this), "secondaryBandBox");
    model_kind_ = named(new QComboBox(this), "modelKindBox");
    model_kind_->addItem(tr("Linear model of coregionalization"), QStringLiteral("lmc"));
    model_kind_->addItem(tr("Markov model 1 (collocated only)"), QStringLiteral("mm1"));
    lmc_ = named(new QComboBox(this), "lmcBox");
    primary_model_ = named(new QComboBox(this), "primaryModelBox");
    rho_ = named(new QDoubleSpinBox(this), "rhoSpin");
    rho_->setRange(-1.0, 1.0);
    rho_->setDecimals(3);
    rho_->setSingleStep(0.05);
    sec_var_ = named(new QDoubleSpinBox(this), "secondaryVarianceSpin");
    sec_var_->setRange(0.0, 1e12);
    sec_var_->setDecimals(4);
    sec_var_->setSpecialValueText(tr("from the secondary grid"));
    type_ = named(new QComboBox(this), "typeBox");
    type_->addItem(tr("Ordinary (one constraint, cokb3d ktype 1)"), int(CokrigeParams::Type::OrdinaryStandardized));
    type_->addItem(tr("Ordinary, traditional (ktype 2)"), int(CokrigeParams::Type::OrdinaryTraditional));
    type_->addItem(tr("Simple (known means, ktype 0)"), int(CokrigeParams::Type::Simple));
    means_ = named(new QLineEdit(this), "meansEdit");
    means_->setPlaceholderText(tr("data means"));
    means_->setToolTip(tr("Simple cokriging: the means, primary first, separated by spaces or ';'"));
    radius_ = named(new QDoubleSpinBox(this), "radiusSpin");
    radius_->setRange(0.0, 1e9);
    radius_->setSpecialValueText(tr("from the primary model"));
    ndmax_ = named(new QSpinBox(this), "ndmaxSpin");
    ndmax_->setRange(1, 256);
    ndmax_->setValue(12);
    ndmax_sec_ = named(new QSpinBox(this), "ndmaxSecSpin");
    ndmax_sec_->setRange(0, 256);
    ndmax_sec_->setValue(12);
    stddev_ = named(new QCheckBox(tr("Report standard deviation instead of variance"), this), "stddevCheck");
    name_ = named(new QLineEdit(this), "nameEdit");
    name_->setPlaceholderText(tr("<primary> cokriged (<engine>)"));
    status_ = named(new QLabel(this), "statusLabel");
    status_->setWordWrap(true);
    run_btn_ = named(new QPushButton(tr("Run"), this), "runButton");
    cancel_btn_ = named(new QPushButton(tr("Cancel run"), this), "cancelButton");
    cancel_btn_->setEnabled(false);

    auto* form = new QFormLayout;
    form->addRow(tr("Engine"), engine_);
    form->addRow(tr("Dataset"), dataset_);
    form->addRow(tr("Primary"), primary_);
    form->addRow(tr("Grid definition"), grid_);
    form->addRow(tr("Mode"), mode_);
    form->addRow(tr("Secondary columns"), secondaries_);
    form->addRow(tr("Secondary grid"), secondary_grid_);
    form->addRow(tr("Secondary band"), secondary_band_);
    form->addRow(tr("Model"), model_kind_);
    form->addRow(tr("Coregionalization"), lmc_);
    form->addRow(tr("Primary model"), primary_model_);
    form->addRow(tr("Correlation ρ"), rho_);
    form->addRow(tr("Secondary variance"), sec_var_);
    form->addRow(tr("System"), type_);
    form->addRow(tr("Means"), means_);
    form->addRow(tr("Search radius"), radius_);
    form->addRow(tr("Max primary data"), ndmax_);
    form->addRow(tr("Max secondary data"), ndmax_sec_);
    form->addRow(QString(), stddev_);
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
    connect(mode_, &QComboBox::currentIndexChanged, this, [this] { updateModeWidgets(); });
    connect(model_kind_, &QComboBox::currentIndexChanged, this, [this] { updateModeWidgets(); });
    connect(type_, &QComboBox::currentIndexChanged, this, [this] { updateModeWidgets(); });
    connect(secondary_grid_, &QComboBox::currentIndexChanged, this, [this] {
        secondary_band_->clear();
        const auto id = current_id(secondary_grid_);
        if (const Grid* g = id ? session_->project().get(Ref<Grid>{*id}) : nullptr)
            for (const auto& b : g->band_names) secondary_band_->addItem(qstr(b));
        const int i = secondary_band_->findText(QStringLiteral("secondary"));
        if (i >= 0) secondary_band_->setCurrentIndex(i);
    });
    connect(runner_, &CokrigeRunner::started, this, [this] {
        run_btn_->setEnabled(false);
        cancel_btn_->setEnabled(true);
        status_->setText(tr("Cokriging…"));
    });
    connect(runner_, &CokrigeRunner::finished, this, [this](ObjectId run, bool ok) {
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

CokrigeDialog::~CokrigeDialog() = default;

void CokrigeDialog::reloadChoices() {
    const Project& p = session_->project();
    const auto keep_ds = current_id(dataset_), keep_g = current_id(grid_), keep_l = current_id(lmc_),
               keep_m = current_id(primary_model_), keep_sg = current_id(secondary_grid_);
    const QString keep_primary = primary_->currentText();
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
    fill(lmc_, ObjectKind::CoregionalizationModel, keep_l,
         a.coregionalization ? std::optional(a.coregionalization->id) : std::nullopt);
    fill(primary_model_, ObjectKind::VariogramModel, keep_m, a.model ? std::optional(a.model->id) : std::nullopt);
    reloading_ = false;
    fill(secondary_grid_, ObjectKind::Grid, keep_sg, std::nullopt);
    onDatasetChanged();
    if (!keep_primary.isEmpty()) setPrimary(keep_primary);
}

void CokrigeDialog::onDatasetChanged() {
    if (reloading_) return;
    const auto id = current_id(dataset_);
    const Dataset* ds = id ? session_->project().get(Ref<Dataset>{*id}) : nullptr;
    QStringList checked;
    for (int i = 0; i < secondaries_->count(); ++i)
        if (secondaries_->item(i)->checkState() == Qt::Checked) checked << secondaries_->item(i)->text();
    const QString keep = primary_->currentText();
    primary_->clear();
    secondaries_->clear();
    if (ds) {
        auto isCoord = [&](std::size_t c) {
            for (ColumnRole r : {ColumnRole::X, ColumnRole::Y, ColumnRole::Z})
                if (auto it = ds->roles.find(r); it != ds->roles.end())
                    for (std::size_t k : it->second)
                        if (k == c) return true;
            return false;
        };
        for (std::size_t c = 0; c < ds->columns.size(); ++c) {
            if (isCoord(c)) continue;
            const QString n = qstr(ds->columns[c].name);
            primary_->addItem(n);
            auto* item = new QListWidgetItem(n, secondaries_);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(checked.contains(n) ? Qt::Checked : Qt::Unchecked);
        }
        if (auto it = ds->roles.find(ColumnRole::Variable); keep.isEmpty() && it != ds->roles.end() && !it->second.empty())
            primary_->setCurrentText(qstr(ds->columns[it->second.front()].name));
        else if (!keep.isEmpty())
            primary_->setCurrentText(keep);
        if (checked.isEmpty())
            if (auto it = ds->roles.find(ColumnRole::Secondary); it != ds->roles.end() && !it->second.empty())
                setSecondaries({qstr(ds->columns[it->second.front()].name)});
    }
    updateModeWidgets();
}

void CokrigeDialog::updateModeWidgets() {
    const bool coloc = mode_->currentData().toString() == QStringLiteral("collocated");
    if (!coloc && model_kind_->currentData().toString() == QStringLiteral("mm1")) model_kind_->setCurrentIndex(0);
    const bool mm1 = model_kind_->currentData().toString() == QStringLiteral("mm1");
    secondaries_->setEnabled(!coloc);
    secondary_grid_->setEnabled(coloc);
    secondary_band_->setEnabled(coloc);
    lmc_->setEnabled(!mm1);
    primary_model_->setEnabled(mm1);
    rho_->setEnabled(mm1);
    sec_var_->setEnabled(mm1);
    means_->setEnabled(type_->currentData().toInt() == int(CokrigeParams::Type::Simple));
}

bool CokrigeDialog::setDataset(ObjectId id) { return select_id(dataset_, id); }
bool CokrigeDialog::setGrid(ObjectId id) { return select_id(grid_, id); }
bool CokrigeDialog::setCoregionalization(ObjectId id) {
    model_kind_->setCurrentIndex(0);
    return select_id(lmc_, id);
}
bool CokrigeDialog::setPrimary(const QString& c) {
    const int i = primary_->findText(c);
    if (i < 0) return false;
    primary_->setCurrentIndex(i);
    return true;
}
bool CokrigeDialog::setSecondaries(const QStringList& cols) {
    bool all = true;
    for (int i = 0; i < secondaries_->count(); ++i)
        secondaries_->item(i)->setCheckState(cols.contains(secondaries_->item(i)->text()) ? Qt::Checked : Qt::Unchecked);
    for (const auto& c : cols) all = all && !secondaries_->findItems(c, Qt::MatchExactly).isEmpty();
    return all;
}
void CokrigeDialog::setCollocated(bool on) { mode_->setCurrentIndex(on ? 1 : 0); }
bool CokrigeDialog::setSecondaryGrid(ObjectId id) { return select_id(secondary_grid_, id); }
void CokrigeDialog::setMarkovModel1(bool on) {
    if (on) setCollocated(true);
    model_kind_->setCurrentIndex(on ? 1 : 0);
}
bool CokrigeDialog::setPrimaryModel(ObjectId id) { return select_id(primary_model_, id); }
void CokrigeDialog::setCorrelation(double rho) { rho_->setValue(rho); }
bool CokrigeDialog::setEngine(const QString& service) { return select_data(engine_, service); }
void CokrigeDialog::setType(CokrigeParams::Type t) { select_data(type_, int(t)); }

std::optional<app::CokrigeJob> CokrigeDialog::request(QString* error) const {
    auto fail = [&](const QString& e) -> std::optional<app::CokrigeJob> {
        if (error) *error = e;
        return std::nullopt;
    };
    const Project& p = session_->project();
    app::CokrigeJob job;
    const auto ds = current_id(dataset_), g = current_id(grid_);
    if (!ds) return fail(tr("Choose a dataset"));
    if (!g) return fail(tr("Choose a grid definition"));
    if (engine_->currentIndex() < 0) return fail(tr("No cokriging engine is registered"));
    job.dataset = *ds;
    job.grid = *g;
    job.service = stdstr(engine_->currentData().toString());
    auto& kp = job.params;
    kp.primary = stdstr(primary_->currentText());
    if (kp.primary.empty()) return fail(tr("Choose the primary variable"));
    const bool coloc = mode_->currentData().toString() == QStringLiteral("collocated");
    const bool mm1 = model_kind_->currentData().toString() == QStringLiteral("mm1");
    kp.mode = coloc ? CokrigeParams::Mode::Collocated : CokrigeParams::Mode::Full;
    kp.model = mm1 ? CokrigeParams::Model::MarkovModel1 : CokrigeParams::Model::Lmc;
    kp.type = static_cast<CokrigeParams::Type>(type_->currentData().toInt());
    if (coloc) {
        job.secondary_grid = current_id(secondary_grid_);
        if (!job.secondary_grid) return fail(tr("Choose the secondary grid"));
        job.secondary_band = stdstr(secondary_band_->currentText());
    } else {
        for (int i = 0; i < secondaries_->count(); ++i)
            if (secondaries_->item(i)->checkState() == Qt::Checked && secondaries_->item(i)->text() != primary_->currentText())
                kp.secondaries.push_back(stdstr(secondaries_->item(i)->text()));
        if (kp.secondaries.empty()) return fail(tr("Tick at least one secondary column"));
        if (kp.secondaries.size() > 2) return fail(tr("At most two secondary variables"));
    }
    const VariogramModel* search_model = nullptr;
    if (mm1) {
        job.primary_model = current_id(primary_model_);
        if (!job.primary_model) return fail(tr("Choose the primary variogram model"));
        search_model = p.get(Ref<VariogramModel>{*job.primary_model});
        kp.correlation = rho_->value();
        kp.secondary_variance = sec_var_->value();
    } else {
        job.lmc = current_id(lmc_);
        if (!job.lmc) return fail(tr("Choose a coregionalization model (Variogram Studio > Coregionalization)"));
        if (const auto* c = p.get(Ref<CoregionalizationModel>{*job.lmc}); c && c->size() > 0) search_model = c->member(0, 0);
    }
    if (kp.type == CokrigeParams::Type::Simple && !means_->text().trimmed().isEmpty()) {
        QString t = means_->text();
        t.replace(QLatin1Char(';'), QLatin1Char(' '));
        for (const auto& s : t.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
            bool ok = false;
            const double v = QLocale::c().toDouble(s, &ok);
            if (!ok) return fail(tr("Means: '%1' is not a number").arg(s));
            kp.means.push_back(v);
        }
    }
    kp.search.radii = {radius_->value(), radius_->value(), radius_->value()};
    kp.search.min_data = 1;
    kp.search.max_data = ndmax_->value();
    kp.max_secondary = ndmax_sec_->value();
    if (radius_->value() <= 0.0) {
        kp.search.radii = {0.0, 0.0, 0.0};
        if (search_model) app::fill_search_from_model(kp.search, *search_model, false);
    }
    kp.report_stddev = stddev_->isChecked();
    job.output_name = stdstr(name_->text().trimmed());
    return job;
}

bool CokrigeDialog::run() {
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

void CokrigeDialog::cancel() { runner_->cancel(); }
bool CokrigeDialog::waitForFinished(int timeout_ms) { return runner_->waitForFinished(timeout_ms); }
std::optional<ObjectId> CokrigeDialog::lastOutput() const { return runner_->lastOutput(); }
QString CokrigeDialog::lastError() const { return error_.isEmpty() ? runner_->lastError() : error_; }

}  // namespace gw::ui::krige
