// gw_doc_screenshots — writes the user-guide screenshots (docs/user/images/)
// offscreen (E-D-1). Builds the main window as the application does, opens a
// project (the packaged sample project cluster-kt3d.gwproj, copied first, or
// cluster.dat imported when no project is given), runs the steps behind each
// page (Studio variogram and map, native kriging, normal scores and a small
// native SGSIM) and saves each page with QWidget::grab() as a palette PNG.
//
// usage: gw_doc_screenshots <output-dir> [<project.gwproj>]
//   QT_QPA_PLATFORM=offscreen is set by the program itself.
// Exit code 0 = every image written and re-read as a non-empty, non-uniform
// PNG; 1 = a step failed (the message names it); 2 = usage.
// docs/dev/testing.md ("User-guide screenshots") has the command that
// refreshes docs/user/images/.
#include "charts/session_chart_view.hpp"
#include "checks/analysis_tools.hpp"
#include "data/data_tools.hpp"
#include "gw/engines/services.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/vario/experimental_tab.hpp"
#include "gw/ui/vario/model_tab.hpp"
#include "gw/ui/vario/variogram_map_tab.hpp"
#include "gw/ui/vario/variogram_studio.hpp"
#include "krige/krige_dialog.hpp"
#include "rerun/rerun_tools.hpp"
#include "sim/simulate_dialog.hpp"
#include "toolbox/toolbox_page.hpp"
#include "toolbox/toolbox_panel.hpp"
#include "view3d/volume_view.hpp"

#include <QApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFont>
#include <QImage>
#include <QImageWriter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextStream>

#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>

using namespace gw;
using namespace gw::ui;

namespace {

constexpr int kWindowWidth = 1100;
constexpr int kWindowHeight = 720;

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void require(bool ok, const QString& what) {
    if (!ok) throw Failure(what.toStdString());
}

void step(const char* what) { std::printf("- %s\n", what); }

void settle() {
    for (int i = 0; i < 5; ++i) QApplication::processEvents();
}

class Shots {
public:
    explicit Shots(QString dir) : dir_(std::move(dir)) {}

    // Saves the widget as a palette PNG (UI screenshots need no more than 256
    // colours; that keeps each image at a few tens of KB).
    void save(QWidget* w, const QString& name) {
        settle();
        const QPixmap pm = w->grab();
        require(!pm.isNull(), QStringLiteral("grab of %1 is empty").arg(name));
        const QImage img = pm.toImage()
                               .convertToFormat(QImage::Format_RGB32)
                               .convertToFormat(QImage::Format_Indexed8, Qt::ThresholdDither | Qt::AvoidDither);
        const QString path = QDir(dir_).filePath(name + QStringLiteral(".png"));
        QImageWriter writer(path, "png");
        writer.setQuality(0);   // PNG: maximum compression
        require(writer.write(img), QStringLiteral("cannot write %1: %2").arg(path, writer.errorString()));
        files_ << path;
        std::printf("  %s (%dx%d)\n", qPrintable(QFileInfo(path).fileName()), img.width(), img.height());
    }

