#include "vario/lmc_tab.hpp"

#include "gw/app/cokrige_ops.hpp"
#include "gw/app/grid_builder.hpp"
#include "gw/app/vario_ops.hpp"
#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/vario/variogram_studio.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

namespace gw::ui {
namespace {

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
app::Executor executor(Session* s) {
    return [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
        if (s->execute(std::move(c))) return {};
        return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
    };
}
constexpr int kRole = Qt::UserRole + 1;   // packed (component, i, j)

}  // namespace

LmcTab::LmcTab(VariogramStudio* studio, QWidget* parent) : QWidget(parent), studio_(studio) {
    setObjectName(QStringLiteral("lmcTab"));
    auto named = [](auto* w, const char* n) {
        w->setObjectName(QLatin1String(n));
        return w;
    };
    Session* s = studio_->session();
    // Cross variogram.
    head_ = named(new QComboBox(this), "crossHeadBox");
    tail_ = named(new QComboBox(this), "crossTailBox");
    engine_ = named(new QComboBox(this), "crossEngineBox");
    for (std::string_view id : {engines::ids::kDirectional, engines::ids::kGslibGamv})
        if (auto info = s->services().info(id)) engine_->addItem(qstr(info->title), qstr(info->id));
    lag_ = named(new QDoubleSpinBox(this), "crossLagSpin");
    lag_->setRange(0.0, 1e9);
    lag_->setDecimals(4);
    lag_->setSpecialValueText(tr("auto"));
    nlags_ = named(new QSpinBox(this), "crossNlagsSpin");
    nlags_->setRange(1, 1000);
    nlags_->setValue(12);
    auto* cross_btn = named(new QPushButton(tr("Compute cross variogram"), this), "computeCrossButton");
    auto* cross_box = new QGroupBox(tr("Cross variogram"), this);
    auto* cf = new QFormLayout(cross_box);
    cf->addRow(tr("Head"), head_);
    cf->addRow(tr("Tail"), tail_);
    cf->addRow(tr("Engine"), engine_);
    cf->addRow(tr("Lag"), lag_);
    cf->addRow(tr("Lags"), nlags_);
    cf->addRow(QString(), cross_btn);

    // Fit.
    variables_ = named(new QListWidget(this), "lmcVariableList");
    variables_->setMaximumHeight(80);
    experimentals_ = named(new QListWidget(this), "experimentalList");
    experimentals_->setMaximumHeight(100);
    experimentals_->setToolTip(tr("Experimental variograms holding the direct and cross curves of the variables"));
    structure_model_ = named(new QComboBox(this), "structureModelBox");
    auto* use_btn = named(new QPushButton(tr("Use its structures"), this), "useStructuresButton");
    structures_ = named(new QTableWidget(0, 4, this), "structureTable");
    structures_->setHorizontalHeaderLabels({tr("Type"), tr("Range"), tr("Azimuth"), tr("Anis. ratio")});
    structures_->horizontalHeader()->setStretchLastSection(true);
    structures_->setMaximumHeight(110);
    auto* add_btn = named(new QPushButton(tr("Add structure"), this), "addStructureButton");
    auto* rm_btn = named(new QPushButton(tr("Remove"), this), "removeStructureButton");
    nugget_ = named(new QCheckBox(tr("Fit a nugget matrix"), this), "fitNuggetCheck");
    nugget_->setChecked(true);
    auto* fit_btn = named(new QPushButton(tr("Fit LMC (Goulard–Voltz)"), this), "fitLmcButton");
    auto* fit_box = new QGroupBox(tr("Linear model of coregionalization"), this);
    auto* ff = new QFormLayout(fit_box);
    ff->addRow(tr("Variables"), variables_);
    ff->addRow(tr("Experimental"), experimentals_);
    auto* from = new QHBoxLayout;
    from->addWidget(structure_model_, 1);
    from->addWidget(use_btn);
    ff->addRow(tr("Structures from"), from);
    ff->addRow(tr("Basic structures"), structures_);
    auto* sb = new QHBoxLayout;
    sb->addWidget(add_btn);
    sb->addWidget(rm_btn);
    sb->addStretch();
    sb->addWidget(nugget_);
    ff->addRow(QString(), sb);
    ff->addRow(QString(), fit_btn);

    // Coefficients.
    lmc_ = named(new QComboBox(this), "lmcBox");
    coefficients_ = named(new QTableWidget(0, 3, this), "coefficientTable");
    coefficients_->setHorizontalHeaderLabels({tr("Component"), tr("Variables"), tr("Sill")});
    coefficients_->horizontalHeader()->setStretchLastSection(true);
    verdict_ = named(new QLabel(this), "psdLabel");
    verdict_->setWordWrap(true);
    save_ = named(new QPushButton(tr("Save sills"), this), "saveSillsButton");
    auto* coef_box = new QGroupBox(tr("Coefficients"), this);
    auto* kf = new QVBoxLayout(coef_box);
    kf->addWidget(lmc_);
    kf->addWidget(coefficients_, 1);
    kf->addWidget(verdict_);
    kf->addWidget(save_);
    status_ = named(new QLabel(this), "lmcStatusLabel");
    status_->setWordWrap(true);

    auto* left = new QVBoxLayout;
    left->addWidget(cross_box);
    left->addWidget(fit_box);
    left->addStretch();
    auto* row = new QHBoxLayout;
    row->addLayout(left, 1);
    row->addWidget(coef_box, 1);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(row, 1);
    lay->addWidget(status_);

    connect(cross_btn, &QPushButton::clicked, this, [this] { computeCross(); });
    connect(use_btn, &QPushButton::clicked, this, [this] {
        if (auto id = current_id(structure_model_)) useStructuresFrom(*id);
    });
    connect(add_btn, &QPushButton::clicked, this, [this] {
        auto v = structures();
        Structure st;
        st.length = v.empty() ? 10.0 : 2.0 * v.back().length;
        v.push_back(st);
        setStructures(v);
    });
    connect(rm_btn, &QPushButton::clicked, this, [this] {
        if (structures_->currentRow() >= 0) structures_->removeRow(structures_->currentRow());
    });
    connect(fit_btn, &QPushButton::clicked, this, [this] { fit(); });
    connect(lmc_, &QComboBox::currentIndexChanged, this, [this] { loadCoefficients(); });
    connect(coefficients_, &QTableWidget::itemChanged, this, [this] {
        if (!loading_) updateVerdict();
    });
    connect(save_, &QPushButton::clicked, this, [this] { saveSills(); });
    connect(studio_, &VariogramStudio::contextChanged, this, [this] { reloadColumns(); });
    connect(s->events(), &ProjectEvents::objectAdded, this, [this] { reloadObjects(); });
    connect(s->events(), &ProjectEvents::objectRemoved, this, [this] { reloadObjects(); });
    connect(s->events(), &ProjectEvents::objectModified, this, [this](ObjectId id) {
        if (current_id(lmc_) == id) loadCoefficients();
    });
    connect(s, &Session::projectReplaced, this, [this] {
        reloadColumns();
        reloadObjects();
    });
    reloadColumns();
    reloadObjects();
}

void LmcTab::reloadColumns() {
    const QString h = head_->currentText(), t = tail_->currentText();
    QStringList ticked;
    for (int i = 0; i < variables_->count(); ++i)
        if (variables_->item(i)->checkState() == Qt::Checked) ticked << variables_->item(i)->text();
    head_->clear();
    tail_->clear();
    variables_->clear();
    const auto ds = studio_->datasetSnapshot();
    if (!ds) return;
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
        head_->addItem(n);
        tail_->addItem(n);
        auto* item = new QListWidgetItem(n, variables_);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(ticked.contains(n) ? Qt::Checked : Qt::Unchecked);
    }
    if (!h.isEmpty()) head_->setCurrentText(h);
    if (!t.isEmpty()) tail_->setCurrentText(t);
    else if (tail_->count() > 1) tail_->setCurrentIndex(1);
}

