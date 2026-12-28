// Session-aware rework of VarioWinReborn src/gui/ModelTabWidget.cpp (MIT,
// verbatim copy in libs/imported/vw_gui/src/). VarioWin's structure table,
// nugget spin box, auto-fit button, GSLIB export, chart and fit-score table
// are kept; the model is the unified gw::VariogramModel (12 structure types,
// micro + error nugget, 3D anisotropy) held in a project object, and fitting
// goes through the registry fitters. Every edit is one undoable command.
#include "gw/ui/vario/model_tab.hpp"

#include "gw/app/vario_ops.hpp"
#include "gw/engines/services.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/convention/par_variogram.hpp"
#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"
#include "gw/ui/vario/variogram_studio.hpp"
#include "vario_common.hpp"
#include "vario_runner.hpp"

#include "LineChartWidget.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gw::ui {

namespace {

// Displayed range = A × factor: the practical range for bounded types
// (VariogramModel::practical_range), A itself for unbounded ones.
double rangeFactor(StructureType t) {
    VariogramModel m;
    m.structures = {Structure{t, 1.0, 1.0}};
    const double r = m.practical_range(0);
    return std::isfinite(r) && r > 0.0 ? r : 1.0;
}

QDoubleSpinBox* makeSpin(QWidget* parent, double lo, double hi, int decimals) {
    auto* s = new QDoubleSpinBox(parent);
    s->setRange(lo, hi);
    s->setDecimals(decimals);
    s->setKeyboardTracking(false);   // one command per finished entry, not per keystroke
    s->setFrame(false);
    return s;
}

// E-D-3: the same first structure as gwb fit (app::default_start_structure).
Structure defaultStructure(const ExperimentalVariogram* ev) {
    return app::default_start_structure(ev ? *ev : ExperimentalVariogram{});
}

}  // namespace

