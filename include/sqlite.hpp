#pragma once

// Header-only C++17 wrapper for SQLite. Link with sqlite3.
// Use execute<T...>() for owned rows and for_each<T...>() for borrowed views.

#include <sqlite3.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace sqlite {

inline constexpr std::string_view DATABASE_PATH = ":memory:";
using Blob = std::vector<std::uint8_t>;

/// Explicit BLOB binding or a strict BLOB-only result. Prefer std::string_view for general reads.
struct BlobView {
    const void* data = nullptr;
    std::size_t size = 0;
};

/// Bind the same bytes as BLOB. The caller keeps the buffer alive through the database call.
[[nodiscard]] constexpr BlobView as_blob(std::string_view bytes) noexcept {
    return {bytes.data(), bytes.size()};
}

class SqliteError : public std::runtime_error {
public:
    explicit SqliteError(const std::string& message, int code = SQLITE_ERROR)
        : std::runtime_error(message), code_(code) {}

    [[nodiscard]] int code() const noexcept { return code_ & 0xff; }
    [[nodiscard]] int extended_code() const noexcept { return code_; }

private:
    int code_;
};

namespace detail {

// Build diagnostics only on failure. Never expand bound values into the SQL.
struct Context {
    sqlite3* db;
    std::string_view sql;
    std::size_t statement = 1;
    std::size_t batch_row = 0;

    [[noreturn]] void fail(std::string message, int code = SQLITE_MISUSE) const {
        std::string where = "SQLite " + std::to_string(code);
        if (statement) where += ", statement " + std::to_string(statement);
        if (batch_row) where += ", batch row " + std::to_string(batch_row);
        if (!sql.empty()) {
            message += " [";
            message += sql.substr(0, 160);
            if (sql.size() > 160) message += "...";
            message += "]";
        }
        throw SqliteError(where + ": " + message, code);
    }