void LmcTab::reloadObjects() {
    const Project& p = studio_->session()->project();
    std::vector<ObjectId> ticked;
    for (int i = 0; i < experimentals_->count(); ++i)
        if (experimentals_->item(i)->checkState() == Qt::Checked)
            if (auto id = parseId(experimentals_->item(i)->data(Qt::UserRole).toString())) ticked.push_back(*id);
    experimentals_->clear();
    for (ObjectId id : p.list(ObjectKind::ExperimentalVariogram)) {
        auto* item = new QListWidgetItem(qstr(p.name_of(id)), experimentals_);
        item->setData(Qt::UserRole, idString(id));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(std::find(ticked.begin(), ticked.end(), id) != ticked.end() ? Qt::Checked : Qt::Unchecked);
    }
    auto refill = [&](QComboBox* box, ObjectKind kind) {
        const auto keep = current_id(box);
        const QSignalBlocker block(box);
        box->clear();
        for (ObjectId id : p.list(kind)) box->addItem(qstr(p.name_of(id)), idString(id));
        if (!(keep && select_id(box, *keep)) && box->count() > 0) box->setCurrentIndex(box->count() - 1);
        return keep != current_id(box);
    };
    refill(structure_model_, ObjectKind::VariogramModel);
    refill(lmc_, ObjectKind::CoregionalizationModel);
    loadCoefficients();
}

