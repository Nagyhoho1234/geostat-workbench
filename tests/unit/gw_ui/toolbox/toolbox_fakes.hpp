#pragma once
// Fakes for the toolbox UI tests: a binder that fills grid / data / variogram
// fields from the active selection (enough of WS8's Binder for kt3d), a runner
// that behaves like the RunOrchestrator (begin_run, output lines, imported
// outputs as project objects, finish_run), and a small kt3d session.

#include "toolbox/toolbox_services.hpp"

#include "core/ProgramSchema.h"
#include "gw/model/project.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <QVariantList>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace gw::test {

using ui::BoundParameters;
using ui::FieldBinding;

class FakeBinder : public ui::IBinder {
public:
    int calls = 0;

    Result<BoundParameters> bind(const ProgramSchema& schema, const Project& project, const QVariantMap& user,
                                 const std::set<std::string>& overrides) override {
        ++calls;
        BoundParameters bp;
        bp.values = user;
        const ActiveSelection& act = project.active();
        auto put = [&](const QString& field, gslib::Role role, ObjectId src, const QVariant& v,
                       std::vector<std::string> notes = {}) {
            if (field.isEmpty()) return;
            FieldBinding b;
            b.field = field.toStdString();
            b.role = role;
            b.source = src;
            b.rev = project.revision_of(src);
            b.notes = std::move(notes);
            b.overridden = overrides.count(b.field) > 0;
            if (!b.overridden) bp.values.insert(field, v);
            bp.bindings.push_back(std::move(b));
        };
        const QJsonObject bind = schema.bindings;

        if (act.grid && bind.contains("grid")) {
            if (const auto* g = project.get(*act.grid)) {
                const QJsonObject gb = bind["grid"].toObject();
                auto triple = [&](const char* axis, gslib::Role role, std::int64_t n, double mn, double siz) {
                    const QJsonArray a = gb[axis].toArray();
                    if (a.size() != 3) return;
                    put(a[0].toString(), role, act.grid->id, static_cast<int>(n));
                    put(a[1].toString(), role, act.grid->id, mn);
                    put(a[2].toString(), role, act.grid->id, siz);
                };
                triple("x", gslib::Role::GridX, g->nx, g->xmn, g->xsiz);
                triple("y", gslib::Role::GridY, g->ny, g->ymn, g->ysiz);
                triple("z", gslib::Role::GridZ, g->nz, g->zmn, g->zsiz);
            }
        }
        if (act.dataset && bind.contains("data")) {
            if (const auto* d = project.get(*act.dataset)) {
                const QJsonObject db = bind["data"].toObject();
                auto col = [&](ColumnRole r) -> int {
                    auto it = d->roles.find(r);
                    return it == d->roles.end() || it->second.empty() ? 0 : static_cast<int>(it->second.front()) + 1;
                };
                put(db["x"].toString(), gslib::Role::DataX, act.dataset->id, col(ColumnRole::X));
                put(db["y"].toString(), gslib::Role::DataY, act.dataset->id, col(ColumnRole::Y));
                put(db["z"].toString(), gslib::Role::DataZ, act.dataset->id, col(ColumnRole::Z));
                const QJsonArray vars = db["variables"].toArray();
                if (!vars.isEmpty()) put(vars[0].toString(), gslib::Role::DataVariable, act.dataset->id, col(ColumnRole::Variable));
            }
        }
        if (act.model && bind.contains("variogram")) {
            if (const auto* m = project.get(*act.model)) {
                const QJsonObject vb = bind["variogram"].toObject();
                const QString nst = vb["nst"].toString(), c0 = vb["nugget"].toString(), st = vb["structures"].toString();
                if (m->nugget_error > 0) {
                    bp.refusals.push_back({"gw.convert.error_nugget: the model has an error nugget, GSLIB has none",
                                           {nst.toStdString(), c0.toStdString(), st.toStdString()}});
                    // Bindings are still reported (markers), values are not written.
                    for (const QString& f : {nst, c0, st}) {
                        FieldBinding b;
                        b.field = f.toStdString();
                        b.role = gslib::Role::VariogramStructures;
                        b.source = act.model->id;
                        b.rev = project.revision_of(act.model->id);
                        b.overridden = overrides.count(b.field) > 0;
                        bp.bindings.push_back(b);
                    }
                    if (overrides.count(nst.toStdString()) && overrides.count(c0.toStdString()) &&
                        overrides.count(st.toStdString()))
                        bp.refusals.clear();
                } else {
                    QVariantList items;
                    std::vector<std::string> notes;
                    for (const Structure& s : m->structures) {
                        int it = 1;
                        double aa = s.length;
                        if (s.type == StructureType::Exponential) { it = 2; aa = 3 * s.length; notes.push_back("exp range ×3"); }
                        if (s.type == StructureType::Gaussian) { it = 3; aa = std::sqrt(3.0) * s.length; notes.push_back("gau range ×√3"); }
                        QVariantMap row;
                        row["it"] = it;
                        row["cc"] = s.sill;
                        row["ang1"] = s.aniso.azimuth;
                        row["ang2"] = s.aniso.dip;
                        row["ang3"] = s.aniso.plunge;
                        row["aa"] = aa;
                        row["aa1"] = aa * s.aniso.anis1;
                        row["aa2"] = aa * s.aniso.anis2;
                        items << row;
                    }
                    put(nst, gslib::Role::VariogramNst, act.model->id, static_cast<int>(m->structures.size()));
                    put(c0, gslib::Role::VariogramNugget, act.model->id, m->nugget_micro);
                    put(st, gslib::Role::VariogramStructures, act.model->id, items, notes);
                }
            }
        }
        if (bp.bindings.empty() && !act.dataset && !act.grid && !act.model)
            bp.warnings.push_back("nothing active: no field is bound");
        return bp;
    }
};

