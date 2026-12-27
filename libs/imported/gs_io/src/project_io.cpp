// =============================================================================
//  gs_io/project_io.cpp — Native .gproj atomic ZIP+SQLite container, .bak
//  backup & auto-recovery WAL. Task T-032 (WS-03, Milestone M1).
//  Spec: Doc 04 §1, Ch. 1 & 33.
// =============================================================================

#include "project_io.hpp"

#include "gs_io_internal.hpp"
#include "surfer_grd.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifndef GS_IO_HAS_LIBZIP
#define GS_IO_HAS_LIBZIP 0
#endif
#ifndef GS_IO_HAS_SQLITE3
#define GS_IO_HAS_SQLITE3 0
#endif

#if GS_IO_HAS_LIBZIP
#include <zip.h>
#endif
#if GS_IO_HAS_SQLITE3
#include <sqlite3.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <cmath>
#include <exception>
#include <optional>
#include <tuple>
#include <variant>

namespace gs::io {

// =============================================================================
//  Shared internal helpers (declared in gs_io_internal.hpp)
// =============================================================================
namespace detail {

namespace {
std::atomic<std::uint64_t> g_temp_counter{0};

std::uint64_t process_id() noexcept {
#ifdef _WIN32
    return static_cast<std::uint64_t>(::GetCurrentProcessId());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

// Per-process random salt so two processes (or a restarted one reusing a PID)
// never pick the same temp name.
std::uint64_t process_salt() {
    static const std::uint64_t salt = [] {
        std::uint64_t s = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        try {
            std::random_device rd;
            s ^= (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd());
        } catch (...) {
            // random_device unavailable: fall back to clock + address entropy.
            s ^= reinterpret_cast<std::uintptr_t>(&g_temp_counter);
        }
        return s;
    }();
    return salt;
}

std::string to_hex(std::uint64_t v) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = kDigits[v & 0xF];
        v >>= 4;
    }
    return out;
}
} // namespace

std::filesystem::path make_unique_temp_path(const std::filesystem::path& dest) {
    const std::uint64_t n = g_temp_counter.fetch_add(1, std::memory_order_relaxed);
    // SplitMix64 finaliser over (salt, pid, counter): distinct per process and
    // call, and unpredictable. Only 8 hex digits are used to keep the suffix
    // short (".~xxxxxxxx", 10 chars) so long paths stay under MAX_PATH.
    std::uint64_t z = process_salt() ^ (process_id() << 32) ^ (n * 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z ^= z >> 31;
    std::filesystem::path p = dest;
    p += ".~" + to_hex(z).substr(8);
    return p;
}

bool is_temp_name_for(const std::filesystem::path& dest_filename,
                      const std::filesystem::path& name) {
    const auto& d = dest_filename.native();
    const auto& n = name.native();
    using Ch = std::filesystem::path::value_type;
    if (d.empty() || n.size() != d.size() + 10) return false;
    if (n.compare(0, d.size(), d) != 0) return false;
    if (n[d.size()] != Ch('.') || n[d.size() + 1] != Ch('~')) return false;
    for (std::size_t i = d.size() + 2; i < n.size(); ++i) {
        const Ch c = n[i];
        const bool hex = (c >= Ch('0') && c <= Ch('9')) || (c >= Ch('a') && c <= Ch('f'));
        if (!hex) return false;
    }
    return true;
}

std::size_t sweep_stale_temp_files(const std::filesystem::path& dest,
                                   std::uint64_t min_age_seconds) noexcept {
    std::size_t removed = 0;
    try {
        const std::filesystem::path name = dest.filename();
        if (name.empty()) return 0;
        std::filesystem::path dir = dest.parent_path();
        if (dir.empty()) dir = ".";
#ifdef _WIN32
        // Let the file system filter by name: enumerating a whole directory
        // per save is slow on network shares. '?' has DOS quirks, so every
        // hit is re-checked against the exact pattern.
        const std::wstring pattern = (dir / name).native() + L".~????????";
        WIN32_FIND_DATAW fd{};
        const HANDLE h = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                            FindExSearchNameMatch, nullptr, 0);
        if (h == INVALID_HANDLE_VALUE) return 0;
        FILETIME now_ft{};
        ::GetSystemTimeAsFileTime(&now_ft);
        const std::uint64_t now = (static_cast<std::uint64_t>(now_ft.dwHighDateTime) << 32) |
                                  now_ft.dwLowDateTime;
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            if (!is_temp_name_for(name, std::filesystem::path(fd.cFileName))) continue;
            const std::uint64_t written =
                (static_cast<std::uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                fd.ftLastWriteTime.dwLowDateTime;
            // FILETIME counts 100 ns ticks.
            if (now < written || (now - written) / 10'000'000ULL < min_age_seconds) continue;
            if (::DeleteFileW((dir / fd.cFileName).c_str()) != 0) ++removed;
        } while (::FindNextFileW(h, &fd) != 0);
        ::FindClose(h);
#else
        std::error_code ec;
        const auto now = std::filesystem::file_time_type::clock::now();
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end;
             it.increment(ec)) {
            if (!is_temp_name_for(name, it->path().filename())) continue;
            std::error_code fec;
            if (!it->is_regular_file(fec) || fec) continue;
            const auto written = it->last_write_time(fec);
            if (fec || written > now) continue;
            const auto age =
                std::chrono::duration_cast<std::chrono::seconds>(now - written).count();
            if (age < 0 || static_cast<std::uint64_t>(age) < min_age_seconds) continue;
            if (std::filesystem::remove(it->path(), fec) && !fec) ++removed;
        }
#endif
    } catch (...) {
        // best effort only
    }
    return removed;
}

namespace {

#ifdef _WIN32
// Errors a rename-over reports while another process has the destination (or,
// briefly, the freshly written temp file) open without FILE_SHARE_DELETE.
[[nodiscard]] bool is_sharing_error(DWORD err) noexcept {
    return err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION ||
           err == ERROR_LOCK_VIOLATION || err == ERROR_UNABLE_TO_REMOVE_REPLACED ||
           err == ERROR_UNABLE_TO_MOVE_REPLACEMENT || err == ERROR_USER_MAPPED_FILE;
}

// One replacement attempt; returns ERROR_SUCCESS or the Win32 error.
[[nodiscard]] DWORD replace_once(const std::filesystem::path& src,
                                 const std::filesystem::path& dst, ReplaceMode mode) noexcept {
    if (mode == ReplaceMode::KeepDestMetadata) {
        const DWORD attrs = ::GetFileAttributesW(dst.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            if (::ReplaceFileW(dst.c_str(), src.c_str(), nullptr,
                               REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS,
                               nullptr, nullptr) != 0) {
                return ERROR_SUCCESS;
            }
            // With no backup file both names are left untouched on failure;
            // fall through to a plain rename (ReplaceFileW is not implemented
            // by every file system / SMB server).
        }
    }
    if (::MoveFileExW(src.c_str(), dst.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
        return ERROR_SUCCESS;
    }
    return ::GetLastError();
}
#endif

} // namespace

bool atomic_replace_file(const std::filesystem::path& src,
                         const std::filesystem::path& dst,
                         std::error_code& ec,
                         ReplaceMode mode,
                         bool* locked) {
    ec.clear();
    if (locked != nullptr) *locked = false;
#ifdef _WIN32
    // 10 attempts, 5+10+20+40+80+100*4 = 555 ms of back-off in the worst case.
    constexpr int kAttempts = 10;
    DWORD delay_ms = 5;
    DWORD err = ERROR_SUCCESS;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        err = replace_once(src, dst, mode);
        if (err == ERROR_SUCCESS) return true;
        if (!is_sharing_error(err)) break;
        // A read-only destination is a permanent ERROR_ACCESS_DENIED: do not
        // sit out the whole back-off for it.
        const DWORD attrs = ::GetFileAttributesW(dst.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES &&
            (attrs & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
            ec = std::error_code(static_cast<int>(err), std::system_category());
            return false;
        }
        if (attempt + 1 < kAttempts) {
            ::Sleep(delay_ms);
            delay_ms = std::min<DWORD>(delay_ms * 2, 100);
        }
    }
    ec = std::error_code(static_cast<int>(err), std::system_category());
    if (locked != nullptr && is_sharing_error(err)) {
        // Still refused after the back-off. Tell "somebody has it open" from
        // "no permission": asking for DELETE access while sharing everything
        // fails with ERROR_SHARING_VIOLATION only in the former case. Either
        // end of the rename can be the one that is held open (the source is,
        // when an open project is moved to its .bak).
        enum class Probe { Free, HeldOpen, Other };
        const auto probe = [](const std::filesystem::path& p) noexcept {
            const HANDLE h = ::CreateFileW(p.c_str(), DELETE,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                ::CloseHandle(h);
                return Probe::Free;
            }
            return ::GetLastError() == ERROR_SHARING_VIOLATION ? Probe::HeldOpen : Probe::Other;
        };
        const Probe d = probe(dst);
        const Probe s = probe(src);
        // Both openable for DELETE by now: the holder let go just after the
        // last attempt, which still means "it was open elsewhere".
        *locked = d == Probe::HeldOpen || s == Probe::HeldOpen ||
                  (d == Probe::Free && s == Probe::Free);
    }
    return false;
#else
    (void)mode;
    std::filesystem::rename(src, dst, ec);
    return !ec;
#endif
}

std::string AtomicWriteOutcome::detail() const {
    std::string text = ec ? ec.message() : std::string();
    if (dest_locked) {
        if (!text.empty()) text += " - ";
        text += "the file is open in another program; close it there and save again";
    }
    return text;
}

namespace {

// --- Minimal native file handle (exclusive create, full write, durable
//     flush). std::ofstream offers neither a portable "fail if it exists"
//     nor a way to flush the OS cache to the device. --------------------------
class NativeFile {
public:
    NativeFile() = default;
    NativeFile(const NativeFile&) = delete;
    NativeFile& operator=(const NativeFile&) = delete;
    ~NativeFile() { (void)close(); }

    // Creates `p` for writing; fails with file_exists when it already exists.
    [[nodiscard]] bool create_new(const std::filesystem::path& p, std::error_code& ec) {
#ifdef _WIN32
        h_ = ::CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) {
            const DWORD err = ::GetLastError();
            ec = (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS)
                     ? std::make_error_code(std::errc::file_exists)
                     : std::error_code(static_cast<int>(err), std::system_category());
            return false;
        }
#else
        do {
            fd_ = ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        } while (fd_ < 0 && errno == EINTR);
        if (fd_ < 0) {
            ec = std::error_code(errno, std::generic_category());
            return false;
        }
#endif
        ec.clear();
        return true;
    }

    // Opens an existing file for overwriting from offset 0 while tolerating
    // other handles on it (the in-place fallback).
    [[nodiscard]] bool open_existing_shared(const std::filesystem::path& p, std::error_code& ec) {
#ifdef _WIN32
        h_ = ::CreateFileW(p.c_str(), GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) {
            ec = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
            return false;
        }
#else
        do {
            fd_ = ::open(p.c_str(), O_WRONLY | O_CLOEXEC);
        } while (fd_ < 0 && errno == EINTR);
        if (fd_ < 0) {
            ec = std::error_code(errno, std::generic_category());
            return false;
        }
#endif
        ec.clear();
        return true;
    }

