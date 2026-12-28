// file_io.cpp — atomic writes, sidecar headers, fault injection, mmap.
#include "file_io.hpp"

#include "gw/model/persistence.hpp"
#include "gw/model/utf8_path.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

static_assert(std::endian::native == std::endian::little,
              "the .gwproj binary sidecars are little-endian; big-endian hosts need byte swapping");

namespace gw::persistence::detail {

namespace {

int g_fault_at = -1;
int g_write_count = 0;

bool fault_now() {
    const int n = g_write_count++;
    return g_fault_at >= 0 && n >= g_fault_at;
}

Error simulated_crash(const std::filesystem::path& p) {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.persist.simulated_crash",
                         "simulated crash while writing " + generic_utf8_of(p));
}

std::filesystem::path tmp_path(const std::filesystem::path& p) {
    std::filesystem::path t = p;
    t += ".tmp";
    return t;
}

FILE* open_file(const std::filesystem::path& p, bool write) {
#ifdef _WIN32
    return _wfopen(p.c_str(), write ? L"wb" : L"rb");
#else
    return std::fopen(p.c_str(), write ? "wb" : "rb");
#endif
}

bool flush_to_disk(FILE* f) {
    if (std::fflush(f) != 0) return false;
#ifdef _WIN32
    return _commit(_fileno(f)) == 0;
#else
    return ::fsync(fileno(f)) == 0;
#endif
}

Result<void> write_tmp(const std::filesystem::path& tmp, std::span<const std::byte> bytes, std::size_t limit) {
    FILE* f = open_file(tmp, true);
    if (!f) return io_error(tmp, "cannot create file");
    const std::size_t n = std::min(limit, bytes.size());
    const bool ok = (n == 0 || std::fwrite(bytes.data(), 1, n, f) == n) && flush_to_disk(f);
    std::fclose(f);
    if (!ok) return io_error(tmp, "write failed");
    return {};
}

Result<void> rename_over(const std::filesystem::path& from, const std::filesystem::path& to) {
#ifdef _WIN32
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return io_error(to, "rename failed (error " + std::to_string(GetLastError()) + ")");
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec) return io_error(to, "rename failed: " + ec.message());
#endif
    return {};
}

}  // namespace

Error corrupt(const std::filesystem::path& p, const std::string& what) {
    return make_gw_error(ErrorCode::ParseError, kCorruptFile, generic_utf8_of(p) + ": " + what);
}
Error io_error(const std::filesystem::path& p, const std::string& what) {
    return make_gw_error(ErrorCode::FileNotFound, "gw.persist.io", generic_utf8_of(p) + ": " + what);
}

void set_write_fault(int n) {
    g_fault_at = n;
    g_write_count = 0;
}
int atomic_write_count() noexcept { return g_write_count; }
bool plain_write_fault() noexcept { return fault_now(); }

Result<void> write_bytes_atomic(const std::filesystem::path& p, std::span<const std::byte> bytes) {
    const auto tmp = tmp_path(p);
    if (fault_now()) {   // leave a torn temporary file behind, as a crash would
        (void)write_tmp(tmp, bytes, bytes.size() / 2);
        return simulated_crash(p);
    }
    if (auto r = write_tmp(tmp, bytes, bytes.size()); !r) return r;
    return rename_over(tmp, p);
}

Result<void> copy_file_atomic(const std::filesystem::path& from, const std::filesystem::path& to) {
    const auto tmp = tmp_path(to);
    if (fault_now()) {
        std::error_code ec;
        std::filesystem::copy_file(from, tmp, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) std::filesystem::resize_file(tmp, std::filesystem::file_size(from, ec) / 2, ec);
        return simulated_crash(to);
    }
    FILE* in = open_file(from, false);
    if (!in) return io_error(from, "cannot open file");
    FILE* out = open_file(tmp, true);
    if (!out) {
        std::fclose(in);
        return io_error(tmp, "cannot create file");
    }
    std::vector<char> buf(1 << 20);
    bool ok = true;
    for (;;) {
        const std::size_t n = std::fread(buf.data(), 1, buf.size(), in);
        if (n > 0 && std::fwrite(buf.data(), 1, n, out) != n) {
            ok = false;
            break;
        }
        if (n < buf.size()) {
            ok = std::ferror(in) == 0;
            break;
        }
    }
    ok = ok && flush_to_disk(out);
    std::fclose(in);
    std::fclose(out);
    if (!ok) return io_error(to, "copy failed");
    return rename_over(tmp, to);
}

