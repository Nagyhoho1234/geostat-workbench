// gw/model/persistence.hpp — .gwproj v1 codec (contract C6, docs/gwproj-v1.md):
// project header, object files with per-object schema versions, binary
// sidecars (.gwcol, .gwgrid), atomic writes.
#include "gw/model/persistence.hpp"
#include "gw/model/utf8_path.hpp"

#include "file_io.hpp"
#include "json_codec.hpp"
#include "persistence_internal.hpp"
#include "run_log_io.hpp"

#include <cstring>
#include <limits>
#include <utility>

namespace gw::persistence {

using nlohmann::json;
using detail::corrupt;

namespace {

constexpr std::string_view kAppVersion = "0.1.0";

Error decode_failure(const std::string& where, const std::exception& e) {
    return make_gw_error(ErrorCode::ParseError, kCorruptFile, where + ": " + e.what());
}

std::uint64_t checked_cells(std::uint64_t a, std::uint64_t b) {
    if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a) return std::numeric_limits<std::uint64_t>::max();
    return a * b;
}

}  // namespace

// ---- project.json ------------------------------------------------------------------------
namespace {
json encode_settings(const ModellingSettings& s) {
    return json{{"sill_policy", std::string(sill_policy_name(s.sill_policy))},
                {"fold_error_nugget", s.fold_error_nugget},
                {"fixed_seed", s.fixed_seed ? json(*s.fixed_seed) : json(nullptr)},
                {"variance_includes_error_nugget", s.variance_includes_error_nugget},
                {"azimuth_angles", s.azimuth_angles}};
}
// Missing keys keep their defaults (projects written before a key existed);
// unknown values are refused rather than guessed.
ModellingSettings decode_settings(const json& j) {
    ModellingSettings s;
    if (!j.is_object()) throw codec::DecodeError("'settings' is not an object");
    if (auto it = j.find("sill_policy"); it != j.end() && !it->is_null()) {
        if (!it->is_string()) throw codec::DecodeError("'settings.sill_policy' is not a string");
        auto p = sill_policy_from_name(it->get<std::string>());
        if (!p) throw codec::DecodeError("unknown sill policy '" + it->get<std::string>() + "'");
        s.sill_policy = *p;
    }
    auto boolean = [&](const char* key, bool& out) {
        if (auto it = j.find(key); it != j.end() && !it->is_null()) {
            if (!it->is_boolean()) throw codec::DecodeError(std::string("'settings.") + key + "' is not a boolean");
            out = it->get<bool>();
        }
    };
    boolean("fold_error_nugget", s.fold_error_nugget);
    boolean("variance_includes_error_nugget", s.variance_includes_error_nugget);
    boolean("azimuth_angles", s.azimuth_angles);
    if (auto it = j.find("fixed_seed"); it != j.end() && !it->is_null()) {
        if (!it->is_number_integer()) throw codec::DecodeError("'settings.fixed_seed' is not an integer");
        s.fixed_seed = it->get<std::int64_t>();
    }
    return s;
}
}  // namespace

json encode_header(const ProjectHeader& h) {
    json objs = json::array();
    for (const auto& id : h.objects) objs.push_back(id.to_string());
    return json{{"format", h.format},
                {"version", h.version},
                {"app", h.app_version.empty() ? std::string(kAppVersion) : h.app_version},
                {"name", h.name},
                {"objects", std::move(objs)},
                {"active", codec::encode_active(h.active)},
                {"seeds", json{{"next", h.next_seed}}},
                {"settings", encode_settings(h.settings)}};
}

