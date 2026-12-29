// gw/gslib/importers.hpp — GSLIB output parsers.
#include "gw/gslib/importers.hpp"
#include "gw/model/number_text.hpp"

#include "gw/engines/gridded.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace gw::gslib::importers {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

Error bad(const fs::path& p, std::string msg) {
    return make_gw_error(ErrorCode::ParseError, kBadOutput, p.filename().generic_string() + ": " + std::move(msg));
}

Result<std::string> slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return make_gw_error(ErrorCode::FileNotFound, kBadOutput, p.generic_string() + ": output file not found");
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> out;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        auto nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        auto line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        out.push_back(line);
        pos = nl + 1;
    }
    while (!out.empty() && out.back().find_first_not_of(" \t") == std::string_view::npos) out.pop_back();
    return out;
}

std::optional<double> parse_number(std::string_view tok) {
    std::string t(tok);
    for (auto& c : t)
        if (c == 'D' || c == 'd') c = 'E';
    if (!t.empty() && t.back() == '.') t.push_back('0');   // "31." (Fortran F format)
    if (!t.empty() && t.front() == '.') t.insert(t.begin(), '0');
    if (t.size() > 1 && t[0] == '-' && t[1] == '.') t.insert(1, "0");
    double v = 0;
    const char* b = t.data();
    if (*b == '+') ++b;
    auto r = gw::text::from_chars(b, t.data() + t.size(), v);
    if (r.ec != std::errc{} || r.ptr != t.data() + t.size()) return std::nullopt;
    return v;
}

// All whitespace-separated numbers of a line; nullopt if any token is not a number.
std::optional<std::vector<double>> numbers(std::string_view line) {
    std::vector<double> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == ',')) ++i;
        if (i >= line.size()) break;
        std::size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != ',') ++j;
        auto v = parse_number(line.substr(i, j - i));
        if (!v) return std::nullopt;
        out.push_back(*v);
        i = j;
    }
    return out;
}

std::string trim(std::string_view s) {
    const auto b = s.find_first_not_of(" \t");
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(" \t");
    return std::string(s.substr(b, e - b + 1));
}

// "tail:Primary      head:Secondary     direction  1" → names and direction number.
void parse_title(std::string_view t, std::string& tail, std::string& head, int& dir) {
    auto grab = [&](std::string_view key, std::string_view stop) -> std::string {
        auto p = t.find(key);
        if (p == std::string_view::npos) return {};
        p += key.size();
        auto e = t.find(stop, p);
        return trim(t.substr(p, e == std::string_view::npos ? std::string_view::npos : e - p));
    };
    tail = grab("tail:", "head:");
    head = grab("head:", "direction");
    dir = 0;
    if (auto p = t.find("direction"); p != std::string_view::npos) {
        auto v = numbers(t.substr(p + 9));
        if (v && !v->empty()) dir = static_cast<int>(std::lround(v->front()));
    }
}

Result<std::vector<VariogramSpec>> specs_from(const json& values) {
    std::vector<VariogramSpec> out;
    if (!values.contains("variograms") || !values.at("variograms").is_array())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_values", "missing repeat group 'variograms'");
    for (const auto& it : values.at("variograms")) {
        auto num = [&](const char* k, double d) {
            if (!it.contains(k)) return d;
            const auto& v = it.at(k);
            if (v.is_number()) return v.get<double>();
            if (v.is_string()) {
                auto p = parse_number(v.get<std::string>());
                return p ? *p : d;
            }
            return d;
        };
        VariogramSpec s;
        s.tail = static_cast<int>(num("tailVar", 1));
        s.head = static_cast<int>(num("headVar", 1));
        s.ivtype = static_cast<int>(num("variogramType", 1));
        s.cutoff = num("cutoff", 0.0);
        out.push_back(s);
    }
    return out;
}

double jnum(const json& v, const char* k, double d) {
    if (!v.contains(k)) return d;
    const auto& x = v.at(k);
    return x.is_number() ? x.get<double>() : d;
}

}  // namespace

// ---- grids ------------------------------------------------------------------------------
Result<Grid> grid(const fs::path& p, const GridDef& def, std::optional<double> unest) {
    geoeas::ReadOptions o;
    if (unest) o.unest.push_back(*unest);
    o.tmax = 1.0e21;
    auto g = geoeas::read_grid(p, def, o);
    if (!g) {
        Error e = g.error();
        if (e.code != ErrorCode::FileNotFound) e.detail = std::string(kBadOutput) + ": " + e.detail;
        return e;
    }
    return g;
}

