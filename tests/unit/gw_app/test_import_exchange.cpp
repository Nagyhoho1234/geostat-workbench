// Leftovers round (import): grid import (review D-10), vector point import
// through GDAL/OGR (E-G-10, E-D-3) and band metadata on grids (review M3).
#include "gw/app/grid_export.hpp"
#include "gw/app/grid_import.hpp"
#include "gw/app/native_ops.hpp"
#include "gw/app/services.hpp"
#include "gw/app/vector_import.hpp"
#include "gw/model/persistence.hpp"

#if defined(GW_TEST_HAVE_GDAL)
#include <gdal.h>
#include <ogr_api.h>
#include <ogr_srs_api.h>
#endif

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

using Catch::Approx;
using namespace gw;
namespace fs = std::filesystem;

namespace {

fs::path fresh_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

Grid sample_grid(std::int64_t nx, std::int64_t ny) {
    Grid g;
    g.def.nx = nx;
    g.def.ny = ny;
    g.def.xmn = 100.5;
    g.def.ymn = 200.25;
    g.def.xsiz = 2.0;
    g.def.ysiz = 2.0;
    g.band_names = {"estimate"};
    std::vector<double> b;
    for (std::int64_t i = 0; i < nx * ny; ++i) b.push_back(1.5 + 0.25 * static_cast<double>(i));
    g.bands = {b};
    return g;
}

void write_text(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
}

}  // namespace

// ---- grid import (D-10) ----------------------------------------------------------------------------
TEST_CASE("grid import: round trip with grid export for every format", "[gw_app][import][grid]") {
    const fs::path dir = fresh_dir("gw_app_import_grid_test");
    Grid g = sample_grid(5, 4);
    g.bands[0][7] = std::nan("");
    for (const char* name : {"g.grd", "g.asc", "g.tif", "g.vtk"}) {
        INFO(name);
        const auto f = app::export_format_for(name).value();
        if (!app::export_format_available(f)) continue;
        REQUIRE(app::export_grid(g, dir / name).has_value());
        auto back = app::import_grid(dir / name);
        INFO((back ? std::string() : back.error().message));
        REQUIRE(back.has_value());
        CHECK(back->format == f);
        const Grid& h = back->grid;
        CHECK(h.def.nx == 5);
        CHECK(h.def.ny == 4);
        CHECK(h.def.nz == 1);
        CHECK(h.def.xmn == Approx(100.5));
        CHECK(h.def.ymn == Approx(200.25));
        CHECK(h.def.xsiz == Approx(2.0));
        CHECK(h.def.ysiz == Approx(2.0));
        REQUIRE(h.band_names == std::vector<std::string>{"value"});
        // gs_io's VTK writer stores blanks as 0 (legacy VTK has no no-data value).
        const bool vtk = f == app::GridExportFormat::Vtk;
        CHECK(std::isnan(h.bands[0][7]) == !vtk);
        CHECK(back->blank_cells == (vtk ? 0u : 1u));
        for (std::size_t i = 0; i < h.bands[0].size(); ++i)
            if (i != 7) CHECK(h.bands[0][i] == Approx(g.bands[0][i]).epsilon(1e-6));   // GeoTIFF/VTK may be float32
        CHECK(h.band_note("value").find(std::string("imported from ") + name) != std::string_view::npos);
    }
    // GeoEAS: every band, geometry from the given GridDef.
    g.band_names = {"estimate"};
    REQUIRE(app::export_grid(g, dir / "g.dat").has_value());
    CHECK(app::import_grid(dir / "g.dat").error().message.find("grid definition") != std::string::npos);
    app::GridImportOptions opt;
    opt.geoeas_def = g.def;
    auto ge = app::import_grid(dir / "g.dat", opt);
    REQUIRE(ge.has_value());
    CHECK(ge->grid.def == g.def);
    CHECK(ge->grid.band_names == std::vector<std::string>{"estimate"});
    CHECK(ge->grid.bands[0][3] == Approx(g.bands[0][3]));
    // Unknown extension; a missing file.
    CHECK(app::import_grid(dir / "g.xyz").error().message.find("unknown grid format") != std::string::npos);
    if (app::import_format_available(app::GridExportFormat::SurferGrd))
        CHECK_FALSE(app::import_grid(dir / "missing.grd").has_value());
    fs::remove_all(dir);
}