ModelTab::ModelTab(VariogramStudio* studio, QWidget* parent) : QWidget(parent), studio_(studio) {
    Session* session = studio_->session();
    modelCombo_ = new QComboBox(this);
    modelCombo_->setObjectName(QStringLiteral("modelCombo"));
    targetCombo_ = new QComboBox(this);
    targetCombo_->setObjectName(QStringLiteral("fitTargetCombo"));

    fitterCombo_ = new QComboBox(this);
    fitterCombo_->setObjectName(QStringLiteral("fitterCombo"));
    for (const auto& info : session->services().list(engines::ServiceKind::VariogramFitter))
        fitterCombo_->addItem(qstr(info.title), qstr(info.id));
    if (auto d = session->services().default_id(engines::ServiceKind::VariogramFitter)) setFitterId(qstr(*d));
    if (const QString f = AppSettings::defaultFitter(); !f.isEmpty()) setFitterId(f);

    weightingCombo_ = new QComboBox(this);
    weightingCombo_->setObjectName(QStringLiteral("weightingCombo"));
    weightingCombo_->addItem(QStringLiteral("Equal"), static_cast<int>(engines::FitSpec::Weighting::Equal));
    weightingCombo_->addItem(QStringLiteral("Pairs"), static_cast<int>(engines::FitSpec::Weighting::Pairs));
    weightingCombo_->addItem(QStringLiteral("Pairs / distance"),
                             static_cast<int>(engines::FitSpec::Weighting::PairsOverDistance));
    weightingCombo_->addItem(QStringLiteral("Cressie"), static_cast<int>(engines::FitSpec::Weighting::Cressie));
    weightingCombo_->setCurrentIndex(1);

    nuggetSpin_ = makeSpin(this, 0.0, 1e12, 4);
    nuggetSpin_->setObjectName(QStringLiteral("nuggetSpin"));
    nuggetSpin_->setFrame(true);
    nuggetSpin_->setToolTip(QStringLiteral("Micro-scale nugget (GSLIB c0, VarioWin nugget): kriging stays exact"));
    errorNuggetSpin_ = makeSpin(this, 0.0, 1e12, 4);
    errorNuggetSpin_->setObjectName(QStringLiteral("errorNuggetSpin"));
    errorNuggetSpin_->setFrame(true);
    errorNuggetSpin_->setToolTip(QStringLiteral("Measurement-error nugget: kriging smooths at data points"));

    structureTable_ = new QTableWidget(0, ColumnCount, this);
    structureTable_->setObjectName(QStringLiteral("structureTable"));
    structureTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    structureTable_->horizontalHeader()->setStretchLastSection(true);

    maxLagSpin_ = makeSpin(this, 0.0, 1e12, 4);
    maxLagSpin_->setObjectName(QStringLiteral("maxLagSpin"));
    maxLagSpin_->setFrame(true);
    maxLagSpin_->setToolTip(QStringLiteral("Maximum lag distance to include in the fit (0 = no limit)"));
    fixNuggetCheck_ = new QCheckBox(QStringLiteral("Fix nugget"), this);
    fixNuggetCheck_->setObjectName(QStringLiteral("fixNuggetCheck"));
    fixAnglesCheck_ = new QCheckBox(QStringLiteral("Fix angles"), this);
    fixAnglesCheck_->setObjectName(QStringLiteral("fixAnglesCheck"));
    fixAnglesCheck_->setChecked(true);

    addButton_ = new QPushButton(QStringLiteral("Add Structure"), this);
    addButton_->setObjectName(QStringLiteral("addStructureButton"));
    removeButton_ = new QPushButton(QStringLiteral("Remove Selected"), this);
    // Review UI L6: the GSLIB forms and the Krige / Simulate dialogs bind the model
    // object directly; the file is only for GSLIB runs outside the Workbench.
    exportButton_ = new QPushButton(QStringLiteral("Export for external GSLIB..."), this);
    exportButton_->setObjectName(QStringLiteral("exportButton"));
    exportButton_->setToolTip(QStringLiteral(
        "Writes the model as a GSLIB variogram block (.par lines) for GSLIB programs run outside the "
        "Workbench.\nNot needed inside the Workbench: the GSLIB forms and the Krige / Simulate dialogs "
        "use the model directly."));
    autoFitButton_ = new QPushButton(QStringLiteral("Auto-fit"), this);
    autoFitButton_->setObjectName(QStringLiteral("autoFitButton"));
    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("statusLabel"));
    statusLabel_->setWordWrap(true);
    staleLabel_ = new QLabel(this);
    staleLabel_->setObjectName(QStringLiteral("staleLabel"));
    staleLabel_->setStyleSheet(QStringLiteral("color: #c06000"));
    staleLabel_->setWordWrap(true);
    staleLabel_->hide();
    acceptButton_ = new QPushButton(QStringLiteral("Accept model"), this);
    acceptButton_->setObjectName(QStringLiteral("acceptModelButton"));
    acceptButton_->setToolTip(QStringLiteral("Keep the model as it is for the changed experimental variogram "
                                             "(one undo step; results built from the model stay up to date)"));
    acceptButton_->hide();
    verticalCheck_ = new QCheckBox(QStringLiteral("3D model (vertical range, dip, plunge)"), this);
    verticalCheck_->setObjectName(QStringLiteral("verticalCheck"));
    verticalCheck_->setToolTip(QStringLiteral(
        "Unchecked: a 2D model (no vertical anisotropy; krige3d notes it). New models follow the dataset."));

    chart_ = new LineChartWidget(this);
    chart_->setObjectName(QStringLiteral("modelChart"));
    fitScoreTable_ = new QTableWidget(0, 2, this);
    fitScoreTable_->setObjectName(QStringLiteral("fitScoreTable"));
    fitScoreTable_->setHorizontalHeaderLabels({QStringLiteral("Direction"), QStringLiteral("Fit Score (lower is better)")});
    fitScoreTable_->horizontalHeader()->setStretchLastSection(true);
    fitScoreTable_->setMaximumHeight(130);

    auto* top = new QFormLayout;
    top->addRow(QStringLiteral("Model:"), modelCombo_);
    top->addRow(QStringLiteral("Fit to:"), targetCombo_);
    auto* nuggets = new QHBoxLayout;
    nuggets->addWidget(nuggetSpin_);
    nuggets->addWidget(new QLabel(QStringLiteral("Error nugget:"), this));
    nuggets->addWidget(errorNuggetSpin_);
    top->addRow(QStringLiteral("Nugget:"), nuggets);
    top->addRow(QString(), verticalCheck_);

    auto* fitRow = new QHBoxLayout;
    fitRow->addWidget(new QLabel(QStringLiteral("Fitter:"), this));
    fitRow->addWidget(fitterCombo_);
    fitRow->addWidget(new QLabel(QStringLiteral("Weights:"), this));
    fitRow->addWidget(weightingCombo_);
    fitRow->addStretch(1);
    auto* fitRow2 = new QHBoxLayout;
    fitRow2->addWidget(new QLabel(QStringLiteral("Max lag (0=all):"), this));
    fitRow2->addWidget(maxLagSpin_);
    fitRow2->addWidget(fixNuggetCheck_);
    fitRow2->addWidget(fixAnglesCheck_);
    fitRow2->addStretch(1);

    auto* buttonRow = new QHBoxLayout;
    buttonRow->addWidget(addButton_);
    buttonRow->addWidget(removeButton_);
    buttonRow->addWidget(exportButton_);
    buttonRow->addWidget(autoFitButton_);
    buttonRow->addStretch(1);

    auto* left = new QVBoxLayout;
    left->addLayout(top);
    left->addWidget(structureTable_, 1);
    left->addLayout(fitRow);
    left->addLayout(fitRow2);
    left->addLayout(buttonRow);
    left->addWidget(statusLabel_);
    auto* staleRow = new QHBoxLayout;
    staleRow->addWidget(staleLabel_, 1);
    staleRow->addWidget(acceptButton_);
    left->addLayout(staleRow);
    left->addWidget(fitScoreTable_);
    auto* leftPanel = new QWidget(this);
    leftPanel->setLayout(left);
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(leftPanel);
    splitter->addWidget(chart_);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    auto* layout = new QHBoxLayout(this);
    layout->addWidget(splitter);

    connect(nuggetSpin_, &QDoubleSpinBox::valueChanged, this, [this] { onNuggetEdited(); });
    connect(errorNuggetSpin_, &QDoubleSpinBox::valueChanged, this, [this] { onNuggetEdited(); });
    connect(addButton_, &QPushButton::clicked, this, &ModelTab::addStructure);
    connect(removeButton_, &QPushButton::clicked, this, &ModelTab::removeSelectedStructure);
    connect(exportButton_, &QPushButton::clicked, this, &ModelTab::browseAndExport);
    connect(acceptButton_, &QPushButton::clicked, this, &ModelTab::acceptModel);
    connect(verticalCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (updating_) return;
        VariogramModel m = currentValue();
        if (m.vertical_defined == on) return;
        m.vertical_defined = on;
        if (!commit(m, QStringLiteral("Edit 3D model flag"))) statusLabel_->setText(studio_->session()->lastError());
    });
    connect(autoFitButton_, &QPushButton::clicked, this, &ModelTab::startAutoFit);
    connect(studio_, &VariogramStudio::busyChanged, this, [this](bool busy) { autoFitButton_->setEnabled(!busy); });
    connect(modelCombo_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_) return;
        if (auto id = currentModel()) {
            ActiveSelection a = studio_->session()->project().active();
            a.model = Ref<VariogramModel>{*id};
            studio_->session()->setActive(std::move(a));
        }
        refreshFromProject();
    });
    connect(targetCombo_, &QComboBox::currentIndexChanged, this, [this] {
        if (!updating_) refreshChart();
    });
    connect(studio_, &VariogramStudio::contextChanged, this, &ModelTab::refreshDimensionality);
    // Review UI M1: the tab edits the project's active model when another window
    // (tree "Set active", Krige / Simulate dialogs) makes a model active.
    connect(studio_->session()->events(), &ProjectEvents::activeChanged, this, [this] {
        const Project& p = studio_->session()->project();
        const auto& a = p.active().model;
        if (a && p.get(a.value()) && currentModel() != a->id) setCurrentModel(a->id);
    });
    connect(studio_, &VariogramStudio::angleConventionChanged, this, &ModelTab::refreshFromProject);
    connect(session->events(), &ProjectEvents::changed, this, &ModelTab::refreshFromProject);

    refreshFromProject();
}

