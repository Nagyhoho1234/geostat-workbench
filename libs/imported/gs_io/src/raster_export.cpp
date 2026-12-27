// =============================================================================
//  gs_io/raster_export.cpp — Raster Exporter, Color Quantization (1/4/8-bit
//  dither / popularity / median-cut 555 / 666 / 888) & Georeferencing Sidecars
//  (Task T-026, Spec Ch. 32)
// =============================================================================

#include "raster_export.hpp"

#ifndef GS_IO_HAS_GDAL
#define GS_IO_HAS_GDAL 0
#endif

#if GS_IO_HAS_GDAL
#include <gdal.h>
#include <ogr_srs_api.h>
#include <cpl_conv.h>
#include <cpl_string.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <numeric>
#include <sstream>
#include <unordered_map>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace gs::io {

using gs::core::BBox2D;
using gs::core::ColorRGBA;
using gs::core::ErrorCode;
using gs::core::Result;

namespace {

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

#if GS_IO_HAS_GDAL
void ensure_gdal_all_registered() {
    static std::once_flag once;
    std::call_once(once, [] { GDALAllRegister(); });
}
#endif

[[nodiscard]] std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

[[nodiscard]] std::size_t max_colors_for_depth(ColorDepth d) noexcept {
    switch (d) {
        case ColorDepth::Bit1: return 2;
        case ColorDepth::Bit4: return 16;
        case ColorDepth::Bit8: return 256;
        default: return 256;
    }
}

[[nodiscard]] int bits_per_channel_for_method(QuantizeMethod m) noexcept {
    switch (m) {
        case QuantizeMethod::MedianCut555: return 5;
        case QuantizeMethod::MedianCut666: return 6;
        case QuantizeMethod::MedianCut888: return 8;
        case QuantizeMethod::Popularity:   return 6;
        case QuantizeMethod::Threshold:    return 8;
    }
    return 8;
}

struct HistBin {
    uint8_t r{0}, g{0}, b{0};
    uint64_t count{0};
    uint64_t sum_r{0}, sum_g{0}, sum_b{0};
};

// Build RGB histogram quantized to `bits` bits per channel (5, 6, or 8).
[[nodiscard]] std::vector<HistBin> build_histogram(std::span<const uint8_t> rgba,
                                                   std::size_t pixel_count,
                                                   int bits) {
    const int shift = 8 - bits;
    std::unordered_map<uint32_t, HistBin> bins;
    bins.reserve(std::min<std::size_t>(pixel_count, 65536));
    for (std::size_t i = 0; i < pixel_count; ++i) {
        const uint8_t r = rgba[i * 4 + 0];
        const uint8_t g = rgba[i * 4 + 1];
        const uint8_t b = rgba[i * 4 + 2];
        const uint32_t qr = static_cast<uint32_t>(r >> shift);
        const uint32_t qg = static_cast<uint32_t>(g >> shift);
        const uint32_t qb = static_cast<uint32_t>(b >> shift);
        const uint32_t key = (qr << (2 * bits)) | (qg << bits) | qb;
        auto& h = bins[key];
        if (h.count == 0) {
            h.r = static_cast<uint8_t>((qr << shift) | (shift > 0 ? (1u << (shift - 1)) : 0u));
            h.g = static_cast<uint8_t>((qg << shift) | (shift > 0 ? (1u << (shift - 1)) : 0u));
            h.b = static_cast<uint8_t>((qb << shift) | (shift > 0 ? (1u << (shift - 1)) : 0u));
        }
        ++h.count;
        h.sum_r += r;
        h.sum_g += g;
        h.sum_b += b;
    }
    std::vector<HistBin> out;
    out.reserve(bins.size());
    for (auto& [k, v] : bins) out.push_back(v);
    return out;
}

[[nodiscard]] std::vector<ColorRGBA> palette_popularity(std::vector<HistBin>& bins, std::size_t k) {
    std::sort(bins.begin(), bins.end(), [](const HistBin& a, const HistBin& b) {
        if (a.count != b.count) return a.count > b.count;
        if (a.r != b.r) return a.r < b.r;
        if (a.g != b.g) return a.g < b.g;
        return a.b < b.b;
    });
    const std::size_t take = std::min(k, bins.size());
    std::vector<ColorRGBA> pal;
    pal.reserve(take);
    for (std::size_t i = 0; i < take; ++i) {
        const auto& h = bins[i];
        pal.push_back(ColorRGBA{
            static_cast<uint8_t>(h.sum_r / h.count),
            static_cast<uint8_t>(h.sum_g / h.count),
            static_cast<uint8_t>(h.sum_b / h.count),
            255,
        });
    }
    if (pal.empty()) pal.push_back(ColorRGBA{0, 0, 0, 255});
    return pal;
}

struct ColorBox {
    std::size_t begin{0};
    std::size_t end{0};
    uint8_t rmin{255}, rmax{0};
    uint8_t gmin{255}, gmax{0};
    uint8_t bmin{255}, bmax{0};
    uint64_t pop{0};

    void recompute(const std::vector<HistBin>& bins) {
        rmin = gmin = bmin = 255;
        rmax = gmax = bmax = 0;
        pop = 0;
        for (std::size_t i = begin; i < end; ++i) {
            const auto& h = bins[i];
            rmin = std::min(rmin, h.r); rmax = std::max(rmax, h.r);
            gmin = std::min(gmin, h.g); gmax = std::max(gmax, h.g);
            bmin = std::min(bmin, h.b); bmax = std::max(bmax, h.b);
            pop += h.count;
        }
    }
    [[nodiscard]] int longest_axis() const noexcept {
        const int dr = int(rmax) - int(rmin);
        const int dg = int(gmax) - int(gmin);
        const int db = int(bmax) - int(bmin);
        if (dg >= dr && dg >= db) return 1;
        if (dr >= dg && dr >= db) return 0;
        return 2;
    }
    [[nodiscard]] int max_span() const noexcept {
        return std::max({int(rmax) - int(rmin), int(gmax) - int(gmin), int(bmax) - int(bmin)});
    }
};

[[nodiscard]] std::vector<ColorRGBA> palette_median_cut(std::vector<HistBin>& bins, std::size_t k) {
    if (bins.empty()) return {ColorRGBA{0, 0, 0, 255}};
    if (bins.size() <= k) {
        return palette_popularity(bins, k);
    }

    std::vector<ColorBox> boxes;
    boxes.reserve(k);
    ColorBox root{0, bins.size()};
    root.recompute(bins);
    boxes.push_back(root);

    while (boxes.size() < k) {
        // Pick splittable box with largest (population * max_span)
        std::size_t best_idx = boxes.size();
        uint64_t best_score = 0;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            if (boxes[i].end - boxes[i].begin < 2) continue;
            const uint64_t span = static_cast<uint64_t>(std::max(1, boxes[i].max_span()));
            const uint64_t score = boxes[i].pop * span;
            if (score > best_score) {
                best_score = score;
                best_idx = i;
            }
        }
        if (best_idx == boxes.size()) break;

        ColorBox box = boxes[best_idx];
        const int axis = box.longest_axis();
        std::sort(bins.begin() + static_cast<std::ptrdiff_t>(box.begin),
                  bins.begin() + static_cast<std::ptrdiff_t>(box.end),
                  [axis](const HistBin& a, const HistBin& b) {
                      if (axis == 0) return a.r < b.r;
                      if (axis == 1) return a.g < b.g;
                      return a.b < b.b;
                  });

        const uint64_t half_pop = box.pop / 2;
        uint64_t acc = 0;
        std::size_t mid = box.begin + 1;
        for (std::size_t i = box.begin; i + 1 < box.end; ++i) {
            acc += bins[i].count;
            if (acc >= half_pop) {
                mid = i + 1;
                break;
            }
        }
        if (mid <= box.begin) mid = box.begin + 1;
        if (mid >= box.end) mid = box.end - 1;

        ColorBox left{box.begin, mid};
        ColorBox right{mid, box.end};
        left.recompute(bins);
        right.recompute(bins);
        boxes[best_idx] = left;
        boxes.push_back(right);
    }

    std::vector<ColorRGBA> pal;
    pal.reserve(boxes.size());
    for (const auto& box : boxes) {
        uint64_t sr = 0, sg = 0, sb = 0, cnt = 0;
        for (std::size_t i = box.begin; i < box.end; ++i) {
            sr += bins[i].sum_r;
            sg += bins[i].sum_g;
            sb += bins[i].sum_b;
            cnt += bins[i].count;
        }
        if (cnt > 0) {
            pal.push_back(ColorRGBA{
                static_cast<uint8_t>(sr / cnt),
                static_cast<uint8_t>(sg / cnt),
                static_cast<uint8_t>(sb / cnt),
                255,
            });
        }
    }
    return pal;
}

[[nodiscard]] uint8_t nearest_palette_index(const std::vector<ColorRGBA>& pal,
                                            double r, double g, double b) noexcept {
    uint8_t best = 0;
    double best_d2 = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < pal.size(); ++i) {
        const double dr = r - static_cast<double>(pal[i].r);
        const double dg = g - static_cast<double>(pal[i].g);
        const double db = b - static_cast<double>(pal[i].b);
        const double d2 = dr * dr + dg * dg + db * db;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = static_cast<uint8_t>(i);
        }
    }
    return best;
}

[[nodiscard]] Result<void> write_text_file(const std::filesystem::path& p, const std::string& content) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return gs::core::make_error(ErrorCode::FileNotFound,
                                    "failed to open file for writing", path_to_utf8(p));
    }
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    if (!ofs.good()) {
        return gs::core::make_error(ErrorCode::ParseError,
                                    "failed writing file", path_to_utf8(p));
    }
    return {};
}

