#include "data/data_dialogs.hpp"

#include "gw/app/grid_builder.hpp"
#include "gw/app/native_ops.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace gw::ui::data {

namespace {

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

bool select_text(QComboBox* box, const QString& text) {
    const int i = box->findText(text);
    if (i < 0) return false;
    box->setCurrentIndex(i);
    return true;
}

// Objects of a kind; keeps the current choice, else the active one, else the last.
void fill_objects(QComboBox* box, const Project& p, ObjectKind kind, std::optional<ObjectId> active) {
    const auto keep = current_id(box);
    QSignalBlocker block(box);
    box->clear();
    for (ObjectId id : p.list(kind)) box->addItem(qstr(p.name_of(id)), idString(id));
    if (keep && select_id(box, *keep)) return;
    if (active && select_id(box, *active)) return;
    if (box->count() > 0) box->setCurrentIndex(box->count() - 1);
}

// Variable-role columns first, then the others (not X/Y/Z).
void fill_variables(QComboBox* box, const Dataset* ds, const Project& p, std::optional<ObjectId> ds_id) {
    const QString keep = box->currentText();
    QSignalBlocker block(box);
    box->clear();
    if (!ds) return;
    std::vector<std::size_t> order;
    if (auto it = ds->roles.find(ColumnRole::Variable); it != ds->roles.end()) order = it->second;
    std::vector<std::size_t> coords;
    for (ColumnRole r : {ColumnRole::X, ColumnRole::Y, ColumnRole::Z})
        if (auto it = ds->roles.find(r); it != ds->roles.end()) coords.insert(coords.end(), it->second.begin(), it->second.end());
    for (std::size_t i = 0; i < ds->columns.size(); ++i)
        if (std::find(order.begin(), order.end(), i) == order.end() &&
            std::find(coords.begin(), coords.end(), i) == coords.end())
            order.push_back(i);
    for (std::size_t i : order)
        if (i < ds->columns.size()) box->addItem(qstr(ds->columns[i].name));
    if (!keep.isEmpty() && select_text(box, keep)) return;
    const ActiveSelection& a = p.active();
    if (ds_id && a.dataset && a.dataset->id == *ds_id && !a.variables.empty())
        select_text(box, qstr(a.variables.front()));
}

app::Executor session_exec(Session* s) {
    return [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
        if (s->execute(std::move(c))) return {};
        return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
    };
}

QString number_text(double v) { return QString::number(v, 'g', 17); }

std::optional<double> parse_number(const QLineEdit* e) { return parseUserNumber(e->text()); }

QDoubleSpinBox* make_double(QWidget* parent, const char* name, double lo, double hi, double value, int decimals = 6) {
    auto* s = new QDoubleSpinBox(parent);
    s->setObjectName(QLatin1String(name));
    s->setRange(lo, hi);
    s->setDecimals(decimals);
    s->setValue(value);
    return s;
}

QSpinBox* make_int(QWidget* parent, const char* name, int lo, int hi, int value) {
    auto* s = new QSpinBox(parent);
    s->setObjectName(QLatin1String(name));
    s->setRange(lo, hi);
    s->setValue(value);
    return s;
}

QLabel* make_status(QWidget* parent) {
    auto* l = new QLabel(parent);
    l->setObjectName(QStringLiteral("statusLabel"));
    l->setWordWrap(true);
    return l;
}

QString run_status(const app::NativeRun& r) {
    return r.ok ? QObject::tr("Done: %1").arg(qstr(r.message)) : QObject::tr("Failed: %1").arg(qstr(r.message));
}

}  // namespace

