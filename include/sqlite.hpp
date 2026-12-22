#pragma once

// Header-only C++17 wrapper for SQLite. Link with sqlite3.
// Use execute<T...>() for owned rows and for_each<T...>() for borrowed views.

#include <sqlite3.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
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

/// Opt in per call when the caller guarantees result types, nullability and integer bounds.
struct unchecked_t {
    explicit constexpr unchecked_t() = default;
};
inline constexpr unchecked_t unchecked{};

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
        if (rc != SQLITE_OK) fail_operation(rc, operation, parameter);
    }

    [[noreturn]] void fail_operation(int rc, const char* operation, int parameter) const {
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

template <class T, class = void>
inline constexpr bool is_tuple_like = false;
template <class T>
inline constexpr bool is_tuple_like<T, std::void_t<decltype(std::tuple_size<T>::value)>> = true;

inline void bind(const Context& ctx, sqlite3_stmt* stmt, int index, std::string_view text) {
    const int rc = sqlite3_bind_text64(stmt, index, text.empty() ? "" : text.data(), text.size(),
                                       SQLITE_STATIC, SQLITE_UTF8);
    ctx.check(rc, "bind", index);
}

inline void bind(const Context& ctx, sqlite3_stmt* stmt, int index, const std::string& text) {
    detail::bind(ctx, stmt, index, std::string_view(text));
}

inline void bind(const Context& ctx, sqlite3_stmt* stmt, int index, BlobView blob) {
    if (!blob.data && blob.size) {
        ctx.fail("bind parameter " + std::to_string(index) + ": null pointer for nonempty BLOB");
    }
    const int rc =
        sqlite3_bind_blob64(stmt, index, blob.size ? blob.data : "", blob.size, SQLITE_STATIC);
    ctx.check(rc, "bind", index);
}

inline void bind(const Context& ctx, sqlite3_stmt* stmt, int index, const Blob& blob) {
    detail::bind(ctx, stmt, index, BlobView{blob.data(), blob.size()});
}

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

[[noreturn]] inline void mismatch(const Context& ctx, sqlite3_stmt* stmt, int col, int type,
                                  const char* expected) {
    const char* name = sqlite3_column_name(stmt, col);
    ctx.fail("read column " + std::to_string(col + 1) + " (" + (name ? name : "?") + "): expected " +
                 expected + ", got " + type_name(type) +
                 (type == SQLITE_NULL ? ". Use std::optional<T> for nullable columns" : ""),
             SQLITE_MISMATCH);
}

[[noreturn]] inline void integer_out_of_range(const Context& ctx, int col) {
    ctx.fail("read column " + std::to_string(col + 1) +
                 ": INTEGER is out of range for the requested C++ type",
             SQLITE_RANGE);
}

// Use the native accessor to avoid converting binary data to NUL-terminated text.
inline std::string_view column_view(const Context& ctx, sqlite3_stmt* stmt, int col, int type) {
    const void* data =
        type == SQLITE_BLOB ? sqlite3_column_blob(stmt, col) : sqlite3_column_text(stmt, col);
    if (!data) {
        // SQLite returns a null pointer for a zero-length BLOB and on allocation failure.
        if (sqlite3_errcode(ctx.db) == SQLITE_NOMEM) ctx.check(SQLITE_NOMEM, "read column");
        if (type == SQLITE_TEXT) mismatch(ctx, stmt, col, SQLITE_NULL, "TEXT");
        return {};
    }
    return {static_cast<const char*>(data), static_cast<std::size_t>(sqlite3_column_bytes(stmt, col))};
}

template <class T, bool Checked>
T read_value(const Context& ctx, sqlite3_stmt* stmt, int col, int type) {
    if constexpr (is_optional<T>) {
        if (type == SQLITE_NULL) return std::nullopt;
        return read_value<typename T::value_type, Checked>(ctx, stmt, col, type);
    } else if constexpr (std::is_integral_v<T>) {
        if (Checked && type != SQLITE_INTEGER) mismatch(ctx, stmt, col, type, "INTEGER");
        const auto n = sqlite3_column_int64(stmt, col);
        if constexpr (Checked) {
            using Limits = std::numeric_limits<T>;
            if (n < static_cast<sqlite3_int64>(Limits::min()) ||
                (n >= 0 &&
                 static_cast<sqlite3_uint64>(n) > static_cast<sqlite3_uint64>(Limits::max()))) {
                integer_out_of_range(ctx, col);
            }
        }
        return static_cast<T>(n);
    } else if constexpr (std::is_floating_point_v<T>) {
        if (Checked && type != SQLITE_FLOAT && type != SQLITE_INTEGER)
            mismatch(ctx, stmt, col, type, "REAL or INTEGER");
        return static_cast<T>(sqlite3_column_double(stmt, col));
    } else if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view>) {
        if (Checked && type != SQLITE_TEXT && type != SQLITE_BLOB)
            mismatch(ctx, stmt, col, type, "TEXT or BLOB");
        return T(column_view(ctx, stmt, col, Checked ? type : SQLITE_TEXT));
    } else if constexpr (std::is_same_v<T, Blob> || std::is_same_v<T, BlobView>) {
        if (Checked && type != SQLITE_BLOB) mismatch(ctx, stmt, col, type, "BLOB");
        const auto bytes = column_view(ctx, stmt, col, SQLITE_BLOB);
        if constexpr (std::is_same_v<T, BlobView>)
            return as_blob(bytes);
        else
            return Blob(bytes.begin(), bytes.end());
    } else {
        static_assert(unsupported<T>, "Unsupported SQLite column. Use a number, std::string, "
                                      "sqlite::Blob or std::optional<T>.");
    }
}

