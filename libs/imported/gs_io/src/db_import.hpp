#pragma once
// =============================================================================
//  gs_io/db_import.hpp — Database snapshot importer (SQLite / PostgreSQL /
//  ODBC) with OS keychain credential storage
//  (Task T-030, WS-03, Spec Ch. 3, Milestone M2)
//
//  Security contract
//  -----------------
//  * No plaintext credential is ever written to disk. A DbConnectionSpec
//    stores only a keychain reference (service + account); the secret is
//    resolved at connect time through KeychainStore.
//  * Windows builds use the OS Credential Manager (advapi32 CredWriteW /
//    CredReadW / CredDeleteW) with target name "GSDB:<service>:<account>",
//    credential type CRED_TYPE_GENERIC. Other platforms use a MemoryKeychain
//    backend (session-only, never serialised).
//  * Legacy .udl files hold a plaintext connection string (including
//    Password=) and are rejected by db_spec_from_json() / db_import_*() with
//    InvalidArgument ("plaintext .udl connection files are not supported").
//  * The JSON serialisation of DbConnectionSpec never contains a password; a
//    "password" / "pwd" property in an input document is a hard error rather
//    than being silently dropped.
//
//  Import contract
//  ---------------
//  db_import_table() executes a SELECT and maps the result set into a
//  TabularTable (headers = column names, rows = TabularCell):
//    NULL -> Blank, integer / float / numeric / boolean -> Number,
//    text / varchar / uuid -> Text, date / timestamp -> DateTime serial days,
//    blob / bytea -> Text ("0x" + uppercase hex).
//  db_snapshot_write_sqlite() copies the result of one or more queries from
//  any backend into a portable SQLite snapshot file; the snapshot can be
//  re-read with db_snapshot_read_sqlite() or imported as a SQLite connection.
// =============================================================================

#include "tabular_text.hpp"

#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <cstddef>

namespace gs::io {

// --- Keychain ------------------------------------------------------------------

/// Abstract secret store. Real backend = OS keychain; MemoryKeychain for tests
/// and platforms without a keychain service.
class KeychainStore {
public:
    virtual ~KeychainStore() = default;
    [[nodiscard]] virtual gs::core::Result<void> store(const std::string& service,
                                                       const std::string& account,
                                                       std::string_view secret) = 0;
    [[nodiscard]] virtual gs::core::Result<std::string> load(const std::string& service,
                                                             const std::string& account) const = 0;
    [[nodiscard]] virtual gs::core::Result<void> erase(const std::string& service,
                                                       const std::string& account) = 0;
    [[nodiscard]] virtual bool available() const noexcept = 0;
    [[nodiscard]] virtual std::string_view backend_name() const noexcept = 0;
};

/// Test / fallback backend. Secrets live in process memory only.
class MemoryKeychain final : public KeychainStore {
public:
    [[nodiscard]] gs::core::Result<void> store(const std::string& service,
                                               const std::string& account,
                                               std::string_view secret) override;
    [[nodiscard]] gs::core::Result<std::string> load(const std::string& service,
                                                     const std::string& account) const override;
    [[nodiscard]] gs::core::Result<void> erase(const std::string& service,
                                               const std::string& account) override;
    [[nodiscard]] bool available() const noexcept override { return true; }
    [[nodiscard]] std::string_view backend_name() const noexcept override { return "memory"; }

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    void clear() { entries_.clear(); }

private:
    struct Entry {
        std::string service;
        std::string account;
        std::string secret;
    };
    std::vector<Entry> entries_;
};

/// OS keychain backend: Windows Credential Manager on Win32, MemoryKeychain
/// everywhere else. The returned instance is process-global and thread-safe.
[[nodiscard]] KeychainStore& os_keychain();

/// Process-wide active keychain (defaults to os_keychain(); tests may swap in a
/// MemoryKeychain and must restore the previous pointer before exiting).
[[nodiscard]] KeychainStore* active_keychain() noexcept;
void set_active_keychain(KeychainStore* store) noexcept;

// --- Connection specification --------------------------------------------------

enum class DbBackend : uint8_t {
    Sqlite = 0,
    Postgres,
    Odbc,
};

[[nodiscard]] std::string_view db_backend_name(DbBackend backend) noexcept;
[[nodiscard]] std::optional<DbBackend> db_backend_from_name(std::string_view name) noexcept;

/// Connection descriptor with NO plaintext secret.
struct DbConnectionSpec {
    DbBackend backend{DbBackend::Sqlite};

