#pragma once
// =============================================================================
//  gs_io/gs_io_internal.hpp — INTERNAL helpers shared by the gs_io codecs.
//  Not part of the public API (no stability guarantees).
//
//    * plausible_count(): rejects element counts read from a file that cannot
//      possibly be backed by the bytes left in that file, or that exceed a hard
//      cap, BEFORE they reach resize()/reserve().
//    * zip_entry_byte_cap(): per-entry limit for decompressed ZIP members.
//    * GS_IO_CATCH_ALLOC(): function-try-block handlers that turn
//      std::bad_alloc / std::length_error into an ErrorCode::OutOfMemory Result.
//    * atomic_write_file() / atomic_replace_file() / make_unique_temp_path():
//      crash-safe "write temp, flush, rename over destination" shared by
//      project_io, db_import and save_surfer_grd (defined in project_io.cpp).
// =============================================================================

#include <gs/core/types.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <cstddef>
#include <ostream>

namespace gs::io::detail {

// Default hard cap on the number of elements any single count read from a file
// may announce (independent of element size): 2^32.
inline constexpr std::uint64_t kDefaultMaxElements = 1ULL << 32;

// True when `count` elements of at least `elem_size` bytes each can fit in the
// `remaining_bytes` still unread in the input and `count <= hard_cap`.
// elem_size is the MINIMUM encoded size of one element (0 is treated as 1).
// Overflow-safe.
[[nodiscard]] constexpr bool plausible_count(std::uint64_t count, std::uint64_t elem_size,
                                             std::uint64_t remaining_bytes,
                                             std::uint64_t hard_cap = kDefaultMaxElements) noexcept {
    if (count > hard_cap) return false;
    if (elem_size == 0) elem_size = 1;
    return count <= remaining_bytes / elem_size;
}

// --- Dense table budget (spreadsheet importers) ------------------------------
// Spreadsheet formats address cells sparsely (a row / column index per cell,
// or repeat counts), but the importers materialise a dense rows x cols table
// at ~48 bytes per cell. A few bytes of input can therefore ask for an
// enormous table: one BIFF cell at (65535, 65535), one XLSX value at
// XFD1048576, or an ODS cell with number-columns-repeated=16384 inside a row
// with number-rows-repeated=1048576.
//
// A dense table of `cells` cells is accepted when it is small in absolute
// terms (<= kMaxSparseTableCells, the same 2^26 cap the SYLK reader uses), or
// when it is mostly backed by the input: at least a quarter of its cells were
// written out individually in the file (`source_cells`: value cells / cell
// elements, each counted once, not multiplied by repeat counts). Genuinely
// large, filled sheets therefore still load; only "huge and almost empty" is
// refused.
inline constexpr std::uint64_t kMaxSparseTableCells = 1ULL << 26;  // 67M cells

[[nodiscard]] constexpr bool dense_cells_plausible(
    std::uint64_t cells, std::uint64_t source_cells,
    std::uint64_t sparse_cap = kMaxSparseTableCells) noexcept {
    return cells <= sparse_cap || cells / 4 <= source_cells;
}

// Same for a rows x cols rectangle (overflow-safe).
[[nodiscard]] constexpr bool dense_table_plausible(
    std::uint64_t rows, std::uint64_t cols, std::uint64_t source_cells,
    std::uint64_t sparse_cap = kMaxSparseTableCells) noexcept {
    if (rows == 0 || cols == 0) return true;
    if (cols > std::numeric_limits<std::uint64_t>::max() / rows) return false;
    return dense_cells_plausible(rows * cols, source_cells, sparse_cap);
}

[[nodiscard]] inline core::Error sparse_table_error(const char* format_name, std::uint64_t rows,
                                                    std::uint64_t cols,
                                                    std::uint64_t source_cells) {
    return core::make_error(
        core::ErrorCode::ParseError,
        std::string(format_name) +
            " worksheet is too large and too sparse to load (a stray value far away from "
            "the data, or a corrupt file)",
        std::to_string(rows) + " rows x " + std::to_string(cols) + " columns for " +
            std::to_string(source_cells) + " stored cells");
}

// Bytes left between the current read position and the end of a seekable
// stream. Returns 0 if the stream is not seekable / in a failed state. The
// read position is preserved.
[[nodiscard]] inline std::uint64_t stream_remaining_bytes(std::istream& is) {
    if (!is) return 0;
    const std::istream::pos_type cur = is.tellg();
    if (cur == std::istream::pos_type(-1)) return 0;
    is.seekg(0, std::ios::end);
    const std::istream::pos_type end = is.tellg();
    is.seekg(cur, std::ios::beg);
    if (end == std::istream::pos_type(-1) || !is || end < cur) {
        is.clear();
        is.seekg(cur, std::ios::beg);
        return 0;
    }
    return static_cast<std::uint64_t>(end - cur);
}

// stream_remaining_bytes() seeks to the end and back, which makes a file
// stream throw away its read buffer; calling it per record turns a buffered
// sequential read into one refill per record. For loops, measure the stream
// once with this probe: remaining() then only asks for the current position
// (no seek, the buffer survives).
class StreamSizeProbe {
public:
    explicit StreamSizeProbe(std::istream& is) {
        if (!is) return;
        const std::istream::pos_type cur = is.tellg();
        if (cur == std::istream::pos_type(-1)) return;
        total_ = static_cast<std::uint64_t>(cur) + stream_remaining_bytes(is);
    }

