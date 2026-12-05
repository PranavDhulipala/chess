#include "storage/sqlite.hpp"

#include <sqlite3.h>

#include <format>

namespace chess::storage {

namespace {

ErrorCode classify(int rc) {
    switch (rc & 0xff) {  // the low byte is the primary result code
    case SQLITE_CONSTRAINT: return ErrorCode::Constraint;
    case SQLITE_BUSY:
    case SQLITE_LOCKED: return ErrorCode::Busy;
    case SQLITE_CANTOPEN:
    case SQLITE_IOERR:
    case SQLITE_FULL:
    case SQLITE_READONLY:
    case SQLITE_PERM: return ErrorCode::Io;
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB:
    case SQLITE_SCHEMA: return ErrorCode::Schema;
    case SQLITE_RANGE:
    case SQLITE_MISMATCH:
    case SQLITE_TOOBIG: return ErrorCode::InvalidArgument;
    default: return ErrorCode::Internal;
    }
}

std::unexpected<DbError> error_from(sqlite3* db, int rc, std::string_view context) {
    const char* detail = db ? sqlite3_errmsg(db) : sqlite3_errstr(rc);
    return fail(classify(rc), std::format("{}: {}", context, detail));
}

}  // namespace

// ---------------------------------------------------------------------------
// Database
// ---------------------------------------------------------------------------

Result<Database> Database::open(const std::string& path, OpenOptions options) {
    int flags = options.read_only ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE;
    if (options.create && !options.read_only) flags |= SQLITE_OPEN_CREATE;
    flags |= SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX;  // one thread per connection (see the header)

    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(path.c_str(), &raw, flags, nullptr);
    // Even on failure SQLite usually allocates a handle (to hold the error
    // message); wrap it at once so it is closed on every path.
    Database db(raw);
    if (rc != SQLITE_OK) return error_from(raw, rc, std::format("open '{}'", path));

    sqlite3_busy_timeout(raw, options.busy_timeout_ms);
    if (options.foreign_keys) {
        if (auto r = db.exec("PRAGMA foreign_keys = ON"); !r) return std::unexpected(r.error());
    }
    // WAL needs a real file and a writable connection; ":memory:" ignores it.
    if (options.wal && !options.read_only && path != ":memory:") {
        if (auto r = db.exec("PRAGMA journal_mode = WAL"); !r) return std::unexpected(r.error());
        // In WAL mode, NORMAL is durable against application crashes and only
        // risks the last transactions on power loss: the usual trade-off.
        if (auto r = db.exec("PRAGMA synchronous = NORMAL"); !r) return std::unexpected(r.error());
    }
    return db;
}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        if (db_) sqlite3_close_v2(db_);
        db_ = std::exchange(other.db_, nullptr);
    }
    return *this;
}

Database::~Database() {
    // close_v2 defers the close until every statement is finalized, so the
    // order in which a Database and its Statements are destroyed is safe.
    if (db_) sqlite3_close_v2(db_);
}

Result<void> Database::exec(std::string_view sql) {
    if (!db_) return fail(ErrorCode::Internal, "database is not open");
    const std::string text(sql);  // sqlite3_exec needs a NUL-terminated string
    char* message = nullptr;
    const int rc = sqlite3_exec(db_, text.c_str(), nullptr, nullptr, &message);
    if (rc != SQLITE_OK) {
        std::string detail = message ? message : sqlite3_errstr(rc);
        sqlite3_free(message);
        return fail(classify(rc), std::format("exec: {}", detail));
    }
    return {};
}

Result<Statement> Database::prepare(std::string_view sql) {
    if (!db_) return fail(ErrorCode::Internal, "database is not open");
    sqlite3_stmt* stmt = nullptr;
    const int rc = sqlite3_prepare_v2(db_, sql.data(), static_cast<int>(sql.size()), &stmt, nullptr);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return error_from(db_, rc, std::format("prepare '{}'", sql));
    }
    return Statement(db_, stmt);
}

Result<std::int64_t> Database::query_int(std::string_view sql) {
    auto stmt = prepare(sql);
    if (!stmt) return std::unexpected(stmt.error());
    auto row = stmt->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return fail(ErrorCode::NotFound, std::format("no rows: {}", sql));
    return stmt->column_int(0);
}

bool Database::in_transaction() const { return db_ && sqlite3_get_autocommit(db_) == 0; }
std::int64_t Database::last_insert_rowid() const { return sqlite3_last_insert_rowid(db_); }
int Database::changes() const { return sqlite3_changes(db_); }

// ---------------------------------------------------------------------------
// Statement
// ---------------------------------------------------------------------------

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        if (stmt_) sqlite3_finalize(stmt_);
        db_ = std::exchange(other.db_, nullptr);
        stmt_ = std::exchange(other.stmt_, nullptr);
    }
    return *this;
}

