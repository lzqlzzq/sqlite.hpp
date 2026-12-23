# API Guide

This guide covers the public C++17 interface in `<sqlite.hpp>`. See the [README](../README.md) for an overview and the [build guide](build.md) for CMake and compiler setup.

The snippets below share one `db` and run in order. Put the statements inside `main()` and the includes at file scope. The update with `RETURNING` requires SQLite 3.35 or later. Error codes below refer to `sqlite::SqliteError::code()`.

## Opening a Connection

`sqlite::Connection` owns the SQLite handle and defaults to `sqlite::DATABASE_PATH` (`":memory:"`) with `SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE`. A second argument accepts custom open flags such as `SQLITE_OPEN_READONLY`. The wrapper requests `SQLITE_OPEN_FULLMUTEX` by default.

To avoid a second layer of locking, pass `SQLITE_OPEN_NOMUTEX`. For example, use `sqlite::Connection db("app.db", SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX);`. The wrapper still serializes operations on that connection with a recursive mutex. Passing both mutex flags throws `SQLITE_MISUSE`. Follow [SQLite's threading rules](https://www.sqlite.org/threadsafe.html). If SQLite runs in single-thread mode, use it from one thread only.

`Connection` is non-copyable and non-movable and closes its handle on destruction. Passing a filename with an embedded NUL byte throws `sqlite::SqliteError` with `SQLITE_MISUSE`.

```cpp
#include <sqlite.hpp>

sqlite::Connection db;
sqlite::Connection file_db("app.db");
```

## SQL Scripts and Parameter Binding

Omitting column template arguments in `db.execute(sql, args...)` runs one or more semicolon-separated SQL statements to completion, discards all result rows, and returns `void`. SQLite parses statement boundaries directly, including comments and semicolons inside string literals or `CREATE TRIGGER` bodies.

Empty scripts and SQL strings with embedded NUL bytes throw `SQLITE_MISUSE`. For an embedded NUL, the error reports the zero-based byte offset of the first NUL and omits the SQL preview. SQL exceeding `INT_MAX` bytes throws `SQLITE_TOOBIG`.

Positional parameter slots (`?`) consume arguments in order across every statement in the script. Pass parameters as separate arguments or as one `std::tuple`. Repeated named placeholders share a slot within one statement. Numbered placeholders such as `?3` require all slots through the highest index. A mismatch between total parameter slots and supplied arguments throws `SQLITE_RANGE`. Multi-statement scripts run one statement at a time in autocommit mode unless a transaction is active. Use `db.execute_transaction` when a script must commit or roll back as one unit. See [examples/quickstart.cpp](../examples/quickstart.cpp) for a complete walkthrough.

```cpp
#include <tuple>

db.execute(
    "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, qty INTEGER, note TEXT);"
    "INSERT INTO items (name, qty, note) VALUES (?, ?, ?);"
    "INSERT INTO items (name, qty, note) VALUES (?, ?, ?);",
    "wrench", 4, nullptr,
    "pliers", 7, "insulated");

auto item = std::make_tuple("hammer", 2, "steel");
db.execute("INSERT INTO items (name, qty, note) VALUES (?, ?, ?)", item);
```

## Reading Rows and Lifetimes

`db.execute<Columns...>(sql, args...)` collects rows from every result-producing statement in the script and returns `std::vector<std::tuple<Columns...>>`. Returned rows own their storage, so borrowed views (`std::string_view` and `sqlite::BlobView`, including `std::optional` views) are rejected at compile time. Calling typed `execute` on a script with zero result columns, or on any result statement whose column count differs from `sizeof...(Columns)`, throws `SQLITE_MISMATCH`.

`db.for_each<Columns...>(sql, callback, args...)` streams results to `callback` with one argument per column. `for_each` accepts `std::string_view` and `sqlite::BlobView` for inspecting row data as borrowed views. Exceptions thrown by `callback` stop execution and propagate to the caller. The callback can issue another query on the same connection. It runs under the connection lock, so avoid waiting for another thread that needs the same connection. See [examples/streaming.cpp](../examples/streaming.cpp) for a streaming example.

```cpp
auto owned = db.execute<std::int64_t, std::string, std::optional<std::string>>(
    "SELECT id, name, note FROM items WHERE qty >= ?", 3);

std::vector<std::string> saved;
db.for_each<std::int64_t, std::string_view>(
    "SELECT id, name FROM items",
    [&](std::int64_t id, std::string_view name) {
        if (id == 1) saved.emplace_back(name);
    });
```

The wrapper borrows text and BLOB inputs via [`SQLITE_STATIC`](https://www.sqlite.org/c3ref/bind_blob.html). SQLite may still copy buffers internally. Follow these lifetime rules for queries. See [batch execution](#batch-execution-and-transactions) for iterator lifetimes.

- Keep the SQL string and all bound input buffers (`std::string`, `std::string_view`, C strings, `sqlite::Blob`, and `sqlite::BlobView`) alive and unchanged until the outer call returns, even while a `for_each` callback executes.
- `std::string_view` and `sqlite::BlobView` arguments passed into a `for_each` callback expire when that callback invocation returns. Copy them into `std::string` or `sqlite::Blob` to keep the data.

On SQLite 3.35 and newer, write statements with `RETURNING` modify the database on the first step before returned columns are converted to C++ types. A runtime type mismatch or integer range error while reading returned rows throws after the write has already occurred. Run typed `INSERT ... RETURNING`, `UPDATE ... RETURNING`, and `DELETE ... RETURNING` statements with `db.execute_transaction<Columns...>(...)` so conversion failures roll back the write.

## Type Mapping, Nullability, and Numeric Limits

The table and validation rules below describe the default checked mode.

| C++ Type | Bound SQLite Type | Accepted Column Types |
| --- | --- | --- |
| Integral types | Signed 64-bit `INTEGER` | `INTEGER` within `std::numeric_limits<T>` |
| Floating-point types | `REAL` (`double`) | `REAL` or `INTEGER` |
| `std::string`, `std::string_view` | UTF-8 `TEXT` | `TEXT` or `BLOB` |
| `const char*`, `char*`, `char[N]` | UTF-8 `TEXT` (`NULL` for a null pointer) | Read with `std::string` or `std::string_view` |
| `sqlite::Blob`, `sqlite::BlobView` | `BLOB` | `BLOB` |
| `std::optional<T>` | `NULL` or `*value` | `NULL` or `T` |
| `nullptr`, `std::nullopt` | `NULL` | Parameter binding only |

Construct `std::string_view` with an explicit length to include embedded NUL bytes in the view. Binding the plain view writes `TEXT`, while `sqlite::as_blob(view)` borrows the same bytes as `BLOB`. `sqlite::BlobView` remains available for v0.1.0 compatibility and strict `BLOB`-only reads.

```cpp
#include <iostream>

constexpr std::string_view view("a\0b", 3);
db.for_each<std::string_view, std::string_view>(
    "SELECT typeof(?), typeof(?)",
    [](std::string_view first, std::string_view second) {
        std::cout << first << ' ' << second << '\n'; // text blob
    },
    view,
    sqlite::as_blob(view));
```

SQL `NULL` is distinct from empty text or an empty `BLOB`. Reading `NULL` into a non-optional type throws `SQLITE_MISMATCH`. Binding an empty `std::string`, an empty `sqlite::Blob`, or `sqlite::BlobView{nullptr, 0}` stores a zero-length `TEXT` or `BLOB` value. Reading a zero-length `BLOB` returns an empty `Blob` or a `BlobView` with `size == 0`. Fixed-size `char[N]` arrays bind up to the first NUL byte or `N` bytes. Binding a `BlobView` with `data == nullptr` and nonzero `size` throws `SQLITE_MISUSE`.

SQLite stores integers as signed 64-bit values. Binding an unsigned 64-bit integer greater than `9223372036854775807` (`INT64_MAX`) throws `SQLITE_RANGE`. Reading an `INTEGER` column outside the minimum and maximum of the requested C++ integral type also throws `SQLITE_RANGE`.

## Prepared Statements

`db.prepare(sql)` accepts exactly one SQL statement on an lvalue connection. It copies the SQL once and returns a move-constructible `sqlite::Connection::Statement`. Keep the connection alive until the statement is destroyed.

- `stmt.execute<T...>(args...)` returns owned rows.
- `stmt.execute(args...)` discards output.
- `stmt.for_each<T...>(callback, args...)` streams rows.

Each run binds all parameters. Keep input buffers alive and unchanged until the call returns. Each callback view expires when the callback returns. You can reuse a statement after an SQLite error or callback exception. A callback can run other queries on the connection. Recursive use of the same active statement throws `SQLITE_MISUSE`. See [examples/prepared.cpp](../examples/prepared.cpp) for a complete program.

For typed writes, the wrapper prepares the SQL again before each execution. This lets it check the current result width before the write, even after a schema change affects `RETURNING *`. Use a transaction if a conversion error must roll back the write.

When you know the expected row count, call `reserve` on your own vector before `for_each`. The wrapper never issues a hidden `COUNT` query.

```cpp
auto qty_stmt = db.prepare("SELECT id, name FROM items WHERE qty >= ?");
auto stocked = qty_stmt.execute<int, std::string>(5);

std::vector<std::string> names;
names.reserve(3); // The example inserted three rows.
qty_stmt.for_each<int, std::string_view>(
    [&](int, std::string_view name) { names.emplace_back(name); }, 1);

auto edit_stmt = db.prepare("UPDATE items SET qty = qty + ? WHERE id = ?");
edit_stmt.execute(2, 1);
edit_stmt.execute(3, 2);
```

## Unchecked Reads

Typed reads validate storage classes and integer bounds by default. Pass `sqlite::unchecked` as the first argument to skip these checks for a single call. Use it before the SQL in `db.execute<T...>`, `db.for_each<T...>` and `db.execute_transaction<T...>`. On a prepared statement, use it before the parameters in `execute<T...>` or before the callback in `for_each<T...>`.

Guarantee that each numeric value fits its C++ type. Use `std::string` or `std::string_view` for `TEXT` and `sqlite::Blob` or `sqlite::BlobView` for `BLOB`. Use `std::optional<T>` for nullable columns. It still checks for `NULL` once per column. Unexpected input can silently change values through SQLite conversions or narrowing. Parameter checks, result width checks and SQLite errors still apply.

```cpp
auto fast_rows = db.execute<int, std::string>(
    sqlite::unchecked, "SELECT id, name FROM items WHERE qty >= ?", 1);

int total_qty = 0;
auto scan_stmt = db.prepare("SELECT qty, note FROM items WHERE qty >= ?");
scan_stmt.for_each<int, std::optional<std::string_view>>(
    sqlite::unchecked,
    [&](int qty, std::optional<std::string_view>) { total_qty += qty; }, 0);
```

## Batch Execution and Transactions

`db.executemany(sql, rows)` prepares a single SQL statement, runs it for every element in `rows`, and discards any result rows. Passing multiple statements throws `SQLITE_MISUSE`. Supply explicit parameter types with `db.executemany<Args...>(sql, {{...}})` to pass a braced list of tuple rows.

The range overload accepts `std::tuple`, `std::pair`, or `std::array` elements. The range must support iteration through a const reference. The wrapper uses the same `begin(rows)` lookup for row type deduction and iteration. It supports free `begin` and `end` functions through argument-dependent lookup, with `std::begin` and `std::end` as fallbacks. It checks the statement parameter count even when `rows` is empty.

`executemany` requires borrowed `TEXT` and `BLOB` bytes to stay valid until SQLite rebinds that slot, clears the bindings or finalizes the statement. [Resetting a statement](https://www.sqlite.org/c3ref/reset.html) retains the bindings. `std::vector`, `std::array` and built-in array batches reuse bindings across rows with a full rebind per row and clear bindings at the end. Other ranges release bindings before advancing the iterator to support iterators yielding temporary rows, while views in each row must still reference valid memory during execution.

`db.transaction()` requires an lvalue `Connection`. It locks the connection mutex, runs `BEGIN IMMEDIATE`, and returns a non-copyable `sqlite::Connection::Transaction` guard. Call `tx.commit()` to save changes or `tx.rollback()` to abort early. The destructor attempts rollback if the transaction remains open. Use the guard on the thread that created it. Starting a second manual `transaction()` on the same connection, or calling `commit()` or `rollback()` on a finished guard, throws `SQLITE_MISUSE`.

`db.execute_transaction<Columns...>(sql, args...)` and `db.executemany(sql, rows)` run atomically. Outside an active transaction they execute `BEGIN IMMEDIATE` and `COMMIT`. Inside an active transaction they use an internal `SAVEPOINT`. A failed operation rolls back to this savepoint if SQLite keeps the outer transaction open. Keep transaction control SQL out of managed transactions. See [examples/transactions.cpp](../examples/transactions.cpp) for transaction and savepoint examples.

```cpp
#include <utility>
#include <vector>

std::vector<std::pair<std::string, int>> restock = {{"bolt", 10}, {"nut", 25}};
db.executemany("INSERT INTO items (name, qty) VALUES (?, ?)", restock);
db.executemany<std::string, int>(
    "INSERT INTO items (name, qty) VALUES (?, ?)", {{"washer", 50}, {"screw", 80}});

auto tx = db.transaction();
auto updated = db.execute_transaction<int>(
    "UPDATE items SET qty = qty + ? WHERE name = ? RETURNING qty", 5, "bolt");
tx.commit();
```

An active `Transaction` holds the recursive mutex on `db` until `commit()`, `rollback()`, or destruction. Other threads sharing `db` wait until the transaction ends. The owning thread can continue running statements on `db`, including inside `for_each` callbacks. The `Connection` must outlive every `Transaction` created from it.

### Recovering from an Automatic Rollback

Statements such as `INSERT OR ROLLBACK` can cause SQLite to roll back the entire transaction, even inside a savepoint. The original operation throws `sqlite::SqliteError` with the underlying error code. If a guard still holds the connection after SQLite returns to autocommit mode, further statements, new transactions, and `commit()` fail with primary code `SQLITE_ABORT` and extended code `SQLITE_ABORT_ROLLBACK`. This prevents a later write from committing outside the transaction.

If a `for_each` callback catches the original error and leaves the guard open, `for_each` stops as soon as the callback returns. It reports `SQLITE_ABORT_ROLLBACK` even on the last row. Call `rollback()` on the affected guard or let it leave scope before using the connection again.

```cpp
{
    auto guard = db.transaction();
    try {
        // Item 1 already exists. The conflict also rolls back the outer transaction.
        db.execute_transaction(
            "INSERT OR ROLLBACK INTO items (id, name, qty) VALUES (?, ?, ?)",
            1, "duplicate", 1);
    } catch (const sqlite::SqliteError& err) {
        if (err.code() != SQLITE_CONSTRAINT) throw;
        guard.rollback();
    }
}
```

If a deferred foreign key check fails at `commit()` and SQLite keeps the transaction open, you can repair the rows and retry `commit()`.

## Diagnostics and Error Codes

Database and validation failures throw `sqlite::SqliteError`, derived from `std::runtime_error`. Callback exceptions propagate unchanged. `err.code()` returns the primary 8-bit SQLite result code (`SQLITE_CONSTRAINT`, `SQLITE_MISMATCH`, `SQLITE_MISUSE`, `SQLITE_RANGE`, and others). `err.extended_code()` returns the full extended code such as `SQLITE_CONSTRAINT_UNIQUE`.

SQL errors include a numeric code and up to 160 bytes of SQL. Statement, batch row, parameter and column positions start at 1 when present. The wrapper keeps placeholders intact. SQL literals and messages from SQLite may still contain sensitive information.

```cpp
try {
    db.execute<std::string>("SELECT note FROM items WHERE name = ?", "wrench");
} catch (const sqlite::SqliteError& err) {
    int primary = err.code();           // SQLITE_MISMATCH (20)
    int extended = err.extended_code(); // Extended SQLite result code
    const char* msg = err.what();
    // "SQLite 20, statement 1: read column 1 (note): expected TEXT or BLOB, got NULL. Use std::optional<T> for nullable columns [SELECT note FROM items WHERE name = ?]"
    (void)primary;
    (void)extended;
    (void)msg;
}
```

## Migrating from v0.2.0

- Update CMake to `find_package(sqlite.hpp 0.3 CONFIG REQUIRED)`. The package uses `SameMinorVersion` compatibility. See the [build guide](build.md).
- Existing queries keep their result checks. Use [prepared statements](#prepared-statements) for repeated calls. Opt in to [unchecked reads](#unchecked-reads) only when you can guarantee result types, nullability and integer ranges.
- The connection now honors an explicit `SQLITE_OPEN_NOMUTEX`. Passing both mutex flags throws `SQLITE_MISUSE`. The default remains `SQLITE_OPEN_FULLMUTEX`.

## Migrating from v0.1.0

- Follow the [v0.2.0 migration steps](#migrating-from-v020) above when upgrading directly to v0.3.0.
- Remove assignments and checks on untyped `db.execute`, `db.execute_transaction`, and legacy `db.execute_transcation` calls. In v0.1.0 these calls returned an always-empty `std::vector<std::tuple<>>`. They now return `void` and still discard rows and run to completion or error.
- Pass column types to collect `std::vector<std::tuple<Columns...>>`, or stream rows with `db.for_each<Columns...>`.
- Call `tx.rollback()` or leave the guard's scope after an automatic rollback. Until then, new statements, new transactions, and `commit()` fail with `SQLITE_ABORT_ROLLBACK`.
- If you parse diagnostics for SQL with embedded NUL bytes, expect a zero-based byte offset in place of the SQL preview.

```cpp
// v0.1.0 allowed auto old = db.execute("DELETE FROM items WHERE qty = ?", 0);
db.execute("DELETE FROM items WHERE qty = ?", 0);

auto ids = db.execute<std::int64_t>("SELECT id FROM items WHERE qty = ?", 0);
std::cout << ids.size() << '\n'; // 0
```

## Migrating from the [original Gist](https://gist.github.com/lzqlzzq/26f0289120a975706479dddc96fe96b1)

- String parameters (`std::string`, `std::string_view`, C strings, and `char[N]`) now bind as UTF-8 `TEXT`. The original Gist bound strings as `BLOB`, which bypassed SQLite text affinity and collations. Reading `std::string` or `std::string_view` accepts both `TEXT` and legacy `BLOB` columns as raw bytes so existing databases remain readable. Use `sqlite::as_blob(key)` to match a key stored as a BLOB.
- Prefer `auto tx = db.transaction()` followed by `tx.commit()`. The legacy `getTranscationGuard()` auto-commits inside a `noexcept(false)` destructor when no exception is unwinding, which hides the commit call site when `COMMIT` fails.
- The legacy misspelt APIs `db.execute_transcation(...)`, `sqlite::Connection::TranscationGuard`, and `db.getTranscationGuard()` remain available for source compatibility.