Result<std::string> read_file(const std::filesystem::path& p) {
    FILE* f = open_file(p, false);
    if (!f) return make_gw_error(ErrorCode::FileNotFound, kMissingFile, generic_utf8_of(p) + ": cannot open");
    std::string s;
    char buf[65536];
    for (;;) {
        const std::size_t n = std::fread(buf, 1, sizeof buf, f);
        s.append(buf, n);
        if (n < sizeof buf) break;
    }
    const bool err = std::ferror(f) != 0;
    std::fclose(f);
    if (err) return io_error(p, "read failed");
    return s;
}

Result<nlohmann::json> read_json(const std::filesystem::path& p) {
    auto text = read_file(p);
    if (!text) return text.error();
    auto j = nlohmann::json::parse(*text, nullptr, false);
    if (j.is_discarded()) return corrupt(p, "malformed JSON");
    return j;
}

std::string make_sidecar_prefix(std::string_view magic, const nlohmann::json& header, std::size_t align) {
    const std::string h = header.dump();
    std::string out;
    out.append(magic.data(), magic.size());
    std::uint64_t len = h.size();
    char lb[8];
    std::memcpy(lb, &len, 8);
    out.append(lb, 8);
    out += h;
    while (out.size() % align != 0) out.push_back('\0');
    return out;
}

Result<SidecarHeader> read_sidecar_header(const std::filesystem::path& p, std::string_view magic, std::size_t align) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec) return make_gw_error(ErrorCode::FileNotFound, kMissingFile, generic_utf8_of(p) + ": not found");
    FILE* f = open_file(p, false);
    if (!f) return make_gw_error(ErrorCode::FileNotFound, kMissingFile, generic_utf8_of(p) + ": cannot open");
    char head[16];
    if (size < 16 || std::fread(head, 1, 16, f) != 16) {
        std::fclose(f);
        return corrupt(p, "file too short");
    }
    if (std::memcmp(head, magic.data(), 8) != 0) {
        std::fclose(f);
        return corrupt(p, "bad magic");
    }
    std::uint64_t len = 0;
    std::memcpy(&len, head + 8, 8);
    if (len > size - 16 || len > (std::uint64_t{1} << 30)) {
        std::fclose(f);
        return corrupt(p, "bad header length");
    }
    std::string h(static_cast<std::size_t>(len), '\0');
    const bool ok = len == 0 || std::fread(h.data(), 1, h.size(), f) == h.size();
    std::fclose(f);
    if (!ok) return corrupt(p, "truncated header");
    SidecarHeader out;
    out.header = nlohmann::json::parse(h, nullptr, false);
    if (out.header.is_discarded() || !out.header.is_object()) return corrupt(p, "malformed header JSON");
    std::uint64_t off = 16 + len;
    off = (off + align - 1) / align * align;
    out.data_offset = off;
    out.file_size = size;
    return out;
}

// ---- MappedRegion ------------------------------------------------------------------------
MappedRegion::~MappedRegion() { release(); }

MappedRegion::MappedRegion(MappedRegion&& o) noexcept { *this = std::move(o); }