Result<GridStack> realizations(const fs::path& p, const GridDef& def, std::int64_t nreal, std::optional<double> unest,
                               const fs::path& storage) {
    geoeas::ReadOptions o;
    if (unest) o.unest.push_back(*unest);
    o.tmax = 1.0e21;
    std::error_code ec;
    if (!fs::exists(p, ec))
        return make_gw_error(ErrorCode::FileNotFound, kBadOutput, p.generic_string() + ": output file not found");
    auto s = geoeas::read_realizations(p, def, nreal, 0, storage, o);
    if (!s) {
        Error e = s.error();
        e.detail = std::string(kBadOutput) + ": " + e.detail;
        return e;
    }
    return s;
}

// ---- E18: layouts outside the GeoEAS readers ------------------------------------------------
namespace {
double missing_of(double v, std::optional<double> unest) {
    if (!std::isfinite(v) || v >= 1.0e21 || (unest && v == *unest)) return std::nan("");
    return v;
}
}  // namespace

Result<Grid> headerless_grid(const fs::path& p, const GridDef& def, const std::string& band, std::optional<double> unest) {
    if (auto v = def.validate(); !v) return v.error();
    auto text = slurp(p);
    if (!text) return text.error();
    const auto cells = static_cast<std::size_t>(def.cell_count());
    std::vector<double> vals;
    vals.reserve(cells);
    std::size_t line_no = 0;
    for (const auto line : split_lines(*text)) {
        ++line_no;
        auto nums = numbers(line);
        if (!nums)
            return bad(p, "line " + std::to_string(line_no) +
                              " is not numeric; the file has no header, one value per grid node is expected");
        for (const double v : *nums) vals.push_back(missing_of(v, unest));
    }
    if (vals.size() != cells)
        return bad(p, std::to_string(vals.size()) + " values, the grid has " + std::to_string(cells) + " nodes (" +
                          std::to_string(def.nx) + " x " + std::to_string(def.ny) + " x " + std::to_string(def.nz) + ")");
    Grid g;
    g.def = def;
    g.band_names = {band};
    g.bands.push_back(std::move(vals));
    return g;
}

GridDef stratigraphic_grid(const GridDef& xy, std::int64_t nz) {
    GridDef g = xy;
    g.nz = nz;
    g.zsiz = nz > 0 ? 1.0 / static_cast<double>(nz) : 1.0;
    g.zmn = 0.5 * g.zsiz;
    return g;
}

std::optional<std::vector<std::int64_t>> snapshot_counts(const std::vector<std::string>& console, std::int64_t nreal,
                                                         std::int64_t interval, std::int64_t max_iterations) {
    if (interval < 1 || max_iterations < 1 || nreal < 1) return std::nullopt;
    if (interval >= max_iterations) return std::vector<std::int64_t>(static_cast<std::size_t>(nreal), 1);
    constexpr std::string_view kKey = "Working on";
    std::vector<std::int64_t> iterations;   // per realization
    for (const auto& line : console) {
        const auto at = line.find(kKey);
        if (at == std::string::npos) continue;
        std::string_view rest = std::string_view(line).substr(at + kKey.size());
        const auto b = rest.find_first_not_of(' ');
        if (b == std::string_view::npos) return std::nullopt;
        rest = rest.substr(b);
        const std::string_view tok = rest.substr(0, rest.find(' '));
        std::int64_t it = 0;
        const auto r = std::from_chars(tok.data(), tok.data() + tok.size(), it);
        const bool numeric = r.ec == std::errc{} && r.ptr == tok.data() + tok.size();
        if (numeric && it == 1) iterations.push_back(0);   // a new realization
        if (iterations.empty()) return std::nullopt;
        const std::int64_t expected = iterations.back() + 1;
        // i2 format: iterations from 100 on print as "**".
        if (numeric ? it != expected : (expected < 100 || tok.find_first_not_of('*') != std::string_view::npos))
            return std::nullopt;
        iterations.back() = expected;
    }
    if (static_cast<std::int64_t>(iterations.size()) != nreal) return std::nullopt;
    std::vector<std::int64_t> counts;
    for (const std::int64_t k : iterations) {
        if (k > max_iterations) return std::nullopt;
        counts.push_back((k - 1) / interval + 1);
    }
    return counts;
}