Result<ProjectHeader> decode_header(const json& j) {
    if (!j.is_object() || !j.contains("format") || !j["format"].is_string() ||
        j["format"].get<std::string>() != kFormatName)
        return make_gw_error(ErrorCode::UnsupportedFormat, kNotAProject, "project.json is not a gwproj header");
    try {
        ProjectHeader h;
        h.format = j["format"].get<std::string>();
        const auto& v = codec::at(j, "version");
        if (!v.is_number_integer()) throw codec::DecodeError("'version' is not an integer");
        h.version = v.get<int>();
        if (h.version > kFormatVersion)
            return make_gw_error(ErrorCode::UnsupportedFormat, kNewerFormat,
                                 "project format version " + std::to_string(h.version) +
                                     " is newer than this application supports (" +
                                     std::to_string(kFormatVersion) + ")");
        if (h.version < 1) throw codec::DecodeError("format version < 1");
        if (auto it = j.find("app"); it != j.end() && it->is_string()) h.app_version = it->get<std::string>();
        if (auto it = j.find("name"); it != j.end() && it->is_string()) h.name = it->get<std::string>();
        if (auto it = j.find("objects"); it != j.end()) {
            if (!it->is_array()) throw codec::DecodeError("'objects' is not an array");
            for (const auto& e : *it) h.objects.push_back(codec::get_id(e));
        }
        if (auto it = j.find("active"); it != j.end()) h.active = codec::decode_active(*it);
        if (auto it = j.find("seeds"); it != j.end() && it->is_object())
            if (auto n = it->find("next"); n != it->end() && n->is_number_integer())
                h.next_seed = n->get<std::int64_t>();
        if (auto it = j.find("settings"); it != j.end() && !it->is_null()) h.settings = decode_settings(*it);
        return h;
    } catch (const std::exception& e) {
        return decode_failure("project.json", e);
    }
}

// ---- objects ------------------------------------------------------------------------------
// Per-kind payload schema versions (docs/gwproj-v1.md §3).
//   reproduction_check 2 (contracts-v4): "realizations" (0-based stack indices used)
//   parameter_set 2 (review data D-12): .vwproj settings in the Workbench vocabulary
//   coregionalization_model 2 (leftovers round, item 3): LMC matrices
//   dataset 2, grid 2 (D47): "crs" (dataset payload / .gwgrid header; null = none)
int current_schema_version(ObjectKind kind) noexcept {
    return kind == ObjectKind::ReproductionCheck || kind == ObjectKind::ParameterSet ||
                   kind == ObjectKind::CoregionalizationModel || kind == ObjectKind::Dataset ||
                   kind == ObjectKind::Grid
               ? 2
               : 1;
}

namespace {
// One migration step: payload of 'kind' at schema version v -> v + 1.
json migrate_step(ObjectKind kind, int v, json payload) {
    if (kind == ObjectKind::ReproductionCheck && v == 1) {
        // Version 1 did not record the realizations; WS12 always used the
        // stack's realizations in order, one variogram each.
        if (!payload.contains("realizations")) {
            json reals = json::array();
            std::size_t n = 0;
            if (auto it = payload.find("realization_variograms"); it != payload.end() && it->is_array()) n = it->size();
            if (n == 0)
                if (auto it = payload.find("realization_quantiles"); it != payload.end() && it->is_array()) n = it->size();
            for (std::size_t i = 0; i < n; ++i) reals.push_back(static_cast<std::int64_t>(i));
            payload["realizations"] = std::move(reals);
        }
    }
    if (kind == ObjectKind::ParameterSet && v == 1 && payload.is_object()) {
        // D-12: sets imported from a .vwproj kept VarioWin's own field names and
        // angle convention; every other parameter set is unchanged.
        auto op = payload.find("operation");
        auto values = payload.find("values");
        if (op != payload.end() && op->is_string() && values != payload.end()) {
            std::string operation = op->get<std::string>();
            if (detail::upgrade_vwproj_parameter_set(operation, *values)) payload["operation"] = operation;
        }
    }
    if ((kind == ObjectKind::Dataset || kind == ObjectKind::Grid) && v == 1 && payload.is_object()) {
        // D47: version 1 had no CRS; an explicit null says "none" (the grid's own
        // CRS lives in its .gwgrid header, which a version-1 file does not have).
        if (!payload.contains("crs")) payload["crs"] = nullptr;
    }
    if (kind == ObjectKind::CoregionalizationModel && v == 1) {
        // Item 3: rows of member models -> basic structures + coefficient matrices.
        payload = codec::migrate_coregionalization_v1(payload);
    }
    return payload;
}
}  // namespace

