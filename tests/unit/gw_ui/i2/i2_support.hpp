#pragma once
// Shared helpers of the I2 GUI tests (links in the GUI, cluster.dat workflow):
// main window on cluster.dat, the GSLIB executables, toolbox runs.
#include "gw/gslib/orchestrator.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/vario/experimental_tab.hpp"
#include "gw/ui/vario/model_tab.hpp"
#include "gw/ui/vario/variogram_studio.hpp"
#include "toolbox/bound_form_widget.hpp"
#include "toolbox/gslib_toolbox_services.hpp"
#include "toolbox/toolbox_page.hpp"
#include "toolbox/toolbox_panel.hpp"

#include "ParameterFormWidget.h"

#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QtTest>

#include <filesystem>
#include <optional>

namespace i2 {

using namespace gw;
using namespace gw::ui;

inline QString clusterPath() { return QStringLiteral(GW_REPO_ROOT "/third_party/gslib/data/cluster.dat"); }

inline QString workDir(const QString& sub) {
    const QString d = QStringLiteral(GW_TEST_WORK_DIR "/i2/") + sub;
    QDir(d).removeRecursively();
    QDir().mkpath(d);
    return d;
}

// Settings in the work tree; GW_GSLIB_BIN_DIR = the build's GSLIB executables.
inline void initTestCase(const char* app) {
    QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
    QCoreApplication::setApplicationName(QString::fromLatin1(app));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, workDir(QStringLiteral("settings_") + app));
    if (qEnvironmentVariableIsEmpty("GW_GSLIB_BIN_DIR") && std::string(GW_GSLIB_BIN_TEST).size() > 0)
        qputenv("GW_GSLIB_BIN_DIR", QByteArray(GW_GSLIB_BIN_TEST));
}

inline bool gslibAvailable(const char* program) {
    gslib::GslibEnvironment env;
    std::error_code ec;
    return std::filesystem::is_regular_file(env.executable(program), ec);
}

template <class T>
T* child(QWidget* parent, const char* name) {
    return parent->findChild<T*>(QLatin1String(name));
}

// cluster.dat imported and active; Studio variable = `variable`.
inline std::optional<ObjectId> importCluster(MainWindow& w, const QString& variable = QStringLiteral("Primary")) {
    auto id = w.importGeoEas(clusterPath());
    if (!id) return std::nullopt;
    if (!w.variogramStudio()->setVariable(variable)) return std::nullopt;
    return id;
}

// Omnidirectional experimental variogram of the Studio's variable (Variogram tab).
inline std::optional<ObjectId> computeVariogram(MainWindow& w, double lag = 5.0, int nlags = 8) {
    ExperimentalTab* tab = w.variogramStudio()->experimentalTab();
    tab->setCurrentObject(std::nullopt);
    child<QDoubleSpinBox>(tab, "lagSpacingSpin")->setValue(lag);
    child<QSpinBox>(tab, "numLagsSpin")->setValue(nlags);
    child<QDoubleSpinBox>(tab, "toleranceSpin")->setValue(90.0);
    if (!tab->compute()) return std::nullopt;
    return tab->currentObject();
}

// One spherical structure, auto-fitted with gs.powell (Model tab); active model.
inline std::optional<ObjectId> fitModel(MainWindow& w, ObjectId ev) {
    ModelTab* tab = w.variogramStudio()->modelTab();
    tab->setCurrentModel(std::nullopt);
    tab->setFitTarget(ev);
    if (!tab->addStructure()) return std::nullopt;
    // Start model: the added structure with a range of three lags (the fit
    // from a unit range can collapse onto a pure nugget on skewed data).
    const auto id = tab->currentModel();
    if (!id) return std::nullopt;
    Session* s = w.session();
    const auto* e = s->project().get(Ref<ExperimentalVariogram>{ev});
    VariogramModel start = *s->project().get(Ref<VariogramModel>{*id});
    double var = 0.0, n = 0.0;
    for (const auto& c : e->curves)
        for (const auto& b : c.lags)
            if (b.pairs > 0) {
                var += b.value;
                n += 1.0;
            }
    var = n > 0 ? var / n : 1.0;
    start.nugget_micro = 0.2 * var;
    start.structures.front().sill = 0.8 * var;
    start.structures.front().length = 3.0 * (e->lag_spacing > 0 ? e->lag_spacing : 5.0);
    if (!s->execute(replace_object(s->project(), *id, ObjectValue{start}))) return std::nullopt;
    tab->refreshFromProject();
    tab->setFitterId(QStringLiteral("gs.powell"));
    if (!tab->runAutoFit()) return std::nullopt;
    return tab->currentModel();
}

// A 50 x 50 grid over cluster.dat (kt3d's example grid), made active.
inline std::optional<ObjectId> addClusterGrid(MainWindow& w) {
    GridDef g;
    g.nx = 50;
    g.ny = 50;
    g.nz = 1;
    g.xmn = 0.5;
    g.ymn = 0.5;
    g.zmn = 0.5;
    g.xsiz = g.ysiz = g.zsiz = 1.0;
    auto id = w.session()->addObject(ObjectValue{g}, QStringLiteral("cluster grid 50x50"));
    if (!id) return std::nullopt;
    if (!w.projectTree()->setActiveObject(*id)) return std::nullopt;
    return id;
}

// Sets unbound form fields (merged into the current form content).
inline void setFormValues(ToolboxPanel* panel, const QVariantMap& values) {
    QVariantMap v = panel->boundForm()->values();
    for (auto it = values.cbegin(); it != values.cend(); ++it) v[it.key()] = it.value();
    panel->boundForm()->form()->setValues(v);
}

// Runs the program through its Toolbox panel and waits for finished().
// Returns the RunRecord id (nullopt when the run could not start).
inline std::optional<ObjectId> runProgram(MainWindow& w, const QString& program, QString* why = nullptr,
                                          const QVariantMap& values = {}) {
    ToolboxPanel* panel = w.toolbox()->openProgram(program);
    if (!panel) {
        if (why) *why = QStringLiteral("no panel for ") + program;
        return std::nullopt;
    }
    if (!values.isEmpty()) setFormValues(panel, values);
    QSignalSpy done(panel, &ToolboxPanel::resultsReady);
    const bool started = panel->run();
    if (!started) {
        if (why) *why = panel->lastError();
        return std::nullopt;
    }
    GslibRunner* runner = w.toolbox()->runner(program);
    const bool fin = runner && runner->waitForFinished(120000);
    if (!fin) {
        if (why) *why = QStringLiteral("run did not finish");
        return std::nullopt;
    }
    QCoreApplication::processEvents();
    if (done.count() != 1) {
        if (why) *why = QStringLiteral("resultsReady not emitted");
        return std::nullopt;
    }
    return panel->currentRun();
}

inline const RunRecord* record(MainWindow& w, ObjectId run) {
    return w.session()->project().get(Ref<RunRecord>{run});
}

inline QString describe(MainWindow& w, ObjectId run) {
    const RunRecord* r = record(w, run);
    if (!r) return QStringLiteral("no record");
    return QStringLiteral("%1 state %2: %3")
        .arg(QString::fromStdString(r->operation), QString::fromStdString(std::string(run_state_name(r->state))),
             QString::fromStdString(r->log_tail));
}

// First output of a run that is a T.
template <class T>
std::optional<ObjectId> outputOf(MainWindow& w, ObjectId run) {
    const RunRecord* r = record(w, run);
    if (!r) return std::nullopt;
    for (const ObjectId& id : r->outputs)
        if (w.session()->project().get(Ref<T>{id})) return id;
    return std::nullopt;
}

}  // namespace i2
