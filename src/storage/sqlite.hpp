#pragma once
// A small RAII wrapper around the SQLite C API.
//
//   Database      owns a sqlite3* connection (closed in the destructor)
//   Statement     owns a prepared sqlite3_stmt* (finalized in the destructor)
//   Transaction   BEGIN in begin(), COMMIT in commit(), ROLLBACK in the
//                 destructor if commit() was never reached (early return,
//                 error, exception): the "scope guard" idiom. Inside another
//                 transaction it nests with a SAVEPOINT.
//
// Every fallible call returns Result<T> (std::expected<T, DbError>).
// Objects are move-only: a connection or statement has exactly one owner.
//
// Thread safety: a Database (and its Statements) must be used by one thread
// at a time. To share a database between threads, give each thread its own
// connection (see connection_pool.hpp).

#include <concepts>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "storage/error.hpp"

struct sqlite3;       // from <sqlite3.h>; kept out of our headers so users
struct sqlite3_stmt;  // of this wrapper don't depend on the C API

namespace chess::storage {

class Statement;

struct OpenOptions {
    bool create = true;          // create the file if it does not exist
    bool read_only = false;
    bool wal = true;             // journal_mode=WAL: readers don't block the writer
    bool foreign_keys = true;    // SQLite has them OFF by default, per connection
    int busy_timeout_ms = 5000;  // wait this long for a lock before failing with Busy
};

class Database {
public:
    // `path` may be ":memory:" for a private in-memory database.
    static Result<Database> open(const std::string& path, OpenOptions options = {});

    Database() = default;  // not connected
    Database(Database&& other) noexcept : db_(std::exchange(other.db_, nullptr)) {}
    Database& operator=(Database&& other) noexcept;
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    ~Database();

    bool is_open() const { return db_ != nullptr; }

    // Runs one or more statements that return no rows (DDL, PRAGMAs, ...).
    Result<void> exec(std::string_view sql);
    Result<Statement> prepare(std::string_view sql);

    // Convenience: the first column of the first row as an integer.
    Result<std::int64_t> query_int(std::string_view sql);

    bool in_transaction() const;  // false in autocommit mode
    std::int64_t last_insert_rowid() const;
    int changes() const;  // rows changed by the most recent INSERT/UPDATE/DELETE

    sqlite3* handle() const { return db_; }

private:
    explicit Database(sqlite3* db) : db_(db) {}
    sqlite3* db_ = nullptr;
};

// Something that can be bound to a "?" parameter.
template <typename T>
concept Bindable = std::integral<T> || std::floating_point<T> || std::convertible_to<const T&, std::string_view> ||
                   std::same_as<T, std::nullptr_t> || std::same_as<T, std::nullopt_t>;

class Statement {
public:
    Statement() = default;
    Statement(Statement&& other) noexcept
        : db_(std::exchange(other.db_, nullptr)), stmt_(std::exchange(other.stmt_, nullptr)) {}
    Statement& operator=(Statement&& other) noexcept;
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    ~Statement();

    // Typed binding. Parameters are numbered from 1, like in SQLite.
    // std::optional<T> binds NULL when empty.
    template <typename T>
    Result<void> bind(int index, const T& value) {
        // BEGIN SOLUTION(track12): Dispatch on the C++ type at compile time (if constexpr): optional -> value or NULL, integers -> int64, floating point -> double, strings -> text, nullptr/nullopt -> NULL.
        if constexpr (is_optional<T>::value) {
            if (value) return bind(index, *value);
            return bind_null(index);
        } else if constexpr (std::integral<T>) {  // includes bool and char
            return bind_int64(index, static_cast<std::int64_t>(value));
        } else if constexpr (std::floating_point<T>) {
            return bind_double(index, static_cast<double>(value));
        } else if constexpr (std::same_as<T, std::nullptr_t> || std::same_as<T, std::nullopt_t>) {
            return bind_null(index);
        } else {
            static_assert(std::convertible_to<const T&, std::string_view>, "unsupported parameter type");
            return bind_text(index, std::string_view(value));
        }
        // STUB (void)index; (void)value;
        // STUB return not_implemented();
        // END SOLUTION
    }

    // Resets the statement and binds every argument, in order, to ?1, ?2, ...
    template <typename... Args>
    Result<void> bind_all(const Args&... args) {
        reset();
        int index = 0;
        Result<void> result;
        // Fold over the arguments; stop at the first error.
        ((result = result ? bind(++index, args) : result), ...);
        return result;
    }

    // Executes one step. true: a row is available (read it with column_*);
    // false: the statement has finished.
    Result<bool> step();
    // Steps until the statement finishes (for INSERT/UPDATE/DELETE).
    Result<void> run();
    // Rewinds the statement so it can run again (bindings are cleared too).
    void reset();

    int column_count() const;
    bool column_is_null(int column) const;  // columns are numbered from 0
    std::int64_t column_int(int column) const;
    double column_double(int column) const;
    std::string column_text(int column) const;
    std::optional<std::int64_t> column_optional_int(int column) const;
    std::string column_name(int column) const;

private:
    friend class Database;
    Statement(sqlite3* db, sqlite3_stmt* stmt) : db_(db), stmt_(stmt) {}

    template <typename T>
    struct is_optional : std::false_type {};
    template <typename T>
    struct is_optional<std::optional<T>> : std::true_type {};

    Result<void> bind_int64(int index, std::int64_t value);
    Result<void> bind_double(int index, double value);
    Result<void> bind_text(int index, std::string_view value);
    Result<void> bind_null(int index);

    sqlite3* db_ = nullptr;
    sqlite3_stmt* stmt_ = nullptr;
};

class Transaction {
public:
    enum class Mode { Deferred, Immediate };  // Immediate takes the write lock at BEGIN

    // If `db` is already in a transaction, this one nests inside it as a
    // SAVEPOINT: its commit() only releases the savepoint (the outer
    // transaction decides), its rollback undoes only its own changes.
    static Result<Transaction> begin(Database& db, Mode mode = Mode::Immediate);

    Transaction(Transaction&& other) noexcept
        : db_(std::exchange(other.db_, nullptr)), nested_(other.nested_) {}
    Transaction& operator=(Transaction&&) = delete;
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction();  // rolls back unless committed

    Result<void> commit();
    Result<void> rollback();

private:
    Transaction(Database* db, bool nested) : db_(db), nested_(nested) {}
    Database* db_ = nullptr;  // null once committed or rolled back
    bool nested_ = false;     // a SAVEPOINT inside an outer transaction
};

}  // namespace chess::storage
