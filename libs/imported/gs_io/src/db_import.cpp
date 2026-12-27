// =============================================================================
//  gs_io/db_import.cpp — Database snapshot importer (SQLite / PostgreSQL /
//  ODBC) with OS keychain credential storage (Task T-030, WS-03, Spec Ch. 3)
// windows.h / wincred.h must precede the ODBC headers on MinGW.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincred.h>
#endif

// =============================================================================

#include "db_import.hpp"
#include "gs_io_internal.hpp"

#include <gs/core/number_parse.hpp>

#include "../../gs_mathtext/src/datetime_format.hpp"

#ifndef GS_IO_HAS_SQLITE3
#define GS_IO_HAS_SQLITE3 0
#endif
#ifndef GS_IO_HAS_JSON
#define GS_IO_HAS_JSON 0
#endif
#ifndef GS_IO_HAS_LIBPQ
#define GS_IO_HAS_LIBPQ 0
#endif

#if GS_IO_HAS_SQLITE3
#include <sqlite3.h>
#endif

#if GS_IO_HAS_LIBPQ && __has_include(<libpq-fe.h>)
#define GS_T030_HAVE_LIBPQ 1
#include <libpq-fe.h>
#else
#define GS_T030_HAVE_LIBPQ 0
#endif

#if defined(_WIN32) && __has_include(<sql.h>) && __has_include(<sqlext.h>)
#define GS_T030_HAVE_ODBC 1
#include <sql.h>
#include <sqlext.h>
#else
#define GS_T030_HAVE_ODBC 0
#endif

#if GS_IO_HAS_JSON
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <span>
#include <system_error>

namespace gs::io {

using gs::core::ErrorCode;
using gs::core::JobContext;
using gs::core::Result;

namespace {

// Typed error helper: gs::core::Expected<T, Error> is implicitly constructible
// from gs::core::Error, so a function returning Error converts to any Result<T>.
[[nodiscard]] inline gs::core::Error fail(gs::core::ErrorCode code,
                                          std::string message,
                                          std::string detail = {}) {
    return gs::core::make_error(code, std::move(message), std::move(detail));
}
[[nodiscard]] inline gs::core::Error fail(gs::core::Error e) { return e; }

[[nodiscard]] std::string to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

[[nodiscard]] std::string trim_copy(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

/// Case-insensitive substring search for plaintext secret markers.
[[nodiscard]] bool contains_password_keyword(std::string_view text) {
    const std::string lower = to_lower_ascii(text);
    return lower.find("password=") != std::string::npos ||
           lower.find("password =") != std::string::npos ||
           lower.find("pwd=") != std::string::npos ||
           lower.find("pwd =") != std::string::npos;
}

// --- MemoryKeychain -----------------------------------------------------------

}  // namespace

Result<void> MemoryKeychain::store(const std::string& service, const std::string& account,
                                   std::string_view secret) {
    if (service.empty() || account.empty()) {
        return fail(ErrorCode::InvalidArgument,
            "keychain service and account must not be empty");
    }
    for (auto& e : entries_) {
        if (e.service == service && e.account == account) {
            e.secret.assign(secret);
            return gs::core::ok_result();
        }
    }
    entries_.push_back(Entry{service, account, std::string(secret)});
    return gs::core::ok_result();
}

Result<std::string> MemoryKeychain::load(const std::string& service, const std::string& account) const {
    for (const auto& e : entries_) {
        if (e.service == service && e.account == account) return e.secret;
    }
    return fail(ErrorCode::FileNotFound,
        "no keychain entry for service '" + service + "' account '" + account + "'");
}

Result<void> MemoryKeychain::erase(const std::string& service, const std::string& account) {
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->service == service && it->account == account) {
            entries_.erase(it);
            return gs::core::ok_result();
        }
    }
    return fail(ErrorCode::FileNotFound,
        "no keychain entry for service '" + service + "' account '" + account + "'");
}

namespace {

// --- OS keychain (Windows Credential Manager) ---------------------------------

#if defined(_WIN32)

[[nodiscard]] std::wstring widen_utf8(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

[[nodiscard]] std::string narrow_utf8(const wchar_t* w, std::size_t max_bytes) {
    if (!w || max_bytes == 0) return {};
    // CREDENTIAL::CredentialBlob is not NUL-terminated; bound by max_bytes.
    std::size_t len = 0;
    const std::size_t cap = max_bytes / sizeof(wchar_t);
    while (len < cap && w[len] != L'\0') ++len;
    if (len == 0) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(len), out.data(), n, nullptr, nullptr);
    return out;
}

class WindowsCredentialKeychain final : public KeychainStore {
public:
    [[nodiscard]] std::string target_name(const std::string& service, const std::string& account) const {
        return "GSDB:" + service + ":" + account;
    }

    [[nodiscard]] Result<void> store(const std::string& service, const std::string& account,
                                     std::string_view secret) override {
        if (service.empty() || account.empty()) {
            return fail(ErrorCode::InvalidArgument,
                "keychain service and account must not be empty");
        }
        const std::wstring target = widen_utf8(target_name(service, account));
        const std::wstring user = widen_utf8(account);
        std::wstring blob_holder = widen_utf8(secret);
        const DWORD blob_bytes = static_cast<DWORD>(blob_holder.size() * sizeof(wchar_t));

        CREDENTIALW cred{};
        cred.Type = CRED_TYPE_GENERIC;
        cred.TargetName = const_cast<LPWSTR>(target.c_str());
        cred.Comment = const_cast<LPWSTR>(L"Gridding Studio DB credential");
        cred.CredentialBlobSize = blob_bytes;
        cred.CredentialBlob = blob_bytes > 0
            ? reinterpret_cast<LPBYTE>(blob_holder.data())
            : nullptr;
        cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
        cred.UserName = const_cast<LPWSTR>(user.c_str());

        if (!CredWriteW(&cred, 0)) {
            return fail(ErrorCode::ParseError,
                "Windows Credential Manager write failed",
                "GetLastError=" + std::to_string(GetLastError()));
        }
        return gs::core::ok_result();
    }

    [[nodiscard]] Result<std::string> load(const std::string& service,
                                           const std::string& account) const override {
        const std::wstring target = widen_utf8(target_name(service, account));
        PCREDENTIALW cred = nullptr;
        if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred)) {
            return fail(ErrorCode::FileNotFound,
                "no OS keychain entry for service '" + service + "' account '" + account + "'",
                "GetLastError=" + std::to_string(GetLastError()));
        }
        std::string out = narrow_utf8(reinterpret_cast<const wchar_t*>(cred->CredentialBlob),
                                      static_cast<std::size_t>(cred->CredentialBlobSize));
        CredFree(cred);
        return out;
    }

    [[nodiscard]] Result<void> erase(const std::string& service, const std::string& account) override {
        const std::wstring target = widen_utf8(target_name(service, account));
        if (!CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0)) {
            return fail(ErrorCode::FileNotFound,
                "OS keychain entry could not be deleted",
                "GetLastError=" + std::to_string(GetLastError()));
        }
        return gs::core::ok_result();
    }

    [[nodiscard]] bool available() const noexcept override { return true; }
    [[nodiscard]] std::string_view backend_name() const noexcept override { return "os:wincred"; }
};