    [[nodiscard]] bool write_all(std::span<const std::uint8_t> bytes, std::error_code& ec) {
        const std::uint8_t* p = bytes.data();
        std::size_t left = bytes.size();
        while (left > 0) {
#ifdef _WIN32
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(left, 1u << 30));
            DWORD done = 0;
            if (::WriteFile(h_, p, chunk, &done, nullptr) == 0) {
                ec = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
                return false;
            }
            if (done == 0) {
                ec = std::make_error_code(std::errc::io_error);
                return false;
            }
#else
            const ssize_t done = ::write(fd_, p, std::min<std::size_t>(left, 1u << 30));
            if (done < 0) {
                if (errno == EINTR) continue;
                ec = std::error_code(errno, std::generic_category());
                return false;
            }
            if (done == 0) {
                ec = std::make_error_code(std::errc::io_error);
                return false;
            }
#endif
            p += done;
            left -= static_cast<std::size_t>(done);
        }
        ec.clear();
        return true;
    }

    // Cuts the file off at the current write position.
    [[nodiscard]] bool truncate_here(std::error_code& ec) {
#ifdef _WIN32
        if (::SetEndOfFile(h_) == 0) {
            ec = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
            return false;
        }
#else
        const off_t pos = ::lseek(fd_, 0, SEEK_CUR);
        if (pos < 0 || ::ftruncate(fd_, pos) != 0) {
            ec = std::error_code(errno, std::generic_category());
            return false;
        }
#endif
        ec.clear();
        return true;
    }

    // Forces the written data to stable storage, so the rename that follows
    // can never expose a file whose blocks were still only in the page cache
    // when the machine lost power.
    [[nodiscard]] bool sync(std::error_code& ec) {
#ifdef _WIN32
        if (::FlushFileBuffers(h_) == 0) {
            ec = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
            return false;
        }
#else
        int rc = 0;
        do {
            rc = ::fsync(fd_);
        } while (rc != 0 && errno == EINTR);
        // Some file systems (FUSE, certain network mounts) do not implement
        // fsync; that is not a write failure.
        if (rc != 0 && errno != EINVAL && errno != ENOTSUP && errno != EROFS) {
            ec = std::error_code(errno, std::generic_category());
            return false;
        }
#endif
        ec.clear();
        return true;
    }

#ifndef _WIN32
    // Gives the new file the permission bits of the file it is about to
    // replace (rename() would otherwise reset them to 0666 & ~umask).
    void copy_mode_from(const std::filesystem::path& existing) noexcept {
        struct stat st {};
        if (::stat(existing.c_str(), &st) == 0) (void)::fchmod(fd_, st.st_mode & 07777);
    }
#endif

    [[nodiscard]] bool close() noexcept {
#ifdef _WIN32
        if (h_ == INVALID_HANDLE_VALUE) return true;
        const bool ok = ::CloseHandle(h_) != 0;
        h_ = INVALID_HANDLE_VALUE;
        return ok;
#else
        if (fd_ < 0) return true;
        const bool ok = ::close(fd_) == 0;
        fd_ = -1;
        return ok;
#endif
    }

private:
#ifdef _WIN32
    HANDLE h_{INVALID_HANDLE_VALUE};
#else
    int fd_{-1};
#endif
};

void remove_quietly(const std::filesystem::path& p) noexcept {
    std::error_code ec;
    std::filesystem::remove(p, ec);
}

// Runs the stale-temp sweep at most once per destination and process (the
// set is bounded; past the bound the sweep simply stops being attempted).
void sweep_stale_temp_files_once(const std::filesystem::path& dest) noexcept {
    try {
        static std::mutex mutex;
        static std::set<std::filesystem::path::string_type> swept;
        constexpr std::size_t kMaxRemembered = 4096;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            if (swept.size() >= kMaxRemembered) return;
            if (!swept.insert(dest.native()).second) return;
        }
        (void)sweep_stale_temp_files(dest);
    } catch (...) {
        // best effort only
    }
}

#ifndef _WIN32
// Makes the rename itself durable (best effort).
void sync_parent_directory(const std::filesystem::path& dest) noexcept {
    std::filesystem::path dir = dest.parent_path();
    if (dir.empty()) dir = ".";
    const int fd = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    (void)::fsync(fd);
    (void)::close(fd);
}
#endif

} // namespace

AtomicWriteOutcome atomic_write_file(const std::filesystem::path& dest,
                                     std::span<const std::uint8_t> bytes,
                                     AtomicWriteOptions options) {
    AtomicWriteOutcome out;
    sweep_stale_temp_files_once(dest);

    // 1. Exclusive temp file next to the destination (same volume, so the
    //    final rename is atomic).
    std::filesystem::path tmp;
    NativeFile file;
    constexpr int kNameAttempts = 16;
    for (int attempt = 0;; ++attempt) {
        tmp = make_unique_temp_path(dest);
        if (file.create_new(tmp, out.ec)) break;
        if (out.ec != std::errc::file_exists || attempt + 1 >= kNameAttempts) {
            out.failed = AtomicWriteStage::OpenTemp;
            return out;
        }
    }
#ifndef _WIN32
    file.copy_mode_from(dest);
#endif

    // 2. Contents, flushed to the device before the rename.
    if (!file.write_all(bytes, out.ec) || !file.sync(out.ec)) {
        (void)file.close();
        remove_quietly(tmp);
        out.failed = AtomicWriteStage::WriteTemp;
        return out;
    }
    if (!file.close()) {
        out.ec = std::make_error_code(std::errc::io_error);
        remove_quietly(tmp);
        out.failed = AtomicWriteStage::WriteTemp;
        return out;
    }

    // 3. Swap it in.
    if (atomic_replace_file(tmp, dest, out.ec, ReplaceMode::KeepDestMetadata, &out.dest_locked)) {
#ifndef _WIN32
        sync_parent_directory(dest);
#endif
        return out;
    }
    remove_quietly(tmp);

    // 4. Optional fallback: the destination is held open by another program
    //    that still shares write access (the usual case for viewers), so
    //    overwrite its contents through a second handle, as a plain
    //    std::ofstream save would have done.
    if (options.allow_in_place_fallback && out.dest_locked) {
        std::error_code ec;
        NativeFile in_place;
        if (in_place.open_existing_shared(dest, ec) && in_place.write_all(bytes, ec) &&
            in_place.truncate_here(ec) && in_place.sync(ec) && in_place.close()) {
            out.ec.clear();
            out.dest_locked = false;
            out.wrote_in_place = true;
            return out;
        }
        // Keep the error of the rename: it names the actual problem.
    }
    out.failed = AtomicWriteStage::Replace;
    return out;
}

} // namespace detail

namespace {

// =============================================================================
//  Small utilities
// =============================================================================

std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[maybe_unused]] int compute_deflate_level(std::uint32_t level) noexcept {
    if (level == 0) return 0; // libzip default
    if (level > 9) return 9;
    return static_cast<int>(level);
}

// Validates an embedded asset id: non-empty, <= 128 chars, [A-Za-z0-9_.-],
// no path separators, no leading '.' / "..".
bool is_valid_asset_id(std::string_view id) noexcept {
    if (id.empty() || id.size() > 128) return false;
    if (id == "." || id == "..") return false;
    if (id.front() == '.') return false;
    for (char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                     || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

bool has_suffix(std::string_view s, std::string_view suffix) noexcept {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

bool has_prefix(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

// --- Base64 (RFC 4648, standard alphabet, with padding) ----------------------
std::string base64_encode(std::span<const std::uint8_t> data) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= data.size()) {
        const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16)
                              | (static_cast<std::uint32_t>(data[i + 1]) << 8)
                              | static_cast<std::uint32_t>(data[i + 2]);
        out.push_back(kAlphabet[(v >> 18) & 0x3Fu]);
        out.push_back(kAlphabet[(v >> 12) & 0x3Fu]);
        out.push_back(kAlphabet[(v >> 6) & 0x3Fu]);
        out.push_back(kAlphabet[v & 0x3Fu]);
        i += 3;
    }
    const size_t rem = data.size() - i;
    if (rem == 1) {
        const std::uint32_t v = static_cast<std::uint32_t>(data[i]) << 16;
        out.push_back(kAlphabet[(v >> 18) & 0x3Fu]);
        out.push_back(kAlphabet[(v >> 12) & 0x3Fu]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16)
                              | (static_cast<std::uint32_t>(data[i + 1]) << 8);
        out.push_back(kAlphabet[(v >> 18) & 0x3Fu]);
        out.push_back(kAlphabet[(v >> 12) & 0x3Fu]);
        out.push_back(kAlphabet[(v >> 6) & 0x3Fu]);
        out.push_back('=');
    }
    return out;
}

int base64_value(char c) noexcept {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

bool base64_decode(std::string_view text, std::vector<std::uint8_t>& out) {
    out.clear();
    if (text.size() % 4 != 0) return false;
    out.reserve((text.size() / 4) * 3);
    size_t i = 0;
    while (i < text.size()) {
        const char c0 = text[i];
        const char c1 = text[i + 1];
        const char c2 = text[i + 2];
        const char c3 = text[i + 3];
        if (c0 == '=' || c1 == '=') return false;
        const int v0 = base64_value(c0);
        const int v1 = base64_value(c1);
        if (v0 < 0 || v1 < 0) return false;
        std::uint32_t v = (static_cast<std::uint32_t>(v0) << 18)
                        | (static_cast<std::uint32_t>(v1) << 12);
        const bool last = (i + 4 == text.size());
        if (c2 == '=') {
            if (!last || c3 != '=') return false;
            out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
        } else {
            const int v2 = base64_value(c2);
            if (v2 < 0) return false;
            v |= static_cast<std::uint32_t>(v2) << 6;
            if (c3 == '=') {
                if (!last) return false;
                out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
                out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
            } else {
                const int v3 = base64_value(c3);
                if (v3 < 0) return false;
                v |= static_cast<std::uint32_t>(v3);
                out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
                out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
                out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
            }
        }
        i += 4;
    }
    return true;
}

// --- PNG validation (signature + IHDR chunk) ------------------------------------
bool is_valid_png(std::span<const std::uint8_t> bytes) noexcept {
    static constexpr std::uint8_t kSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes.size() < 33) return false;
    if (std::memcmp(bytes.data(), kSig, 8) != 0) return false;
    // First chunk must be IHDR (4-byte length, "IHDR", width, height, ...).
    if (std::memcmp(bytes.data() + 12, "IHDR", 4) != 0) return false;
    const std::uint32_t w = (static_cast<std::uint32_t>(bytes[16]) << 24)
                          | (static_cast<std::uint32_t>(bytes[17]) << 16)
                          | (static_cast<std::uint32_t>(bytes[18]) << 8)
                          | static_cast<std::uint32_t>(bytes[19]);
    const std::uint32_t h = (static_cast<std::uint32_t>(bytes[20]) << 24)
                          | (static_cast<std::uint32_t>(bytes[21]) << 16)
                          | (static_cast<std::uint32_t>(bytes[22]) << 8)
                          | static_cast<std::uint32_t>(bytes[23]);
    return w > 0 && h > 0;
}

// =============================================================================
//  File helpers
// =============================================================================

core::Result<std::vector<std::uint8_t>> read_all_bytes(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        return core::make_error(core::ErrorCode::FileNotFound,
                                "Unable to open file for reading", path_to_utf8(path));
    }
    const std::streamoff sz = ifs.tellg();
    if (sz < 0) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Failed to determine file size", path_to_utf8(path));
    }
    std::vector<std::uint8_t> buf(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    if (sz > 0 && !ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz))) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Failed reading file bytes", path_to_utf8(path));
    }
    return buf;
}

