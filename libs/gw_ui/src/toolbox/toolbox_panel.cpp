#include "toolbox/toolbox_panel.hpp"

#include "charts/session_chart_view.hpp"
#include "toolbox/gslib_toolbox_services.hpp"

#include "gw/gslib/par_import.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QSpinBox>
#include <QLabel>
#include <QListWidget>
#include <QMetaMethod>
#include <QPushButton>
#include <QSplitter>
#include <QSet>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>

namespace gw::ui {

namespace {
QString kind_label(ObjectKind k) {
    const auto n = object_kind_name(k);
    return QString::fromUtf8(n.data(), static_cast<qsizetype>(n.size()));
}
}  // namespace

ToolboxPanel::ToolboxPanel(const ProgramSchema& schema, Project& project, IBinder& binder, IRunner& runner,
                           QWidget* parent)
    : QWidget(parent), schema_(schema), project_(project), runner_(runner) {
    auto* layout = new QVBoxLayout(this);
    buildBindingOptions(binder);
    buildStackPicker();
    buildGridInputPickers();
    if (options_box_) layout->addWidget(options_box_);
    auto* split = new QSplitter(Qt::Vertical, this);
    form_ = new BoundFormWidget(schema_, project_, binder, split);
    split->addWidget(form_);

    auto* lower = new QWidget(split);
    auto* lowerLayout = new QVBoxLayout(lower);
    lowerLayout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout();
    run_ = new QPushButton(tr("Run %1").arg(schema_.title.isEmpty() ? schema_.program : schema_.title), lower);
    bar->addWidget(run_);
    load_par_ = new QPushButton(tr("Load .par..."), lower);
    load_par_->setToolTip(tr("Read a GSLIB parameter file of %1 into the form: its values become overrides; "
                             "the data file and its columns stay linked to the project")
                              .arg(schema_.program));
    bar->addWidget(load_par_);
    bar->addStretch();
    lowerLayout->addLayout(bar);
    console_ = new RunConsoleWidget(lower);
    console_->attach(&runner_, /*follow_finished=*/false);
    lowerLayout->addWidget(console_, 1);
    results_label_ = new QLabel(tr("Results"), lower);
    lowerLayout->addWidget(results_label_);
    results_ = new QListWidget(lower);
    results_->setMaximumHeight(120);
    lowerLayout->addWidget(results_);
    split->addWidget(lower);
    layout->addWidget(split);

    connect(run_, &QPushButton::clicked, this, [this] { run(); });
    connect(load_par_, &QPushButton::clicked, this, &ToolboxPanel::chooseParFile);
    connect(form_, &BoundFormWidget::runnableChanged, this, &ToolboxPanel::updateRunButton);
    connect(&runner_, &IRunner::finished, this, &ToolboxPanel::onFinished);
    connect(results_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (auto id = ObjectId::parse(item->data(Qt::UserRole).toString().toStdString())) openResult(*id);
    });
    if (options_box_) {
        settings_token_ = project_.subscribe([this](std::span<const ChangeEvent> evs) {
            bool settings = false, stacks = false, grids = false;
            for (const auto& e : evs) {
                settings = settings || e.change == ChangeKind::SettingsChanged;
                const bool listed = e.change == ChangeKind::Added || e.change == ChangeKind::Removed ||
                                    e.change == ChangeKind::Modified;
                stacks = stacks || (e.kind == ObjectKind::GridStack && listed);
                grids = grids || (listed && (e.kind == ObjectKind::Grid || e.kind == ObjectKind::GridStack ||
                                             e.kind == ObjectKind::Dataset));
            }
            if (settings) syncBindingOptions();
            if (stacks && stack_box_) refreshStacks();
            if (grids && !grid_input_rows_.empty()) refreshGridInputs();
        });
    }
    updateRunButton();
}

ToolboxPanel::~ToolboxPanel() {
    if (settings_token_ >= 0) project_.unsubscribe(settings_token_);
}

