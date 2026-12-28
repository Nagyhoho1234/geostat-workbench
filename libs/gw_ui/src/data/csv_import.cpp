#include "data/csv_import.hpp"

#include "gw/ui/shell/qt_types.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>

namespace gw::ui::data {

namespace {
constexpr int kPreviewRows = 20;

QString joinTokens(const std::vector<std::string>& v) {
    QStringList l;
    for (const auto& s : v) l << qstr(s);
    return l.join(QLatin1Char(' '));
}
}  // namespace

std::vector<std::string> CsvImportDialog::splitTokens(const QString& text) {
    std::vector<std::string> out;
    for (const QString& t : text.split(QLatin1Char(' '), Qt::SkipEmptyParts)) out.push_back(stdstr(t));
    return out;
}

CsvImportDialog::CsvImportDialog(const QString& path, QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("csvImportDialog"));
    setWindowTitle(tr("Import CSV — %1").arg(QFileInfo(path).fileName()));
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = f.readAll();
        text_.assign(bytes.constData(), static_cast<std::size_t>(bytes.size()));
    } else {
        error_ = tr("cannot open %1").arg(path);
    }

    auto* layout = new QVBoxLayout(this);
    auto* opts = new QFormLayout;
    delimiter_ = new QComboBox(this);
    delimiter_->setObjectName(QStringLiteral("delimiterCombo"));
    for (auto [label, d] : {std::pair{tr("Auto-detect"), csv::Delimiter::Auto}, {tr("Comma ,"), csv::Delimiter::Comma},
                            {tr("Semicolon ;"), csv::Delimiter::Semicolon}, {tr("Tab"), csv::Delimiter::Tab},
                            {tr("Blanks"), csv::Delimiter::Whitespace}})
        delimiter_->addItem(label, static_cast<int>(d));
    decimal_ = new QComboBox(this);
    decimal_->setObjectName(QStringLiteral("decimalCombo"));
    for (auto [label, d] : {std::pair{tr("Auto-detect"), csv::DecimalPoint::Auto},
                            {tr("Point (1.5)"), csv::DecimalPoint::Dot}, {tr("Comma (1,5)"), csv::DecimalPoint::Comma}})
        decimal_->addItem(label, static_cast<int>(d));
    header_ = new QComboBox(this);
    header_->setObjectName(QStringLiteral("headerCombo"));
    header_->addItem(tr("Auto-detect"), -1);
    header_->addItem(tr("First row holds the column names"), 1);
    header_->addItem(tr("No header row"), 0);
    skip_ = new QSpinBox(this);
    skip_->setObjectName(QStringLiteral("skipSpin"));
    skip_->setRange(0, 1000);
    missing_ = new QLineEdit(joinTokens(csv::ReadOptions{}.missing), this);
    missing_->setObjectName(QStringLiteral("missingEdit"));
    missing_->setToolTip(tr("Missing-value tokens, separated by blanks (an empty field is always missing)"));
    opts->addRow(tr("Delimiter:"), delimiter_);
    opts->addRow(tr("Decimal point:"), decimal_);
    opts->addRow(tr("Header:"), header_);
    opts->addRow(tr("Skip lines:"), skip_);
    opts->addRow(tr("Missing values:"), missing_);
    layout->addLayout(opts);

    summary_ = new QLabel(this);
    summary_->setObjectName(QStringLiteral("summaryLabel"));
    summary_->setWordWrap(true);
    layout->addWidget(summary_);
    preview_ = new QTableWidget(this);
    preview_->setObjectName(QStringLiteral("previewTable"));
    preview_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    preview_->setMinimumHeight(160);
    layout->addWidget(preview_);

    auto* cols = new QFormLayout;
    x_ = new QComboBox(this);
    x_->setObjectName(QStringLiteral("xCombo"));
    y_ = new QComboBox(this);
    y_->setObjectName(QStringLiteral("yCombo"));
    z_ = new QComboBox(this);
    z_->setObjectName(QStringLiteral("zCombo"));
    variables_ = new QListWidget(this);
    variables_->setObjectName(QStringLiteral("variableList"));
    variables_->setMaximumHeight(120);
    name_ = new QLineEdit(QFileInfo(path).completeBaseName(), this);
    name_->setObjectName(QStringLiteral("nameEdit"));
    cols->addRow(tr("Name:"), name_);
    cols->addRow(tr("X column:"), x_);
    cols->addRow(tr("Y column:"), y_);
    cols->addRow(tr("Z column:"), z_);
    cols->addRow(tr("Variables:"), variables_);
    layout->addLayout(cols);

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons_);

    for (QComboBox* c : {delimiter_, decimal_, header_})
        connect(c, &QComboBox::currentIndexChanged, this, &CsvImportDialog::reparse);
    connect(skip_, &QSpinBox::valueChanged, this, &CsvImportDialog::reparse);
    connect(missing_, &QLineEdit::editingFinished, this, &CsvImportDialog::reparse);
    for (QComboBox* c : {x_, y_, z_}) connect(c, &QComboBox::currentIndexChanged, this, &CsvImportDialog::updateOk);
    resize(640, 640);
    reparse();
}

csv::ReadOptions CsvImportDialog::readOptions() const {
    csv::ReadOptions o;
    o.delimiter = static_cast<csv::Delimiter>(delimiter_->currentData().toInt());
    o.decimal = static_cast<csv::DecimalPoint>(decimal_->currentData().toInt());
    const int h = header_->currentData().toInt();
    if (h >= 0) o.header = h == 1;
    o.skip_lines = static_cast<std::size_t>(skip_->value());
    o.missing = splitTokens(missing_->text());
    return o;
}

