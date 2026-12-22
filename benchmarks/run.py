"""Run paired sqlite.hpp and native SQLite samples in fresh processes."""

import argparse
import csv
import subprocess
import sys
from pathlib import Path
from statistics import median

WORKLOADS = (
    "insert", "lookup", "prepared", "prepared_unchecked",
    "stream", "stream_unchecked", "collect",
)


def sample(executable, api, workload, rows, mutex):
    command = [executable, api, workload, str(rows), mutex]
    output = subprocess.check_output(command, text=True)
    (record,) = csv.DictReader(output.splitlines())
    actual = (record["api"], record["workload"], int(record["rows"]), record["mutex"])
    if actual != (api, workload, rows, mutex):
        raise ValueError(f"Unexpected result from {command}")
    return record


def summarize(samples, rows):
    print(f"SQLite {samples[0]['sqlite_version']}, {samples[0]['mutex']}, {rows:,} rows per sample")
    print("| Workload | Native ns/row | hpp ns/row | Paired time change | "
          "Native RSS MiB | hpp RSS MiB | Native SQLite KiB | hpp SQLite KiB |")
    print("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for workload in WORKLOADS:
        group = [r for r in samples if r["workload"] == workload]
        native = [r for r in group if r["api"] == "native"]
        hpp = [r for r in group if r["api"] == "hpp"]

        def metric(records, key, scale):
            values = [int(r[key]) for r in records]
            return f"{median(values) / scale:.2f}" if min(values) > 0 else "n/a"

        change = median(int(b["elapsed_ns"]) / int(a["elapsed_ns"]) - 1 for a, b in zip(native, hpp))
        times = [metric(r, "elapsed_ns", rows) for r in (native, hpp)]
        rss = [metric(r, "peak_rss_kib", 1024) for r in (native, hpp)]
        sqlite = [metric(r, "sqlite_peak_bytes", 1024) for r in (native, hpp)]
        print("| " + " | ".join([workload, *times, f"{change:+.1%}", *rss, *sqlite]) + " |")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--rows", type=int, default=100_000)
    parser.add_argument("--rounds", type=int, default=10)
    parser.add_argument("--mutex", choices=("fullmutex", "nomutex"), default="fullmutex")
    parser.add_argument("--csv", type=Path, help="save the individual samples")
    args = parser.parse_args()
    if args.rows < 1 or args.rounds < 1:
        parser.error("--rows and --rounds must be positive")
    executable = args.executable.resolve(strict=True)

    samples = []
    for i in range(args.rounds):
        order = ("native", "hpp") if i % 2 == 0 else ("hpp", "native")
        for workload in WORKLOADS:
            pair = [sample(executable, api, workload, args.rows, args.mutex) for api in order]
            if pair[0]["digest"] != pair[1]["digest"]:
                sys.exit(f"{workload} digests differ in round {i + 1}")
            samples.extend({"round": i + 1, **r} for r in pair)

    if args.csv:
        with args.csv.open("w", newline="") as output:
            writer = csv.DictWriter(output, fieldnames=samples[0], lineterminator="\n")
            writer.writeheader()
            writer.writerows(samples)
    summarize(samples, args.rows)


if __name__ == "__main__":
    main()