void ToolboxPanel::buildBindingOptions(IBinder& binder) {
    gslib_binder_ = dynamic_cast<GslibBinder*>(&binder);
    if (!gslib_binder_) return;
    auto op = gslib_binder_->operation(schema_);
    if (!op) return;
    const auto& b = op->bindings;
    const bool sill = b.variogram && b.variogram->normalize_sill;
    const bool fold = b.variogram.has_value();
    const bool seed = !b.seed.empty();
    if (!sill && !fold && !seed) return;
    const ModellingSettings cur = project_.settings();
    options_box_ = new QGroupBox(tr("Binding options"), this);
    auto* fl = new QFormLayout(options_box_);
    if (sill) {
        sill_box_ = new QComboBox(options_box_);
        sill_box_->addItem(tr("Require a total sill of 1 (refuse otherwise)"), static_cast<int>(gslib::SillPolicy::Require));
        sill_box_->addItem(tr("Rescale the sills to 1 (recorded approximation)"), static_cast<int>(gslib::SillPolicy::Rescale));
        sill_box_->addItem(tr("As is (write the sills unchanged)"), static_cast<int>(gslib::SillPolicy::AsIs));
        sill_box_->setCurrentIndex(sill_box_->findData(static_cast<int>(cur.sill_policy)));
        sill_box_->setToolTip(tr("Normal-score programs need a model with total sill 1 (WS8-4). A project "
                                 "setting: native.sgsim and the Simulate dialog use the same value."));
        fl->addRow(tr("Sill policy"), sill_box_);
        connect(sill_box_, &QComboBox::currentIndexChanged, this, [this] { applyBindingOptions(); });
    }
    if (fold) {
        fold_check_ = new QCheckBox(tr("Fold the error nugget into c0 (kriging becomes exact at data points)"),
                                    options_box_);
        fold_check_->setChecked(cur.fold_error_nugget);
        fl->addRow(tr("Fold error nugget"), fold_check_);
        connect(fold_check_, &QCheckBox::toggled, this, [this] { applyBindingOptions(); });
    }
    if (seed) {
        auto* row = new QHBoxLayout();
        seed_mode_ = new QComboBox(options_box_);
        seed_mode_->addItem(tr("Project seed sequence"));
        seed_mode_->addItem(tr("Fixed"));
        seed_spin_ = new QSpinBox(options_box_);
        seed_spin_->setRange(1, 2147483647);
        seed_spin_->setValue(cur.fixed_seed ? static_cast<int>(*cur.fixed_seed) : 69069);
        seed_mode_->setCurrentIndex(cur.fixed_seed ? 1 : 0);
        seed_spin_->setEnabled(cur.fixed_seed.has_value());
        row->addWidget(seed_mode_);
        row->addWidget(seed_spin_, 1);
        fl->addRow(tr("Seed"), row);
        connect(seed_mode_, &QComboBox::currentIndexChanged, this, [this] { applyBindingOptions(); });
        connect(seed_spin_, &QSpinBox::valueChanged, this, [this] { applyBindingOptions(); });
    }
}

void ToolboxPanel::applyBindingOptions() {
    if (!gslib_binder_ || syncing_options_) return;
    // Fix round B: the options are Project settings (one value for every form and dialog).
    ModellingSettings o = project_.settings();
    if (sill_box_) o.sill_policy = static_cast<SillPolicy>(sill_box_->currentData().toInt());
    if (fold_check_) o.fold_error_nugget = fold_check_->isChecked();
    if (seed_mode_) {
        seed_spin_->setEnabled(seed_mode_->currentIndex() == 1);
        if (seed_mode_->currentIndex() == 1) o.fixed_seed = seed_spin_->value();
        else o.fixed_seed.reset();
    }
    project_.set_settings(o);   // SettingsChanged: every bound form re-binds
    form_->rebind();
    updateRunButton();
}

void ToolboxPanel::syncBindingOptions() {
    if (!options_box_) return;
    syncing_options_ = true;
    const ModellingSettings& cur = project_.settings();
    if (sill_box_) sill_box_->setCurrentIndex(sill_box_->findData(static_cast<int>(cur.sill_policy)));
    if (fold_check_) fold_check_->setChecked(cur.fold_error_nugget);
    if (seed_mode_) {
        seed_mode_->setCurrentIndex(cur.fixed_seed ? 1 : 0);
        if (cur.fixed_seed) seed_spin_->setValue(static_cast<int>(*cur.fixed_seed));
        seed_spin_->setEnabled(cur.fixed_seed.has_value());
    }
    syncing_options_ = false;
}

void ToolboxPanel::updateRunButton() {
    const bool running = runner_.isRunning();
    run_->setEnabled(!running && form_->canRun());
    QStringList why = form_->blockingRefusals();
    if (!form_->bindError().isEmpty()) why.prepend(form_->bindError());
    run_->setToolTip(why.isEmpty() ? QString() : tr("Blocked: %1").arg(why.join(QStringLiteral("; "))));
}

