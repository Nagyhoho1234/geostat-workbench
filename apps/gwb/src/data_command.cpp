// gwb data import-csv — point data from a delimited text file (gw/model/csv.hpp,
// the same parser as the GUI's Data > Import CSV…); import-vector, import-grid,
// set-crs (D47).
#include "data_command.hpp"

#include "cli_parse.hpp"

#include "gw/app/crs_tools.hpp"
#include "gw/app/grid_import.hpp"
#include "gw/app/vector_import.hpp"
#include "gw/model/csv.hpp"
#include "gw/model/project.hpp"

#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace gwb {
namespace {

namespace fs = std::filesystem;
using namespace gw;

constexpr int kOk = 0, kFailed = 1, kUsage = 2, kInputError = 3;

void data_help() {
    std::puts(
        "usage:\n"
        "  gwb data import-csv --project DIR --file FILE [options]\n"
        "    --delimiter auto|comma|semicolon|tab|whitespace   (default auto)\n"
        "    --decimal auto|dot|comma                         (default auto)\n"
        "    --header auto|yes|no                             (default auto)\n"
        "    --skip N                lines skipped before the header / first row\n"
        "    --missing TOK[,TOK...]  missing-value tokens (default NA,N/A,NaN,null,-999;\n"
        "                            an empty field is always missing; use ';' to separate\n"
        "                            tokens that contain a comma)\n"
        "    --x COL --y COL         coordinate columns: name, or 1-based number among the numeric\n"
        "                            columns (text columns not counted); default: detected\n"
        "    --z COL|none            Z column (default: detected; none = 2D)\n"
        "    --variables A,B,...     variable columns (default: every other numeric column)\n"
        "    --name NAME             dataset name (default: the file stem)\n"
        "    --crs TEXT              coordinate reference system: EPSG:n, WKT or a PROJ string\n"
        "                            (a label: nothing is reprojected)\n"
        "    --activate              make the new dataset the active one (always done when the\n"
        "                            project has no active dataset)\n"
        "    --no-save               do not save the project\n"
        "  The project is created when DIR does not exist. Text columns are left out.\n"
        "\n"
        "  gwb data import-vector --project DIR --file FILE [options]\n"
        "    point layer of a vector file (Shapefile, GeoPackage, GeoJSON, GML, GPX, KML, ...) via GDAL/OGR:\n"
        "    X/Y (and Z of 3D points) as coordinates, numeric fields as variables; lines and polygons\n"
        "    are refused (no centroids). The file's CRS is stored on the dataset.\n"
        "    --list                  list the layers (points, other geometries, fields) and exit\n"
        "    --layer NAME            the layer (required when several layers hold points)\n"
        "    --variables A,B,...     numeric fields to keep (default: all)\n"
        "    --no-z                  ignore Z of 3D points (2D dataset)\n"
        "    --name NAME             dataset name (default: the file stem, + ':layer' with several layers)\n"
        "    --crs TEXT|none         replace the file's CRS\n"
        "    --activate, --no-save   as for import-csv\n"
        "\n"
        "  gwb data import-grid --project DIR --file FILE [options]\n"
        "    a Grid from Surfer .grd, GeoTIFF (.tif), ESRI ASCII (.asc), VTK (.vtk) or GeoEAS (.dat):\n"
        "    blanks / no-data become NaN; the geometry comes from the file (GeoEAS: from --griddef)\n"
        "    --band NAME             band name (default value; GeoEAS keeps its column names)\n"
        "    --griddef NAME|ID       grid definition of a GeoEAS file (required for .dat)\n"
        "    --add-griddef           also add the grid's geometry as a grid definition\n"
        "    --name NAME             grid name (default: the file stem)\n"
        "    --crs TEXT|none         replace the file's CRS (stored on the grid)\n"
        "    --no-save               do not save the project\n"
        "\n"
        "  gwb data set-crs --project DIR --object NAME|ID --crs TEXT|none [--no-save]\n"
        "    sets the coordinate reference system of a dataset or grid (EPSG:n, WKT or a PROJ\n"
        "    string; none clears it). A label: coordinates are not reprojected. Results made\n"
        "    later inherit it; a run whose inputs have different CRSs gets a warning note.");
}

// Opens DIR, or a new project when DIR does not exist; nullopt after an error message.
std::optional<Project> open_or_create(const fs::path& dir, bool& exists) {
    std::error_code ec;
    exists = fs::exists(dir, ec);
    if (!exists) return Project{};
    auto p = Project::open(dir);
    if (!p) {
        std::fprintf(stderr, "gwb: cannot open project %s: %s\n", dir.string().c_str(), p.error().message.c_str());
        return std::nullopt;
    }
    return std::move(*p);
}

int save_project(Project& project, const fs::path& dir, bool exists) {
    auto s = exists ? project.save() : project.save_as(dir);
    if (!s) {
        std::fprintf(stderr, "gwb: cannot save the project: %s\n", s.error().message.c_str());
        return kFailed;
    }
    return kOk;
}

// Options KEY VALUE and FLAG; false after an error message (code in `code`).
bool parse_options(const std::vector<std::string>& args, const std::set<std::string>& keys,
                   const std::set<std::string>& flag_keys, std::map<std::string, std::string>& v,
                   std::set<std::string>& flags, int& code) {
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--help" || args[i] == "-h") {
            data_help();
            code = kOk;
            return false;
        }
        if (flag_keys.contains(args[i])) {
            flags.insert(args[i]);
        } else if (keys.contains(args[i]) && i + 1 < args.size()) {
            v[args[i]] = args[i + 1];
            ++i;
        } else {
            std::fprintf(stderr, "gwb data: %s '%s'\n", keys.contains(args[i]) ? "missing value for" : "unknown option",
                         args[i].c_str());
            code = kUsage;
            return false;
        }
    }
    return true;
}