json encode_object(const ObjectInfo& info, const ObjectValue& value) {
    json deps = json::array();
    for (const auto& d : info.dependencies) {
        json dj{{"id", d.id.to_string()}, {"rev", d.rev}};
        if (!d.part.empty()) dj["part"] = d.part;   // contracts-v5
        deps.push_back(std::move(dj));
    }
    const ObjectKind kind = kind_of(value);
    json out{{"id", info.id.to_string()},
             {"kind", object_kind_name(kind)},
             {"name", info.name},
             {"schema_version", current_schema_version(kind)},
             {"revision", info.rev},
             {"dependencies", std::move(deps)},
             {"payload", codec::encode_payload(info.id, value)}};
    if (!info.part_revisions.empty()) {   // contracts-v5
        json parts = json::object();
        for (const auto& [part, rev] : info.part_revisions) parts[part] = rev;
        out["part_revisions"] = std::move(parts);
    }
    return out;
}

Result<json> migrate_payload(ObjectKind kind, json payload, int from_version) {
    const int cur = current_schema_version(kind);
    if (from_version > cur)
        return make_gw_error(ErrorCode::UnsupportedFormat, kNewerObject,
                             std::string(object_kind_name(kind)) + " schema version " + std::to_string(from_version) +
                                 " is newer than supported (" + std::to_string(cur) + ")");
    if (from_version < 1)
        return make_gw_error(ErrorCode::ParseError, kCorruptFile, "schema_version must be >= 1");
    for (int v = from_version; v < cur; ++v) payload = migrate_step(kind, v, std::move(payload));
    return payload;
}