Result<GridStack> last_snapshots(const fs::path& p, const GridDef& def, const std::vector<std::int64_t>& counts,
                                 std::optional<double> unest, const fs::path& storage) {
    if (auto v = def.validate(); !v) return v.error();
    for (const std::int64_t c : counts)
        if (c < 1) return bad(p, "every realization needs at least one snapshot");
    std::ifstream in(p, std::ios::binary);
    if (!in) return make_gw_error(ErrorCode::FileNotFound, kBadOutput, p.generic_string() + ": output file not found");
    std::string line;
    auto next_line = [&]() -> bool {
        if (!std::getline(in, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    };
    if (!next_line()) return bad(p, "empty file");
    if (!next_line()) return bad(p, "no variable count line");
    const auto nv = numbers(line);
    if (!nv || nv->empty() || nv->front() < 1 || nv->front() != std::floor(nv->front()))
        return bad(p, "line 2: expected the number of variables");
    const auto nvar = static_cast<std::size_t>(nv->front());
    for (std::size_t i = 0; i < nvar; ++i)
        if (!next_line()) return bad(p, "the header names " + std::to_string(nvar) + " variables but ends early");

    const auto cells = static_cast<std::size_t>(def.cell_count());
    const bool infer = counts.empty();
    std::int64_t blocks_expected = 0;
    for (const std::int64_t c : counts) blocks_expected += c;
    const std::int64_t nreal = infer ? 1 : static_cast<std::int64_t>(counts.size());
    auto stack = GridStack::create(def, nreal, storage);
    if (!stack) return stack.error();

    std::vector<float> buf, last;
    buf.reserve(cells);
    std::size_t col = 0;
    std::int64_t blocks = 0, real = 0, in_real = 0;
    auto expected_text = [&] {
        return infer ? std::string("a multiple of ") + std::to_string(cells)
                     : std::to_string(blocks_expected) + " snapshot(s) x " + std::to_string(cells) + " cells";
    };
    std::string tok;
    while (in >> tok) {
        const auto v = parse_number(tok);
        if (!v) return bad(p, "'" + tok + "' is not a number");
        const bool first_column = col % nvar == 0;
        ++col;
        if (!first_column) continue;
        buf.push_back(static_cast<float>(missing_of(*v, unest)));
        if (buf.size() < cells) continue;
        ++blocks;
        if (infer) {
            last.swap(buf);
        } else {
            if (real >= nreal)
                return bad(p, "more values than " + expected_text());
            if (in_real == counts[static_cast<std::size_t>(real)] - 1)
                if (auto w = stack->write(real, buf); !w) return w.error();
            if (++in_real == counts[static_cast<std::size_t>(real)]) {
                ++real;
                in_real = 0;
            }
        }
        buf.clear();
    }
    const std::size_t records = col / nvar;
    if (col % nvar != 0 || !buf.empty() || (infer ? blocks == 0 : real != nreal))
        return bad(p, std::to_string(records) + " records, expected " + expected_text());
    if (infer)
        if (auto w = stack->write(0, last); !w) return w.error();
    return stack;
}

// ---- gamv ---------------------------------------------------------------------------------
Result<Estimator> estimator_of(int ivtype) {
    switch (std::abs(ivtype)) {
        case 1: return Estimator::Semivariogram;
        case 2: return Estimator::CrossSemivariogram;
        case 3: return Estimator::Covariance;
        case 4: return Estimator::Correlogram;
        case 5: return Estimator::GeneralRelative;
        case 6: return Estimator::PairwiseRelative;
        case 7: return Estimator::Logarithmic;
        case 8: return Estimator::Madogram;
        case 9:
        case 10: return Estimator::Indicator;
        default: break;
    }
    return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_values", "unknown GSLIB variogram type " + std::to_string(ivtype));
}

Result<GamvSetup> gamv_setup(const json& values) {
    GamvSetup s;
    s.nlag = static_cast<int>(jnum(values, "nlag", 10));
    s.xlag = jnum(values, "xlag", 1.0);
    s.xltol = jnum(values, "xltol", 0.5 * s.xlag);
    s.standardized = jnum(values, "isill", 0.0) == 1.0;
    if (!values.contains("directions") || !values.at("directions").is_array())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_values", "missing repeat group 'directions'");
    for (const auto& d : values.at("directions")) {
        Direction3 dir;
        dir.azimuth = jnum(d, "azm", 0.0);
        dir.az_tol = jnum(d, "atol", 90.0);
        dir.bandh = jnum(d, "bandwh", 1e21);
        dir.dip = jnum(d, "dip", 0.0);
        dir.dip_tol = jnum(d, "dtol", 90.0);
        dir.bandv = jnum(d, "bandwd", 1e21);
        s.directions.push_back(dir);
    }
    auto v = specs_from(values);
    if (!v) return v.error();
    s.variograms = std::move(*v);
    return s;
}

Result<ExperimentalVariogram> gamv_text(std::string_view text, const GamvSetup& setup) {
    const fs::path name("gamv output");
    const auto lines = split_lines(text);
    struct Block {
        std::string title;
        std::vector<std::vector<double>> rows;
    };
    std::vector<Block> blocks;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto line = lines[i];
        if (line.find_first_not_of(" \t") == std::string_view::npos) continue;
        auto nums = numbers(line);
        if (!nums) {
            blocks.push_back(Block{std::string(line), {}});
            continue;
        }
        if (blocks.empty()) return bad(name, "data before the first title line");
        if (nums->size() < 6) return bad(name, "line " + std::to_string(i + 1) + ": expected at least 6 numbers");
        blocks.back().rows.push_back(std::move(*nums));
    }
    const std::size_t ndir = setup.directions.size();
    const std::size_t nvarg = setup.variograms.size();
    if (ndir == 0 || nvarg == 0) return bad(name, "no directions or variograms in the run parameters");
    if (blocks.size() != ndir * nvarg)
        return bad(name, std::to_string(blocks.size()) + " variogram blocks, expected " + std::to_string(ndir * nvarg));
    ExperimentalVariogram ev;
    ev.engine = ExperimentalVariogram::Engine::GslibGamv;
    ev.bin_layout = BinLayout::CentredOnMultiples;
    ev.standardized = setup.standardized;
    ev.lag_spacing = setup.xlag;
    ev.lag_tol = setup.xltol;
    ev.nlags = setup.nlag;
    for (std::size_t k = 0; k < blocks.size(); ++k) {
        const std::size_t iv = k / ndir, id = k % ndir;
        const auto& spec = setup.variograms[iv];
        auto est = estimator_of(spec.ivtype);
        if (!est) return est.error();
        DirectionalCurve c;
        c.dir = setup.directions[id];
        c.est = *est;
        c.cutoff = spec.cutoff;
        c.categorical = std::abs(spec.ivtype) == 10;
        int dir_no = 0;
        parse_title(blocks[k].title, c.tail, c.head, dir_no);
        if (dir_no != 0 && dir_no != static_cast<int>(id) + 1)
            return bad(name, "block " + std::to_string(k + 1) + " is direction " + std::to_string(dir_no) +
                                 ", expected " + std::to_string(id + 1));
        auto name_of = [&](int var, const std::string& parsed) {
            if (var >= 1 && static_cast<std::size_t>(var) <= setup.variable_names.size())
                return setup.variable_names[static_cast<std::size_t>(var - 1)];
            return parsed;
        };
        if (c.est != Estimator::Indicator) {
            c.tail = name_of(spec.tail, c.tail);
            c.head = name_of(spec.head, c.head);
        }
        // gamv counts an omnidirectional pair twice (head/tail swapped) for every
        // type but the traditional cross semivariogram (gamv.f).
        const bool omni = c.dir.az_tol >= 90.0;
        const bool halve = omni && std::abs(spec.ivtype) != 2;
        for (const auto& r : blocks[k].rows) {
            LagBin b;
            b.mean_distance = r[1];
            b.value = r[2];
            auto np = static_cast<std::int64_t>(std::llround(r[3]));
            if (halve) np = (np + 1) / 2;
            b.pairs = np;
            b.weight_sum = static_cast<double>(np);
            b.tail_mean = r[4];
            b.head_mean = r[5];
            b.tail_var = r.size() >= 8 ? r[6] : std::nan("");
            b.head_var = r.size() >= 8 ? r[7] : std::nan("");
            // gamv.f: lag il = 2 … nlag+2 is centred on xlag·(il − 2); lag 1 is h = 0 (D-04).
            const double lag_index = std::max(0.0, r[0] - 2.0);
            b.lag_center = lag_index * setup.xlag;
            // Drop empty bins and GSLIB's h = 0 bin (self pairs / coincident data).
            if (b.pairs <= 0 || b.mean_distance <= 0.0) continue;
            c.lags.push_back(b);
        }
        ev.curves.push_back(std::move(c));
    }
    return ev;
}

Result<ExperimentalVariogram> gamv(const fs::path& p, const GamvSetup& setup) {
    auto t = slurp(p);
    if (!t) return t.error();
    auto r = gamv_text(*t, setup);
    if (!r) {
        Error e = r.error();
        e.message = p.filename().generic_string() + ": " + e.message;
        return e;
    }
    return r;
}

// ---- gam ------------------------------------------------------------------------------------
Result<GamSetup> gam_setup(const json& values) {
    GamSetup s;
    s.nlag = static_cast<int>(jnum(values, "nlag", 10));
    s.xsiz = jnum(values, "xsiz", 1.0);
    s.ysiz = jnum(values, "ysiz", 1.0);
    s.zsiz = jnum(values, "zsiz", 1.0);
    s.standardized = jnum(values, "isill", 0.0) == 1.0;
    if (!values.contains("directions") || !values.at("directions").is_array())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_values", "missing repeat group 'directions'");
    for (const auto& d : values.at("directions")) {
        GamStep st;
        st.dx = static_cast<int>(jnum(d, "ixd", 1.0));
        st.dy = static_cast<int>(jnum(d, "iyd", 0.0));
        st.dz = static_cast<int>(jnum(d, "izd", 0.0));
        if (st.dx == 0 && st.dy == 0 && st.dz == 0)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_values", "gam direction (0, 0, 0)");
        s.steps.push_back(st);
    }
    auto v = specs_from(values);
    if (!v) return v.error();
    s.variograms = std::move(*v);
    return s;
}

Result<ExperimentalVariogram> gam_text(std::string_view text, const GamSetup& setup) {
    const fs::path name("gam output");
    const auto lines = split_lines(text);
    struct Block {
        std::string title;
        std::vector<std::vector<double>> rows;
    };
    std::vector<Block> blocks;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto line = lines[i];
        if (line.find_first_not_of(" \t") == std::string_view::npos) continue;
        auto nums = numbers(line);
        if (!nums) {
            blocks.push_back(Block{std::string(line), {}});
            continue;
        }
        if (blocks.empty()) return bad(name, "data before the first title line");
        if (nums->size() < 6) return bad(name, "line " + std::to_string(i + 1) + ": expected at least 6 numbers");
        blocks.back().rows.push_back(std::move(*nums));
    }
    const std::size_t ndir = setup.steps.size();
    const std::size_t nvarg = setup.variograms.size();
    if (ndir == 0 || nvarg == 0) return bad(name, "no directions or variograms in the run parameters");
    if (blocks.size() != ndir * nvarg)
        return bad(name, std::to_string(blocks.size()) + " variogram blocks, expected " + std::to_string(ndir * nvarg));
    GridDef cell;   // only the cell sizes matter for step direction and length
    cell.xsiz = setup.xsiz;
    cell.ysiz = setup.ysiz;
    cell.zsiz = setup.zsiz;
    ExperimentalVariogram ev;
    ev.engine = ExperimentalVariogram::Engine::GslibGam;
    ev.bin_layout = BinLayout::GridSteps;
    ev.standardized = setup.standardized;
    ev.nlags = setup.nlag;
    ev.lag_tol = 0.0;
    {
        const auto& s0 = setup.steps.front();
        ev.lag_spacing = engines::gridded::step_length(cell, engines::gridded::GridStep{s0.dx, s0.dy, s0.dz});
    }
    for (std::size_t k = 0; k < blocks.size(); ++k) {
        const std::size_t iv = k / ndir, id = k % ndir;   // gam.f writes variogram-major, then direction
        const auto& spec = setup.variograms[iv];
        auto est = estimator_of(spec.ivtype);
        if (!est) return est.error();
        const engines::gridded::GridStep step{setup.steps[id].dx, setup.steps[id].dy, setup.steps[id].dz};
        const double len = engines::gridded::step_length(cell, step);
        DirectionalCurve c;
        c.dir = engines::gridded::step_direction(cell, step);
        c.est = *est;
        c.cutoff = spec.cutoff;
        c.categorical = std::abs(spec.ivtype) == 10;
        int dir_no = 0;
        parse_title(blocks[k].title, c.tail, c.head, dir_no);
        if (dir_no != 0 && dir_no != static_cast<int>(id) + 1)
            return bad(name, "block " + std::to_string(k + 1) + " is direction " + std::to_string(dir_no) +
                                 ", expected " + std::to_string(id + 1));
        auto name_of = [&](int var, const std::string& parsed) {
            if (var >= 1 && static_cast<std::size_t>(var) <= setup.variable_names.size())
                return setup.variable_names[static_cast<std::size_t>(var - 1)];
            return parsed;
        };
        if (c.est != Estimator::Indicator) {
            c.tail = name_of(spec.tail, c.tail);
            c.head = name_of(spec.head, c.head);
        }
        for (const auto& r : blocks[k].rows) {
            // gam.f: lag il = 1 … nlag is il grid steps; each pair is counted once.
            LagBin b;
            const double il = r[0];
            b.lag_center = b.mean_distance = il * len;
            b.value = r[2];
            b.pairs = static_cast<std::int64_t>(std::llround(r[3]));
            b.weight_sum = static_cast<double>(b.pairs);
            b.tail_mean = r[4];
            b.head_mean = r[5];
            b.tail_var = r.size() >= 8 ? r[6] : std::nan("");
            b.head_var = r.size() >= 8 ? r[7] : std::nan("");
            if (b.pairs <= 0 || il < 1.0) continue;
            c.lags.push_back(b);
        }
        ev.curves.push_back(std::move(c));
    }
    return ev;
}

