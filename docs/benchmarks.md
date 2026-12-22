# Benchmarks

The [benchmark](../benchmarks/benchmark.cpp) compares the current `sqlite.hpp` header with the direct SQLite C API in one optimized C++17 binary linked against SQLite 3.45.1. Tests ran on Linux x86-64 (Intel Xeon E5-2650 v4, GCC 13.3.0, `-O3 -DNDEBUG`) pinned to one logical CPU (`taskset -c 10`) on a shared host.

The reported measurements used 20 paired rounds per workload and mutex mode, alternating native-first and `hpp`-first order. Each process used a fresh in-memory database with 100,000 rows. Each pair requested the same SQLite mutex mode. The wrapper kept its own connection lock in both modes. An identical in-memory fixture stores rows with a 64-bit integer `id`, 32-byte `TEXT`, and 128-byte binary `BLOB`. Timing excludes input generation, schema creation, database seeding for reads, and the lookup shuffle. It includes statement preparation, binding, stepping, result construction, and the entire transaction for `insert`. Runs verify row count, lengths, and a digest over IDs and sampled bytes.

## Workloads

Native code assumes the known schema, checks SQLite return codes, and rebinds every slot after reset. The wrapper checks types by default. The [unchecked](guide.md#unchecked-reads) cases use the same type guarantees as the native code.

| Workload | `sqlite.hpp` | Direct C API | Verification |
| --- | --- | --- | --- |
| `insert` | `executemany` in one `BEGIN IMMEDIATE` / `COMMIT` transaction | One prepared loop (`SQLITE_STATIC`) in `BEGIN IMMEDIATE` / `COMMIT` | Read-back outside timer |
| `lookup` | Cached `for_each` over shuffled primary keys (`mt19937` seed 42, once per ID) | One reused prepared statement over the same shuffled keys | Digest in loop |
| `prepared` | Reuse one [prepared statement](guide.md#prepared-statements) for the same lookups | Same as `lookup` | Digest in loop |
| `prepared_unchecked` | Same as `prepared` with `sqlite::unchecked` and a `BlobView` for the payload | Same as `lookup` | Digest in loop |
| `stream` | Ordered `for_each` scan borrowing two `string_view` columns | Ordered scan using direct column views | Digest in loop |
| `stream_unchecked` | Same as `stream` with `sqlite::unchecked` and a `BlobView` for the payload | Same as `stream` | Digest in loop |
| `collect` | `execute` returning a `vector` of tuples with two owned `string` values | Unreserved `vector` of the same tuple type with two owned `string` values | Digest after timer |

## Results

Times show median elapsed nanoseconds per row. Memory columns show median peaks. Paired change is the median of paired `(hpp / native - 1)`, where positive values mean more time. The interquartile range (IQR) shows the middle half of those changes.

### SQLITE_OPEN_FULLMUTEX

[Individual samples](../benchmarks/results/100000-fullmutex.csv)

| Workload | Native ns/row | `hpp` ns/row | Paired change | IQR | Native RSS MiB | `hpp` RSS MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `insert` | 751.57 | 754.68 | +0.6% | -0.9% to 1.2% | 27.01 | 27.01 |
| `lookup` | 1076.71 | 1202.72 | +11.7% | 11.4% to 13.3% | 27.02 | 26.99 |
| `prepared` | 1081.44 | 1152.16 | +6.5% | 5.7% to 7.4% | 27.02 | 27.01 |
| `prepared_unchecked` | 1079.77 | 1099.23 | +2.0% | 0.9% to 2.8% | 27.01 | 27.01 |
| `stream` | 224.81 | 276.43 | +23.3% | 19.7% to 23.8% | 27.01 | 27.02 |
| `stream_unchecked` | 224.04 | 221.04 | -1.5% | -2.0% to -0.7% | 27.01 | 27.01 |
| `collect` | 522.20 | 576.59 | +10.1% | 9.3% to 11.8% | 52.18 | 52.17 |

### SQLITE_OPEN_NOMUTEX

[Individual samples](../benchmarks/results/100000-nomutex.csv)

| Workload | Native ns/row | `hpp` ns/row | Paired change | IQR | Native RSS MiB | `hpp` RSS MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `insert` | 693.20 | 695.61 | +0.3% | -0.8% to 1.6% | 27.00 | 27.01 |
| `lookup` | 993.53 | 1104.50 | +11.1% | 10.4% to 12.0% | 27.01 | 27.01 |
| `prepared` | 997.18 | 1045.67 | +5.0% | 3.1% to 5.5% | 27.01 | 27.01 |
| `prepared_unchecked` | 994.94 | 1011.87 | +1.7% | 1.3% to 1.9% | 27.03 | 27.01 |
| `stream` | 171.15 | 202.57 | +18.5% | 18.0% to 18.9% | 27.02 | 27.01 |
| `stream_unchecked` | 170.83 | 168.60 | -1.2% | -1.7% to -0.7% | 27.01 | 27.02 |
| `collect` | 464.59 | 497.70 | +7.1% | 6.0% to 7.7% | 52.18 | 52.16 |

## Analysis and Limits

With the default `fullmutex`, the median paired overhead was 0.6% for batch inserts. The interquartile range for inserts included zero in both mutex modes. For primary-key lookups it was 11.7% with the statement cache, 6.5% with explicit preparation and 2.0% with explicit preparation and unchecked reads. The same unchecked lookups took 1.7% longer than native with `nomutex`.

Unchecked reads rely on the caller to guarantee result types. In this run, `stream_unchecked` took 1.5% less time than native with `fullmutex` and 1.2% less with `nomutex`. These differences amount to about 2 to 3 ns per row on a shared host. They do not establish a general speed advantage.

The wrapper's SQLite peak heap was 2,352 bytes higher in every pair. That difference was already present before timing began. Median process peak RSS differed by at most 34 KiB across all cases.

Linux `VmHWM` covers the entire process through the measured operation, including setup, inputs, the database and C++ allocations. Holding 100,000 rows in `collect` raises peak RSS by about 25 MiB for both APIs. Use `for_each` to process each row immediately. The runner resets `sqlite3_memory_highwater` before timing. SQLite's peak includes live allocations from setup and excludes C++ containers. Do not add it to RSS.

These tests exclude file I/O, durable commits, contention, and downstream application work. The runner reports `n/a` for RSS outside Linux and for SQLite memory when SQLite disables its counters.

## Earlier Results

The [v0.2.0 benchmark report](https://github.com/lzqlzzq/sqlite.hpp/blob/8690a47d06f734f62695540e4667e196c618a834/docs/benchmarks.md) covers four workloads on full-mutex connections. Its [10,000-row samples](../benchmarks/results/10000.csv) and [100,000-row samples](../benchmarks/results/100000.csv) come from separate runs.

## How to Reproduce

Build and run from the repository root. The [runner](../benchmarks/run.py) uses the Python 3.8+ standard library. On Linux, prefix each Python command with `taskset -c 10` to use the same CPU affinity if CPU 10 is available.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSQLITE_HPP_BUILD_BENCHMARKS=ON
cmake --build build --target sqlite_hpp_benchmark
python3 benchmarks/run.py build/benchmarks/sqlite_hpp_benchmark --rows 100000 --rounds 20 --mutex fullmutex --csv build/100000-fullmutex.csv
python3 benchmarks/run.py build/benchmarks/sqlite_hpp_benchmark --rows 100000 --rounds 20 --mutex nomutex --csv build/100000-nomutex.csv
```

To run one sample without Python, select `native` or `hpp`, the workload, the row count and optionally the mutex mode (`fullmutex` by default).

```sh
build/benchmarks/sqlite_hpp_benchmark native prepared_unchecked 100000 nomutex
build/benchmarks/sqlite_hpp_benchmark hpp prepared_unchecked 100000 nomutex
```

The CSV includes `mutex`, `sqlite_base_bytes`, `sqlite_peak_bytes`, `peak_rss_kib`, `elapsed_ns`, and `digest`. A missing RSS measurement appears as `-1`. Disabled SQLite counters return `0`.
