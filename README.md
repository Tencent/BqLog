# BqLog benchmark (updated 2026-12-17)

Cross-library logging benchmark for **BqLog 2.8.5**: the code, the runner scripts and the raw data behind [docs/BENCHMARK.md](https://github.com/Tencent/BqLog/blob/develop/docs/BENCHMARK.md) ([简体中文](https://github.com/Tencent/BqLog/blob/develop/docs/BENCHMARK_CHS.md)). The macOS, Windows and WSL2 Linux results were refreshed on 2026-12-17 with the latest library versions. Benchmarks of other versions: [index on the `benchmark` branch](https://github.com/Tencent/BqLog/tree/benchmark).

Third-party libraries are fetched at build time and are not part of this repository; their licenses are listed in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

## What it measures

1. **Throughput** (`bench_<lib>`): 1, 2, 4, 6, 8 and 10 threads, 2,000,000 entries per thread, timed until everything is on disk, with the CPU time of the whole process and its peak memory. Fixed size buffers that block when full for every library, plus a group with growing buffers (BqLog `expand`, quill's default unbounded queue).
2. **Latency on the logging thread** (`bench_latency_<lib>`, one source `bench_latency.cpp` for every library): every thread writes batches of 20 calls with a 2000-2200 us busy wait between them, each batch timed with a serialized hardware counter; p50 / p99 / p99.9 / mean per call, next to the consumer CPU and peak memory.

BqLog C++ is built in both its normal mode (`log.info`) and its fast mode (`BQ_LOG_FAST_INFO`).

## Library versions

| Library | Version | Configuration |
|---|---|---|
| BqLog | 2.8.5 (built from the main repository's `src/` at `b0de29e8`) | default configuration |
| quill | v14.1.0 | `BoundedBlocking` 64 KiB per thread; `UnboundedBlocking` in the growing group |
| fmtlog | v2.3.0 | `FMTLOG_BLOCK=1` (its default drops entries when the queue is full) |
| spdlog | v1.17.0 | async, 8192 slots, blocking overflow policy |
| glog | v0.7.1 | synchronous by design |
| Log4j2 | 2.26.1 + Disruptor 4.0.0 | AsyncLogger, throughput only |

## How to run

`benchmark/cross` builds BqLog from the main repository's `src/` and `CMake_utils.txt`, so put this branch's `benchmark/` directory into a checkout of [develop](https://github.com/Tencent/BqLog/tree/develop) at commit `b0de29e8` first:

```
git clone -b develop https://github.com/Tencent/BqLog.git
cd BqLog
git checkout b0de29e8
git fetch origin benchmarks/2.6.0
git checkout origin/benchmarks/2.6.0 -- benchmark README.md THIRD_PARTY_LICENSES.md
```

Build (third-party libraries come from CMake FetchContent; offline, point `-DFETCHCONTENT_SOURCE_DIR_QUILL=` and friends at local clones):

```
# Linux / macOS ("mac" on macOS)
cmake -S benchmark/cross -B benchmark/cross/build -DTARGET_PLATFORM=linux -DCMAKE_BUILD_TYPE=Release
cmake --build benchmark/cross/build -j --target bench_bqlog bench_quill bench_fmtlog bench_spdlog bench_glog \
    bench_latency_bqlog_fast bench_latency_bqlog_normal bench_latency_quill bench_latency_fmtlog bench_latency_spdlog

# Windows (MSVC)
cmake -S benchmark/cross -B benchmark/cross/build -DTARGET_PLATFORM=win64
cmake --build benchmark/cross/build --config Release
```

Run on AC power with nothing else busy. Results go to `$RUN_DIR` (default `benchmark/cross/run`).

```
# Linux / macOS: throughput, 3 rounds for the libraries compared closely, 1 round for the slow ones
export RUN_DIR=$PWD/benchmark/cross/run THREADS="1 2 4 6 8 10"
for r in 1 2 3; do for lib in bqlog quill fmtlog; do ./benchmark/cross/run_benchmark.sh $lib; done; done
THREADS="1 2 4 6" ./benchmark/cross/run_benchmark.sh spdlog
THREADS="1 2 4 6" ./benchmark/cross/run_benchmark.sh glog
./benchmark/cross/log4j/fetch_deps.sh && ./benchmark/cross/log4j/run_benchmark.sh
# latency on the logging thread: 5 interleaved rounds, 1 and 4 threads
./benchmark/cross/run_latency.sh 5 1 4

# Windows
powershell -File benchmark/cross/run_benchmark.ps1 -Lib bqlog
powershell -File benchmark/cross/log4j/fetch_deps.ps1; powershell -File benchmark/cross/log4j/run_benchmark.ps1
powershell -File benchmark/cross/run_latency.ps1 -Rounds 5 -Threads 1,4
```

A full run on an Apple M4 Pro takes about 20 minutes. Then turn the CSV files into the tables and charts of the docs (medians of the rounds):

```
python3 benchmark/cross/make_tables.py benchmark/cross/run en          # tables, "chs" for Chinese
python3 benchmark/cross/make_tables.py benchmark/cross/run en charts   # Mermaid charts
```

## Results

`benchmark/cross/results_mac/`: Mac mini, Apple M4 Pro (8 performance + 4 efficiency cores), 64 GB, macOS 27.2.1, Apple clang 21 Release arm64, OpenJDK 23.0.2, 2026-12-17, BqLog 2.8.5 built from `develop` (`b0de29e8`), quill v14.1.0, fmtlog v2.3.0, spdlog v1.17.0, glog v0.7.1, Log4j2 2.26.1 + Disruptor 4.0.0.

- `results.csv`: throughput, every round (`lib,test,threads,ms,cpu_ms,peak_mb`)
- `latency.csv`: latency on the logging thread, every round
- `filesizes.txt`: output file sizes of the 1-thread run

`benchmark/cross/results_win/`: AMD Ryzen 9 9950X (16 cores / 32 threads), 96 GB, Windows 11 Pro 24H2 (10.0.26100), MSVC 19.52 (Visual Studio 2026) Release x64, OpenJDK 25.0.2, 2026-12-18, BqLog 2.8.5 built from `develop` (`755357c2`), quill v14.1.0, fmtlog v2.3.0, spdlog v1.17.0, glog v0.7.1, Log4j2 2.26.1 + Disruptor 4.0.0. Same files as above.

`benchmark/cross/results_linux/`: latency only (`latency.csv`). AMD Ryzen 9 9950X, WSL2 with all 32 logical processors, 62 GB, Ubuntu 24.04 (Linux 6.6), GCC 13.3.0 Release x64, 2026-12-18, BqLog 2.8.5 from `develop` (`755357c2`) and quill v14.1.0. There are no Linux throughput results: on the virtual machines we tried (a cloud VM and WSL2) the disk scheduling is out of our control and the same test varied by up to 2 times between rounds. The Linux throughput test cases and `run_benchmark.sh` are here; with a physical Linux machine you can run them and compare.