// IEEE 802.3 CRC-32 for PNG chunks.
[[nodiscard]] uint32_t png_crc32(const uint8_t* data, std::size_t len) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

void put_be32(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

[[nodiscard]] uint32_t get_be32(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

// Writes or updates the PNG pHYs chunk (pixels per meter) right after IHDR.
void write_png_dpi_metadata(const std::filesystem::path& path, double dpi_x, double dpi_y) {
    if (!(dpi_x > 0.0) || !(dpi_y > 0.0)) return;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)),
                               std::istreambuf_iterator<char>());
    ifs.close();
    static constexpr uint8_t kPngSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes.size() < 33 || std::memcmp(bytes.data(), kPngSig, 8) != 0) return;

    const uint32_t ppm_x = static_cast<uint32_t>(std::max<long long>(1, std::llround(dpi_x / 0.0254)));
    const uint32_t ppm_y = static_cast<uint32_t>(std::max<long long>(1, std::llround(dpi_y / 0.0254)));
    std::array<uint8_t, 21> phys{};
    put_be32(phys.data(), 9u);
    phys[4] = 'p'; phys[5] = 'H'; phys[6] = 'Y'; phys[7] = 's';
    put_be32(phys.data() + 8, ppm_x);
    put_be32(phys.data() + 12, ppm_y);
    phys[16] = 1u;  // unit = meter
    put_be32(phys.data() + 17, png_crc32(phys.data() + 4, 13));

    // Scan chunks starting after 8-byte signature.
    std::size_t pos = 8;
    std::size_t ihdr_end = 0;
    while (pos + 12 <= bytes.size()) {
        const uint32_t clen = get_be32(bytes.data() + pos);
        const std::size_t next = pos + 12u + static_cast<std::size_t>(clen);
        if (next > bytes.size()) return;
        if (std::memcmp(bytes.data() + pos + 4, "IHDR", 4) == 0) {
            ihdr_end = next;
        } else if (std::memcmp(bytes.data() + pos + 4, "pHYs", 4) == 0 && clen == 9) {
            std::memcpy(bytes.data() + pos, phys.data(), phys.size());
            std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
            if (ofs) ofs.write(reinterpret_cast<const char*>(bytes.data()),
                               static_cast<std::streamsize>(bytes.size()));
            return;
        } else if (std::memcmp(bytes.data() + pos + 4, "IDAT", 4) == 0) {
            break;
        }
        pos = next;
    }
    if (ihdr_end == 0) return;
    bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(ihdr_end), phys.begin(), phys.end());
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (ofs) ofs.write(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
}

// Writes or updates the JPEG JFIF APP0 DPI density fields (units=1 -> DPI).
void write_jpeg_dpi_metadata(const std::filesystem::path& path, double dpi_x, double dpi_y) {
    if (!(dpi_x > 0.0) || !(dpi_y > 0.0)) return;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)),
                               std::istreambuf_iterator<char>());
    ifs.close();
    if (bytes.size() < 20 || bytes[0] != 0xFF || bytes[1] != 0xD8) return;

    const uint16_t dx = static_cast<uint16_t>(std::clamp<long long>(std::llround(dpi_x), 1, 65535));
    const uint16_t dy = static_cast<uint16_t>(std::clamp<long long>(std::llround(dpi_y), 1, 65535));

    if (bytes[2] == 0xFF && bytes[3] == 0xE0 &&
        std::memcmp(bytes.data() + 6, "JFIF\0", 5) == 0) {
        bytes[13] = 1u;  // dots per inch
        bytes[14] = static_cast<uint8_t>((dx >> 8) & 0xFFu);
        bytes[15] = static_cast<uint8_t>(dx & 0xFFu);
        bytes[16] = static_cast<uint8_t>((dy >> 8) & 0xFFu);
        bytes[17] = static_cast<uint8_t>(dy & 0xFFu);
    } else {
        const std::array<uint8_t, 18> app0 = {
            0xFF, 0xE0, 0x00, 0x10,
            'J', 'F', 'I', 'F', 0x00,
            0x01, 0x01, 0x01,
            static_cast<uint8_t>((dx >> 8) & 0xFFu), static_cast<uint8_t>(dx & 0xFFu),
            static_cast<uint8_t>((dy >> 8) & 0xFFu), static_cast<uint8_t>(dy & 0xFFu),
            0x00, 0x00
        };
        bytes.insert(bytes.begin() + 2, app0.begin(), app0.end());
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (ofs) ofs.write(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
}

// Patches BMP BITMAPINFOHEADER biXPelsPerMeter / biYPelsPerMeter (offsets 38..45).
void write_bmp_dpi_metadata(const std::filesystem::path& path, double dpi_x, double dpi_y) {
    if (!(dpi_x > 0.0) || !(dpi_y > 0.0)) return;
    std::fstream fs(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!fs) return;
    uint8_t hdr[46]{};
    fs.read(reinterpret_cast<char*>(hdr), 46);
    if (!fs || hdr[0] != 'B' || hdr[1] != 'M') return;
    uint32_t dib_size = 0;
    std::memcpy(&dib_size, hdr + 14, 4);
    if (dib_size < 40) return;
    const int32_t ppm_x = static_cast<int32_t>(std::max<long long>(1, std::llround(dpi_x / 0.0254)));
    const int32_t ppm_y = static_cast<int32_t>(std::max<long long>(1, std::llround(dpi_y / 0.0254)));
    fs.seekp(38, std::ios::beg);
    fs.write(reinterpret_cast<const char*>(&ppm_x), 4);
    fs.write(reinterpret_cast<const char*>(&ppm_y), 4);
    fs.flush();
}

void apply_post_export_dpi(const std::filesystem::path& path, RasterExportFormat fmt,
                           double dpi_x, double dpi_y) {
    if (fmt == RasterExportFormat::Png) write_png_dpi_metadata(path, dpi_x, dpi_y);
    else if (fmt == RasterExportFormat::Jpeg) write_jpeg_dpi_metadata(path, dpi_x, dpi_y);
    else if (fmt == RasterExportFormat::Bmp) write_bmp_dpi_metadata(path, dpi_x, dpi_y);
}

[[nodiscard]] bool has_valid_extents(const BBox2D& ext) noexcept {
    return std::isfinite(ext.xmin) && std::isfinite(ext.ymin) &&
           std::isfinite(ext.xmax) && std::isfinite(ext.ymax) &&
           ext.xmax > ext.xmin && ext.ymax > ext.ymin;
}

[[nodiscard]] Result<void> emit_raster_sidecars(const std::filesystem::path& output_path,
                                                uint32_t width,
                                                uint32_t height,
                                                double eff_dpi_x,
                                                double eff_dpi_y,
                                                const RasterExportOptions& opts,
                                                RasterExportReport& rep) {
    if (opts.sidecars.world_file && has_valid_extents(opts.world_extents)) {
        auto wf = format_world_file(width, height, opts.world_extents);
        if (!wf) return wf.error();
        const auto wp = world_file_path_for(output_path);
        if (auto wr = write_text_file(wp, *wf); !wr) return wr.error();
        rep.written_files.push_back(wp);
    }
    if (opts.sidecars.prj && opts.crs) {
        auto prj = crs::serialize_prj(*opts.crs);
        if (!prj) return prj.error();
        std::filesystem::path pp = output_path;
        pp.replace_extension(".prj");
        if (auto wr = write_text_file(pp, *prj); !wr) return wr.error();
        rep.written_files.push_back(pp);
    }
    if (opts.sidecars.gsr2 && opts.crs) {
        auto gsr = crs::serialize_gsr2_json(*opts.crs);
        if (!gsr) return gsr.error();
        std::filesystem::path gp_full = output_path;
        gp_full += ".gsr2";
        if (auto wr = write_text_file(gp_full, *gsr); !wr) return wr.error();
        rep.written_files.push_back(gp_full);
        // Also emit unified <stem>.gsr2 so stem-based loaders find it seamlessly.
        std::filesystem::path gp_stem = output_path;
        gp_stem.replace_extension(".gsr2");
        if (gp_stem != gp_full) {
            (void)write_text_file(gp_stem, *gsr);
        }
    }
    if (opts.sidecars.tab && has_valid_extents(opts.world_extents)) {
        auto tab = format_mapinfo_tab(path_to_utf8(output_path.filename()), width, height,
                                      opts.world_extents, opts.crs);
        if (!tab) return tab.error();
        std::filesystem::path tp = output_path;
        tp.replace_extension(".tab");
        if (auto wr = write_text_file(tp, *tab); !wr) return wr.error();
        rep.written_files.push_back(tp);
    }
    if (opts.sidecars.rsf) {
        auto rsf = format_rsf_sidecar(path_to_utf8(output_path.filename()), width, height,
                                      eff_dpi_x, eff_dpi_y, opts.world_extents, opts.crs);
        if (!rsf) return rsf.error();
        std::filesystem::path rp = output_path;
        rp.replace_extension(".rsf");
        if (auto wr = write_text_file(rp, *rsf); !wr) return wr.error();
        rep.written_files.push_back(rp);
    }
    return {};
}

[[nodiscard]] bool is_grayscale_depth(ColorDepth d) noexcept {
    return d == ColorDepth::Gray8 || d == ColorDepth::Gray16 || d == ColorDepth::Gray32F;
}

[[nodiscard]] bool is_native_raster_format(RasterExportFormat fmt) noexcept {
    return fmt == RasterExportFormat::Tga || fmt == RasterExportFormat::Pnm ||
           fmt == RasterExportFormat::Sun || fmt == RasterExportFormat::Rgb;
}

[[nodiscard]] double rgba_luminance(uint8_t r, uint8_t g, uint8_t b) noexcept {
    return 0.299 * static_cast<double>(r) +
           0.587 * static_cast<double>(g) +
           0.114 * static_cast<double>(b);
}

[[nodiscard]] Result<void> write_binary_file(const std::filesystem::path& p,
                                             const std::vector<uint8_t>& bytes) {
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return gs::core::make_error(ErrorCode::FileNotFound,
                                    "failed to open raster file for writing", path_to_utf8(p));
    }
    ofs.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    ofs.flush();
    if (!ofs.good()) {
        return gs::core::make_error(ErrorCode::ParseError,
                                    "failed writing raster file", path_to_utf8(p));
    }
    return {};
}