Result<ObjectId> ToolboxPanel::syncParameterSet() {
    const nlohmann::json values = to_json(form_->values());
    std::map<std::string, nlohmann::json> overrides;
    for (const auto& [k, v] : form_->overrides()) overrides[k.toStdString()] = to_json(v);

    if (auto id = form_->parameterSet(); id && project_.get(Ref<ParameterSet>{*id})) {
        ParameterSet ps = *project_.get(Ref<ParameterSet>{*id});
        if (ps.values == values && ps.overrides == overrides) return *id;
        ps.values = values;
        ps.overrides = std::move(overrides);
        auto r = project_.execute(replace_object(project_, *id, ps));
        if (!r) return r.error();
        return *id;
    }
    ParameterSet ps;
    ps.operation = (schema_.backend == QStringLiteral("native") ? "native." : "gslib.") + schema_.program.toStdString();
    ps.values = values;
    ps.overrides = std::move(overrides);
    const ObjectId id = ObjectId::generate();
    const QString name = tr("%1 parameters").arg(schema_.title.isEmpty() ? schema_.program : schema_.title);
    auto r = project_.execute(add_object(project_, id, std::move(ps), name.toStdString()));
    if (!r) return r.error();
    form_->setParameterSet(id);
    return id;
}

bool ToolboxPanel::run() {
    last_error_.clear();
    if (runner_.isRunning()) {
        last_error_ = tr("A run is already in progress");
        return false;
    }
    form_->rebind();   // bind against the current session state
    if (!form_->canRun()) {
        QStringList why = form_->blockingRefusals();
        if (!form_->bindError().isEmpty()) why.prepend(form_->bindError());
        last_error_ = tr("Blocked: %1").arg(why.join(QStringLiteral("; ")));
        return false;
    }
    auto ps = syncParameterSet();
    if (!ps) {
        last_error_ = QString::fromStdString(ps.error().message);
        return false;
    }
    const BoundParameters bound = form_->boundParametersForRun();
    console_->begin(tr("Running %1").arg(schema_.title.isEmpty() ? schema_.program : schema_.title));
    auto started = runner_.start(project_, schema_, bound, *ps);
    if (!started) {
        last_error_ = QString::fromStdString(started.error().message);
        console_->appendLine(last_error_, true);
        console_->finish(RunRecord::State::Failed);
        updateRunButton();
        return false;
    }
    run_id_ = started.value();
    // Remember the run on the parameter set (merges with the edit above).
    if (const auto* cur = project_.get(Ref<ParameterSet>{*ps})) {
        ParameterSet next = *cur;
        next.last_run = *run_id_;
        (void)project_.execute(replace_object(project_, *ps, next));
    }
    results_->clear();
    last_results_.clear();
    updateRunButton();
    emit runStarted(*run_id_);
    return true;
}

void ToolboxPanel::cancel() {
    if (runner_.isRunning()) runner_.cancel();
}

void ToolboxPanel::onFinished(ObjectId run, RunRecord::State state) {
    if (run_id_ && run != *run_id_) return;
    last_results_.clear();
    results_->clear();
    QString summary;
    if (const auto* rec = project_.get(Ref<RunRecord>{run})) {
        for (const ObjectId& out : rec->outputs) {
            const auto info = project_.info(out);
            if (!info) continue;   // removed since (e.g. undone)
            last_results_ << out;
            auto* item = new QListWidgetItem(QStringLiteral("%1  [%2]").arg(QString::fromStdString(info->name),
                                                                           kind_label(info->kind)),
                                             results_);
            item->setData(Qt::UserRole, QString::fromStdString(out.to_string()));
        }
        if (state != RunRecord::State::Succeeded && !rec->log_tail.empty())
            summary = QString::fromStdString(rec->log_tail).section(QLatin1Char('\n'), -1).trimmed();
    }
    if (state == RunRecord::State::Succeeded)
        summary = tr("%n result(s)", nullptr, static_cast<int>(last_results_.size()));
    console_->finish(state, summary);
    updateRunButton();
    emit resultsReady(last_results_);
}

void ToolboxPanel::openResult(ObjectId id) {
    if (isSignalConnected(QMetaMethod::fromSignal(&ToolboxPanel::openRequested))) {
        emit openRequested(id);
        return;
    }
    if (QWidget* view = charts::create_view_for(project_, id, nullptr)) {
        view->setAttribute(Qt::WA_DeleteOnClose);
        view->resize(640, 480);
        view->show();
    }
}

