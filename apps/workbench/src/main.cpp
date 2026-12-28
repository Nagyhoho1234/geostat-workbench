// Geostatistics Workbench — GUI entry point.
// Usage: GeostatWorkbench [project.gwproj]
#include "checks/analysis_tools.hpp"
#include "data/data_tools.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "rerun/rerun_tools.hpp"

#include <QApplication>
#include <QCommandLineParser>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("GeostatWorkbench"));
    QApplication::setApplicationName(QStringLiteral("Workbench"));
    QApplication::setApplicationDisplayName(QStringLiteral("Geostatistics Workbench"));
    QApplication::setApplicationVersion(QStringLiteral(GW_APP_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Geostatistics Workbench"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("project"), QStringLiteral("A .gwproj project folder to open."));
    parser.process(app);

    gw::ui::MainWindow window;
    // I3: Analysis menu (Krige…, Simulate…, Postsim…, Check reproduction…, 3D
    // view) and the project-tree context-menu entries (E-WS12-5).
    gw::ui::checks::AnalysisTools::install(&window);
    // Wave 4: Data menu (grid definitions, declustering, normal score,
    // back-transform, indicator model sets) and its project-tree entries.
    gw::ui::data::DataTools::install(&window);
    // Re-run of stale results (tree context menu, Analysis > Re-run all stale).
    gw::ui::rerun::RerunTools::install(&window);
    window.show();
    if (!parser.positionalArguments().isEmpty()) window.openProject(parser.positionalArguments().constFirst());
    return QApplication::exec();
}