    void check(int rc, const char* operation, int parameter = 0) const {
        if (rc == SQLITE_OK) return;
        std::string message(operation);
        if (parameter) message += " parameter " + std::to_string(parameter);
        message += ": ";
        const int extended = db ? sqlite3_extended_errcode(db) : SQLITE_OK;
        if ((extended & 0xff) == (rc & 0xff)) fail(message + sqlite3_errmsg(db), extended);
        fail(message + sqlite3_errstr(rc), rc);
    }
};

template <class T>
inline constexpr bool is_optional = false;
template <class T>
inline constexpr bool is_optional<std::optional<T>> = true;

template <class T>
inline constexpr bool borrowed = std::is_same_v<T, std::string_view> || std::is_same_v<T, BlobView>;
template <class T>
inline constexpr bool borrowed<std::optional<T>> = borrowed<T>;

template <class T>
inline constexpr bool unsupported = false;

// Only directly backed types can be borrowed. An implicit conversion to a
// temporary string would leave SQLITE_STATIC pointing at a destroyed object.
template <class T>
void bind(const Context& ctx, sqlite3_stmt* stmt, int index, const T& value) {
    using U = std::decay_t<decltype(value)>;
    int rc;
    if constexpr (is_optional<U>) {
        if (value) return detail::bind(ctx, stmt, index, *value);
        rc = sqlite3_bind_null(stmt, index);
    } else if constexpr (std::is_same_v<U, std::nullptr_t> || std::is_same_v<U, std::nullopt_t>) {
        rc = sqlite3_bind_null(stmt, index);
    } else if constexpr (std::is_integral_v<U>) {
        if constexpr (std::is_unsigned_v<U> && sizeof(U) >= sizeof(sqlite3_int64)) {
            if (value > static_cast<U>(std::numeric_limits<sqlite3_int64>::max())) {
                ctx.fail("bind parameter " + std::to_string(index) +
                             ": value exceeds SQLite's signed 64-bit range",
                         SQLITE_RANGE);
            }
        }
        rc = sqlite3_bind_int64(stmt, index, static_cast<sqlite3_int64>(value));
    } else if constexpr (std::is_floating_point_v<U>) {
        rc = sqlite3_bind_double(stmt, index, static_cast<double>(value));
    } else if constexpr (std::is_same_v<U, char*> || std::is_same_v<U, const char*>) {
        if constexpr (std::is_array_v<T>) {
            const std::string_view chars(value, std::extent_v<T>);
            return detail::bind(ctx, stmt, index, chars.substr(0, chars.find('\0')));
        } else {
            rc = sqlite3_bind_text(stmt, index, value, -1, SQLITE_STATIC);
        }
    } else if constexpr (std::is_same_v<U, std::string> || std::is_same_v<U, std::string_view>) {
        rc = sqlite3_bind_text64(stmt, index, value.empty() ? "" : value.data(), value.size(),
                                 SQLITE_STATIC, SQLITE_UTF8);
    } else if constexpr (std::is_same_v<U, Blob>) {
        return detail::bind(ctx, stmt, index, BlobView{value.data(), value.size()});
    } else if constexpr (std::is_same_v<U, BlobView>) {
        if (!value.data && value.size) {
            ctx.fail("bind parameter " + std::to_string(index) + ": null pointer for nonempty BLOB");
        }
        rc = sqlite3_bind_blob64(stmt, index, value.size ? value.data : "", value.size, SQLITE_STATIC);
    } else {
        static_assert(unsupported<T>,
                      "Unsupported SQLite parameter. Use a number, string, sqlite::Blob, "
                      "sqlite::as_blob(view), nullptr or std::optional<T>.");
    }
    ctx.check(rc, "bind", index);
}

inline const char* type_name(int type) {
    switch (type) {
    case SQLITE_INTEGER:
        return "INTEGER";
    case SQLITE_FLOAT:
        return "REAL";
    case SQLITE_TEXT:
        return "TEXT";
    case SQLITE_BLOB:
        return "BLOB";
    default:
        return "NULL";
    }
}

// Use the native accessor to avoid converting binary data to NUL-terminated text.
inline std::string_view column_view(const Context& ctx, sqlite3_stmt* stmt, int col, int type) {
    const void* data =
        type == SQLITE_BLOB ? sqlite3_column_blob(stmt, col) : sqlite3_column_text(stmt, col);
    if (!data) {
        // SQLite returns a null pointer for a zero-length BLOB and on allocation failure.
        if (type == SQLITE_TEXT || sqlite3_errcode(ctx.db) == SQLITE_NOMEM) {
            ctx.check(SQLITE_NOMEM, "read column");
        }
        return {};
    }
    return {static_cast<const char*>(data), static_cast<std::size_t>(sqlite3_column_bytes(stmt, col))};
}

template <class T>
T read(const Context& ctx, sqlite3_stmt* stmt, int col) {
    const int type = sqlite3_column_type(stmt, col);
    auto mismatch = [&](const char* expected) {
        const char* name = sqlite3_column_name(stmt, col);
        ctx.fail("read column " + std::to_string(col + 1) + " (" + (name ? name : "?") +
                     "): expected " + expected + ", got " + type_name(type) +
                     (type == SQLITE_NULL ? ". Use std::optional<T> for nullable columns" : ""),
                 SQLITE_MISMATCH);
    };

    if constexpr (is_optional<T>) {
        if (type == SQLITE_NULL) return std::nullopt;
        return read<typename T::value_type>(ctx, stmt, col);
    } else if constexpr (std::is_integral_v<T>) {
        if (type != SQLITE_INTEGER) mismatch("INTEGER");
        const auto n = sqlite3_column_int64(stmt, col);
        using Limits = std::numeric_limits<T>;
        if (n < static_cast<sqlite3_int64>(Limits::min()) ||
            (n >= 0 && static_cast<sqlite3_uint64>(n) > static_cast<sqlite3_uint64>(Limits::max()))) {
            ctx.fail("read column " + std::to_string(col + 1) +
                         ": INTEGER is out of range for the requested C++ type",
                     SQLITE_RANGE);
        }
        return static_cast<T>(n);
    } else if constexpr (std::is_floating_point_v<T>) {
        if (type != SQLITE_FLOAT && type != SQLITE_INTEGER) mismatch("REAL or INTEGER");
        return static_cast<T>(sqlite3_column_double(stmt, col));
    } else if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view>) {
        if (type != SQLITE_TEXT && type != SQLITE_BLOB) mismatch("TEXT or BLOB");
        return T(column_view(ctx, stmt, col, type));
    } else if constexpr (std::is_same_v<T, Blob> || std::is_same_v<T, BlobView>) {
        if (type != SQLITE_BLOB) mismatch("BLOB");
        const auto bytes = column_view(ctx, stmt, col, type);
        if constexpr (std::is_same_v<T, BlobView>)
            return as_blob(bytes);
        else
            return Blob(bytes.begin(), bytes.end());
    } else {
        static_assert(unsupported<T>, "Unsupported SQLite column. Use a number, std::string, "
                                      "sqlite::Blob or std::optional<T>.");
    }
}

template <class... Args>
auto parameters(const Args&... args) {
    return std::tie(args...);
}

template <class... Args>
const auto& parameters(const std::tuple<Args...>& row) {
    return row;
}

