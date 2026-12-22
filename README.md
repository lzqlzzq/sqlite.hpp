# sqlite.hpp

sqlite.hpp is a header-only C++17 wrapper for SQLite.
Download [sqlite.hpp](https://github.com/lzqlzzq/sqlite.hpp/releases/download/v0.2.0/sqlite.hpp)
from the v0.2.0 release or use [include/sqlite.hpp](include/sqlite.hpp) from this checkout.
Include `<sqlite.hpp>` and open a database with `sqlite::Connection`.

On `main` after `v0.2.0`, `db.prepare` adds reusable [prepared statements](docs/guide.md#prepared-statements) for repeated execution and row streaming. If you can guarantee column types, nullability, and integer ranges, you can opt in to [`sqlite::unchecked` reads](docs/guide.md#unchecked-reads) across direct, transactional, and prepared queries.

## Requirements

- A C++17 compiler
- SQLite 3.8.7 or newer with development headers and thread support
- CMake 3.15 or newer when building tests, examples, or the CMake package

## Quick start

The program in [examples/quickstart.cpp](examples/quickstart.cpp) opens an in-memory database, inserts a row, and reads typed results.

```cpp
#include <sqlite.hpp>

#include <iostream>
#include <string>

int main() {
    try {
        sqlite::Connection db;
        db.execute("CREATE TABLE notes(id INTEGER PRIMARY KEY, title TEXT NOT NULL)");
        db.execute("INSERT INTO notes(title) VALUES(?)", "First note");

        auto rows =
            db.execute<int, std::string>("SELECT id, title FROM notes WHERE id >= ? ORDER BY id", 1);
        for (const auto& [id, title] : rows) {
            std::cout << id << " " << title << '\n';
        }
    } catch (const sqlite::SqliteError& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
```

Compile and run the sample directly from a repository checkout.

```sh
c++ -std=c++17 examples/quickstart.cpp -Iinclude -lsqlite3 -pthread -o quickstart
./quickstart
```

## Choosing execute or for_each

| Task | Call | Behavior |
| --- | --- | --- |
| Run statements or scripts and discard rows | `db.execute(sql, args...)` | Steps to completion or error and returns `void` |
| Collect owned result rows | `db.execute<Columns...>(sql, args...)` | Returns `std::vector<std::tuple<Columns...>>` |
| Stream rows one at a time | `db.for_each<Columns...>(sql, callback, args...)` | Passes each row to `callback` |

### Buffer lifetimes and BLOB binding

Pass `std::string_view` to bind `TEXT` parameters. Pass `sqlite::as_blob(view)` to borrow bytes as a `BLOB` parameter. Keep the SQL string and all bound input buffers alive and unchanged until the call returns. SQLite may still copy bound bytes internally.

In checked `for_each` callbacks, `std::string_view` reads both `TEXT` and `BLOB` columns, and `sqlite::BlobView` supports strict `BLOB` reads. Copy any data you need to keep before the callback returns and its views expire.

### Upgrading from v0.1.0

Untyped `db.execute`, `db.execute_transaction`, and legacy `db.execute_transcation` calls now return `void`. Remove assignments or checks on untyped calls, or supply result column types to collect owned rows. In CMake, update `find_package` to request `0.2`. See the [migration guide](docs/guide.md#migrating-from-v010).

## CMake

Configure, build, run the test suite, and install from a checkout.

```sh
cmake -S . -B build
cmake --build build
(cd build && ctest --output-on-failure)
cmake --install build --prefix "$PWD/install"
```

Pass the absolute path to `install` in `CMAKE_PREFIX_PATH` when configuring your application. Find and link the installed package in your `CMakeLists.txt`.

```cmake
find_package(sqlite.hpp 0.2 CONFIG REQUIRED)
target_link_libraries(app PRIVATE sqlite.hpp::sqlite.hpp)
```

## Documentation and examples

The [benchmark suite](docs/benchmarks.md) compares `sqlite.hpp` against the direct SQLite C API across paired in-memory insert, lookup, streaming, and collection workloads. Each run measures per-row latency, process peak RSS, and SQLite heap usage in one optimized binary.

- [docs/guide.md](docs/guide.md) covers connections, queries, batch execution, transactions, and errors.
- [docs/build.md](docs/build.md) covers header-only setup, CMake options, testing, and installation.
- [examples/quickstart.cpp](examples/quickstart.cpp) shows table creation, parameter binding, and typed queries.
- [examples/streaming.cpp](examples/streaming.cpp) shows `executemany`, optional values, and borrowed views in `for_each`.
- [examples/prepared.cpp](examples/prepared.cpp) shows how to reuse statements and opt in to unchecked reads.
- [examples/transactions.cpp](examples/transactions.cpp) shows transactions, batch savepoint rollback, and constraint errors.