#endif


// --- SQLite helpers -----------------------------------------------------------

[[nodiscard]] std::optional<double> maybe_serial_date(std::string_view text) {
    const std::string t = trim_copy(text);
    if (t.empty()) return std::nullopt;
    if (auto s = gs::mathtext::parse_datetime(t)) return s;
    return std::nullopt;
}

[[nodiscard]] std::string hex_blob(const unsigned char* data, std::size_t n) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(2 + n * 2);
    out += "0x";
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(kHex[data[i] >> 4]);
        out.push_back(kHex[data[i] & 0x0F]);
    }
    return out;
}

struct ColumnMeta {
    std::string name;
    std::string declared_type;  ///< lower-case
};

#if GS_IO_HAS_SQLITE3
struct SqliteDb {
    sqlite3* db{nullptr};
    SqliteDb() = default;
    SqliteDb(const SqliteDb&) = delete;
    SqliteDb& operator=(const SqliteDb&) = delete;
    SqliteDb(SqliteDb&& o) noexcept : db(o.db) { o.db = nullptr; }
    SqliteDb& operator=(SqliteDb&& o) noexcept {
        if (this != &o) {
            if (db) sqlite3_close(db);
            db = o.db;
            o.db = nullptr;
        }
        return *this;
    }
    ~SqliteDb() { if (db) sqlite3_close(db); }
};

[[maybe_unused]] Result<void> sqlite_check(int rc, sqlite3* db, const char* what) {
    if (rc == SQLITE_OK || rc == SQLITE_ROW || rc == SQLITE_DONE) return gs::core::ok_result();
    std::string msg = what ? what : "sqlite error";
    msg += ": ";
    msg += db ? sqlite3_errmsg(db) : sqlite3_errstr(rc);
    return fail(ErrorCode::ParseError, std::move(msg));
}

[[nodiscard]] gs::core::Result<SqliteDb> open_sqlite_ro(const std::string& path) {
    if (path.empty() || path == ":memory:") {
        return fail(ErrorCode::InvalidArgument,
            "SQLite path must be a file path");
    }
    if (!std::filesystem::exists(std::filesystem::path(
            std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size())))) {
        return fail(ErrorCode::FileNotFound,
            "SQLite database not found: " + path);
    }
    SqliteDb out;
    const int rc = sqlite3_open_v2(path.c_str(), &out.db,
                                   SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, nullptr);
    if (rc != SQLITE_OK) {
        std::string msg = "cannot open SQLite database: " + path;
        if (out.db) {
            msg += " (" + std::string(sqlite3_errmsg(out.db)) + ")";
            sqlite3_close(out.db);
            out.db = nullptr;
        }
        return fail(ErrorCode::ParseError, std::move(msg));
    }
    return out;
}

// --- SQLite result set -> TabularTable ----------------------------------------

[[nodiscard]] TabularTable sqlite_rows_to_table(
    sqlite3_stmt* stmt,
    const std::optional<std::vector<ColumnMeta>>& column_meta,
    const DbImportOptions& opts,
    std::size_t max_rows,
    JobContext* job) {
    TabularTable table;
    table.format = TabularFormat::Csv;
    const int col_count = sqlite3_column_count(stmt);
    if (col_count <= 0) return table;
    table.headers.resize(static_cast<std::size_t>(col_count));
    std::vector<std::string> declared(static_cast<std::size_t>(col_count));
    for (int c = 0; c < col_count; ++c) {
        const char* nm = sqlite3_column_name(stmt, c);
        table.headers[static_cast<std::size_t>(c)] = nm ? nm : ("col" + std::to_string(c + 1));
        declared[static_cast<std::size_t>(c)] = column_meta
            ? column_meta->at(static_cast<std::size_t>(c)).declared_type
            : std::string();
    }

    std::size_t row_counter = 0;
    while (true) {
        if (job && job->is_cancelled()) break;
        const int rc = sqlite3_step(stmt);
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) break;
        if (max_rows > 0 && table.rows.size() >= max_rows) break;

        std::vector<TabularCell> row(static_cast<std::size_t>(col_count));
        for (int c = 0; c < col_count; ++c) {
            const std::size_t uc = static_cast<std::size_t>(c);
            const int t = sqlite3_column_type(stmt, c);
            switch (t) {
                case SQLITE_NULL:
                    row[uc] = TabularCell::blank();
                    break;
                case SQLITE_INTEGER:
                    row[uc] = TabularCell::from_number(
                        static_cast<double>(sqlite3_column_int64(stmt, c)));
                    break;
                case SQLITE_FLOAT:
                    row[uc] = TabularCell::from_number(sqlite3_column_double(stmt, c));
                    break;
                case SQLITE_BLOB: {
                    const auto* b = static_cast<const unsigned char*>(sqlite3_column_blob(stmt, c));
                    const int n = sqlite3_column_bytes(stmt, c);
                    row[uc] = TabularCell::from_text(hex_blob(b, static_cast<std::size_t>(n)));
                    break;
                }
                case SQLITE_TEXT: {
                    const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, c));
                    const int n = sqlite3_column_bytes(stmt, c);
                    std::string s(txt ? txt : "", static_cast<std::size_t>(n > 0 ? n : 0));
                    if (opts.parse_dates && !s.empty()) {
                        if (auto serial = maybe_serial_date(s)) {
                            row[uc] = TabularCell::from_datetime(*serial);
                            break;
                        }
                    }
                    const std::string& d = declared[uc];
                    if (d.find("bool") != std::string::npos) {
                        const std::string lc = to_lower_ascii(trim_copy(s));
                        if (lc == "true" || lc == "1") { row[uc] = TabularCell::from_number(1.0); break; }
                        if (lc == "false" || lc == "0") { row[uc] = TabularCell::from_number(0.0); break; }
                    }
                    row[uc] = TabularCell::from_text(std::move(s));
                    break;
                }
                default:
                    row[uc] = TabularCell::blank();
                    break;
            }
        }
        table.rows.push_back(std::move(row));
        ++row_counter;
        if (job && (row_counter % 4096) == 0) {
            job->report_progress(0.0, "rows");
        }
    }
    return table;
}

