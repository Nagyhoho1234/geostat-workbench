// gwpz.cpp — single-file sharing: .gwpz = zip of the .gwproj directory
// (docs/gwproj-v1.md §8). gw_model depends only on gs_core + nlohmann_json, so
// this is a minimal self-contained zip: entries are STORED (no compression;
// the binary sidecars barely compress anyway), names UTF-8, no ZIP64 (files
// and archives up to 4 GiB). unpack_gwpz reads stored entries only.
#include "gw/model/persistence.hpp"
#include "gw/model/utf8_path.hpp"

#include "file_io.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace gw::persistence {

namespace {

namespace pd = detail;

constexpr std::uint32_t kLocalSig = 0x04034b50u;
constexpr std::uint32_t kCentralSig = 0x02014b50u;
constexpr std::uint32_t kEndSig = 0x06054b50u;
constexpr std::uint16_t kUtf8Flag = 0x0800u;
constexpr std::uint64_t kMax32 = 0xFFFFFFFFull;

const std::array<std::uint32_t, 256>& crc_table() {
    static const auto t = [] {
        std::array<std::uint32_t, 256> a{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            a[i] = c;
        }
        return a;
    }();
    return t;
}
std::uint32_t crc_update(std::uint32_t crc, const char* p, std::size_t n) {
    const auto& t = crc_table();
    crc = ~crc;
    for (std::size_t i = 0; i < n; ++i)
        crc = t[(crc ^ static_cast<std::uint8_t>(p[i])) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

void put16(std::string& b, std::uint16_t v) {
    b.push_back(static_cast<char>(v & 0xFFu));
    b.push_back(static_cast<char>(v >> 8));
}
void put32(std::string& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}
std::uint16_t get16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
std::uint32_t get32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

struct EntryInfo {
    std::string name;
    std::uint32_t crc = 0;
    std::uint32_t size = 0;
    std::uint32_t offset = 0;
};

Error zip_error(const std::string& what) { return make_gw_error(ErrorCode::ParseError, "gw.persist.gwpz", what); }

std::string u8name(const std::filesystem::path& p) {
    const auto u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}

}  // namespace

Result<void> pack_gwpz(const std::filesystem::path& dir, const std::filesystem::path& gwpz, bool include_runs) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(Layout{dir}.project_json(), ec))
        return make_gw_error(ErrorCode::FileNotFound, kNotAProject, generic_utf8_of(dir) + " has no project.json");
    const auto top = dir.filename().empty() ? dir.parent_path().filename() : dir.filename();
    std::vector<std::filesystem::path> files;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, ec); it != std::filesystem::recursive_directory_iterator();
         it.increment(ec)) {
        if (ec) return pd::io_error(dir, "cannot list directory: " + ec.message());
        const auto rel = std::filesystem::relative(it->path(), dir, ec);
        if (!include_runs && !rel.empty() && *rel.begin() == "runs") {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        if (rel.extension() == ".tmp") continue;
        files.push_back(rel);
    }
    std::filesystem::path tmp = gwpz;
    tmp += ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return pd::io_error(tmp, "cannot create archive");
    std::vector<EntryInfo> entries;
    std::uint64_t offset = 0;
    std::vector<char> buf(1 << 20);
    for (const auto& rel : files) {
        const auto src = dir / rel;
        const auto size = std::filesystem::file_size(src, ec);
        if (ec || size >= kMax32) return zip_error(generic_utf8_of(src) + ": too large for a .gwpz (4 GiB limit)");
        std::ifstream in(src, std::ios::binary);
        if (!in) return pd::io_error(src, "cannot open");
        std::uint32_t crc = 0;
        while (in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            crc = crc_update(crc, buf.data(), static_cast<std::size_t>(in.gcount()));
        }
        EntryInfo e{u8name(top / rel), crc, static_cast<std::uint32_t>(size), static_cast<std::uint32_t>(offset)};
        if (offset >= kMax32) return zip_error("archive larger than 4 GiB");
        std::string h;
        put32(h, kLocalSig);
        put16(h, 20);
        put16(h, kUtf8Flag);
        put16(h, 0);   // stored
        put16(h, 0);   // time
        put16(h, 0x21);   // date 1980-01-01
        put32(h, e.crc);
        put32(h, e.size);
        put32(h, e.size);
        put16(h, static_cast<std::uint16_t>(e.name.size()));
        put16(h, 0);
        h += e.name;
        out.write(h.data(), static_cast<std::streamsize>(h.size()));
        in.clear();
        in.seekg(0);
        while (in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            out.write(buf.data(), in.gcount());
        }
        offset += h.size() + size;
        entries.push_back(std::move(e));
    }
    std::string cd;
    for (const auto& e : entries) {
        put32(cd, kCentralSig);
        put16(cd, 20);
        put16(cd, 20);
        put16(cd, kUtf8Flag);
        put16(cd, 0);
        put16(cd, 0);
        put16(cd, 0x21);
        put32(cd, e.crc);
        put32(cd, e.size);
        put32(cd, e.size);
        put16(cd, static_cast<std::uint16_t>(e.name.size()));
        put16(cd, 0);
        put16(cd, 0);
        put16(cd, 0);
        put16(cd, 0);
        put32(cd, 0);
        put32(cd, e.offset);
        cd += e.name;
    }
    if (offset + cd.size() >= kMax32 || entries.size() > 0xFFFF) return zip_error("archive too large");
    std::string end;
    put32(end, kEndSig);
    put16(end, 0);
    put16(end, 0);
    put16(end, static_cast<std::uint16_t>(entries.size()));
    put16(end, static_cast<std::uint16_t>(entries.size()));
    put32(end, static_cast<std::uint32_t>(cd.size()));
    put32(end, static_cast<std::uint32_t>(offset));
    put16(end, 0);
    out.write(cd.data(), static_cast<std::streamsize>(cd.size()));
    out.write(end.data(), static_cast<std::streamsize>(end.size()));
    out.close();
    if (!out) return pd::io_error(tmp, "write failed");
    std::filesystem::rename(tmp, gwpz, ec);
    if (ec) return pd::io_error(gwpz, "rename failed: " + ec.message());
    return {};
}