// =============================================================================================
//  GridDefDialog
// =============================================================================================
GridDefDialog::GridDefDialog(Session* session, QWidget* parent) : QDialog(parent), session_(session) {
    setWindowTitle(tr("Grid definition"));
    setObjectName(QStringLiteral("gridDefDialog"));
    auto* layout = new QVBoxLayout(this);

    auto* from = new QGroupBox(tr("From a dataset extent"), this);
    auto* ff = new QFormLayout(from);
    dataset_box_ = new QComboBox(from);
    dataset_box_->setObjectName(QStringLiteral("datasetBox"));
    three_d_check_ = new QCheckBox(tr("3D grid (block model)"), from);
    three_d_check_->setObjectName(QStringLiteral("threeDCheck"));
    mode_box_ = new QComboBox(from);
    mode_box_->setObjectName(QStringLiteral("modeBox"));
    mode_box_->addItem(tr("Cell size"), 0);
    mode_box_->addItem(tr("Node counts"), 1);
    auto* cells = new QHBoxLayout();
    auto* counts = new QHBoxLayout();
    const char* cn[] = {"cellXSpin", "cellYSpin", "cellZSpin"};
    const char* nn[] = {"countXSpin", "countYSpin", "countZSpin"};
    for (int i = 0; i < 3; ++i) {
        cell_spin_[i] = make_double(from, cn[i], 1e-9, 1e12, 1.0);
        count_spin_[i] = make_int(from, nn[i], 1, 100000, i < 2 ? 50 : 10);
        cells->addWidget(cell_spin_[i]);
        counts->addWidget(count_spin_[i]);
    }
    margin_spin_ = make_double(from, "marginSpin", 0.0, 1e12, 0.0);
    auto* compute = new QPushButton(tr("Compute from dataset"), from);
    compute->setObjectName(QStringLiteral("computeButton"));
    ff->addRow(tr("Dataset"), dataset_box_);
    ff->addRow(three_d_check_);
    ff->addRow(tr("Define by"), mode_box_);
    ff->addRow(tr("Cell size (x, y, z)"), cells);
    ff->addRow(tr("Nodes (x, y, z)"), counts);
    ff->addRow(tr("Margin"), margin_spin_);
    ff->addRow(compute);
    layout->addWidget(from);

    auto* geom = new QGroupBox(tr("Geometry (cell centres, GSLIB convention)"), this);
    auto* gl = new QGridLayout(geom);
    gl->addWidget(new QLabel(tr("Nodes"), geom), 0, 1);
    gl->addWidget(new QLabel(tr("First centre"), geom), 0, 2);
    gl->addWidget(new QLabel(tr("Cell size"), geom), 0, 3);
    const char* axes[] = {"X", "Y", "Z"};
    for (int i = 0; i < 3; ++i) {
        gl->addWidget(new QLabel(QLatin1String(axes[i]), geom), i + 1, 0);
        n_spin_[i] = make_int(geom, "", 1, 100000000, i < 2 ? 10 : 1);
        n_spin_[i]->setObjectName(QStringLiteral("n%1Spin").arg(QLatin1String(axes[i])));
        mn_edit_[i] = new QLineEdit(QStringLiteral("0.5"), geom);
        mn_edit_[i]->setObjectName(QStringLiteral("mn%1Edit").arg(QLatin1String(axes[i])));
        mn_edit_[i]->setValidator(new QDoubleValidator(mn_edit_[i]));
        siz_edit_[i] = new QLineEdit(QStringLiteral("1"), geom);
        siz_edit_[i]->setObjectName(QStringLiteral("siz%1Edit").arg(QLatin1String(axes[i])));
        siz_edit_[i]->setValidator(new QDoubleValidator(siz_edit_[i]));
        gl->addWidget(n_spin_[i], i + 1, 1);
        gl->addWidget(mn_edit_[i], i + 1, 2);
        gl->addWidget(siz_edit_[i], i + 1, 3);
    }
    layout->addWidget(geom);

    auto* fo = new QFormLayout();
    name_edit_ = new QLineEdit(this);
    name_edit_->setObjectName(QStringLiteral("nameEdit"));
    active_check_ = new QCheckBox(tr("Make it the active grid"), this);
    active_check_->setObjectName(QStringLiteral("activeCheck"));
    active_check_->setChecked(true);
    fo->addRow(tr("Name"), name_edit_);
    fo->addRow(active_check_);
    layout->addLayout(fo);
    status_ = make_status(this);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    ok_button_ = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    ok_button_->setObjectName(QStringLiteral("createButton"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);

    connect(compute, &QPushButton::clicked, this, [this] { computeFromDataset(); });
    connect(ok_button_, &QPushButton::clicked, this, [this] {
        if (accept_grid()) accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(three_d_check_, &QCheckBox::toggled, this, [this] { updateState(); });
    connect(mode_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    connect(session_, &Session::projectReplaced, this, [this] {
        edited_.reset();
        reloadChoices();
    });
    reloadChoices();
}

void GridDefDialog::reloadChoices() {
    const Project& p = session_->project();
    fill_objects(dataset_box_, p, ObjectKind::Dataset,
                 p.active().dataset ? std::optional(p.active().dataset->id) : std::nullopt);
    updateState();
}

void GridDefDialog::updateState() {
    const bool d3 = three_d_check_->isChecked();
    const bool counts = mode_box_->currentData().toInt() == 1;
    for (int i = 0; i < 3; ++i) {
        cell_spin_[i]->setEnabled(!counts && (i < 2 || d3));
        count_spin_[i]->setEnabled(counts && (i < 2 || d3));
    }
    setWindowTitle(edited_ ? tr("Edit grid definition") : tr("New grid definition"));
    ok_button_->setText(edited_ ? tr("Apply") : tr("Create"));
}

bool GridDefDialog::setDataset(ObjectId id) { return select_id(dataset_box_, id); }
void GridDefDialog::setThreeD(bool on) { three_d_check_->setChecked(on); }
void GridDefDialog::setCellSize(double dx, double dy, double dz) {
    cell_spin_[0]->setValue(dx);
    cell_spin_[1]->setValue(dy);
    cell_spin_[2]->setValue(dz);
}
void GridDefDialog::setCounts(int nx, int ny, int nz) {
    count_spin_[0]->setValue(nx);
    count_spin_[1]->setValue(ny);
    count_spin_[2]->setValue(nz);
}
void GridDefDialog::setByCounts(bool counts) { mode_box_->setCurrentIndex(counts ? 1 : 0); }
void GridDefDialog::setMargin(double m) { margin_spin_->setValue(m); }
void GridDefDialog::setName(const QString& name) { name_edit_->setText(name); }
void GridDefDialog::setMakeActive(bool on) { active_check_->setChecked(on); }
QString GridDefDialog::statusText() const { return status_->text(); }

bool GridDefDialog::computeFromDataset() {
    const auto id = current_id(dataset_box_);
    const Dataset* ds = id ? session_->project().get(Ref<Dataset>{*id}) : nullptr;
    if (!ds) {
        status_->setText(tr("Choose a dataset"));
        return false;
    }
    auto ext = app::dataset_extent(*ds);
    if (!ext) {
        status_->setText(qstr(ext.error().message));
        return false;
    }
    app::GridSpec spec;
    spec.three_d = three_d_check_->isChecked();
    spec.mode = mode_box_->currentData().toInt() == 1 ? app::GridSpec::Mode::Counts : app::GridSpec::Mode::CellSize;
    spec.margin = margin_spin_->value();
    for (int i = 0; i < 3; ++i) {
        spec.cell_size[static_cast<std::size_t>(i)] = cell_spin_[i]->value();
        spec.counts[static_cast<std::size_t>(i)] = count_spin_[i]->value();
    }
    auto g = app::grid_from_extent(*ext, spec);
    if (!g) {
        status_->setText(qstr(g.error().message));
        return false;
    }
    setGridDef(*g);
    if (name_edit_->text().isEmpty() || name_edit_->text().startsWith(QStringLiteral("grid ")))
        name_edit_->setText(QStringLiteral("grid %1x%2x%3").arg(g->nx).arg(g->ny).arg(g->nz));
    status_->setText(tr("Extent x %1 … %2, y %3 … %4%5")
                         .arg(ext->min[0])
                         .arg(ext->max[0])
                         .arg(ext->min[1])
                         .arg(ext->max[1])
                         .arg(ext->has_z ? tr(", z %1 … %2").arg(ext->min[2]).arg(ext->max[2]) : QString()));
    return true;
}

void GridDefDialog::setGridDef(const GridDef& g) {
    const std::int64_t n[3] = {g.nx, g.ny, g.nz};
    const double mn[3] = {g.xmn, g.ymn, g.zmn}, siz[3] = {g.xsiz, g.ysiz, g.zsiz};
    for (int i = 0; i < 3; ++i) {
        n_spin_[i]->setValue(static_cast<int>(n[i]));
        mn_edit_[i]->setText(number_text(mn[i]));
        siz_edit_[i]->setText(number_text(siz[i]));
    }
}

std::optional<GridDef> GridDefDialog::gridDef() const {
    GridDef g;
    std::int64_t* n[3] = {&g.nx, &g.ny, &g.nz};
    double* mn[3] = {&g.xmn, &g.ymn, &g.zmn};
    double* siz[3] = {&g.xsiz, &g.ysiz, &g.zsiz};
    for (int i = 0; i < 3; ++i) {
        *n[i] = n_spin_[i]->value();
        auto a = parse_number(mn_edit_[i]), b = parse_number(siz_edit_[i]);
        if (!a || !b) return std::nullopt;
        *mn[i] = *a;
        *siz[i] = *b;
    }
    return g;
}

bool GridDefDialog::editGrid(std::optional<ObjectId> id) {
    if (!id) {
        edited_.reset();
        updateState();
        return true;
    }
    const GridDef* g = session_->project().get(Ref<GridDef>{*id});
    if (!g) return false;
    edited_ = *id;
    setGridDef(*g);
    name_edit_->setText(qstr(session_->project().name_of(*id)));
    three_d_check_->setChecked(!g->is2d());
    updateState();
    return true;
}

std::optional<ObjectId> GridDefDialog::accept_grid() {
    auto g = gridDef();
    if (!g) {
        status_->setText(tr("Every origin and cell size must be a number"));
        return std::nullopt;
    }
    if (auto v = g->validate(); !v) {
        status_->setText(qstr(v.error().message));
        return std::nullopt;
    }
    Project& p = session_->project();
    QString name = name_edit_->text().trimmed();
    if (name.isEmpty()) name = QStringLiteral("grid %1x%2x%3").arg(g->nx).arg(g->ny).arg(g->nz);
    std::optional<ObjectId> id;
    if (edited_ && p.get(Ref<GridDef>{*edited_})) {
        std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
        cmds.push_back(replace_object(p, *edited_, ObjectValue{*g}));
        if (stdstr(name) != p.name_of(*edited_)) cmds.push_back(rename_object(p, *edited_, stdstr(name)));
        if (!session_->executeMacro(tr("Edit grid definition"), std::move(cmds))) {
            status_->setText(session_->lastError());
            return std::nullopt;
        }
        id = edited_;
    } else {
        // No dependency on the dataset (E-G-2): a grid definition is a target
        // geometry, not a result, and must not turn stale when weights or
        // score columns are added to the data.
        auto prepared = app::prepare_grid_def(p, *g, stdstr(name));
        if (!prepared) {
            status_->setText(qstr(prepared.error().message));
            return std::nullopt;
        }
        id = prepared->outputs.front();
        if (!session_->execute(std::move(prepared->command))) {
            status_->setText(session_->lastError());
            return std::nullopt;
        }
    }
    if (active_check_->isChecked()) {
        ActiveSelection a = p.active();
        a.grid = Ref<GridDef>{*id};
        session_->setActive(a);
    }
    status_->setText(tr("Grid definition '%1': %2 x %3 x %4").arg(name).arg(g->nx).arg(g->ny).arg(g->nz));
    emit gridCreated(*id);
    return id;
}

// =============================================================================================
//  DeclusDialog
// =============================================================================================
DeclusDialog::DeclusDialog(Session* session, QWidget* parent) : QDialog(parent), session_(session) {
    setWindowTitle(tr("Decluster"));
    setObjectName(QStringLiteral("declusDialog"));
    auto* layout = new QVBoxLayout(this);
    auto* f = new QFormLayout();
    dataset_box_ = new QComboBox(this);
    dataset_box_->setObjectName(QStringLiteral("datasetBox"));
    variable_box_ = new QComboBox(this);
    variable_box_->setObjectName(QStringLiteral("variableBox"));
    method_box_ = new QComboBox(this);
    method_box_->setObjectName(QStringLiteral("methodBox"));
    method_box_->addItem(tr("Cell declustering (vw.declus.cell, GSLIB declus)"), qstr(engines::ids::kCellDeclus));
    method_box_->addItem(tr("Polygonal declustering (vw.declus.polygon)"), qstr(engines::ids::kPolygonDeclus));
    ncell_spin_ = make_int(this, "ncellSpin", 1, 10000, 24);
    cmin_spin_ = make_double(this, "cminSpin", 1e-9, 1e12, 1.0);
    cmax_spin_ = make_double(this, "cmaxSpin", 1e-9, 1e12, 25.0);
    noff_spin_ = make_int(this, "noffSpin", 1, 1000, 8);
    objective_box_ = new QComboBox(this);
    objective_box_->setObjectName(QStringLiteral("objectiveBox"));
    objective_box_->addItem(tr("Minimum declustered mean"), true);
    objective_box_->addItem(tr("Maximum declustered mean"), false);
    fixed_spin_ = make_double(this, "fixedCellSpin", 0.0, 1e12, 0.0);
    fixed_spin_->setSpecialValueText(tr("search"));
    anis_spin_[0] = make_double(this, "anisYSpin", 1e-6, 1e6, 1.0);
    anis_spin_[1] = make_double(this, "anisZSpin", 1e-6, 1e6, 1.0);
    name_edit_ = new QLineEdit(QStringLiteral("declus"), this);
    name_edit_->setObjectName(QStringLiteral("weightNameEdit"));
    active_check_ = new QCheckBox(tr("Make the weight set active"), this);
    active_check_->setObjectName(QStringLiteral("activeCheck"));
    active_check_->setChecked(true);
    f->addRow(tr("Dataset"), dataset_box_);
    f->addRow(tr("Variable"), variable_box_);
    f->addRow(tr("Method"), method_box_);
    f->addRow(tr("Cell sizes: count"), ncell_spin_);
    f->addRow(tr("Cell sizes: min"), cmin_spin_);
    f->addRow(tr("Cell sizes: max"), cmax_spin_);
    f->addRow(tr("Origin offsets"), noff_spin_);
    f->addRow(tr("Objective"), objective_box_);
    f->addRow(tr("Fixed cell size (0 = search)"), fixed_spin_);
    f->addRow(tr("Cell anisotropy y/x"), anis_spin_[0]);
    f->addRow(tr("Cell anisotropy z/x"), anis_spin_[1]);
    f->addRow(tr("Weight set name"), name_edit_);
    f->addRow(active_check_);
    layout->addLayout(f);
    status_ = make_status(this);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    auto* run_button = buttons->addButton(tr("Run"), QDialogButtonBox::ActionRole);
    run_button->setObjectName(QStringLiteral("runButton"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(run_button, &QPushButton::clicked, this, [this] { run(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(dataset_box_, &QComboBox::currentIndexChanged, this, [this] { onDatasetChanged(); });
    connect(method_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    connect(session_, &Session::projectReplaced, this, [this] {
        last_run_.reset();
        last_result_.reset();
        reloadChoices();
    });
    reloadChoices();
}

void DeclusDialog::reloadChoices() {
    const Project& p = session_->project();
    fill_objects(dataset_box_, p, ObjectKind::Dataset,
                 p.active().dataset ? std::optional(p.active().dataset->id) : std::nullopt);
    onDatasetChanged();
}

void DeclusDialog::onDatasetChanged() {
    const Project& p = session_->project();
    const auto id = current_id(dataset_box_);
    fill_variables(variable_box_, id ? p.get(Ref<Dataset>{*id}) : nullptr, p, id);
    updateState();
}

void DeclusDialog::updateState() {
    for (int i = 0; i < method_box_->count(); ++i) {
        const bool have = session_->services().info(stdstr(method_box_->itemData(i).toString())).has_value();
        method_box_->setItemData(i, have ? QVariant() : QVariant(0), Qt::UserRole - 1);
    }
    const bool cell = method_box_->currentIndex() == 0;
    for (QWidget* w : std::initializer_list<QWidget*>{ncell_spin_, cmin_spin_, cmax_spin_, noff_spin_, objective_box_,
                                                      fixed_spin_, anis_spin_[0], anis_spin_[1]})
        w->setEnabled(cell);
}

bool DeclusDialog::setDataset(ObjectId id) {
    if (!select_id(dataset_box_, id)) return false;
    onDatasetChanged();
    return true;
}
bool DeclusDialog::setVariable(const QString& column) { return select_text(variable_box_, column); }
bool DeclusDialog::setPolygon(bool polygon) {
    if (polygon && !session_->services().info(engines::ids::kPolygonDeclus)) return false;
    method_box_->setCurrentIndex(polygon ? 1 : 0);
    return true;
}
void DeclusDialog::setCellSearch(int ncell, double cmin, double cmax, int noff, bool minimize) {
    ncell_spin_->setValue(ncell);
    cmin_spin_->setValue(cmin);
    cmax_spin_->setValue(cmax);
    noff_spin_->setValue(noff);
    objective_box_->setCurrentIndex(minimize ? 0 : 1);
}
void DeclusDialog::setFixedCellSize(double size) { fixed_spin_->setValue(size); }
void DeclusDialog::setAnisotropy(double y, double z) {
    anis_spin_[0]->setValue(y);
    anis_spin_[1]->setValue(z);
}
void DeclusDialog::setWeightSetName(const QString& name) { name_edit_->setText(name); }
void DeclusDialog::setMakeActive(bool on) { active_check_->setChecked(on); }
QString DeclusDialog::statusText() const { return status_->text(); }

engines::DeclusParams DeclusDialog::params() const {
    engines::DeclusParams d;
    d.method = method_box_->currentIndex() == 1 ? engines::DeclusParams::Method::Polygon
                                                : engines::DeclusParams::Method::Cell;
    d.variable = stdstr(variable_box_->currentText());
    d.weight_set_name = stdstr(name_edit_->text().trimmed());
    d.ncell = ncell_spin_->value();
    d.cmin = cmin_spin_->value();
    d.cmax = cmax_spin_->value();
    d.noff = noff_spin_->value();
    d.minimize_mean = objective_box_->currentData().toBool();
    d.fixed_cell_size = fixed_spin_->value();
    d.anis_y = anis_spin_[0]->value();
    d.anis_z = anis_spin_[1]->value();
    return d;
}

bool DeclusDialog::run() {
    const auto ds = current_id(dataset_box_);
    if (!ds || variable_box_->currentText().isEmpty()) {
        status_->setText(tr("Choose a dataset and a variable"));
        return false;
    }
    Project& p = session_->project();
    const auto d = params();
    const std::string service = stdstr(method_box_->currentData().toString());
    JobContext ctx;
    auto prepared = app::prepare_declustering(p, session_->services(), service, *ds, d, ctx);
    const auto r = app::commit_native(p, service, std::move(prepared), session_exec(session_),
                                      nlohmann::json{{"variable", d.variable}});
    last_run_ = r.run;
    last_result_.reset();
    for (ObjectId id : r.outputs)
        if (p.get(Ref<DeclusterResult>{id})) last_result_ = id;
    status_->setText(run_status(r));
    if (r.ok && active_check_->isChecked() && last_result_) {
        ActiveSelection a = p.active();
        a.dataset = Ref<Dataset>{*ds};
        a.weight_set = p.get(Ref<DeclusterResult>{*last_result_})->weight_set;
        session_->setActive(a);
    }
    return r.ok;
}

// =============================================================================================
//  NscoreDialog
// =============================================================================================
NscoreDialog::NscoreDialog(Session* session, QWidget* parent) : QDialog(parent), session_(session) {
    setWindowTitle(tr("Normal score transform"));
    setObjectName(QStringLiteral("nscoreDialog"));
    auto* layout = new QVBoxLayout(this);
    auto* f = new QFormLayout();
    dataset_box_ = new QComboBox(this);
    dataset_box_->setObjectName(QStringLiteral("datasetBox"));
    variable_box_ = new QComboBox(this);
    variable_box_->setObjectName(QStringLiteral("variableBox"));
    weight_box_ = new QComboBox(this);
    weight_box_->setObjectName(QStringLiteral("weightBox"));
    column_edit_ = new QLineEdit(this);
    column_edit_->setObjectName(QStringLiteral("columnEdit"));
    column_edit_->setPlaceholderText(tr("<variable>_ns"));
    zmin_edit_ = new QLineEdit(this);
    zmin_edit_->setObjectName(QStringLiteral("zminEdit"));
    zmin_edit_->setPlaceholderText(tr("data minimum"));
    zmax_edit_ = new QLineEdit(this);
    zmax_edit_->setObjectName(QStringLiteral("zmaxEdit"));
    zmax_edit_->setPlaceholderText(tr("data maximum"));
    ltail_box_ = new QComboBox(this);
    ltail_box_->setObjectName(QStringLiteral("ltailBox"));
    ltail_box_->addItem(tr("1 linear"), 1);
    ltail_box_->addItem(tr("2 power"), 2);
    ltpar_spin_ = make_double(this, "ltparSpin", 0.0, 1e6, 1.0);
    utail_box_ = new QComboBox(this);
    utail_box_->setObjectName(QStringLiteral("utailBox"));
    utail_box_->addItem(tr("1 linear"), 1);
    utail_box_->addItem(tr("2 power"), 2);
    utail_box_->addItem(tr("4 hyperbolic"), 4);
    utpar_spin_ = make_double(this, "utparSpin", 0.0, 1e6, 1.0);
    active_check_ = new QCheckBox(tr("Make the transform table active"), this);
    active_check_->setObjectName(QStringLiteral("activeCheck"));
    active_check_->setChecked(true);
    f->addRow(tr("Dataset"), dataset_box_);
    f->addRow(tr("Variable"), variable_box_);
    f->addRow(tr("Declustering weights"), weight_box_);
    f->addRow(tr("Score column"), column_edit_);
    f->addRow(tr("zmin (back-transform)"), zmin_edit_);
    f->addRow(tr("zmax (back-transform)"), zmax_edit_);
    f->addRow(tr("Lower tail"), ltail_box_);
    f->addRow(tr("Lower tail parameter"), ltpar_spin_);
    f->addRow(tr("Upper tail"), utail_box_);
    f->addRow(tr("Upper tail parameter"), utpar_spin_);
    f->addRow(active_check_);
    layout->addLayout(f);
    status_ = make_status(this);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    auto* run_button = buttons->addButton(tr("Run"), QDialogButtonBox::ActionRole);
    run_button->setObjectName(QStringLiteral("runButton"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(run_button, &QPushButton::clicked, this, [this] { run(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(dataset_box_, &QComboBox::currentIndexChanged, this, [this] { onDatasetChanged(); });
    connect(session_, &Session::projectReplaced, this, [this] {
        last_run_.reset();
        last_table_.reset();
        reloadChoices();
    });
    reloadChoices();
}

void NscoreDialog::reloadChoices() {
    const Project& p = session_->project();
    fill_objects(dataset_box_, p, ObjectKind::Dataset,
                 p.active().dataset ? std::optional(p.active().dataset->id) : std::nullopt);
    onDatasetChanged();
}

void NscoreDialog::onDatasetChanged() {
    const Project& p = session_->project();
    const auto id = current_id(dataset_box_);
    const Dataset* ds = id ? p.get(Ref<Dataset>{*id}) : nullptr;
    fill_variables(variable_box_, ds, p, id);
    const QString keep = weight_box_->currentData().toString();
    weight_box_->clear();
    weight_box_->addItem(tr("(equal weights)"), QString());
    if (ds)
        for (const auto& w : ds->weights) weight_box_->addItem(qstr(w.name), qstr(w.name));
    int i = weight_box_->findData(keep);
    if (i < 0 && ds && p.active().weight_set && p.active().dataset && p.active().dataset->id == *id)
        i = weight_box_->findData(qstr(*p.active().weight_set));
    weight_box_->setCurrentIndex(std::max(0, i));
}

bool NscoreDialog::setDataset(ObjectId id) {
    if (!select_id(dataset_box_, id)) return false;
    onDatasetChanged();
    return true;
}
bool NscoreDialog::setVariable(const QString& column) { return select_text(variable_box_, column); }
bool NscoreDialog::setWeightSet(const QString& name) {
    const int i = weight_box_->findData(name);
    if (i < 0) return false;
    weight_box_->setCurrentIndex(i);
    return true;
}
void NscoreDialog::setOutputColumn(const QString& name) { column_edit_->setText(name); }
void NscoreDialog::setTails(int ltail, double ltpar, int utail, double utpar) {
    ltail_box_->setCurrentIndex(std::max(0, ltail_box_->findData(ltail)));
    utail_box_->setCurrentIndex(std::max(0, utail_box_->findData(utail)));
    ltpar_spin_->setValue(ltpar);
    utpar_spin_->setValue(utpar);
}
void NscoreDialog::setLimits(std::optional<double> zmin, std::optional<double> zmax) {
    zmin_edit_->setText(zmin ? number_text(*zmin) : QString());
    zmax_edit_->setText(zmax ? number_text(*zmax) : QString());
}
void NscoreDialog::setMakeActive(bool on) { active_check_->setChecked(on); }
QString NscoreDialog::statusText() const { return status_->text(); }

engines::NscoreParams NscoreDialog::params() const {
    engines::NscoreParams n;
    n.variable = stdstr(variable_box_->currentText());
    if (const QString w = weight_box_->currentData().toString(); !w.isEmpty()) n.weight_set = stdstr(w);
    n.output_column = stdstr(column_edit_->text().trimmed());
    if (!zmin_edit_->text().trimmed().isEmpty()) n.zmin = parse_number(zmin_edit_);
    if (!zmax_edit_->text().trimmed().isEmpty()) n.zmax = parse_number(zmax_edit_);
    n.lower = {ltail_box_->currentData().toInt(), ltpar_spin_->value()};
    n.upper = {utail_box_->currentData().toInt(), utpar_spin_->value()};
    return n;
}

bool NscoreDialog::run() {
    const auto ds = current_id(dataset_box_);
    if (!ds || variable_box_->currentText().isEmpty()) {
        status_->setText(tr("Choose a dataset and a variable"));
        return false;
    }
    // N-77: a limit that does not parse is an error, not "use the data limit".
    for (auto [edit, what] : {std::pair{zmin_edit_, tr("zmin")}, std::pair{zmax_edit_, tr("zmax")}})
        if (!edit->text().trimmed().isEmpty() && !parse_number(edit)) {
            status_->setText(tr("%1 is not a number: %2").arg(what, edit->text().trimmed()));
            return false;
        }
    Project& p = session_->project();
    const auto n = params();
    const std::string service(engines::ids::kNormalScore);
    JobContext ctx;
    auto prepared = app::prepare_normal_score(p, session_->services(), service, *ds, n, ctx);
    const auto r = app::commit_native(p, service, std::move(prepared), session_exec(session_),
                                      nlohmann::json{{"variable", n.variable}});
    last_run_ = r.run;
    last_table_.reset();
    for (ObjectId id : r.outputs)
        if (p.get(Ref<TransformTable>{id})) last_table_ = id;
    status_->setText(run_status(r));
    if (r.ok && active_check_->isChecked() && last_table_) {
        ActiveSelection a = p.active();
        a.transform = Ref<TransformTable>{*last_table_};
        session_->setActive(a);
    }
    return r.ok;
}

// =============================================================================================
//  BackTransformDialog
// =============================================================================================
BackTransformDialog::BackTransformDialog(Session* session, QWidget* parent) : QDialog(parent), session_(session) {
    setWindowTitle(tr("Back-transform"));
    setObjectName(QStringLiteral("backTransformDialog"));
    auto* layout = new QVBoxLayout(this);
    auto* f = new QFormLayout();
    table_box_ = new QComboBox(this);
    table_box_->setObjectName(QStringLiteral("tableBox"));
    grid_box_ = new QComboBox(this);
    grid_box_->setObjectName(QStringLiteral("gridBox"));
    band_box_ = new QComboBox(this);
    band_box_->setObjectName(QStringLiteral("bandBox"));
    f->addRow(tr("Transform table"), table_box_);
    f->addRow(tr("Grid (normal scores)"), grid_box_);
    f->addRow(tr("Band"), band_box_);
    layout->addLayout(f);
    status_ = make_status(this);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    auto* run_button = buttons->addButton(tr("Run"), QDialogButtonBox::ActionRole);
    run_button->setObjectName(QStringLiteral("runButton"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(run_button, &QPushButton::clicked, this, [this] { run(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(grid_box_, &QComboBox::currentIndexChanged, this, [this] { onGridChanged(); });
    connect(session_, &Session::projectReplaced, this, [this] {
        last_run_.reset();
        last_output_.reset();
        reloadChoices();
    });
    reloadChoices();
}

void BackTransformDialog::reloadChoices() {
    const Project& p = session_->project();
    fill_objects(table_box_, p, ObjectKind::TransformTable,
                 p.active().transform ? std::optional(p.active().transform->id) : std::nullopt);
    fill_objects(grid_box_, p, ObjectKind::Grid, std::nullopt);
    onGridChanged();
}

void BackTransformDialog::onGridChanged() {
    const auto id = current_id(grid_box_);
    const Grid* g = id ? session_->project().get(Ref<Grid>{*id}) : nullptr;
    const QString keep = band_box_->currentText();
    band_box_->clear();
    if (g)
        for (const auto& b : g->band_names) band_box_->addItem(qstr(b));
    if (!keep.isEmpty()) select_text(band_box_, keep);
}

bool BackTransformDialog::setTable(ObjectId id) { return select_id(table_box_, id); }
bool BackTransformDialog::setGrid(ObjectId id) {
    if (!select_id(grid_box_, id)) return false;
    onGridChanged();
    return true;
}
bool BackTransformDialog::setBand(const QString& band) { return select_text(band_box_, band); }
QString BackTransformDialog::statusText() const { return status_->text(); }

bool BackTransformDialog::run() {
    const auto t = current_id(table_box_), g = current_id(grid_box_);
    if (!t || !g) {
        status_->setText(tr("Choose a transform table and a grid"));
        return false;
    }
    Project& p = session_->project();
    std::vector<std::string> bands;
    if (!band_box_->currentText().isEmpty()) bands.push_back(stdstr(band_box_->currentText()));
    JobContext ctx;
    const std::string service(engines::ids::kNormalScore);
    auto prepared = app::prepare_back_transform(p, session_->services(), service, *t, *g, bands, ctx);
    const auto r = app::commit_native(p, service + ".back", std::move(prepared), session_exec(session_));
    last_run_ = r.run;
    last_output_ = r.outputs.empty() ? std::nullopt : std::optional(r.outputs.front());
    status_->setText(run_status(r));
    return r.ok;
}

// =============================================================================================
//  IndicatorModelsDialog
// =============================================================================================
IndicatorModelsDialog::IndicatorModelsDialog(Session* session, QWidget* parent) : QDialog(parent), session_(session) {
    setWindowTitle(tr("Indicator model set"));
    setObjectName(QStringLiteral("indicatorModelsDialog"));
    auto* layout = new QVBoxLayout(this);
    auto* f = new QFormLayout();
    dataset_box_ = new QComboBox(this);
    dataset_box_->setObjectName(QStringLiteral("datasetBox"));
    variable_box_ = new QComboBox(this);
    variable_box_->setObjectName(QStringLiteral("variableBox"));
    model_box_ = new QComboBox(this);
    model_box_->setObjectName(QStringLiteral("modelBox"));
    f->addRow(tr("Dataset (cutoffs from quantiles)"), dataset_box_);
    f->addRow(tr("Variable"), variable_box_);
    auto* q = new QHBoxLayout();
    quantile_spin_ = make_int(this, "quantileSpin", 1, 99, 9);
    auto* fill = new QPushButton(tr("Cutoffs at quantiles"), this);
    fill->setObjectName(QStringLiteral("fillQuantilesButton"));
    q->addWidget(quantile_spin_);
    q->addWidget(fill);
    f->addRow(tr("Number of cutoffs"), q);
    auto* m = new QHBoxLayout();
    auto* all = new QPushButton(tr("Use for every cutoff"), this);
    all->setObjectName(QStringLiteral("modelForAllButton"));
    m->addWidget(model_box_, 1);
    m->addWidget(all);
    f->addRow(tr("Variogram model"), m);
    layout->addLayout(f);

    table_ = new QTableWidget(0, 2, this);
    table_->setObjectName(QStringLiteral("cutoffTable"));
    table_->setHorizontalHeaderLabels({tr("Cutoff"), tr("Indicator variogram model")});
    table_->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table_);
    auto* rows = new QHBoxLayout();
    auto* add = new QPushButton(tr("Add cutoff"), this);
    add->setObjectName(QStringLiteral("addRowButton"));
    auto* remove = new QPushButton(tr("Remove cutoff"), this);
    remove->setObjectName(QStringLiteral("removeRowButton"));
    rows->addWidget(add);
    rows->addWidget(remove);
    rows->addStretch(1);
    layout->addLayout(rows);

    auto* fo = new QFormLayout();
    median_check_ = new QCheckBox(tr("Median IK (one model, the first row's, for every cutoff)"), this);
    median_check_->setObjectName(QStringLiteral("medianIkCheck"));
    scale_check_ = new QCheckBox(tr("Rescale each model's sill to F(1 - F) of the data at its cutoff"), this);
    scale_check_->setObjectName(QStringLiteral("scaleSillsCheck"));
    name_edit_ = new QLineEdit(QStringLiteral("indicator models"), this);
    name_edit_->setObjectName(QStringLiteral("nameEdit"));
    active_check_ = new QCheckBox(tr("Make the set active"), this);
    active_check_->setObjectName(QStringLiteral("activeCheck"));
    active_check_->setChecked(true);
    fo->addRow(median_check_);
    fo->addRow(scale_check_);
    fo->addRow(tr("Name"), name_edit_);
    fo->addRow(active_check_);
    layout->addLayout(fo);
    status_ = make_status(this);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    auto* ok = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    ok->setObjectName(QStringLiteral("createButton"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);

    connect(fill, &QPushButton::clicked, this, [this] { fillQuantiles(quantile_spin_->value()); });
    connect(all, &QPushButton::clicked, this, [this] {
        if (auto id = current_id(model_box_)) setModelForAll(*id);
    });
    connect(add, &QPushButton::clicked, this, [this] {
        double last = 0.0;
        if (table_->rowCount() > 0)
            if (auto* it = table_->item(table_->rowCount() - 1, 0)) last = parseUserNumber(it->text()).value_or(-1.0) + 1.0;
        addRow(last, current_id(model_box_));
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const int r = table_->currentRow() >= 0 ? table_->currentRow() : table_->rowCount() - 1;
        if (r >= 0) table_->removeRow(r);
    });
    connect(ok, &QPushButton::clicked, this, [this] {
        if (accept_set()) accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(dataset_box_, &QComboBox::currentIndexChanged, this, [this] { onDatasetChanged(); });
    connect(session_, &Session::projectReplaced, this, [this] {
        edited_.reset();
        table_->setRowCount(0);
        reloadChoices();
    });
    reloadChoices();
}

void IndicatorModelsDialog::reloadChoices() {
    const Project& p = session_->project();
    fill_objects(dataset_box_, p, ObjectKind::Dataset,
                 p.active().dataset ? std::optional(p.active().dataset->id) : std::nullopt);
    fill_objects(model_box_, p, ObjectKind::VariogramModel,
                 p.active().model ? std::optional(p.active().model->id) : std::nullopt);
    for (int r = 0; r < table_->rowCount(); ++r)
        if (auto* box = qobject_cast<QComboBox*>(table_->cellWidget(r, 1))) fillModelCombo(box);
    onDatasetChanged();
}

void IndicatorModelsDialog::onDatasetChanged() {
    const Project& p = session_->project();
    const auto id = current_id(dataset_box_);
    fill_variables(variable_box_, id ? p.get(Ref<Dataset>{*id}) : nullptr, p, id);
}

void IndicatorModelsDialog::fillModelCombo(QComboBox* box) const {
    const Project& p = session_->project();
    const auto keep = current_id(box);
    QSignalBlocker block(box);
    box->clear();
    for (ObjectId id : p.list(ObjectKind::VariogramModel)) box->addItem(qstr(p.name_of(id)), idString(id));
    if (keep) select_id(box, *keep);
}

void IndicatorModelsDialog::addRow(double cutoff, std::optional<ObjectId> model) {
    const int r = table_->rowCount();
    table_->insertRow(r);
    table_->setItem(r, 0, new QTableWidgetItem(number_text(cutoff)));
    auto* box = new QComboBox(table_);
    box->setObjectName(QStringLiteral("rowModelBox%1").arg(r));
    fillModelCombo(box);
    if (model) select_id(box, *model);
    table_->setCellWidget(r, 1, box);
}

bool IndicatorModelsDialog::setDataset(ObjectId id) {
    if (!select_id(dataset_box_, id)) return false;
    onDatasetChanged();
    return true;
}
bool IndicatorModelsDialog::setVariable(const QString& column) { return select_text(variable_box_, column); }

void IndicatorModelsDialog::setCutoffs(const std::vector<double>& cutoffs) {
    std::vector<std::optional<ObjectId>> models;
    for (int r = 0; r < table_->rowCount(); ++r)
        models.push_back(current_id(qobject_cast<QComboBox*>(table_->cellWidget(r, 1))));
    table_->setRowCount(0);
    for (std::size_t i = 0; i < cutoffs.size(); ++i)
        addRow(cutoffs[i], i < models.size() && models[i] ? models[i] : current_id(model_box_));
}

std::vector<double> IndicatorModelsDialog::dataValues() const {
    const auto id = current_id(dataset_box_);
    const Dataset* ds = id ? session_->project().get(Ref<Dataset>{*id}) : nullptr;
    const Column* c = ds ? ds->column(stdstr(variable_box_->currentText())) : nullptr;
    std::vector<double> v;
    if (c)
        for (double x : c->values)
            if (std::isfinite(x)) v.push_back(x);
    std::sort(v.begin(), v.end());
    return v;
}

bool IndicatorModelsDialog::fillQuantiles(int n) {
    const auto v = dataValues();
    if (v.empty() || n < 1) {
        status_->setText(tr("Choose a dataset and a variable with values"));
        return false;
    }
    std::vector<double> cut;
    for (int k = 1; k <= n; ++k) {
        const double q = static_cast<double>(k) / static_cast<double>(n + 1);
        const double pos = q * static_cast<double>(v.size() - 1);
        const auto lo = static_cast<std::size_t>(std::floor(pos));
        const std::size_t hi = std::min(lo + 1, v.size() - 1);
        const double c = v[lo] + (pos - static_cast<double>(lo)) * (v[hi] - v[lo]);
        if (cut.empty() || c > cut.back()) cut.push_back(c);
    }
    setCutoffs(cut);
    status_->setText(tr("%1 cutoffs at the data quantiles").arg(cut.size()));
    return true;
}

bool IndicatorModelsDialog::setModelForAll(ObjectId model) {
    if (!select_id(model_box_, model)) return false;
    for (int r = 0; r < table_->rowCount(); ++r)
        if (auto* box = qobject_cast<QComboBox*>(table_->cellWidget(r, 1))) select_id(box, model);
    return true;
}

bool IndicatorModelsDialog::setRowModel(int row, ObjectId model) {
    auto* box = row >= 0 && row < table_->rowCount() ? qobject_cast<QComboBox*>(table_->cellWidget(row, 1)) : nullptr;
    return box && select_id(box, model);
}

void IndicatorModelsDialog::setMedianIk(bool on) { median_check_->setChecked(on); }
void IndicatorModelsDialog::setScaleSills(bool on) { scale_check_->setChecked(on); }
void IndicatorModelsDialog::setName(const QString& name) { name_edit_->setText(name); }
void IndicatorModelsDialog::setMakeActive(bool on) { active_check_->setChecked(on); }
int IndicatorModelsDialog::rowCount() const { return table_->rowCount(); }
QString IndicatorModelsDialog::statusText() const { return status_->text(); }

Result<IndicatorModelSet> IndicatorModelsDialog::buildSet() const {
    auto bad = [](QString text) { return make_gw_error(ErrorCode::InvalidArgument, "gw.ui.bad_indicator_set", stdstr(text)); };
    const Project& p = session_->project();
    IndicatorModelSet set;
    std::vector<bool> stored;   // per model: kept from the edited set (already rescaled)
    set.median_ik = median_check_->isChecked();
    if (table_->rowCount() == 0) return bad(tr("Add at least one cutoff"));
    for (int r = 0; r < table_->rowCount(); ++r) {
        const auto parsed = table_->item(r, 0) ? parseUserNumber(table_->item(r, 0)->text()) : std::nullopt;   // N-77
        if (!parsed) return bad(tr("Cutoff %1 is not a number").arg(r + 1));
        const double c = *parsed;
        if (!set.cutoffs.empty() && c <= set.cutoffs.back()) return bad(tr("Cutoffs must increase"));
        set.cutoffs.push_back(c);
        if (set.median_ik && r > 0) continue;
        const auto* box = qobject_cast<QComboBox*>(table_->cellWidget(r, 1));
        // Review UI M7: a row left on "(stored model k)" keeps the stored model as it is.
        if (const QString row_data = box ? box->currentData().toString() : QString(); row_data.startsWith(QLatin1String("stored:"))) {
            const auto k = static_cast<std::size_t>(row_data.mid(7).toInt());
            if (k >= stored_models_.size()) return bad(tr("Choose a variogram model for cutoff %1").arg(r + 1));
            set.models.push_back(stored_models_[k]);
            stored.push_back(true);
            continue;
        }
        const auto mid = current_id(box);
        const VariogramModel* m = mid ? p.get(Ref<VariogramModel>{*mid}) : nullptr;
        if (!m) return bad(tr("Choose a variogram model for cutoff %1").arg(r + 1));
        set.models.push_back(*m);
        stored.push_back(false);
    }
    if (scale_check_->isChecked()) {
        const auto v = dataValues();
        if (v.empty()) return bad(tr("Rescaling the sills needs a dataset and a variable"));
        for (std::size_t i = 0; i < set.models.size(); ++i) {
            if (i < stored.size() && stored[i]) continue;
            // Median IK: the model at the median cutoff.
            const double cut = set.median_ik ? set.cutoffs[set.cutoffs.size() / 2] : set.cutoffs[i];
            const double F = static_cast<double>(std::upper_bound(v.begin(), v.end(), cut) - v.begin()) /
                             static_cast<double>(v.size());
            VariogramModel& m = set.models[i];
            const double total = m.total_sill();
            if (!m.bounded() || !(total > 0)) return bad(tr("Model %1 has no finite sill to rescale").arg(i + 1));
            const double f = std::max(F * (1.0 - F), 1e-12) / total;
            m.nugget_error *= f;
            m.nugget_micro *= f;
            for (auto& s : m.structures) s.sill *= f;
        }
    }
    for (std::size_t i = 0; i < set.models.size(); ++i)
        if (auto ok = set.models[i].validate(); !ok) return bad(tr("Model %1: %2").arg(i + 1).arg(qstr(ok.error().message)));
    return set;
}

bool IndicatorModelsDialog::editSet(std::optional<ObjectId> id) {
    if (!id) {
        edited_.reset();
        stored_models_.clear();
        return true;
    }
    const IndicatorModelSet* s = session_->project().get(Ref<IndicatorModelSet>{*id});
    if (!s) return false;
    edited_ = *id;
    // Review UI M7: the stored models are values, not references. Each row
    // starts on "(stored model k)", which keeps the stored model unchanged;
    // picking a project model replaces it. Cutoffs and the median flag are restored.
    stored_models_ = s->models;
    table_->setRowCount(0);
    for (std::size_t i = 0; i < s->cutoffs.size(); ++i) {
        addRow(s->cutoffs[i], current_id(model_box_));
        const std::size_t k = s->median_ik ? 0 : i;
        if (k < stored_models_.size())
            if (auto* box = qobject_cast<QComboBox*>(table_->cellWidget(static_cast<int>(i), 1))) {
                box->insertItem(0, tr("(stored model %1)").arg(k + 1), QStringLiteral("stored:%1").arg(k));
                box->setCurrentIndex(0);
            }
    }
    median_check_->setChecked(s->median_ik);
    name_edit_->setText(qstr(session_->project().name_of(*id)));
    return true;
}

std::optional<ObjectId> IndicatorModelsDialog::accept_set() {
    auto set = buildSet();
    if (!set) {
        status_->setText(qstr(set.error().message));
        return std::nullopt;
    }
    Project& p = session_->project();
    const QString name = name_edit_->text().trimmed().isEmpty() ? QStringLiteral("indicator models") : name_edit_->text().trimmed();
    std::vector<Dependency> deps;
    bool kept_stored = false;
    for (int r = 0; r < table_->rowCount(); ++r) {
        const auto* box = qobject_cast<QComboBox*>(table_->cellWidget(r, 1));
        if (box && box->currentData().toString().startsWith(QLatin1String("stored:"))) kept_stored = true;
        if (auto mid = current_id(box)) {
            const Dependency d = session_->dependencyOn(*mid);
            if (std::find(deps.begin(), deps.end(), d) == deps.end()) deps.push_back(d);
        }
    }
    if (kept_stored && edited_)   // stored rows keep what they were built from
        for (const Dependency& d : p.dependencies_of(*edited_))
            if (std::find_if(deps.begin(), deps.end(), [&](const Dependency& x) { return x.id == d.id; }) == deps.end())
                deps.push_back(d);
    std::optional<ObjectId> id;
    if (edited_ && p.get(Ref<IndicatorModelSet>{*edited_})) {
        std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
        cmds.push_back(replace_object(p, *edited_, ObjectValue{*set}, deps));
        if (stdstr(name) != p.name_of(*edited_)) cmds.push_back(rename_object(p, *edited_, stdstr(name)));
        if (!session_->executeMacro(tr("Edit indicator models"), std::move(cmds))) {
            status_->setText(session_->lastError());
            return std::nullopt;
        }
        id = edited_;
    } else {
        id = session_->addObject(ObjectValue{*set}, name, deps);
        if (!id) {
            status_->setText(session_->lastError());
            return std::nullopt;
        }
    }
    if (active_check_->isChecked()) {
        ActiveSelection a = p.active();
        a.indicator_models = Ref<IndicatorModelSet>{*id};
        session_->setActive(a);
    }
    status_->setText(tr("Indicator model set '%1': %2 cutoffs%3")
                         .arg(name)
                         .arg(set->cutoffs.size())
                         .arg(set->median_ik ? tr(", median IK") : QString()));
    return id;
}

}  // namespace gw::ui::data