/// Read column declared types (used to detect DATE/TIMESTAMP columns).
[[nodiscard]] std::vector<ColumnMeta> sqlite_column_declared_types(sqlite3* db, std::string_view sql) {
    std::vector<ColumnMeta> out;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, std::string(sql).c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return out;
    }
    const int n = sqlite3_column_count(stmt);
    out.reserve(static_cast<std::size_t>(n));
    for (int c = 0; c < n; ++c) {
        ColumnMeta m;
        const char* nm = sqlite3_column_name(stmt, c);
        const char* dt = sqlite3_column_decltype(stmt, c);
        m.name = nm ? nm : "";
        m.declared_type = dt ? to_lower_ascii(dt) : "";
        out.push_back(std::move(m));
    }
    sqlite3_finalize(stmt);
    return out;
}
#endif  // GS_IO_HAS_SQLITE3

// --- ODBC helpers -------------------------------------------------------------

#if GS_T030_HAVE_ODBC

[[nodiscard]] std::string odbc_diag(SQLSMALLINT handle_type, SQLHANDLE handle) {
    SQLCHAR state[6] = {0};
    SQLCHAR msg[512] = {0};
    SQLINTEGER native = 0;
    SQLSMALLINT len = 0;
    std::string out;
    for (SQLSMALLINT i = 1; i <= 4; ++i) {
        if (SQLGetDiagRecA(handle_type, handle, i, state, &native, msg,
                           static_cast<SQLSMALLINT>(sizeof(msg)), &len) != SQL_SUCCESS) {
            break;
        }
        if (!out.empty()) out += "; ";
        out += reinterpret_cast<const char*>(state);
        out += ": ";
        out += reinterpret_cast<const char*>(msg);
    }
    return out;
}

struct OdbcHandles {
    SQLHENV env{SQL_NULL_HANDLE};
    SQLHDBC dbc{SQL_NULL_HANDLE};
    ~OdbcHandles() {
        if (dbc != SQL_NULL_HANDLE) {
            SQLDisconnect(dbc);
            SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        }
        if (env != SQL_NULL_HANDLE) SQLFreeHandle(SQL_HANDLE_ENV, env);
    }
};

#endif

}  // namespace

KeychainStore& os_keychain() {
#if defined(_WIN32)
    static WindowsCredentialKeychain instance;
    return instance;
#else
    static MemoryKeychain instance;
    return instance;
#endif
}

KeychainStore* g_active_keychain = nullptr;

// --- keychain selection -------------------------------------------------------

KeychainStore* active_keychain() noexcept {
    return g_active_keychain ? g_active_keychain : &os_keychain();
}

void set_active_keychain(KeychainStore* store) noexcept {
    g_active_keychain = store;
}

// --- backend names ------------------------------------------------------------

std::string_view db_backend_name(DbBackend backend) noexcept {
    switch (backend) {
        case DbBackend::Sqlite: return "sqlite";
        case DbBackend::Postgres: return "postgres";
        case DbBackend::Odbc: return "odbc";
    }
    return "sqlite";
}

std::optional<DbBackend> db_backend_from_name(std::string_view name) noexcept {
    const std::string lower = to_lower_ascii(name);
    if (lower == "sqlite" || lower == "sqlite3" || lower == "sqliteodbc") return DbBackend::Sqlite;
    if (lower == "postgres" || lower == "postgresql" || lower == "pg") return DbBackend::Postgres;
    if (lower == "odbc") return DbBackend::Odbc;
    return std::nullopt;
}

// --- spec JSON -----------------------------------------------------------------

namespace {

constexpr const char* kUdlMessage =
    "plaintext .udl connection files are not supported; store the password in the OS keychain "
    "and reference it by keychain_service/keychain_account";

[[nodiscard]] bool looks_like_udl(std::string_view path) {
    const std::string lower = to_lower_ascii(trim_copy(path));
    return lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".udl") == 0;
}
}  // namespace

Result<std::string> db_spec_to_json(const DbConnectionSpec& spec) {
#if !GS_IO_HAS_JSON
    (void)spec;
    return fail(ErrorCode::UnsupportedFormat,
                "nlohmann::json support was not compiled in");
#else
    if (!spec.extra_options.empty() && contains_password_keyword(spec.extra_options)) {
        return fail(ErrorCode::InvalidArgument,
            "refusing to serialise a spec whose extra_options contains a plaintext password");
    }
    if (looks_like_udl(spec.sqlite_path) || looks_like_udl(spec.driver) ||
        looks_like_udl(spec.extra_options)) {
        return fail(ErrorCode::InvalidArgument, kUdlMessage);
    }
    nlohmann::json j;
    j["backend"] = std::string(db_backend_name(spec.backend));
    j["sqlite_path"] = spec.sqlite_path;
    j["host"] = spec.host;
    j["port"] = spec.port;
    j["database"] = spec.database;
    j["user"] = spec.user;
    j["driver"] = spec.driver;
    j["extra_options"] = spec.extra_options;
    j["keychain_service"] = spec.keychain_service;
    j["keychain_account"] = spec.keychain_account;
    j["use_keychain"] = spec.use_keychain;
    return j.dump(2);
#endif
}

Result<DbConnectionSpec> db_spec_from_json(std::string_view json) {
#if !GS_IO_HAS_JSON
    (void)json;
    return fail(ErrorCode::UnsupportedFormat,
                "nlohmann::json support was not compiled in");
#else
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(json);
    } catch (const std::exception& e) {
        return fail(ErrorCode::ParseError,
            "connection spec is not valid JSON", e.what());
    }
    if (!j.is_object()) {
        return fail(ErrorCode::ParseError,
            "connection spec JSON must be an object");
    }
    // Hard reject any plaintext secret keys.
    for (const char* key : {"password", "pwd", "secret", "passwd", "pwd_hash"}) {
        if (j.contains(key)) {
            return fail(ErrorCode::InvalidArgument,
                std::string("connection spec must not contain a plaintext '") + key +
                "' field; use keychain_service/keychain_account instead");
        }
    }

    DbConnectionSpec spec;
    const std::string backend = j.value("backend", std::string("sqlite"));
    const auto parsed_backend = db_backend_from_name(backend);
    if (!parsed_backend) {
        return fail(ErrorCode::UnsupportedFormat,
            "unknown database backend: " + backend);
    }
    spec.backend = *parsed_backend;
    spec.sqlite_path = j.value("sqlite_path", std::string());
    spec.host = j.value("host", std::string());
    const int port = j.value("port", 0);
    if (port < 0 || port > 65535) {
        return fail(ErrorCode::InvalidArgument,
            "port out of range in connection spec");
    }
    spec.port = static_cast<uint16_t>(port);
    spec.database = j.value("database", std::string());
    spec.user = j.value("user", std::string());
    spec.driver = j.value("driver", std::string());
    spec.extra_options = j.value("extra_options", std::string());
    spec.keychain_service = j.value("keychain_service", std::string());
    spec.keychain_account = j.value("keychain_account", std::string());
    spec.use_keychain = j.value("use_keychain", true);

    if (j.contains("connection_string")) {
        const std::string cs = j.value("connection_string", std::string());
        if (!cs.empty()) {
            if (contains_password_keyword(cs)) {
                return fail(ErrorCode::InvalidArgument,
                    "connection_string contains a plaintext password; use the OS keychain");
            }
            if (looks_like_udl(cs)) {
                return fail(ErrorCode::InvalidArgument, kUdlMessage);
            }
            // A connection string without a password is accepted only for ODBC.
            if (spec.backend == DbBackend::Odbc && spec.extra_options.empty()) {
                spec.extra_options = cs;
            }
        }
    }

    if (looks_like_udl(spec.sqlite_path)) {
        return fail(ErrorCode::InvalidArgument, kUdlMessage);
    }
    if (!spec.extra_options.empty() && contains_password_keyword(spec.extra_options)) {
        return fail(ErrorCode::InvalidArgument,
            "extra_options contains a plaintext password; use the OS keychain");
    }
    if (spec.backend == DbBackend::Sqlite && spec.sqlite_path.empty()) {
        return fail(ErrorCode::InvalidArgument,
            "SQLite connection spec requires sqlite_path");
    }
    return spec;
