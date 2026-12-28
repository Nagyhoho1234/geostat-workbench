#pragma once
// =============================================================================
//  file_io.hpp — internal: atomic file writes, sidecar headers, fault
//  injection for crash-safety tests, and a small memory-mapping wrapper
//  (Win32 / POSIX) used by GridStack.
// =============================================================================

#include "gw/model/ids.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace gw::persistence::detail {

// ---- atomic writes ----------------------------------------------------------------
// <path>.tmp is written and flushed to disk, then renamed over <path>.
[[nodiscard]] Result<void> write_bytes_atomic(const std::filesystem::path&, std::span<const std::byte>);
[[nodiscard]] Result<void> copy_file_atomic(const std::filesystem::path& from, const std::filesystem::path& to);
[[nodiscard]] Result<std::string> read_file(const std::filesystem::path&);
[[nodiscard]] Result<nlohmann::json> read_json(const std::filesystem::path&);

// ---- fault injection (tests only) ----------------------------------------------------
// When armed with n >= 0, the n-th atomic write/copy from now (0-based) "crashes":
// it leaves a truncated <path>.tmp, does not rename, and fails with
// gw.persist.simulated_crash. Every later write fails the same way until
// disarmed (-1), like a process that died. Not thread-safe; tests only.
void set_write_fault(int n);
[[nodiscard]] int atomic_write_count() noexcept;   // writes since the last set_write_fault
// Counts one non-atomic file write (a .gwpz entry being extracted) and says
// whether the armed fault hits it, so tests can simulate a full disk (N-48).
[[nodiscard]] bool plain_write_fault() noexcept;

// ---- sidecar headers (.gwcol / .gwgrid) ---------------------------------------------
// magic (8) | u64 LE header length | JSON | zero padding to 'align'
[[nodiscard]] std::string make_sidecar_prefix(std::string_view magic, const nlohmann::json& header,
                                              std::size_t align);
struct SidecarHeader {
    nlohmann::json header;
    std::uint64_t data_offset = 0;
    std::uint64_t file_size = 0;
};
[[nodiscard]] Result<SidecarHeader> read_sidecar_header(const std::filesystem::path&, std::string_view magic,
                                                        std::size_t align);

[[nodiscard]] Error corrupt(const std::filesystem::path&, const std::string& what);
[[nodiscard]] Error io_error(const std::filesystem::path&, const std::string& what);

// ---- memory mapping -------------------------------------------------------------------
// Maps [offset, offset+length) of an existing file. The mapping is released by
// the destructor; no handle stays open afterwards (Windows would otherwise
// block renaming/deleting the file).
class MappedRegion {
public:
    MappedRegion() = default;
    ~MappedRegion();
    MappedRegion(const MappedRegion&) = delete;
    MappedRegion& operator=(const MappedRegion&) = delete;
    MappedRegion(MappedRegion&&) noexcept;
    MappedRegion& operator=(MappedRegion&&) noexcept;

    [[nodiscard]] static Result<MappedRegion> map(const std::filesystem::path&, std::uint64_t offset,
                                                  std::uint64_t length, bool writable);
    [[nodiscard]] std::byte* data() noexcept { return data_; }
    [[nodiscard]] const std::byte* data() const noexcept { return data_; }
    [[nodiscard]] std::uint64_t size() const noexcept { return length_; }
    Result<void> flush();

private:
    void release() noexcept;
    std::byte* data_ = nullptr;        // start of the requested range
    void* base_ = nullptr;             // start of the mapped view (aligned)
    std::uint64_t length_ = 0;
    std::uint64_t view_length_ = 0;
    void* file_ = nullptr;             // Win32 HANDLE
    void* mapping_ = nullptr;          // Win32 HANDLE
    int fd_ = -1;                      // POSIX
};

}  // namespace gw::persistence::detail