bool LmcTab::setCrossVariables(const QString& head, const QString& tail) {
    const int h = head_->findText(head), t = tail_->findText(tail);
    if (h < 0 || t < 0) return false;
    head_->setCurrentIndex(h);
    tail_->setCurrentIndex(t);
    return true;
}
bool LmcTab::setCrossEngine(const QString& service) {
    const int i = engine_->findData(service);
    if (i < 0) return false;
    engine_->setCurrentIndex(i);
    return true;
}
void LmcTab::setCrossLags(double lag, int nlags) {
    lag_->setValue(lag);
    nlags_->setValue(nlags);
}

std::optional<ObjectId> LmcTab::computeCross() {
    error_.clear();
    Session* s = studio_->session();
    const auto ds = studio_->datasetId();
    if (!ds || engine_->currentIndex() < 0 || head_->currentText().isEmpty()) {
        error_ = tr("Choose a dataset, the head and tail variables and an engine");
        status_->setText(error_);
        return std::nullopt;
    }
    engines::ExpVarParams ep;
    engines::VariablePair vp;
    vp.head = stdstr(head_->currentText());
    vp.tail = stdstr(tail_->currentText());
    vp.est = vp.head == vp.tail ? Estimator::Semivariogram : Estimator::CrossSemivariogram;
    ep.variables = {vp};
    ep.nlags = nlags_->value();
    double lag = lag_->value();
    if (lag <= 0.0) {
        if (const Dataset* d = s->project().get(Ref<Dataset>{*ds}))
            if (auto e = app::dataset_extent(*d)) {
                const double dx = e->max[0] - e->min[0], dy = e->max[1] - e->min[1], dz = e->max[2] - e->min[2];
                lag = 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz) / ep.nlags;
            }
    }
    if (!(lag > 0.0)) {
        error_ = tr("Give the lag (the dataset has no extent)");
        status_->setText(error_);
        return std::nullopt;
    }
    ep.lag_spacing = lag;
    ep.lag_tol = 0.5 * lag;
    ep.directions = {Direction3{}};
    ep.weight_set = studio_->weightSet();
    const std::string service = stdstr(engine_->currentData().toString());
    const std::string name =
        "Variogram " + (vp.head == vp.tail ? vp.head : vp.head + "-" + vp.tail);
    JobContext ctx;
    auto prepared = app::prepare_experimental(s->project(), s->services(), service, *ds, ep, ctx, name);
    auto params = app::exp_var_parameters_json(ep);
    params["service"] = service;
    const auto run = app::commit_native(s->project(), service, std::move(prepared), executor(s), std::move(params));
    status_->setText(qstr(run.message));
    if (!run.ok || run.outputs.empty()) {
        error_ = qstr(run.message);
        return std::nullopt;
    }
    // Tick the new curves for the fit.
    reloadObjects();
    for (int i = 0; i < experimentals_->count(); ++i)
        if (experimentals_->item(i)->data(Qt::UserRole).toString() == idString(run.outputs.front()))
            experimentals_->item(i)->setCheckState(Qt::Checked);
    return run.outputs.front();
}