inline void check_count(const Context& ctx, std::size_t expected, std::size_t provided) {
    if (expected != provided) {
        ctx.fail("expected " + std::to_string(expected) + " parameter(s), got " +
                     std::to_string(provided),
                 SQLITE_RANGE);
    }
}

template <class Row>
void bind_row(const Context& ctx, sqlite3_stmt* stmt, const Row& row, std::size_t offset,
              std::size_t count) {
    if constexpr (std::tuple_size_v<Row> != 0) {
        std::size_t position = 0;
        int index = 1;
        auto bind_next = [&](const auto& value) {
            if (position >= offset && position < offset + count)
                detail::bind(ctx, stmt, index++, value);
            ++position;
        };
        std::apply([&](const auto&... values) { (bind_next(values), ...); }, row);
    }
}

template <class... Columns, class Callback, std::size_t... I>
void visit_row(const Context& ctx, sqlite3_stmt* stmt, Callback& callback, std::index_sequence<I...>) {
    // List initialization checks the columns from left to right.
    std::apply(callback, std::tuple<Columns...>{read<Columns>(ctx, stmt, static_cast<int>(I))...});
}

inline void check_width(const Context& ctx, sqlite3_stmt* stmt, std::size_t expected) {
    const int width = sqlite3_column_count(stmt);
    if (width != 0 && width != static_cast<int>(expected)) {
        ctx.fail("expected " + std::to_string(expected) + " result column(s), got " +
                     std::to_string(width),
                 SQLITE_MISMATCH);
    }
}

template <class... Columns, class Callback>
void step(const Context& ctx, sqlite3_stmt* stmt, Callback& callback) {
    if constexpr (sizeof...(Columns) > 0) {
        // A write with RETURNING can take effect on its first step.
        if (!sqlite3_stmt_readonly(stmt)) check_width(ctx, stmt, sizeof...(Columns));
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) ctx.check(rc, "step");
    if constexpr (sizeof...(Columns) > 0) {
        // SQLite can recompile a cached SELECT on its first step, even for an empty result.
        check_width(ctx, stmt, sizeof...(Columns));
    }
    while (rc == SQLITE_ROW) {
        if constexpr (sizeof...(Columns) != 0) {
            visit_row<Columns...>(ctx, stmt, callback, std::index_sequence_for<Columns...>{});
        }
        rc = sqlite3_step(stmt);
    }
    if (rc != SQLITE_DONE) ctx.check(rc, "step");
    // reset alone retains SQLITE_STATIC pointers. Drop all borrowed buffers before reuse.
    ctx.check(sqlite3_reset(stmt), "reset");
    ctx.check(sqlite3_clear_bindings(stmt), "clear bindings");
}

struct Close {
    void operator()(sqlite3* db) const noexcept { sqlite3_close_v2(db); }
};
struct Finalize {
    void operator()(sqlite3_stmt* stmt) const noexcept { sqlite3_finalize(stmt); }
};
using Statement = std::unique_ptr<sqlite3_stmt, Finalize>;

// Only skip separators between statements. SQLite parses the SQL itself,
// including quoted semicolons, triggers and parameter names.
inline std::string_view skip_separators(std::string_view sql) {
    while (!sql.empty()) {
        auto pos = sql.find_first_not_of(" \t\r\n\f;");
        if (pos == sql.npos) return {};
        sql.remove_prefix(pos);
        if (sql.substr(0, 2) == "--") {
            pos = sql.find('\n');
            if (pos == sql.npos) return {};
            sql.remove_prefix(pos + 1);
        } else if (sql.substr(0, 2) == "/*") {
            pos = sql.find("*/", 2);
            if (pos == sql.npos) return {};
            sql.remove_prefix(pos + 2);
        } else {
            break;
        }
    }
    return sql;
}

inline std::string_view checked_sql(const Context& ctx) {
    if (ctx.sql.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        ctx.fail("SQL exceeds the prepare length limit", SQLITE_TOOBIG);
    }
    if (ctx.sql.find('\0') != ctx.sql.npos) ctx.fail("SQL contains an embedded NUL");
    auto sql = skip_separators(ctx.sql);
    if (sql.empty()) ctx.fail("expected a SQL statement");
    return sql;
}