std::filesystem::path make_temp_path(const std::filesystem::path& dest) {
    return detail::make_unique_temp_path(dest);
}

bool path_exists(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::exists(p, ec);
}

core::Error fs_error(core::ErrorCode code, std::string message, const std::filesystem::path& p,
                     const std::error_code& ec) {
    return core::make_error(code, std::move(message), path_to_utf8(p) + ": " + ec.message());
}

using detail::atomic_replace_file;

// =============================================================================
//  ZIP writer / reader (libzip)
// =============================================================================

struct ZipEntry {
    std::string name;
    const std::vector<std::uint8_t>* data{nullptr};
    bool deflate{true};
};

core::Result<void> write_zip_archive(const std::filesystem::path& file_path,
                                     const std::vector<ZipEntry>& entries,
                                     std::uint32_t deflate_level) {
#if !GS_IO_HAS_LIBZIP
    (void)file_path; (void)entries; (void)deflate_level;
    return core::make_error(core::ErrorCode::UnsupportedFormat,
                            "libzip support was not compiled in for .gproj writing");
#else
    const std::string p_u8 = path_to_utf8(file_path);
    int zerr = 0;
    zip_t* zip = zip_open(p_u8.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &zerr);
    if (zip == nullptr) {
        zip_error_t em;
        zip_error_init_with_code(&em, zerr);
        const std::string msg = zip_error_strerror(&em);
        zip_error_fini(&em);
        return core::make_error(core::ErrorCode::ParseError,
                                "Unable to create .gproj archive", p_u8 + ": " + msg);
    }

    const int level = compute_deflate_level(deflate_level);
    for (const ZipEntry& e : entries) {
        zip_source_t* src = zip_source_buffer(zip, e.data->data(),
                                              static_cast<zip_uint64_t>(e.data->size()), 0);
        if (src == nullptr) {
            const std::string msg = zip_strerror(zip);
            zip_discard(zip);
            return core::make_error(core::ErrorCode::OutOfMemory,
                                    "Unable to allocate ZIP source buffer", e.name + ": " + msg);
        }
        const zip_int64_t idx = zip_file_add(zip, e.name.c_str(), src, ZIP_FL_OVERWRITE);
        if (idx < 0) {
            const std::string msg = zip_strerror(zip);
            zip_source_free(src);
            zip_discard(zip);
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unable to add entry to .gproj archive", e.name + ": " + msg);
        }
        // Fixed entry timestamp (1980-01-01 00:00, the DOS epoch) so the archive
        // bytes depend only on the content: the save time is already recorded in
        // manifest.json, and libzip's default (current time, 2 s resolution) made
        // two saves of the same document differ when they straddled a boundary.
        if (zip_file_set_dostime(zip, static_cast<zip_uint64_t>(idx), 0x0000, 0x0021, 0) != 0) {
            const std::string msg = zip_strerror(zip);
            zip_discard(zip);
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unable to set ZIP entry time", e.name + ": " + msg);
        }
        const zip_int32_t method = e.deflate ? ZIP_CM_DEFLATE : ZIP_CM_STORE;
        if (zip_set_file_compression(zip, static_cast<zip_uint64_t>(idx), method,
                                     static_cast<zip_uint32_t>(level)) != 0) {
            const std::string msg = zip_strerror(zip);
            zip_discard(zip);
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unable to set ZIP compression method", e.name + ": " + msg);
        }
    }

    if (zip_close(zip) != 0) {
        const std::string msg = zip_strerror(zip);
        zip_discard(zip);
        return core::make_error(core::ErrorCode::ParseError,
                                "Unable to finalize .gproj archive", p_u8 + ": " + msg);
    }
    return core::ok_result();
#endif
}

struct ZipArchive {
#if GS_IO_HAS_LIBZIP
    zip_t* zip{nullptr};
    std::map<std::string, zip_uint64_t> by_name;
#else
    std::map<std::string, std::uint64_t> by_name;
#endif
    std::uint64_t file_size{0};  // size of the archive on disk (0 = unknown)

    ZipArchive() = default;
    ZipArchive(const ZipArchive&) = delete;
    ZipArchive& operator=(const ZipArchive&) = delete;
    ~ZipArchive() {
#if GS_IO_HAS_LIBZIP
        if (zip != nullptr) zip_close(zip);
#endif
    }
};

core::Result<std::unique_ptr<ZipArchive>> open_zip_archive(const std::filesystem::path& path) {
#if !GS_IO_HAS_LIBZIP
    (void)path;
    return core::make_error(core::ErrorCode::UnsupportedFormat,
                            "libzip support was not compiled in for .gproj reading");
#else
    const std::string p_u8 = path_to_utf8(path);
    // Check "PK" ZIP magic with a 2-byte read instead of loading the entire
    // .gproj container into RAM.
    {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) {
            return core::make_error(core::ErrorCode::FileNotFound,
                                    "Unable to open file for reading", p_u8);
        }
        char magic[2] = {0, 0};
        ifs.read(magic, 2);
        if (ifs.gcount() < 2 || magic[0] != 'P' || magic[1] != 'K') {
            return core::make_error(core::ErrorCode::UnsupportedFormat,
                                    "File is not a .gproj ZIP container", p_u8);
        }
    }
    int zerr = 0;
    zip_t* zip = zip_open(p_u8.c_str(), ZIP_RDONLY, &zerr);
    if (zip == nullptr) {
        zip_error_t em;
        zip_error_init_with_code(&em, zerr);
        const std::string msg = zip_error_strerror(&em);
        zip_error_fini(&em);
        return core::make_error(core::ErrorCode::ParseError,
                                "Corrupt .gproj archive", p_u8 + ": " + msg);
    }
    auto archive = std::make_unique<ZipArchive>();
    archive->zip = zip;
    {
        std::error_code size_ec;
        const auto on_disk = std::filesystem::file_size(path, size_ec);
        if (!size_ec) archive->file_size = static_cast<std::uint64_t>(on_disk);
    }
    const zip_int64_t n = zip_get_num_entries(zip, 0);
    if (n < 0) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Unable to enumerate .gproj entries", p_u8);
    }
    for (zip_int64_t i = 0; i < n; ++i) {
        const char* name = zip_get_name(zip, static_cast<zip_uint64_t>(i), 0);
        if (name == nullptr) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unreadable .gproj entry name", p_u8);
        }
        archive->by_name.emplace(std::string(name), static_cast<zip_uint64_t>(i));
    }
    return std::unique_ptr<ZipArchive>(std::move(archive));
#endif
}

core::Result<std::vector<std::uint8_t>> read_zip_entry(const ZipArchive& archive,
                                                       const std::string& name) {
#if !GS_IO_HAS_LIBZIP
    (void)archive; (void)name;
    return core::make_error(core::ErrorCode::UnsupportedFormat,
                            "libzip support was not compiled in for .gproj reading");
#else
    const auto it = archive.by_name.find(name);
    if (it == archive.by_name.end()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Missing entry in .gproj archive", name);
    }
    zip_stat_t st{};
    if (zip_stat_index(archive.zip, it->second, 0, &st) != 0) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Unable to stat .gproj entry", name);
    }
    const std::uint64_t cap = detail::zip_entry_byte_cap();
    if ((st.valid & ZIP_STAT_SIZE) == 0 || st.size > cap ||
        st.size > static_cast<zip_uint64_t>(std::numeric_limits<size_t>::max())) {
        return core::make_error(core::ErrorCode::OutOfMemory,
                                "ZIP entry size is unknown or exceeds the per-entry limit",
                                name + ": " + std::to_string(st.size) + " > " + std::to_string(cap));
    }
    zip_file_t* f = zip_fopen_index(archive.zip, it->second, 0);
    if (f == nullptr) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Unable to open .gproj entry", name);
    }
    // The central-directory size is attacker-controlled: never allocate it up
    // front. Grow the buffer with the bytes actually decompressed instead.
    const size_t expected = static_cast<size_t>(st.size);
    std::vector<std::uint8_t> out;
    try {
        out.resize(static_cast<size_t>(detail::zip_initial_buffer_size(
            expected, (st.valid & ZIP_STAT_COMP_SIZE) != 0, st.comp_size, archive.file_size)));
        size_t done = 0;
        while (done < expected) {
            if (done == out.size()) {
                out.resize(std::min(expected, std::max<size_t>(out.size() * 2, 4096)));
            }
            const zip_int64_t got = zip_fread(f, out.data() + done, out.size() - done);
            if (got < 0) {
                zip_fclose(f);
                return core::make_error(core::ErrorCode::ParseError,
                                        "Failed reading .gproj entry", name);
            }
            if (got == 0) break;
            done += static_cast<size_t>(got);
        }
        zip_fclose(f);
        f = nullptr;
        if (done != expected) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Truncated .gproj entry", name);
        }
        out.resize(done);
    } catch (const std::bad_alloc&) {
        if (f != nullptr) zip_fclose(f);
        return core::make_error(core::ErrorCode::OutOfMemory,
                                "Out of memory reading .gproj entry", name);
    }
    return out;
#endif
}