TEST_CASE("grid import: a one-column profile keeps its cell size (D-10)", "[gw_app][import][grid]") {
    if (!app::import_format_available(app::GridExportFormat::SurferGrd)) SKIP("no Surfer support in this build");
    const fs::path dir = fresh_dir("gw_app_import_profile_test");
    Grid g = sample_grid(1, 6);
    g.def.xsiz = g.def.ysiz = 3.0;
    REQUIRE(app::export_grid(g, dir / "p.grd").has_value());
    app::GridImportOptions opt;
    opt.band = "z";
    auto back = app::import_grid(dir / "p.grd", opt);
    REQUIRE(back.has_value());
    CHECK(back->grid.def.nx == 1);
    CHECK(back->grid.def.ny == 6);
    CHECK(back->grid.def.xsiz == Approx(3.0));
    CHECK(back->grid.def.ysiz == Approx(3.0));
    CHECK(back->grid.band_names == std::vector<std::string>{"z"});
    fs::remove_all(dir);
}

// ---- vector import (E-G-10) ------------------------------------------------------------------------
TEST_CASE("vector import: GeoJSON points with numeric, text and unset fields", "[gw_app][import][vector]") {
    if (!app::vector_import_available()) SKIP("no GDAL in this build");
    const fs::path dir = fresh_dir("gw_app_import_vector_test");
    write_text(dir / "wells.geojson", R"({"type":"FeatureCollection","features":[
{"type":"Feature","properties":{"id":"W1","au":1.5,"n":3},"geometry":{"type":"Point","coordinates":[100.5,200.0,5.0]}},
{"type":"Feature","properties":{"id":"W2","au":null,"n":4},"geometry":{"type":"Point","coordinates":[110.0,210.0,6.0]}},
{"type":"Feature","properties":{"id":"W3","au":0.25,"n":5},"geometry":{"type":"MultiPoint","coordinates":[[120.0,220.0,7.0],[121.0,221.0,8.0]]}}
]})");
    auto info = app::inspect_vector(dir / "wells.geojson");
    REQUIRE(info.has_value());
    REQUIRE(info->layers.size() == 1);
    CHECK(info->layers[0].points == 4);
    CHECK(info->layers[0].has_z);
    CHECK(info->layers[0].text_fields == std::vector<std::string>{"id"});

    auto imp = app::import_vector_points(dir / "wells.geojson");
    INFO((imp ? std::string() : imp.error().message));
    REQUIRE(imp.has_value());
    const Dataset& ds = imp->dataset;
    CHECK(ds.name == "wells");
    CHECK(ds.is3d());
    REQUIRE(ds.row_count() == 4);   // the multi-point gives two rows
    CHECK(ds.columns[0].name == "X");
    CHECK(ds.columns[0].values[0] == Approx(100.5));
    CHECK(ds.columns[2].values[3] == Approx(8.0));
    REQUIRE(ds.column("au"));
    CHECK(std::isnan(ds.column("au")->values[1]));
    CHECK(ds.column("au")->values[3] == Approx(0.25));   // attributes copied to every part
    CHECK(ds.column("n")->values[2] == Approx(5.0));
    CHECK_FALSE(ds.column("id"));
    CHECK(imp->text_fields == std::vector<std::string>{"id"});
    CHECK(imp->missing_cells == 1);
    CHECK(ds.roles.at(ColumnRole::Variable).size() == 2);

    app::VectorImportOptions o;
    o.use_z = false;
    o.variables = {"n"};
    o.name = "flat";
    auto flat = app::import_vector_points(dir / "wells.geojson", o);
    REQUIRE(flat.has_value());
    CHECK_FALSE(flat->dataset.is3d());
    CHECK(flat->dataset.columns.size() == 3);
    CHECK(flat->dataset.name == "flat");
    o.variables = {"id"};
    CHECK(app::import_vector_points(dir / "wells.geojson", o).error().message.find("no numeric field") !=
          std::string::npos);

    // Polygons are refused, not turned into centroids.
    write_text(dir / "zones.geojson", R"({"type":"FeatureCollection","features":[
{"type":"Feature","properties":{"k":1},"geometry":{"type":"Polygon","coordinates":[[[0,0],[1,0],[1,1],[0,0]]]}}
]})");
    auto poly = app::import_vector_points(dir / "zones.geojson");
    REQUIRE_FALSE(poly.has_value());
    CHECK(poly.error().message.find("no point features") != std::string::npos);
    o = {};
    o.layer = "zones";
    CHECK(app::import_vector_points(dir / "zones.geojson", o).error().message.find("lines or polygons") !=
          std::string::npos);
    CHECK_FALSE(app::import_vector_points(dir / "missing.geojson").has_value());
    fs::remove_all(dir);
}