class StatementCache {
public:
    // Only idle statements are cached. A recursive call from a callback must
    // never reset its caller's statement, even when the SQL is identical.
    Statement prepare(Context& ctx, std::string_view& sql) {
        for (auto& cached : idle_) {
            const char* saved = cached ? sqlite3_sql(cached.get()) : nullptr;
            if (!saved) continue;
            const std::string_view prefix(saved);
            if (sql.substr(0, prefix.size()) != prefix) continue;
            // Do not mistake a shorter query (e.g. SELECT 1) for a complete prefix of SELECT 12.
            if (sql.size() != prefix.size() && !sqlite3_complete(saved)) continue;
            ctx.sql = sql.substr(0, prefix.size());
            sql = skip_separators(sql.substr(prefix.size()));
            return std::move(cached);
        }

        sqlite3_stmt* raw = nullptr;
        const char* tail = nullptr;
        const int rc =
            sqlite3_prepare_v2(ctx.db, sql.data(), static_cast<int>(sql.size()), &raw, &tail);
        Statement stmt(raw);
        ctx.check(rc, "prepare");
        if (!stmt) ctx.fail("expected a SQL statement");
        const auto used = static_cast<std::size_t>(tail - sql.data());
        ctx.sql = sql.substr(0, used);
        sql = skip_separators(sql.substr(used));
        return stmt;
    }

    void recycle(Statement stmt) noexcept {
        // RETURNING * can change after ALTER TABLE. Refresh the width before the next write.
        if (sqlite3_column_count(stmt.get()) && !sqlite3_stmt_readonly(stmt.get())) return;
        // Keep the most recently used statement first. The last one expires.
        for (auto& cached : idle_) {
            cached.swap(stmt);
            if (!stmt) break;
        }
    }

private:
    std::array<Statement, 16> idle_;
};

} // namespace detail

class Connection {
public:
    explicit Connection(const std::string& filename = std::string(DATABASE_PATH),
                        int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE) {
        if (filename.find('\0') != filename.npos) {
            throw SqliteError("Database filename contains an embedded NUL", SQLITE_MISUSE);
        }
        sqlite3* raw = nullptr;
        const int rc = sqlite3_open_v2(filename.c_str(), &raw, flags | SQLITE_OPEN_FULLMUTEX, nullptr);
        db_.reset(raw);
        detail::Context{raw, filename, 0}.check(rc, "open database");
    }

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    // Returned rows own their data. Omit the types to discard all results.
    // A script runs one statement at a time. Use execute_transaction for atomic writes.
    template <class... Columns, class... Args>
    std::vector<std::tuple<Columns...>> execute(std::string_view sql, const Args&... args) {
        static_assert((!detail::borrowed<Columns> && ...),
                      "execute() owns its results. Use std::string or sqlite::Blob, "
                      "or use for_each() for views.");
        std::vector<std::tuple<Columns...>> rows;
        run<Columns...>(
            sql, [&](Columns&&... values) { rows.emplace_back(std::move(values)...); }, args...);
        return rows;
    }

    // Views expire when the callback returns. The callback must leave the
    // SQL and all input buffers unchanged until the entire call returns.
    template <class... Columns, class Callback, class... Args>
    void for_each(std::string_view sql, Callback&& callback, const Args&... args) {
        if constexpr (sizeof...(Columns) == 0) {
            static_assert(sizeof...(Columns) > 0, "Specify the result types, e.g. for_each<int>(...).");
        } else if constexpr (!std::is_invocable_v<Callback&, Columns...>) {
            static_assert(detail::unsupported<Callback>,
                          "The callback must accept one argument per result column.");
        } else {
            run<Columns...>(sql, callback, args...);
        }
    }

    class Transaction {
    public:
        Transaction(const Transaction&) = delete;
        Transaction& operator=(const Transaction&) = delete;

        ~Transaction() noexcept {
            if (lock_.owns_lock() && !sqlite3_get_autocommit(db_)) {
                sqlite3_exec(db_, rollback_sql(), nullptr, nullptr, nullptr);
            }
        }

        void commit() {
            require_active();
            control(savepoint_ ? "RELEASE sqlite_operation" : "COMMIT");
            lock_.unlock();
        }

        void rollback() {
            require_active();
            // ON CONFLICT ROLLBACK can already have ended the transaction.
            if (!sqlite3_get_autocommit(db_)) control(rollback_sql());
            lock_.unlock();
        }

    private:
        friend class Connection;

        enum class Scope { manual, operation };

        explicit Transaction(Connection& conn, Scope scope = Scope::manual)
            : lock_(conn.mutex_), db_(conn.db_.get()), savepoint_(!sqlite3_get_autocommit(db_)) {
            if (savepoint_ && scope == Scope::manual) {
                throw SqliteError("A transaction is already active on this connection", SQLITE_MISUSE);
            }
            // An operation inside a caller's transaction must never commit the outer work.
            control(savepoint_ ? "SAVEPOINT sqlite_operation" : "BEGIN IMMEDIATE");
        }

        const char* rollback_sql() const noexcept {
            return savepoint_ ? "ROLLBACK TO sqlite_operation; RELEASE sqlite_operation" : "ROLLBACK";
        }