class FakeRunner : public ui::IRunner {
public:
    bool hold = false;            // keep running until complete() / cancel()
    bool fail_start = false;
    int starts = 0;
    BoundParameters last_bound;
    std::optional<ObjectId> last_parameter_set;
    Project* project = nullptr;
    std::optional<ObjectId> run;

    Result<ObjectId> start(Project& p, const ProgramSchema& schema, const BoundParameters& bound,
                           std::optional<ObjectId> parameter_set) override {
        if (fail_start) return make_gw_error(gs::core::ErrorCode::InvalidArgument, "gw.gslib.no_backend", "kt3d not found");
        ++starts;
        project = &p;
        last_bound = bound;
        last_parameter_set = parameter_set;
        RunRecord rec;
        rec.operation = "gslib." + schema.program.toStdString();
        rec.backend = RunRecord::Backend::Gslib;
        rec.parameter_set = parameter_set;
        rec.parameters = ui::to_json(bound.values);
        for (const auto& b : bound.bindings)
            rec.bindings[b.field] = {{"role", std::string(gslib::role_name(b.role))},
                                     {"source", b.source.to_string()},
                                     {"rev", b.rev},
                                     {"overridden", b.overridden}};
        run = p.begin_run(rec);
        running_ = true;
        if (!hold) QTimer::singleShot(0, this, [this] { complete(); });
        return *run;
    }
    void cancel() override {
        if (!running_) return;
        running_ = false;
        emit outputLine("killed", true);
        (void)project->finish_run(*run, RunRecord::State::Cancelled, {}, "cancelled by the user");
        emit finished(*run, RunRecord::State::Cancelled);
    }
    bool isRunning() const override { return running_; }