// --crs TEXT → a Crs; false after an error message.
bool crs_option(const std::map<std::string, std::string>& v, std::optional<Crs>& out) {
    auto it = v.find("--crs");
    if (it == v.end()) return true;
    auto c = app::parse_crs(it->second);
    if (!c) {
        std::fprintf(stderr, "gwb data: %s\n", c.error().message.c_str());
        return false;
    }
    out = *c;
    return true;
}

void print_crs(const Crs& c) {
    if (!c.empty()) std::printf("  CRS: %s\n", c.label().c_str());
}

std::vector<std::string> split_list(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos <= s.size()) {
        auto c = s.find(sep, pos);
        if (c == std::string::npos) c = s.size();
        out.push_back(s.substr(pos, c - pos));
        pos = c + 1;
    }
    return out;
}

int import_csv(const std::vector<std::string>& args) {
    static const std::set<std::string> keys = {"--project", "--file", "--delimiter", "--decimal", "--header",
                                               "--skip",    "--missing", "--x",     "--y",       "--z",
                                               "--variables", "--name", "--crs"};
    static const std::set<std::string> flag_keys = {"--activate", "--no-save"};
    std::map<std::string, std::string> v;
    std::set<std::string> flags;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--help" || args[i] == "-h") {
            data_help();
            return kOk;
        }
        if (flag_keys.contains(args[i])) {
            flags.insert(args[i]);
        } else if (keys.contains(args[i]) && i + 1 < args.size()) {
            v[args[i]] = args[i + 1];
            ++i;
        } else {
            std::fprintf(stderr, "gwb data: %s '%s'\n", keys.contains(args[i]) ? "missing value for" : "unknown option",
                         args[i].c_str());
            return kUsage;
        }
    }
    if (!v.contains("--project") || !v.contains("--file")) {
        std::fprintf(stderr, "gwb data import-csv: --project and --file are required\n");
        return kUsage;
    }

    csv::ReadOptions ro;
    if (auto it = v.find("--delimiter"); it != v.end()) {
        auto d = csv::delimiter_from_name(it->second);
        if (!d) {
            std::fprintf(stderr, "gwb data: bad --delimiter '%s'\n", it->second.c_str());
            return kUsage;
        }
        ro.delimiter = *d;
    }
    if (auto it = v.find("--decimal"); it != v.end()) {
        auto d = csv::decimal_from_name(it->second);
        if (!d) {
            std::fprintf(stderr, "gwb data: bad --decimal '%s'\n", it->second.c_str());
            return kUsage;
        }
        ro.decimal = *d;
    }
    if (auto it = v.find("--header"); it != v.end()) {
        if (it->second == "yes") ro.header = true;
        else if (it->second == "no") ro.header = false;
        else if (it->second != "auto") {
            std::fprintf(stderr, "gwb data: bad --header '%s'\n", it->second.c_str());
            return kUsage;
        }
    }
    if (auto it = v.find("--skip"); it != v.end()) {
        // N-24: std::stoul aborted gwb on junk and wrapped "-1".
        auto n = parse_int<std::size_t>(it->second);
        if (!n) {
            std::fprintf(stderr, "gwb data: --skip expects a non-negative integer, not '%s'\n", it->second.c_str());
            return kUsage;
        }
        ro.skip_lines = *n;
    }
    if (auto it = v.find("--missing"); it != v.end())
        ro.missing = split_list(it->second, it->second.find(';') != std::string::npos ? ';' : ',');

    const fs::path file(v["--file"]);
    auto parsed = csv::read(file, ro);
    if (!parsed) {
        std::fprintf(stderr, "gwb data: %s\n", parsed.error().message.c_str());
        return kInputError;
    }
    const auto& names = parsed->table.names;
    geoeas::PointSpec spec;
    std::string err;
    auto column = [&](const char* key) -> std::optional<std::size_t> {
        auto c = csv::find_column(names, v[key]);
        if (!c) err = std::string(key) + ": no numeric column '" + v[key] + "'";
        return c;
    };
    if (v.contains("--x")) spec.x = column("--x");
    if (v.contains("--y")) spec.y = column("--y");
    if (v.contains("--z")) {
        if (v["--z"] != "none") spec.z = column("--z");
    } else {
        spec.z = csv::detect_coordinates(names).z;
    }
    if (auto it = v.find("--variables"); it != v.end())
        for (const auto& n : split_list(it->second, ',')) {
            auto c = csv::find_column(names, n);
            if (!c) err = "--variables: no numeric column '" + n + "'";
            else spec.variables.push_back(*c);
        }
    if (!err.empty()) {
        std::fprintf(stderr, "gwb data: %s\n", err.c_str());
        return kInputError;
    }
    spec.name = v.contains("--name") ? v["--name"] : file.stem().string();
    auto ds = csv::to_dataset(*parsed, spec);
    if (!ds) {
        std::fprintf(stderr, "gwb data: %s\n", ds.error().message.c_str());
        return kInputError;
    }
    std::optional<Crs> crs;
    if (!crs_option(v, crs)) return kUsage;
    if (crs) ds->crs = *crs;
    const Crs shown_crs = ds->crs;

    const fs::path dir(v["--project"]);
    std::error_code ec;
    const bool exists = fs::exists(dir, ec);
    std::optional<Project> opened;
    if (exists) {
        auto p = Project::open(dir);
        if (!p) {
            std::fprintf(stderr, "gwb: cannot open project %s: %s\n", dir.string().c_str(), p.error().message.c_str());
            return kInputError;
        }
        opened.emplace(std::move(*p));
    } else {
        opened.emplace();
    }
    Project& project = *opened;
    const ObjectId id = ObjectId::generate();
    const std::string name = ds->name;
    const std::size_t rows = ds->row_count(), ncols = ds->columns.size();
    const bool is3d = ds->is3d();
    if (auto r = project.execute(add_object(project, id, ObjectValue{std::move(*ds)}, name)); !r) {
        std::fprintf(stderr, "gwb data: %s\n", r.error().message.c_str());
        return kFailed;
    }
    if (flags.contains("--activate") || !project.active().dataset) {
        ActiveSelection a = project.active();
        a.dataset = Ref<Dataset>{id};
        a.variables.clear();
        a.weight_set.reset();
        project.set_active(a);
    }
    std::printf("dataset %s '%s': %zu rows, %zu columns, %s; delimiter %s, decimal %s, header %s\n",
                id.to_string().c_str(), name.c_str(), rows, ncols, is3d ? "3D" : "2D",
                std::string(csv::delimiter_name(parsed->delimiter)).c_str(),
                std::string(csv::decimal_name(parsed->decimal)).c_str(), parsed->header ? "yes" : "no");
    if (parsed->missing_cells) std::printf("  %zu missing value(s)\n", parsed->missing_cells);
    for (const auto& t : parsed->text_columns) std::printf("  text column left out: %s\n", t.c_str());
    print_crs(shown_crs);
    if (!flags.contains("--no-save")) {
        auto s = exists ? project.save() : project.save_as(dir);
        if (!s) {
            std::fprintf(stderr, "gwb: cannot save the project: %s\n", s.error().message.c_str());
            return kFailed;
        }
    }
    return kOk;
}