void push_be16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void push_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

[[nodiscard]] Result<void> write_tga_native(const std::filesystem::path& path,
                                            std::span<const uint8_t> rgba,
                                            uint32_t width,
                                            uint32_t height,
                                            ColorDepth depth,
                                            const std::optional<IndexedImage>& indexed) {
    if (width > 65535u || height > 65535u) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "TGA dimensions exceed 65535");
    }
    const std::size_t n_px = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<uint8_t> out;
    out.resize(18, 0);
    out[12] = static_cast<uint8_t>(width & 0xFFu);
    out[13] = static_cast<uint8_t>((width >> 8) & 0xFFu);
    out[14] = static_cast<uint8_t>(height & 0xFFu);
    out[15] = static_cast<uint8_t>((height >> 8) & 0xFFu);

    if (depth == ColorDepth::Gray8) {
        out[2] = 3;      // uncompressed grayscale
        out[16] = 8;     // pixel depth
        out[17] = 0x20;  // top-left origin
        out.reserve(18 + n_px);
        for (std::size_t i = 0; i < n_px; ++i) {
            const double y = rgba_luminance(rgba[i * 4 + 0], rgba[i * 4 + 1], rgba[i * 4 + 2]);
            out.push_back(static_cast<uint8_t>(std::clamp<long long>(std::llround(y), 0, 255)));
        }
    } else if (indexed.has_value()) {
        const uint16_t pal_len = static_cast<uint16_t>(indexed->palette.size());
        out[1] = 1;      // color-mapped
        out[2] = 1;      // uncompressed color-mapped
        out[5] = static_cast<uint8_t>(pal_len & 0xFFu);
        out[6] = static_cast<uint8_t>((pal_len >> 8) & 0xFFu);
        out[7] = 24;     // 24-bit BGR palette entries
        out[16] = 8;     // 8-bit indices
        out[17] = 0x20;  // top-left origin
        out.reserve(18 + pal_len * 3u + n_px);
        for (const auto& c : indexed->palette) {
            out.push_back(c.b);
            out.push_back(c.g);
            out.push_back(c.r);
        }
        out.insert(out.end(), indexed->indices.begin(), indexed->indices.end());
    } else {
        const bool alpha = (depth == ColorDepth::Bit32);
        out[2] = 2;      // uncompressed true-color
        out[16] = alpha ? 32 : 24;
        out[17] = alpha ? 0x28 : 0x20;  // top-left origin (+ 8 alpha bits when RGBA)
        out.reserve(18 + n_px * (alpha ? 4u : 3u));
        for (std::size_t i = 0; i < n_px; ++i) {
            out.push_back(rgba[i * 4 + 2]);  // B
            out.push_back(rgba[i * 4 + 1]);  // G
            out.push_back(rgba[i * 4 + 0]);  // R
            if (alpha) out.push_back(rgba[i * 4 + 3]);  // A
        }
    }
    return write_binary_file(path, out);
}

[[nodiscard]] Result<void> write_pnm_native(const std::filesystem::path& path,
                                            std::span<const uint8_t> rgba,
                                            uint32_t width,
                                            uint32_t height,
                                            ColorDepth depth) {
    const std::size_t n_px = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<uint8_t> out;
    if (depth == ColorDepth::Gray8) {
        const std::string hdr = "P5\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
        out.reserve(hdr.size() + n_px);
        out.insert(out.end(), hdr.begin(), hdr.end());
        for (std::size_t i = 0; i < n_px; ++i) {
            const double y = rgba_luminance(rgba[i * 4 + 0], rgba[i * 4 + 1], rgba[i * 4 + 2]);
            out.push_back(static_cast<uint8_t>(std::clamp<long long>(std::llround(y), 0, 255)));
        }
    } else if (depth == ColorDepth::Gray16) {
        const std::string hdr = "P5\n" + std::to_string(width) + " " + std::to_string(height) + "\n65535\n";
        out.reserve(hdr.size() + n_px * 2u);
        out.insert(out.end(), hdr.begin(), hdr.end());
        for (std::size_t i = 0; i < n_px; ++i) {
            const double y = rgba_luminance(rgba[i * 4 + 0], rgba[i * 4 + 1], rgba[i * 4 + 2]);
            const uint16_t v = static_cast<uint16_t>(std::clamp<long long>(std::llround(y * 257.0), 0, 65535));
            push_be16(out, v);
        }
    } else {
        const std::string hdr = "P6\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
        out.reserve(hdr.size() + n_px * 3u);
        out.insert(out.end(), hdr.begin(), hdr.end());
        for (std::size_t i = 0; i < n_px; ++i) {
            out.push_back(rgba[i * 4 + 0]);
            out.push_back(rgba[i * 4 + 1]);
            out.push_back(rgba[i * 4 + 2]);
        }
    }
    return write_binary_file(path, out);
}

[[nodiscard]] Result<void> write_sun_raster_native(const std::filesystem::path& path,
                                                   std::span<const uint8_t> rgba,
                                                   uint32_t width,
                                                   uint32_t height,
                                                   ColorDepth depth,
                                                   const std::optional<IndexedImage>& indexed) {
    const uint32_t ras_depth = (depth == ColorDepth::Gray8 || indexed.has_value())
                                   ? 8u
                                   : ((depth == ColorDepth::Bit32) ? 32u : 24u);
    const uint32_t bpp = ras_depth / 8u;
    const uint32_t row_bytes = width * bpp;
    const uint32_t pad = (row_bytes & 1u) ? 1u : 0u;
    const uint32_t stride = row_bytes + pad;
    const uint32_t data_len = stride * height;
    const uint32_t map_type = indexed.has_value() ? 1u : 0u;  // RMT_EQUAL_RGB : RMT_NONE
    const uint32_t map_len = indexed.has_value() ? static_cast<uint32_t>(indexed->palette.size() * 3u) : 0u;

    std::vector<uint8_t> out;
    out.reserve(32u + map_len + data_len);
    push_be32(out, 0x59a66a95u);  // RAS_MAGIC
    push_be32(out, width);
    push_be32(out, height);
    push_be32(out, ras_depth);
    push_be32(out, data_len);
    push_be32(out, 1u);           // RT_STANDARD
    push_be32(out, map_type);
    push_be32(out, map_len);

    if (indexed.has_value()) {
        for (const auto& c : indexed->palette) out.push_back(c.r);
        for (const auto& c : indexed->palette) out.push_back(c.g);
        for (const auto& c : indexed->palette) out.push_back(c.b);
    }

    for (uint32_t y = 0; y < height; ++y) {
        const std::size_t row_off = static_cast<std::size_t>(y) * width;
        for (uint32_t x = 0; x < width; ++x) {
            const std::size_t idx = row_off + x;
            if (indexed.has_value()) {
                out.push_back(indexed->indices[idx]);
            } else if (ras_depth == 8u) {
                const double lum = rgba_luminance(rgba[idx * 4 + 0], rgba[idx * 4 + 1], rgba[idx * 4 + 2]);
                out.push_back(static_cast<uint8_t>(std::clamp<long long>(std::llround(lum), 0, 255)));
            } else if (ras_depth == 24u) {
                out.push_back(rgba[idx * 4 + 2]);  // B
                out.push_back(rgba[idx * 4 + 1]);  // G
                out.push_back(rgba[idx * 4 + 0]);  // R
            } else {
                out.push_back(rgba[idx * 4 + 3]);  // A
                out.push_back(rgba[idx * 4 + 2]);  // B
                out.push_back(rgba[idx * 4 + 1]);  // G
                out.push_back(rgba[idx * 4 + 0]);  // R
            }
        }
        if (pad) out.push_back(0);
    }
    return write_binary_file(path, out);
}

[[nodiscard]] Result<void> write_sgi_rgb_native(const std::filesystem::path& path,
                                                std::span<const uint8_t> rgba,
                                                uint32_t width,
                                                uint32_t height,
                                                ColorDepth depth) {
    if (width > 65535u || height > 65535u) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "SGI RGB dimensions exceed 65535");
    }
    const bool is_gray = is_grayscale_depth(depth);
    const uint8_t bpc = (depth == ColorDepth::Gray16) ? 2u : 1u;
    const uint16_t zsize = is_gray ? 1u : ((depth == ColorDepth::Bit32) ? 4u : 3u);
    const uint16_t dim = (zsize == 1u) ? 2u : 3u;
    const uint32_t pixmax = (bpc == 2u) ? 65535u : 255u;

    std::vector<uint8_t> out;
    out.reserve(512u + static_cast<std::size_t>(width) * height * zsize * bpc);
    push_be16(out, 0x01DAu);  // SGI RGB magic (474)
    out.push_back(0u);        // STORAGE = VERBATIM (uncompressed)
    out.push_back(bpc);       // BPC = 1 or 2
    push_be16(out, dim);
    push_be16(out, static_cast<uint16_t>(width));
    push_be16(out, static_cast<uint16_t>(height));
    push_be16(out, zsize);
    push_be32(out, 0u);       // PIXMIN
    push_be32(out, pixmax);   // PIXMAX
    push_be32(out, 0u);       // DUMMY
    const char name[] = "Gridding Studio SGI RGB";
    out.insert(out.end(), name, name + sizeof(name) - 1);
    out.resize(512u, 0u);     // pad rest of 512-byte header (COLORMAP=0 + reserved)

    // Channel-planar scanlines, bottom-to-top (row height-1 down to 0)
    for (uint16_t ch = 0; ch < zsize; ++ch) {
        for (uint32_t ry = 0; ry < height; ++ry) {
            const uint32_t y = height - 1u - ry;
            const std::size_t row_off = static_cast<std::size_t>(y) * width;
            for (uint32_t x = 0; x < width; ++x) {
                const std::size_t idx = row_off + x;
                if (is_gray) {
                    const double lum = rgba_luminance(rgba[idx * 4 + 0], rgba[idx * 4 + 1], rgba[idx * 4 + 2]);
                    if (bpc == 2u) {
                        const uint16_t v = static_cast<uint16_t>(std::clamp<long long>(std::llround(lum * 257.0), 0, 65535));
                        push_be16(out, v);
                    } else {
                        out.push_back(static_cast<uint8_t>(std::clamp<long long>(std::llround(lum), 0, 255)));
                    }
                } else {
                    out.push_back(rgba[idx * 4 + ch]);
                }
            }
        }
    }
    return write_binary_file(path, out);
}