#if defined(GW_TEST_HAVE_GDAL)
namespace {
// A GeoPackage with two point layers (one 3D) and a polygon layer, CRS EPSG:23700.
void make_gpkg(const fs::path& path) {
    GDALAllRegister();
    app::configure_gdal_proj();   // EPSG lookup through proj.db
    GDALDriverH drv = GDALGetDriverByName("GPKG");
    REQUIRE(drv);
    GDALDatasetH ds = GDALCreate(drv, path.string().c_str(), 0, 0, 0, GDT_Unknown, nullptr);
    REQUIRE(ds);
    OGRSpatialReferenceH srs = OSRNewSpatialReference(nullptr);
    OSRImportFromEPSG(srs, 23700);
    auto add_layer = [&](const char* name, OGRwkbGeometryType type) {
        OGRLayerH l = GDALDatasetCreateLayer(ds, name, srs, type, nullptr);
        REQUIRE(l);
        OGRFieldDefnH fd = OGR_Fld_Create("grade", OFTReal);
        OGR_L_CreateField(l, fd, TRUE);
        OGR_Fld_Destroy(fd);
        return l;
    };
    auto add_feature = [](OGRLayerH l, OGRGeometryH g, double grade) {
        OGRFeatureH f = OGR_F_Create(OGR_L_GetLayerDefn(l));
        OGR_F_SetFieldDouble(f, 0, grade);
        OGR_F_SetGeometryDirectly(f, g);
        REQUIRE(OGR_L_CreateFeature(l, f) == OGRERR_NONE);
        OGR_F_Destroy(f);
    };
    OGRLayerH wells = add_layer("wells", wkbPoint25D);
    for (int i = 0; i < 3; ++i) {
        OGRGeometryH p = OGR_G_CreateGeometry(wkbPoint25D);
        OGR_G_SetPoint(p, 0, 650000.0 + i, 240000.0 + i, 100.0 + i);
        add_feature(wells, p, 1.0 + i);
    }
    OGRLayerH springs = add_layer("springs", wkbPoint);
    for (int i = 0; i < 2; ++i) {
        OGRGeometryH p = OGR_G_CreateGeometry(wkbPoint);
        OGR_G_SetPoint_2D(p, 0, 651000.0 + i, 241000.0);
        add_feature(springs, p, 9.0);
    }
    OGRLayerH zones = add_layer("zones", wkbPolygon);
    OGRGeometryH ring = OGR_G_CreateGeometry(wkbLinearRing);
    OGR_G_AddPoint_2D(ring, 0, 0);
    OGR_G_AddPoint_2D(ring, 1, 0);
    OGR_G_AddPoint_2D(ring, 1, 1);
    OGR_G_AddPoint_2D(ring, 0, 0);
    OGRGeometryH poly = OGR_G_CreateGeometry(wkbPolygon);
    OGR_G_AddGeometryDirectly(poly, ring);
    add_feature(zones, poly, 0.0);
    OSRDestroySpatialReference(srs);
    GDALClose(ds);
}
}  // namespace