Result<ExperimentalVariogram> gam(const fs::path& p, const GamSetup& setup) {
    auto t = slurp(p);
    if (!t) return t.error();
    auto r = gam_text(*t, setup);
    if (!r) {
        Error e = r.error();
        e.message = p.filename().generic_string() + ": " + e.message;
        return e;
    }
    return r;
}

// ---- varmap ---------------------------------------------------------------------------------
Result<VarmapSetup> varmap_setup(const json& values) {
    VarmapSetup s;
    s.nxlag = static_cast<int>(jnum(values, "nxlag", 1));
    s.nylag = static_cast<int>(jnum(values, "nylag", 1));
    s.nzlag = static_cast<int>(jnum(values, "nzlag", 0));
    s.dxlag = jnum(values, "dxlag", 1.0);
    s.dylag = jnum(values, "dylag", 1.0);
    s.dzlag = jnum(values, "dzlag", 1.0);
    s.standardized = jnum(values, "isill", 0.0) == 1.0;
    auto v = specs_from(values);
    if (!v) return v.error();
    s.variograms = std::move(*v);
    return s;
}

Result<std::vector<VariogramMap>> varmap(const fs::path& p, const VarmapSetup& s) {
    geoeas::ReadOptions o;
    o.unest = {-999.0};
    auto t = geoeas::read(p, o);
    if (!t) {
        Error e = t.error();
        if (e.code != ErrorCode::FileNotFound) e.detail = std::string(kBadOutput) + ": " + e.detail;
        return e;
    }
    if (t->columns.size() < 2) return bad(p, "expected at least 2 columns (value, pairs)");
    GridDef g;
    g.nx = 2 * s.nxlag + 1;
    g.ny = 2 * s.nylag + 1;
    g.nz = 2 * s.nzlag + 1;
    g.xsiz = s.dxlag;
    g.ysiz = s.dylag;
    g.zsiz = s.dzlag > 0 ? s.dzlag : 1.0;
    g.xmn = -s.nxlag * s.dxlag;
    g.ymn = -s.nylag * s.dylag;
    g.zmn = -s.nzlag * g.zsiz;
    const auto cells = static_cast<std::size_t>(g.cell_count());
    const std::size_t nv = s.variograms.size();
    if (nv == 0 || t->rows() != cells * nv)
        return bad(p, std::to_string(t->rows()) + " rows, expected " + std::to_string(cells) + " x " + std::to_string(nv));
    std::vector<VariogramMap> out;
    for (std::size_t iv = 0; iv < nv; ++iv) {
        VariogramMap m;
        m.lag_grid = g;
        m.standardized = s.standardized;
        m.lag_spacing = s.dxlag;   // cells of one lag, nxlag per half axis (M4/D-06)
        m.nlags = s.nxlag;
        auto est = estimator_of(s.variograms[iv].ivtype);
        if (!est) return est.error();
        m.est = *est;
        auto nm = [&](int var) {
            return var >= 1 && static_cast<std::size_t>(var) <= s.variable_names.size()
                       ? s.variable_names[static_cast<std::size_t>(var - 1)]
                       : "variable " + std::to_string(var);
        };
        m.tail = nm(s.variograms[iv].tail);
        m.head = nm(s.variograms[iv].head);
        m.values.assign(t->columns[0].begin() + static_cast<std::ptrdiff_t>(iv * cells),
                        t->columns[0].begin() + static_cast<std::ptrdiff_t>((iv + 1) * cells));
        m.pairs.reserve(cells);
        for (std::size_t c = 0; c < cells; ++c) {
            const double np = t->columns[1][iv * cells + c];
            m.pairs.push_back(std::isfinite(np) ? static_cast<std::int64_t>(std::llround(np)) : 0);
            if (m.pairs.back() <= 0) m.values[c] = std::nan("");
        }
        out.push_back(std::move(m));
    }
    return out;
}

