#pragma once
// Shared helpers for the VarioWin adapter tests (WS4).

#include "gw/engines/services.hpp"
#include "gw/model/convention/convert.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace gw::test_vw {

std::filesystem::path repo_root();
std::filesystem::path oracle_dir(const std::string& case_id);   // tests/oracle/v1/<case>

// GeoEAS file -> Dataset. Columns are named as in the file; x/y/z are 1-based
// column numbers (0 = none) assigned the X/Y/Z roles.
Dataset load_geoeas(const std::filesystem::path& file, int x, int y, int z);
// All numeric rows of a GeoEAS file (header skipped).
std::vector<std::vector<double>> geoeas_rows(const std::filesystem::path& file);
// Whitespace-separated numeric rows of a headerless file (e.g. .trn).
std::vector<std::vector<double>> plain_rows(const std::filesystem::path& file);

// One gamv.out block: title + (nlag + 2) lag lines.
struct GamvLag { int il; double dist, gam; long long np; double hm, tm, hv, tv; };
struct GamvBlock { std::string title; std::vector<GamvLag> lags; };
std::vector<GamvBlock> read_gamv(const std::filesystem::path& file);

// GSLIB tolerance class: |a - b| <= max(rel * |b|, abs_tol).
bool close(double a, double b, double rel = 1e-4, double abs_tol = 1e-5);

// Test implementation of the C3 VarioWin converters (§3.4.2), installed into
// vw_adapters::variowin_converters() until WS5's converters are merged.
void install_variowin_converter_stub();
Result<convention::Converted<VariogramModel>> stub_from_variowin(const ::vw::VariogramModel&);
Result<std::vector<convention::ConversionNote>> stub_to_variowin(const VariogramModel&, ::vw::VariogramModel&, bool);

}  // namespace gw::test_vw
