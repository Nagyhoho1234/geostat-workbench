#pragma once
// GeoEAS point-file import for the shell (File > Import GeoEAS…).

#include "gw/model/dataset.hpp"
#include "gw/model/geoeas.hpp"

#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

class QComboBox;
class QLineEdit;
class QListWidget;

namespace gw::ui {

struct GeoEasImportOptions {
    QString x, y, z;          // column names; empty: auto-detect (x, y) / none (z)
    bool detectZ = true;      // auto-detect a Z column when z is empty
    QStringList variables;    // empty: every column that is not X/Y/Z
    QList<double> unest;      // exact codes read as missing (e.g. -999)
    double tmin = -1.0e21, tmax = 1.0e21;   // GSLIB trimming limits
    QString name;             // empty: file base name
};

// Guesses coordinate columns from header names (x/east…, y/north…, z/elev/depth…).
struct DetectedColumns {
    int x = -1, y = -1, z = -1;
};
[[nodiscard]] DetectedColumns detectCoordinateColumns(const QStringList& names);

// Reads the file and builds the dataset (X/Y/Z and Variable roles set).
[[nodiscard]] Result<Dataset> loadGeoEasDataset(const QString& path, const GeoEasImportOptions& options);

class GeoEasImportDialog : public QDialog {
    Q_OBJECT

public:
    explicit GeoEasImportDialog(const QString& path, QWidget* parent = nullptr);
    [[nodiscard]] bool isValid() const noexcept { return valid_; }
    [[nodiscard]] QString errorText() const { return error_; }
    [[nodiscard]] GeoEasImportOptions options() const;

private:
    bool valid_ = false;
    QString error_;
    QStringList names_;
    QComboBox* xCombo_ = nullptr;
    QComboBox* yCombo_ = nullptr;
    QComboBox* zCombo_ = nullptr;
    QListWidget* varList_ = nullptr;
    QLineEdit* unestEdit_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
};

}  // namespace gw::ui