// ---- selection ---------------------------------------------------------------------------------

std::optional<ObjectId> ModelTab::currentModel() const { return vario::comboObject(modelCombo_); }

void ModelTab::setCurrentModel(std::optional<ObjectId> id) {
    const int i = id ? modelCombo_->findData(idString(*id)) : 0;
    modelCombo_->setCurrentIndex(i < 0 ? 0 : i);
}

std::optional<ObjectId> ModelTab::fitTarget() const { return vario::comboObject(targetCombo_); }

void ModelTab::setFitTarget(std::optional<ObjectId> id) {
    const int i = id ? targetCombo_->findData(idString(*id)) : -1;
    if (i >= 0) targetCombo_->setCurrentIndex(i);
}

QString ModelTab::fitterId() const { return fitterCombo_->currentData().toString(); }

bool ModelTab::setFitterId(const QString& id) {
    const int i = fitterCombo_->findData(id);
    if (i < 0) return false;
    fitterCombo_->setCurrentIndex(i);
    return true;
}

QString ModelTab::statusText() const { return statusLabel_->text(); }

void ModelTab::reloadCombos() {
    const Project& p = studio_->session()->project();
    std::optional<ObjectId> model = currentModel();
    if (!model && p.active().model && p.contains(p.active().model->id) && modelCombo_->count() <= 1)
        model = p.active().model->id;   // first fill: follow the project's active model
    std::optional<ObjectId> target = fitTarget();
    if (!target && model) {   // default target: what the model was built from
        for (const Dependency& d : p.dependencies_of(*model))
            if (p.get(Ref<ExperimentalVariogram>{d.id})) target = d.id;
    }
    updating_ = true;
    vario::fillObjectCombo(modelCombo_, p, ObjectKind::VariogramModel, QStringLiteral("<new model>"), model);
    vario::fillObjectCombo(targetCombo_, p, ObjectKind::ExperimentalVariogram, QString(), target);
    updating_ = false;
}