Result<std::pair<ObjectInfo, ObjectValue>> decode_object(const json& j, const Layout& layout) {
    std::string where = "object";
    try {
        ObjectInfo info;
        info.id = codec::get_id(codec::at(j, "id"));
        if (info.id.is_null()) throw codec::DecodeError("object id is null");
        where = "objects/" + info.id.to_string() + ".json";
        const auto& kj = codec::at(j, "kind");
        if (!kj.is_string()) throw codec::DecodeError("'kind' is not a string");
        auto kind = object_kind_from_name(kj.get<std::string>());
        if (!kind) throw codec::DecodeError("unknown object kind '" + kj.get<std::string>() + "'");
        info.kind = *kind;
        if (auto it = j.find("name"); it != j.end() && it->is_string()) info.name = it->get<std::string>();
        int sv = 1;
        if (auto it = j.find("schema_version"); it != j.end()) {
            if (!it->is_number_integer()) throw codec::DecodeError("'schema_version' is not an integer");
            sv = it->get<int>();
        }
        if (auto it = j.find("revision"); it != j.end()) {
            if (!it->is_number_integer()) throw codec::DecodeError("'revision' is not an integer");
            info.rev = it->get<Revision>();
        }
        if (auto it = j.find("dependencies"); it != j.end() && it->is_array())
            for (const auto& d : *it) {
                Dependency dep;
                dep.id = codec::get_id(codec::at(d, "id"));
                const auto& r = codec::at(d, "rev");
                if (!r.is_number_integer()) throw codec::DecodeError("dependency 'rev' is not an integer");
                dep.rev = r.get<Revision>();
                if (auto pt = d.find("part"); pt != d.end() && pt->is_string()) dep.part = pt->get<std::string>();
                info.dependencies.push_back(dep);
            }
        if (auto it = j.find("part_revisions"); it != j.end() && it->is_object())
            for (const auto& [part, rev] : it->items())
                if (rev.is_number_integer()) info.part_revisions[part] = rev.get<Revision>();
        auto payload = migrate_payload(info.kind, codec::at(j, "payload"), sv);
        if (!payload) return payload.error();
        const json& p = *payload;

        auto sidecar = [&](const char* key, const std::filesystem::path& fallback) {
            if (auto it = p.find(key); it != p.end() && it->is_string()) {
                // N-47: a sidecar name must stay inside the project directory
                // (same rule as the .gwpz zip-slip guard).
                const auto rel = path_from_utf8(it->get<std::string>());
                if (rel.empty() || rel.is_absolute() || rel.has_root_name() || rel.has_root_directory())
                    throw codec::DecodeError(std::string("unsafe '") + key + "' path");
                for (const auto& part : rel)
                    if (part == "..") throw codec::DecodeError(std::string("unsafe '") + key + "' path");
                return layout.root / rel;
            }
            return fallback;
        };
        // A sidecar written after its object file's last save (crash between the
        // two renames) carries its own revision and wins. Sidecars are always
        // written first, so any revision different from the object file's means
        // the sidecar is the newer one: after an undo the revision can be lower
        // (N-17). Revision 0 means a sidecar without one (older files).
        auto sidecar_revision = [](const json& header) -> Revision {
            auto it = header.find("revision");
            return (it != header.end() && it->is_number_integer()) ? it->get<Revision>() : 0;
        };
        auto sidecar_wins = [&info](Revision srev) { return srev != 0 && srev != info.rev; };
        // N-16: the winning sidecar's part revisions replace the stale ones.
        auto adopt_sidecar = [&info](const json& header, Revision srev) {
            info.rev = srev;
            info.part_revisions.clear();
            if (auto it = header.find("part_revisions"); it != header.end() && it->is_object())
                for (const auto& [part, rev] : it->items())
                    if (rev.is_number_integer()) info.part_revisions[part] = rev.get<Revision>();
        };

        switch (info.kind) {
            case ObjectKind::Dataset: {
                auto content = detail::read_gwcol_ex(sidecar("columns_file", layout.column_file(info.id)));
                if (!content) return content.error();
                Dataset ds;
                ds.columns = std::move(content->columns);
                const Revision srev = sidecar_revision(content->header);
                if (sidecar_wins(srev) && content->header.contains("meta")) {
                    codec::decode_dataset_meta(content->header["meta"], ds);
                    adopt_sidecar(content->header, srev);
                } else {
                    codec::decode_dataset_meta(p, ds);
                }
                return std::pair<ObjectInfo, ObjectValue>{std::move(info), ObjectValue{std::move(ds)}};
            }
            case ObjectKind::Grid: {
                auto content = detail::read_gwgrid_ex(sidecar("file", layout.grid_file(info.id)));
                if (!content) return content.error();
                const Revision srev = sidecar_revision(content->header);
                if (sidecar_wins(srev)) adopt_sidecar(content->header, srev);
                return std::pair<ObjectInfo, ObjectValue>{std::move(info), ObjectValue{std::move(content->grid)}};
            }
            case ObjectKind::GridStack: {
                auto gs = GridStack::open(sidecar("file", layout.grid_file(info.id)));
                if (!gs) return gs.error();
                return std::pair<ObjectInfo, ObjectValue>{std::move(info), ObjectValue{std::move(*gs)}};
            }
            default:
                return std::pair<ObjectInfo, ObjectValue>{std::move(info), codec::decode_inline_payload(info.kind, p)};
        }
    } catch (const std::exception& e) {
        return decode_failure(where, e);
    }
}

