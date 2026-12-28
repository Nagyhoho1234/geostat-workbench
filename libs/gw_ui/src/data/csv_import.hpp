#pragma once
// =============================================================================
//  data/csv_import.hpp — Data > Import CSV… (point data from delimited text)
// =============================================================================
//  The dialog only collects options; parsing and the dataset (X/Y/Z and
//  Variable roles, as the GeoEAS import) are gw/model/csv.hpp. It reads the
//  file once and re-parses on every option change: delimiter (auto, comma,
//  semicolon, tab, blanks), decimal point (auto, '.', ','), header row (auto,
//  yes, no), lines to skip and missing-value tokens; a preview table shows the
//  first rows of the numeric columns; X / Y / (Z) and the variables are picked
//  from them. DataTools::importCsv adds the dataset and makes it active.
// =============================================================================

#include "gw/model/csv.hpp"

#include <QDialog>
#include <QString>
#include <QStringList>

#include <optional>
#include <string>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QSpinBox;
class QTableWidget;
class QDialogButtonBox;

namespace gw::ui::data {

class CsvImportDialog : public QDialog {
    Q_OBJECT
public:
    explicit CsvImportDialog(const QString& path, QWidget* parent = nullptr);

    [[nodiscard]] bool isValid() const noexcept { return parsed_.has_value(); }
    [[nodiscard]] QString errorText() const { return error_; }
    [[nodiscard]] const std::optional<csv::Parsed>& parsed() const noexcept { return parsed_; }
    [[nodiscard]] csv::ReadOptions readOptions() const;
    [[nodiscard]] geoeas::PointSpec pointSpec() const;

    // Missing tokens as typed (blank separated) <-> list.
    [[nodiscard]] static std::vector<std::string> splitTokens(const QString& text);

private:
    void reparse();
    void fillColumns();
    void updateOk();

    std::string text_;
    QString error_;
    std::optional<csv::Parsed> parsed_;

    QComboBox* delimiter_ = nullptr;
    QComboBox* decimal_ = nullptr;
    QComboBox* header_ = nullptr;
    QSpinBox* skip_ = nullptr;
    QLineEdit* missing_ = nullptr;
    QLabel* summary_ = nullptr;
    QTableWidget* preview_ = nullptr;
    QComboBox* x_ = nullptr;
    QComboBox* y_ = nullptr;
    QComboBox* z_ = nullptr;
    QListWidget* variables_ = nullptr;
    QLineEdit* name_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};

}  // namespace gw::ui::data