// ---- model <-> widgets ----------------------------------------------------------------------------

VariogramModel ModelTab::currentValue() const {
    if (const auto id = currentModel())
        if (const auto* m = studio_->session()->project().get(Ref<VariogramModel>{*id})) return *m;
    VariogramModel fresh;   // review data D-19: a new model is 3D only for 3D data
    fresh.vertical_defined = studio_->datasetIs3D();
    return fresh;
}

bool ModelTab::commit(const VariogramModel& model, const QString& label) {
    Session* s = studio_->session();
    if (const auto id = currentModel(); id && s->project().get(Ref<VariogramModel>{*id})) {
        // Review UI L6: a labelled replace (not a macro), so consecutive steps of
        // the same field merge into one undo entry.
        return s->execute(replace_object(s->project(), *id, ObjectValue{model}, std::nullopt, stdstr(label)));
    }
    // No model object yet: the first edit creates it (and makes it active).
    QString name = studio_->variable().isEmpty() ? QStringLiteral("Variogram model")
                                                 : QStringLiteral("Model %1").arg(studio_->variable());
    auto id = s->addObject(ObjectValue{model}, name);
    if (!id) return false;
    setCurrentModel(*id);
    ActiveSelection a = s->project().active();
    a.model = Ref<VariogramModel>{*id};
    s->setActive(std::move(a));
    return true;
}

void ModelTab::onNuggetEdited() {
    if (updating_) return;
    VariogramModel m = currentValue();
    m.nugget_micro = nuggetSpin_->value();
    m.nugget_error = errorNuggetSpin_->value();
    if (!commit(m, QStringLiteral("Edit nugget"))) statusLabel_->setText(studio_->session()->lastError());
}