[[nodiscard]] const char* gdal_driver_name_for(RasterExportFormat fmt) noexcept {
    switch (fmt) {
        case RasterExportFormat::Png:  return "PNG";
        case RasterExportFormat::Tiff: return "GTiff";
        case RasterExportFormat::Jpeg: return "JPEG";
        case RasterExportFormat::Jp2:  return "JP2OpenJPEG";
        case RasterExportFormat::Bmp:  return "BMP";
        case RasterExportFormat::Gif:  return "GIF";
        default:                       return "PNG";
    }
}

void resolve_effective_export_params(RasterExportFormat fmt,
                                     const RasterExportOptions& opts,
                                     double& eff_dpi_x,
                                     double& eff_dpi_y,
                                     ColorDepth& eff_depth) noexcept {
    eff_dpi_x = (opts.dpi_x > 0.0) ? opts.dpi_x : 96.0;
    eff_dpi_y = (opts.dpi_y > 0.0) ? opts.dpi_y : 96.0;
    eff_depth = opts.color_depth;
    if (fmt == RasterExportFormat::Gif) {
        eff_dpi_x = 72.0;
        eff_dpi_y = 72.0;
        if (eff_depth == ColorDepth::Bit24 || eff_depth == ColorDepth::Bit32) {
            eff_depth = ColorDepth::Bit8;
        } else if (eff_depth == ColorDepth::Gray16 || eff_depth == ColorDepth::Gray32F) {
            eff_depth = ColorDepth::Gray8;
        }
    } else if (fmt == RasterExportFormat::Jpeg) {
        eff_depth = is_grayscale_depth(eff_depth) ? ColorDepth::Gray8 : ColorDepth::Bit24;
    } else if (fmt == RasterExportFormat::Jp2) {
        if (eff_depth == ColorDepth::Gray32F) eff_depth = ColorDepth::Gray16;
        else if (!is_grayscale_depth(eff_depth) &&
                 eff_depth != ColorDepth::Bit24 && eff_depth != ColorDepth::Bit32) {
            eff_depth = ColorDepth::Bit24;
        }
    } else if (fmt == RasterExportFormat::Png) {
        if (eff_depth == ColorDepth::Gray32F) eff_depth = ColorDepth::Gray16;
    } else if (fmt == RasterExportFormat::Bmp) {
        if (eff_depth == ColorDepth::Bit32) eff_depth = ColorDepth::Bit24;
        else if (eff_depth == ColorDepth::Gray16 || eff_depth == ColorDepth::Gray32F) {
            eff_depth = ColorDepth::Gray8;
        }
    } else if (fmt == RasterExportFormat::Tga || fmt == RasterExportFormat::Sun) {
        if (eff_depth == ColorDepth::Gray16 || eff_depth == ColorDepth::Gray32F) {
            eff_depth = ColorDepth::Gray8;
        }
    } else if (fmt == RasterExportFormat::Pnm) {
        if (eff_depth == ColorDepth::Gray32F) eff_depth = ColorDepth::Gray16;
        else if (!is_grayscale_depth(eff_depth)) eff_depth = ColorDepth::Bit24;
    } else if (fmt == RasterExportFormat::Rgb) {
        if (eff_depth == ColorDepth::Gray32F) eff_depth = ColorDepth::Gray16;
        else if (!is_grayscale_depth(eff_depth) &&
                 eff_depth != ColorDepth::Bit24 && eff_depth != ColorDepth::Bit32) {
            eff_depth = ColorDepth::Bit24;
        }
    }
}

}  // namespace

// =============================================================================
//  Color Quantization
// =============================================================================

Result<IndexedImage> quantize_rgba(std::span<const uint8_t> rgba,
                                   uint32_t width,
                                   uint32_t height,
                                   const QuantizeOptions& opts) {
    if (width == 0 || height == 0) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "image dimensions must be > 0");
    }
    const std::size_t n_px = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (rgba.size() < n_px * 4) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "RGBA buffer smaller than width*height*4");
    }
    if (opts.depth != ColorDepth::Bit1 && opts.depth != ColorDepth::Bit4 && opts.depth != ColorDepth::Bit8) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "quantize_rgba requires 1, 4, or 8-bit depth");
    }

    IndexedImage out;
    out.width = width;
    out.height = height;
    out.depth = opts.depth;
    out.indices.resize(n_px, 0);

    const std::size_t k = max_colors_for_depth(opts.depth);
    if (opts.depth == ColorDepth::Bit1 && opts.method == QuantizeMethod::Threshold) {
        out.palette = {ColorRGBA{0, 0, 0, 255}, ColorRGBA{255, 255, 255, 255}};
    } else {
        auto bins = build_histogram(rgba, n_px, bits_per_channel_for_method(opts.method));
        if (opts.method == QuantizeMethod::Popularity) {
            out.palette = palette_popularity(bins, k);
        } else {
            out.palette = palette_median_cut(bins, k);
        }
    }

    static constexpr double kBayer4[4][4] = {
        { 0.0 / 16.0 - 0.5,  8.0 / 16.0 - 0.5,  2.0 / 16.0 - 0.5, 10.0 / 16.0 - 0.5},
        {12.0 / 16.0 - 0.5,  4.0 / 16.0 - 0.5, 14.0 / 16.0 - 0.5,  6.0 / 16.0 - 0.5},
        { 3.0 / 16.0 - 0.5, 11.0 / 16.0 - 0.5,  1.0 / 16.0 - 0.5,  9.0 / 16.0 - 0.5},
        {15.0 / 16.0 - 0.5,  7.0 / 16.0 - 0.5, 13.0 / 16.0 - 0.5,  5.0 / 16.0 - 0.5},
    };

    double sq_err = 0.0;
    if (opts.dither == DitherMethod::FloydSteinberg) {
        std::vector<double> err_cur(static_cast<std::size_t>(width) * 3, 0.0);
        std::vector<double> err_nxt(static_cast<std::size_t>(width) * 3, 0.0);
        for (uint32_t y = 0; y < height; ++y) {
            std::fill(err_nxt.begin(), err_nxt.end(), 0.0);
            for (uint32_t x = 0; x < width; ++x) {
                const std::size_t idx = static_cast<std::size_t>(y) * width + x;
                const double or0 = rgba[idx * 4 + 0];
                const double og0 = rgba[idx * 4 + 1];
                const double ob0 = rgba[idx * 4 + 2];
                const double r = std::clamp(or0 + err_cur[x * 3 + 0], 0.0, 255.0);
                const double g = std::clamp(og0 + err_cur[x * 3 + 1], 0.0, 255.0);
                const double b = std::clamp(ob0 + err_cur[x * 3 + 2], 0.0, 255.0);

                uint8_t pi = 0;
                if (opts.depth == ColorDepth::Bit1 && opts.method == QuantizeMethod::Threshold) {
                    const double lum = 0.30 * r + 0.59 * g + 0.11 * b;
                    pi = (lum >= static_cast<double>(opts.threshold)) ? 1 : 0;
                } else {
                    pi = nearest_palette_index(out.palette, r, g, b);
                }
                out.indices[idx] = pi;
                const ColorRGBA& c = out.palette[pi];
                const double er = r - static_cast<double>(c.r);
                const double eg = g - static_cast<double>(c.g);
                const double eb = b - static_cast<double>(c.b);

                const double dr0 = or0 - static_cast<double>(c.r);
                const double dg0 = og0 - static_cast<double>(c.g);
                const double db0 = ob0 - static_cast<double>(c.b);
                sq_err += (dr0 * dr0 + dg0 * dg0 + db0 * db0) / 3.0;

                auto spread = [&](std::vector<double>& row, uint32_t tx, double w) {
                    row[tx * 3 + 0] += er * w;
                    row[tx * 3 + 1] += eg * w;
                    row[tx * 3 + 2] += eb * w;
                };
                if (x + 1 < width) spread(err_cur, x + 1, 7.0 / 16.0);
                if (y + 1 < height) {
                    if (x > 0) spread(err_nxt, x - 1, 3.0 / 16.0);
                    spread(err_nxt, x, 5.0 / 16.0);
                    if (x + 1 < width) spread(err_nxt, x + 1, 1.0 / 16.0);
                }
            }
            std::swap(err_cur, err_nxt);
        }
    } else {
        const double bayer_scale = (opts.depth == ColorDepth::Bit1) ? 128.0
                                 : (opts.depth == ColorDepth::Bit4) ? 48.0 : 16.0;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const std::size_t idx = static_cast<std::size_t>(y) * width + x;
                const double or0 = rgba[idx * 4 + 0];
                const double og0 = rgba[idx * 4 + 1];
                const double ob0 = rgba[idx * 4 + 2];
                const double bias = (opts.dither == DitherMethod::OrderedBayer4)
                                        ? (kBayer4[y & 3u][x & 3u] * bayer_scale)
                                        : 0.0;
                const double r = std::clamp(or0 + bias, 0.0, 255.0);
                const double g = std::clamp(og0 + bias, 0.0, 255.0);
                const double b = std::clamp(ob0 + bias, 0.0, 255.0);

                uint8_t pi = 0;
                if (opts.depth == ColorDepth::Bit1 && opts.method == QuantizeMethod::Threshold) {
                    const double lum = 0.30 * r + 0.59 * g + 0.11 * b;
                    pi = (lum >= static_cast<double>(opts.threshold)) ? 1 : 0;
                } else {
                    pi = nearest_palette_index(out.palette, r, g, b);
                }
                out.indices[idx] = pi;
                const ColorRGBA& c = out.palette[pi];
                const double dr0 = or0 - static_cast<double>(c.r);
                const double dg0 = og0 - static_cast<double>(c.g);
                const double db0 = ob0 - static_cast<double>(c.b);
                sq_err += (dr0 * dr0 + dg0 * dg0 + db0 * db0) / 3.0;
            }
        }
    }
    out.rmse = std::sqrt(sq_err / static_cast<double>(n_px));
    return out;
}