MappedRegion& MappedRegion::operator=(MappedRegion&& o) noexcept {
    if (this != &o) {
        release();
        data_ = std::exchange(o.data_, nullptr);
        base_ = std::exchange(o.base_, nullptr);
        length_ = std::exchange(o.length_, 0);
        view_length_ = std::exchange(o.view_length_, 0);
        file_ = std::exchange(o.file_, nullptr);
        mapping_ = std::exchange(o.mapping_, nullptr);
        fd_ = std::exchange(o.fd_, -1);
    }
    return *this;
}

void MappedRegion::release() noexcept {
#ifdef _WIN32
    if (base_) UnmapViewOfFile(base_);
    if (mapping_) CloseHandle(static_cast<HANDLE>(mapping_));
    if (file_) CloseHandle(static_cast<HANDLE>(file_));
#else
    if (base_) ::munmap(base_, static_cast<std::size_t>(view_length_));
    if (fd_ >= 0) ::close(fd_);
#endif
    data_ = nullptr;
    base_ = nullptr;
    mapping_ = nullptr;
    file_ = nullptr;
    fd_ = -1;
    length_ = view_length_ = 0;
}

Result<MappedRegion> MappedRegion::map(const std::filesystem::path& p, std::uint64_t offset, std::uint64_t length,
                                       bool writable) {
    MappedRegion m;
    if (length == 0) return m;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const std::uint64_t gran = si.dwAllocationGranularity;
    HANDLE f = CreateFileW(p.c_str(), writable ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return io_error(p, "cannot open for mapping");
    m.file_ = f;
    HANDLE mp = CreateFileMappingW(f, nullptr, writable ? PAGE_READWRITE : PAGE_READONLY, 0, 0, nullptr);
    if (!mp) return io_error(p, "CreateFileMapping failed (error " + std::to_string(GetLastError()) + ")");
    m.mapping_ = mp;
    const std::uint64_t base_off = offset / gran * gran;
    const std::uint64_t delta = offset - base_off;
    m.view_length_ = length + delta;
    void* v = MapViewOfFile(mp, writable ? FILE_MAP_WRITE : FILE_MAP_READ, static_cast<DWORD>(base_off >> 32),
                            static_cast<DWORD>(base_off & 0xFFFFFFFFu), static_cast<SIZE_T>(m.view_length_));
    if (!v) return io_error(p, "MapViewOfFile failed (error " + std::to_string(GetLastError()) + ")");
    m.base_ = v;
    m.data_ = static_cast<std::byte*>(v) + delta;
#else
    const auto page = static_cast<std::uint64_t>(::sysconf(_SC_PAGESIZE));
    const int fd = ::open(p.c_str(), writable ? O_RDWR : O_RDONLY);
    if (fd < 0) return io_error(p, "cannot open for mapping");
    m.fd_ = fd;
    const std::uint64_t base_off = offset / page * page;
    const std::uint64_t delta = offset - base_off;
    m.view_length_ = length + delta;
    void* v = ::mmap(nullptr, static_cast<std::size_t>(m.view_length_), writable ? (PROT_READ | PROT_WRITE) : PROT_READ,
                     MAP_SHARED, fd, static_cast<off_t>(base_off));
    if (v == MAP_FAILED) return io_error(p, "mmap failed");
    m.base_ = v;
    m.data_ = static_cast<std::byte*>(v) + delta;
#endif
    m.length_ = length;
    return m;
}

Result<void> MappedRegion::flush() {
    if (!base_) return {};
#ifdef _WIN32
    if (!FlushViewOfFile(base_, static_cast<SIZE_T>(view_length_)))
        return make_gw_error(ErrorCode::InvalidArgument, "gw.persist.io", "FlushViewOfFile failed");
    if (file_ && !FlushFileBuffers(static_cast<HANDLE>(file_)))
        return make_gw_error(ErrorCode::InvalidArgument, "gw.persist.io", "FlushFileBuffers failed");
#else
    if (::msync(base_, static_cast<std::size_t>(view_length_), MS_SYNC) != 0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.persist.io", "msync failed");
#endif
    return {};
}

}  // namespace gw::persistence::detail