    // SQLite
    std::string sqlite_path;

    // PostgreSQL / ODBC
    std::string host;
    uint16_t port{0};
    std::string database;
    std::string user;
    std::string driver;        ///< ODBC driver name, e.g. "SQLite3" / "PostgreSQL Unicode"
    std::string extra_options; ///< Extra connection keywords WITHOUT any password.

    /// Keychain reference for the password. Empty service/account = no password.
    std::string keychain_service;
    std::string keychain_account;
    bool use_keychain{true};

    [[nodiscard]] bool has_keychain_ref() const noexcept {
        return use_keychain && !keychain_service.empty() && !keychain_account.empty();
    }
};

/// Serialise a spec to JSON (never contains a password).
[[nodiscard]] gs::core::Result<std::string> db_spec_to_json(const DbConnectionSpec& spec);

/// Parse a spec from JSON. Rejects plaintext secrets and .udl references.
[[nodiscard]] gs::core::Result<DbConnectionSpec> db_spec_from_json(std::string_view json);

/// Persist a spec file (JSON, no plaintext secret).
[[nodiscard]] gs::core::Result<void> db_spec_save(const std::filesystem::path& path,
                                                  const DbConnectionSpec& spec);

[[nodiscard]] gs::core::Result<DbConnectionSpec> db_spec_load(const std::filesystem::path& path);

/// Build the effective connection string for the backend, resolving the
/// password from `keychain` (never embedded in the returned text for PG/ODBC
/// password fields are passed separately — see split_secret=true).
struct ResolvedDbTarget {
    std::string connection_string;  ///< Without password.
    std::string password;           ///< Resolved from keychain; empty when none.
};
[[nodiscard]] gs::core::Result<ResolvedDbTarget> db_resolve_target(const DbConnectionSpec& spec,
                                                                    const KeychainStore& keychain);

/// Store `password` in `keychain` and fill spec.keychain_service/account.
/// Returns a spec that references the keychain entry only.
[[nodiscard]] gs::core::Result<DbConnectionSpec> db_spec_with_keychain_password(
    DbConnectionSpec spec, std::string_view service, std::string_view account,
    std::string_view password, KeychainStore& keychain);

// --- Import -------------------------------------------------------------------

struct DbImportOptions {
    bool first_row_headers{false}; ///< Promote first result row to headers (default: column names).
    std::size_t max_rows{0};       ///< 0 = unlimited.
    bool parse_dates{true};
};

/// Execute `sql` (a SELECT) on `spec` and return the rows as a TabularTable.
[[nodiscard]] gs::core::Result<TabularTable> db_import_table(
    const DbConnectionSpec& spec,
    std::string_view sql,
    const DbImportOptions& opts = {},
    gs::core::JobContext* job = nullptr);

/// Convenience: import a query from a SQLite database file.
[[nodiscard]] gs::core::Result<TabularTable> db_import_sqlite(
    const std::filesystem::path& db_path,
    std::string_view sql,
    const DbImportOptions& opts = {},
    gs::core::JobContext* job = nullptr);

// --- Snapshot -----------------------------------------------------------------

struct DbSnapshotItem {
    std::string table_name;  ///< Destination table in the snapshot.
    std::string sql;         ///< Source query.
};

/// Copy the result of each item's query from `spec` into a SQLite snapshot file
/// at `out_path` (overwritten). Each row is stored verbatim as TEXT / REAL /
/// INTEGER / NULL. Returns the number of tables written.
[[nodiscard]] gs::core::Result<std::size_t> db_snapshot_write_sqlite(
    const DbConnectionSpec& spec,
    std::span<const DbSnapshotItem> items,
    const std::filesystem::path& out_path,
    gs::core::JobContext* job = nullptr);

/// Import one table from a SQLite snapshot file created by
/// db_snapshot_write_sqlite() (or any SQLite database).
[[nodiscard]] gs::core::Result<TabularTable> db_snapshot_read_sqlite(
    const std::filesystem::path& snapshot_path,
    std::string_view table_name,
    const DbImportOptions& opts = {},
    gs::core::JobContext* job = nullptr);

/// List user tables in a SQLite database / snapshot.
[[nodiscard]] gs::core::Result<std::vector<std::string>> db_sqlite_list_tables(
    const std::filesystem::path& db_path);

}  // namespace gs::io