void ModelTab::onCellEdited(int row, int column) {
    if (updating_) return;
    VariogramModel m = currentValue();
    if (row < 0 || static_cast<std::size_t>(row) >= m.structures.size()) return;
    Structure& s = m.structures[static_cast<std::size_t>(row)];
    auto spin = [&](int col) { return qobject_cast<QDoubleSpinBox*>(structureTable_->cellWidget(row, col)); };
    const double shownRange = spin(ColRange)->value();
    const double shownMinor = spin(ColMinorRange)->value();
    const double shownVert = spin(ColVertRange)->value();
    switch (column) {
        case ColType: {
            auto* combo = qobject_cast<QComboBox*>(structureTable_->cellWidget(row, ColType));
            const auto t = static_cast<StructureType>(combo->currentData().toInt());
            if (t == s.type) return;
            const double practical = s.length * rangeFactor(s.type);
            s.type = t;
            if (t == StructureType::Power) s.length = 1.0;
            else s.length = practical / rangeFactor(t);   // keep the displayed range
            break;
        }
        case ColSill: s.sill = spin(ColSill)->value(); break;
        case ColRange:
            // Minor and vertical ranges keep their displayed values (VarioWin semantics).
            s.length = shownRange / rangeFactor(s.type);
            if (shownRange > 0.0) {
                s.aniso.anis1 = shownMinor / shownRange;
                s.aniso.anis2 = shownVert / shownRange;
            }
            break;
        case ColPower: s.power = spin(ColPower)->value(); break;
        case ColMinorRange:
            if (shownRange > 0.0) s.aniso.anis1 = shownMinor / shownRange;
            break;
        case ColVertRange:
            if (shownRange > 0.0) s.aniso.anis2 = shownVert / shownRange;
            break;
        case ColAngle: s.aniso.azimuth = studio_->fromDisplayAngle(spin(ColAngle)->value()); break;
        case ColDip: s.aniso.dip = spin(ColDip)->value(); break;
        case ColPlunge: s.aniso.plunge = spin(ColPlunge)->value(); break;
        default: return;
    }
    if (!commit(m, QStringLiteral("Edit variogram structure"))) statusLabel_->setText(studio_->session()->lastError());
}

void ModelTab::addRowWidgets(int row) {
    auto* typeCombo = new QComboBox(structureTable_);
    typeCombo->setFrame(false);
    for (int t = 0; t < kStructureTypeCount; ++t) {
        const auto type = static_cast<StructureType>(t);
        QString label = qstr(structure_type_name(type));
        if (!label.isEmpty()) label[0] = label[0].toUpper();
        typeCombo->addItem(label, t);
    }
    structureTable_->setCellWidget(row, ColType, typeCombo);
    connect(typeCombo, &QComboBox::currentIndexChanged, this, [this, typeCombo] {
        for (int r = 0; r < structureTable_->rowCount(); ++r)
            if (structureTable_->cellWidget(r, ColType) == typeCombo) onCellEdited(r, ColType);
    });
    struct Spec {
        int col;
        double lo, hi;
        int decimals;
    };
    const Spec specs[] = {{ColSill, 0.0, 1e12, 4},     {ColRange, 1e-6, 1e12, 4},   {ColPower, 0.001, 1.999, 3},
                          {ColMinorRange, 1e-6, 1e12, 4}, {ColAngle, 0.0, 360.0, 2}, {ColVertRange, 1e-6, 1e12, 4},
                          {ColDip, -90.0, 90.0, 2},    {ColPlunge, -180.0, 360.0, 2}};
    for (const Spec& sp : specs) {
        QDoubleSpinBox* spin = makeSpin(structureTable_, sp.lo, sp.hi, sp.decimals);
        structureTable_->setCellWidget(row, sp.col, spin);
        const int col = sp.col;
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this, spin, col] {
            for (int r = 0; r < structureTable_->rowCount(); ++r)
                if (structureTable_->cellWidget(r, col) == spin) onCellEdited(r, col);
        });
    }
}

void ModelTab::setRowValues(int row, const Structure& s) {
    auto spin = [&](int col) { return qobject_cast<QDoubleSpinBox*>(structureTable_->cellWidget(row, col)); };
    auto* combo = qobject_cast<QComboBox*>(structureTable_->cellWidget(row, ColType));
    combo->setCurrentIndex(combo->findData(static_cast<int>(s.type)));
    const double shownRange = s.length * rangeFactor(s.type);
    spin(ColSill)->setValue(s.sill);
    spin(ColRange)->setValue(shownRange);
    spin(ColPower)->setValue(s.power);
    spin(ColPower)->setEnabled(s.type == StructureType::Power);
    spin(ColMinorRange)->setValue(shownRange * s.aniso.anis1);
    spin(ColAngle)->setValue(studio_->toDisplayAngle(s.aniso.azimuth));
    spin(ColVertRange)->setValue(shownRange * s.aniso.anis2);
    spin(ColDip)->setValue(s.aniso.dip);
    spin(ColPlunge)->setValue(s.aniso.plunge);
    const bool bounded = is_bounded(s.type);
    spin(ColRange)->setToolTip(bounded ? QStringLiteral("Practical range (A = %1)").arg(s.length)
                                       : QStringLiteral("Length parameter A of the unbounded type"));
}