// ---- .gwcol -----------------------------------------------------------------------------------
Result<void> detail::write_gwcol_ex(const std::filesystem::path& path, std::span<const Column> cols,
                                    const json& extra) {
    const std::size_t rows = cols.empty() ? 0 : cols.front().values.size();
    json names = json::array();
    for (const auto& c : cols) {
        if (c.values.size() != rows)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.persist.ragged_columns",
                                 "column '" + c.name + "' has " + std::to_string(c.values.size()) + " rows, expected " +
                                     std::to_string(rows));
        names.push_back(json{{"name", c.name}});
    }
    json header = extra.is_object() ? extra : json::object();
    header["rows"] = rows;
    header["dtype"] = "f64le";
    header["columns"] = std::move(names);
    std::string buf = make_sidecar_prefix(kGwcolMagic, header, kGwcolAlign);
    const std::size_t off = buf.size();
    buf.resize(off + rows * cols.size() * sizeof(double));
    std::size_t pos = off;
    for (const auto& c : cols) {
        if (rows) std::memcpy(buf.data() + pos, c.values.data(), rows * sizeof(double));
        pos += rows * sizeof(double);
    }
    return write_file_atomic(path, std::as_bytes(std::span<const char>(buf.data(), buf.size())));
}

Result<detail::GwcolContent> detail::read_gwcol_ex(const std::filesystem::path& path) {
    auto h = read_sidecar_header(path, kGwcolMagic, kGwcolAlign);
    if (!h) return h.error();
    GwcolContent out;
    out.header = std::move(h->header);
    const json& hd = out.header;
    try {
        if (hd.value("dtype", std::string{}) != "f64le") return corrupt(path, "unsupported dtype");
        const auto& rj = codec::at(hd, "rows");
        if (!rj.is_number_unsigned() && !rj.is_number_integer()) return corrupt(path, "bad row count");
        const auto rows = rj.get<std::uint64_t>();
        const auto& cj = codec::at(hd, "columns");
        if (!cj.is_array()) return corrupt(path, "'columns' is not an array");
        const std::uint64_t need = checked_cells(checked_cells(rows, cj.size()), sizeof(double));
        if (h->file_size < h->data_offset || h->file_size - h->data_offset != need)
            return corrupt(path, "data size does not match the header");
        auto bytes = read_file(path);
        if (!bytes) return bytes.error();
        std::size_t pos = static_cast<std::size_t>(h->data_offset);
        for (const auto& c : cj) {
            Column col;
            col.name = c.is_object() ? c.value("name", std::string{}) : std::string{};
            col.values.resize(static_cast<std::size_t>(rows));
            if (rows) std::memcpy(col.values.data(), bytes->data() + pos, static_cast<std::size_t>(rows) * sizeof(double));
            pos += static_cast<std::size_t>(rows) * sizeof(double);
            out.columns.push_back(std::move(col));
        }
    } catch (const std::exception& e) {
        return corrupt(path, e.what());
    }
    return out;
}

Result<void> write_gwcol(const std::filesystem::path& path, std::span<const Column> cols) {
    return detail::write_gwcol_ex(path, cols, json::object());
}

Result<std::vector<Column>> read_gwcol(const std::filesystem::path& path) {
    auto c = detail::read_gwcol_ex(path);
    if (!c) return c.error();
    return std::move(c->columns);
}

// ---- .gwgrid ----------------------------------------------------------------------------------
json detail::stack_header(const GridDef& def, std::int64_t nreal) {
    return json{{"grid", codec::encode_griddef(def)}, {"dtype", "f32le"}, {"bands", json::array({"value"})},
                {"nreal", nreal}};
}

Result<void> detail::write_gwgrid_ex(const std::filesystem::path& path, const Grid& g, const json& extra) {
    if (auto v = g.validate(); !v) return v;
    json header = extra.is_object() ? extra : json::object();
    header["grid"] = codec::encode_griddef(g.def);
    header["dtype"] = "f64le";
    header["bands"] = g.band_names;
    // M3: optional band metadata, written only when present (additive; readers
    // that do not know the key ignore it).
    if (!g.band_notes.empty()) {
        json notes = json::object();
        for (const auto& [band, note] : g.band_notes) notes[band] = note;
        header["band_notes"] = std::move(notes);
    }
    if (!g.crs.empty()) header["crs"] = codec::encode_crs(g.crs);   // D47 (additive)
    header["nreal"] = 0;
    std::string buf = make_sidecar_prefix(kGwgridMagic, header, kGwgridAlign);
    const std::size_t off = buf.size();
    const auto cells = static_cast<std::size_t>(g.def.cell_count());
    buf.resize(off + cells * g.bands.size() * sizeof(double));
    std::size_t pos = off;
    for (const auto& b : g.bands) {
        if (cells) std::memcpy(buf.data() + pos, b.data(), cells * sizeof(double));
        pos += cells * sizeof(double);
    }
    return write_file_atomic(path, std::as_bytes(std::span<const char>(buf.data(), buf.size())));
}