template <class T, bool Checked>
T read(const Context& ctx, sqlite3_stmt* stmt, int col) {
    int type = 0;
    if constexpr (Checked || is_optional<T>) type = sqlite3_column_type(stmt, col);
    return read_value<T, Checked>(ctx, stmt, col, type);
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

// A full row always overwrites every slot. Only a script needs an offset.
template <class Row>
void bind_all(const Context& ctx, sqlite3_stmt* stmt, const Row& row) {
    if constexpr (std::tuple_size_v<Row> != 0) {
        int index = 1;
        std::apply([&](const auto&... values) { (detail::bind(ctx, stmt, index++, values), ...); },
                   row);
    }
}

// Numeric bindings own their values. Rebinding all slots on the next call is sufficient.
template <class... Args>
constexpr bool may_borrow(const std::tuple<Args...>&) {
    return (!std::is_arithmetic_v<std::decay_t<Args>> || ...);
}

// Arbitrary iterators can yield temporaries or overwrite a single reusable buffer.
template <class Rows>
inline constexpr bool stable_rows = std::is_array_v<Rows>;
template <class Row, class Alloc>
inline constexpr bool stable_rows<std::vector<Row, Alloc>> = true;
template <class Row, std::size_t N>
inline constexpr bool stable_rows<std::array<Row, N>> = true;

template <class Row>
void bind_slice(const Context& ctx, sqlite3_stmt* stmt, const Row& row, std::size_t offset,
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

template <bool Checked, class... Columns, class Callback, std::size_t... I>
void visit_row(const Context& ctx, sqlite3_stmt* stmt, Callback& callback, std::index_sequence<I...>) {
    // List initialization checks the columns from left to right.
    std::apply(callback,
               std::tuple<Columns...>{read<Columns, Checked>(ctx, stmt, static_cast<int>(I))...});
}

inline void check_width(const Context& ctx, sqlite3_stmt* stmt, std::size_t expected) {
    const int width = sqlite3_column_count(stmt);
    if (width != 0 && width != static_cast<int>(expected)) {
        ctx.fail("expected " + std::to_string(expected) + " result column(s), got " +
                     std::to_string(width),
                 SQLITE_MISMATCH);
    }
}

template <bool Checked, class... Columns, class Callback>
void step(const Context& ctx, sqlite3_stmt* stmt, Callback& callback, bool write = false) {
    constexpr auto width = sizeof...(Columns);
    if constexpr (width != 0) {
        // A write with RETURNING can take effect on its first step.
        if (write) check_width(ctx, stmt, width);
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) ctx.check(rc, "step");
    if constexpr (width != 0) {
        // SQLite can recompile a cached SELECT on its first step, even for an empty result.
        check_width(ctx, stmt, width);
    }
    while (rc == SQLITE_ROW) {
        if constexpr (width != 0) {
            visit_row<Checked, Columns...>(ctx, stmt, callback, std::index_sequence_for<Columns...>{});
        }
        rc = sqlite3_step(stmt);
    }
    if (rc != SQLITE_DONE) ctx.check(rc, "step");
    // Reset retains bindings. The caller releases them before the input buffers expire.
    ctx.check(sqlite3_reset(stmt), "reset");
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
    if (const auto offset = ctx.sql.find('\0'); offset != ctx.sql.npos) {
        auto invalid = ctx;
        invalid.sql = {}; // A NUL in the SQL preview would truncate what().
        invalid.fail("SQL contains an embedded NUL at byte offset " + std::to_string(offset));
    }
    auto sql = skip_separators(ctx.sql);
    if (sql.empty()) ctx.fail("expected a SQL statement");
    return sql;
}

inline Statement compile(const Context& ctx, const char** tail = nullptr) {
    sqlite3_stmt* raw = nullptr;
    const int rc =
        sqlite3_prepare_v2(ctx.db, ctx.sql.data(), static_cast<int>(ctx.sql.size()), &raw, tail);
    Statement stmt(raw);
    ctx.check(rc, "prepare");
    if (!stmt) ctx.fail("expected a SQL statement");
    return stmt;
}

class StatementCache {
public:
    // Only idle statements are cached. A recursive call from a callback must
    // never reset its caller's statement, even when the SQL is identical.
    Statement prepare(Context& ctx, std::string_view& sql) {
        auto consume = [&](std::size_t used) {
            ctx.sql = sql.substr(0, used);
            sql = skip_separators(sql.substr(used));
        };
        for (auto& cached : idle_) {
            const char* saved = cached ? sqlite3_sql(cached.get()) : nullptr;
            if (!saved) continue;
            const std::string_view prefix(saved);
            if (sql.substr(0, prefix.size()) != prefix) continue;
            // Do not mistake a shorter query (e.g. SELECT 1) for a complete prefix of SELECT 12.
            if (sql.size() != prefix.size() && !sqlite3_complete(saved)) continue;
            consume(prefix.size());
            return std::move(cached);
        }

        ctx.sql = sql; // A prepare error has no statement boundary yet.
        const char* tail = nullptr;
        auto stmt = compile(ctx, &tail);
        consume(static_cast<std::size_t>(tail - sql.data()));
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
        if ((flags & SQLITE_OPEN_NOMUTEX) == 0) {
            flags |= SQLITE_OPEN_FULLMUTEX;
        } else if (flags & SQLITE_OPEN_FULLMUTEX) {
            throw SqliteError("Choose either SQLITE_OPEN_NOMUTEX or SQLITE_OPEN_FULLMUTEX",
                              SQLITE_MISUSE);
        }
        sqlite3* raw = nullptr;
        const int rc = sqlite3_open_v2(filename.c_str(), &raw, flags, nullptr);
        db_.reset(raw);
        detail::Context{raw, filename, 0}.check(rc, "open database");
    }

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    // Returned rows own their data. Omit the types to discard all results and return void.
    // A script runs one statement at a time. Use execute_transaction for atomic writes.
    template <class... Columns, class... Args>
    auto execute(std::string_view sql, const Args&... args) {
        return collect<true, Columns...>(sql, args...);
    }

    template <class... Columns, class... Args>
    auto execute(unchecked_t, std::string_view sql, const Args&... args) {
        return collect<false, Columns...>(sql, args...);
    }

    // Views expire when the callback returns. The callback must leave the
    // SQL and all input buffers unchanged until the entire call returns.
    template <class... Columns, class Callback, class... Args>
    void for_each(std::string_view sql, Callback&& callback, const Args&... args) {
        stream<true, Columns...>(sql, callback, args...);
    }

    template <class... Columns, class Callback, class... Args>
    void for_each(unchecked_t, std::string_view sql, Callback&& callback, const Args&... args) {
        stream<false, Columns...>(sql, callback, args...);
    }

    // Like Transaction, a prepared statement borrows its connection.
    class Statement {
    public:
        Statement(const Statement&) = delete;
        Statement& operator=(const Statement&) = delete;

        Statement(Statement&& other) : conn_(other.conn_) {
            std::lock_guard lock(conn_.mutex_);
            other.require_idle();
            sql_ = std::move(other.sql_);
            stmt_ = std::move(other.stmt_);
            parameter_count_ = other.parameter_count_;
            has_columns_ = other.has_columns_;
            write_ = other.write_;
        }

        ~Statement() {
            if (stmt_) {
                std::lock_guard lock(conn_.mutex_);
                stmt_.reset();
            }
        }

        template <class... Columns, class... Args>
        auto execute(const Args&... args) {
            return conn_.collect<true, Columns...>(*this, args...);
        }

        template <class... Columns, class... Args>
        auto execute(unchecked_t, const Args&... args) {
            return conn_.collect<false, Columns...>(*this, args...);
        }

        template <class... Columns, class Callback, class... Args>
        void for_each(Callback&& callback, const Args&... args) {
            conn_.stream<true, Columns...>(*this, callback, args...);
        }

        template <class... Columns, class Callback, class... Args>
        void for_each(unchecked_t, Callback&& callback, const Args&... args) {
            conn_.stream<false, Columns...>(*this, callback, args...);
        }

    private:
        friend class Connection;

        Statement(Connection& conn, std::string_view sql, detail::Statement stmt)
            : conn_(conn), sql_(sql), stmt_(std::move(stmt)),
              parameter_count_(static_cast<std::size_t>(sqlite3_bind_parameter_count(stmt_.get()))),
              has_columns_(sqlite3_column_count(stmt_.get()) != 0),
              write_(!sqlite3_stmt_readonly(stmt_.get())) {}

        void require_idle() const {
            if (!stmt_) throw SqliteError("Statement is already running or moved from", SQLITE_MISUSE);
        }

        Connection& conn_;
        std::string sql_;
        detail::Statement stmt_;
        std::size_t parameter_count_;
        bool has_columns_;
        bool write_;
    };

    [[nodiscard]] Statement prepare(std::string_view sql) & {
        std::lock_guard lock(mutex_);
        check_transaction();
        detail::Context ctx{db_.get(), sql};
        auto remaining = detail::checked_sql(ctx);
        auto stmt = cache_.prepare(ctx, remaining);
        if (!remaining.empty()) ctx.fail("prepare requires exactly one SQL statement");
        return Statement(*this, ctx.sql, std::move(stmt));
    }

    class Transaction {
    public:
        Transaction(const Transaction&) = delete;
        Transaction& operator=(const Transaction&) = delete;

        ~Transaction() noexcept {
            if (!lock_.owns_lock()) return;
            if (!sqlite3_get_autocommit(db())) {
                sqlite3_exec(db(), rollback_sql(), nullptr, nullptr, nullptr);
            }
            finish();
        }

        void commit() {
            require_active();
            conn_.check_transaction();
            control(savepoint_ ? "RELEASE sqlite_operation" : "COMMIT");
            finish();
        }

        void rollback() {
            require_active();
            // ON CONFLICT ROLLBACK can already have ended the transaction.
            if (!sqlite3_get_autocommit(db())) control(rollback_sql());
            finish();
        }

    private:
        friend class Connection;

        enum class Scope { manual, operation };

        explicit Transaction(Connection& conn, Scope scope = Scope::manual)
            : conn_(conn), lock_(conn.mutex_), savepoint_(!sqlite3_get_autocommit(db())) {
            conn_.check_transaction();
            if (savepoint_ && scope == Scope::manual) {
                throw SqliteError("A transaction is already active on this connection", SQLITE_MISUSE);
            }
            // An operation inside a caller's transaction must never commit the outer work.
            control(savepoint_ ? "SAVEPOINT sqlite_operation" : "BEGIN IMMEDIATE");
            ++conn_.transaction_depth_;
        }

        sqlite3* db() const noexcept { return conn_.db_.get(); }

        const char* rollback_sql() const noexcept {
            return savepoint_ ? "ROLLBACK TO sqlite_operation; RELEASE sqlite_operation" : "ROLLBACK";
        }

        void control(const char* sql) {
            const int rc = sqlite3_exec(db(), sql, nullptr, nullptr, nullptr);
            detail::Context{db(), sql, 0}.check(rc, "transaction");
        }

        void require_active() const {
            if (!lock_.owns_lock()) throw SqliteError("Transaction already finished", SQLITE_MISUSE);
        }

        void finish() {
            --conn_.transaction_depth_;
            lock_.unlock();
        }

        Connection& conn_;
        std::unique_lock<std::recursive_mutex> lock_;
        bool savepoint_;
    };

    // Commit explicitly. A guard that goes out of scope rolls back.
    [[nodiscard]] Transaction transaction() & { return Transaction(*this); }

    template <class... Columns, class... Args>
    auto execute_transaction(std::string_view sql, const Args&... args) {
        return atomic_execute<true, Columns...>(sql, args...);
    }

    template <class... Columns, class... Args>
    auto execute_transaction(unchecked_t, std::string_view sql, const Args&... args) {
        return atomic_execute<false, Columns...>(sql, args...);
    }

    // Preserve explicit calls such as executemany<int>(sql, {{1}, {2}}).
    template <class... Args>
    void executemany(std::string_view sql, const std::vector<std::tuple<Args...>>& rows) {
        execute_batch(sql, rows, sizeof...(Args));
    }

    // Bind a range of tuples, pairs or arrays without copying the batch.
    template <class Rows>
    void executemany(std::string_view sql, const Rows& rows) {
        using std::begin;
        using Iterator = decltype(begin(rows));
        using Row = std::decay_t<decltype(*std::declval<Iterator&>())>;
        if constexpr (detail::is_tuple_like<Row>) {
            execute_batch(sql, rows, std::tuple_size_v<Row>);
        } else {
            static_assert(detail::unsupported<Row>,
                          "executemany expects a range of tuples, pairs or arrays.");
        }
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
    // A conflict can roll back every savepoint while the guards still hold the mutex.
    // Reject new work before SQLite can commit it outside the intended transaction.
    void check_transaction() const {
        if (transaction_depth_ && sqlite3_get_autocommit(db_.get())) {
            throw SqliteError("SQLite ended the transaction. Call rollback() or leave its scope "
                              "before continuing",
                              SQLITE_ABORT_ROLLBACK);
        }
    }

    template <bool Checked, class... Columns, class Source, class... Args>
    auto collect(Source& source, const Args&... args) {
        if constexpr (sizeof...(Columns) == 0) {
            auto ignore = [] {};
            run<Checked>(source, ignore, args...);
        } else {
            static_assert((!detail::borrowed<Columns> && ...),
                          "execute() owns its results. Use std::string or sqlite::Blob, "
                          "or use for_each() for views.");
            std::vector<std::tuple<Columns...>> rows;
            run<Checked, Columns...>(
                source, [&](Columns&&... values) { rows.emplace_back(std::move(values)...); }, args...);
            return rows;
        }
    }

    template <bool Checked, class... Columns, class Source, class Callback, class... Args>
    void stream(Source& source, Callback& callback, const Args&... args) {
        if constexpr (sizeof...(Columns) == 0) {
            static_assert(sizeof...(Columns) > 0, "Specify the result types, e.g. for_each<int>(...).");
        } else if constexpr (!std::is_invocable_v<Callback&, Columns...>) {
            static_assert(detail::unsupported<Callback>,
                          "The callback must accept one argument per result column.");
        } else {
            auto visit = [&](Columns&&... values) {
                std::invoke(callback, std::forward<Columns>(values)...);
                // A callback can catch a conflict that ended the outer transaction.
                check_transaction();
            };
            run<Checked, Columns...>(source, visit, args...);
        }
    }

    template <bool Checked, class... Columns, class... Args>
    auto atomic_execute(std::string_view sql, const Args&... args) {
        Transaction tx(*this, Transaction::Scope::operation);
        if constexpr (sizeof...(Columns) == 0) {
            collect<Checked>(sql, args...);
            tx.commit();
        } else {
            auto rows = collect<Checked, Columns...>(sql, args...);
            tx.commit();
            return rows;
        }
    }

    template <class Rows>
    void execute_batch(std::string_view sql, const Rows& rows, std::size_t width) {
        Transaction tx(*this, Transaction::Scope::operation);
        detail::Context ctx{db_.get(), sql};
        auto remaining = detail::checked_sql(ctx);
        auto stmt = cache_.prepare(ctx, remaining);
        if (!remaining.empty()) ctx.fail("executemany requires exactly one SQL statement");
        const auto count = static_cast<std::size_t>(sqlite3_bind_parameter_count(stmt.get()));
        detail::check_count(ctx, count, width);

        // Match the lookup used to deduce the row type. Range-for prefers member functions.
        using std::begin;
        using std::end;
        auto it = begin(rows);
        auto last = end(rows);
        auto ignore = [] {};
        constexpr bool stable = detail::stable_rows<Rows> && std::is_lvalue_reference_v<decltype(*it)>;
        for (; it != last; ++it) {
            const auto& row = *it;
            check_transaction();
            ++ctx.batch_row;
            if constexpr (stable) {
                detail::bind_all(ctx, stmt.get(), row);
                detail::step<true>(ctx, stmt.get(), ignore);
            } else {
                // Finalize before a temporary row is destroyed if binding or stepping fails.
                auto active = std::move(stmt);
                detail::bind_all(ctx, active.get(), row);
                detail::step<true>(ctx, active.get(), ignore);
                if (width) ctx.check(sqlite3_clear_bindings(active.get()), "clear bindings");
                stmt = std::move(active);
            }
        }
        if constexpr (stable) {
            if (width) ctx.check(sqlite3_clear_bindings(stmt.get()), "clear bindings");
        }
        cache_.recycle(std::move(stmt));
        tx.commit();
    }

    template <bool Checked, class... Columns, class Callback, class... Args>
    void run(Statement& query, Callback&& callback, const Args&... args) {
        std::lock_guard lock(mutex_);
        check_transaction();
        query.require_idle();
        detail::Context ctx{db_.get(), query.sql_};
        const auto& params = detail::parameters(args...);
        constexpr auto count = std::tuple_size_v<std::decay_t<decltype(params)>>;
        detail::check_count(ctx, query.parameter_count_, count);
        if constexpr (sizeof...(Columns) > 0) {
            // Both ALTER TABLE and PRAGMA count_changes can change the result shape of a write.
            // Check the fresh statement before its first step can modify the database.
            if (query.write_) {
                query.stmt_ = detail::compile(ctx);
                query.has_columns_ = sqlite3_column_count(query.stmt_.get()) != 0;
            }
            if (!query.has_columns_) {
                ctx.fail("no result columns. Omit the result types or use RETURNING", SQLITE_MISMATCH);
            }
        }

        // Keep recursive calls from resetting a running statement.
        auto active = std::move(query.stmt_);
        try {
            detail::bind_all(ctx, active.get(), params);
            detail::step<Checked, Columns...>(ctx, active.get(), callback, query.write_);
            if (detail::may_borrow(params))
                ctx.check(sqlite3_clear_bindings(active.get()), "clear bindings");
        } catch (...) {
            // Drop borrowed input even on a partial bind. Preserve the original exception.
            sqlite3_reset(active.get());
            sqlite3_clear_bindings(active.get());
            query.stmt_ = std::move(active);
            throw;
        }
        query.stmt_ = std::move(active);
    }

    template <bool Checked, class... Columns, class Callback, class... Args>
    void run(std::string_view sql, Callback&& callback, const Args&... args) {
        std::lock_guard lock(mutex_);
        detail::Context ctx{db_.get(), sql};
        auto remaining = detail::checked_sql(ctx);
        const auto& params = detail::parameters(args...);
        constexpr auto total = std::tuple_size_v<std::decay_t<decltype(params)>>;
        std::size_t offset = 0;
        bool has_result = false;

        while (!remaining.empty()) {
            check_transaction();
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
            detail::bind_slice(ctx, stmt.get(), params, offset, count);
            const bool write = sizeof...(Columns) > 0 && !sqlite3_stmt_readonly(stmt.get());
            detail::step<Checked, Columns...>(ctx, stmt.get(), callback, write);
            if (count && detail::may_borrow(params))
                ctx.check(sqlite3_clear_bindings(stmt.get()), "clear bindings");
            cache_.recycle(std::move(stmt));
            offset += count;
            ++ctx.statement;
        }
    }

    std::recursive_mutex mutex_;
    std::size_t transaction_depth_ = 0;
    std::unique_ptr<sqlite3, detail::Close> db_;
    detail::StatementCache cache_;
};

} // namespace sqlite