void ModelTab::populateTable(const VariogramModel& model) {
    // Called with updating_ = true: widget signals are ignored by the slots.
    const int rows = static_cast<int>(model.structures.size());
    if (structureTable_->rowCount() != rows) {
        structureTable_->setRowCount(0);
        structureTable_->setRowCount(rows);
        for (int r = 0; r < rows; ++r) addRowWidgets(r);
    }
    for (int r = 0; r < rows; ++r) setRowValues(r, model.structures[static_cast<std::size_t>(r)]);
    nuggetSpin_->setValue(model.nugget_micro);
    errorNuggetSpin_->setValue(model.nugget_error);
}

// ---- actions ------------------------------------------------------------------------------------------

bool ModelTab::addStructure() {
    VariogramModel m = currentValue();
    const auto target = fitTarget();
    const ExperimentalVariogram* ev =
        target ? studio_->session()->project().get(Ref<ExperimentalVariogram>{*target}) : nullptr;
    Structure s = defaultStructure(ev);
    if (!m.structures.empty()) {
        s.sill = std::max(1e-6, 0.5 * m.structures.back().sill);
        s.length = m.structures.back().length * 2.0;
    }
    m.structures.push_back(s);
    if (!commit(m, QStringLiteral("Add variogram structure"))) {
        statusLabel_->setText(studio_->session()->lastError());
        return false;
    }
    return true;
}

bool ModelTab::removeSelectedStructure() {
    const int row = structureTable_->currentRow();
    VariogramModel m = currentValue();
    if (row < 0 || static_cast<std::size_t>(row) >= m.structures.size()) return false;
    m.structures.erase(m.structures.begin() + row);
    return commit(m, QStringLiteral("Remove variogram structure"));
}

bool ModelTab::runAutoFit() {
    lastFitOk_ = false;
    if (!startAutoFit()) return false;
    studio_->waitForIdle();
    return lastFitOk_;
}

bool ModelTab::startAutoFit() {
    lastFitOk_ = false;
    Session* session = studio_->session();
    if (studio_->isBusy()) {
        statusLabel_->setText(QStringLiteral("A computation is running -- wait for it or cancel it."));
        return false;
    }
    const Project& p = session->project();
    const auto target = fitTarget();
    const auto evSnap = target ? p.snapshot(Ref<ExperimentalVariogram>{*target}) : nullptr;
    if (!evSnap || evSnap->curves.empty()) {
        statusLabel_->setText(QStringLiteral("Auto-fit failed: compute a variogram in the Variogram tab first."));
        return false;
    }
    VariogramModel start = currentValue();
    if (start.structures.empty()) start.structures.push_back(defaultStructure(evSnap.get()));

    engines::FitSpec spec;
    spec.weighting = static_cast<engines::FitSpec::Weighting>(weightingCombo_->currentData().toInt());
    spec.max_lag = maxLagSpin_->value();
    spec.fix_nugget = fixNuggetCheck_->isChecked();
    spec.fix_angles = fixAnglesCheck_->isChecked();

    // Review services H4 / UI M2: the fit is a recorded native run (fitter,
    // FitSpec and the fitter's notes in the RunRecord). A fitter that cannot
    // honour an option refuses (gw.not_implemented); the refusal is shown.
    // E-WS9-2: the fitter runs on the Studio's worker; the model object is
    // replaced (or added) on the UI thread when it finishes.
    const std::string service = stdstr(fitterId());
    const auto id = currentModel();
    app::ReplaceSpec replace;
    if (id && p.get(Ref<VariogramModel>{*id})) replace.outputs = {*id};
    std::vector<std::string> taken;
    for (ObjectId m : p.list(ObjectKind::VariogramModel)) taken.push_back(p.name_of(m));
    const std::string name = app::unique_name(
        taken, "Model " + (studio_->variable().isEmpty() ? p.name_of(*target) : stdstr(studio_->variable())));
    auto job = app::begin_fit(p, session->services(), service, *target, start, spec, name, replace,
                              replace.outputs.empty() ? std::nullopt : std::optional(*id));
    if (!job) {
        statusLabel_->setText(QStringLiteral("Auto-fit failed: %1").arg(formatError(job.error())));
        session->reportError(QStringLiteral("Auto-fit"), job.error());
        return false;
    }
    const QString fitter = fitterId();
    const bool started = vario::startVarioJob(
        studio_->runner(), session, QStringLiteral("Auto-fit (%1)").arg(fitter), this, std::move(*job),
        [this, session, fitter](const vario::VarioOutcome& out) {
            if (out.cancelled) {
                statusLabel_->setText(QStringLiteral("Auto-fit cancelled; the model was not changed."));
                return;
            }
            if (out.error) {
                statusLabel_->setText(QStringLiteral("Auto-fit failed: %1").arg(formatError(*out.error)));
                session->reportError(QStringLiteral("Auto-fit"), *out.error);
                return;
            }
            if (!out.run.ok || out.run.outputs.empty()) {
                statusLabel_->setText(QStringLiteral("Auto-fit failed: %1").arg(qstr(out.run.message)));
                return;
            }
            const ObjectId nid = out.run.outputs.front();
            if (currentModel() != std::optional<ObjectId>(nid)) {
                setCurrentModel(nid);
                ActiveSelection a = session->project().active();
                a.model = Ref<VariogramModel>{nid};
                session->setActive(std::move(a));
            }
            QString text = QStringLiteral("Auto-fit (%1): %2").arg(fitter, qstr(out.run.message));
            for (const auto& n : out.notes) text += QStringLiteral(" ") + qstr(n);
            statusLabel_->setText(text);
            session->reportMessage(text);
            lastFitOk_ = true;
        });
    if (!started) {
        statusLabel_->setText(QStringLiteral("A computation is running -- wait for it or cancel it."));
        return false;
    }
    statusLabel_->setText(QStringLiteral("Auto-fitting with %1... (Cancel in the top bar)").arg(fitter));
    return true;
}