// ---- points -----------------------------------------------------------------------------------
Result<AppendedColumns> points(const fs::path& p, const std::vector<std::string>& exported, std::size_t expected_rows,
                               std::optional<double> unest) {
    geoeas::ReadOptions o;
    if (unest) o.unest.push_back(*unest);
    o.tmax = 1.0e21;
    auto t = geoeas::read(p, o);
    if (!t) {
        Error e = t.error();
        if (e.code != ErrorCode::FileNotFound) e.detail = std::string(kBadOutput) + ": " + e.detail;
        return e;
    }
    if (t->rows() != expected_rows)
        return bad(p, std::to_string(t->rows()) + " rows, the dataset has " + std::to_string(expected_rows));
    AppendedColumns out;
    std::size_t first = 0;
    if (t->names.size() > exported.size()) {
        bool match = true;
        for (std::size_t i = 0; i < exported.size() && match; ++i) match = trim(t->names[i]) == trim(exported[i]);
        if (match) {
            first = exported.size();
            out.prefix_matched = true;
        }
    }
    for (std::size_t c = first; c < t->names.size(); ++c)
        out.columns.push_back(Column{trim(t->names[c]), t->columns[c]});
    if (out.columns.empty()) return bad(p, "no new columns");
    return out;
}

// ---- cross-validation -------------------------------------------------------------------------
Result<CrossValidation> cross_validation_text(std::string_view text, const std::vector<double>& truth) {
    const fs::path name("cross-validation output");
    const auto lines = split_lines(text);
    if (lines.size() < 2) return bad(name, "no GeoEAS header");
    auto nv = numbers(lines[1]);
    if (!nv || nv->empty() || nv->front() < 7) return bad(name, "expected 7 columns (X Y Z True Estimate Variance Error)");
    const std::size_t ncol = static_cast<std::size_t>(nv->front());
    std::size_t first = 2 + ncol;
    if (lines.size() < first) return bad(name, "truncated header");
    // Values: -999 (UNEST) and Fortran overflow ('****') are "not estimated".
    auto value = [](std::string_view tok) -> std::optional<double> {
        if (!tok.empty() && tok.find_first_not_of('*') == std::string_view::npos) return std::nan("");
        auto v = parse_number(tok);
        if (!v) return std::nullopt;
        if (*v == -999.0 || std::abs(*v) >= 1.0e21) return std::nan("");
        return v;
    };
    CrossValidation cv;
    std::size_t row = 0;
    for (std::size_t i = first; i < lines.size(); ++i) {
        const auto line = lines[i];
        if (line.find_first_not_of(" \t") == std::string_view::npos) continue;
        std::vector<double> v;
        std::size_t a = 0;
        while (a < line.size()) {
            while (a < line.size() && (line[a] == ' ' || line[a] == '\t' || line[a] == ',')) ++a;
            if (a >= line.size()) break;
            std::size_t b = a;
            while (b < line.size() && line[b] != ' ' && line[b] != '\t' && line[b] != ',') ++b;
            auto x = value(line.substr(a, b - a));
            if (!x) return bad(name, "line " + std::to_string(i + 1) + ": not a number");
            v.push_back(*x);
            a = b;
        }
        if (v.size() < ncol) return bad(name, "line " + std::to_string(i + 1) + ": expected " + std::to_string(ncol) + " values");
        if (row >= truth.size()) return bad(name, "more lines than the dataset has rows (" + std::to_string(truth.size()) + ")");
        if (std::isfinite(truth[row])) {
            cv.rows.push_back(row);
            cv.true_value.push_back(truth[row]);   // exact; the file has 3 decimals
            cv.estimate.push_back(v[4]);
            cv.variance.push_back(v[5]);
        }
        ++row;
    }
    if (row != truth.size())
        return bad(name, std::to_string(row) + " lines, the dataset has " + std::to_string(truth.size()) + " rows");
    summarize(cv);
    return cv;
}