std::string to_text(std::span<const std::uint8_t> bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

// =============================================================================
//  SQLite table codec
// =============================================================================

#if GS_IO_HAS_SQLITE3
struct SqliteDb {
    sqlite3* db{nullptr};
    SqliteDb() = default;
    SqliteDb(const SqliteDb&) = delete;
    SqliteDb& operator=(const SqliteDb&) = delete;
    ~SqliteDb() {
        if (db != nullptr) sqlite3_close(db);
    }
};

struct SqliteStmt {
    sqlite3_stmt* stmt{nullptr};
    SqliteStmt() = default;
    SqliteStmt(const SqliteStmt&) = delete;
    SqliteStmt& operator=(const SqliteStmt&) = delete;
    ~SqliteStmt() {
        if (stmt != nullptr) sqlite3_finalize(stmt);
    }
};

std::string quote_ident(std::string_view ident) {
    std::string out = "\"";
    for (char c : ident) {
        if (c == '"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

const char* sql_type_name(ColumnType t) noexcept {
    switch (t) {
        case ColumnType::Real: return "REAL";
        case ColumnType::Integer: return "INTEGER";
        case ColumnType::Text: return "TEXT";
        case ColumnType::Blob: return "BLOB";
    }
    return "REAL";
}

std::optional<ColumnType> column_type_from_name(std::string_view s) noexcept {
    if (s == "Real" || s == "REAL" || s == "real") return ColumnType::Real;
    if (s == "Integer" || s == "INTEGER" || s == "integer") return ColumnType::Integer;
    if (s == "Text" || s == "TEXT" || s == "text") return ColumnType::Text;
    if (s == "Blob" || s == "BLOB" || s == "blob") return ColumnType::Blob;
    return std::nullopt;
}

std::string column_type_to_name(ColumnType t) {
    switch (t) {
        case ColumnType::Real: return "Real";
        case ColumnType::Integer: return "Integer";
        case ColumnType::Text: return "Text";
        case ColumnType::Blob: return "Blob";
    }
    return "Real";
}
#endif  // GS_IO_HAS_SQLITE3

// Lower-cased name used for duplicate detection (SQLite identifiers are
// case-insensitive).
std::string ascii_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

core::Result<void> validate_table_structure(const ProjectTable& table) {
    if (!is_valid_asset_id(table.id)) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Invalid embedded table id", table.id);
    }
    if (table.columns.empty()) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Project table has no columns", table.id);
    }
    std::vector<std::string> seen;
    seen.reserve(table.columns.size());
    for (const ProjectColumn& col : table.columns) {
        if (col.name.empty()) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Project table column has an empty name", table.id);
        }
        if (col.name.find('\0') != std::string::npos) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Project table column name contains NUL", table.id);
        }
        const std::string key = ascii_lower(col.name);
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Duplicate project table column name", table.id + ": " + col.name);
        }
        seen.push_back(key);
    }
    for (size_t r = 0; r < table.rows.size(); ++r) {
        if (table.rows[r].size() != table.columns.size()) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Project table row width does not match column count",
                                    table.id + " row " + std::to_string(r));
        }
        for (size_t c = 0; c < table.columns.size(); ++c) {
            const CellValue& cell = table.rows[r][c];
            if (std::holds_alternative<std::monostate>(cell)) {
                continue; // SQL NULL is valid for any column type
            }
            const ColumnType ct = table.columns[c].type;
            bool ok = false;
            switch (ct) {
                case ColumnType::Real:
                    if (const auto* d = std::get_if<double>(&cell)) {
                        ok = std::isfinite(*d);
                    } else if (const auto* i = std::get_if<std::int64_t>(&cell)) {
                        static_cast<void>(i);
                        ok = true; // integer promoted to REAL on save
                    }
                    break;
                case ColumnType::Integer:
                    ok = std::holds_alternative<std::int64_t>(cell);
                    break;
                case ColumnType::Text:
                    ok = std::holds_alternative<std::string>(cell);
                    break;
                case ColumnType::Blob:
                    ok = std::holds_alternative<std::vector<std::uint8_t>>(cell);
                    break;
            }
            if (!ok) {
                return core::make_error(core::ErrorCode::InvalidArgument,
                                        "Project table cell type does not match column type",
                                        table.id + " row " + std::to_string(r) + " col "
                                            + table.columns[c].name);
            }
        }
    }
    return core::ok_result();
}

#if GS_IO_HAS_SQLITE3
core::Result<void> exec_sql(sqlite3* db, const std::string& sql, const std::string& what) {
    char* errmsg = nullptr;
    const int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &errmsg);
    if (rc != SQLITE_OK) {
        std::string msg = errmsg != nullptr ? errmsg : sqlite3_errmsg(db);
        if (errmsg != nullptr) sqlite3_free(errmsg);
        return core::make_error(core::ErrorCode::ParseError,
                                "SQLite failure: " + what, msg);
    }
    return core::ok_result();
}
#endif

} // namespace

// =============================================================================
//  Public: timestamps & paths
// =============================================================================

std::string format_utc_timestamp(std::chrono::system_clock::time_point tp) {
    using namespace std::chrono;
    const sys_days day_point = floor<days>(tp);
    const year_month_day ymd{day_point};
    const hh_mm_ss<seconds> hms{floor<seconds>(tp - day_point)};
    const int y = static_cast<int>(ymd.year());
    const unsigned m = static_cast<unsigned>(ymd.month());
    const unsigned d = static_cast<unsigned>(ymd.day());
    const int hh = static_cast<int>(hms.hours().count());
    const int mm = static_cast<int>(hms.minutes().count());
    const int ss = static_cast<int>(hms.seconds().count());
    std::array<char, 32> buf{};
    std::snprintf(buf.data(), buf.size(), "%04d-%02u-%02uT%02d:%02d:%02dZ",
                  y, m, d, hh, mm, ss);
    return std::string(buf.data());
}

std::filesystem::path backup_path(const std::filesystem::path& project_path) {
    std::filesystem::path p = project_path;
    p += ".bak";
    return p;
}

std::filesystem::path recovery_journal_path(const std::filesystem::path& project_path) {
    std::filesystem::path p = project_path;
    p += ".wal.json";
    return p;
}

// =============================================================================
//  Public: SQLite table codec
// =============================================================================

core::Result<std::vector<std::uint8_t>> serialize_project_table(const ProjectTable& table) {
#if !GS_IO_HAS_SQLITE3
    (void)table;
    return core::make_error(core::ErrorCode::UnsupportedFormat,
                            "SQLite3 support was not compiled in");
#else
    auto valid = validate_table_structure(table);
    if (!valid) return valid.error();

    SqliteDb holder;
    if (sqlite3_open(":memory:", &holder.db) != SQLITE_OK) {
        return core::make_error(core::ErrorCode::OutOfMemory,
                                "Unable to open in-memory SQLite database");
    }
    sqlite3* db = holder.db;

    auto r = exec_sql(db, "BEGIN", "begin transaction");
    if (!r) return r.error();

    {
        std::string create = "CREATE TABLE \"data\" (";
        for (size_t i = 0; i < table.columns.size(); ++i) {
            if (i != 0) create += ", ";
            create += quote_ident(table.columns[i].name);
            create.push_back(' ');
            create += sql_type_name(table.columns[i].type);
        }
        create += ")";
        r = exec_sql(db, create, "create table");
        if (!r) return r.error();
    }
    r = exec_sql(db, "CREATE TABLE \"_gs_meta\" (k TEXT PRIMARY KEY, v TEXT NOT NULL)",
                 "create meta table");
    if (!r) return r.error();

    {
        SqliteStmt meta;
        if (sqlite3_prepare_v2(db, "INSERT INTO \"_gs_meta\" (k, v) VALUES (?1, ?2)", -1,
                               &meta.stmt, nullptr) != SQLITE_OK) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unable to prepare meta insert", sqlite3_errmsg(db));
        }
        auto put_meta = [&](const std::string& k, const std::string& v) -> bool {
            sqlite3_reset(meta.stmt);
            sqlite3_clear_bindings(meta.stmt);
            if (sqlite3_bind_text(meta.stmt, 1, k.c_str(), static_cast<int>(k.size()),
                                  SQLITE_TRANSIENT) != SQLITE_OK) return false;
            if (sqlite3_bind_text(meta.stmt, 2, v.c_str(), static_cast<int>(v.size()),
                                  SQLITE_TRANSIENT) != SQLITE_OK) return false;
            return sqlite3_step(meta.stmt) == SQLITE_DONE;
        };
        if (!put_meta("format", "gs-table-1")
            || !put_meta("name", table.name)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unable to write table meta", sqlite3_errmsg(db));
        }
        nlohmann::json cols = nlohmann::json::array();
        for (const ProjectColumn& col : table.columns) {
            cols.push_back({{"name", col.name}, {"type", column_type_to_name(col.type)}});
        }
        const std::string cols_text = cols.dump();
        if (!put_meta("columns", cols_text)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unable to write column metadata", sqlite3_errmsg(db));
        }
    }

    if (!table.rows.empty()) {
        std::string insert = "INSERT INTO \"data\" VALUES (";
        for (size_t i = 0; i < table.columns.size(); ++i) {
            if (i != 0) insert += ", ";
            insert += "?" + std::to_string(i + 1);
        }
        insert += ")";
        SqliteStmt ins;
        if (sqlite3_prepare_v2(db, insert.c_str(), -1, &ins.stmt, nullptr) != SQLITE_OK) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unable to prepare row insert", sqlite3_errmsg(db));
        }
        for (size_t rindex = 0; rindex < table.rows.size(); ++rindex) {
            const auto& row = table.rows[rindex];
            sqlite3_reset(ins.stmt);
            sqlite3_clear_bindings(ins.stmt);
            for (size_t c = 0; c < table.columns.size(); ++c) {
                const CellValue& cell = row[c];
                const int col = static_cast<int>(c + 1);
                int rc = SQLITE_OK;
                if (std::holds_alternative<std::monostate>(cell)) {
                    rc = sqlite3_bind_null(ins.stmt, col);
                } else {
                    switch (table.columns[c].type) {
                        case ColumnType::Real: {
                            double d = 0.0;
                            if (const auto* pd = std::get_if<double>(&cell)) d = *pd;
                            else d = static_cast<double>(std::get<std::int64_t>(cell));
                            rc = sqlite3_bind_double(ins.stmt, col, d);
                            break;
                        }
                        case ColumnType::Integer:
                            rc = sqlite3_bind_int64(ins.stmt, col, std::get<std::int64_t>(cell));
                            break;
                        case ColumnType::Text: {
                            const std::string& s = std::get<std::string>(cell);
                            rc = sqlite3_bind_text(ins.stmt, col, s.data(),
                                                   static_cast<int>(s.size()), SQLITE_TRANSIENT);
                            break;
                        }
                        case ColumnType::Blob: {
                            const std::vector<std::uint8_t>& b =
                                std::get<std::vector<std::uint8_t>>(cell);
                            static const std::uint8_t kEmptyBlob = 0;
                            rc = sqlite3_bind_blob(ins.stmt, col,
                                                   b.empty() ? &kEmptyBlob : b.data(),
                                                   static_cast<int>(b.size()), SQLITE_TRANSIENT);
                            break;
                        }
                    }
                }
                if (rc != SQLITE_OK) {
                    return core::make_error(core::ErrorCode::ParseError,
                                            "Unable to bind table cell value",
                                            sqlite3_errmsg(db));
                }
            }
            if (sqlite3_step(ins.stmt) != SQLITE_DONE) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Unable to insert project table row",
                                        sqlite3_errmsg(db));
            }
        }
    }

    r = exec_sql(db, "COMMIT", "commit transaction");
    if (!r) return r.error();

    sqlite3_int64 sz = 0;
    unsigned char* img = sqlite3_serialize(db, "main", &sz, 0);
    if (img == nullptr || sz <= 0) {
        if (img != nullptr) sqlite3_free(img);
        return core::make_error(core::ErrorCode::ParseError,
                                "SQLite serialization failed", sqlite3_errmsg(db));
    }
    std::vector<std::uint8_t> out(static_cast<size_t>(sz));
    std::memcpy(out.data(), img, static_cast<size_t>(sz));
    sqlite3_free(img);
    return out;
#endif
}