geoeas::PointSpec CsvImportDialog::pointSpec() const {
    geoeas::PointSpec s;
    auto idx = [](QComboBox* c) -> std::optional<std::size_t> {
        const int v = c->currentData().toInt();
        if (v < 0) return std::nullopt;
        return static_cast<std::size_t>(v);
    };
    s.x = idx(x_);
    s.y = idx(y_);
    s.z = idx(z_);
    for (int i = 0; i < variables_->count(); ++i) {
        const auto* item = variables_->item(i);
        if (item->checkState() != Qt::Checked) continue;
        const auto c = static_cast<std::size_t>(item->data(Qt::UserRole).toInt());
        if (c != s.x && c != s.y && c != s.z) s.variables.push_back(c);
    }
    s.name = stdstr(name_->text().trimmed());
    return s;
}

void CsvImportDialog::reparse() {
    parsed_.reset();
    if (!text_.empty() || error_.isEmpty()) {
        auto p = csv::parse(text_, readOptions());
        if (p) {
            parsed_ = std::move(*p);
            error_.clear();
        } else {
            error_ = qstr(p.error().message);
        }
    }
    preview_->clear();
    preview_->setRowCount(0);
    preview_->setColumnCount(0);
    if (!parsed_) {
        summary_->setText(tr("Cannot read the file: %1").arg(error_));
        fillColumns();
        return;
    }
    const auto& t = parsed_->table;
    QString s = tr("%1 rows, %2 numeric columns; delimiter: %3, decimal: %4, header: %5")
                    .arg(t.rows())
                    .arg(t.names.size())
                    .arg(qstr(csv::delimiter_name(parsed_->delimiter)), qstr(csv::decimal_name(parsed_->decimal)),
                         parsed_->header ? tr("yes") : tr("no"));
    if (parsed_->missing_cells) s += tr("; %1 missing value(s)").arg(parsed_->missing_cells);
    if (!parsed_->text_columns.empty()) {
        QStringList l;
        for (const auto& n : parsed_->text_columns) l << qstr(n);
        s += tr("; text columns left out: %1").arg(l.join(QStringLiteral(", ")));
    }
    summary_->setText(s);
    const int rows = static_cast<int>(std::min<std::size_t>(t.rows(), kPreviewRows));
    preview_->setColumnCount(static_cast<int>(t.names.size()));
    preview_->setRowCount(rows);
    QStringList headers;
    for (const auto& n : t.names) headers << qstr(n);
    preview_->setHorizontalHeaderLabels(headers);
    for (int c = 0; c < static_cast<int>(t.names.size()); ++c)
        for (int r = 0; r < rows; ++r) {
            const double v = t.columns[static_cast<std::size_t>(c)][static_cast<std::size_t>(r)];
            preview_->setItem(r, c, new QTableWidgetItem(std::isnan(v) ? tr("(missing)") : QString::number(v, 'g', 10)));
        }
    fillColumns();
}

void CsvImportDialog::fillColumns() {
    // Keep the chosen names where they still exist.
    const QString oldX = x_->currentText(), oldY = y_->currentText(), oldZ = z_->currentText();
    QStringList oldChecked;
    const bool hadVars = variables_->count() > 0;
    for (int i = 0; i < variables_->count(); ++i)
        if (variables_->item(i)->checkState() == Qt::Checked) oldChecked << variables_->item(i)->text();
    for (QComboBox* c : {x_, y_, z_}) {
        c->blockSignals(true);
        c->clear();
    }
    variables_->clear();
    if (!parsed_) {
        for (QComboBox* c : {x_, y_, z_}) c->blockSignals(false);
        updateOk();
        return;
    }
    const auto& names = parsed_->table.names;
    const auto det = csv::detect_coordinates(names);
    z_->addItem(tr("(none)"), -1);
    for (std::size_t i = 0; i < names.size(); ++i) {
        for (QComboBox* c : {x_, y_, z_}) c->addItem(qstr(names[i]), static_cast<int>(i));
    }
    auto choose = [](QComboBox* c, const QString& old, std::optional<std::size_t> detected, int offset) {
        const int i = old.isEmpty() ? -1 : c->findText(old);
        if (i >= 0) c->setCurrentIndex(i);
        else if (detected) c->setCurrentIndex(static_cast<int>(*detected) + offset);
        else c->setCurrentIndex(0);
    };
    choose(x_, oldX, det.x, 0);
    choose(y_, oldY, det.y ? det.y : std::optional<std::size_t>{names.size() > 1 ? 1u : 0u}, 0);
    choose(z_, oldZ, det.z, 1);
    for (std::size_t i = 0; i < names.size(); ++i) {
        auto* item = new QListWidgetItem(qstr(names[i]), variables_);
        item->setData(Qt::UserRole, static_cast<int>(i));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        const bool coord = static_cast<int>(i) == x_->currentData().toInt() ||
                           static_cast<int>(i) == y_->currentData().toInt() ||
                           static_cast<int>(i) == z_->currentData().toInt();
        const bool on = hadVars ? oldChecked.contains(item->text()) : !coord;
        item->setCheckState(on && !coord ? Qt::Checked : Qt::Unchecked);
    }
    for (QComboBox* c : {x_, y_, z_}) c->blockSignals(false);
    updateOk();
}

void CsvImportDialog::updateOk() {
    bool ok = parsed_.has_value() && x_->count() > 0;
    if (ok) {
        const int x = x_->currentData().toInt(), y = y_->currentData().toInt(), z = z_->currentData().toInt();
        ok = x >= 0 && y >= 0 && x != y && (z < 0 || (z != x && z != y));
    }
    if (auto* b = buttons_->button(QDialogButtonBox::Ok)) b->setEnabled(ok);
}

}  // namespace gw::ui::data
