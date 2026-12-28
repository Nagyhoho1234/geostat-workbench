// Geostatistics Workbench — GUI entry point.
// Usage: GeostatWorkbench [project.gwproj]
#include "gw/ui/shell/main_window.hpp"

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
    window.show();
    if (!parser.positionalArguments().isEmpty()) window.openProject(parser.positionalArguments().constFirst());
    return QApplication::exec();
}