core::Result<ProjectTable> parse_project_table(std::string_view id,
                                               std::span<const std::uint8_t> sqlite_bytes) {
#if !GS_IO_HAS_SQLITE3
    (void)id; (void)sqlite_bytes;
    return core::make_error(core::ErrorCode::UnsupportedFormat,
                            "SQLite3 support was not compiled in");
#else
    if (!is_valid_asset_id(id)) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Invalid embedded table id", std::string(id));
    }
    if (sqlite_bytes.empty()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Empty embedded SQLite image", std::string(id));
    }
    SqliteDb holder;
    if (sqlite3_open(":memory:", &holder.db) != SQLITE_OK) {
        return core::make_error(core::ErrorCode::OutOfMemory,
                                "Unable to open in-memory SQLite database");
    }
    sqlite3* db = holder.db;

    const sqlite3_int64 sz = static_cast<sqlite3_int64>(sqlite_bytes.size());
    unsigned char* copy = static_cast<unsigned char*>(
        sqlite3_malloc64(static_cast<sqlite3_uint64>(sqlite_bytes.size())));
    if (copy == nullptr) {
        return core::make_error(core::ErrorCode::OutOfMemory,
                                "Unable to allocate SQLite image buffer", std::string(id));
    }
    std::memcpy(copy, sqlite_bytes.data(), sqlite_bytes.size());
    const int rc = sqlite3_deserialize(
        db, "main", copy, sz, sz,
        SQLITE_DESERIALIZE_READONLY | SQLITE_DESERIALIZE_FREEONCLOSE);
    if (rc != SQLITE_OK) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Unable to read embedded SQLite image",
                                std::string(id) + ": " + sqlite3_errmsg(db));
    }

    // Read _gs_meta
    std::string table_name;
    std::string columns_json;
    {
        SqliteStmt q;
        if (sqlite3_prepare_v2(db, "SELECT k, v FROM \"_gs_meta\"", -1, &q.stmt, nullptr)
            != SQLITE_OK) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Embedded SQLite image is not a project table",
                                    std::string(id) + ": " + sqlite3_errmsg(db));
        }
        int step = SQLITE_ROW;
        while ((step = sqlite3_step(q.stmt)) == SQLITE_ROW) {
            const unsigned char* k = sqlite3_column_text(q.stmt, 0);
            const unsigned char* v = sqlite3_column_text(q.stmt, 1);
            const int kb = sqlite3_column_bytes(q.stmt, 0);
            const int vb = sqlite3_column_bytes(q.stmt, 1);
            if (k == nullptr || v == nullptr) continue;
            const std::string ks(reinterpret_cast<const char*>(k), static_cast<size_t>(kb));
            const std::string vs(reinterpret_cast<const char*>(v), static_cast<size_t>(vb));
            if (ks == "name") table_name = vs;
            else if (ks == "columns") columns_json = vs;
        }
        if (step != SQLITE_DONE) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Failed reading project table meta",
                                    std::string(id) + ": " + sqlite3_errmsg(db));
        }
    }

    if (columns_json.empty()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Project table metadata is incomplete", std::string(id));
    }

    ProjectTable table;
    table.id = std::string(id);
    table.name = table_name;
    {
        nlohmann::json cols;
        try {
            cols = nlohmann::json::parse(columns_json);
        } catch (const std::exception& ex) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Malformed project table column metadata",
                                    std::string(id) + ": " + ex.what());
        }
        if (!cols.is_array() || cols.empty()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Project table column list is empty", std::string(id));
        }
        std::vector<std::string> seen;
        for (const auto& cj : cols) {
            if (!cj.is_object() || !cj.contains("name") || !cj.contains("type")
                || !cj["name"].is_string() || !cj["type"].is_string()) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Malformed project table column descriptor",
                                        std::string(id));
            }
            ProjectColumn col;
            col.name = cj["name"].get<std::string>();
            const auto ct = column_type_from_name(cj["type"].get<std::string>());
            if (!ct) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Unknown project table column type",
                                        std::string(id) + ": " + col.name);
            }
            col.type = *ct;
            const std::string key = ascii_lower(col.name);
            if (col.name.empty() || std::find(seen.begin(), seen.end(), key) != seen.end()) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Invalid project table column name",
                                        std::string(id) + ": " + col.name);
            }
            seen.push_back(key);
            table.columns.push_back(std::move(col));
        }
    }

    {
        std::string select = "SELECT ";
        for (size_t i = 0; i < table.columns.size(); ++i) {
            if (i != 0) select += ", ";
            select += quote_ident(table.columns[i].name);
        }
        select += " FROM \"data\"";
        SqliteStmt q;
        if (sqlite3_prepare_v2(db, select.c_str(), -1, &q.stmt, nullptr) != SQLITE_OK) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Unable to query embedded table data",
                                    std::string(id) + ": " + sqlite3_errmsg(db));
        }
        int step = SQLITE_ROW;
        while ((step = sqlite3_step(q.stmt)) == SQLITE_ROW) {
            std::vector<CellValue> row;
            row.reserve(table.columns.size());
            for (size_t c = 0; c < table.columns.size(); ++c) {
                const int idx = static_cast<int>(c);
                const int stored = sqlite3_column_type(q.stmt, idx);
                if (stored == SQLITE_NULL) {
                    row.emplace_back(std::monostate{});
                    continue;
                }
                switch (table.columns[c].type) {
                    case ColumnType::Real:
                        if (stored != SQLITE_FLOAT && stored != SQLITE_INTEGER) {
                            return core::make_error(core::ErrorCode::ParseError,
                                                    "Project table REAL cell mismatch",
                                                    std::string(id) + " col " + table.columns[c].name);
                        }
                        row.emplace_back(sqlite3_column_double(q.stmt, idx));
                        break;
                    case ColumnType::Integer:
                        if (stored != SQLITE_INTEGER) {
                            return core::make_error(core::ErrorCode::ParseError,
                                                    "Project table INTEGER cell mismatch",
                                                    std::string(id) + " col " + table.columns[c].name);
                        }
                        row.emplace_back(static_cast<std::int64_t>(
                            sqlite3_column_int64(q.stmt, idx)));
                        break;
                    case ColumnType::Text: {
                        if (stored != SQLITE_TEXT) {
                            return core::make_error(core::ErrorCode::ParseError,
                                                    "Project table TEXT cell mismatch",
                                                    std::string(id) + " col " + table.columns[c].name);
                        }
                        const unsigned char* t = sqlite3_column_text(q.stmt, idx);
                        const int n = sqlite3_column_bytes(q.stmt, idx);
                        row.emplace_back(std::string(
                            t != nullptr ? reinterpret_cast<const char*>(t) : "",
                            static_cast<size_t>(n < 0 ? 0 : n)));
                        break;
                    }
                    case ColumnType::Blob: {
                        if (stored != SQLITE_BLOB) {
                            return core::make_error(core::ErrorCode::ParseError,
                                                    "Project table BLOB cell mismatch",
                                                    std::string(id) + " col " + table.columns[c].name);
                        }
                        const void* b = sqlite3_column_blob(q.stmt, idx);
                        const int n = sqlite3_column_bytes(q.stmt, idx);
                        std::vector<std::uint8_t> blob(static_cast<size_t>(n < 0 ? 0 : n));
                        if (n > 0 && b != nullptr) {
                            std::memcpy(blob.data(), b, static_cast<size_t>(n));
                        }
                        row.emplace_back(std::move(blob));
                        break;
                    }
                }
            }
            table.rows.push_back(std::move(row));
        }
        if (step != SQLITE_DONE) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Failed reading embedded table rows",
                                    std::string(id) + ": " + sqlite3_errmsg(db));
        }
    }

    return table;
#endif
}

// =============================================================================
//  Public: recovery journal
// =============================================================================

std::string serialize_recovery_journal(const RecoveryJournal& journal) {
    nlohmann::json j;
    j["format"] = "gs-recovery-wal";
    j["version"] = 1;
    j["project_path"] = journal.project_path;
    j["base_modified_utc"] = journal.base_modified_utc;
    j["written_utc"] = journal.written_utc;
    if (journal.scene.has_value()) j["scene"] = *journal.scene;
    if (journal.preview_png.has_value() && !journal.preview_png->empty()) {
        j["preview_png_b64"] = base64_encode(*journal.preview_png);
    }
    nlohmann::json grids = nlohmann::json::array();
    for (const RecoveryGridPatch& g : journal.grids) {
        grids.push_back({{"id", g.id}, {"crs_wkt", g.crs_wkt},
                         {"grd7_b64", base64_encode(g.grd7)}});
    }
    j["grids"] = std::move(grids);
    nlohmann::json tables = nlohmann::json::array();
    for (const RecoveryTablePatch& t : journal.tables) {
        tables.push_back({{"id", t.id}, {"sqlite_b64", base64_encode(t.sqlite)}});
    }
    j["tables"] = std::move(tables);
    return j.dump(2);
}

core::Result<RecoveryJournal> parse_recovery_journal(std::string_view json_text) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(json_text.begin(), json_text.end());
    } catch (const std::exception& ex) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Malformed recovery journal JSON", ex.what());
    }
    if (!j.is_object()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Recovery journal is not a JSON object");
    }
    if (j.contains("format") && (!j["format"].is_string()
                                 || j["format"].get<std::string>() != "gs-recovery-wal")) {
        return core::make_error(core::ErrorCode::UnsupportedFormat,
                                "Unrecognized recovery journal format");
    }
    if (j.contains("version")) {
        if (!j["version"].is_number_integer()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal version is not an integer");
        }
        const auto ver = j["version"].get<std::int64_t>();
        if (ver != 1) {
            return core::make_error(core::ErrorCode::UnsupportedFormat,
                                    "Unsupported recovery journal version",
                                    std::to_string(ver));
        }
    }

    RecoveryJournal out;
    auto expect_string = [&](const char* key, std::string& dst) -> core::Result<void> {
        if (!j.contains(key)) return core::ok_result();
        if (!j[key].is_string()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    std::string("Recovery journal field '") + key
                                        + "' must be a string");
        }
        dst = j[key].get<std::string>();
        return core::ok_result();
    };
    if (auto r = expect_string("project_path", out.project_path); !r) return r.error();
    if (auto r = expect_string("base_modified_utc", out.base_modified_utc); !r) return r.error();
    if (auto r = expect_string("written_utc", out.written_utc); !r) return r.error();

    if (j.contains("scene")) {
        if (!j["scene"].is_object() && !j["scene"].is_array()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal 'scene' must be an object or array");
        }
        out.scene = j["scene"];
    }
    if (j.contains("preview_png_b64") && !j["preview_png_b64"].is_null()) {
        if (!j["preview_png_b64"].is_string()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal 'preview_png_b64' must be a string");
        }
        std::vector<std::uint8_t> png;
        if (!base64_decode(j["preview_png_b64"].get<std::string>(), png)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal preview is not valid base64");
        }
        if (!png.empty() && !is_valid_png(png)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal preview is not a valid PNG");
        }
        out.preview_png = std::move(png);
    }
    if (j.contains("grids")) {
        if (!j["grids"].is_array()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal 'grids' must be an array");
        }
        for (const auto& gj : j["grids"]) {
            if (!gj.is_object() || !gj.contains("id") || !gj["id"].is_string()
                || !gj.contains("grd7_b64") || !gj["grd7_b64"].is_string()) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Malformed recovery journal grid patch");
            }
            RecoveryGridPatch p;
            p.id = gj["id"].get<std::string>();
            if (!is_valid_asset_id(p.id)) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Invalid recovery journal grid id", p.id);
            }
            if (gj.contains("crs_wkt") && gj["crs_wkt"].is_string()) {
                p.crs_wkt = gj["crs_wkt"].get<std::string>();
            }
            if (!base64_decode(gj["grd7_b64"].get<std::string>(), p.grd7)) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Recovery journal grid payload is not valid base64", p.id);
            }
            out.grids.push_back(std::move(p));
        }
    }
    if (j.contains("tables")) {
        if (!j["tables"].is_array()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal 'tables' must be an array");
        }
        for (const auto& tj : j["tables"]) {
            if (!tj.is_object() || !tj.contains("id") || !tj["id"].is_string()
                || !tj.contains("sqlite_b64") || !tj["sqlite_b64"].is_string()) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Malformed recovery journal table patch");
            }
            RecoveryTablePatch p;
            p.id = tj["id"].get<std::string>();
            if (!is_valid_asset_id(p.id)) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Invalid recovery journal table id", p.id);
            }
            if (!base64_decode(tj["sqlite_b64"].get<std::string>(), p.sqlite)) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Recovery journal table payload is not valid base64", p.id);
            }
            out.tables.push_back(std::move(p));
        }
    }
    return out;
}