bool ModelTab::exportToGslibFile(const QString& path) {
    const VariogramModel m = currentValue();
    if (m.structures.empty()) {
        statusLabel_->setText(QStringLiteral("Nothing to export: add at least one structure first."));
        return false;
    }
    auto g = convention::to_gslib(m);
    if (!g) {
        statusLabel_->setText(QStringLiteral("Export failed: %1").arg(formatError(g.error())));
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        statusLabel_->setText(QStringLiteral("Failed to open file for writing: %1").arg(path));
        return false;
    }
    QTextStream out(&file);
    for (const std::string& line : convention::par::write_lines(g->value, convention::par::Shape::Gslib3d2Line))
        out << qstr(line) << '\n';
    QString text = QStringLiteral("Exported to %1").arg(path);
    for (const auto& n : g->notes) text += QStringLiteral(" [%1]").arg(qstr(n.text));
    statusLabel_->setText(text);
    return true;
}

bool ModelTab::acceptModel() {
    Session* s = studio_->session();
    const auto id = currentModel();
    if (!id || !s->project().is_stale(*id)) return false;
    if (!s->execute(accept_dependencies(s->project(), *id, "Accept model"))) {
        statusLabel_->setText(s->lastError());
        return false;
    }
    statusLabel_->setText(s->project().is_stale(*id)
                              ? QStringLiteral("Accepted, but an input of the model was removed: fit it again.")
                              : QStringLiteral("Model accepted as it is for the current experimental variogram."));
    return true;
}

void ModelTab::browseAndExport() {
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export GSLIB variogram block (for GSLIB outside the Workbench)"));
    if (!path.isEmpty()) exportToGslibFile(path);
}

// ---- refresh --------------------------------------------------------------------------------------------

void ModelTab::refreshFromProject() {
    reloadCombos();
    updating_ = true;
    structureTable_->setHorizontalHeaderLabels({QStringLiteral("Type"), QStringLiteral("Sill"),
                                                QStringLiteral("Range"), QStringLiteral("Power"),
                                                QStringLiteral("Minor Range"),
                                                studio_->useAzimuth() ? QStringLiteral("Azimuth (deg)")
                                                                      : QStringLiteral("Angle (deg)"),
                                                QStringLiteral("Vert. Range"), QStringLiteral("Dip"),
                                                QStringLiteral("Plunge")});
    populateTable(currentValue());
    updating_ = false;
    const auto id = currentModel();
    if (id && studio_->session()->project().is_stale(*id)) {
        staleLabel_->setText(QStringLiteral("Stale: the experimental variogram changed since this model was fitted "
                                            "-- run Auto-fit again, or click Accept model to keep it as it is."));
        staleLabel_->show();
        acceptButton_->show();
    } else {
        staleLabel_->hide();
        acceptButton_->hide();
    }
    refreshDimensionality();
    refreshChart();
}