// ---- input GridStack (E-G-10) --------------------------------------------------------------

void ToolboxPanel::buildStackPicker() {
    if (!gslib_binder_) return;
    auto op = gslib_binder_->operation(schema_);
    if (!op || !op->bindings.realizations) return;
    if (!options_box_) {
        options_box_ = new QGroupBox(tr("Binding options"), this);
        new QFormLayout(options_box_);
    }
    auto* fl = qobject_cast<QFormLayout*>(options_box_->layout());
    stack_box_ = new QComboBox(options_box_);
    stack_box_->setObjectName(QStringLiteral("inputStackBox"));
    stack_box_->setToolTip(tr("GridStack written as the program's realizations file (newest first). "
                              "Until you pick one, the newest GridStack is used."));
    fl->insertRow(0, tr("Input GridStack"), stack_box_);
    picked_stack_ = gslib_binder_->realizationsInput(schema_);
    stack_explicit_ = op->bindings.realizations->explicit_only;
    if (stack_explicit_)
        stack_box_->setToolTip(tr("GridStack written as the program's input file instead of the dataset "
                                  "(none until you pick one)."));
    connect(stack_box_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (refreshing_stacks_ || i < 0) return;
        setInputStack(ObjectId::parse(stack_box_->itemData(i).toString().toStdString()));
    });
    refreshStacks();
}

void ToolboxPanel::refreshStacks() {
    if (!stack_box_) return;
    std::vector<ObjectId> stacks = project_.list(ObjectKind::GridStack);
    std::reverse(stacks.begin(), stacks.end());   // newest first
    if (picked_stack_ && std::find(stacks.begin(), stacks.end(), *picked_stack_) == stacks.end()) {
        picked_stack_.reset();   // removed: back to the newest
        if (gslib_binder_) gslib_binder_->setRealizationsInput(schema_, std::nullopt);
    }
    refreshing_stacks_ = true;
    const QString before = stack_box_->currentData().toString();
    stack_box_->clear();
    if (stack_explicit_ && !stacks.empty()) stack_box_->addItem(tr("(none: the dataset or the file named in the form)"));
    for (std::size_t i = 0; i < stacks.size(); ++i) {
        QString text = QString::fromStdString(project_.name_of(stacks[i]));
        if (i == 0 && !stack_explicit_) text += tr(" (newest)");
        stack_box_->addItem(text, QString::fromStdString(stacks[i].to_string()));
    }
    if (stacks.empty()) stack_box_->addItem(tr("(no GridStack in the project)"));
    stack_box_->setEnabled(!stacks.empty());
    const std::optional<ObjectId> cur = inputStack();
    if (cur) stack_box_->setCurrentIndex(stack_box_->findData(QString::fromStdString(cur->to_string())));
    else if (stack_explicit_) stack_box_->setCurrentIndex(0);
    refreshing_stacks_ = false;
    if (form_ && stack_box_->currentData().toString() != before) form_->rebind();
}

std::optional<ObjectId> ToolboxPanel::inputStack() const {
    if (picked_stack_ || stack_explicit_) return picked_stack_;
    const auto stacks = project_.list(ObjectKind::GridStack);
    if (stacks.empty()) return std::nullopt;
    return stacks.back();
}

void ToolboxPanel::setInputStack(std::optional<ObjectId> stack) {
    if (stack && !project_.contains(*stack)) return;
    picked_stack_ = stack;
    if (gslib_binder_) gslib_binder_->setRealizationsInput(schema_, stack);
    if (stack_box_ && !refreshing_stacks_) {
        const std::optional<ObjectId> cur = inputStack();
        refreshing_stacks_ = true;
        if (cur) stack_box_->setCurrentIndex(stack_box_->findData(QString::fromStdString(cur->to_string())));
        else if (stack_explicit_) stack_box_->setCurrentIndex(0);
        refreshing_stacks_ = false;
    }
    form_->rebind();
    updateRunButton();
}

// ---- grid inputs (M5) ------------------------------------------------------------------------

