#include "gw/app/vector_import.hpp"

#include "gw/model/utf8_path.hpp"

#if defined(GW_APP_HAVE_GS_IO)
#include "vector_codecs.hpp"
#endif
#if defined(GW_APP_HAVE_GDAL)
#include "proj_env.hpp"

#include <ogr_srs_api.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>

namespace gw::app {

bool vector_import_available() noexcept {
#if defined(GW_APP_HAVE_GS_IO) && defined(GW_APP_HAVE_GDAL)
    return true;
#else
    return false;
#endif
}

void configure_gdal_proj() {
#if defined(GW_APP_HAVE_GDAL)
    static const bool done = [] {
        if (auto dir = gs::crs::resolve_proj_data_dir()) {
            const auto u8 = dir->u8string();
            const std::string path(u8.begin(), u8.end());
            const char* paths[] = {path.c_str(), nullptr};
            OSRSetPROJSearchPaths(paths);
            // D47: gs_io's grid writer creates plain PROJ contexts, which read
            // PROJ_DATA; give them the same directory when the user set none.
            if (!std::getenv("PROJ_DATA") && !std::getenv("PROJ_LIB")) {
#if defined(_WIN32)
                (void)_putenv_s("PROJ_DATA", path.c_str());
#else
                (void)setenv("PROJ_DATA", path.c_str(), 0);
#endif
            }
        }
        return true;
    }();
    (void)done;
#endif
}

#if defined(GW_APP_HAVE_GS_IO)
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

struct FieldScan {
    std::vector<std::string> order;   // first appearance
    std::set<std::string> text;
};

void scan_fields(const gs::io::VectorFeature& f, FieldScan& s) {
    for (const auto& a : f.attributes) {
        if (std::find(s.order.begin(), s.order.end(), a.name) == s.order.end()) s.order.push_back(a.name);
        if (std::holds_alternative<std::string>(a.value)) s.text.insert(a.name);
    }
}

struct LayerScan {
    VectorLayerInfo info;
    FieldScan fields;
};

// Layers in file order (the order of first appearance among the features).
std::vector<LayerScan> scan_layers(const gs::io::VectorDataset& vd) {
    std::vector<LayerScan> layers;
    std::map<std::string, std::size_t> index;
    for (const auto& f : vd.features) {
        auto [it, added] = index.emplace(f.layer, layers.size());
        if (added) {
            layers.emplace_back();
            layers.back().info.name = f.layer;
        }
        LayerScan& l = layers[it->second];
        if (f.kind == gs::io::VectorGeomKind::Point && !f.vertices.empty()) {
            ++l.info.points;
            l.info.has_z = l.info.has_z || f.has_z;
        } else {
            ++l.info.other;
        }
        scan_fields(f, l.fields);
    }
    for (auto& l : layers)
        for (const auto& n : l.fields.order)
            (l.fields.text.contains(n) ? l.info.text_fields : l.info.numeric_fields).push_back(n);
    return layers;
}

VectorCrs crs_of(const gs::io::VectorDataset& vd) {
    VectorCrs c;
    if (vd.crs && vd.crs->has_crs()) {
        c.name = vd.crs->name.empty() ? std::string("(unnamed CRS)") : vd.crs->name;
        if (vd.crs->epsg) c.epsg = *vd.crs->epsg;
        c.wkt = vd.crs->crs_wkt2.empty() ? vd.crs->crs_wkt1_esri : vd.crs->crs_wkt2;
    }
    return c;
}

Result<gs::io::VectorDataset> read_file(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec))
        return make_gw_error(ErrorCode::FileNotFound, "gw.app.missing_input", "no file " + utf8_of(path));
    configure_gdal_proj();
    return gs::io::read_vector_file(path);
}

}  // namespace
#endif

Result<VectorFileInfo> inspect_vector(const std::filesystem::path& path) {
#if defined(GW_APP_HAVE_GS_IO)
    auto vd = read_file(path);
    if (!vd) return vd.error();
    VectorFileInfo out;
    out.format = std::string(gs::io::vector_format_name(gs::io::detect_vector_format(path)));
    for (auto& l : scan_layers(*vd)) out.layers.push_back(std::move(l.info));
    out.crs = crs_of(*vd);
    return out;
#else
    (void)path;
    return not_implemented("vector import without gs_io");
#endif
}