        void control(const char* sql) {
            const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, nullptr);
            detail::Context{db_, sql, 0}.check(rc, "transaction");
        }

        void require_active() const {
            if (!lock_.owns_lock()) throw SqliteError("Transaction already finished", SQLITE_MISUSE);
        }

        std::unique_lock<std::recursive_mutex> lock_;
        sqlite3* db_;
        bool savepoint_;
    };

    // Commit explicitly. A guard that goes out of scope rolls back.
    [[nodiscard]] Transaction transaction() & { return Transaction(*this); }

    template <class... Columns, class... Args>
    auto execute_transaction(std::string_view sql, const Args&... args) {
        Transaction tx(*this, Transaction::Scope::operation);
        auto rows = execute<Columns...>(sql, args...);
        tx.commit();
        return rows;
    }

    // Preserve explicit calls such as executemany<int>(sql, {{1}, {2}}).
    template <class... Args>
    void executemany(std::string_view sql, const std::vector<std::tuple<Args...>>& rows) {
        execute_batch(sql, rows);
    }

    // Bind a range of tuples, pairs or arrays without copying the batch.
    template <class Rows>
    void executemany(std::string_view sql, const Rows& rows) {
        execute_batch(sql, rows);
    }

    // Compatibility with the original Gist. New code should use transaction()
    // and call commit() explicitly so a failed commit has a clear call site.
    template <class... Columns, class... Args>
    auto execute_transcation(std::string_view sql, const Args&... args) {
        return execute_transaction<Columns...>(sql, args...);
    }

    class TranscationGuard {
    public:
        ~TranscationGuard() noexcept(false) {
            if (std::uncaught_exceptions() == 0) tx_.commit();
        }

    private:
        friend class Connection;
        explicit TranscationGuard(Connection& conn) : tx_(conn.transaction()) {}
        Transaction tx_;
    };

    [[nodiscard]] TranscationGuard getTranscationGuard() & { return TranscationGuard(*this); }

private:
    template <class Rows>
    void execute_batch(std::string_view sql, const Rows& rows) {
        using Row = std::decay_t<decltype(*std::begin(rows))>;
        constexpr auto width = std::tuple_size_v<Row>;
        Transaction tx(*this, Transaction::Scope::operation);
        detail::Context ctx{db_.get(), sql};
        auto remaining = detail::checked_sql(ctx);
        auto stmt = cache_.prepare(ctx, remaining);
        if (!remaining.empty()) ctx.fail("executemany requires exactly one SQL statement");
        const auto count = static_cast<std::size_t>(sqlite3_bind_parameter_count(stmt.get()));
        detail::check_count(ctx, count, width);

        auto ignore = [] {};
        for (const auto& row : rows) {
            ++ctx.batch_row;
            // On failure, finalize before a temporary row from an iterator goes out of scope.
            auto active = std::move(stmt);
            detail::bind_row(ctx, active.get(), row, 0, width);
            detail::step(ctx, active.get(), ignore);
            stmt = std::move(active);
        }
        cache_.recycle(std::move(stmt));
        tx.commit();
    }

    template <class... Columns, class Callback, class... Args>
    void run(std::string_view sql, Callback&& callback, const Args&... args) {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        detail::Context ctx{db_.get(), sql};
        auto remaining = detail::checked_sql(ctx);
        const auto& params = detail::parameters(args...);
        constexpr auto total = std::tuple_size_v<std::decay_t<decltype(params)>>;
        std::size_t offset = 0;
        bool has_result = false;

        while (!remaining.empty()) {
            ctx.sql = remaining;
            auto stmt = cache_.prepare(ctx, remaining);
            const auto count = static_cast<std::size_t>(sqlite3_bind_parameter_count(stmt.get()));
            if (count > total - offset || remaining.empty()) {
                detail::check_count(ctx, count, total - offset);
            }
            if constexpr (sizeof...(Columns) > 0) {
                has_result = has_result || sqlite3_column_count(stmt.get()) != 0;
                if (!has_result && remaining.empty()) {
                    ctx.fail("no result columns. Omit the result types or use RETURNING",
                             SQLITE_MISMATCH);
                }
            }
            detail::bind_row(ctx, stmt.get(), params, offset, count);
            detail::step<Columns...>(ctx, stmt.get(), callback);
            cache_.recycle(std::move(stmt));
            offset += count;
            ++ctx.statement;
        }
    }

    std::recursive_mutex mutex_;
    std::unique_ptr<sqlite3, detail::Close> db_;
    detail::StatementCache cache_;
};

} // namespace sqlite
