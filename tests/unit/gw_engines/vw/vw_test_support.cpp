#include "vw_test_support.hpp"

#include "vw_adapters.hpp"

#include "vw/io/legacy/geoeas_reader.hpp"
#include "vw/types/variogram_model.hpp"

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

// ---- converter stub (docs/plan.md §3.4.2) -------------------------------------------
namespace {
constexpr double kSqrt3 = 1.7320508075688772;

double wrap360(double a) {
    a = std::fmod(a, 360.0);
    return a < 0.0 ? a + 360.0 : a;
}
}  // namespace

Result<convention::Converted<VariogramModel>> stub_from_variowin(const ::vw::VariogramModel& v) {
    convention::Converted<VariogramModel> out;
    out.value.nugget_micro = v.nugget();
    for (const auto& s : v.structures()) {
        Structure u;
        u.sill = s.sill;
        if (s.type == ::vw::ModelType::Power) {
            u.type = StructureType::Power;
            u.length = 1.0;
            u.power = s.rangeMajor;
        } else {
            u.type = s.type == ::vw::ModelType::Spherical     ? StructureType::Spherical
                     : s.type == ::vw::ModelType::Exponential ? StructureType::Exponential
                                                              : StructureType::Gaussian;
            const double a = s.rangeMajor;
            u.length = u.type == StructureType::Spherical     ? a
                       : u.type == StructureType::Exponential ? a / 3.0
                                                              : a / kSqrt3;
            u.aniso.azimuth = wrap360(90.0 - s.angleDeg);
            u.aniso.dip = s.ang2;
            u.aniso.plunge = s.ang3;
            u.aniso.anis1 = s.rangeMinor / a;
            u.aniso.anis2 = s.rangeVert / a;
        }
        out.value.structures.push_back(u);
    }
    return out;
}

Result<std::vector<convention::ConversionNote>> stub_to_variowin(const VariogramModel& m, ::vw::VariogramModel& out,
                                                                 bool) {
    if (m.nugget_error > 0.0)
        return make_gw_error(ErrorCode::InvalidArgument, convention::kErrorNugget, "error nugget");
    ::vw::VariogramModel v;
    v.setNugget(m.nugget_micro);
    for (const auto& s : m.structures) {
        ::vw::NestedStructure n;
        n.sill = s.sill;
        switch (s.type) {
            case StructureType::Spherical: n.type = ::vw::ModelType::Spherical; n.rangeMajor = s.length; break;
            case StructureType::Exponential: n.type = ::vw::ModelType::Exponential; n.rangeMajor = 3.0 * s.length; break;
            case StructureType::Gaussian: n.type = ::vw::ModelType::Gaussian; n.rangeMajor = kSqrt3 * s.length; break;
            case StructureType::Power: n.type = ::vw::ModelType::Power; n.rangeMajor = s.power; break;
            default:
                return make_gw_error(ErrorCode::InvalidArgument, convention::kUnsupportedType, "type");
        }
        if (n.type == ::vw::ModelType::Power) {
            n.rangeMinor = n.rangeVert = n.rangeMajor;
        } else {
            n.rangeMinor = n.rangeMajor * s.aniso.anis1;
            n.rangeVert = n.rangeMajor * s.aniso.anis2;
            n.angleDeg = wrap360(90.0 - s.aniso.azimuth);
            n.ang2 = s.aniso.dip;
            n.ang3 = s.aniso.plunge;
        }
        v.addStructure(n);
    }
    out = v;
    return std::vector<convention::ConversionNote>{};
}

void install_variowin_converter_stub() {
    auto& c = engines::vw_adapters::variowin_converters();
    c.from = &stub_from_variowin;
    c.to = &stub_to_variowin;
}

}  // namespace gw::test_vw