#endif
}

Result<void> db_spec_save(const std::filesystem::path& path, const DbConnectionSpec& spec) {
    auto json = db_spec_to_json(spec);
    if (!json) return fail(json.error());
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    const std::string p = to_utf8(path);
    std::FILE* f = std::fopen(p.c_str(), "wb");
    if (!f) {
        return fail(ErrorCode::FileNotFound,
            "cannot write connection spec file: " + p);
    }
    const std::size_t written = std::fwrite(json->data(), 1, json->size(), f);
    std::fclose(f);
    if (written != json->size()) {
        return fail(ErrorCode::ParseError,
            "short write of connection spec file: " + p);
    }
    return gs::core::ok_result();
}

Result<DbConnectionSpec> db_spec_load(const std::filesystem::path& path) {
    const std::string p = to_utf8(path);
    if (!std::filesystem::exists(path)) {
        return fail(ErrorCode::FileNotFound,
            "connection spec file not found: " + p);
    }
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) {
        return fail(ErrorCode::FileNotFound,
            "cannot open connection spec file: " + p);
    }
    std::string content;
    char buf[4096];
    while (true) {
        const std::size_t n = std::fread(buf, 1, sizeof(buf), f);
        content.append(buf, n);
        if (n < sizeof(buf)) break;
    }
    std::fclose(f);
    return db_spec_from_json(content);
}

Result<ResolvedDbTarget> db_resolve_target(const DbConnectionSpec& spec,
                                           const KeychainStore& keychain) {
    ResolvedDbTarget out;
    if (spec.has_keychain_ref()) {
        auto pw = keychain.load(spec.keychain_service, spec.keychain_account);
        if (!pw) return fail(pw.error());
        out.password = *pw;
    }
    switch (spec.backend) {
        case DbBackend::Sqlite:
            if (spec.sqlite_path.empty()) {
                return fail(ErrorCode::InvalidArgument,
                    "SQLite connection spec requires sqlite_path");
            }
            out.connection_string = spec.sqlite_path;
            break;
        case DbBackend::Postgres: {
            if (!spec.extra_options.empty() && contains_password_keyword(spec.extra_options)) {
                return fail(ErrorCode::InvalidArgument,
                    "extra_options must not contain a password");
            }
            std::string cs;
            auto add = [&](std::string_view k, const std::string& v) {
                if (v.empty()) return;
                if (!cs.empty()) cs.push_back(' ');
                cs += k;
                cs += '=';
                cs.push_back('\'');
                for (char c : v) {
                    if (c == '\'' || c == '\\') cs.push_back('\\');
                    cs.push_back(c);
                }
                cs.push_back('\'');
            };
            add("host", spec.host);
            if (spec.port != 0) add("port", std::to_string(spec.port));
            add("dbname", spec.database);
            add("user", spec.user);
            if (!spec.extra_options.empty()) cs += " " + spec.extra_options;
            out.connection_string = cs;
            break;
        }
        case DbBackend::Odbc: {
            std::string cs;
            if (!spec.driver.empty()) cs += "DRIVER={" + spec.driver + "};";
            if (!spec.host.empty()) cs += "SERVER=" + spec.host + ";";
            if (spec.port != 0) cs += "PORT=" + std::to_string(spec.port) + ";";
            if (!spec.database.empty()) cs += "DATABASE=" + spec.database + ";";
            if (!spec.user.empty()) cs += "UID=" + spec.user + ";";
            if (!spec.extra_options.empty()) cs += spec.extra_options + ";";
            out.connection_string = cs;
            break;
        }
    }
    return out;
}

Result<DbConnectionSpec> db_spec_with_keychain_password(DbConnectionSpec spec,
                                                        std::string_view service,
                                                        std::string_view account,
                                                        std::string_view password,
                                                        KeychainStore& keychain) {
    if (service.empty() || account.empty()) {
        return fail(ErrorCode::InvalidArgument,
            "keychain service and account must not be empty");
    }
    auto stored = keychain.store(std::string(service), std::string(account), password);
    if (!stored) return fail(stored.error());
    spec.keychain_service = std::string(service);
    spec.keychain_account = std::string(account);
    spec.use_keychain = true;
    return spec;
}

// --- import -------------------------------------------------------------------