void ToolboxPanel::buildGridInputPickers() {
    if (!gslib_binder_) return;
    auto op = gslib_binder_->operation(schema_);
    if (!op || op->bindings.grid_inputs.empty()) return;
    if (!options_box_) {
        options_box_ = new QGroupBox(tr("Binding options"), this);
        new QFormLayout(options_box_);
    }
    auto* fl = qobject_cast<QFormLayout*>(options_box_->layout());
    int row = stack_box_ ? 1 : 0;
    for (const auto& gi : op->bindings.grid_inputs) {
        GridInputRow r;
        r.object = new QComboBox(options_box_);
        r.object->setObjectName(QStringLiteral("gridInputBox_") + QString::fromStdString(gi.slot));
        r.object->setToolTip(tr("Project Grid, GridStack or Dataset written as %1 (%2), node by node in the "
                                "program's grid order. Its geometry must match the program's grid.")
                                 .arg(QString::fromStdString(gi.file),
                                      gi.when.empty() ? tr("always read")
                                                      : tr("read when %1").arg(QString::fromStdString(gi.when))));
        r.item = new QComboBox(options_box_);
        r.item->setObjectName(QStringLiteral("gridInputItemBox_") + QString::fromStdString(gi.slot));
        r.item->setToolTip(gi.all_bands ? tr("Every band of a grid is written") : tr("Band, realization or column"));
        auto* line = new QHBoxLayout();
        line->addWidget(r.object, 2);
        line->addWidget(r.item, 1);
        const QString label = gi.label.empty() ? tr("Grid input '%1'").arg(QString::fromStdString(gi.slot))
                                               : QString::fromStdString(gi.label);
        fl->insertRow(row++, label, line);
        const std::string slot = gi.slot;
        connect(r.object, &QComboBox::currentIndexChanged, this, [this, slot](int) {
            if (refreshing_grid_inputs_) return;
            refreshGridInputItems(slot);
            applyGridInput(slot);
        });
        connect(r.item, &QComboBox::currentIndexChanged, this, [this, slot](int) {
            if (!refreshing_grid_inputs_) applyGridInput(slot);
        });
        grid_input_rows_[slot] = r;
    }
    refreshGridInputs();
}

QComboBox* ToolboxPanel::gridInputBox(const std::string& slot) const {
    auto it = grid_input_rows_.find(slot);
    return it == grid_input_rows_.end() ? nullptr : it->second.object;
}

QComboBox* ToolboxPanel::gridInputItemBox(const std::string& slot) const {
    auto it = grid_input_rows_.find(slot);
    return it == grid_input_rows_.end() ? nullptr : it->second.item;
}

void ToolboxPanel::refreshGridInputs() {
    std::vector<ObjectId> objects;
    for (ObjectKind k : {ObjectKind::Grid, ObjectKind::GridStack, ObjectKind::Dataset})
        for (const ObjectId& id : project_.list(k)) objects.push_back(id);
    for (auto& [slot, r] : grid_input_rows_) {
        std::optional<gslib::GridInputSource> cur =
            gslib_binder_ ? gslib_binder_->gridInput(schema_, slot) : std::nullopt;
        if (cur && !project_.contains(cur->object)) {   // removed: back to the form's file
            cur.reset();
            gslib_binder_->setGridInput(schema_, slot, std::nullopt);
        }
        refreshing_grid_inputs_ = true;
        r.object->clear();
        r.object->addItem(tr("(file named in the form)"), QString());
        for (const ObjectId& id : objects) {
            const auto info = project_.info(id);
            if (!info) continue;
            r.object->addItem(QStringLiteral("%1  [%2]").arg(QString::fromStdString(info->name), kind_label(info->kind)),
                              QString::fromStdString(id.to_string()));
        }
        r.object->setCurrentIndex(
            cur ? std::max(0, r.object->findData(QString::fromStdString(cur->object.to_string()))) : 0);
        refreshing_grid_inputs_ = false;
        refreshGridInputItems(slot);
    }
}