Result<CrossValidation> cross_validation(const fs::path& p, const std::vector<double>& truth) {
    auto t = slurp(p);
    if (!t) return t.error();
    auto r = cross_validation_text(*t, truth);
    if (!r) {
        Error e = r.error();
        e.message = p.filename().generic_string() + ": " + e.message;
        return e;
    }
    return r;
}

// ---- transform tables ------------------------------------------------------------------------------
Result<TransformTable> trn(const fs::path& p) {
    auto text = slurp(p);
    if (!text) return text.error();
    TransformTable t;
    t.kind = TransformTable::Kind::NormalScore;
    const auto lines = split_lines(*text);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].find_first_not_of(" \t") == std::string_view::npos) continue;
        auto v = numbers(lines[i]);
        if (!v || v->size() < 2) return bad(p, "line " + std::to_string(i + 1) + ": expected two numbers");
        t.table.emplace_back((*v)[0], (*v)[1]);
    }
    if (t.table.size() < 2) return bad(p, "a transformation table needs at least two entries");
    std::stable_sort(t.table.begin(), t.table.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    t.zmin = t.table.front().first;
    t.zmax = t.table.back().first;
    return t;
}

Result<void> write_trn(const fs::path& p, const TransformTable& t) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.stage", p.generic_string() + ": cannot write");
    // Shortest text that reads back as the same double (D-17): a re-imported
    // table back-transforms exactly like the native one.
    char buf[96];
    for (const auto& [z, y] : t.table) {
        char* e = text::write_number(buf, buf + 40, z, 0);
        *e++ = ' ';
        e = text::write_number(e, buf + sizeof buf - 2, y, 0);
        *e++ = '\n';
        out.write(buf, e - buf);
    }
    if (!out) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.stage", p.generic_string() + ": write failed");
    return {};
}