// ---- import-vector (E-G-10) -----------------------------------------------------------------------
int import_vector(const std::vector<std::string>& args) {
    static const std::set<std::string> keys = {"--project", "--file", "--layer", "--variables", "--name", "--crs"};
    static const std::set<std::string> flag_keys = {"--list", "--no-z", "--activate", "--no-save"};
    std::map<std::string, std::string> v;
    std::set<std::string> flags;
    if (int code = kOk; !parse_options(args, keys, flag_keys, v, flags, code)) return code;
    if (!v.contains("--file") || (!v.contains("--project") && !flags.contains("--list"))) {
        std::fprintf(stderr, "gwb data import-vector: --project and --file are required\n");
        return kUsage;
    }
    if (!app::vector_import_available()) {
        std::fprintf(stderr, "gwb data: vector import needs GDAL, which is not in this build\n");
        return kFailed;
    }
    const fs::path file(v["--file"]);
    if (flags.contains("--list")) {
        auto info = app::inspect_vector(file);
        if (!info) {
            std::fprintf(stderr, "gwb data: %s\n", info.error().message.c_str());
            return kInputError;
        }
        std::printf("%s, %zu layer(s)%s\n", info->format.c_str(), info->layers.size(),
                    info->crs.name.empty() ? "" : (", CRS " + info->crs.name).c_str());
        for (const auto& l : info->layers) {
            std::printf("layer %s: %zu point(s), %zu other, %s\n", l.name.c_str(), l.points, l.other,
                        l.has_z ? "3D" : "2D");
            std::string nf, tf;
            for (const auto& n : l.numeric_fields) nf += " " + n;
            for (const auto& n : l.text_fields) tf += " " + n;
            if (!nf.empty()) std::printf("  numeric:%s\n", nf.c_str());
            if (!tf.empty()) std::printf("  text:%s\n", tf.c_str());
        }
        return kOk;
    }
    app::VectorImportOptions opt;
    opt.layer = v["--layer"];
    opt.use_z = !flags.contains("--no-z");
    opt.name = v["--name"];
    if (auto it = v.find("--variables"); it != v.end()) opt.variables = split_list(it->second, ',');
    std::optional<Crs> crs;
    if (!crs_option(v, crs)) return kUsage;
    auto imp = app::import_vector_points(file, opt);
    if (!imp) {
        std::fprintf(stderr, "gwb data: %s\n", imp.error().message.c_str());
        return kInputError;
    }
    if (crs) imp->dataset.crs = *crs;
    const Crs shown_crs = imp->dataset.crs;
    const fs::path dir(v["--project"]);
    bool exists = false;
    auto opened = open_or_create(dir, exists);
    if (!opened) return kInputError;
    Project& project = *opened;
    const ObjectId id = ObjectId::generate();
    const std::string name = imp->dataset.name;
    const std::size_t rows = imp->dataset.row_count(), ncols = imp->dataset.columns.size();
    const bool is3d = imp->dataset.is3d();
    if (auto r = project.execute(add_object(project, id, ObjectValue{std::move(imp->dataset)}, name)); !r) {
        std::fprintf(stderr, "gwb data: %s\n", r.error().message.c_str());
        return kFailed;
    }
    if (flags.contains("--activate") || !project.active().dataset) {
        ActiveSelection a = project.active();
        a.dataset = Ref<Dataset>{id};
        a.variables.clear();
        a.weight_set.reset();
        project.set_active(a);
    }
    std::printf("dataset %s '%s': %zu rows, %zu columns, %s; layer %s\n", id.to_string().c_str(), name.c_str(), rows,
                ncols, is3d ? "3D" : "2D", imp->layer.c_str());
    print_crs(shown_crs);
    if (imp->missing_cells) std::printf("  %zu missing value(s)\n", imp->missing_cells);
    for (const auto& t : imp->text_fields) std::printf("  text field left out: %s\n", t.c_str());
    return flags.contains("--no-save") ? kOk : save_project(project, dir, exists);
}

