#pragma once
// =============================================================================
//  toolbox/toolbox_page.hpp — the "GSLIB Toolbox" page of the main window
//  (integration I2)
// =============================================================================
//  Left: every GSLIB program schema (schemas/gslib, by name). Right: the
//  ToolboxPanel of the selected program, created on first use and bound to
//  the session's project through one GslibBinder and one GslibRunner per
//  program (gslib_toolbox_services.hpp), so each panel's console shows only
//  its own runs and different programs may run at the same time. A panel
//  attaches the program's most recent ParameterSet ("gslib.<program>"), so
//  overrides survive save/reopen.
//
//  Before the session replaces its project (New/Open) a running process is
//  cancelled and completed, and every panel is dropped (they hold the old
//  Project&); panels are rebuilt on demand.
// =============================================================================

#include "toolbox/gslib_toolbox_services.hpp"

#include <QStringList>
#include <QVector>
#include <QWidget>

#include <filesystem>
#include <map>
#include <memory>

class QListWidget;
class QStackedWidget;
class QLabel;

namespace gw::ui {

class Session;
class ToolboxPanel;

class ToolboxPage : public QWidget {
    Q_OBJECT
public:
    // schemas_dir "" = gslib::default_schemas_dir(); env.bin_dir "" = the
    // default GSLIB directory (GW_GSLIB_BIN_DIR, else the toolbox setting).
    explicit ToolboxPage(Session* session, QWidget* parent = nullptr, gslib::GslibEnvironment env = {},
                         std::filesystem::path schemas_dir = {});
    ~ToolboxPage() override;

    [[nodiscard]] GslibBinder& binder() noexcept { return *binder_; }
    // The GSLIB environment the page's runners use (bin directory, …).
    [[nodiscard]] const gslib::GslibEnvironment& environment() const noexcept { return env_; }
    // The runner of a program (created with its panel); nullptr before.
    [[nodiscard]] GslibRunner* runner(const QString& program) const;
    // Cancels every running process and completes the runs.
    void abortAll();
    [[nodiscard]] QListWidget* programList() const noexcept { return list_; }

    // Program names ("kt3d", …) in list order.
    [[nodiscard]] QStringList programs() const;
    // Shows the program's panel (created if needed); nullptr for an unknown program.
    ToolboxPanel* openProgram(const QString& program);
    [[nodiscard]] ToolboxPanel* panel(const QString& program) const;
    [[nodiscard]] ToolboxPanel* currentPanel() const;

signals:
    void openRequested(gw::ObjectId id);                     // a result double-clicked
    void resultsReady(const QVector<gw::ObjectId>& outputs);  // a run finished
    void runStarted(gw::ObjectId run);

private:
    void loadSchemas();
    void dropPanels();

    Session* session_;
    std::unique_ptr<GslibBinder> binder_;
    gslib::GslibEnvironment env_;
    std::map<QString, std::unique_ptr<GslibRunner>> runners_;
    QListWidget* list_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QLabel* placeholder_ = nullptr;
    // Review UI L4: GSLIB forms show GSLIB azimuths whatever the Project's angle
    // setting; this note says so for programs with angle fields.
    QLabel* angleNote_ = nullptr;
    std::map<QString, ProgramSchema> schemas_;   // program -> schema
    std::map<QString, ToolboxPanel*> panels_;
};

}  // namespace gw::ui