void ModelTab::refreshDimensionality() {
    // Review UI L6 / data D-19: the model's own flag, not the Studio dataset's
    // dimensionality (a 3D model shown with a 2D dataset keeps its vertical range).
    const bool is3D = currentValue().vertical_defined;
    {
        const QSignalBlocker block(verticalCheck_);
        verticalCheck_->setChecked(is3D);
    }
    structureTable_->setColumnHidden(ColVertRange, !is3D);
    structureTable_->setColumnHidden(ColDip, !is3D);
    structureTable_->setColumnHidden(ColPlunge, !is3D);
}

void ModelTab::refreshChart() {
    const Project& p = studio_->session()->project();
    const auto target = fitTarget();
    const ExperimentalVariogram* ev = target ? p.get(Ref<ExperimentalVariogram>{*target}) : nullptr;
    const auto id = currentModel();
    const VariogramModel* model = id ? p.get(Ref<VariogramModel>{*id}) : nullptr;

    static const QVector<QColor> expColors = {Qt::red, Qt::darkRed, Qt::magenta};
    static const QVector<QColor> modelColors = {Qt::blue, Qt::darkBlue, Qt::cyan};
    QVector<LineChartWidget::Series> series;
    double maxLag = 0.0;
    if (ev)
        for (const auto& c : ev->curves)
            for (const auto& b : c.lags)
                if (b.pairs > 0) maxLag = std::max(maxLag, b.mean_distance);
    if (maxLag <= 0.0) maxLag = model && !model->structures.empty() ? 1.5 * model->practical_range(0) : 100.0;
    if (!std::isfinite(maxLag) || maxLag <= 0.0) maxLag = 100.0;

    constexpr int kSamples = 50;
    auto modelSeries = [&](const Direction3& dir, const QString& name, const QColor& color) {
        LineChartWidget::Series s;
        s.name = name;
        s.color = color;
        const auto u = vario::unitVector(dir);
        for (int i = 0; i <= kSamples; ++i) {
            const double h = maxLag * static_cast<double>(i) / kSamples;
            s.points.push_back(QPointF(h, model->gamma(h * u[0], h * u[1], h * u[2])));
        }
        return s;
    };
    fitScoreTable_->setRowCount(0);
    if (ev) {
        for (std::size_t d = 0; d < ev->curves.size(); ++d) {
            const DirectionalCurve& c = ev->curves[d];
            const QString label = vario::isOmni(c.dir)
                                      ? QStringLiteral("Omnidirectional")
                                      : QStringLiteral("Direction %1").arg(studio_->toDisplayAngle(c.dir.azimuth));
            LineChartWidget::Series e;
            e.name = QStringLiteral("Experimental %1").arg(label);
            e.color = expColors[static_cast<int>(d % static_cast<std::size_t>(expColors.size()))];
            for (const auto& b : c.lags)
                if (b.pairs > 0 && std::isfinite(b.value)) e.points.push_back(QPointF(b.mean_distance, b.value));
            series.push_back(e);
            if (model) {
                series.push_back(modelSeries(c.dir, QStringLiteral("Model %1").arg(label),
                                             modelColors[static_cast<int>(d % static_cast<std::size_t>(modelColors.size()))]));
                const int row = fitScoreTable_->rowCount();
                fitScoreTable_->insertRow(row);
                fitScoreTable_->setItem(row, 0, new QTableWidgetItem(label));
                fitScoreTable_->setItem(row, 1, new QTableWidgetItem(QString::number(vario::fitScore(*model, c))));
            }
        }
    } else if (model) {
        series.push_back(modelSeries(Direction3{}, QStringLiteral("Model"), Qt::blue));
    }
    chart_->setSeries(series);
}

}  // namespace gw::ui