// ---- import-grid (review D-10) ---------------------------------------------------------------------
int import_grid(const std::vector<std::string>& args) {
    static const std::set<std::string> keys = {"--project", "--file", "--band", "--griddef", "--name", "--crs"};
    static const std::set<std::string> flag_keys = {"--add-griddef", "--no-save"};
    std::map<std::string, std::string> v;
    std::set<std::string> flags;
    if (int code = kOk; !parse_options(args, keys, flag_keys, v, flags, code)) return code;
    if (!v.contains("--project") || !v.contains("--file")) {
        std::fprintf(stderr, "gwb data import-grid: --project and --file are required\n");
        return kUsage;
    }
    const fs::path file(v["--file"]);
    auto format = app::export_format_for(file);
    if (!format) {
        std::fprintf(stderr, "gwb data: %s\n", format.error().message.c_str());
        return kUsage;
    }
    const fs::path dir(v["--project"]);
    bool exists = false;
    auto opened = open_or_create(dir, exists);
    if (!opened) return kInputError;
    Project& project = *opened;
    app::GridImportOptions opt;
    opt.format = *format;
    if (v.contains("--band")) opt.band = v["--band"];
    if (auto it = v.find("--griddef"); it != v.end()) {
        std::optional<ObjectId> gid;
        if (auto id = ObjectId::parse(it->second); id && project.get(Ref<GridDef>{*id})) gid = id;
        for (auto id : project.list(ObjectKind::GridDef))
            if (!gid && project.name_of(id) == it->second) gid = id;
        if (!gid) {
            std::fprintf(stderr, "gwb data: no grid definition '%s'\n", it->second.c_str());
            return kInputError;
        }
        opt.geoeas_def = *project.get(Ref<GridDef>{*gid});
    }
    std::optional<Crs> crs;
    if (!crs_option(v, crs)) return kUsage;
    auto imp = app::import_grid(file, opt);
    if (!imp) {
        std::fprintf(stderr, "gwb data: %s\n", imp.error().message.c_str());
        return kInputError;
    }
    if (crs) imp->grid.crs = *crs;
    const Crs shown_crs = imp->grid.crs;
    const std::string name = v.contains("--name") ? v["--name"] : file.stem().string();
    const GridDef def = imp->grid.def;
    const std::size_t nbands = imp->grid.bands.size();
    const ObjectId id = ObjectId::generate();
    if (auto r = project.execute(add_object(project, id, ObjectValue{std::move(imp->grid)}, name)); !r) {
        std::fprintf(stderr, "gwb data: %s\n", r.error().message.c_str());
        return kFailed;
    }
    std::printf("grid %s '%s': %lld x %lld x %lld, %zu band(s), %zu blank\n", id.to_string().c_str(), name.c_str(),
                static_cast<long long>(def.nx), static_cast<long long>(def.ny), static_cast<long long>(def.nz), nbands,
                imp->blank_cells);
    if (flags.contains("--add-griddef")) {
        const ObjectId gid = ObjectId::generate();
        if (auto r = project.execute(add_object(project, gid, ObjectValue{def}, name + " grid")); !r) {
            std::fprintf(stderr, "gwb data: %s\n", r.error().message.c_str());
            return kFailed;
        }
        std::printf("grid definition %s '%s grid'\n", gid.to_string().c_str(), name.c_str());
    }
    print_crs(shown_crs);
    return flags.contains("--no-save") ? kOk : save_project(project, dir, exists);
}