// ---- realizations as GSLIB input ---------------------------------------------------------------------
Result<void> write_realizations(const fs::path& p, const GridStack& st, double unest, const std::string& title) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.stage", p.generic_string() + ": cannot write");
    out << title << "\n1\nvalue\n";
    std::string buf;
    buf.reserve(1 << 20);
    for (std::int64_t r = 0; r < st.realizations(); ++r) {
        auto values = st.read(r);
        if (!values) return values.error();
        for (float v : *values) {
            const double d = std::isfinite(v) ? static_cast<double>(v) : unest;
            text::append_number(buf, d, 9);
            buf.push_back('\n');
        }
        if (buf.size() > (1u << 20) - 4096 || r + 1 == st.realizations()) {
            out.write(buf.data(), static_cast<std::streamsize>(buf.size()));
            buf.clear();
        }
    }
    if (!out) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.stage", p.generic_string() + ": write failed");
    return {};
}

// ---- postsim -------------------------------------------------------------------------------------------
std::vector<std::string> postsim_band_names(std::string_view program, int iout) {
    const bool v2 = program == "postsim2";
    if (!v2 && program != "postsim") return {};
    std::vector<std::string> n;
    switch (iout) {
        case 1: n = {"etype"}; break;
        case 2: n = {"prob_above", "mean_above", "mean_below"}; break;
        case 3: n = {"quantile"}; break;
        case 4: n = {"lower", "upper"}; break;
        case 5: n = v2 ? std::vector<std::string>{} : std::vector<std::string>{"etype"}; break;
        default: return {};
    }
    if (!v2 || iout == 5) n.emplace_back("variance");
    return n;
}