Result<detail::GwgridContent> detail::read_gwgrid_ex(const std::filesystem::path& path) {
    auto h = read_sidecar_header(path, kGwgridMagic, kGwgridAlign);
    if (!h) return h.error();
    GwgridContent out;
    out.header = std::move(h->header);
    const json& hd = out.header;
    try {
        if (hd.value("dtype", std::string{}) != "f64le")
            return corrupt(path, "not a float64 grid (realization stacks open through GridStack::open)");
        out.grid.def = codec::decode_griddef(codec::at(hd, "grid"));
        const auto& bj = codec::at(hd, "bands");
        if (!bj.is_array()) return corrupt(path, "'bands' is not an array");
        for (const auto& b : bj) out.grid.band_names.push_back(b.is_string() ? b.get<std::string>() : std::string{});
        if (auto it = hd.find("band_notes"); it != hd.end() && it->is_object())
            for (const auto& [band, note] : it->items())
                if (note.is_string()) out.grid.band_notes[band] = note.get<std::string>();
        if (auto it = hd.find("crs"); it != hd.end()) out.grid.crs = codec::decode_crs(*it);
        const auto cells = static_cast<std::uint64_t>(out.grid.def.cell_count());
        const std::uint64_t need = checked_cells(checked_cells(cells, bj.size()), sizeof(double));
        if (h->file_size < h->data_offset || h->file_size - h->data_offset != need)
            return corrupt(path, "data size does not match the header");
        auto bytes = read_file(path);
        if (!bytes) return bytes.error();
        std::size_t pos = static_cast<std::size_t>(h->data_offset);
        for (std::size_t i = 0; i < bj.size(); ++i) {
            std::vector<double> band(static_cast<std::size_t>(cells));
            if (cells) std::memcpy(band.data(), bytes->data() + pos, static_cast<std::size_t>(cells) * sizeof(double));
            pos += static_cast<std::size_t>(cells) * sizeof(double);
            out.grid.bands.push_back(std::move(band));
        }
    } catch (const std::exception& e) {
        return corrupt(path, e.what());
    }
    return out;
}

Result<void> write_gwgrid(const std::filesystem::path& path, const Grid& g) {
    return detail::write_gwgrid_ex(path, g, json::object());
}

Result<Grid> read_gwgrid(const std::filesystem::path& path) {
    auto c = detail::read_gwgrid_ex(path);
    if (!c) return c.error();
    return std::move(c->grid);
}

// ---- utilities ----------------------------------------------------------------------------------
Result<void> write_file_atomic(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    return detail::write_bytes_atomic(path, bytes);
}

Result<void> write_json_atomic(const std::filesystem::path& path, const json& j) {
    const std::string text = j.dump(2) + "\n";
    return write_file_atomic(path, std::as_bytes(std::span<const char>(text.data(), text.size())));
}

}  // namespace gw::persistence

namespace gw::detail {

Result<void> write_run_json(const std::filesystem::path& root, const ObjectId& id, const RunRecord& rec) {
    const persistence::Layout layout{root};
    std::error_code ec;
    std::filesystem::create_directories(layout.run_dir(id), ec);
    if (ec) return persistence::detail::io_error(layout.run_dir(id), "cannot create run directory");
    return persistence::write_json_atomic(layout.run_dir(id) / "run.json", codec::encode_run_record(rec));
}

}  // namespace gw::detail