Statement::~Statement() {
    if (stmt_) sqlite3_finalize(stmt_);
}

Result<void> Statement::bind_int64(int index, std::int64_t value) {
    const int rc = sqlite3_bind_int64(stmt_, index, value);
    if (rc != SQLITE_OK) return error_from(db_, rc, std::format("bind ?{}", index));
    return {};
}

Result<void> Statement::bind_double(int index, double value) {
    const int rc = sqlite3_bind_double(stmt_, index, value);
    if (rc != SQLITE_OK) return error_from(db_, rc, std::format("bind ?{}", index));
    return {};
}

Result<void> Statement::bind_text(int index, std::string_view value) {
    // SQLITE_TRANSIENT: SQLite copies the text, so `value` may die after this call.
    const int rc = sqlite3_bind_text64(stmt_, index, value.data(), value.size(), SQLITE_TRANSIENT, SQLITE_UTF8);
    if (rc != SQLITE_OK) return error_from(db_, rc, std::format("bind ?{}", index));
    return {};
}

Result<void> Statement::bind_null(int index) {
    const int rc = sqlite3_bind_null(stmt_, index);
    if (rc != SQLITE_OK) return error_from(db_, rc, std::format("bind ?{}", index));
    return {};
}

Result<bool> Statement::step() {
    // BEGIN SOLUTION(track12): Call sqlite3_step once: SQLITE_ROW -> true, SQLITE_DONE -> false, anything else -> an error (and reset the statement).
    const int rc = sqlite3_step(stmt_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    auto error = error_from(db_, rc, "step");
    sqlite3_reset(stmt_);  // leave the statement reusable
    return error;
    // STUB return not_implemented();
    // END SOLUTION
}

Result<void> Statement::run() {
    while (true) {
        auto row = step();
        if (!row) return std::unexpected(row.error());
        if (!*row) return {};
    }
}

void Statement::reset() {
    sqlite3_reset(stmt_);
    sqlite3_clear_bindings(stmt_);
}

int Statement::column_count() const { return sqlite3_column_count(stmt_); }
bool Statement::column_is_null(int column) const { return sqlite3_column_type(stmt_, column) == SQLITE_NULL; }
std::int64_t Statement::column_int(int column) const { return sqlite3_column_int64(stmt_, column); }
double Statement::column_double(int column) const { return sqlite3_column_double(stmt_, column); }

std::string Statement::column_text(int column) const {
    const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, column));
    if (!text) return {};
    return std::string(text, static_cast<std::size_t>(sqlite3_column_bytes(stmt_, column)));
}

std::optional<std::int64_t> Statement::column_optional_int(int column) const {
    if (column_is_null(column)) return std::nullopt;
    return column_int(column);
}

std::string Statement::column_name(int column) const {
    const char* name = sqlite3_column_name(stmt_, column);
    return name ? name : "";
}

// ---------------------------------------------------------------------------
// Transaction
// ---------------------------------------------------------------------------

Result<Transaction> Transaction::begin(Database& db, Mode mode) {
    // The savepoint name only has to be unique among *open* savepoints, and
    // nested guards are strictly scoped, so one name is enough.
    const bool nested = db.in_transaction();
    auto r = db.exec(nested ? "SAVEPOINT chesscpp_tx"
                            : (mode == Mode::Immediate ? "BEGIN IMMEDIATE" : "BEGIN DEFERRED"));
    if (!r) return std::unexpected(r.error());
    return Transaction(&db, nested);
}

Result<void> Transaction::commit() {
    // BEGIN SOLUTION(track12): COMMIT (or RELEASE the savepoint) once; after that, success or not, the guard must not roll back. If COMMIT fails, roll back explicitly.
    if (!db_) return fail(ErrorCode::Internal, "transaction already finished");
    Database* db = std::exchange(db_, nullptr);
    if (nested_) return db->exec("RELEASE chesscpp_tx");
    if (auto r = db->exec("COMMIT"); !r) {
        (void)db->exec("ROLLBACK");  // e.g. SQLITE_BUSY at commit: leave no transaction open
        return r;
    }
    return {};
    // STUB return not_implemented();
    // END SOLUTION
}

Result<void> Transaction::rollback() {
    if (!db_) return fail(ErrorCode::Internal, "transaction already finished");
    Database* db = std::exchange(db_, nullptr);
    // ROLLBACK TO undoes the savepoint's changes but keeps it open: release it too.
    return nested_ ? db->exec("ROLLBACK TO chesscpp_tx; RELEASE chesscpp_tx") : db->exec("ROLLBACK");
}

Transaction::~Transaction() {
    // Destructors must not throw or fail loudly: best effort.
    if (db_) (void)rollback();
}

}  // namespace chess::storage