namespace {

// Atomic write of a text file: write temp in same directory, then replace.
core::Result<void> atomic_write_text(const std::filesystem::path& path, std::string_view text) {
    const detail::AtomicWriteOutcome w = detail::atomic_write_file(
        path, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()),
                                            text.size()));
    switch (w.failed) {
        case detail::AtomicWriteStage::Ok:
            break;
        case detail::AtomicWriteStage::OpenTemp:
            return core::make_error(core::ErrorCode::FileNotFound,
                                    "Unable to open recovery journal for writing",
                                    path_to_utf8(path) + ": " + w.detail());
        case detail::AtomicWriteStage::WriteTemp:
            return core::make_error(core::ErrorCode::ParseError,
                                    "Failed writing recovery journal",
                                    path_to_utf8(path) + ": " + w.detail());
        case detail::AtomicWriteStage::Replace:
            return core::make_error(core::ErrorCode::ParseError,
                                    "Failed to atomically replace recovery journal",
                                    path_to_utf8(path) + ": " + w.detail());
    }
    return core::ok_result();
}

} // namespace

core::Result<void> write_recovery_journal(const std::filesystem::path& project_path,
                                          const RecoveryJournal& journal) {
    RecoveryJournal stamped = journal;
    if (stamped.written_utc.empty()) stamped.written_utc = format_utc_timestamp();
    if (stamped.project_path.empty()) {
        std::error_code ec;
        const auto abs = std::filesystem::absolute(project_path, ec);
        stamped.project_path = ec ? path_to_utf8(project_path) : path_to_utf8(abs);
    }
    if (!stamped.has_payload()) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Recovery journal carries no payload");
    }
    for (const RecoveryGridPatch& g : stamped.grids) {
        if (!is_valid_asset_id(g.id)) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Invalid recovery journal grid id", g.id);
        }
    }
    for (const RecoveryTablePatch& t : stamped.tables) {
        if (!is_valid_asset_id(t.id)) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Invalid recovery journal table id", t.id);
        }
    }
    if (stamped.preview_png.has_value() && !stamped.preview_png->empty()
        && !is_valid_png(*stamped.preview_png)) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Recovery journal preview is not a valid PNG");
    }
    const std::string text = serialize_recovery_journal(stamped);
    return atomic_write_text(recovery_journal_path(project_path), text);
}

core::Result<std::optional<RecoveryJournal>> read_recovery_journal(
    const std::filesystem::path& project_path) {
    const std::filesystem::path jp = recovery_journal_path(project_path);
    if (!path_exists(jp)) {
        return std::optional<RecoveryJournal>{std::nullopt};
    }
    auto bytes = read_all_bytes(jp);
    if (!bytes) return bytes.error();
    auto parsed = parse_recovery_journal(to_text(*bytes));
    if (!parsed) return parsed.error();
    return std::optional<RecoveryJournal>{std::move(*parsed)};
}

core::Result<void> clear_recovery_journal(const std::filesystem::path& project_path) {
    const std::filesystem::path jp = recovery_journal_path(project_path);
    std::error_code ec;
    std::filesystem::remove(jp, ec);
    if (ec) {
        return fs_error(core::ErrorCode::ParseError,
                        "Unable to remove recovery journal", jp, ec);
    }
    if (path_exists(jp)) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Recovery journal still exists after removal", path_to_utf8(jp));
    }
    return core::ok_result();
}

core::Result<void> apply_recovery_journal(ProjectDoc& doc, const RecoveryJournal& journal) {
    if (!journal.base_modified_utc.empty()
        && journal.base_modified_utc != doc.manifest.modified_utc) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Recovery journal does not match project base revision",
                                "journal base=" + journal.base_modified_utc
                                    + " doc=" + doc.manifest.modified_utc);
    }
    if (journal.scene.has_value()) {
        doc.scene = *journal.scene;
    }
    if (journal.preview_png.has_value()) {
        if (!journal.preview_png->empty() && !is_valid_png(*journal.preview_png)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal preview is not a valid PNG");
        }
        doc.preview_png = *journal.preview_png;
    }

    core::JobContext job;
    // Parse every patch first so a failure leaves the document untouched.
    std::vector<EmbeddedGrid> parsed_grids;
    parsed_grids.reserve(journal.grids.size());
    for (const RecoveryGridPatch& p : journal.grids) {
        if (!is_valid_asset_id(p.id)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Invalid recovery journal grid id", p.id);
        }
        auto g = parse_surfer_grd(p.grd7, job);
        if (!g) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal contains an invalid grid", p.id);
        }
        EmbeddedGrid eg;
        eg.id = p.id;
        eg.grid = std::move(*g);
        eg.grid.crs_wkt = p.crs_wkt;
        parsed_grids.push_back(std::move(eg));
    }
    std::vector<ProjectTable> parsed_tables;
    parsed_tables.reserve(journal.tables.size());
    for (const RecoveryTablePatch& p : journal.tables) {
        auto t = parse_project_table(p.id, p.sqlite);
        if (!t) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Recovery journal contains an invalid table", p.id);
        }
        parsed_tables.push_back(std::move(*t));
    }

    for (EmbeddedGrid& eg : parsed_grids) {
        bool replaced = false;
        for (EmbeddedGrid& existing : doc.grids) {
            if (existing.id == eg.id) {
                existing = std::move(eg);
                replaced = true;
                break;
            }
        }
        if (!replaced) doc.grids.push_back(std::move(eg));
    }
    for (ProjectTable& pt : parsed_tables) {
        bool replaced = false;
        for (ProjectTable& existing : doc.tables) {
            if (existing.id == pt.id) {
                existing = std::move(pt);
                replaced = true;
                break;
            }
        }
        if (!replaced) doc.tables.push_back(std::move(pt));
    }
    return core::ok_result();
}

// =============================================================================
//  Public: save_project
// =============================================================================

namespace {

nlohmann::json manifest_to_json(const ProjectManifest& m) {
    return nlohmann::json{
        {"schema_version", m.schema_version},
        {"app_version", m.app_version},
        {"created_utc", m.created_utc},
        {"modified_utc", m.modified_utc},
        {"units", m.units},
    };
}

core::Result<ProjectManifest> manifest_from_json(const nlohmann::json& j) {
    if (!j.is_object()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "manifest.json is not a JSON object");
    }
    ProjectManifest m;
    auto read_req_string = [&](const char* key, std::string& dst) -> core::Result<void> {
        if (!j.contains(key) || !j[key].is_string()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    std::string("manifest.json missing string field '") + key + "'");
        }
        dst = j[key].get<std::string>();
        return core::ok_result();
    };
    if (auto r = read_req_string("schema_version", m.schema_version); !r) return r.error();
    if (auto r = read_req_string("app_version", m.app_version); !r) return r.error();
    if (auto r = read_req_string("created_utc", m.created_utc); !r) return r.error();
    if (auto r = read_req_string("modified_utc", m.modified_utc); !r) return r.error();
    if (auto r = read_req_string("units", m.units); !r) return r.error();
    if (m.schema_version != kGprojSchemaVersion) {
        return core::make_error(core::ErrorCode::UnsupportedFormat,
                                "Unsupported .gproj schema_version", m.schema_version);
    }
    if (m.units != "in" && m.units != "cm") {
        return core::make_error(core::ErrorCode::ParseError,
                                "Invalid manifest units (expected 'in' or 'cm')", m.units);
    }
    return m;
}

nlohmann::json external_ref_to_json(const ExternalRef& r) {
    nlohmann::json j;
    j["id"] = r.id;
    j["type"] = r.type;
    j["abs_path"] = r.abs_path;
    j["rel_path"] = r.rel_path;
    j["filter_config"] = r.filter_config;
    j["crs_wkt"] = r.crs_wkt;
    return j;
}

core::Result<ExternalRef> external_ref_from_json(const nlohmann::json& j) {
    if (!j.is_object()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "external_refs.json entry is not an object");
    }
    ExternalRef r;
    auto read_string = [&](const char* key, std::string& dst) -> core::Result<void> {
        if (!j.contains(key) || !j[key].is_string()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    std::string("external_refs.json missing string field '")
                                        + key + "'");
        }
        dst = j[key].get<std::string>();
        return core::ok_result();
    };
    if (auto x = read_string("id", r.id); !x) return x.error();
    if (auto x = read_string("type", r.type); !x) return x.error();
    if (auto x = read_string("abs_path", r.abs_path); !x) return x.error();
    if (auto x = read_string("rel_path", r.rel_path); !x) return x.error();
    if (auto x = read_string("crs_wkt", r.crs_wkt); !x) return x.error();
    if (j.contains("filter_config")) {
        if (!j["filter_config"].is_object()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "external_refs.json filter_config must be an object");
        }
        r.filter_config = j["filter_config"];
    }
    if (r.id.empty()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "external_refs.json entry has an empty id");
    }
    return r;
}

std::string grid_meta_path(std::string_view id) {
    return "assets/grids/" + std::string(id) + ".meta.json";
}

struct PreparedArchive {
    std::vector<std::unique_ptr<std::vector<std::uint8_t>>> storage;
    std::vector<ZipEntry> entries;

    const std::vector<std::uint8_t>& hold(const std::string& name, std::vector<std::uint8_t> bytes,
                                          bool deflate) {
        auto buf = std::make_unique<std::vector<std::uint8_t>>(std::move(bytes));
        const std::vector<std::uint8_t>& ref = *buf;
        storage.push_back(std::move(buf));
        entries.push_back(ZipEntry{name, &ref, deflate});
        return ref;
    }
    const std::vector<std::uint8_t>& hold_text(const std::string& name, std::string text,
                                               bool deflate) {
        std::vector<std::uint8_t> bytes(text.begin(), text.end());
        return hold(name, std::move(bytes), deflate);
    }
};