Result<TabularTable> db_import_table(const DbConnectionSpec& spec,
                                     std::string_view sql,
                                     const DbImportOptions& opts,
                                     JobContext* job) {
    if (job && job->is_cancelled()) {
        return fail(ErrorCode::Cancelled, "operation cancelled");
    }
    const std::string sql_text = trim_copy(sql);
    if (sql_text.empty()) {
        return fail(ErrorCode::InvalidArgument,
            "db_import_table: SQL query must not be empty");
    }
    if (looks_like_udl(spec.sqlite_path) || looks_like_udl(spec.driver)) {
        return fail(ErrorCode::InvalidArgument, kUdlMessage);
    }
    if (!spec.extra_options.empty() && contains_password_keyword(spec.extra_options)) {
        return fail(ErrorCode::InvalidArgument,
            "extra_options must not contain a plaintext password; use the OS keychain");
    }

    auto target = db_resolve_target(spec, *active_keychain());
    if (!target) return fail(target.error());

    // SQLite path (also reachable through a DbBackend::Odbc spec with the SQLite3 driver).
    if (spec.backend == DbBackend::Sqlite) {
#if !GS_IO_HAS_SQLITE3
        return fail(ErrorCode::UnsupportedFormat,
                    "SQLite3 support was not compiled in");
#else
        auto opened = open_sqlite_ro(target->connection_string);
        if (!opened) return fail(opened.error());
        auto meta = sqlite_column_declared_types(opened->db, sql_text);
        sqlite3_stmt* stmt = nullptr;
        const int rc = sqlite3_prepare_v2(opened->db, sql_text.c_str(), -1, &stmt, nullptr);
        if (rc != SQLITE_OK) {
            std::string msg = "SQLite prepare failed: ";
            msg += sqlite3_errmsg(opened->db);
            if (stmt) sqlite3_finalize(stmt);
            return fail(ErrorCode::ParseError, std::move(msg));
        }
        struct StmtGuard {
            sqlite3_stmt* s;
            ~StmtGuard() { if (s) sqlite3_finalize(s); }
        } guard{stmt};

        TabularTable table = sqlite_rows_to_table(
            stmt, meta.empty() ? std::nullopt : std::optional<std::vector<ColumnMeta>>(meta),
            opts, opts.max_rows, job);
        if (opts.first_row_headers && !table.rows.empty()) {
            table.headers.clear();
            for (const auto& c : table.rows.front()) {
                if (c.is_text()) table.headers.push_back(c.text);
                else if (c.is_number() || c.is_datetime()) table.headers.push_back(std::to_string(c.number));
                else table.headers.push_back(std::string());
            }
            table.rows.erase(table.rows.begin());
        }
        if (job) job->report_progress(1.0, "done");
        return table;
#endif
    }

    if (spec.backend == DbBackend::Postgres) {
#if GS_T030_HAVE_LIBPQ
        std::string conninfo = target->connection_string;
        if (!target->password.empty()) {
            // libpq accepts a password keyword; this never leaves process memory
            // and is never serialised.
            if (!conninfo.empty()) conninfo.push_back(' ');
            conninfo += "password='";
            for (char c : target->password) {
                if (c == '\'' || c == '\\') conninfo.push_back('\\');
                conninfo.push_back(c);
            }
            conninfo += "'";
        }
        PGconn* conn = PQconnectdb(conninfo.c_str());
        if (!conn || PQstatus(conn) != CONNECTION_OK) {
            std::string msg = "PostgreSQL connection failed";
            if (conn) {
                const char* em = PQerrorMessage(conn);
                msg += ": ";
                msg += em ? em : "unknown error";
                PQfinish(conn);
            }
            return fail(ErrorCode::NetworkError, std::move(msg));
        }
        struct PgGuard {
            PGconn* c;
            ~PgGuard() { if (c) PQfinish(c); }
        } guard{conn};

        PGresult* res = PQexec(conn, sql_text.c_str());
        if (!res || (PQresultStatus(res) != PGRES_TUPLES_OK &&
                     PQresultStatus(res) != PGRES_COMMAND_OK)) {
            std::string msg = "PostgreSQL query failed: ";
            msg += PQerrorMessage(conn) ? PQerrorMessage(conn) : "unknown error";
            if (res) PQclear(res);
            return fail(ErrorCode::ParseError, std::move(msg));
        }
        struct ResGuard {
            PGresult* r;
            ~ResGuard() { if (r) PQclear(r); }
        } rguard{res};

        TabularTable table;
        table.format = TabularFormat::Csv;
        const int ncols = PQnfields(res);
        const int nrows = PQntuples(res);
        table.headers.resize(static_cast<std::size_t>(ncols));
        for (int c = 0; c < ncols; ++c) {
            table.headers[static_cast<std::size_t>(c)] = PQfname(res, c) ? PQfname(res, c) : "";
        }
        const std::size_t limit = opts.max_rows > 0
            ? std::min<std::size_t>(opts.max_rows, static_cast<std::size_t>(nrows))
            : static_cast<std::size_t>(nrows);
        for (std::size_t r = 0; r < limit; ++r) {
            if (job && job->is_cancelled()) {
                return fail(ErrorCode::Cancelled, "operation cancelled");
            }
            std::vector<TabularCell> row(static_cast<std::size_t>(ncols));
            for (int c = 0; c < ncols; ++c) {
                if (PQgetisnull(res, static_cast<int>(r), c)) {
                    row[static_cast<std::size_t>(c)] = TabularCell::blank();
                    continue;
                }
                const char* val = PQgetvalue(res, static_cast<int>(r), c);
                const int len = PQgetlength(res, static_cast<int>(r), c);
                const std::string text(val ? val : "", static_cast<std::size_t>(len > 0 ? len : 0));
                const Oid oid = PQftype(res, c);
                if (oid == 16) {  // bool
                    row[static_cast<std::size_t>(c)] = TabularCell::from_number(
                        (text == "t" || text == "true" || text == "1") ? 1.0 : 0.0);
                } else if (oid == 20 || oid == 21 || oid == 23 || oid == 700 || oid == 701 || oid == 1700) {
                    // Locale-independent parse of PostgreSQL's text output
                    // (always '.' decimal). Same acceptance as strtod: the
                    // whole string must be consumed.
                    std::size_t used = 0;
                    const double d = gs::core::c_strtod(text, &used);
                    if (used == text.size()) {
                        row[static_cast<std::size_t>(c)] = TabularCell::from_number(d);
                    } else {
                        row[static_cast<std::size_t>(c)] = TabularCell::from_text(text);
                    }
                } else if (oid == 17) {  // bytea -> "0x" + uppercase hex
                    std::size_t unesc_len = 0;
                    unsigned char* unesc = PQunescapeBytea(
                        reinterpret_cast<const unsigned char*>(text.c_str()), &unesc_len);
                    if (unesc) {
                        row[static_cast<std::size_t>(c)] =
                            TabularCell::from_text(hex_blob(unesc, unesc_len));
                        PQfreemem(unesc);
                    } else {
                        row[static_cast<std::size_t>(c)] = TabularCell::from_text(
                            hex_blob(reinterpret_cast<const unsigned char*>(text.data()), text.size()));
                    }
                } else if ((oid == 1082 || oid == 1114 || oid == 1184) && opts.parse_dates) {
                    if (auto s = maybe_serial_date(text)) {
                        row[static_cast<std::size_t>(c)] = TabularCell::from_datetime(*s);
                    } else {
                        row[static_cast<std::size_t>(c)] = TabularCell::from_text(text);
                    }
                } else {
                    row[static_cast<std::size_t>(c)] = TabularCell::from_text(text);
                }
            }
            table.rows.push_back(std::move(row));
        }
        if (opts.first_row_headers && !table.rows.empty()) {
            table.headers.clear();
            for (const auto& c : table.rows.front()) {
                if (c.is_text()) table.headers.push_back(c.text);
                else if (c.is_number() || c.is_datetime()) table.headers.push_back(std::to_string(c.number));
                else table.headers.push_back(std::string());
            }
            table.rows.erase(table.rows.begin());
        }
        if (job) job->report_progress(1.0, "done");
        return table;
#else
        return fail(ErrorCode::UnsupportedFormat,
            "PostgreSQL support was not compiled in (libpq-fe.h unavailable)");
#endif
    }

    // ODBC.
#if GS_T030_HAVE_ODBC
    {
        OdbcHandles h;
        if (SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &h.env) != SQL_SUCCESS) {
            return fail(ErrorCode::ParseError,
                "ODBC: cannot allocate environment handle");
        }
        SQLSetEnvAttr(h.env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
        if (SQLAllocHandle(SQL_HANDLE_DBC, h.env, &h.dbc) != SQL_SUCCESS) {
            return fail(ErrorCode::ParseError,
                "ODBC: cannot allocate connection handle");
        }
        // Append the password (if any) only in memory for the connect call.
        std::string conn_str = target->connection_string;
        if (!target->password.empty()) conn_str += "PWD=" + target->password + ";";
        SQLCHAR out_str[1024] = {0};
        SQLSMALLINT out_len = 0;
        const SQLRETURN cr = SQLDriverConnectA(
            h.dbc, nullptr,
            reinterpret_cast<SQLCHAR*>(conn_str.data()),
            static_cast<SQLSMALLINT>(conn_str.size()),
            out_str, static_cast<SQLSMALLINT>(sizeof(out_str)), &out_len,
            SQL_DRIVER_NOPROMPT);
        if (cr != SQL_SUCCESS && cr != SQL_SUCCESS_WITH_INFO) {
            return fail(ErrorCode::NetworkError,
                "ODBC connection failed", odbc_diag(SQL_HANDLE_DBC, h.dbc));
        }
        SQLHSTMT stmt = SQL_NULL_HANDLE;
        if (SQLAllocHandle(SQL_HANDLE_STMT, h.dbc, &stmt) != SQL_SUCCESS) {
            return fail(ErrorCode::ParseError,
                "ODBC: cannot allocate statement handle");
        }
        struct StmtGuard {
            SQLHSTMT s;
            ~StmtGuard() { if (s != SQL_NULL_HANDLE) SQLFreeHandle(SQL_HANDLE_STMT, s); }
        } sguard{stmt};

        if (SQLExecDirectA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql_text.c_str())),
                           static_cast<SQLINTEGER>(sql_text.size())) != SQL_SUCCESS) {
            return fail(ErrorCode::ParseError,
                "ODBC query failed", odbc_diag(SQL_HANDLE_STMT, stmt));
        }

        SQLSMALLINT ncols = 0;
        SQLNumResultCols(stmt, &ncols);

        TabularTable table;
        table.format = TabularFormat::Csv;
        std::vector<ColumnMeta> meta(static_cast<std::size_t>(ncols));
        table.headers.resize(static_cast<std::size_t>(ncols));
        for (SQLSMALLINT c = 0; c < ncols; ++c) {
            SQLCHAR name[256] = {0};
            SQLSMALLINT name_len = 0;
            SQLSMALLINT dtype = SQL_UNKNOWN_TYPE;
            // The ODBC 3.x ABI writes a SQLULEN (8 bytes on Win64) through the
            // column-size pointer, but MinGW's sqlucode.h declares
            // SQLDescribeColA with SQLUINTEGER* (4 bytes). Pass an SQLULEN so
            // the driver manager cannot overwrite the neighbouring stack slot.
            SQLULEN col_size = 0;
            SQLSMALLINT digits = 0;
            SQLSMALLINT nullable = 0;
            // GW-ADAPT: the Windows SDK (MSVC) declares the parameter as
            // SQLULEN* already and rejects the MinGW-only SQLUINTEGER* cast.
#if defined(_MSC_VER)
            SQLULEN* const col_size_arg = &col_size;
#else
            SQLUINTEGER* const col_size_arg = reinterpret_cast<SQLUINTEGER*>(&col_size);
#endif
            SQLDescribeColA(stmt, static_cast<SQLUSMALLINT>(c + 1), name,
                            static_cast<SQLSMALLINT>(sizeof(name)), &name_len,
                            &dtype, col_size_arg, &digits,
                            &nullable);
            const std::string cname(reinterpret_cast<const char*>(name),
                                    static_cast<std::size_t>(name_len > 0 ? name_len : 0));
            table.headers[static_cast<std::size_t>(c)] = cname;
            meta[static_cast<std::size_t>(c)].name = cname;
            meta[static_cast<std::size_t>(c)].declared_type =
                to_lower_ascii(std::string(db_backend_name(spec.backend)));
            // Remember the ODBC SQL type in declared_type for cell classification.
            if (dtype == SQL_TYPE_DATE || dtype == SQL_TYPE_TIME || dtype == SQL_TYPE_TIMESTAMP ||
                dtype == SQL_DATE || dtype == SQL_TIME || dtype == SQL_TIMESTAMP) {
                meta[static_cast<std::size_t>(c)].declared_type = "timestamp";
            } else if (dtype == SQL_BIT) {
                meta[static_cast<std::size_t>(c)].declared_type = "boolean";
            } else if (dtype == SQL_TINYINT || dtype == SQL_SMALLINT || dtype == SQL_INTEGER ||
                       dtype == SQL_BIGINT || dtype == SQL_FLOAT || dtype == SQL_REAL ||
                       dtype == SQL_DOUBLE || dtype == SQL_DECIMAL || dtype == SQL_NUMERIC) {
                meta[static_cast<std::size_t>(c)].declared_type = "numeric";
            } else {
                meta[static_cast<std::size_t>(c)].declared_type = "text";
            }
        }

        std::size_t rows_read = 0;
        while (true) {
            if (job && job->is_cancelled()) break;
            const SQLRETURN rr = SQLFetch(stmt);
            if (rr == SQL_NO_DATA) break;
            if (rr != SQL_SUCCESS && rr != SQL_SUCCESS_WITH_INFO) break;
            if (opts.max_rows > 0 && rows_read >= opts.max_rows) break;

            std::vector<TabularCell> row(static_cast<std::size_t>(ncols));
            for (SQLSMALLINT c = 0; c < ncols; ++c) {
                const std::size_t uc = static_cast<std::size_t>(c);
                const SQLUSMALLINT col_num = static_cast<SQLUSMALLINT>(c + 1);
                const std::string& kind = meta[uc].declared_type;
                if (kind == "numeric" || kind == "boolean") {
                    double d = 0.0;
                    SQLLEN len = 0;
                    const SQLRETURN gr = SQLGetData(stmt, col_num, SQL_C_DOUBLE, &d,
                                                    sizeof(d), &len);
                    if (len == SQL_NULL_DATA) {
                        row[uc] = TabularCell::blank();
                        continue;
                    }
                    if (gr == SQL_SUCCESS || gr == SQL_SUCCESS_WITH_INFO) {
                        row[uc] = TabularCell::from_number(d);
                        continue;
                    }
                }
                std::string buf;
                char chunk[4096];
                SQLLEN len = 0;
                SQLRETURN gr = SQLGetData(stmt, col_num, SQL_C_CHAR,
                                          chunk, static_cast<SQLLEN>(sizeof(chunk)), &len);
                if (len == SQL_NULL_DATA) {
                    row[uc] = TabularCell::blank();
                    continue;
                }
                while (gr == SQL_SUCCESS || gr == SQL_SUCCESS_WITH_INFO) {
                    const std::size_t max_chunk = sizeof(chunk) - 1;
                    const std::size_t got = (len == SQL_NO_TOTAL ||
                                             static_cast<std::size_t>(len) > max_chunk)
                        ? max_chunk
                        : (len > 0 ? static_cast<std::size_t>(len) : 0);
                    buf.append(chunk, got);
                    if (gr == SQL_SUCCESS) break;
                    len = 0;
                    gr = SQLGetData(stmt, col_num, SQL_C_CHAR,
                                    chunk, static_cast<SQLLEN>(sizeof(chunk)), &len);
                    if (gr == SQL_NO_DATA || len == SQL_NULL_DATA) break;
                }
                if (kind == "timestamp" && opts.parse_dates) {
                    if (auto s = maybe_serial_date(buf)) {
                        row[uc] = TabularCell::from_datetime(*s);
                        continue;
                    }
                }
                row[uc] = TabularCell::from_text(std::move(buf));
            }
            table.rows.push_back(std::move(row));
            ++rows_read;
        }
        if (opts.first_row_headers && !table.rows.empty()) {
            table.headers.clear();
            for (const auto& c : table.rows.front()) {
                if (c.is_text()) table.headers.push_back(c.text);
                else if (c.is_number() || c.is_datetime()) table.headers.push_back(std::to_string(c.number));
                else table.headers.push_back(std::string());
            }
            table.rows.erase(table.rows.begin());
        }
        if (job) job->report_progress(1.0, "done");
        return table;
    }