    // Bytes between the current read position and the end measured at
    // construction; 0 when the position is unknown or the stream has failed.
    [[nodiscard]] std::uint64_t remaining(std::istream& is) const {
        if (!is) return 0;
        const std::istream::pos_type cur = is.tellg();
        if (cur == std::istream::pos_type(-1)) return 0;
        const auto pos = static_cast<std::uint64_t>(cur);
        return pos < total_ ? total_ - pos : 0;
    }

    [[nodiscard]] std::uint64_t total() const noexcept { return total_; }

private:
    std::uint64_t total_{0};
};

// --- ZIP entry size cap ----------------------------------------------------
// Decompressed size limit for one member of a ZIP container (.gproj, .xlsx,
// .ods, ...). The readers never trust the header size: the buffer only grows
// with bytes actually inflated, so a lying header cannot force a huge
// allocation. The cap therefore only has to stop pathological archives and
// is set well above anything the app itself writes (a 2 GiB cap would refuse
// to reopen .gproj files holding grids of >268M nodes). Default 64 GiB;
// adjustable at runtime through set_zip_entry_byte_cap().
inline constexpr std::uint64_t kDefaultZipEntryByteCap = 64ULL * 1024ULL * 1024ULL * 1024ULL;

inline std::atomic<std::uint64_t>& zip_entry_byte_cap_storage() noexcept {
    static std::atomic<std::uint64_t> cap{kDefaultZipEntryByteCap};
    return cap;
}
[[nodiscard]] inline std::uint64_t zip_entry_byte_cap() noexcept {
    return zip_entry_byte_cap_storage().load(std::memory_order_relaxed);
}
inline void set_zip_entry_byte_cap(std::uint64_t bytes) noexcept {
    zip_entry_byte_cap_storage().store(bytes == 0 ? kDefaultZipEntryByteCap : bytes,
                                       std::memory_order_relaxed);
}
// Initial read buffer for a ZIP member: the header size is not trusted, so the
// buffer grows with the bytes actually decompressed beyond this.
inline constexpr std::uint64_t kZipInitialReserve = 64ULL * 1024ULL * 1024ULL;

// Growing a multi-GiB buffer by doubling zero-fills and copies every byte
// about twice and briefly needs 1.5x the final size. The announced size is
// therefore honoured up front (one allocation, no copy) when the bytes the
// member really occupies in the archive back it up: at most
// kZipTrustedRatio x its compressed size, and the compressed size itself
// fits in the archive file. Binary grids compress 1-4x and JSON ~10x, so
// real project members qualify, while a header that lies can make us
// allocate no more than 16x the size of the file on disk. Anything else
// (unknown sizes, extreme ratios) takes the incremental path.
inline constexpr std::uint64_t kZipTrustedRatio = 16;

[[nodiscard]] constexpr std::uint64_t zip_initial_buffer_size(
    std::uint64_t announced_size, bool compressed_size_known, std::uint64_t compressed_size,
    std::uint64_t archive_file_size) noexcept {
    if (announced_size <= kZipInitialReserve) return announced_size;
    if (compressed_size_known && archive_file_size != 0 &&
        compressed_size <= archive_file_size &&
        announced_size / kZipTrustedRatio <= compressed_size) {
        return announced_size;
    }
    return kZipInitialReserve;
}

// --- Allocation failure -> Result ------------------------------------------
[[nodiscard]] inline core::Error alloc_error(const char* where) {
    return core::make_error(core::ErrorCode::OutOfMemory,
                            "Out of memory while reading input (file too large or corrupt)",
                            where ? std::string(where) : std::string());
}

// --- Atomic file replacement (defined in project_io.cpp) --------------------
// How atomic_replace_file() treats an existing destination.
enum class ReplaceMode : std::uint8_t {
    // Plain rename-over: the destination becomes the source file, with the
    // source's metadata. Used for moves (e.g. project -> .bak).
    Rename,
    // "Safe save": the destination keeps its identity where the platform
    // allows (Windows: ReplaceFileW keeps ACLs, attributes, creation time and
    // alternate streams; falls back to a plain rename when unsupported).
    KeepDestMetadata,
};

// Atomically replaces `dst` with `src` (overwriting `dst` if it exists).
//
// On Windows a rename over a file that another process has open without
// FILE_SHARE_DELETE fails (ERROR_ACCESS_DENIED / ERROR_SHARING_VIOLATION);
// virus scanners, search indexers and sync clients do that for a few
// milliseconds after every write. The call therefore retries with a short
// back-off (about half a second in total) before giving up. `locked`
// (optional) is set when the final failure still looks like "the file is
// open in another program" rather than a permissions problem.
bool atomic_replace_file(const std::filesystem::path& src,
                         const std::filesystem::path& dst,
                         std::error_code& ec,
                         ReplaceMode mode = ReplaceMode::Rename,
                         bool* locked = nullptr);

// Temp path next to `dest`, unique per process and call:
//   <dest>.~<8 hex>   (hash of pid, per-process random salt and a counter;
//   kept short so long destination paths stay under MAX_PATH)
[[nodiscard]] std::filesystem::path make_unique_temp_path(const std::filesystem::path& dest);

// True when `name` is `<dest_filename>.~` followed by exactly 8 lower-case hex
// digits, i.e. a temp file make_unique_temp_path() produced for that
// destination.
[[nodiscard]] bool is_temp_name_for(const std::filesystem::path& dest_filename,
                                    const std::filesystem::path& name);

// Best effort: deletes temp files of `dest` (see is_temp_name_for) that are
// older than `min_age_seconds`, left behind by a crashed or killed save.
// Returns the number of files removed. Never throws.
std::size_t sweep_stale_temp_files(const std::filesystem::path& dest,
                                   std::uint64_t min_age_seconds = 24u * 60u * 60u) noexcept;

enum class AtomicWriteStage : std::uint8_t {
    Ok,         // destination now holds the new bytes
    OpenTemp,   // could not create the temp file next to the destination
    WriteTemp,  // could not write / flush the temp file (disk full, I/O error)
    Replace,    // temp written, but the destination could not be replaced
};

struct AtomicWriteOutcome {
    AtomicWriteStage failed{AtomicWriteStage::Ok};
    std::error_code ec;          // OS error of the failing step
    bool dest_locked{false};     // Replace failed because another program has the file open
    bool wrote_in_place{false};  // succeeded through the non-atomic in-place fallback