core::Result<std::vector<std::uint8_t>> serialize_project_to_zip(
    const ProjectDoc& doc, std::uint32_t deflate_level, bool refresh_modified,
    core::JobContext& job) {
    // --- Validate document -------------------------------------------------
    if (doc.manifest.schema_version != kGprojSchemaVersion) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Unsupported schema_version", doc.manifest.schema_version);
    }
    if (doc.manifest.units != "in" && doc.manifest.units != "cm") {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Manifest units must be 'in' or 'cm'", doc.manifest.units);
    }
    if (!doc.scene.is_object() && !doc.scene.is_array()) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Project scene must be a JSON object or array");
    }
    if (!doc.preview_png.empty() && !is_valid_png(doc.preview_png)) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Project preview is not a valid PNG image");
    }

    auto check_unique_ids = [&](const char* kind, const auto& items) -> core::Result<void> {
        std::vector<std::string> seen;
        seen.reserve(items.size());
        for (const auto& item : items) {
            if (!is_valid_asset_id(item.id)) {
                return core::make_error(core::ErrorCode::InvalidArgument,
                                        std::string("Invalid embedded ") + kind + " id",
                                        item.id);
            }
            if (std::find(seen.begin(), seen.end(), item.id) != seen.end()) {
                return core::make_error(core::ErrorCode::InvalidArgument,
                                        std::string("Duplicate embedded ") + kind + " id",
                                        item.id);
            }
            seen.push_back(item.id);
        }
        return core::ok_result();
    };
    if (auto r = check_unique_ids("grid", doc.grids); !r) return r.error();
    if (auto r = check_unique_ids("table", doc.tables); !r) return r.error();
    if (auto r = check_unique_ids("raster", doc.rasters); !r) return r.error();
    if (auto r = check_unique_ids("style", doc.styles); !r) return r.error();

    {
        std::vector<std::string> seen;
        for (const ExternalRef& r : doc.external_refs) {
            if (r.id.empty()) {
                return core::make_error(core::ErrorCode::InvalidArgument,
                                        "External reference has an empty id");
            }
            if (std::find(seen.begin(), seen.end(), r.id) != seen.end()) {
                return core::make_error(core::ErrorCode::InvalidArgument,
                                        "Duplicate external reference id", r.id);
            }
            seen.push_back(r.id);
        }
    }

    PreparedArchive arc;

    // --- manifest.json ------------------------------------------------------
    ProjectManifest manifest = doc.manifest;
    const std::string now = format_utc_timestamp();
    if (manifest.created_utc.empty()) manifest.created_utc = now;
    if (refresh_modified || manifest.modified_utc.empty()) manifest.modified_utc = now;
    if (manifest.app_version.empty()) manifest.app_version = "0.1.0";
    arc.hold_text(std::string(kGprojManifestEntry), manifest_to_json(manifest).dump(2), true);

    // --- preview.png (stored verbatim) --------------------------------------
    if (!doc.preview_png.empty()) {
        arc.hold(std::string(kGprojPreviewEntry), doc.preview_png, false);
    }

    // --- scene.json ---------------------------------------------------------
    arc.hold_text(std::string(kGprojSceneEntry), doc.scene.dump(), true);

    if (job.is_cancelled()) {
        return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
    }

    // --- assets/grids/<id>.grd7 (+ .meta.json) ------------------------------
    {
        std::vector<const EmbeddedGrid*> sorted;
        sorted.reserve(doc.grids.size());
        for (const EmbeddedGrid& g : doc.grids) sorted.push_back(&g);
        std::sort(sorted.begin(), sorted.end(),
                  [](const EmbeddedGrid* a, const EmbeddedGrid* b) { return a->id < b->id; });
        job.report_progress(0.1, "serialize grids");
        for (const EmbeddedGrid* g : sorted) {
            if (job.is_cancelled()) {
                return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
            }
            auto bytes = serialize_surfer_grd(g->grid, SurferGrdFormat::Surfer7Binary, job);
            if (!bytes) {
                return core::make_error(bytes.error().code,
                                        "Unable to serialize embedded grid: "
                                            + bytes.error().message,
                                        g->id + ": " + bytes.error().detail);
            }
            arc.hold("assets/grids/" + g->id + ".grd7", std::move(*bytes), false);
            if (!g->grid.crs_wkt.empty()) {
                nlohmann::json meta{{"id", g->id}, {"crs_wkt", g->grid.crs_wkt}};
                arc.hold_text(grid_meta_path(g->id), meta.dump(), true);
            }
        }
    }

    // --- assets/tables/<id>.sqlite ------------------------------------------
    {
        std::vector<const ProjectTable*> sorted;
        sorted.reserve(doc.tables.size());
        for (const ProjectTable& t : doc.tables) sorted.push_back(&t);
        std::sort(sorted.begin(), sorted.end(),
                  [](const ProjectTable* a, const ProjectTable* b) { return a->id < b->id; });
        job.report_progress(0.4, "serialize tables");
        for (const ProjectTable* t : sorted) {
            if (job.is_cancelled()) {
                return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
            }
            auto bytes = serialize_project_table(*t);
            if (!bytes) return bytes.error();
            arc.hold("assets/tables/" + t->id + ".sqlite", std::move(*bytes), true);
        }
    }

    // --- assets/rasters/<id>.tif (stored verbatim) --------------------------
    {
        std::vector<const EmbeddedRaster*> sorted;
        sorted.reserve(doc.rasters.size());
        for (const EmbeddedRaster& r : doc.rasters) sorted.push_back(&r);
        std::sort(sorted.begin(), sorted.end(),
                  [](const EmbeddedRaster* a, const EmbeddedRaster* b) { return a->id < b->id; });
        for (const EmbeddedRaster* r : sorted) {
            arc.hold("assets/rasters/" + r->id + ".tif", r->data, false);
        }
    }

    // --- assets/styles/<id>.clr ---------------------------------------------
    {
        std::vector<const EmbeddedStyle*> sorted;
        sorted.reserve(doc.styles.size());
        for (const EmbeddedStyle& s : doc.styles) sorted.push_back(&s);
        std::sort(sorted.begin(), sorted.end(),
                  [](const EmbeddedStyle* a, const EmbeddedStyle* b) { return a->id < b->id; });
        for (const EmbeddedStyle* s : sorted) {
            arc.hold("assets/styles/" + s->id + ".clr", s->data, true);
        }
    }

    // --- external_refs.json -------------------------------------------------
    {
        nlohmann::json refs = nlohmann::json::array();
        for (const ExternalRef& r : doc.external_refs) refs.push_back(external_ref_to_json(r));
        arc.hold_text(std::string(kGprojExternalRefsEntry),
                      nlohmann::json{{"format", "gs-external-refs"},
                                     {"version", 1},
                                     {"refs", refs}}.dump(2),
                      true);
    }

    // --- recovery_wal.json (optional) ---------------------------------------
    if (doc.recovery_wal.has_value()) {
        if (!doc.recovery_wal->has_payload()) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Embedded recovery journal carries no payload");
        }
        arc.hold_text(std::string(kGprojRecoveryWalEntry),
                      serialize_recovery_journal(*doc.recovery_wal), true);
    }

    // --- Write ZIP to a temporary file and read the bytes back --------------
    const std::filesystem::path tmp_zip = make_temp_path(
        std::filesystem::temp_directory_path() / "gs_gproj_build.proj");
    job.report_progress(0.7, "write archive");
    auto wr = write_zip_archive(tmp_zip, arc.entries, deflate_level);
    if (!wr) {
        std::error_code ec;
        std::filesystem::remove(tmp_zip, ec);
        return wr.error();
    }
    auto bytes = read_all_bytes(tmp_zip);
    {
        std::error_code ec;
        std::filesystem::remove(tmp_zip, ec);
    }
    if (!bytes) return bytes.error();
    job.report_progress(0.9, "write archive");
    return bytes;
}

core::Result<void> write_file_atomic(const std::filesystem::path& dest,
                                     std::span<const std::uint8_t> bytes) {
    // A project file is never overwritten in place: a half-written .gproj
    // is unrecoverable, so a locked destination is reported instead.
    const detail::AtomicWriteOutcome w = detail::atomic_write_file(dest, bytes);
    switch (w.failed) {
        case detail::AtomicWriteStage::Ok:
            break;
        case detail::AtomicWriteStage::OpenTemp:
            return core::make_error(core::ErrorCode::FileNotFound,
                                    "Unable to open temporary project file",
                                    path_to_utf8(dest) + ": " + w.detail());
        case detail::AtomicWriteStage::WriteTemp:
            return core::make_error(core::ErrorCode::ParseError,
                                    "Failed writing temporary project file",
                                    path_to_utf8(dest) + ": " + w.detail());
        case detail::AtomicWriteStage::Replace:
            return core::make_error(core::ErrorCode::ParseError,
                                    w.dest_locked
                                        ? "Cannot save the project: the file is open in another program"
                                        : "Failed to atomically replace project file",
                                    path_to_utf8(dest) + ": " + w.detail());
    }
    return core::ok_result();
}

core::Result<void> save_project_impl(const ProjectDoc& doc, const std::filesystem::path& path,
                                     core::JobContext& job,
                                     const ProjectSaveOptions& options) {
    if (path.empty() || !path.has_filename()) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Project path has no file name", path_to_utf8(path));
    }
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty() && !path_exists(parent)) {
        return core::make_error(core::ErrorCode::FileNotFound,
                                "Project directory does not exist", path_to_utf8(parent));
    }
    if (job.is_cancelled()) {
        return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
    }

    const bool dest_existed = path_exists(path);
    auto bytes = serialize_project_to_zip(doc, options.deflate_level, dest_existed, job);
    if (!bytes) return bytes.error();
    if (job.is_cancelled()) {
        return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
    }

    const std::filesystem::path bak = backup_path(path);
    bool backup_made = false;

    if (options.backup_before_save && dest_existed) {
        std::error_code ec;
        bool locked = false;
        if (!atomic_replace_file(path, bak, ec, detail::ReplaceMode::Rename, &locked)) {
            // Nothing has been touched yet: the project and any older .bak
            // are exactly as they were.
            return fs_error(core::ErrorCode::ParseError,
                            locked ? "Cannot save the project: the file is open in another program"
                                   : "Unable to move project file to backup",
                            path, ec);
        }
        backup_made = true;
    }

    auto written = write_file_atomic(path, *bytes);
    if (!written) {
        if (backup_made) {
            std::error_code ec;
            atomic_replace_file(bak, path, ec);
        }
        return written.error();
    }

    if (options.clear_recovery_journal) {
        const std::filesystem::path jp = recovery_journal_path(path);
        std::error_code ec;
        if (path_exists(jp)) std::filesystem::remove(jp, ec);
    }
    job.report_progress(1.0, "save_project");
    return core::ok_result();
}

} // namespace

core::Result<void> save_project(const ProjectDoc& doc, const std::filesystem::path& path,
                                const ProjectSaveOptions& options) {
    core::JobContext job;
    return save_project_impl(doc, path, job, options);
}

core::Result<void> save_project(const ProjectDoc& doc, const std::filesystem::path& path,
                                core::JobContext& job, const ProjectSaveOptions& options) {
    return save_project_impl(doc, path, job, options);
}

// =============================================================================
//  Public: load_project
// =============================================================================