    // Re-reads every PNG: non-empty and not a single colour.
    void verify() const {
        for (const QString& f : files_) {
            QImage img(f);
            require(!img.isNull() && img.width() > 100 && img.height() > 100, QStringLiteral("%1 is empty").arg(f));
            img = img.convertToFormat(QImage::Format_RGB32);
            const QRgb first = img.pixel(0, 0);
            bool varied = false;
            for (int y = 0; y < img.height() && !varied; y += 3)
                for (int x = 0; x < img.width() && !varied; x += 3) varied = img.pixel(x, y) != first;
            require(varied, QStringLiteral("%1 has a single colour").arg(f));
        }
    }
    [[nodiscard]] qsizetype count() const { return files_.size(); }

private:
    QString dir_;
    QStringList files_;
};

bool copyTree(const QString& from, const QString& to) {
    QDir src(from);
    if (!src.exists() || !QDir().mkpath(to)) return false;
    for (const QFileInfo& fi : src.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        const QString target = QDir(to).filePath(fi.fileName());
        if (fi.isDir() ? !copyTree(fi.filePath(), target) : !QFile::copy(fi.filePath(), target)) return false;
    }
    return true;
}

template <class T>
std::optional<ObjectId> firstOf(const Project& p) {
    for (const auto& id : p.list_all())
        if (p.get(Ref<T>{id})) return id;
    return std::nullopt;
}

int run(const QString& outDir, const QString& projectArg) {
    require(QDir().mkpath(outDir), QStringLiteral("cannot create %1").arg(outDir));
    QTemporaryDir work;
    require(work.isValid(), QStringLiteral("no temporary directory"));
    // Settings (recent files, GSLIB folder) stay out of the user's registry.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.filePath(QStringLiteral("settings")));

    step("main window");
    MainWindow w;
    w.setInteractive(false);
    auto* tools = checks::AnalysisTools::install(&w);
    data::DataTools::install(&w);
    rerun::RerunTools::install(&w);
    w.resize(kWindowWidth, kWindowHeight);
    w.show();
    Session* s = w.session();

    step("project");
    // 1. project
    if (!projectArg.isEmpty()) {
        const QString copy = work.filePath(QStringLiteral("cluster-kt3d.gwproj"));
        require(copyTree(projectArg, copy), QStringLiteral("cannot copy %1").arg(projectArg));
        require(w.openProject(copy), QStringLiteral("cannot open %1: %2").arg(projectArg, s->lastError()));
        // The "Opened <temporary path>" line would show the local user's temp folder.
        if (auto* log = w.findChild<QPlainTextEdit*>(QStringLiteral("messageLog"))) log->clear();
    } else {
        require(w.importGeoEas(QStringLiteral(GW_CLUSTER_DAT)).has_value(),
                QStringLiteral("cannot import %1: %2").arg(QStringLiteral(GW_CLUSTER_DAT), s->lastError()));
    }
    const Project& p = s->project();   // after openProject(): the session replaces its project
    const auto ds = firstOf<Dataset>(p);
    require(ds.has_value(), QStringLiteral("the project has no dataset"));
    auto model = firstOf<VariogramModel>(p);
    auto gridDef = firstOf<GridDef>(p);
    if (!gridDef) {
        GridDef g;
        g.nx = g.ny = 50;
        g.xmn = g.ymn = g.zmn = 0.5;
        gridDef = s->addObject(ObjectValue{g}, QStringLiteral("grid 50x50"));
        require(gridDef.has_value(), QStringLiteral("cannot add a grid definition"));
    }

    step("studio");
    // 2. Variogram Studio: experimental variogram, model, map
    VariogramStudio* studio = w.variogramStudio();
    require(studio->setDataset(*ds), QStringLiteral("Studio: dataset"));
    require(studio->setVariable(QStringLiteral("Primary")), QStringLiteral("Studio: variable Primary"));
    ExperimentalTab* et = studio->experimentalTab();
    et->setCurrentObject(std::nullopt);
    et->findChild<QDoubleSpinBox*>(QStringLiteral("lagSpacingSpin"))->setValue(5.0);
    et->findChild<QSpinBox*>(QStringLiteral("numLagsSpin"))->setValue(10);
    et->findChild<QDoubleSpinBox*>(QStringLiteral("toleranceSpin"))->setValue(90.0);
    require(et->compute(), QStringLiteral("Studio variogram: %1").arg(et->statusText()));
    const auto ev = et->currentObject();
    require(ev.has_value(), QStringLiteral("Studio variogram: no object"));
    w.pages()->setCurrentWidget(studio);
    w.projectTree()->selectObject(*ev);
    Shots shots(outDir);
    studio->tabs()->setCurrentWidget(et);
    shots.save(&w, QStringLiteral("main-window"));

    ModelTab* mt = studio->modelTab();
    mt->setFitTarget(ev);
    if (!model) {
        mt->setCurrentModel(std::nullopt);
        require(mt->addStructure(), QStringLiteral("Studio model: %1").arg(mt->statusText()));
        model = mt->currentModel();
        require(model.has_value(), QStringLiteral("Studio model: no object"));
    }
    mt->setCurrentModel(model);
    {   // Scale the model's sills to the variogram's level (the sample model has a total sill of 2).
        const auto* e = p.get(Ref<ExperimentalVariogram>{*ev});
        VariogramModel m = *p.get(Ref<VariogramModel>{*model});
        double sum = 0.0, n = 0.0;
        for (const auto& c : e->curves)
            for (const auto& b : c.lags)
                if (b.pairs > 0) {
                    sum += b.value;
                    n += 1.0;
                }
        const double f = (n > 0 && m.total_sill() > 0) ? sum / n / m.total_sill() : 1.0;
        m.nugget_micro *= f;
        for (auto& st : m.structures) st.sill *= f;
        require(static_cast<bool>(s->execute(replace_object(s->project(), *model, ObjectValue{m}))),
                QStringLiteral("Studio model: cannot rescale: %1").arg(s->lastError()));
        mt->refreshFromProject();
    }
    studio->tabs()->setCurrentWidget(mt);
    shots.save(studio, QStringLiteral("studio-model"));

    VariogramMapTab* map = studio->mapTab();
    require(map->compute(), QStringLiteral("Studio map: %1").arg(map->statusText()));
    studio->tabs()->setCurrentWidget(map);
    shots.save(studio, QStringLiteral("studio-map"));

    step("krige");
    // 3. Krige dialog: native kriging of Primary on the grid, then its chart
    krige::KrigeDialog* kd = tools->openKrigeDialog(*model);
    require(kd != nullptr, QStringLiteral("no Krige dialog"));
    require(kd->setDataset(*ds) && kd->setVariable(QStringLiteral("Primary")) && kd->setModel(*model) &&
                kd->setGrid(*gridDef) && kd->setEngine(krige::KrigeEngine::Native3D),
            QStringLiteral("Krige dialog: inputs"));
    kd->setKrigingType(engines::KrigeParams::Type::Ordinary);
    kd->setSearch(40.0, 40.0, 0.0, 4, 16);
    require(kd->run(), QStringLiteral("Krige: %1").arg(kd->statusText()));
    require(kd->waitForFinished(300000) && kd->lastOutput().has_value(), QStringLiteral("Krige: %1").arg(kd->statusText()));
    kd->show();
    kd->adjustSize();
    shots.save(kd, QStringLiteral("krige-dialog"));
    kd->hide();

    auto* chart = qobject_cast<charts::SessionChartView*>(w.openChartView(*kd->lastOutput()));
    require(chart != nullptr && chart->showObject(*kd->lastOutput(), charts::ChartKind::Histogram),
            QStringLiteral("no histogram of the kriged grid"));
    w.projectTree()->selectObject(*kd->lastOutput());
    shots.save(&w, QStringLiteral("chart-kriged-grid"));
    auto* locmap = qobject_cast<charts::SessionChartView*>(w.openChartView(*ds));
    require(locmap != nullptr && locmap->showObject(*ds, charts::ChartKind::LocationMap),
            QStringLiteral("no location map of the dataset"));
    w.projectTree()->selectObject(*ds);
    shots.save(&w, QStringLiteral("chart-location-map"));

    step("toolbox");
    // 4. GSLIB Toolbox: the kt3d panel (the form needs no executables)
    require(w.toolbox()->openProgram(QStringLiteral("kt3d")) != nullptr, QStringLiteral("Toolbox: no kt3d panel"));
    w.pages()->setCurrentWidget(w.toolbox());
    shots.save(&w, QStringLiteral("gslib-toolbox"));

    step("simulation");
    // 5. native normal scores + SGSIM (10 realizations), Simulate dialog, 3D view
    JobContext ctx;
    auto ns = s->services().create<engines::ITransform>(engines::ids::kNormalScore);
    require(static_cast<bool>(ns), QStringLiteral("no native normal-score service"));
    engines::NscoreParams np;
    np.variable = "Primary";
    const Dataset& data = *p.get(Ref<Dataset>{*ds});
    if (!data.weights.empty()) np.weight_set = data.weights.front().name;
    auto nout = ns->forward(data, np, ctx);
    require(static_cast<bool>(nout), QStringLiteral("normal scores failed"));
    const auto table = s->addObject(ObjectValue{nout->table}, QStringLiteral("nscore Primary"), {s->dependencyOn(*ds)});
    require(table.has_value(), QStringLiteral("cannot add the transform table"));

    sim::SimulateDialog* sd = tools->openSimulateDialog(*model);
    require(sd != nullptr, QStringLiteral("no Simulate dialog"));
    require(sd->setDataset(*ds) && sd->setVariable(QStringLiteral("Primary")) && sd->setTransform(*table) &&
                sd->setGrid(*gridDef) && sd->setEngine(sim::SimEngine::NativeSgsim),
            QStringLiteral("Simulate dialog: inputs"));
    sd->setKrigingType(engines::KrigeParams::Type::Simple);
    sd->setRealizations(10);
    sd->setSearch(0, 0, 0, 0, 16);
    sd->setMaxPreviousNodes(12);
    sd->setSillPolicy(SillPolicy::Rescale);
    require(sd->run(), QStringLiteral("Simulate: %1").arg(sd->statusText()));
    require(sd->waitForFinished(300000) && sd->lastOutput().has_value(), QStringLiteral("Simulate: %1").arg(sd->statusText()));
    sd->show();
    sd->adjustSize();
    shots.save(sd, QStringLiteral("simulate-dialog"));
    sd->hide();

    view3d::VolumeView* view = tools->open3DView(*sd->lastOutput());
    require(view != nullptr, QStringLiteral("no 3D view of the realizations"));
    w.pages()->setCurrentWidget(view);
    w.projectTree()->selectObject(*sd->lastOutput());
    shots.save(&w, QStringLiteral("view3d"));

    shots.verify();
    std::printf("gw_doc_screenshots: OK (%d images in %s)\n", static_cast<int>(shots.count()),
                qPrintable(QDir::toNativeSeparators(outDir)));
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // progress lines survive a crash
    qputenv("QT_QPA_PLATFORM", "offscreen");
#ifdef _WIN32
    // The offscreen platform has no Windows font database: point its
    // FreeType database at the system fonts, else every glyph is a box.
    if (qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR")) {
        const QByteArray windir = qgetenv("WINDIR");
        qputenv("QT_QPA_FONTDIR", (windir.isEmpty() ? QByteArray("C:/Windows") : windir) + "/Fonts");
    }
#endif
    QApplication app(argc, argv);
#ifdef _WIN32
    // The FreeType database has no Windows font linking: name the fallbacks
    // for the Toolbox field markers (emoji) and other symbols.
    QFont::insertSubstitutions(QStringLiteral("Segoe UI"),
                               {QStringLiteral("Segoe UI Emoji"), QStringLiteral("Segoe UI Symbol")});
#endif
    QFont font(QStringLiteral("Segoe UI"));   // a missing family falls back to the default
    font.setPointSize(9);
    QApplication::setFont(font);
    QApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchDocs"));
    QApplication::setApplicationName(QStringLiteral("DocScreenshots"));
    QApplication::setApplicationDisplayName(QStringLiteral("Geostatistics Workbench"));
    const QStringList args = QApplication::arguments();
    if (args.size() < 2 || args.size() > 3) {
        std::fputs("usage: gw_doc_screenshots <output-dir> [<project.gwproj>]\n", stderr);
        return 2;
    }
    try {
        return run(QDir(args.at(1)).absolutePath(), args.size() == 3 ? args.at(2) : QString());
    } catch (const Failure& f) {
        std::fprintf(stderr, "gw_doc_screenshots: FAILED: %s\n", f.what());
        return 1;
    }
}
