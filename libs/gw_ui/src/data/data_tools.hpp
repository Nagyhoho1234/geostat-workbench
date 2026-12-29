#pragma once
// =============================================================================
//  data/data_tools.hpp — wave-4 "Data" menu on the main window
// =============================================================================
//  install(window) adds a "Data" menu (before Analysis / Help) with
//    Import CSV points…      CsvImportDialog (gw/model/csv.hpp) → Dataset
//    Import vector points…   point layer of a Shapefile/GeoPackage/GeoJSON… → Dataset
//    Import grid…            Surfer .grd / GeoTIFF / .asc / .vtk / GeoEAS → Grid
//    New grid definition…    GridDefDialog (from the dataset extent or typed)
//    Decluster…              DeclusDialog  (vw.declus.cell / vw.declus.polygon)
//    Normal score…           NscoreDialog  (vw.nscore)
//    Back-transform…         BackTransformDialog (Grid band with a TransformTable)
//    Indicator models…       IndicatorModelsDialog (IndicatorModelSet for SISIM)
//    Export grid…            a Grid to GeoEAS / Surfer .grd / GeoTIFF / .asc / .vtk
//  and project-tree context-menu entries:
//    Dataset            New grid definition…, Decluster…, Normal score…
//    GridDef            Edit grid definition…
//    Grid               Back-transform…, Export grid…
//    TransformTable     Back-transform…
//    IndicatorModelSet  Edit indicator models…
//    VariogramModel     Indicator models…
//  Like checks::AnalysisTools it uses only MainWindow's public API; the
//  application calls install() once. Installing twice returns the instance.
// =============================================================================

#include "gw/app/vector_import.hpp"
#include "gw/model/csv.hpp"
#include "gw/model/ids.hpp"

#include <QObject>
#include <QString>

#include <optional>

class QAction;
class QMenu;

namespace gw::ui {
class MainWindow;
}

namespace gw::ui::data {

class GridDefDialog;
class DeclusDialog;
class NscoreDialog;
class BackTransformDialog;
class IndicatorModelsDialog;

class DataTools : public QObject {
    Q_OBJECT
public:
    static DataTools* install(MainWindow* window);
    [[nodiscard]] static DataTools* of(MainWindow* window);

    [[nodiscard]] QMenu* menu() const noexcept { return menu_; }

    // Each creates the dialog once, reloads its choices, preselects `id` when given
    // and shows it when the window is interactive.
    GridDefDialog* openGridDefDialog(std::optional<ObjectId> id = std::nullopt);
    DeclusDialog* openDeclusDialog(std::optional<ObjectId> dataset = std::nullopt);
    NscoreDialog* openNscoreDialog(std::optional<ObjectId> dataset = std::nullopt);
    BackTransformDialog* openBackTransformDialog(std::optional<ObjectId> id = std::nullopt);
    IndicatorModelsDialog* openIndicatorModelsDialog(std::optional<ObjectId> id = std::nullopt);
    // Writes a Grid (gw::app::export_grid; format from the extension). False and
    // lastError() on failure. exportGridInteractive asks for the file (and band).
    bool exportGrid(ObjectId grid, const QString& path, const QString& band = {});
    void exportGridInteractive(std::optional<ObjectId> grid = std::nullopt);
    // Reads a delimited text file (gw::csv) into a new Dataset, makes it the
    // active dataset and shows it; nullopt and lastError() on failure.
    // importCsvInteractive asks for the file and shows CsvImportDialog.
    std::optional<ObjectId> importCsv(const QString& path, const csv::ReadOptions& read = {},
                                      const geoeas::PointSpec& spec = {});
    void importCsvInteractive();
    // Point layer of a vector file (gw::app::import_vector_points) into a new
    // active Dataset; nullopt and lastError() on failure. The interactive
    // variant asks for the file and, with several point layers, for the layer.
    std::optional<ObjectId> importVector(const QString& path, const app::VectorImportOptions& options = {});
    void importVectorInteractive();
    // A grid file (gw::app::import_grid) into a new Grid; with addGridDef also
    // its geometry as a GridDef. GeoEAS files need `geoeasDef` (a GridDef id).
    std::optional<ObjectId> importGrid(const QString& path, std::optional<ObjectId> geoeasDef = std::nullopt,
                                       bool addGridDef = false);
    void importGridInteractive();
    // D47: sets the CRS of a Dataset or Grid (gw::app::parse_crs: EPSG:n, WKT, PROJ
    // string; "" or "none" clears it). One undo entry; false and lastError() on
    // failure. The interactive variant asks for the text.
    bool setCrs(ObjectId id, const QString& text);
    void setCrsInteractive(ObjectId id);
    [[nodiscard]] QString lastError() const { return last_error_; }

private:
    explicit DataTools(MainWindow* window);
    void addTreeEntries(QMenu& menu, ObjectId id, ObjectKind kind);
    template <class D>
    void present(D* dialog);

    MainWindow* window_;
    QMenu* menu_ = nullptr;
    GridDefDialog* grid_ = nullptr;
    DeclusDialog* declus_ = nullptr;
    NscoreDialog* nscore_ = nullptr;
    BackTransformDialog* backtr_ = nullptr;
    IndicatorModelsDialog* ims_ = nullptr;
    QString last_error_;
};

}  // namespace gw::ui::data