#else
    return fail(ErrorCode::UnsupportedFormat,
        "ODBC support was not compiled in (sql.h/sqlext.h unavailable)");
#endif
}

Result<TabularTable> db_import_sqlite(const std::filesystem::path& db_path,
                                      std::string_view sql,
                                      const DbImportOptions& opts,
                                      JobContext* job) {
    DbConnectionSpec spec;
    spec.backend = DbBackend::Sqlite;
    spec.sqlite_path = to_utf8(db_path);
    return db_import_table(spec, sql, opts, job);
}

// --- snapshot -----------------------------------------------------------------

Result<std::size_t> db_snapshot_write_sqlite(const DbConnectionSpec& spec,
                                             std::span<const DbSnapshotItem> items,
                                             const std::filesystem::path& out_path,
                                             JobContext* job) {
#if !GS_IO_HAS_SQLITE3
    (void)spec; (void)items; (void)out_path; (void)job;
    return fail(ErrorCode::UnsupportedFormat,
                "SQLite3 support was not compiled in for snapshot export");
#else
    if (items.empty()) {
        return fail(ErrorCode::InvalidArgument,
            "db_snapshot_write_sqlite: no tables requested");
    }
    if (job && job->is_cancelled()) {
        return fail(ErrorCode::Cancelled, "operation cancelled");
    }

    std::error_code ec;
    if (out_path.has_parent_path()) std::filesystem::create_directories(out_path.parent_path(), ec);

    static std::atomic<uint64_t> g_snap_seq{0};
    std::filesystem::path tmp_path = out_path;
    tmp_path += ".tmp-snap-" + std::to_string(g_snap_seq.fetch_add(1, std::memory_order_relaxed));
    std::filesystem::remove(tmp_path, ec);
    const std::string tmp_u8 = to_utf8(tmp_path);

    sqlite3* db = nullptr;
    const int rc = sqlite3_open_v2(tmp_u8.c_str(), &db,
                                   SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK) {
        std::string msg = "cannot create SQLite snapshot: " + tmp_u8;
        if (db) { msg += " (" + std::string(sqlite3_errmsg(db)) + ")"; sqlite3_close(db); }
        std::filesystem::remove(tmp_path, ec);
        return fail(ErrorCode::ParseError, std::move(msg));
    }
    struct TempDbGuard {
        sqlite3* db{nullptr};
        std::filesystem::path tmp;
        bool committed{false};
        void close_db() {
            if (db) {
                sqlite3_close(db);
                db = nullptr;
            }
        }
        ~TempDbGuard() {
            close_db();
            if (!committed && !tmp.empty()) {
                std::error_code rmec;
                std::filesystem::remove(tmp, rmec);
            }
        }
    } guard{db, tmp_path, false};

    auto quote_ident = [](std::string_view ident) {
        std::string out = "\"";
        for (char c : ident) {
            if (c == '"') out += "\"\"";
            else out.push_back(c);
        }
        out.push_back('"');
        return out;
    };

    std::size_t written = 0;
    for (std::size_t idx = 0; idx < items.size(); ++idx) {
        const auto& item = items[idx];
        if (item.table_name.empty()) {
            return fail(ErrorCode::InvalidArgument,
                "snapshot item has an empty table_name");
        }
        if (job && job->is_cancelled()) {
            return fail(ErrorCode::Cancelled, "operation cancelled");
        }
        DbImportOptions iopts;
        iopts.parse_dates = false;
        auto imported = db_import_table(spec, item.sql, iopts, job);
        if (!imported) return fail(imported.error());

        // Drop any pre-existing table with that name, then create it.
        const std::string qname = quote_ident(item.table_name);
        {
            const std::string drop = "DROP TABLE IF EXISTS " + qname;
            char* errmsg = nullptr;
            if (sqlite3_exec(db, drop.c_str(), nullptr, nullptr, &errmsg) != SQLITE_OK) {
                std::string msg = "snapshot drop table failed: ";
                msg += errmsg ? errmsg : "unknown";
                if (errmsg) sqlite3_free(errmsg);
                return fail(ErrorCode::ParseError, std::move(msg));
            }
        }
        const std::size_t ncols = imported->headers.size();
        if (ncols == 0) {
            char* errmsg = nullptr;
            const std::string create = "CREATE TABLE " + qname + " (\"__empty\" TEXT)";
            if (sqlite3_exec(db, create.c_str(), nullptr, nullptr, &errmsg) != SQLITE_OK) {
                std::string msg = "snapshot create table failed: ";
                msg += errmsg ? errmsg : "unknown";
                if (errmsg) sqlite3_free(errmsg);
                return fail(ErrorCode::ParseError, std::move(msg));
            }
            ++written;
            continue;
        }
        std::string create = "CREATE TABLE " + qname + " (";
        for (std::size_t c = 0; c < ncols; ++c) {
            if (c) create += ", ";
            create += quote_ident(imported->headers[c]);
        }
        create += ")";
        {
            char* errmsg = nullptr;
            if (sqlite3_exec(db, create.c_str(), nullptr, nullptr, &errmsg) != SQLITE_OK) {
                std::string msg = "snapshot create table failed: ";
                msg += errmsg ? errmsg : "unknown";
                if (errmsg) sqlite3_free(errmsg);
                return fail(ErrorCode::ParseError, std::move(msg));
            }
        }
        std::string insert = "INSERT INTO " + qname + " VALUES (";
        for (std::size_t c = 0; c < ncols; ++c) {
            if (c) insert += ", ";
            insert += "?";
        }
        insert += ")";
        sqlite3_stmt* ins = nullptr;
        if (sqlite3_prepare_v2(db, insert.c_str(), -1, &ins, nullptr) != SQLITE_OK) {
            std::string msg = "snapshot prepare insert failed: ";
            msg += sqlite3_errmsg(db);
            if (ins) sqlite3_finalize(ins);
            return fail(ErrorCode::ParseError, std::move(msg));
        }
        {
            char* begin_err = nullptr;
            if (sqlite3_exec(db, "BEGIN", nullptr, nullptr, &begin_err) != SQLITE_OK) {
                std::string msg = "snapshot begin transaction failed: ";
                msg += begin_err ? begin_err : sqlite3_errmsg(db);
                if (begin_err) sqlite3_free(begin_err);
                sqlite3_finalize(ins);
                return fail(ErrorCode::ParseError, std::move(msg));
            }
        }
        bool insert_failed = false;
        std::string insert_err;
        for (const auto& row : imported->rows) {
            sqlite3_reset(ins);
            sqlite3_clear_bindings(ins);
            for (std::size_t c = 0; c < ncols; ++c) {
                const TabularCell cell = c < row.size() ? row[c] : TabularCell::blank();
                switch (cell.type) {
                    case TabularCellType::Blank:
                        sqlite3_bind_null(ins, static_cast<int>(c + 1));
                        break;
                    case TabularCellType::Number:
                    case TabularCellType::DateTime:
                        sqlite3_bind_double(ins, static_cast<int>(c + 1), cell.number);
                        break;
                    case TabularCellType::Text:
                        sqlite3_bind_text(ins, static_cast<int>(c + 1), cell.text.c_str(),
                                          static_cast<int>(cell.text.size()), SQLITE_TRANSIENT);
                        break;
                }
            }
            if (sqlite3_step(ins) != SQLITE_DONE) {
                insert_failed = true;
                insert_err = sqlite3_errmsg(db);
                break;
            }
        }
        sqlite3_finalize(ins);
        if (insert_failed) {
            sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
            return fail(ErrorCode::ParseError,
                "snapshot insert failed: " + insert_err);
        }
        {
            char* commit_err = nullptr;
            if (sqlite3_exec(db, "COMMIT", nullptr, nullptr, &commit_err) != SQLITE_OK) {
                std::string msg = "snapshot commit failed: ";
                msg += commit_err ? commit_err : sqlite3_errmsg(db);
                if (commit_err) sqlite3_free(commit_err);
                sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
                return fail(ErrorCode::ParseError, std::move(msg));
            }
        }
        ++written;
        if (job) job->report_progress(0.1 + 0.9 * double(idx + 1) / double(items.size()), "snapshot");
    }

    // Close DB before atomic rename so Windows does not reject replacing/moving an open file.
    if (sqlite3_close(guard.db) != SQLITE_OK) {
        guard.db = nullptr;
        return fail(ErrorCode::ParseError, "failed closing SQLite snapshot database");
    }
    guard.db = nullptr;

    // Retries transient sharing violations (virus scanner / indexer holding
    // the destination for a moment) before giving up.
    {
        std::error_code ren_ec;
        bool locked = false;
        if (!detail::atomic_replace_file(tmp_path, out_path, ren_ec,
                                         detail::ReplaceMode::Rename, &locked)) {
            return fail(ErrorCode::ParseError,
                        "failed to atomically replace SQLite snapshot: " + to_utf8(out_path),
                        ren_ec.message() +
                            (locked ? " - the file is open in another program" : ""));
        }
    }
    guard.committed = true;

    if (job) job->report_progress(1.0, "done");
    return written;
#endif
}

