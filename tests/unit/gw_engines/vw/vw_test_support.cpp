#include "vw_test_support.hpp"

#include "vw/io/legacy/geoeas_reader.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace gw::test_vw {

std::filesystem::path repo_root() { return std::filesystem::path(GW_REPO_ROOT); }

std::filesystem::path oracle_dir(const std::string& case_id) {
    return repo_root() / "tests" / "oracle" / "v1" / case_id;
}

Dataset load_geoeas(const std::filesystem::path& file, int x, int y, int z) {
    const auto t = ::vw::io::readGeoEas(file.string());
    Dataset ds;
    ds.name = file.filename().string();
    for (std::size_t c = 0; c < t.variableNames.size(); ++c) {
        Column col;
        col.name = t.variableNames[c];
        for (const auto& r : t.rows) col.values.push_back(r[c]);
        ds.columns.push_back(std::move(col));
    }
    if (x > 0) ds.roles[ColumnRole::X] = {static_cast<std::size_t>(x - 1)};
    if (y > 0) ds.roles[ColumnRole::Y] = {static_cast<std::size_t>(y - 1)};
    if (z > 0) ds.roles[ColumnRole::Z] = {static_cast<std::size_t>(z - 1)};
    return ds;
}

std::vector<std::vector<double>> geoeas_rows(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) throw std::runtime_error("cannot open " + file.string());
    std::string line;
    std::getline(in, line);
    std::getline(in, line);
    const int nvar = std::stoi(line);
    for (int i = 0; i < nvar; ++i) std::getline(in, line);
    std::vector<std::vector<double>> rows;
    while (std::getline(in, line)) {
        std::istringstream ss(line);
        std::vector<double> r;
        double v;
        while (ss >> v) r.push_back(v);
        if (!r.empty()) rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<std::vector<double>> plain_rows(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) throw std::runtime_error("cannot open " + file.string());
    std::vector<std::vector<double>> rows;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ss(line);
        std::vector<double> r;
        double v;
        while (ss >> v) r.push_back(v);
        if (!r.empty()) rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<GamvBlock> read_gamv(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) throw std::runtime_error("cannot open " + file.string());
    std::vector<GamvBlock> blocks;
    std::string line;
    while (std::getline(in, line)) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        std::istringstream ss(line);
        GamvLag l{};
        if (ss >> l.il >> l.dist >> l.gam >> l.np >> l.hm >> l.tm) {
            ss >> l.hv >> l.tv;
            if (blocks.empty()) throw std::runtime_error("gamv.out: lag line before a title");
            blocks.back().lags.push_back(l);
        } else {
            blocks.push_back({line, {}});
        }
    }
    return blocks;
}

bool close(double a, double b, double rel, double abs_tol) {
    return std::abs(a - b) <= std::max(rel * std::abs(b), abs_tol);
}

}  // namespace gw::test_vw