Result<VectorImport> import_vector_points(const std::filesystem::path& path, const VectorImportOptions& opt) {
#if defined(GW_APP_HAVE_GS_IO)
    auto vd = read_file(path);
    if (!vd) return vd.error();
    const auto layers = scan_layers(*vd);
    std::vector<const LayerScan*> point_layers;
    for (const auto& l : layers)
        if (l.info.points > 0) point_layers.push_back(&l);
    const LayerScan* layer = nullptr;
    if (!opt.layer.empty()) {
        for (const auto& l : layers)
            if (l.info.name == opt.layer) layer = &l;
        if (!layer) {
            std::string names;
            for (const auto& l : layers) names += (names.empty() ? "" : ", ") + l.info.name;
            return make_gw_error(ErrorCode::InvalidArgument, "gw.vector.no_layer",
                                 "the file has no layer '" + opt.layer + "' (layers: " + names + ")");
        }
    } else if (point_layers.empty()) {
        return make_gw_error(ErrorCode::InvalidArgument, "gw.vector.no_points",
                             "the file has no point features (lines and polygons are not imported)");
    } else if (point_layers.size() > 1) {
        std::string names;
        for (const auto* l : point_layers) names += (names.empty() ? "" : ", ") + l->info.name;
        return make_gw_error(ErrorCode::InvalidArgument, "gw.vector.layer_required",
                             "the file has several point layers; choose one of: " + names);
    } else {
        layer = point_layers.front();
    }
    if (layer->info.other > 0 || layer->info.points == 0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.vector.not_points",
                             "layer '" + layer->info.name + "' holds lines or polygons (" +
                                 std::to_string(layer->info.other) +
                                 " part(s)); only point layers are imported as data (no centroids)");

    std::vector<std::string> vars;
    if (opt.variables.empty()) {
        vars = layer->info.numeric_fields;
    } else {
        for (const auto& v : opt.variables) {
            const auto& nf = layer->info.numeric_fields;
            if (std::find(nf.begin(), nf.end(), v) == nf.end())
                return make_gw_error(ErrorCode::InvalidArgument, "gw.vector.no_field",
                                     "layer '" + layer->info.name + "' has no numeric field '" + v + "'");
            vars.push_back(v);
        }
    }

    VectorImport out;
    out.layer = layer->info.name;
    out.crs = crs_of(*vd);
    if (!out.crs.wkt.empty() || out.crs.epsg) out.dataset.crs = Crs{out.crs.name, out.crs.epsg, out.crs.wkt};   // D47
    out.text_fields = layer->info.text_fields;
    const bool z = opt.use_z && layer->info.has_z;
    Dataset& ds = out.dataset;
    if (!opt.name.empty()) ds.name = opt.name;
    else {
        ds.name = utf8_of(path.stem());
        if (layers.size() > 1) ds.name += ":" + out.layer;
    }
    ds.columns.push_back(Column{"X", {}});
    ds.columns.push_back(Column{"Y", {}});
    if (z) ds.columns.push_back(Column{"Z", {}});
    const std::size_t first_var = ds.columns.size();
    for (const auto& v : vars) {
        std::string name = v;
        const std::string l = lower(name);
        if (l == "x" || l == "y" || l == "z") name += "_attr";
        ds.columns.push_back(Column{name, {}});
    }
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    for (const auto& f : vd->features) {
        if (f.layer != out.layer) continue;
        const auto& p = f.vertices.front();
        ds.columns[0].values.push_back(p.x);
        ds.columns[1].values.push_back(p.y);
        if (z) ds.columns[2].values.push_back(f.has_z ? p.z : nan);
        for (std::size_t i = 0; i < vars.size(); ++i) {
            const auto v = f.attr_double(vars[i]);
            if (!v) ++out.missing_cells;
            ds.columns[first_var + i].values.push_back(v ? *v : nan);
        }
    }
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    if (z) ds.roles[ColumnRole::Z] = {2};
    std::vector<std::size_t> var_idx;
    for (std::size_t i = 0; i < vars.size(); ++i) var_idx.push_back(first_var + i);
    if (!var_idx.empty()) ds.roles[ColumnRole::Variable] = std::move(var_idx);
    return out;
#else
    (void)path;
    (void)opt;
    return not_implemented("vector import without gs_io");
#endif
}

}  // namespace gw::app