    [[nodiscard]] bool ok() const noexcept { return failed == AtomicWriteStage::Ok; }
    // "<OS message>" plus, when dest_locked, a hint to close the other program.
    [[nodiscard]] std::string detail() const;
};

struct AtomicWriteOptions {
    // When the destination cannot be replaced because another program keeps it
    // open (and still lets us write to it), overwrite it in place instead of
    // failing. Not atomic: an interrupted write leaves a truncated file. Meant
    // for single-file exports whose pre-atomic behaviour was exactly that.
    bool allow_in_place_fallback{false};
};

// Writes `bytes` to `dest` so that `dest` holds either its previous contents
// or the complete new ones:
//   1. sweeps stale temp files of `dest` (once per destination and process);
//   2. creates `<dest>.~xxxxxxxx` exclusively (a name collision picks a new
//      name instead of clobbering somebody else's file);
//   3. writes, flushes to stable storage (FlushFileBuffers / fsync), closes;
//   4. replaces `dest` (atomic_replace_file, KeepDestMetadata).
// The temp file is removed on every failure path.
[[nodiscard]] AtomicWriteOutcome atomic_write_file(const std::filesystem::path& dest,
                                                   std::span<const std::uint8_t> bytes,
                                                   AtomicWriteOptions options = {});

} // namespace gs::io::detail

// Appended after a function body written as a function-try-block:
//
//   core::Result<X> load_x(...) try {
//       ...
//   } GS_IO_CATCH_ALLOC("load_x")
//
// converts allocation failures (std::bad_alloc, std::length_error from
// vector/string sizing) into an ErrorCode::OutOfMemory error Result.
#define GS_IO_CATCH_ALLOC(where)                                         \
    catch (const std::bad_alloc&) {                                      \
        return ::gs::io::detail::alloc_error(where);                     \
    } catch (const std::length_error&) {                                 \
        return ::gs::io::detail::alloc_error(where);                     \
    }