void LmcTab::setLmcVariables(const QStringList& names) {
    for (int i = 0; i < variables_->count(); ++i)
        variables_->item(i)->setCheckState(names.contains(variables_->item(i)->text()) ? Qt::Checked : Qt::Unchecked);
}
void LmcTab::setExperimentals(const std::vector<ObjectId>& ids) {
    for (int i = 0; i < experimentals_->count(); ++i) {
        const auto id = parseId(experimentals_->item(i)->data(Qt::UserRole).toString());
        const bool on = id && std::find(ids.begin(), ids.end(), *id) != ids.end();
        experimentals_->item(i)->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
}

bool LmcTab::useStructuresFrom(ObjectId id) {
    const VariogramModel* m = studio_->session()->project().get(Ref<VariogramModel>{id});
    if (!m || m->structures.empty()) return false;
    setStructures(m->structures);
    nugget_->setChecked(m->nugget_micro + m->nugget_error > 0.0);
    return true;
}

void LmcTab::setStructures(const std::vector<Structure>& basic) {
    structures_->setRowCount(0);
    for (const auto& st : basic) {
        const int r = structures_->rowCount();
        structures_->insertRow(r);
        structures_->setItem(r, 0, new QTableWidgetItem(qstr(std::string(structure_type_name(st.type)))));
        structures_->setItem(r, 1, new QTableWidgetItem(QString::number(st.length, 'g', 10)));
        structures_->setItem(r, 2, new QTableWidgetItem(QString::number(st.aniso.azimuth, 'g', 10)));
        structures_->setItem(r, 3, new QTableWidgetItem(QString::number(st.aniso.anis1, 'g', 10)));
        structures_->item(r, 0)->setData(Qt::UserRole, st.power);
        structures_->item(r, 1)->setData(Qt::UserRole, QVariant::fromValue(st.aniso.anis2));
    }
}

std::vector<Structure> LmcTab::structures() const {
    std::vector<Structure> out;
    for (int r = 0; r < structures_->rowCount(); ++r) {
        auto text = [&](int c) { return structures_->item(r, c) ? structures_->item(r, c)->text() : QString(); };
        Structure st;
        if (auto t = structure_type_from_name(stdstr(text(0).trimmed().toLower()))) st.type = *t;
        else continue;
        st.length = text(1).toDouble();
        st.aniso.azimuth = text(2).toDouble();
        st.aniso.anis1 = text(3).isEmpty() ? 1.0 : text(3).toDouble();
        if (auto* it = structures_->item(r, 0); it && it->data(Qt::UserRole).isValid()) st.power = it->data(Qt::UserRole).toDouble();
        if (auto* it = structures_->item(r, 1); it && it->data(Qt::UserRole).isValid())
            st.aniso.anis2 = it->data(Qt::UserRole).toDouble();
        out.push_back(st);
    }
    return out;
}

void LmcTab::setFitNugget(bool on) { nugget_->setChecked(on); }

std::optional<ObjectId> LmcTab::fit() {
    error_.clear();
    Session* s = studio_->session();
    app::LmcFitJob job;
    for (int i = 0; i < variables_->count(); ++i)
        if (variables_->item(i)->checkState() == Qt::Checked) job.variables.push_back(stdstr(variables_->item(i)->text()));
    for (int i = 0; i < experimentals_->count(); ++i)
        if (experimentals_->item(i)->checkState() == Qt::Checked)
            if (auto id = parseId(experimentals_->item(i)->data(Qt::UserRole).toString())) job.experimentals.push_back(*id);
    job.basic = structures();
    job.fit_nugget = nugget_->isChecked();
    if (job.basic.empty() && !job.fit_nugget) {
        error_ = tr("Give at least one basic structure");
        status_->setText(error_);
        return std::nullopt;
    }
    const auto run = app::commit_native(s->project(), app::kLmcFitOperation, app::prepare_lmc_fit(s->project(), job),
                                        executor(s), app::lmc_fit_parameters_json(job));
    QString text = qstr(run.message);
    if (run.ok && !run.outputs.empty()) {
        const ObjectId id = run.outputs.front();
        ActiveSelection a = s->project().active();
        a.coregionalization = Ref<CoregionalizationModel>{id};
        s->setActive(std::move(a));
        reloadObjects();
        setCurrentLmc(id);
        status_->setText(text);
        return id;
    }
    error_ = text;
    status_->setText(text);
    return std::nullopt;
}

std::optional<ObjectId> LmcTab::currentLmc() const { return current_id(lmc_); }
bool LmcTab::setCurrentLmc(ObjectId id) {
    const bool ok = select_id(lmc_, id);
    loadCoefficients();
    return ok;
}

void LmcTab::loadCoefficients() {
    loading_ = true;
    coefficients_->setRowCount(0);
    const auto id = current_id(lmc_);
    const CoregionalizationModel* c = id ? studio_->session()->project().get(Ref<CoregionalizationModel>{*id}) : nullptr;
    auto m = c ? c->matrices() : Result<LmcMatrices>(make_error(ErrorCode::InvalidArgument, "none"));
    if (m) {
        const std::size_t n = c->size();
        auto name = [&](std::size_t i) { return i < c->variables.size() ? qstr(c->variables[i]) : QString::number(i + 1); };
        for (std::size_t k = 0; k <= m->sills.size(); ++k) {
            const auto& mat = k == 0 ? m->nugget_micro : m->sills[k - 1];
            QString comp = k == 0 ? tr("nugget")
                                  : tr("%1 %2").arg(qstr(std::string(structure_type_name(m->basic[k - 1].type))))
                                        .arg(m->basic[k - 1].length);
            for (std::size_t i = 0; i < n; ++i)
                for (std::size_t j = i; j < n; ++j) {
                    const int r = coefficients_->rowCount();
                    coefficients_->insertRow(r);
                    auto* a = new QTableWidgetItem(comp);
                    a->setFlags(a->flags() & ~Qt::ItemIsEditable);
                    auto* b = new QTableWidgetItem(i == j ? name(i) : name(i) + QStringLiteral(" × ") + name(j));
                    b->setFlags(b->flags() & ~Qt::ItemIsEditable);
                    auto* v = new QTableWidgetItem(QString::number(mat[i][j], 'g', 10));
                    v->setData(kRole, QList<QVariant>{int(k), int(i), int(j)});
                    coefficients_->setItem(r, 0, a);
                    coefficients_->setItem(r, 1, b);
                    coefficients_->setItem(r, 2, v);
                }
        }
    }
    loading_ = false;
    updateVerdict();
}

bool LmcTab::setSill(int component, int i, int j, double value) {
    if (i > j) std::swap(i, j);
    for (int r = 0; r < coefficients_->rowCount(); ++r) {
        auto* v = coefficients_->item(r, 2);
        const auto key = v->data(kRole).toList();
        if (key.size() == 3 && key[0].toInt() == component && key[1].toInt() == i && key[2].toInt() == j) {
            v->setText(QString::number(value, 'g', 12));
            return true;
        }
    }
    return false;
}

std::optional<CoregionalizationModel> LmcTab::editedModel(QString* why) const {
    const auto id = current_id(lmc_);
    const CoregionalizationModel* c = id ? studio_->session()->project().get(Ref<CoregionalizationModel>{*id}) : nullptr;
    if (!c) {
        if (why) *why = tr("No coregionalization model");
        return std::nullopt;
    }
    auto m = c->matrices();
    if (!m) {
        if (why) *why = qstr(m.error().message);
        return std::nullopt;
    }
    for (int r = 0; r < coefficients_->rowCount(); ++r) {
        auto* v = coefficients_->item(r, 2);
        const auto key = v->data(kRole).toList();
        if (key.size() != 3) continue;
        bool ok = false;
        const double x = v->text().toDouble(&ok);
        if (!ok) {
            if (why) *why = tr("'%1' is not a number").arg(v->text());
            return std::nullopt;
        }
        const auto k = static_cast<std::size_t>(key[0].toInt()), i = static_cast<std::size_t>(key[1].toInt()),
                   j = static_cast<std::size_t>(key[2].toInt());
        auto& mat = k == 0 ? m->nugget_micro : m->sills[k - 1];
        mat[i][j] = mat[j][i] = x;
    }
    CoregionalizationModel out = CoregionalizationModel::from_matrices(c->variables, *m);
    out.notes = c->notes;
    return out;
}

bool LmcTab::editedModelValid(QString* why) const {
    auto m = editedModel(why);
    if (!m) return false;
    if (auto v = m->validate(); !v) {
        if (why) *why = qstr(v.error().message);
        return false;
    }
    return true;
}

void LmcTab::updateVerdict() {
    if (!current_id(lmc_)) {
        verdict_->setText(tr("No coregionalization model: fit one, or load a project that has one."));
        save_->setEnabled(false);
        return;
    }
    QString why;
    const bool ok = editedModelValid(&why);
    verdict_->setText(ok ? tr("Valid LMC: every coefficient matrix is positive semi-definite.")
                         : tr("Not a valid LMC: %1").arg(why));
    verdict_->setProperty("valid", ok);
    save_->setEnabled(ok);
}

bool LmcTab::saveSills() {
    error_.clear();
    QString why;
    auto m = editedModel(&why);
    if (m)
        if (auto v = m->validate(); !v) {
            why = qstr(v.error().message);
            m.reset();
        }
    const auto id = current_id(lmc_);
    if (!m || !id) {
        error_ = why.isEmpty() ? tr("Nothing to save") : tr("Not saved: %1").arg(why);
        status_->setText(error_);
        return false;
    }
    m->notes = m->notes.empty() ? std::string("sills edited") : m->notes + "; sills edited";
    Session* s = studio_->session();
    if (!s->execute(replace_object(s->project(), *id, ObjectValue{std::move(*m)}, std::nullopt, "Edit LMC sills"))) {
        error_ = s->lastError();
        status_->setText(error_);
        return false;
    }
    status_->setText(tr("Sills saved"));
    return true;
}

}  // namespace gw::ui
