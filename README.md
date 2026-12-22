# sqlite.hpp

sqlite.hpp is a header-only C++17 wrapper for SQLite.
Include `<sqlite.hpp>` from
[include/sqlite.hpp](include/sqlite.hpp) and open a
database with `sqlite::Connection`.

## Requirements

- A C++17 compiler
- SQLite 3.8.7 or newer with development headers and thread support
- CMake 3.15 or newer when building tests, examples, or the CMake package

## Quick start

The program in [examples/quickstart.cpp](examples/quickstart.cpp) opens an
in-memory database, inserts a row, and reads typed results.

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

Use `db.execute(sql, args...)` to run statements or scripts. It discards any
result rows and returns `void`. Use `db.execute<Columns...>(sql, args...)` to
collect owned rows in a `std::vector<std::tuple<Columns...>>`. Use
`db.for_each<Columns...>(sql, callback, args...)` to stream rows one at a time
to a callback.

If you assign the result of an untyped call in v0.1.0, see the
[migration guide](docs/guide.md#migrating-from-v010).

Pass a plain `std::string_view` argument to write `TEXT` values. Use
`sqlite::as_blob(view)` to borrow the same bytes as a `BLOB`. Keep all input SQL
strings and bound buffers alive and unchanged until the call completes. In
`for_each` callbacks, `std::string_view` reads both `TEXT` and `BLOB` columns.
Copy any data you need to keep after the callback returns.

## CMake

Configure, build, run the test suite, and install from a checkout.

```sh
cmake -S . -B build
cmake --build build
(cd build && ctest --output-on-failure)
cmake --install build --prefix "$PWD/install"
```

Pass the absolute path to `install` in `CMAKE_PREFIX_PATH` when configuring your application.
Find and link the installed package in your `CMakeLists.txt`.

```cmake
find_package(sqlite.hpp 0.1 CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE sqlite.hpp::sqlite.hpp)
```

## Documentation and examples

- [docs/guide.md](docs/guide.md) covers connections, queries, batch execution, transactions, and errors.
- [docs/build.md](docs/build.md) covers header-only setup, CMake options, testing, and installation.
- [examples/quickstart.cpp](examples/quickstart.cpp) shows table creation, parameter binding, and typed queries.
- [examples/streaming.cpp](examples/streaming.cpp) shows `executemany`, optional values, and borrowed views in `for_each`.
- [examples/transactions.cpp](examples/transactions.cpp) shows transactions, batch savepoint rollback, and constraint errors.
