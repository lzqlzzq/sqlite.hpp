# Building and Consuming sqlite.hpp

`sqlite.hpp` ships as a standalone C++17 header at [include/sqlite.hpp](../include/sqlite.hpp). See the [README](../README.md) and the [usage guide](guide.md) for `<sqlite.hpp>` and `sqlite::Connection`.

## Prerequisites

You need a C++17 compiler, system thread support, and SQLite 3.8.7 or newer with development headers and thread support. CMake 3.15 or newer is optional and builds the examples, tests, and install package. The tests require no third-party test framework. On Debian or Ubuntu, install `libsqlite3-dev`.

```sh
sudo apt-get update
sudo apt-get install -y libsqlite3-dev
```

## Using the Release Header

Download and verify the v0.2.0 single header on Linux when building directly with a compiler.

```sh
curl -fL -O https://github.com/lzqlzzq/sqlite.hpp/releases/download/v0.2.0/sqlite.hpp
curl -fL -O https://github.com/lzqlzzq/sqlite.hpp/releases/download/v0.2.0/SHA256SUMS
sha256sum -c SHA256SUMS
```

Place the verified `sqlite.hpp` file in an include directory on your compiler search path and include `<sqlite.hpp>`. Compile with `-std=c++17` and link SQLite with thread support using `-lsqlite3 -pthread`.

## Direct Header Compilation

Compile directly against `include/` from a checkout. Add `-I` and `-L` flags when SQLite resides in a custom prefix.

```sh
c++ -std=c++17 -Iinclude examples/quickstart.cpp -lsqlite3 -pthread -o quickstart
./quickstart
```

## CMake Build and Options

Configure and build from the checkout root. Add `-DCMAKE_PREFIX_PATH=/path/to/sqlite` when SQLite lives under a custom prefix.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Option defaults depend on whether `sqlite.hpp` is the top-level CMake project or a subproject. Top-level builds also set `CMAKE_CXX_EXTENSIONS` to `OFF`.

- `SQLITE_HPP_BUILD_EXAMPLES` builds [examples/quickstart.cpp](../examples/quickstart.cpp), [examples/streaming.cpp](../examples/streaming.cpp), [examples/prepared.cpp](../examples/prepared.cpp), and [examples/transactions.cpp](../examples/transactions.cpp) (`ON` at top level, `OFF` in a subproject).
- `SQLITE_HPP_BUILD_BENCHMARKS` (`OFF` by default) is optional in all builds and compiles `sqlite_hpp_benchmark` as documented in the [benchmark guide](benchmarks.md).
- `SQLITE_HPP_INSTALL` enables header and CMake package installation (`ON` at top level, `OFF` in a subproject).
- `BUILD_TESTING` comes from `CTest` (`ON` by default) and adds `tests/` only when `sqlite.hpp` is the top-level project.

With multi-config generators such as Ninja Multi-Config or Visual Studio, omit `CMAKE_BUILD_TYPE` at configure time. Pass `--config Release` to `cmake --build` and `cmake --install`, pass `-C Release` to `ctest`, and run binaries from their per-config subdirectory.

## Running Examples and Tests

Run the example executables from the build tree, and run `ctest` from inside `build` for CMake 3.15 compatibility.

```sh
./build/examples/sqlite_hpp_quickstart
./build/examples/sqlite_hpp_streaming
./build/examples/sqlite_hpp_transactions
./build/examples/sqlite_hpp_prepared
(cd build && ctest --output-on-failure)
```

The `ctest` run covers runtime suites, example executables when `SQLITE_HPP_BUILD_EXAMPLES` is `ON`, compile-failure diagnostics, and an optional Linux zero-copy probe.

- Diagnostic tests (`diagnostic.*`) run `cmake --build` against `EXCLUDE_FROM_ALL` targets under `tests/invalid/`. Compilation is intended to fail, and each test passes only when compiler output matches the expected diagnostic pattern.
- The `zero_copy` test is added only on Linux with GCC or Clang. It uses `LINKER:--wrap` on `sqlite3_bind_text64`, `sqlite3_bind_blob64`, `sqlite3_column_text`, and `sqlite3_column_blob`, so it requires a linker supporting `--wrap` and uninlined calls across the SQLite library boundary.

## Sanitizer Builds

With GCC or Clang, configure a separate build directory to run tests under AddressSanitizer and UndefinedBehaviorSanitizer.

```sh
cmake -S . -B build-san -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake --build build-san
(cd build-san && ctest --output-on-failure)
```

## Installing and find_package

Install the header and relocatable CMake config files to a local or system prefix.

```sh
cmake --install build --prefix "$PWD/install"
```

The CMake package declares version `0.2.0` with `SameMinorVersion` compatibility. CMake matches `0.2` requests within the `0.2` minor series and excludes `0.1` requests. Update `find_package` from `0.1` to `0.2` when migrating an existing project from v0.1.0.

```cmake
cmake_minimum_required(VERSION 3.15)
project(app LANGUAGES CXX)
find_package(sqlite.hpp 0.2 CONFIG REQUIRED)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE sqlite.hpp::sqlite.hpp)
```

The installed package config rediscovers `SQLite3` (3.8.7 or newer) and `Threads` via `find_dependency`. Pass the install prefix in `CMAKE_PREFIX_PATH`, and include any custom SQLite prefix in that list as well.

```sh
cmake -S path/to/app -B build-app -DCMAKE_PREFIX_PATH="$PWD/install;/opt/sqlite"
cmake --build build-app
```

## Consuming via add_subdirectory

Include a vendored or fetched checkout directly in your build. Subproject defaults disable install rules, examples, and tests.

```cmake
add_subdirectory(external/sqlite.hpp)
target_link_libraries(app PRIVATE sqlite.hpp::sqlite.hpp)
```

## Consumer Smoke Test

Build [tests/consumer/CMakeLists.txt](../tests/consumer/CMakeLists.txt) in separate build directories to verify both `find_package` and `add_subdirectory` consumption.

```sh
cmake -S tests/consumer -B build-consumer-pkg -DCMAKE_PREFIX_PATH="$PWD/install"
cmake --build build-consumer-pkg
(cd build-consumer-pkg && ctest --output-on-failure)

cmake -S tests/consumer -B build-consumer-sub -DSQLITE_HPP_SOURCE_DIR="$PWD"
cmake --build build-consumer-sub
(cd build-consumer-sub && ctest --output-on-failure)
```
