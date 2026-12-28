// Geostatistics Workbench — GUI entry point.
// Usage: GeostatWorkbench [--self-test] [project.gwproj]
#include "checks/analysis_tools.hpp"
#include "data/data_tools.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "self_test.hpp"
#include "rerun/rerun_tools.hpp"

#include <QApplication>
#include <QCommandLineParser>

#include <optional>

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
    const QCommandLineOption selfTest(
        QStringLiteral("self-test"),
        QStringLiteral("Build the main window, run the installation checks (and open the project, if given), "
                       "print one result line and exit: 0 = OK, 1 = a check failed."));
    parser.addOption(selfTest);
    if (app.arguments().contains(QStringLiteral("--self-test"))) gw::workbench::attach_parent_console();
    parser.process(app);

    std::optional<gw::workbench::Watchdog> watchdog;   // --self-test only; outlives the window
    if (parser.isSet(selfTest)) watchdog.emplace();
    gw::ui::MainWindow window;
    // I3: Analysis menu (Krige…, Simulate…, Postsim…, Check reproduction…, 3D
    // view) and the project-tree context-menu entries (E-WS12-5).
    gw::ui::checks::AnalysisTools::install(&window);
    // Wave 4: Data menu (grid definitions, declustering, normal score,
    // back-transform, indicator model sets) and its project-tree entries.
    gw::ui::data::DataTools::install(&window);
    // Re-run of stale results (tree context menu, Analysis > Re-run all stale).
    gw::ui::rerun::RerunTools::install(&window);
    if (parser.isSet(selfTest)) {
        const QStringList pos = parser.positionalArguments();
        const int rc = gw::workbench::run_self_test(window, pos.isEmpty() ? QString() : pos.constFirst(), *watchdog);
        watchdog->step("destroy main window");
        return rc;
    }
    window.show();
    if (!parser.positionalArguments().isEmpty()) window.openProject(parser.positionalArguments().constFirst());
    return QApplication::exec();
}