TEST_CASE("vector import: GeoPackage layer choice and CRS", "[gw_app][import][vector]") {
    const fs::path dir = fresh_dir("gw_app_import_gpkg_test");
    const fs::path gpkg = dir / "site.gpkg";
    make_gpkg(gpkg);
    auto info = app::inspect_vector(gpkg);
    INFO((info ? std::string() : info.error().message));
    REQUIRE(info.has_value());
    REQUIRE(info->layers.size() == 3);
    CHECK(info->crs.epsg == 23700);
    auto none = app::import_vector_points(gpkg);
    REQUIRE_FALSE(none.has_value());
    CHECK(none.error().message.find("wells, springs") != std::string::npos);
    app::VectorImportOptions o;
    o.layer = "wells";
    auto w = app::import_vector_points(gpkg, o);
    REQUIRE(w.has_value());
    CHECK(w->dataset.name == "site:wells");
    CHECK(w->dataset.row_count() == 3);
    CHECK(w->dataset.is3d());
    CHECK(w->dataset.column("grade")->values[2] == Approx(3.0));
    CHECK(w->crs.epsg == 23700);
    CHECK_FALSE(w->crs.name.empty());
    o.layer = "springs";
    auto s = app::import_vector_points(gpkg, o);
    REQUIRE(s.has_value());
    CHECK_FALSE(s->dataset.is3d());
    CHECK(s->dataset.row_count() == 2);
    o.layer = "zones";
    CHECK(app::import_vector_points(gpkg, o).error().message.find("lines or polygons") != std::string::npos);
    o.layer = "nope";
    CHECK(app::import_vector_points(gpkg, o).error().message.find("no layer 'nope'") != std::string::npos);
    fs::remove_all(dir);
}
#endif

// ---- band metadata (M3) ---------------------------------------------------------------------------
TEST_CASE("band notes: kriging records the convention on the variance band; .gwgrid round trip",
          "[gw_app][grid][m3]") {
    Project p;
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    app::Executor exec = [&p](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
    Dataset d;
    d.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < 40; ++i) {
        x.values.push_back((i * 37 % 41) * 1.0);
        y.values.push_back((i * 17 % 43) * 1.0);
        v.values.push_back(1.0 + std::sin(0.3 * i));
    }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    const ObjectId ds = ObjectId::generate(), mid = ObjectId::generate(), gid = ObjectId::generate();
    REQUIRE(p.execute(add_object(p, ds, ObjectValue{d}, "pts")).has_value());
    VariogramModel m;
    m.nugget_error = 0.2;
    Structure st;
    st.type = StructureType::Spherical;
    st.sill = 1.0;
    st.length = 20.0;
    m.structures = {st};
    REQUIRE(p.execute(add_object(p, mid, ObjectValue{m}, "m")).has_value());
    GridDef g;
    g.nx = g.ny = 5;
    g.xsiz = g.ysiz = 8.0;
    REQUIRE(p.execute(add_object(p, gid, ObjectValue{g}, "g")).has_value());
    app::KrigeJob job;
    job.dataset = ds;
    job.model = mid;
    job.grid = gid;
    job.variable = "v";
    job.params.search.max_data = 12;
    app::fill_search_from_model(job.params.search, m);
    JobContext ctx;
    auto surfer = app::commit_native(p, job.service, app::prepare_krige(p, reg, job, ctx), exec);
    REQUIRE(surfer.ok);
    job.params.variance_includes_error_nugget = false;
    auto nf = app::commit_native(p, job.service, app::prepare_krige(p, reg, job, ctx), exec);
    REQUIRE(nf.ok);
    const Grid* a = p.get(Ref<Grid>{surfer.outputs.front()});
    const Grid* b = p.get(Ref<Grid>{nf.outputs.front()});
    CHECK(a->band_note("estimate").empty());
    CHECK(a->band_note("variance").find("Surfer") != std::string_view::npos);
    CHECK(b->band_note("variance").find("noise-free") != std::string_view::npos);

    // Saved in the .gwgrid header and read back; a file without notes still loads.
    const fs::path dir = fresh_dir("gw_app_band_notes_test");
    REQUIRE(p.save_as(dir / "p.gwproj").has_value());
    auto q = Project::open(dir / "p.gwproj");
    REQUIRE(q.has_value());
    const Grid* a2 = q->get(Ref<Grid>{surfer.outputs.front()});
    REQUIRE(a2);
    CHECK(a2->band_notes == a->band_notes);
    Grid plain = *a;
    plain.band_notes.clear();
    REQUIRE(persistence::write_gwgrid(dir / "plain.gwgrid", plain).has_value());
    auto back = persistence::read_gwgrid(dir / "plain.gwgrid");
    REQUIRE(back.has_value());
    CHECK(back->band_notes.empty());
    CHECK(back->band_names == a->band_names);
    fs::remove_all(dir);
}