Result<TabularTable> db_snapshot_read_sqlite(const std::filesystem::path& snapshot_path,
                                             std::string_view table_name,
                                             const DbImportOptions& opts,
                                             JobContext* job) {
#if !GS_IO_HAS_SQLITE3
    (void)snapshot_path; (void)table_name; (void)opts; (void)job;
    return fail(ErrorCode::UnsupportedFormat,
                "SQLite3 support was not compiled in");
#else
    if (table_name.empty()) {
        return fail(ErrorCode::InvalidArgument,
            "db_snapshot_read_sqlite: table_name must not be empty");
    }
    // Validate the table exists before quoting it into SQL.
    auto tables = db_sqlite_list_tables(snapshot_path);
    if (!tables) return fail(tables.error());
    if (std::find(tables->begin(), tables->end(), table_name) == tables->end()) {
        return fail(ErrorCode::FileNotFound,
            "snapshot table not found: " + std::string(table_name));
    }
    std::string quoted = "\"";
    for (char c : table_name) {
        if (c == '"') quoted += "\"\"";
        else quoted.push_back(c);
    }
    quoted.push_back('"');
    const std::string sql = "SELECT * FROM " + quoted;
    return db_import_sqlite(snapshot_path, sql, opts, job);
#endif
}

Result<std::vector<std::string>> db_sqlite_list_tables(const std::filesystem::path& db_path) {
#if !GS_IO_HAS_SQLITE3
    (void)db_path;
    return fail(ErrorCode::UnsupportedFormat,
                "SQLite3 support was not compiled in");
#else
    auto opened = open_sqlite_ro(to_utf8(db_path));
    if (!opened) return fail(opened.error());
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' "
        "ORDER BY name";
    if (sqlite3_prepare_v2(opened->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        std::string msg = "cannot list SQLite tables: ";
        msg += sqlite3_errmsg(opened->db);
        if (stmt) sqlite3_finalize(stmt);
        return fail(ErrorCode::ParseError, std::move(msg));
    }
    struct StmtGuard {
        sqlite3_stmt* s;
        ~StmtGuard() { if (s) sqlite3_finalize(s); }
    } guard{stmt};

    std::vector<std::string> out;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const auto* nm = sqlite3_column_text(stmt, 0);
        if (nm) out.emplace_back(reinterpret_cast<const char*>(nm));
    }
    return out;
#endif
}

}  // namespace gs::io