// ---- set-crs (D47) -----------------------------------------------------------------------------------
int set_crs(const std::vector<std::string>& args) {
    static const std::set<std::string> keys = {"--project", "--object", "--crs"};
    static const std::set<std::string> flag_keys = {"--no-save"};
    std::map<std::string, std::string> v;
    std::set<std::string> flags;
    if (int code = kOk; !parse_options(args, keys, flag_keys, v, flags, code)) return code;
    if (!v.contains("--project") || !v.contains("--object") || !v.contains("--crs")) {
        std::fprintf(stderr, "gwb data set-crs: --project, --object and --crs are required\n");
        return kUsage;
    }
    std::optional<Crs> crs;
    if (!crs_option(v, crs)) return kUsage;
    auto p = Project::open(fs::path(v["--project"]));
    if (!p) {
        std::fprintf(stderr, "gwb: cannot open project %s: %s\n", v["--project"].c_str(), p.error().message.c_str());
        return kInputError;
    }
    Project& project = *p;
    std::optional<ObjectId> id;
    const std::string& key = v["--object"];
    if (auto parsed = ObjectId::parse(key); parsed && project.contains(*parsed)) id = parsed;
    for (auto kind : {ObjectKind::Dataset, ObjectKind::Grid})
        for (auto o : project.list(kind))
            if (!id && project.name_of(o) == key) id = o;
    if (!id) {
        std::fprintf(stderr, "gwb data: no dataset or grid '%s'\n", key.c_str());
        return kInputError;
    }
    std::optional<ObjectValue> value;
    if (const auto* d = project.get(Ref<Dataset>{*id})) {
        Dataset copy = *d;
        copy.crs = *crs;
        value = ObjectValue{std::move(copy)};
    } else if (const auto* g = project.get(Ref<Grid>{*id})) {
        Grid copy = *g;
        copy.crs = *crs;
        value = ObjectValue{std::move(copy)};
    } else {
        std::fprintf(stderr, "gwb data: '%s' is not a dataset or grid (a stack takes its inputs' CRS)\n", key.c_str());
        return kInputError;
    }
    if (auto r = project.execute(replace_object(project, *id, std::move(*value), std::nullopt, "Set CRS")); !r) {
        std::fprintf(stderr, "gwb data: %s\n", r.error().message.c_str());
        return kFailed;
    }
    std::printf("%s '%s': CRS %s\n", id->to_string().c_str(), project.name_of(*id).c_str(), crs->label().c_str());
    return flags.contains("--no-save") ? kOk : save_project(project, fs::path(v["--project"]), true);
}

}  // namespace

int data_main(const std::vector<std::string>& args) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        data_help();
        return args.empty() ? kUsage : kOk;
    }
    if (args[0] == "import-csv") return import_csv(args);
    if (args[0] == "import-vector") return import_vector(args);
    if (args[0] == "import-grid") return import_grid(args);
    if (args[0] == "set-crs") return set_crs(args);
    std::fprintf(stderr, "gwb data: unknown subcommand '%s'\n", args[0].c_str());
    data_help();
    return kUsage;
}

}  // namespace gwb