// =============================================================================
//  Sidecar Formatters (.tfw/.pgw/..., .tab, .rsf)
// =============================================================================

std::filesystem::path world_file_path_for(const std::filesystem::path& image_path) {
    const std::string ext = to_lower_ascii(path_to_utf8(image_path.extension()));
    std::string wext = ".wld";
    if (ext == ".tif" || ext == ".tiff") wext = ".tfw";
    else if (ext == ".png") wext = ".pgw";
    else if (ext == ".jpg" || ext == ".jpeg") wext = ".jgw";
    else if (ext == ".jp2") wext = ".j2w";
    else if (ext == ".bmp") wext = ".bpw";
    else if (ext == ".gif") wext = ".gfw";
    else if (ext == ".tga") wext = ".tgw";
    else if (ext == ".pnm" || ext == ".ppm" || ext == ".pgm") wext = ".pnw";
    else if (ext == ".ras" || ext == ".sun") wext = ".rsw";
    else if (ext == ".rgb" || ext == ".sgi" || ext == ".bw") wext = ".rgw";
    std::filesystem::path out = image_path;
    out.replace_extension(wext);
    return out;
}

Result<std::string> format_world_file(uint32_t width, uint32_t height, const BBox2D& extents) {
    if (width == 0 || height == 0 || !has_valid_extents(extents)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "valid dimensions and extents required for world file");
    }
    const double dx = (extents.xmax - extents.xmin) / static_cast<double>(width);
    const double dy = (extents.ymax - extents.ymin) / static_cast<double>(height);
    const double ulx = extents.xmin + 0.5 * dx;
    const double uly = extents.ymax - 0.5 * dy;
    std::ostringstream os;
    os << std::setprecision(15) << dx << "\n0.0\n0.0\n" << (-dy) << "\n" << ulx << "\n" << uly << "\n";
    return os.str();
}

Result<std::string> format_mapinfo_tab(const std::string& image_filename,
                                       uint32_t width,
                                       uint32_t height,
                                       const BBox2D& extents,
                                       const std::optional<crs::SpatialReferenceSidecar>& crs) {
    if (width == 0 || height == 0 || !has_valid_extents(extents)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "valid dimensions and extents required for MapInfo .tab");
    }
    std::ostringstream os;
    os << std::setprecision(12);
    os << "!table\n!version 300\n!charset WindowsLatin1\n\nDefinition Table\n";
    os << "  File \"" << image_filename << "\"\n";
    os << "  Type \"RASTER\"\n";
    os << "  (" << extents.xmin << "," << extents.ymax << ") (0,0) Label \"Pt 1\",\n";
    os << "  (" << extents.xmax << "," << extents.ymax << ") (" << width << ",0) Label \"Pt 2\",\n";
    os << "  (" << extents.xmax << "," << extents.ymin << ") (" << width << "," << height << ") Label \"Pt 3\",\n";
    os << "  (" << extents.xmin << "," << extents.ymin << ") (0," << height << ") Label \"Pt 4\"\n";
    if (crs && crs->has_crs()) {
        std::string mi_coordsys;
#if GS_IO_HAS_GDAL
        OGRSpatialReferenceH srs = OSRNewSpatialReference(nullptr);
        if (srs) {
            const std::string& wkt_src = !crs->crs_wkt2.empty() ? crs->crs_wkt2 : crs->crs_wkt1_esri;
            if (OSRSetFromUserInput(srs, wkt_src.c_str()) == OGRERR_NONE) {
                char* mi = nullptr;
                if (OSRExportToMICoordSys(srs, &mi) == OGRERR_NONE && mi && mi[0] != '\0') {
                    mi_coordsys = mi;
                }
                if (mi) CPLFree(mi);
            }
            OSRDestroySpatialReference(srs);
        }
#endif
        std::string unit_str = "m";
        if (crs->geographic) {
            unit_str = "degree";
        } else if (crs->linear_units == "foot") {
            unit_str = "ft";
        } else if (crs->linear_units == "US survey foot") {
            unit_str = "survey ft";
        } else if (crs->linear_units == "kilometer") {
            unit_str = "km";
        }

        if (!mi_coordsys.empty()) {
            os << "  CoordSys " << mi_coordsys << "\n";
            os << "  Units \"" << unit_str << "\"\n";
        } else if (crs->geographic) {
            os << "  CoordSys Earth Projection 1, 104\n";
            os << "  Units \"degree\"\n";
        } else if (crs->epsg && *crs->epsg >= 32601 && *crs->epsg <= 32660) {
            const int zone = *crs->epsg - 32600;
            const int lon0 = zone * 6 - 183;
            os << "  CoordSys Earth Projection 8, 104, \"m\", " << lon0 << ", 0, 0.9996, 500000, 0\n";
            os << "  Units \"m\"\n";
        } else if (crs->epsg && *crs->epsg >= 32701 && *crs->epsg <= 32760) {
            const int zone = *crs->epsg - 32700;
            const int lon0 = zone * 6 - 183;
            os << "  CoordSys Earth Projection 8, 104, \"m\", " << lon0 << ", 0, 0.9996, 500000, 10000000\n";
            os << "  Units \"m\"\n";
        } else {
            os << "  CoordSys NonEarth Units \"" << unit_str << "\"\n";
            os << "  Units \"" << unit_str << "\"\n";
        }
    } else {
        os << "  CoordSys NonEarth Units \"m\"\n";
        os << "  Units \"m\"\n";
    }
    return os.str();
}

Result<std::string> format_rsf_sidecar(const std::string& image_filename,
                                       uint32_t width,
                                       uint32_t height,
                                       double dpi_x,
                                       double dpi_y,
                                       const BBox2D& extents,
                                       const std::optional<crs::SpatialReferenceSidecar>& crs) {
    if (width == 0 || height == 0) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "valid dimensions required for .rsf");
    }
    std::ostringstream os;
    os << std::setprecision(15);
    os << "[RasterSpatialReference]\n";
    os << "Version=1\n";
    os << "File=" << image_filename << "\n";
    os << "Width=" << width << "\n";
    os << "Height=" << height << "\n";
    os << "DpiX=" << dpi_x << "\n";
    os << "DpiY=" << dpi_y << "\n";
    if (has_valid_extents(extents)) {
        os << "XMin=" << extents.xmin << "\n";
        os << "YMin=" << extents.ymin << "\n";
        os << "XMax=" << extents.xmax << "\n";
        os << "YMax=" << extents.ymax << "\n";
    }
    if (crs) {
        if (crs->epsg) os << "EPSG=" << *crs->epsg << "\n";
        if (!crs->crs_wkt1_esri.empty()) os << "WKT=" << crs->crs_wkt1_esri << "\n";
    }
    return os.str();
}

// =============================================================================
//  Raster Exporter (GDAL + Quantization + Sidecars)
// =============================================================================

RasterExportFormat detect_raster_export_format(const std::filesystem::path& path) noexcept {
    const std::string ext = to_lower_ascii(path_to_utf8(path.extension()));
    if (ext == ".png") return RasterExportFormat::Png;
    if (ext == ".tif" || ext == ".tiff") return RasterExportFormat::Tiff;
    if (ext == ".jpg" || ext == ".jpeg") return RasterExportFormat::Jpeg;
    if (ext == ".jp2") return RasterExportFormat::Jp2;
    if (ext == ".bmp") return RasterExportFormat::Bmp;
    if (ext == ".gif") return RasterExportFormat::Gif;
    if (ext == ".tga") return RasterExportFormat::Tga;
    if (ext == ".pnm" || ext == ".ppm" || ext == ".pgm") return RasterExportFormat::Pnm;
    if (ext == ".ras" || ext == ".sun") return RasterExportFormat::Sun;
    if (ext == ".rgb" || ext == ".sgi" || ext == ".bw") return RasterExportFormat::Rgb;
    return RasterExportFormat::Auto;
}

