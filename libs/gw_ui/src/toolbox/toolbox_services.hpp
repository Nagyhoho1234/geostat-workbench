#pragma once
// =============================================================================
//  toolbox/toolbox_services.hpp — what the GSLIB Toolbox UI needs from the
//  binder and the run orchestrator (docs/plan.md §2.4)
// =============================================================================
//  WS8 builds gw::gslib::Binder and gw::gslib::RunOrchestrator in gw_gslib.
//  Until they are on main the toolbox codes against these two thin
//  interfaces; at integration an adapter implements them over WS8's classes
//  (tests use fakes). The value types mirror the plan's BoundParameters /
//  FieldBinding one to one, plus `refusals` (conversion refusals that block
//  Run, conventions.md §3.5), so the adapter is a field-by-field copy.
// =============================================================================

#include "core/ProgramSchema.h"
#include "gw/gslib/roles.hpp"
#include "gw/model/ids.hpp"
#include "gw/model/run_record.hpp"
#include "gw/ui/shell/qt_types.hpp"  // Q_DECLARE_METATYPE(gw::ObjectId) (WS9)

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <nlohmann/json.hpp>

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace gw {
class Project;
}

namespace gw::ui {

// One bound field: where its value came from (gw::gslib::FieldBinding).
struct FieldBinding {
    std::string field;                    // schema field (or repeat group / counted list name)
    gslib::Role role = gslib::Role::DataFile;
    ObjectId source;                      // session object the value was taken from
    Revision rev = 0;                     // its revision at bind time
    bool overridden = false;              // the user's value was kept (pinned field)
    std::vector<std::string> notes;       // conversions, e.g. "exp range ×3"
};

// Result of one bind (gw::gslib::BoundParameters + refusals).
struct BoundParameters {
    QVariantMap values;                   // what WinGslib's writeParFile() consumes
    std::vector<FieldBinding> bindings;   // shown as link markers in the form
    std::vector<std::string> warnings;    // e.g. "sills rescaled to 1 for SGSIM on normal scores"
    // Conversion refusals ("gw.convert.*: text"). Each names the fields it
    // blocks; Run stays disabled while a refusal blocks a field that is not
    // overridden by the user.
    struct Refusal {
        std::string message;
        std::vector<std::string> fields;
    };
    std::vector<Refusal> refusals;

    [[nodiscard]] const FieldBinding* binding(std::string_view field) const noexcept;
};

// Fills a schema's bound fields from the project (active selection = the
// BindingContext). Must not modify the project.
class IBinder {
public:
    virtual ~IBinder() = default;
    // user_values: current form content; overrides: fields the user pinned —
    // their values in user_values are kept and reported overridden.
    [[nodiscard]] virtual Result<BoundParameters> bind(const ProgramSchema& schema, const Project& project,
                                                       const QVariantMap& user_values,
                                                       const std::set<std::string>& overrides) = 0;
};

// Starts and observes runs (wraps the RunOrchestrator / ProcessRunner).
// start() stages the run, calls Project::begin_run and returns the RunRecord
// id; output arrives through outputLine(); when the run is over the
// orchestrator has imported the outputs as project objects, called
// Project::finish_run (RunRecord::outputs) and emits finished().
// One run at a time per runner.
class IRunner : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    ~IRunner() override = default;

    [[nodiscard]] virtual Result<ObjectId> start(Project& project, const ProgramSchema& schema,
                                                 const BoundParameters& bound,
                                                 std::optional<ObjectId> parameter_set) = 0;
    virtual void cancel() = 0;
    [[nodiscard]] virtual bool isRunning() const = 0;

signals:
    void outputLine(const QString& line, bool isStderr);
    void finished(gw::ObjectId run, gw::RunRecord::State state);
};

// QVariant (form values: scalars, lists, maps) <-> JSON (ParameterSet).
[[nodiscard]] nlohmann::json to_json(const QVariant&);
[[nodiscard]] QVariant to_qvariant(const nlohmann::json&);
[[nodiscard]] QVariantMap to_qvariant_map(const nlohmann::json& object);

// Value equality as the form sees it: numbers compare with a relative
// tolerance of 1e-6 (the form shows 6 decimals), lists and maps element-wise.
[[nodiscard]] bool same_value(const QVariant& a, const QVariant& b);

// "Model 'Cu sph+exp' rev 7" for a binding source; "" for a null id.
[[nodiscard]] QString describe_source(const Project&, ObjectId, Revision);

}  // namespace gw::ui

Q_DECLARE_METATYPE(gw::RunRecord::State)
