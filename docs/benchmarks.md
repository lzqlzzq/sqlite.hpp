# Benchmarks

The [benchmark](../benchmarks/benchmark.cpp) compares single-header `sqlite.hpp` v0.2.0 with the direct SQLite C API in one optimized C++17 binary linked against SQLite 3.45.1. Tests ran on Linux x86-64 (Intel Xeon E5-2650 v4, GCC 13.3.0, `-O3 -DNDEBUG`) pinned to one logical CPU (`taskset -c 10`) on a shared host.

The reported measurements used 20 paired rounds per workload and size in fresh processes, alternating native-first and `hpp`-first order on an in-memory full-mutex connection. An identical in-memory fixture stores rows with a 64-bit integer `id`, 32-byte `TEXT`, and 128-byte binary `BLOB`. Timing excludes input generation, schema creation, database seeding for reads, and the lookup shuffle. It includes statement preparation, binding, stepping, result construction, and the entire transaction for `insert`. Runs verify row count, lengths, and a digest over IDs and sampled bytes.

## Workloads

Native code assumes the known schema, checks SQLite return codes, and rebinds every slot after reset. `sqlite.hpp` checks types, caches statements, and clears bindings.

| Workload | `sqlite.hpp` | Direct C API | Verification |
| --- | --- | --- | --- |
| `insert` | `executemany` in one `BEGIN IMMEDIATE` / `COMMIT` transaction | One prepared loop (`SQLITE_STATIC`) in `BEGIN IMMEDIATE` / `COMMIT` | Read-back outside timer |
| `lookup` | Cached `for_each` over shuffled primary keys (`mt19937` seed 42, once per ID) | One reused prepared statement over the same shuffled keys | Digest in loop |
| `stream` | Ordered `for_each` scan borrowing two `string_view` columns | Ordered scan using direct column views | Digest in loop |
| `collect` | `execute` returning a `vector` of tuples with two owned `string` values | Unreserved `vector` of the same tuple type with two owned `string` values | Digest after timer |

## Results

Times show median elapsed nanoseconds per row. Memory columns show median peaks. Paired change is the median of paired `(hpp / native - 1)`, where positive values mean more time. The interquartile range (IQR) shows the middle half of those changes. See raw records for [10,000 rows](../benchmarks/results/10000.csv) and [100,000 rows](../benchmarks/results/100000.csv).

### 100,000 Rows

| Workload | Native ns/row | `hpp` ns/row | Paired change | IQR | Native RSS MiB | `hpp` RSS MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `insert` | 750.80 | 801.86 | +7.3% | 5.1%–8.6% | 27.02 | 27.00 |
| `lookup` | 1085.16 | 1225.36 | +12.9% | 12.7%–16.0% | 27.02 | 27.00 |
| `stream` | 222.61 | 283.98 | +27.6% | 26.2%–28.5% | 27.00 | 27.01 |
| `collect` | 522.00 | 588.15 | +12.6% | 10.5%–13.2% | 52.16 | 52.18 |

### 10,000 Rows

| Workload | Native ns/row | `hpp` ns/row | Paired change | IQR | Native RSS MiB | `hpp` RSS MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `insert` | 682.26 | 730.01 | +7.2% | 6.0%–9.0% | 7.09 | 7.09 |
| `lookup` | 917.12 | 1060.74 | +15.7% | 15.2%–16.6% | 7.12 | 7.11 |
| `stream` | 217.81 | 280.99 | +28.7% | 27.0%–29.7% | 7.08 | 7.08 |
| `collect` | 469.55 | 534.24 | +13.9% | 12.5%–14.6% | 9.61 | 9.61 |

## Analysis and Limits

At 100,000 rows, `stream` shows the largest relative difference (+27.6%). The two medians differ by 61 ns/row. `lookup` has the largest absolute difference at 140 ns/row. These timings measure the complete operations and cannot isolate individual wrapper costs.

Peak RSS (Linux `VmHWM` through the measured operation) covers setup, inputs, the database, and C++ allocations. The two median peaks differ by at most 24 KiB for the same workload. Such small differences can reflect measurement noise. Holding all 100,000 rows in `collect` raises peak RSS by about 25 MiB for either API. Prefer `for_each` when you can process each row immediately.

The benchmark resets `sqlite3_memory_highwater` before timing. Its peak includes live SQLite allocations from setup and excludes C++ containers. Do not add it to RSS. In all 160 pairs, the SQLite peak for `hpp` was 2,352 bytes higher. The same difference was already present in `sqlite_base_bytes` before timing.

These tests exclude file I/O, durable commits, contention, and downstream application work. The runner reports `n/a` for RSS outside Linux and for SQLite memory when SQLite disables its counters.

## How to Reproduce

Build and run from the repository root. The [runner](../benchmarks/run.py) uses the Python 3.8+ standard library. On Linux, prefix each Python command with `taskset -c 10` to use the same CPU affinity if CPU 10 is available.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSQLITE_HPP_BUILD_BENCHMARKS=ON
cmake --build build --target sqlite_hpp_benchmark
python3 benchmarks/run.py build/benchmarks/sqlite_hpp_benchmark --rows 100000 --rounds 20 --csv build/100000.csv
python3 benchmarks/run.py build/benchmarks/sqlite_hpp_benchmark --rows 10000 --rounds 20 --csv build/10000.csv
```

To run one sample without Python, select `native` or `hpp`, the workload, and the row count.

```sh
build/benchmarks/sqlite_hpp_benchmark native lookup 100000
build/benchmarks/sqlite_hpp_benchmark hpp lookup 100000
```

The CSV includes `sqlite_base_bytes`, `sqlite_peak_bytes`, `peak_rss_kib`, `elapsed_ns`, and `digest`. A missing RSS measurement appears as `-1`. Disabled SQLite counters return `0`.