    // Imports a kt3d-like grid output (estimate + variance) as a project object.
    void complete() {
        if (!running_) return;
        emit outputLine("KT3D Version: 3.000", false);
        emit outputLine("Currently on estimate 1", false);
        emit outputLine("WARNING: no data in search for 3 nodes", true);
        const QVariantMap& v = last_bound.values;
        Grid g;
        g.def.nx = v.value("nx").toInt();
        g.def.ny = v.value("ny").toInt();
        g.def.nz = v.value("nz").toInt();
        g.def.xmn = v.value("xmn").toDouble();
        g.def.ymn = v.value("ymn").toDouble();
        g.def.zmn = v.value("zmn").toDouble();
        g.def.xsiz = v.value("xsiz").toDouble();
        g.def.ysiz = v.value("ysiz").toDouble();
        g.def.zsiz = v.value("zsiz").toDouble();
        g.band_names = {"estimate", "variance"};
        const auto n = static_cast<std::size_t>(g.def.cell_count());
        g.bands.assign(2, std::vector<double>(n));
        for (std::size_t i = 0; i < n; ++i) {
            g.bands[0][i] = static_cast<double>(i);
            g.bands[1][i] = i % 7 == 0 ? std::nan("") : 1.0;
        }
        std::vector<Dependency> deps;
        for (const auto& b : last_bound.bindings)
            if (!b.source.is_null() &&
                std::find_if(deps.begin(), deps.end(), [&](const Dependency& d) { return d.id == b.source; }) == deps.end())
                deps.push_back({b.source, b.rev});
        const ObjectId out = ObjectId::generate();
        auto r = project->execute(add_object(*project, out, std::move(g), "kt3d estimate", deps));
        running_ = false;
        if (!r) {
            (void)project->finish_run(*run, RunRecord::State::Failed, {}, r.error().message);
            emit finished(*run, RunRecord::State::Failed);
            return;
        }
        (void)project->finish_run(*run, RunRecord::State::Succeeded, {out}, "done");
        emit finished(*run, RunRecord::State::Succeeded);
    }

private:
    bool running_ = false;
};

// Session for kt3d: dataset (x, y, cu), grid definition, sph + exp model.
struct Kt3dSession {
    Project project;
    ObjectId data = ObjectId::generate();
    ObjectId grid = ObjectId::generate();
    ObjectId model = ObjectId::generate();

    Kt3dSession() {
        Dataset d;
        d.name = "cluster";
        d.columns = {{"x", {1, 2, 3, 4}}, {"y", {4, 3, 2, 1}}, {"cu", {0.5, 1.5, 2.5, 3.5}}};
        d.roles[ColumnRole::X] = {0};
        d.roles[ColumnRole::Y] = {1};
        d.roles[ColumnRole::Variable] = {2};
        GridDef g;
        g.nx = 20; g.ny = 10; g.nz = 1;
        g.xmn = 0.5; g.ymn = 1.5; g.xsiz = 1.0; g.ysiz = 2.0;
        (void)project.execute(add_object(project, data, d, "cluster"));
        (void)project.execute(add_object(project, grid, g, "g"));
        (void)project.execute(add_object(project, model, make_model(0.1, 2), "Cu sph+exp"));
        ActiveSelection a;
        a.dataset = Ref<Dataset>{data};
        a.grid = Ref<GridDef>{grid};
        a.model = Ref<VariogramModel>{model};
        project.set_active(a);
        project.clear_undo_stack();
    }

    static VariogramModel make_model(double nugget, int nst, double nugget_error = 0.0) {
        VariogramModel m;
        m.nugget_micro = nugget;
        m.nugget_error = nugget_error;
        for (int i = 0; i < nst; ++i) {
            Structure s;
            s.type = i % 2 == 0 ? StructureType::Spherical : StructureType::Exponential;
            s.sill = 0.3 + 0.1 * i;
            s.length = 10.0 * (i + 1);
            s.aniso.azimuth = 30.0;
            s.aniso.anis1 = 0.5;
            m.structures.push_back(s);
        }
        return m;
    }
};

inline std::optional<ProgramSchema> load_schema(const QString& program) {
    return loadProgramSchema(QStringLiteral(GW_SCHEMAS_DIR "/gslib/") + program + QStringLiteral(".json"));
}

}  // namespace gw::test