Result<std::filesystem::path> unpack_gwpz(const std::filesystem::path& gwpz, const std::filesystem::path& target) {
    std::error_code ec;
    const auto fsize = std::filesystem::file_size(gwpz, ec);
    if (ec) return make_gw_error(ErrorCode::FileNotFound, kMissingFile, generic_utf8_of(gwpz) + ": not found");
    std::ifstream in(gwpz, std::ios::binary);
    if (!in) return pd::io_error(gwpz, "cannot open");
    const std::uint64_t tail = std::min<std::uint64_t>(fsize, 22 + 0xFFFF);
    std::vector<unsigned char> t(static_cast<std::size_t>(tail));
    in.seekg(static_cast<std::streamoff>(fsize - tail));
    in.read(reinterpret_cast<char*>(t.data()), static_cast<std::streamsize>(tail));
    std::size_t eocd = std::string::npos;
    for (std::size_t i = t.size() >= 22 ? t.size() - 22 + 1 : 0; i-- > 0;)
        if (get32(&t[i]) == kEndSig) {
            eocd = i;
            break;
        }
    if (eocd == std::string::npos) return zip_error("not a zip archive");
    const std::uint16_t count = get16(&t[eocd + 10]);
    const std::uint32_t cd_size = get32(&t[eocd + 12]);
    const std::uint32_t cd_off = get32(&t[eocd + 16]);
    if (std::uint64_t{cd_off} + cd_size > fsize) return zip_error("bad central directory");
    std::vector<unsigned char> cd(cd_size);
    in.seekg(cd_off);
    in.read(reinterpret_cast<char*>(cd.data()), cd_size);
    if (!in) return zip_error("truncated central directory");

    std::optional<std::filesystem::path> project_dir;
    std::size_t pos = 0;
    std::vector<char> buf(1 << 20);
    for (std::uint16_t k = 0; k < count; ++k) {
        if (pos + 46 > cd.size() || get32(&cd[pos]) != kCentralSig) return zip_error("bad central directory entry");
        const std::uint16_t method = get16(&cd[pos + 10]);
        const std::uint32_t crc = get32(&cd[pos + 16]);
        const std::uint32_t csize = get32(&cd[pos + 20]);
        const std::uint32_t usize = get32(&cd[pos + 24]);
        const std::uint16_t nlen = get16(&cd[pos + 28]);
        const std::uint16_t xlen = get16(&cd[pos + 30]);
        const std::uint16_t clen = get16(&cd[pos + 32]);
        const std::uint32_t loff = get32(&cd[pos + 42]);
        if (pos + 46 + nlen > cd.size()) return zip_error("bad entry name");
        const std::string name(reinterpret_cast<const char*>(&cd[pos + 46]), nlen);
        pos += 46u + nlen + xlen + clen;
        if (!name.empty() && name.back() == '/') continue;   // directory entry
        const std::filesystem::path rel(std::u8string(name.begin(), name.end()));
        if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory())
            return zip_error("unsafe entry name '" + name + "'");
        for (const auto& part : rel)
            if (part == "..") return zip_error("unsafe entry name '" + name + "'");
        if (method != 0)
            return make_gw_error(ErrorCode::UnsupportedFormat, kNotImplemented,
                                 "compressed .gwpz entries are not supported ('" + name + "')");
        if (csize != usize) return zip_error("stored entry with differing sizes");
        unsigned char lh[30];
        in.seekg(loff);
        in.read(reinterpret_cast<char*>(lh), 30);
        if (!in || get32(lh) != kLocalSig) return zip_error("bad local header for '" + name + "'");
        const std::uint64_t data_off = std::uint64_t{loff} + 30u + get16(lh + 26) + get16(lh + 28);
        if (data_off + usize > fsize) return zip_error("truncated entry '" + name + "'");
        const auto dest = target / rel;
        std::filesystem::create_directories(dest.parent_path(), ec);
        std::ofstream out(dest, std::ios::binary | std::ios::trunc);
        if (!out) return pd::io_error(dest, "cannot create");
        in.seekg(static_cast<std::streamoff>(data_off));
        std::uint32_t left = usize, c = 0;
        while (left > 0) {
            const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(left, buf.size()));
            in.read(buf.data(), n);
            if (!in) return zip_error("truncated entry '" + name + "'");
            c = crc_update(c, buf.data(), n);
            out.write(buf.data(), n);
            if (!out) return pd::io_error(dest, "write failed");   // N-48
            left -= n;
        }
        if (pd::plain_write_fault()) out.setstate(std::ios::badbit);   // tests: full disk
        out.close();
        if (!out) return pd::io_error(dest, "write failed");
        if (c != crc) return zip_error("CRC mismatch in '" + name + "'");
        if (rel.filename() == "project.json" && (!project_dir || std::distance(rel.begin(), rel.end()) <= 2))
            project_dir = (target / rel).parent_path();
    }
    if (!project_dir) return make_gw_error(ErrorCode::UnsupportedFormat, kNotAProject, "archive holds no project.json");
    return *project_dir;
}

}  // namespace gw::persistence
