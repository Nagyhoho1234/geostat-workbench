// gwb data import-csv — point data from a delimited text file (gw/model/csv.hpp,
// the same parser as the GUI's Data > Import CSV…).
#include "data_command.hpp"

#include "cli_parse.hpp"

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
        "    --activate              make the new dataset the active one (always done when the\n"
        "                            project has no active dataset)\n"
        "    --no-save               do not save the project\n"
        "  The project is created when DIR does not exist. Text columns are left out.");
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
                                               "--variables", "--name"};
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
    if (!flags.contains("--no-save")) {
        auto s = exists ? project.save() : project.save_as(dir);
        if (!s) {
            std::fprintf(stderr, "gwb: cannot save the project: %s\n", s.error().message.c_str());
            return kFailed;
        }
    }
    return kOk;
}

}  // namespace

int data_main(const std::vector<std::string>& args) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        data_help();
        return args.empty() ? kUsage : kOk;
    }
    if (args[0] == "import-csv") return import_csv(args);
    std::fprintf(stderr, "gwb data: unknown subcommand '%s'\n", args[0].c_str());
    data_help();
    return kUsage;
}

}  // namespace gwb