Result<RasterExportReport> export_raster_rgba(const std::filesystem::path& output_path,
                                              std::span<const uint8_t> rgba,
                                              uint32_t width,
                                              uint32_t height,
                                              const RasterExportOptions& opts) {
    if (width == 0 || height == 0) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "image dimensions must be > 0");
    }
    const std::size_t n_px = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (rgba.size() < n_px * 4) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "RGBA buffer smaller than width*height*4");
    }

    RasterExportFormat fmt = (opts.format == RasterExportFormat::Auto)
                                 ? detect_raster_export_format(output_path)
                                 : opts.format;
    if (fmt == RasterExportFormat::Auto) {
        return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                    "cannot infer raster export format from path",
                                    path_to_utf8(output_path));
    }

    double eff_dpi_x = 96.0;
    double eff_dpi_y = 96.0;
    ColorDepth eff_depth = opts.color_depth;
    resolve_effective_export_params(fmt, opts, eff_dpi_x, eff_dpi_y, eff_depth);

    const bool use_indexed = (eff_depth == ColorDepth::Bit1 || eff_depth == ColorDepth::Bit4 ||
                              eff_depth == ColorDepth::Bit8);
    const bool use_gray = is_grayscale_depth(eff_depth);

    std::optional<IndexedImage> indexed;
    if (use_indexed) {
        QuantizeOptions qopts{eff_depth, opts.quantize_method, opts.dither_method, 128};
        auto qr = quantize_rgba(rgba, width, height, qopts);
        if (!qr) return qr.error();
        indexed = std::move(*qr);
    }

    // Native writers (TGA, PNM/PPM/PGM, Sun Raster .ras, SGI .rgb)
    if (is_native_raster_format(fmt)) {
        Result<void> wr;
        if (fmt == RasterExportFormat::Tga) {
            wr = write_tga_native(output_path, rgba, width, height, eff_depth, indexed);
        } else if (fmt == RasterExportFormat::Pnm) {
            wr = write_pnm_native(output_path, rgba, width, height, eff_depth);
        } else if (fmt == RasterExportFormat::Sun) {
            wr = write_sun_raster_native(output_path, rgba, width, height, eff_depth, indexed);
        } else {
            wr = write_sgi_rgb_native(output_path, rgba, width, height, eff_depth);
        }
        if (!wr) return wr.error();

        RasterExportReport rep;
        rep.format = fmt;
        rep.effective_dpi_x = eff_dpi_x;
        rep.effective_dpi_y = eff_dpi_y;
        rep.effective_depth = eff_depth;
        rep.palette_size = indexed ? indexed->palette.size() : 0;
        rep.quantize_rmse = indexed ? indexed->rmse : 0.0;
        rep.written_files.push_back(output_path);
        if (auto sr = emit_raster_sidecars(output_path, width, height, eff_dpi_x, eff_dpi_y, opts, rep);
            !sr) {
            return sr.error();
        }
        return rep;
    }

#if !GS_IO_HAS_GDAL
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "GDAL support was not compiled in for raster export");
#else
    ensure_gdal_all_registered();

    const int n_bands = (use_indexed || use_gray) ? 1 : ((eff_depth == ColorDepth::Bit32) ? 4 : 3);
    const GDALDataType gdal_dt = (eff_depth == ColorDepth::Gray16)  ? GDT_UInt16
                               : (eff_depth == ColorDepth::Gray32F) ? GDT_Float32
                                                                    : GDT_Byte;
    GDALDriverH mem_drv = GDALGetDriverByName("MEM");
    if (!mem_drv) {
        return gs::core::make_error(ErrorCode::UnsupportedFormat, "GDAL MEM driver unavailable");
    }
    GDALDatasetH mem_ds = GDALCreate(mem_drv, "", static_cast<int>(width), static_cast<int>(height),
                                     n_bands, gdal_dt, nullptr);
    if (!mem_ds) {
        return gs::core::make_error(ErrorCode::OutOfMemory, "GDALCreate MEM failed");
    }
    struct DsGuard {
        GDALDatasetH h{nullptr};
        ~DsGuard() { if (h) GDALClose(h); }
    } mem_guard{mem_ds};

    if (has_valid_extents(opts.world_extents)) {
        const double dx = (opts.world_extents.xmax - opts.world_extents.xmin) / static_cast<double>(width);
        const double dy = (opts.world_extents.ymax - opts.world_extents.ymin) / static_cast<double>(height);
        double gt[6] = {opts.world_extents.xmin, dx, 0.0, opts.world_extents.ymax, 0.0, -dy};
        GDALSetGeoTransform(mem_ds, gt);
    }
    if (opts.crs && !opts.crs->crs_wkt2.empty()) {
        GDALSetProjection(mem_ds, opts.crs->crs_wkt2.c_str());
    }

    if (use_indexed) {
        GDALRasterBandH band = GDALGetRasterBand(mem_ds, 1);
        GDALColorTableH ct = GDALCreateColorTable(GPI_RGB);
        for (std::size_t i = 0; i < indexed->palette.size(); ++i) {
            const auto& c = indexed->palette[i];
            GDALColorEntry ent{static_cast<short>(c.r), static_cast<short>(c.g),
                               static_cast<short>(c.b), static_cast<short>(c.a)};
            GDALSetColorEntry(ct, static_cast<int>(i), &ent);
        }
        GDALSetRasterColorTable(band, ct);
        GDALSetRasterColorInterpretation(band, GCI_PaletteIndex);
        GDALDestroyColorTable(ct);
        if (GDALRasterIO(band, GF_Write, 0, 0, static_cast<int>(width), static_cast<int>(height),
                         indexed->indices.data(), static_cast<int>(width), static_cast<int>(height),
                         GDT_Byte, 0, 0) != CE_None) {
            return gs::core::make_error(ErrorCode::ParseError, "GDALRasterIO indexed write failed");
        }
    } else if (use_gray) {
        GDALRasterBandH band = GDALGetRasterBand(mem_ds, 1);
        if (fmt == RasterExportFormat::Gif) {
            GDALColorTableH ct = GDALCreateColorTable(GPI_RGB);
            for (int i = 0; i < 256; ++i) {
                GDALColorEntry ent{static_cast<short>(i), static_cast<short>(i),
                                   static_cast<short>(i), 255};
                GDALSetColorEntry(ct, i, &ent);
            }
            GDALSetRasterColorTable(band, ct);
            GDALSetRasterColorInterpretation(band, GCI_PaletteIndex);
            GDALDestroyColorTable(ct);
        } else {
            GDALSetRasterColorInterpretation(band, GCI_GrayIndex);
        }
        if (eff_depth == ColorDepth::Gray8) {
            std::vector<uint8_t> plane(n_px);
            for (std::size_t i = 0; i < n_px; ++i) {
                const double lum = rgba_luminance(rgba[i * 4 + 0], rgba[i * 4 + 1], rgba[i * 4 + 2]);
                plane[i] = static_cast<uint8_t>(std::clamp<long long>(std::llround(lum), 0, 255));
            }
            if (GDALRasterIO(band, GF_Write, 0, 0, static_cast<int>(width), static_cast<int>(height),
                             plane.data(), static_cast<int>(width), static_cast<int>(height),
                             GDT_Byte, 0, 0) != CE_None) {
                return gs::core::make_error(ErrorCode::ParseError, "GDALRasterIO Gray8 write failed");
            }
        } else if (eff_depth == ColorDepth::Gray16) {
            std::vector<uint16_t> plane(n_px);
            for (std::size_t i = 0; i < n_px; ++i) {
                const double lum = rgba_luminance(rgba[i * 4 + 0], rgba[i * 4 + 1], rgba[i * 4 + 2]);
                plane[i] = static_cast<uint16_t>(std::clamp<long long>(std::llround(lum * 257.0), 0, 65535));
            }
            if (GDALRasterIO(band, GF_Write, 0, 0, static_cast<int>(width), static_cast<int>(height),
                             plane.data(), static_cast<int>(width), static_cast<int>(height),
                             GDT_UInt16, 0, 0) != CE_None) {
                return gs::core::make_error(ErrorCode::ParseError, "GDALRasterIO Gray16 write failed");
            }
        } else {
            std::vector<float> plane(n_px);
            for (std::size_t i = 0; i < n_px; ++i) {
                const double lum = rgba_luminance(rgba[i * 4 + 0], rgba[i * 4 + 1], rgba[i * 4 + 2]);
                plane[i] = static_cast<float>(lum / 255.0);
            }
            if (GDALRasterIO(band, GF_Write, 0, 0, static_cast<int>(width), static_cast<int>(height),
                             plane.data(), static_cast<int>(width), static_cast<int>(height),
                             GDT_Float32, 0, 0) != CE_None) {
                return gs::core::make_error(ErrorCode::ParseError, "GDALRasterIO Gray32F write failed");
            }
        }
    } else {
        static constexpr GDALColorInterp kInterp[4] = {
            GCI_RedBand, GCI_GreenBand, GCI_BlueBand, GCI_AlphaBand
        };
        std::vector<uint8_t> plane(n_px);
        for (int b = 0; b < n_bands; ++b) {
            for (std::size_t i = 0; i < n_px; ++i) plane[i] = rgba[i * 4 + static_cast<std::size_t>(b)];
            GDALRasterBandH band = GDALGetRasterBand(mem_ds, b + 1);
            GDALSetRasterColorInterpretation(band, kInterp[b]);
            if (GDALRasterIO(band, GF_Write, 0, 0, static_cast<int>(width), static_cast<int>(height),
                             plane.data(), static_cast<int>(width), static_cast<int>(height),
                             GDT_Byte, 0, 0) != CE_None) {
                return gs::core::make_error(ErrorCode::ParseError, "GDALRasterIO RGBA write failed");
            }
        }
    }

    const char* drv_name = gdal_driver_name_for(fmt);
    GDALDriverH out_drv = GDALGetDriverByName(drv_name);
    if (!out_drv) {
        return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                    std::string("GDAL driver unavailable: ") + drv_name);
    }

    char** co = nullptr;
    if (fmt == RasterExportFormat::Tiff) {
        GDALSetMetadataItem(mem_ds, "TIFFTAG_XRESOLUTION", std::to_string(eff_dpi_x).c_str(), nullptr);
        GDALSetMetadataItem(mem_ds, "TIFFTAG_YRESOLUTION", std::to_string(eff_dpi_y).c_str(), nullptr);
        GDALSetMetadataItem(mem_ds, "TIFFTAG_RESOLUTIONUNIT", "2", nullptr);  // inches
        if (eff_depth == ColorDepth::Bit1) co = CSLSetNameValue(co, "NBITS", "1");
        else if (eff_depth == ColorDepth::Bit4) co = CSLSetNameValue(co, "NBITS", "4");
    } else if (fmt == RasterExportFormat::Jpeg) {
        const int q = std::clamp(opts.jpeg_quality, 1, 100);
        co = CSLSetNameValue(co, "QUALITY", std::to_string(q).c_str());
    } else if (fmt == RasterExportFormat::Jp2) {
        const int q = std::clamp(opts.jpeg_quality, 1, 100);
        co = CSLSetNameValue(co, "QUALITY", std::to_string(q).c_str());
        co = CSLSetNameValue(co, "REVERSIBLE", (q >= 100) ? "YES" : "NO");
    }

    if (output_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(output_path.parent_path(), ec);
    }

    const std::string out_u8 = path_to_utf8(output_path);
    GDALDatasetH out_ds = GDALCreateCopy(out_drv, out_u8.c_str(), mem_ds,
                                         FALSE, co, nullptr, nullptr);
    CSLDestroy(co);
    if (!out_ds) {
        return gs::core::make_error(ErrorCode::ParseError,
                                    "GDALCreateCopy failed for raster export", out_u8);
    }
    GDALClose(out_ds);

    apply_post_export_dpi(output_path, fmt, eff_dpi_x, eff_dpi_y);

    RasterExportReport rep;
    rep.format = fmt;
    rep.effective_dpi_x = eff_dpi_x;
    rep.effective_dpi_y = eff_dpi_y;
    rep.effective_depth = eff_depth;
    rep.palette_size = indexed ? indexed->palette.size() : 0;
    rep.quantize_rmse = indexed ? indexed->rmse : 0.0;
    rep.written_files.push_back(output_path);

    if (auto sr = emit_raster_sidecars(output_path, width, height, eff_dpi_x, eff_dpi_y, opts, rep);
        !sr) {
        return sr.error();
    }
    return rep;