// ---- declus summary ---------------------------------------------------------------------------------
Result<DeclusterResult> declus_summary(const fs::path& p) {
    auto t = geoeas::read(p);
    if (!t) {
        Error e = t.error();
        if (e.code != ErrorCode::FileNotFound) e.detail = std::string(kBadOutput) + ": " + e.detail;
        return e;
    }
    if (t->columns.size() < 2 || t->rows() < 2) return bad(p, "expected cell size and declustered mean columns");
    DeclusterResult r;
    r.method = DeclusterResult::Method::GslibDeclus;
    r.naive_mean = t->columns[1][0];
    for (std::size_t i = 1; i < t->rows(); ++i) {
        r.cell_sizes.push_back(t->columns[0][i]);
        r.declustered_means.push_back(t->columns[1][i]);
    }
    return r;
}

void declus_choose_optimum(DeclusterResult& r, bool maximize, int ncell) {
    double best_size = 0.0, best_mean = r.naive_mean;
    const std::size_t n = std::min(r.cell_sizes.size(), r.declustered_means.size());
    for (std::size_t i = 0; i < n; ++i) {
        const double m = r.declustered_means[i];
        if (ncell == 1 || (maximize ? m > best_mean : m < best_mean)) {
            best_size = r.cell_sizes[i];
            best_mean = m;
        }
    }
    r.chosen_cell_size = best_size;
    r.declustered_mean = best_mean;
}

// ---- vmodel -------------------------------------------------------------------------------------------
Result<std::vector<DirectionalCurve>> vmodel(const fs::path& p) {
    auto text = slurp(p);
    if (!text) return text.error();
    std::vector<DirectionalCurve> out;
    const auto lines = split_lines(*text);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].find_first_not_of(" \t") == std::string_view::npos) continue;
        auto v = numbers(lines[i]);
        if (!v) {
            out.emplace_back();
            continue;
        }
        if (out.empty()) return bad(p, "data before the first title line");
        if (v->size() < 3) return bad(p, "line " + std::to_string(i + 1) + ": expected at least 3 numbers");
        LagBin b;
        b.lag_center = (*v)[1];
        b.mean_distance = (*v)[1];
        b.value = (*v)[2];
        b.pairs = 0;
        b.head_var = b.tail_var = std::nan("");
        out.back().lags.push_back(b);
    }
    if (out.empty()) return bad(p, "no model curves");
    for (const auto& c : out)
        if (c.lags.empty()) return bad(p, "a direction without lags");
    return out;
}

}  // namespace gw::gslib::importers