void ToolboxPanel::refreshGridInputItems(const std::string& slot) {
    auto it = grid_input_rows_.find(slot);
    if (it == grid_input_rows_.end()) return;
    GridInputRow& r = it->second;
    const std::optional<gslib::GridInputSource> cur =
        gslib_binder_ ? gslib_binder_->gridInput(schema_, slot) : std::nullopt;
    const auto id = ObjectId::parse(r.object->currentData().toString().toStdString());
    refreshing_grid_inputs_ = true;
    r.item->clear();
    if (id) {
        if (const Grid* g = project_.get(Ref<Grid>{*id})) {
            for (std::size_t k = 0; k < g->bands.size(); ++k) {
                const QString n = k < g->band_names.size() ? QString::fromStdString(g->band_names[k])
                                                           : tr("band %1").arg(k + 1);
                r.item->addItem(n, n);
            }
        } else if (const GridStack* st = project_.get(Ref<GridStack>{*id})) {
            for (std::int64_t k = 0; k < st->realizations(); ++k)
                r.item->addItem(tr("realization %1").arg(k + 1), static_cast<qlonglong>(k));
        } else if (const Dataset* ds = project_.get(Ref<Dataset>{*id})) {
            for (const auto& c : ds->columns)
                r.item->addItem(QString::fromStdString(c.name), QString::fromStdString(c.name));
        }
    }
    if (cur && id && cur->object == *id) {
        const int k = project_.get(Ref<GridStack>{*id}) ? r.item->findData(static_cast<qlonglong>(cur->realization))
                                                        : r.item->findData(QString::fromStdString(cur->band));
        if (k >= 0) r.item->setCurrentIndex(k);
    }
    r.item->setEnabled(r.item->count() > 0);
    refreshing_grid_inputs_ = false;
}

void ToolboxPanel::applyGridInput(const std::string& slot) {
    auto it = grid_input_rows_.find(slot);
    if (it == grid_input_rows_.end() || !gslib_binder_) return;
    const GridInputRow& r = it->second;
    std::optional<gslib::GridInputSource> src;
    if (const auto id = ObjectId::parse(r.object->currentData().toString().toStdString())) {
        gslib::GridInputSource s;
        s.object = *id;
        if (project_.get(Ref<GridStack>{*id})) s.realization = r.item->currentData().toLongLong();
        else s.band = r.item->currentData().toString().toStdString();
        src = std::move(s);
    }
    gslib_binder_->setGridInput(schema_, slot, std::move(src));
    if (form_) form_->rebind();
    updateRunButton();
}

void ToolboxPanel::setGridInput(const std::string& slot, std::optional<gslib::GridInputSource> src) {
    if (!gslib_binder_ || !grid_input_rows_.contains(slot)) return;
    if (src && !project_.contains(src->object)) return;
    gslib_binder_->setGridInput(schema_, slot, std::move(src));
    refreshGridInputs();
    if (form_) form_->rebind();
    updateRunButton();
}

// ---- Load .par (E-G-10, E-D-3) ------------------------------------------------------------

void ToolboxPanel::chooseParFile() {
    const QString path = QFileDialog::getOpenFileName(this, tr("Load %1 parameter file").arg(schema_.program), QString(),
                                                      tr("GSLIB parameter files (*.par);;All files (*)"));
    if (path.isEmpty()) return;
    if (!loadParFile(path)) console_->appendLine(last_error_, true);
}

bool ToolboxPanel::loadParFile(const QString& path) {
    last_error_.clear();
    Result<gslib::Operation> op = gslib_binder_ ? gslib_binder_->operation(schema_)
                                                : gslib::find_operation(gslib::default_schemas_dir(), schema_.program.toStdString());
    if (!op) {
        last_error_ = QString::fromStdString(op.error().message);
        return false;
    }
    auto par = gslib::read_par_file(*op, std::filesystem::path(path.toStdWString()));
    if (!par) {
        last_error_ = tr("Cannot load %1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(par.error().message));
        return false;
    }
    QSet<QString> keep;
    for (const auto& f : gslib::par_project_inputs(*op)) keep.insert(QString::fromStdString(f));
    QSet<QString> plain;
    for (const auto& f : gslib::par_output_fields(*op)) plain.insert(QString::fromStdString(f));
    const auto summary = form_->importValues(gslib::to_variant_map(par->values), keep, plain);
    console_->appendLine(tr("Loaded %1: %2 field(s) overridden, %3 set")
                             .arg(QFileInfo(path).fileName())
                             .arg(summary.overridden.size())
                             .arg(summary.set.size()),
                         false);
    if (!summary.keptLinked.isEmpty())
        console_->appendLine(tr("  kept linked to the project (the file's values describe its own data file): %1")
                                 .arg(summary.keptLinked.join(QStringLiteral(", "))),
                             false);
    for (const auto& n : par->notes) console_->appendLine(QStringLiteral("  ") + QString::fromStdString(n), false);
    updateRunButton();
    return true;
}

}  // namespace gw::ui
