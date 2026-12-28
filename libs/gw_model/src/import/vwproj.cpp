// import/vwproj.cpp — one-way import of a VarioWin .vwproj session
// (docs/gwproj-v1.md §8).
//
// Adapted from VarioWin Reborn src/gui/Project.cpp (variowin-heritage 8931e6b,
// MIT; snapshot in libs/imported/vw_gui/src/Project.cpp): the reading side of
// Project::loadFromFile(), with Qt JSON replaced by nlohmann_json and the
// replay of computations replaced by session objects. See PROVENANCE.json.
//
// What a .vwproj holds and where it goes:
//   dataset   {sourcePath, loader "geoeas", geoEasColumns{x,y,value,z}}
//             → Dataset (every file column; X/Y/Z/Variable roles). The data
//               file is looked up as written, then next to the .vwproj.
//             loader "vector" (GDAL) cannot be read by gw_model: skipped and
//               noted in the session parameter set.
//   model     {nugget, structures[{type, sill, rangeMajor, rangeMinor,
//             angleDeg, rangeVert, ang2, ang3}]} → VariogramModel through
//               convention::from_variowin(VarioWinModel), the rule set vw.lm
//               uses too (review D-03; az = 90° − angleDeg). Files without
//               3D keys import as 2D; conversion notes go into the notes.
//   decluster, transform, variogram (recipes VarioWin replays on load)
//             → ParameterSets ("native.declus.cell" / "native.declus.polygon",
//               "native.transform.log" / "native.transform.normal_score",
//               "native.vario.directional") holding VarioWin's own fields, plus
//               GSLIB-convention azimuths for the directions. Nothing is
//               recomputed here; engines replay them (WS4).
// Everything is added by one undoable macro command.
#include "gw/model/persistence.hpp"

#include "../file_io.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/convention/convert.hpp"

#include <cmath>
#include <utility>