namespace {

core::Result<ProjectDoc> load_project_impl(const std::filesystem::path& path,
                                           core::JobContext& job) try {
    if (!path_exists(path)) {
        return core::make_error(core::ErrorCode::FileNotFound,
                                "Project file does not exist", path_to_utf8(path));
    }
    auto arc_res = open_zip_archive(path);
    if (!arc_res) return arc_res.error();
    const ZipArchive& arc = **arc_res;

    ProjectDoc doc;

    // --- manifest.json (required) -------------------------------------------
    {
        auto bytes = read_zip_entry(arc, std::string(kGprojManifestEntry));
        if (!bytes && bytes.error().code == core::ErrorCode::OutOfMemory) return bytes.error();
        if (!bytes) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Project archive has no manifest.json", path_to_utf8(path));
        }
        nlohmann::json j;
        try {
            j = nlohmann::json::parse(to_text(*bytes));
        } catch (const std::exception& ex) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Malformed manifest.json", std::string(ex.what()));
        }
        auto manifest = manifest_from_json(j);
        if (!manifest) return manifest.error();
        doc.manifest = std::move(*manifest);
    }

    // --- scene.json (required) ----------------------------------------------
    {
        auto bytes = read_zip_entry(arc, std::string(kGprojSceneEntry));
        if (!bytes && bytes.error().code == core::ErrorCode::OutOfMemory) return bytes.error();
        if (!bytes) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Project archive has no scene.json", path_to_utf8(path));
        }
        try {
            doc.scene = nlohmann::json::parse(to_text(*bytes));
        } catch (const std::exception& ex) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Malformed scene.json", std::string(ex.what()));
        }
        if (!doc.scene.is_object() && !doc.scene.is_array()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "scene.json must be a JSON object or array");
        }
    }

    // --- preview.png (optional) ---------------------------------------------
    if (arc.by_name.count(std::string(kGprojPreviewEntry)) != 0) {
        auto bytes = read_zip_entry(arc, std::string(kGprojPreviewEntry));
        if (!bytes) return bytes.error();
        if (!bytes->empty() && !is_valid_png(*bytes)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Project preview.png is not a valid PNG", path_to_utf8(path));
        }
        doc.preview_png = std::move(*bytes);
    }

    // --- external_refs.json (optional) --------------------------------------
    if (arc.by_name.count(std::string(kGprojExternalRefsEntry)) != 0) {
        auto bytes = read_zip_entry(arc, std::string(kGprojExternalRefsEntry));
        if (!bytes) return bytes.error();
        nlohmann::json j;
        try {
            j = nlohmann::json::parse(to_text(*bytes));
        } catch (const std::exception& ex) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Malformed external_refs.json", std::string(ex.what()));
        }
        if (!j.is_object() || !j.contains("refs") || !j["refs"].is_array()) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "external_refs.json missing 'refs' array");
        }
        for (const auto& rj : j["refs"]) {
            auto ref = external_ref_from_json(rj);
            if (!ref) return ref.error();
            doc.external_refs.push_back(std::move(*ref));
        }
    }

    // --- recovery_wal.json (optional) ---------------------------------------
    if (arc.by_name.count(std::string(kGprojRecoveryWalEntry)) != 0) {
        auto bytes = read_zip_entry(arc, std::string(kGprojRecoveryWalEntry));
        if (!bytes) return bytes.error();
        auto parsed = parse_recovery_journal(to_text(*bytes));
        if (!parsed) return parsed.error();
        doc.recovery_wal = std::move(*parsed);
    }

    // --- assets -------------------------------------------------------------
    struct AssetRef {
        std::string name;
        std::uint64_t index;
    };
    std::vector<AssetRef> grid_entries, grid_meta_entries, table_entries,
        raster_entries, style_entries;
    for (const auto& [name, index] : arc.by_name) {
        if (has_prefix(name, "assets/grids/") && has_suffix(name, ".grd7")) {
            grid_entries.push_back(AssetRef{name, index});
        } else if (has_prefix(name, "assets/grids/") && has_suffix(name, ".meta.json")) {
            grid_meta_entries.push_back(AssetRef{name, index});
        } else if (has_prefix(name, "assets/tables/") && has_suffix(name, ".sqlite")) {
            table_entries.push_back(AssetRef{name, index});
        } else if (has_prefix(name, "assets/rasters/") && has_suffix(name, ".tif")) {
            raster_entries.push_back(AssetRef{name, index});
        } else if (has_prefix(name, "assets/styles/") && has_suffix(name, ".clr")) {
            style_entries.push_back(AssetRef{name, index});
        }
    }
    auto stem_of = [](const std::string& name, std::string_view prefix,
                      std::string_view suffix) -> std::string {
        return name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
    };

    // Grid CRS metadata map
    std::map<std::string, std::string> grid_crs;
    for (const AssetRef& e : grid_meta_entries) {
        const std::string id = stem_of(e.name, "assets/grids/", ".meta.json");
        if (!is_valid_asset_id(id)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Invalid embedded grid metadata id", e.name);
        }
        auto bytes = read_zip_entry(arc, e.name);
        if (!bytes) return bytes.error();
        try {
            const auto j = nlohmann::json::parse(to_text(*bytes));
            if (j.is_object() && j.contains("crs_wkt") && j["crs_wkt"].is_string()) {
                grid_crs[id] = j["crs_wkt"].get<std::string>();
            }
        } catch (const std::exception& ex) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Malformed grid metadata JSON", e.name + ": " + ex.what());
        }
    }

    job.report_progress(0.1, "load grids");
    for (const AssetRef& e : grid_entries) {
        if (job.is_cancelled()) {
            return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
        }
        const std::string id = stem_of(e.name, "assets/grids/", ".grd7");
        if (!is_valid_asset_id(id)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Invalid embedded grid id", e.name);
        }
        auto bytes = read_zip_entry(arc, e.name);
        if (!bytes) return bytes.error();
        auto grid = parse_surfer_grd(*bytes, job);
        if (!grid) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Invalid embedded Surfer 7 grid",
                                    id + ": " + grid.error().message);
        }
        const auto it = grid_crs.find(id);
        if (it != grid_crs.end()) grid->crs_wkt = it->second;
        EmbeddedGrid eg;
        eg.id = id;
        eg.grid = std::move(*grid);
        doc.grids.push_back(std::move(eg));
    }
    std::sort(doc.grids.begin(), doc.grids.end(),
              [](const EmbeddedGrid& a, const EmbeddedGrid& b) { return a.id < b.id; });

    job.report_progress(0.4, "load tables");
    for (const AssetRef& e : table_entries) {
        if (job.is_cancelled()) {
            return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
        }
        const std::string id = stem_of(e.name, "assets/tables/", ".sqlite");
        if (!is_valid_asset_id(id)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Invalid embedded table id", e.name);
        }
        auto bytes = read_zip_entry(arc, e.name);
        if (!bytes) return bytes.error();
        auto table = parse_project_table(id, *bytes);
        if (!table) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Invalid embedded SQLite table",
                                    id + ": " + table.error().message);
        }
        doc.tables.push_back(std::move(*table));
    }
    std::sort(doc.tables.begin(), doc.tables.end(),
              [](const ProjectTable& a, const ProjectTable& b) { return a.id < b.id; });

    for (const AssetRef& e : raster_entries) {
        const std::string id = stem_of(e.name, "assets/rasters/", ".tif");
        if (!is_valid_asset_id(id)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Invalid embedded raster id", e.name);
        }
        auto bytes = read_zip_entry(arc, e.name);
        if (!bytes) return bytes.error();
        EmbeddedRaster er;
        er.id = id;
        er.data = std::move(*bytes);
        doc.rasters.push_back(std::move(er));
    }
    std::sort(doc.rasters.begin(), doc.rasters.end(),
              [](const EmbeddedRaster& a, const EmbeddedRaster& b) { return a.id < b.id; });

    for (const AssetRef& e : style_entries) {
        const std::string id = stem_of(e.name, "assets/styles/", ".clr");
        if (!is_valid_asset_id(id)) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Invalid embedded style id", e.name);
        }
        auto bytes = read_zip_entry(arc, e.name);
        if (!bytes) return bytes.error();
        EmbeddedStyle es;
        es.id = id;
        es.data = std::move(*bytes);
        doc.styles.push_back(std::move(es));
    }
    std::sort(doc.styles.begin(), doc.styles.end(),
              [](const EmbeddedStyle& a, const EmbeddedStyle& b) { return a.id < b.id; });

    job.report_progress(1.0, "load_project");
    return doc;
} GS_IO_CATCH_ALLOC("load_project")

} // namespace

core::Result<ProjectDoc> load_project(const std::filesystem::path& path) {
    core::JobContext job;
    return load_project_impl(path, job);
}

core::Result<ProjectDoc> load_project(const std::filesystem::path& path, core::JobContext& job) {
    return load_project_impl(path, job);
}

// =============================================================================
//  Public: auto-recovery load & preview peek
// =============================================================================

core::Result<ProjectLoadOutcome> load_project_with_recovery(const std::filesystem::path& path) {
    core::JobContext job;
    ProjectLoadOutcome outcome;

    auto primary = load_project_impl(path, job);
    if (primary) {
        outcome.doc = std::move(*primary);
    } else {
        const std::filesystem::path bak = backup_path(path);
        if (!path_exists(bak)) {
            return primary.error();
        }
        auto from_backup = load_project_impl(bak, job);
        if (!from_backup) return primary.error();
        outcome.doc = std::move(*from_backup);
        outcome.loaded_from_backup = true;
    }

    // Prefer the sidecar journal; fall back to the embedded journal.
    std::optional<RecoveryJournal> journal;
    auto sidecar = read_recovery_journal(path);
    if (sidecar) {
        if (sidecar->has_value()) journal = std::move(**sidecar);
    } else {
        // A corrupt sidecar journal must not hide a usable project. Treat the
        // corrupt journal as stale and continue.
        outcome.stale_recovery_journal_ignored = true;
    }
    if (!journal.has_value() && outcome.doc.recovery_wal.has_value()
        && outcome.doc.recovery_wal->has_payload()) {
        journal = *outcome.doc.recovery_wal;
    }

    if (journal.has_value()) {
        if (!journal->base_modified_utc.empty()
            && journal->base_modified_utc != outcome.doc.manifest.modified_utc) {
            outcome.stale_recovery_journal_ignored = true;
        } else {
            auto applied = apply_recovery_journal(outcome.doc, *journal);
            if (!applied) return applied.error();
            outcome.recovery_journal_applied = true;
            outcome.pending_journal = *journal;
        }
    }
    return outcome;
}

core::Result<std::vector<std::uint8_t>> read_project_preview(const std::filesystem::path& path) {
    if (!path_exists(path)) {
        return core::make_error(core::ErrorCode::FileNotFound,
                                "Project file does not exist", path_to_utf8(path));
    }
    auto arc_res = open_zip_archive(path);
    if (!arc_res) return arc_res.error();
    const ZipArchive& arc = **arc_res;
    if (arc.by_name.count(std::string(kGprojPreviewEntry)) == 0) {
        return std::vector<std::uint8_t>{};
    }
    auto bytes = read_zip_entry(arc, std::string(kGprojPreviewEntry));
    if (!bytes) return bytes.error();
    if (!bytes->empty() && !is_valid_png(*bytes)) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Project preview.png is not a valid PNG", path.string());
    }
    return bytes;
}

} // namespace gs::io