#endif
}

Result<RasterExportReport> export_tiled_raster(const std::filesystem::path& output_path,
                                               TiledRasterStore& store,
                                               const RasterExportOptions& opts) {
#if !GS_IO_HAS_GDAL
    (void)output_path; (void)store; (void)opts;
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "GDAL support was not compiled in for tiled raster export");
#else
    if (!store.is_open()) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "TiledRasterStore is not open");
    }
    const uint32_t width = store.width();
    const uint32_t height = store.height();

    RasterExportFormat fmt = (opts.format == RasterExportFormat::Auto)
                                 ? detect_raster_export_format(output_path)
                                 : opts.format;
    if (fmt == RasterExportFormat::Auto) {
        return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                    "cannot infer raster export format from path",
                                    path_to_utf8(output_path));
    }

    ensure_gdal_all_registered();

    double eff_dpi_x = 96.0;
    double eff_dpi_y = 96.0;
    ColorDepth eff_depth = opts.color_depth;
    resolve_effective_export_params(fmt, opts, eff_dpi_x, eff_dpi_y, eff_depth);

    if (is_native_raster_format(fmt) || is_grayscale_depth(eff_depth)) {
        core::JobContext job;
        auto rgba = store.read_region(0, 0, width, height, job);
        if (!rgba) return rgba.error();
        return export_raster_rgba(output_path, *rgba, width, height, opts);
    }

    const bool use_indexed = (eff_depth == ColorDepth::Bit1 || eff_depth == ColorDepth::Bit4 ||
                              eff_depth == ColorDepth::Bit8);
    const char* drv_name = gdal_driver_name_for(fmt);
    GDALDriverH out_drv = GDALGetDriverByName(drv_name);
    if (!out_drv) {
        return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                    std::string("GDAL driver unavailable: ") + drv_name);
    }

    const char* create_cap = GDALGetMetadataItem(out_drv, GDAL_DCAP_CREATE, nullptr);
    const bool supports_streaming_create = (create_cap != nullptr && CSLTestBoolean(create_cap));

    // True tile-by-tile / strip-by-strip streaming path for GDALCreate-capable
    // formats (e.g. GeoTIFF, BMP) — never materializes the full raster in RAM.
    if (supports_streaming_create) {
        if (output_path.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(output_path.parent_path(), ec);
        }
        const int n_bands = use_indexed ? 1 : ((eff_depth == ColorDepth::Bit32) ? 4 : 3);
        const uint32_t ts = store.tile_size();

        char** co = nullptr;
        if (fmt == RasterExportFormat::Tiff) {
            co = CSLSetNameValue(co, "BIGTIFF", "IF_SAFER");
            if (eff_depth == ColorDepth::Bit1) co = CSLSetNameValue(co, "NBITS", "1");
            else if (eff_depth == ColorDepth::Bit4) co = CSLSetNameValue(co, "NBITS", "4");
        }

        const std::string out_u8 = path_to_utf8(output_path);
        GDALDatasetH out_ds = GDALCreate(out_drv, out_u8.c_str(),
                                         static_cast<int>(width), static_cast<int>(height),
                                         n_bands, GDT_Byte, co);
        CSLDestroy(co);
        if (!out_ds) {
            return gs::core::make_error(ErrorCode::ParseError,
                                        "GDALCreate failed for streaming raster export", out_u8);
        }
        struct DsGuard {
            GDALDatasetH h{nullptr};
            ~DsGuard() { if (h) GDALClose(h); }
        } out_guard{out_ds};

        if (has_valid_extents(opts.world_extents)) {
            const double dx = (opts.world_extents.xmax - opts.world_extents.xmin) / static_cast<double>(width);
            const double dy = (opts.world_extents.ymax - opts.world_extents.ymin) / static_cast<double>(height);
            double gt[6] = {opts.world_extents.xmin, dx, 0.0, opts.world_extents.ymax, 0.0, -dy};
            GDALSetGeoTransform(out_ds, gt);
        }
        if (opts.crs && !opts.crs->crs_wkt2.empty()) {
            GDALSetProjection(out_ds, opts.crs->crs_wkt2.c_str());
        }
        if (fmt == RasterExportFormat::Tiff) {
            GDALSetMetadataItem(out_ds, "TIFFTAG_XRESOLUTION", std::to_string(eff_dpi_x).c_str(), nullptr);
            GDALSetMetadataItem(out_ds, "TIFFTAG_YRESOLUTION", std::to_string(eff_dpi_y).c_str(), nullptr);
            GDALSetMetadataItem(out_ds, "TIFFTAG_RESOLUTIONUNIT", "2", nullptr);
        }

        std::size_t palette_size = 0;
        double quantize_rmse = 0.0;

        if (!use_indexed) {
            // Single-pass tile-by-tile streaming write (peak extra RAM: 1 tile plane).
            static constexpr GDALColorInterp kInterp[4] = {
                GCI_RedBand, GCI_GreenBand, GCI_BlueBand, GCI_AlphaBand
            };
            for (int b = 0; b < n_bands; ++b) {
                GDALSetRasterColorInterpretation(GDALGetRasterBand(out_ds, b + 1), kInterp[b]);
            }
            std::vector<uint8_t> plane(static_cast<std::size_t>(ts) * static_cast<std::size_t>(ts));
            for (uint32_t ty = 0; ty < store.tiles_y(); ++ty) {
                const uint32_t y0 = ty * ts;
                const uint32_t th = std::min(ts, height - y0);
                for (uint32_t tx = 0; tx < store.tiles_x(); ++tx) {
                    const uint32_t x0 = tx * ts;
                    const uint32_t tw = std::min(ts, width - x0);
                    auto tile_res = store.read_tile(tx, ty);
                    if (!tile_res) return tile_res.error();
                    const auto& tile = *tile_res;
                    for (int b = 0; b < n_bands; ++b) {
                        for (uint32_t ly = 0; ly < th; ++ly) {
                            const std::size_t src_row = static_cast<std::size_t>(ly) * ts;
                            const std::size_t dst_row = static_cast<std::size_t>(ly) * tw;
                            for (uint32_t lx = 0; lx < tw; ++lx) {
                                plane[dst_row + lx] = tile[(src_row + lx) * 4u + static_cast<std::size_t>(b)];
                            }
                        }
                        GDALRasterBandH band = GDALGetRasterBand(out_ds, b + 1);
                        if (GDALRasterIO(band, GF_Write,
                                         static_cast<int>(x0), static_cast<int>(y0),
                                         static_cast<int>(tw), static_cast<int>(th),
                                         plane.data(), static_cast<int>(tw), static_cast<int>(th),
                                         GDT_Byte, 0, 0) != CE_None) {
                            return gs::core::make_error(ErrorCode::ParseError,
                                                        "GDALRasterIO streaming tile write failed");
                        }
                    }
                }
            }
        } else {
            // Two-pass streaming quantization:
            // Pass 1: build palette by streaming tiles.
            std::vector<ColorRGBA> palette;
            const std::size_t k = max_colors_for_depth(eff_depth);
            if (eff_depth == ColorDepth::Bit1 && opts.quantize_method == QuantizeMethod::Threshold) {
                palette = {ColorRGBA{0, 0, 0, 255}, ColorRGBA{255, 255, 255, 255}};
            } else {
                const int bits = bits_per_channel_for_method(opts.quantize_method);
                const int shift = 8 - bits;
                std::unordered_map<uint32_t, HistBin> hmap;
                for (uint32_t ty = 0; ty < store.tiles_y(); ++ty) {
                    const uint32_t y0 = ty * ts;
                    const uint32_t th = std::min(ts, height - y0);
                    for (uint32_t tx = 0; tx < store.tiles_x(); ++tx) {
                        const uint32_t x0 = tx * ts;
                        const uint32_t tw = std::min(ts, width - x0);
                        auto tile_res = store.read_tile(tx, ty);
                        if (!tile_res) return tile_res.error();
                        const auto& tile = *tile_res;
                        for (uint32_t ly = 0; ly < th; ++ly) {
                            const std::size_t rbase = static_cast<std::size_t>(ly) * ts;
                            for (uint32_t lx = 0; lx < tw; ++lx) {
                                const std::size_t off = (rbase + lx) * 4u;
                                const uint8_t r = tile[off + 0];
                                const uint8_t g = tile[off + 1];
                                const uint8_t b = tile[off + 2];
                                const uint32_t qr = static_cast<uint32_t>(r >> shift);
                                const uint32_t qg = static_cast<uint32_t>(g >> shift);
                                const uint32_t qb = static_cast<uint32_t>(b >> shift);
                                const uint32_t key = (qr << (2 * bits)) | (qg << bits) | qb;
                                auto& h = hmap[key];
                                if (h.count == 0) {
                                    h.r = static_cast<uint8_t>((qr << shift) | (shift > 0 ? (1u << (shift - 1)) : 0u));
                                    h.g = static_cast<uint8_t>((qg << shift) | (shift > 0 ? (1u << (shift - 1)) : 0u));
                                    h.b = static_cast<uint8_t>((qb << shift) | (shift > 0 ? (1u << (shift - 1)) : 0u));
                                }
                                ++h.count;
                                h.sum_r += r;
                                h.sum_g += g;
                                h.sum_b += b;
                            }
                        }
                    }
                }
                std::vector<HistBin> bins;
                bins.reserve(hmap.size());
                for (auto& [key, v] : hmap) bins.push_back(v);
                palette = (opts.quantize_method == QuantizeMethod::Popularity)
                              ? palette_popularity(bins, k)
                              : palette_median_cut(bins, k);
            }
            palette_size = palette.size();

            GDALRasterBandH band = GDALGetRasterBand(out_ds, 1);
            GDALColorTableH ct = GDALCreateColorTable(GPI_RGB);
            for (std::size_t i = 0; i < palette.size(); ++i) {
                const auto& c = palette[i];
                GDALColorEntry ent{static_cast<short>(c.r), static_cast<short>(c.g),
                                   static_cast<short>(c.b), static_cast<short>(c.a)};
                GDALSetColorEntry(ct, static_cast<int>(i), &ent);
            }
            GDALSetRasterColorTable(band, ct);
            GDALSetRasterColorInterpretation(band, GCI_PaletteIndex);
            GDALDestroyColorTable(ct);

            // Pass 2: stream strip-by-strip (one tile-row strip at a time).
            static constexpr double kBayer4[4][4] = {
                { 0.0 / 16.0 - 0.5,  8.0 / 16.0 - 0.5,  2.0 / 16.0 - 0.5, 10.0 / 16.0 - 0.5},
                {12.0 / 16.0 - 0.5,  4.0 / 16.0 - 0.5, 14.0 / 16.0 - 0.5,  6.0 / 16.0 - 0.5},
                { 3.0 / 16.0 - 0.5, 11.0 / 16.0 - 0.5,  1.0 / 16.0 - 0.5,  9.0 / 16.0 - 0.5},
                {15.0 / 16.0 - 0.5,  7.0 / 16.0 - 0.5, 13.0 / 16.0 - 0.5,  5.0 / 16.0 - 0.5},
            };
            const double bayer_scale = (eff_depth == ColorDepth::Bit1) ? 128.0
                                     : (eff_depth == ColorDepth::Bit4) ? 48.0 : 16.0;
            std::vector<double> err_cur(static_cast<std::size_t>(width) * 3u, 0.0);
            std::vector<double> err_nxt(static_cast<std::size_t>(width) * 3u, 0.0);
            double sq_err = 0.0;
            core::JobContext job;
            for (uint32_t ty = 0; ty < store.tiles_y(); ++ty) {
                const uint32_t y0 = ty * ts;
                const uint32_t sh = std::min(ts, height - y0);
                auto strip_res = store.read_region(0, y0, width, sh, job);
                if (!strip_res) return strip_res.error();
                const auto& strip = *strip_res;
                std::vector<uint8_t> idx_strip(static_cast<std::size_t>(width) * sh, 0);
                for (uint32_t ly = 0; ly < sh; ++ly) {
                    const uint32_t gy = y0 + ly;
                    if (opts.dither_method == DitherMethod::FloydSteinberg) {
                        std::fill(err_nxt.begin(), err_nxt.end(), 0.0);
                    }
                    for (uint32_t x = 0; x < width; ++x) {
                        const std::size_t pidx = static_cast<std::size_t>(ly) * width + x;
                        const double or0 = strip[pidx * 4u + 0];
                        const double og0 = strip[pidx * 4u + 1];
                        const double ob0 = strip[pidx * 4u + 2];
                        double r = or0, g = og0, b = ob0;
                        if (opts.dither_method == DitherMethod::FloydSteinberg) {
                            r = std::clamp(or0 + err_cur[x * 3u + 0], 0.0, 255.0);
                            g = std::clamp(og0 + err_cur[x * 3u + 1], 0.0, 255.0);
                            b = std::clamp(ob0 + err_cur[x * 3u + 2], 0.0, 255.0);
                        } else if (opts.dither_method == DitherMethod::OrderedBayer4) {
                            const double bias = kBayer4[gy & 3u][x & 3u] * bayer_scale;
                            r = std::clamp(or0 + bias, 0.0, 255.0);
                            g = std::clamp(og0 + bias, 0.0, 255.0);
                            b = std::clamp(ob0 + bias, 0.0, 255.0);
                        }
                        uint8_t pi = 0;
                        if (eff_depth == ColorDepth::Bit1 && opts.quantize_method == QuantizeMethod::Threshold) {
                            pi = ((0.30 * r + 0.59 * g + 0.11 * b) >= 128.0) ? 1 : 0;
                        } else {
                            pi = nearest_palette_index(palette, r, g, b);
                        }
                        idx_strip[pidx] = pi;
                        const ColorRGBA& c = palette[pi];
                        const double dr0 = or0 - static_cast<double>(c.r);
                        const double dg0 = og0 - static_cast<double>(c.g);
                        const double db0 = ob0 - static_cast<double>(c.b);
                        sq_err += (dr0 * dr0 + dg0 * dg0 + db0 * db0) / 3.0;
                        if (opts.dither_method == DitherMethod::FloydSteinberg) {
                            const double er = r - static_cast<double>(c.r);
                            const double eg = g - static_cast<double>(c.g);
                            const double eb = b - static_cast<double>(c.b);
                            auto spread = [&](std::vector<double>& row, uint32_t tx_i, double w) {
                                row[tx_i * 3u + 0] += er * w;
                                row[tx_i * 3u + 1] += eg * w;
                                row[tx_i * 3u + 2] += eb * w;
                            };
                            if (x + 1 < width) spread(err_cur, x + 1, 7.0 / 16.0);
                            if (gy + 1 < height) {
                                if (x > 0) spread(err_nxt, x - 1, 3.0 / 16.0);
                                spread(err_nxt, x, 5.0 / 16.0);
                                if (x + 1 < width) spread(err_nxt, x + 1, 1.0 / 16.0);
                            }
                        }
                    }
                    if (opts.dither_method == DitherMethod::FloydSteinberg) {
                        std::swap(err_cur, err_nxt);
                    }
                }
                if (GDALRasterIO(band, GF_Write, 0, static_cast<int>(y0),
                                 static_cast<int>(width), static_cast<int>(sh),
                                 idx_strip.data(), static_cast<int>(width), static_cast<int>(sh),
                                 GDT_Byte, 0, 0) != CE_None) {
                    return gs::core::make_error(ErrorCode::ParseError,
                                                "GDALRasterIO streaming strip write failed");
                }
            }
            const double total_px = static_cast<double>(width) * static_cast<double>(height);
            quantize_rmse = std::sqrt(sq_err / std::max(1.0, total_px));
        }

        GDALClose(out_guard.h);
        out_guard.h = nullptr;
        apply_post_export_dpi(output_path, fmt, eff_dpi_x, eff_dpi_y);

        RasterExportReport rep;
        rep.format = fmt;
        rep.effective_dpi_x = eff_dpi_x;
        rep.effective_dpi_y = eff_dpi_y;
        rep.effective_depth = eff_depth;
        rep.palette_size = palette_size;
        rep.quantize_rmse = quantize_rmse;
        rep.written_files.push_back(output_path);

        if (auto sr = emit_raster_sidecars(output_path, width, height, eff_dpi_x, eff_dpi_y, opts, rep);
            !sr) {
            return sr.error();
        }
        return rep;
    }

    // Fallback for GDALCreateCopy-only drivers (PNG, JPEG, JP2, GIF).
    core::JobContext job;
    auto rgba = store.read_region(0, 0, width, height, job);
    if (!rgba) return rgba.error();
    return export_raster_rgba(output_path, *rgba, width, height, opts);
#endif
}

}  // namespace gs::io