namespace gw::persistence {

namespace {

using nlohmann::json;

constexpr int kVwprojFormatVersion = 1;   // VarioWin kProjectFileFormatVersion

Error vw_error(std::string_view code, const std::string& msg) {
    return make_gw_error(ErrorCode::InvalidArgument, code, msg);
}

double num_or(const json& o, const char* key, double fallback) {
    auto it = o.find(key);
    return (it != o.end() && it->is_number()) ? it->get<double>() : fallback;
}
int int_or(const json& o, const char* key, int fallback) {
    auto it = o.find(key);
    return (it != o.end() && it->is_number_integer()) ? it->get<int>() : fallback;
}

double azimuth_from_math_angle(double deg) {   // VarioWin CCW-from-east → CW-from-north
    double a = std::fmod(90.0 - deg, 360.0);
    if (a < 0) a += 360.0;
    if (a == 360.0) a = 0.0;
    return a;
}

std::filesystem::path resolve_data_path(const std::string& source, const std::filesystem::path& vwproj) {
    const std::filesystem::path sp(std::u8string(source.begin(), source.end()));
    std::error_code ec;
    const auto base = vwproj.parent_path();
    const std::filesystem::path candidates[] = {sp, base / sp, base / sp.filename()};
    for (const auto& c : candidates)
        if (!c.empty() && std::filesystem::is_regular_file(c, ec)) return c;
    return {};
}

// VarioWin structure (the .vwproj JSON of vw_gui/src/Project.cpp, with its
// defaults: rangeMinor 0, rangeVert = rangeMajor) → the plain VarioWin model of
// convention::from_variowin, so the importer and vw.lm share one rule set
// (review D-03).
Result<convention::VarioWinStructure> to_variowin_structure(const json& s, bool& vertical) {
    using T = convention::VarioWinStructure::Type;
    const std::string type = s.value("type", std::string("spherical"));
    if (s.contains("rangeVert") || s.contains("ang2") || s.contains("ang3")) vertical = true;
    convention::VarioWinStructure g;
    if (type == "spherical") g.type = T::Spherical;
    else if (type == "exponential") g.type = T::Exponential;
    else if (type == "gaussian") g.type = T::Gaussian;
    else if (type == "power") g.type = T::Power;
    else if (type == "nugget") g.type = T::Nugget;
    else return vw_error("gw.import.vwproj_model", "unknown structure type '" + type + "'");
    g.sill = num_or(s, "sill", 0.0);
    g.range_major = num_or(s, "rangeMajor", 0.0);
    g.range_minor = num_or(s, "rangeMinor", 0.0);
    g.range_vert = num_or(s, "rangeVert", g.range_major);
    g.angle_deg = num_or(s, "angleDeg", 0.0);
    g.ang2 = num_or(s, "ang2", 0.0);
    g.ang3 = num_or(s, "ang3", 0.0);
    return g;
}

ObjectValue make_parameter_set(std::string operation, json values) {
    ParameterSet ps;
    ps.operation = std::move(operation);
    values["_source"] = "vwproj";
    ps.values = std::move(values);
    return ps;
}

}  // namespace

Result<std::vector<ObjectId>> import_vwproj(Project& project, const std::filesystem::path& vwproj) {
    auto root = detail::read_json(vwproj);
    if (!root) return root.error();
    const json& r = *root;
    if (!r.is_object() || int_or(r, "formatVersion", -1) != kVwprojFormatVersion)
        return vw_error("gw.import.vwproj_version", "unsupported .vwproj format version in " + vwproj.generic_string());

    const std::string stem = vwproj.stem().string();
    std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
    std::vector<ObjectId> ids;
    json notes = json::array();
    std::optional<ObjectId> dataset_id;

    try {
        // -- dataset --
        if (auto it = r.find("dataset"); it != r.end() && it->is_object()) {
            const json& d = *it;
            const std::string source = d.value("sourcePath", std::string{});
            const std::string loader = d.value("loader", std::string{});
            if (loader == "geoeas") {
                const auto path = resolve_data_path(source, vwproj);
                if (path.empty())
                    return make_gw_error(ErrorCode::FileNotFound, kMissingFile,
                                         "the data file of the VarioWin project was not found: " + source);
                const json cols = d.value("geoEasColumns", json::object());
                geoeas::PointSpec spec;
                spec.x = static_cast<std::size_t>(int_or(cols, "x", 0));
                spec.y = static_cast<std::size_t>(int_or(cols, "y", 0));
                const int z = int_or(cols, "z", -1);   // absent in pre-3D files: 2D
                if (z >= 0) spec.z = static_cast<std::size_t>(z);
                spec.variables = {static_cast<std::size_t>(int_or(cols, "value", 0))};
                spec.name = path.stem().string();
                if (int_or(cols, "x", 0) < 0 || int_or(cols, "y", 0) < 0 || int_or(cols, "value", 0) < 0)
                    return vw_error("gw.import.vwproj_columns", "negative GeoEAS column index");
                auto ds = geoeas::read_points(path, spec);
                if (!ds) return ds.error();
                dataset_id = ObjectId::generate();
                cmds.push_back(add_object(project, *dataset_id, std::move(*ds), path.stem().string()));
                ids.push_back(*dataset_id);
            } else if (loader == "vector") {
                notes.push_back("dataset '" + source + "' (vector loader, field '" +
                                d.value("vectorValueField", std::string{}) +
                                "') was not imported: open it through the GIS import");
            } else {
                return vw_error("gw.import.vwproj_loader", "unknown dataset loader '" + loader + "'");
            }
        }

        std::vector<Dependency> on_data;
        if (dataset_id) on_data.push_back(Dependency{*dataset_id, 1});   // first revision of the new dataset

        // -- decluster recipe --
        if (auto it = r.find("decluster"); it != r.end() && it->is_object()) {
            const std::string method = it->value("method", std::string("none"));
            if (method == "cell") {
                json v = it->value("cellParams", json::object());
                const ObjectId id = ObjectId::generate();
                cmds.push_back(add_object(project, id, make_parameter_set("native.declus.cell", std::move(v)),
                                          stem + " cell declustering", on_data));
                ids.push_back(id);
            } else if (method == "polygonal") {
                const ObjectId id = ObjectId::generate();
                cmds.push_back(add_object(project, id, make_parameter_set("native.declus.polygon", json::object()),
                                          stem + " polygonal declustering", on_data));
                ids.push_back(id);
            }
        }

        // -- transform recipe --
        if (auto it = r.find("transform"); it != r.end() && it->is_object()) {
            const std::string kind = it->value("kind", std::string("none"));
            if (kind == "log" || kind == "normalScore") {
                json v = json::object();
                if (kind == "log") v["logShift"] = num_or(*it, "logShift", 0.0);
                const ObjectId id = ObjectId::generate();
                cmds.push_back(add_object(
                    project, id,
                    make_parameter_set(kind == "log" ? "native.transform.log" : "native.transform.normal_score",
                                       std::move(v)),
                    stem + (kind == "log" ? " log transform" : " normal score transform"), on_data));
                ids.push_back(id);
            } else if (kind != "none") {
                return vw_error("gw.import.vwproj_transform", "unknown transform kind '" + kind + "'");
            }
        }

        // -- experimental variogram recipe --
        if (auto it = r.find("variogram"); it != r.end() && it->is_object()) {
            json v = json::object();
            v["lagSpacing"] = num_or(*it, "lagSpacing", 0.0);
            v["lagTolerance"] = num_or(*it, "lagTolerance", -1.0);
            v["numLags"] = int_or(*it, "numLags", 10);
            json dirs = json::array();
            if (auto d = it->find("directions"); d != it->end() && d->is_array())
                for (const auto& dj : *d) {
                    json o = json::object();
                    o["directionDeg"] = num_or(dj, "directionDeg", 0.0);
                    o["angleToleranceDeg"] = num_or(dj, "angleToleranceDeg", 22.5);
                    o["azimuth"] = azimuth_from_math_angle(o["directionDeg"].get<double>());
                    if (dj.contains("dipDeg")) o["dipDeg"] = num_or(dj, "dipDeg", 0.0);
                    dirs.push_back(std::move(o));
                }
            v["directions"] = std::move(dirs);
            const ObjectId id = ObjectId::generate();
            cmds.push_back(add_object(project, id, make_parameter_set("native.vario.directional", std::move(v)),
                                      stem + " directional variogram", on_data));
            ids.push_back(id);
        }

        // -- model --
        if (auto it = r.find("model"); it != r.end() && it->is_object()) {
            convention::VarioWinModel vm;
            vm.nugget = num_or(*it, "nugget", 0.0);
            bool vertical = false;
            if (auto st = it->find("structures"); st != it->end() && st->is_array())
                for (const auto& sj : *st) {
                    auto g = to_variowin_structure(sj, vertical);
                    if (!g) return g.error();
                    vm.structures.push_back(*g);
                }
            vm.vertical_defined = vertical;
            auto conv = convention::from_variowin(vm);
            if (!conv) return conv.error();
            VariogramModel m = std::move(conv->value);
            m.notes = "imported from VarioWin " + vwproj.filename().string();
            for (const auto& n : conv->notes) m.notes += "; " + n.text;   // D-03: conversion notes are kept
            const ObjectId id = ObjectId::generate();
            cmds.push_back(add_object(project, id, std::move(m), stem + " model"));
            ids.push_back(id);
        }
    } catch (const std::exception& e) {
        return vw_error("gw.import.vwproj_malformed", vwproj.generic_string() + ": " + e.what());
    }

    if (!notes.empty()) {
        const ObjectId id = ObjectId::generate();
        cmds.push_back(add_object(project, id, make_parameter_set("native.variowin.session",
                                                                  json{{"notes", notes}}),
                                  stem + " import notes"));
        ids.push_back(id);
    }
    if (cmds.empty()) return ids;
    auto res = project.execute(make_macro_command("Import " + vwproj.filename().string(), std::move(cmds)));
    if (!res) return res.error();
    return ids;
}

}  // namespace gw::persistence
