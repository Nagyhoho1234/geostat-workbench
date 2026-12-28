#include "gw/ui/shell/geoeas_import.hpp"

#include "gw/ui/shell/qt_types.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>

#include <filesystem>

namespace gw::ui {

namespace {

std::filesystem::path toPath(const QString& s) {
    return std::filesystem::path(QDir::toNativeSeparators(s).toStdWString());
}

int findName(const QStringList& names, const QString& name) {
    for (int i = 0; i < names.size(); ++i)
        if (names[i].compare(name, Qt::CaseInsensitive) == 0) return i;
    return -1;
}

bool matches(const QString& raw, std::initializer_list<const char*> exact, std::initializer_list<const char*> prefix) {
    const QString n = raw.trimmed().toLower();
    for (const char* e : exact)
        if (n == QLatin1String(e)) return true;
    for (const char* p : prefix)
        if (n.startsWith(QLatin1String(p))) return true;
    return false;
}

}  // namespace

DetectedColumns detectCoordinateColumns(const QStringList& names) {
    DetectedColumns d;
    for (int i = 0; i < names.size(); ++i) {
        if (d.x < 0 && matches(names[i], {"x", "xx", "xcoord"}, {"x ", "x-", "x_", "xloc", "x loc", "east"})) d.x = i;
        else if (d.y < 0 && matches(names[i], {"y", "yy", "ycoord"}, {"y ", "y-", "y_", "yloc", "y loc", "north"})) d.y = i;
        else if (d.z < 0 && matches(names[i], {"z", "zz", "zcoord"}, {"z ", "z-", "z_", "zloc", "z loc", "elev", "depth"})) d.z = i;
    }
    if (d.x < 0 && d.y < 0 && names.size() >= 3) {   // GeoEAS convention: x, y first
        d.x = 0;
        d.y = 1;
    }
    return d;
}

Result<Dataset> loadGeoEasDataset(const QString& path, const GeoEasImportOptions& options) {
    geoeas::ReadOptions ro;
    for (double u : options.unest) ro.unest.push_back(u);
    ro.tmin = options.tmin;
    ro.tmax = options.tmax;
    auto table = geoeas::read(toPath(path), ro);
    if (!table) return table.error();

    QStringList names;
    for (const auto& n : table->names) names << qstr(n);
    const DetectedColumns det = detectCoordinateColumns(names);

    auto pick = [&](const QString& wanted, int detected, const char* what) -> Result<std::optional<std::size_t>> {
        if (wanted.isEmpty()) {
            if (detected < 0) return std::optional<std::size_t>{};
            return std::optional<std::size_t>{static_cast<std::size_t>(detected)};
        }
        const int i = findName(names, wanted);
        if (i < 0)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.ui.geoeas.column",
                                 std::string("no column '") + stdstr(wanted) + "' for " + what);
        return std::optional<std::size_t>{static_cast<std::size_t>(i)};
    };
    geoeas::PointSpec spec;
    auto x = pick(options.x, det.x, "X");
    if (!x) return x.error();
    auto y = pick(options.y, det.y, "Y");
    if (!y) return y.error();
    auto z = pick(options.z, options.detectZ ? det.z : -1, "Z");
    if (!z) return z.error();
    if (!*x || !*y)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.ui.geoeas.column", "X and Y columns are required");
    spec.x = *x;
    spec.y = *y;
    spec.z = *z;
    for (const QString& v : options.variables) {
        const int i = findName(names, v);
        if (i < 0)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.ui.geoeas.column",
                                 "no variable column '" + stdstr(v) + "'");
        spec.variables.push_back(static_cast<std::size_t>(i));
    }
    spec.name = stdstr(options.name.isEmpty() ? QFileInfo(path).completeBaseName() : options.name);
    return geoeas::to_dataset(*table, spec);
}

GeoEasImportDialog::GeoEasImportDialog(const QString& path, QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Import GeoEAS — %1").arg(QFileInfo(path).fileName()));
    auto table = geoeas::read(toPath(path));
    auto* layout = new QVBoxLayout(this);
    if (!table) {
        error_ = qstr(table.error().message);
        layout->addWidget(new QLabel(QStringLiteral("Cannot read the file: %1").arg(error_), this));
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);
        return;
    }
    valid_ = true;
    for (const auto& n : table->names) names_ << qstr(n);
    const DetectedColumns det = detectCoordinateColumns(names_);

    auto makeCombo = [&](int current, bool allowNone, const char* objectName) {
        auto* c = new QComboBox(this);
        c->setObjectName(QLatin1String(objectName));
        if (allowNone) c->addItem(QStringLiteral("(none)"), QString());
        for (const QString& n : names_) c->addItem(n, n);
        c->setCurrentIndex(current < 0 ? 0 : current + (allowNone ? 1 : 0));
        return c;
    };
    xCombo_ = makeCombo(det.x, false, "xCombo");
    yCombo_ = makeCombo(det.y, false, "yCombo");
    zCombo_ = makeCombo(det.z, true, "zCombo");
    varList_ = new QListWidget(this);
    varList_->setObjectName(QStringLiteral("variableList"));
    for (int i = 0; i < names_.size(); ++i) {
        auto* item = new QListWidgetItem(names_[i], varList_);
        const bool coord = i == det.x || i == det.y || i == det.z;
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(coord ? Qt::Unchecked : Qt::Checked);
    }
    unestEdit_ = new QLineEdit(QStringLiteral("-999"), this);
    unestEdit_->setToolTip(QStringLiteral("Missing-value codes, separated by spaces (e.g. -999 -99)"));
    nameEdit_ = new QLineEdit(QFileInfo(path).completeBaseName(), this);

    auto* form = new QFormLayout;
    form->addRow(new QLabel(QStringLiteral("Title: %1 (%2 rows)").arg(qstr(table->title)).arg(table->rows()), this));
    form->addRow(QStringLiteral("Name:"), nameEdit_);
    form->addRow(QStringLiteral("X column:"), xCombo_);
    form->addRow(QStringLiteral("Y column:"), yCombo_);
    form->addRow(QStringLiteral("Z column:"), zCombo_);
    form->addRow(QStringLiteral("Variables:"), varList_);
    form->addRow(QStringLiteral("Missing codes:"), unestEdit_);
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

GeoEasImportOptions GeoEasImportDialog::options() const {
    GeoEasImportOptions o;
    if (!valid_) return o;
    o.x = xCombo_->currentData().toString();
    o.y = yCombo_->currentData().toString();
    o.z = zCombo_->currentData().toString();
    o.detectZ = false;
    for (int i = 0; i < varList_->count(); ++i) {
        const auto* item = varList_->item(i);
        if (item->checkState() == Qt::Checked && item->text() != o.x && item->text() != o.y && item->text() != o.z)
            o.variables << item->text();
    }
    for (const QString& tok : unestEdit_->text().split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        bool ok = false;
        const double v = tok.toDouble(&ok);
        if (ok) o.unest << v;
    }
    o.name = nameEdit_->text().trimmed();
    return o;
}

}  // namespace gw::ui
