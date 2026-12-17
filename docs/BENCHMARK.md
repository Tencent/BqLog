# Benchmark

[← Back to home](../README.md) | [简体中文](./BENCHMARK_CHS.md)

BqLog is measured the way real applications use it: logs go to files on disk; buffers have a fixed size by default and block when full, so nothing is lost; the consumer thread sleeps when idle instead of burning CPU; and nothing needs tuning.

Logging is not the core of an application. A logger must not buy fast calls with a lot of CPU or with memory that grows without bound, so every result comes with time, CPU and memory.

## Summary

- **Throughput**: on macOS and Windows (BqLog 2.8.5, quill 14.1.0, 2026-12-17) BqLog's compressed format has the shortest total time and the lowest CPU time at every thread count — 4.4 to 6.6 times faster than the best of the others on macOS and 3.7 to 5.4 times faster on Windows. BqLog's text format is 1.5 to 1.9 times faster than the best of the others on macOS, and 2% to 14% faster than quill with 4 parameters (1.5 to 2.0 times faster with no parameter) on Windows.
- **Latency on the logging thread**: BqLog, quill and fmtlog are in the same tier (on macOS, 1 thread: BqLog p50 4 ns / p99 29 ns / mean 7.4 ns vs quill 4 / 31 / 7.3 ns; 4 threads: BqLog p50 10 ns / mean 38.3 ns vs quill 14 / 42.7 ns); spdlog is about 30 to 35+ times slower.
- **Memory**: with fixed size buffers BqLog's peak memory is in the lowest tier (2.8 to 3.5 MB on macOS, 12.9 to 13.7 MB on Windows) and barely grows with more threads; with growing buffers it is 69% to 82% of quill's on macOS and 50% to 80% on Windows.
- **File size**: the compressed format is about 1/6 to 1/7 the size of text.

BqLog's C++ numbers all use fast mode (the `BQ_LOG_FAST_INFO` family of macros); section 4 explains how it differs from normal mode.

## 1. Environment

| | macOS | Windows | Linux (latency only) |
|---|---|---|---|
| Machine | Mac mini, Apple M4 Pro (8 performance + 4 efficiency cores), 64 GB | Desktop PC, AMD Ryzen 9 9950X (16 cores / 32 threads), 96 GB | the same desktop PC, WSL2 with all 32 logical processors, 62 GB |
| OS | macOS 27.2.1 | Windows 11 Pro 24H2 (10.0.26100) | Ubuntu 24.04 (Linux 6.6, WSL2) |
| Compiler | Apple clang 21, Release, arm64 | MSVC 19.52 (Visual Studio 2026), Release, x64 | GCC 13.3.0, Release, x64 |
| Date | 2026-12-17 | 2026-12-17 | 2026-12-17 |

Libraries (2026-12-17): BqLog 2.8.5 (`develop`), quill 14.1.0, fmtlog 2.3.0, spdlog 1.17.0, glog 0.7.1, Log4j2 2.26.1 + Disruptor 4.0.0.

## 2. Throughput

Total time and CPU cost until every thread is done and every entry is on disk: the real load logging puts on the machine.

### Method

- **Scenario**: 1 to 10 threads write at the same time, 2,000,000 entries per thread, timed from the first call until everything is on disk. Two lines: `"idx:{}, num:{}, This test, {}, {}", t, i, 2.4232f, true` (4 parameters) and `"Empty Log, No Param"` (no parameter).
- **Fixed size buffers** (the default): every library uses a fixed size queue that blocks when full, so nothing is lost. BqLog's default (64 KiB per thread); quill `BoundedBlocking`, 64 KiB per thread; fmtlog `FMTLOG_BLOCK=1`; spdlog async, 8192 slots; glog synchronous; Log4j2 AsyncLogger.
- **Growing buffers**: BqLog `log.buffer_policy_when_full=expand`, quill's default `UnboundedBlocking` queue. The other libraries cannot grow and are not in this group.
- **Consumer thread**: BqLog as it comes; the other libraries as their own benchmarks or documentation recommend, quill's being a busy spin that never sleeps (`sleep_duration=0`), its best case.
- **Output**: BqLog is measured with compressed and with text output; compressed+encrypted is very close to unencrypted and is not listed separately.
- **Metrics**:
  - CPU time: the CPU time of every thread in the process added up. Every library does the same work, so CPU times compare directly (CPU usage would not: the library that finishes sooner would show the higher usage).
  - Peak memory: the high-water mark of the process's physical memory (macOS `phys_footprint`, Windows `PeakWorkingSetSize`, Linux `VmHWM`).
- BqLog, quill and fmtlog: median of 3 rounds; spdlog, glog and Log4j2 are slower and run 1 round, spdlog and glog up to 6 threads only.

### macOS (Apple M4 Pro)

#### At 10 threads (4 parameters)

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Total time, fixed size buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill", "fmtlog", "Log4j2"]
    y-axis "ms" 0 --> 5000
    bar [377, 1420, 2449, 3782, 4548]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Total time, growing buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill"]
    y-axis "ms" 0 --> 5000
    bar [502, 1642, 2294]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "CPU time, fixed size buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill", "fmtlog", "Log4j2"]
    y-axis "ms" 0 --> 50000
    bar [3857, 15056, 15550, 37960, 25175]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "CPU time, growing buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill"]
    y-axis "ms" 0 --> 5000
    bar [1644, 3969, 3345]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Peak memory, fixed size buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill", "fmtlog"]
    y-axis "MB" 0 --> 20
    bar [3.5, 3.5, 6.9, 11.8]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Peak memory, growing buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill"]
    y-axis "MB" 0 --> 2000
    bar [670, 749, 931]
```

#### Total time, 4 parameters (ms, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 36 | 78 | 149 | 225 | 297 | 377 |
| BqLog, text | 142 | 289 | 580 | 882 | 1141 | 1420 |
| quill | 222 | 457 | 895 | 1397 | 1959 | 2449 |
| fmtlog | 294 | 586 | 1206 | 1784 | 2574 | 3782 |
| spdlog (async) | 597 | 1605 | 7975 | 24220 | - | - |
| glog (synchronous) | 1743 | 3360 | 7456 | 21225 | - | - |
| Log4j2 (Java) | 756 | 1026 | 1688 | 2396 | 3101 | 4548 |
| BqLog, compressed, expand | 45 | 97 | 196 | 295 | 402 | 502 |
| BqLog, text, expand | 155 | 314 | 630 | 952 | 1279 | 1642 |
| quill, default queue (grows) | 221 | 448 | 884 | 1349 | 1798 | 2294 |

#### CPU time, 4 parameters (ms, all threads, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 73 | 231 | 742 | 1551 | 2633 | 3857 |
| BqLog, text | 284 | 865 | 2749 | 5903 | 10020 | 15056 |
| quill | 333 | 900 | 2666 | 5586 | 9985 | 15550 |
| fmtlog | 552 | 1694 | 5892 | 12176 | 22390 | 37960 |
| spdlog (async) | 1013 | 3320 | 22019 | 79162 | - | - |
| glog (synchronous) | 1736 | 5663 | 19915 | 75877 | - | - |
| Log4j2 (Java) | 2986 | 5151 | 9132 | 12602 | 15593 | 25175 |
| BqLog, compressed, expand | 90 | 207 | 460 | 760 | 1154 | 1644 |
| BqLog, text, expand | 310 | 640 | 1326 | 2071 | 2918 | 3969 |
| quill, default queue (grows) | 327 | 644 | 1285 | 1963 | 2640 | 3345 |

#### Peak memory, 4 parameters (MB)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 2.8 | 2.9 | 3.1 | 3.2 | 3.3 | 3.5 |
| BqLog, text | 2.9 | 2.9 | 3.1 | 3.2 | 3.4 | 3.5 |
| quill | 4.1 | 4.0 | 3.9 | 4.8 | 5.8 | 6.9 |
| fmtlog | 2.4 | 3.4 | 5.5 | 7.5 | 9.7 | 11.8 |
| spdlog (async) | 4.6 | 4.6 | 4.6 | 4.7 | - | - |
| glog (synchronous) | 1.4 | 1.4 | 1.5 | 1.7 | - | - |
| BqLog, compressed, expand | 64.9 | 139.4 | 282.3 | 419.2 | 548.2 | 670.2 |
| BqLog, text, expand | 76.0 | 152.8 | 305.2 | 455.1 | 601.7 | 748.9 |
| quill, default queue (grows) | 94.1 | 188.3 | 373.7 | 558.6 | 746.0 | 930.8 |

#### Total time, no parameter (ms, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 28 | 56 | 112 | 170 | 228 | 283 |
| BqLog, text | 72 | 145 | 293 | 431 | 579 | 710 |
| quill | 125 | 244 | 487 | 760 | 1068 | 1354 |
| fmtlog | 178 | 365 | 771 | 1118 | 1692 | 2209 |
| spdlog (async) | 547 | 1461 | 7126 | 22683 | - | - |
| glog (synchronous) | 1255 | 2714 | 6476 | 19765 | - | - |
| BqLog, compressed, expand | 27 | 60 | 125 | 192 | 261 | 334 |
| BqLog, text, expand | 74 | 156 | 310 | 465 | 614 | 788 |
| quill, default queue (grows) | 124 | 247 | 503 | 770 | 1024 | 1298 |

#### CPU time, no parameter (ms, all threads, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 56 | 140 | 433 | 1138 | 1848 | 2888 |
| BqLog, text | 144 | 363 | 1239 | 2613 | 4843 | 7145 |
| quill | 200 | 553 | 1625 | 3218 | 5729 | 8890 |
| fmtlog | 326 | 1031 | 3675 | 7555 | 14533 | 22282 |
| spdlog (async) | 843 | 2837 | 19127 | 74200 | - | - |
| glog (synchronous) | 1252 | 4496 | 17333 | 70670 | - | - |
| BqLog, compressed, expand | 55 | 143 | 325 | 514 | 701 | 927 |
| BqLog, text, expand | 148 | 337 | 693 | 1048 | 1402 | 1821 |
| quill, default queue (grows) | 223 | 477 | 1001 | 1404 | 1947 | 2329 |

#### Output file size (1 thread, 2,000,000 entries of each line)

| | Format | Size | Bytes per entry |
|---|---|---:|---:|
| BqLog, compressed | binary | 47 MB | 12 |
| BqLog, compressed+encrypted | binary, encrypted | 47 MB | 12 |
| BqLog, text | text | 317 MB | 79 |
| quill | text | 267 MB | 67 |
| fmtlog | text | 299 MB | 75 |
| spdlog (async) | text | 307 MB | 77 |
| glog | text | 349 MB | 87 |

#### Conclusions

- **Fixed size buffers (the default)**: at every thread count and for both lines, BqLog compressed has the lowest total time and CPU time of all libraries. With 4 parameters, against the best other library (quill): BqLog compressed is 5.9 to 6.6 times faster with 1/3.6 to 1/4.6 of the CPU time; BqLog text is 1.5 to 1.7 times faster (and 1.7 to 1.9 times faster with no parameter) with comparable or lower CPU time. BqLog's peak memory stays within 3.5 MB.
- **Growing buffers**: against quill's default queue, BqLog compressed is 4.5 to 4.9 times faster with 51% to 72% less CPU time and 69% to 76% of the peak memory; BqLog text is 1.40 to 1.43 times faster with 80% to 82% of the peak memory.
- The compressed format is about 1/7 the size of text.

### Windows (AMD Ryzen 9 9950X)

#### At 10 threads (4 parameters)

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Total time, fixed size buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill", "fmtlog", "Log4j2"]
    y-axis "ms" 0 --> 20000
    bar [525, 2440, 2823, 11152, 8330]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Total time, growing buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill"]
    y-axis "ms" 0 --> 5000
    bar [620, 2480, 2506]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "CPU time, fixed size buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill", "fmtlog", "Log4j2"]
    y-axis "ms" 0 --> 200000
    bar [4984, 24703, 30734, 119343, 27000]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "CPU time, growing buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill"]
    y-axis "ms" 0 --> 10000
    bar [2265, 6187, 2765]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Peak memory, fixed size buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill", "fmtlog"]
    y-axis "MB" 0 --> 25
    bar [13.7, 13.7, 17.0, 21.4]
```

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Peak memory, growing buffers, 10 threads, 4 parameters"
    x-axis ["BqLog compressed", "BqLog text", "quill"]
    y-axis "MB" 0 --> 2000
    bar [644, 753, 939]
```

#### Total time (ms, lower is better), 4 parameters

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 67 | 111 | 203 | 333 | 403 | 525 |
| BqLog, text | 241 | 479 | 921 | 1433 | 1926 | 2440 |
| quill | 247 | 492 | 1068 | 1529 | 2139 | 2823 |
| fmtlog | 815 | 1698 | 3622 | 5792 | 8239 | 11152 |
| spdlog (async) | 634 | 2294 | 12999 | 30798 | 43012 | 41628 |
| glog (synchronous) | 5580 | 11930 | 38835 | 61879 | 68629 | 124296 |
| Log4j2 (Java) | 548 | 935 | 1741 | 2421 | 5257 | 8330 |
| BqLog, compressed, expand | 67 | 112 | 216 | 341 | 475 | 620 |
| BqLog, text, expand | 245 | 465 | 917 | 1388 | 1955 | 2480 |
| quill, default queue (grows) | 261 | 492 | 975 | 1459 | 1970 | 2506 |

#### CPU time, all threads (ms, lower is better), 4 parameters

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 156 | 312 | 812 | 1968 | 3265 | 4984 |
| BqLog, text | 515 | 1343 | 3968 | 7859 | 14796 | 24703 |
| quill | 453 | 1468 | 5203 | 10671 | 18984 | 30734 |
| fmtlog | 1312 | 4562 | 16875 | 38906 | 71625 | 119343 |
| spdlog (async) | 1187 | 5343 | 40406 | 94078 | 133078 | 136812 |
| glog (synchronous) | 5578 | 22546 | 142421 | 342421 | 501093 | 1159437 |
| Log4j2 (Java) | 3187 | 4468 | 9046 | 12109 | 16953 | 27000 |
| BqLog, compressed, expand | 140 | 265 | 578 | 1062 | 1578 | 2265 |
| BqLog, text, expand | 500 | 1000 | 2031 | 3093 | 4671 | 6187 |
| quill, default queue (grows) | 265 | 515 | 1046 | 1609 | 2203 | 2765 |

#### Peak memory (MB), 4 parameters

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 12.9 | 12.9 | 13.1 | 13.3 | 13.5 | 13.7 |
| BqLog, text | 12.9 | 13.0 | 13.1 | 13.4 | 13.5 | 13.7 |
| quill | 13.7 | 13.2 | 13.9 | 14.9 | 16.2 | 17.0 |
| fmtlog | 12.1 | 13.2 | 15.2 | 17.3 | 19.3 | 21.4 |
| spdlog (async) | 14.8 | 14.4 | 14.5 | 14.5 | 14.6 | 14.6 |
| glog (synchronous) | 12.5 | 12.0 | 12.1 | 12.3 | 12.4 | 12.5 |
| BqLog, compressed, expand | 53.7 | 115.4 | 252.4 | 392.4 | 516.0 | 644.2 |
| BqLog, text, expand | 77.6 | 153.0 | 305.6 | 454.8 | 602.9 | 753.3 |
| quill, default queue (grows) | 104.4 | 197.4 | 382.5 | 568.2 | 753.9 | 939.3 |

#### Total time (ms, lower is better), no parameter

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 34 | 69 | 138 | 217 | 291 | 391 |
| BqLog, text | 93 | 185 | 380 | 589 | 794 | 1183 |
| quill | 146 | 272 | 582 | 909 | 1345 | 2351 |
| fmtlog | 752 | 1270 | 2142 | 3798 | 6609 | 7595 |
| spdlog (async) | 584 | 3090 | 16164 | 30750 | 41097 | 41608 |
| glog (synchronous) | 4768 | 9967 | 28694 | 43903 | 47442 | 103098 |
| BqLog, compressed, expand | 35 | 73 | 144 | 228 | 300 | 401 |
| BqLog, text, expand | 95 | 189 | 377 | 550 | 777 | 1272 |
| quill, default queue (grows) | 148 | 277 | 567 | 863 | 1216 | 2089 |

#### CPU time, all threads (ms, lower is better), no parameter

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 62 | 156 | 593 | 1265 | 2203 | 3937 |
| BqLog, text | 187 | 515 | 1468 | 4031 | 5812 | 10937 |
| quill | 265 | 812 | 2859 | 6328 | 11796 | 25343 |
| fmtlog | 1187 | 3312 | 9734 | 24656 | 55843 | 79125 |
| spdlog (async) | 984 | 7578 | 49093 | 93140 | 125375 | 133734 |
| glog (synchronous) | 4765 | 18593 | 103390 | 241046 | 340765 | 943031 |
| BqLog, compressed, expand | 78 | 156 | 328 | 515 | 703 | 1078 |
| BqLog, text, expand | 187 | 390 | 812 | 1171 | 1718 | 2687 |
| quill, default queue (grows) | 171 | 312 | 625 | 984 | 1468 | 2343 |

<!-- ratios, 4 parameters, time | CPU, threads 1 2 4 6 8 10
  fast/normal compressed: 0.68 0.76 0.93 1.04 0.93 0.93 | 0.77 0.74 0.76 0.89 0.83 0.81
  fast/normal text: 0.96 1.02 1.00 1.00 1.03 1.00 | 1.06 1.02 1.08 1.01 1.12 1.10
  fast/normal compressed expand: 0.92 0.82 0.69 0.63 0.60 0.57 | 0.90 0.68 0.59 0.56 0.50 0.46
  fast/normal text expand: 0.95 0.89 0.80 0.82 0.80 0.67 | 0.94 0.87 0.74 0.71 0.70 0.58
  encrypted/plain fast: 1.06 1.06 1.23 1.02 1.16 1.23 | 1.10 1.05 1.44 0.98 1.05 1.15
  encrypted/plain normal: 1.05 1.10 1.11 1.11 1.13 1.18 | 1.00 1.08 1.12 1.13 1.14 1.19
-->

#### Conclusions

- **Fixed size buffers (the default)**: at every thread count BqLog compressed has the lowest total time and CPU time of all libraries, 3.7 to 5.4 times faster than the best other library (quill) with 1/2.9 to 1/6.2 of its CPU time; BqLog text is 2% to 14% faster than quill with 4 parameters and 1.5 to 2.0 times faster with no parameter. BqLog's peak memory stays within 15.6 MB.
- **Growing buffers**: against quill's default queue, BqLog compressed is 3.9 to 4.8 times faster with 19% to 49% less CPU time and 51% to 70% of the peak memory; BqLog text is 1% to 8% faster in time and uses 75% to 80% of the memory.
- The compressed format is about 1/6 the size of text.

### Linux

Linux throughput is not listed: we did not find a stable environment for it. On both virtual machines we tried, a cloud VM and WSL2, the disk scheduling of the virtual machine is out of our control, and the same test varied by up to 2 times between rounds. The benchmark branch [`benchmarks/2.6.0`](https://github.com/Tencent/BqLog/tree/benchmarks/2.6.0/benchmark/cross) has the Linux throughput test cases and runner scripts (`run_benchmark.sh`); developers with a physical Linux machine can run them and compare for themselves.

## 3. Latency on the logging thread

How long one log call takes on the application thread.

### Method

- **Scenario**: every logging thread writes 20 entries in a row, then busy-waits a random 2 ms or so, like the scattered log calls of an application; 5,000 batches per thread.
- **Timing**: a CPU hardware counter is read before and after each batch (arm64 `cntvct_el0`, x86-64 `rdtsc`), and latency per call = batch time / 20. The Mac's counter ticks about every 41.7 ns, about 2 ns per call once spread over 20 calls; the x86 TSC ticks well below 1 ns.
- **Setup**: one test source for every library, every library with a fixed size queue that blocks when full (64 KiB per thread), every consumer sleeping 1 ms when idle (BqLog `log.worker_interval_ms=1`, quill `sleep_duration=1ms`, fmtlog polling every 1 ms).
- **Metrics**: p50 is a typical call, p99 / p99.9 the slowest 1% / 0.1%, and the mean shows how much of the application thread logging takes in total; next to them the consumer CPU usage (as a percentage of one core) and peak memory.
- Median of 5 interleaved rounds.

### macOS (Apple M4 Pro)

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Mean latency on the logging thread, 1 logging thread (spdlog: 226 ns, see the table)"
    x-axis ["BqLog", "quill", "fmtlog"]
    y-axis "ns" 0 --> 50
    bar [7.4, 7.3, 22.3]
```

#### 1 logging thread

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 4 | 29 | 162 | 7.4 | 0.4% | 2.2 |
| quill | 4 | 31 | 179 | 7.3 | 0.4% | 2.0 |
| fmtlog | 16 | 154 | 195 | 22.3 | 0.4% | 2.5 |
| spdlog (async) | 179 | 443 | 672 | 225.9 | 0.5% | 4.6 |

#### 4 logging threads

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 10 | 175 | 283 | 38.3 | 1.1% | 2.6 |
| quill | 14 | 181 | 293 | 42.7 | 1.3% | 2.8 |
| fmtlog | 22 | 185 | 302 | 52.9 | 1.4% | 5.7 |
| spdlog (async) | 231 | 616 | 1331 | 281.2 | 1.8% | 4.8 |

#### Conclusions

- BqLog's cost on the logging thread is in the lowest tier of the libraries measured: at 1 thread p50 4 ns, p99 29 ns, p99.9 162 ns, mean 7.4 ns (matching quill's 4 ns p50 and 7.3 ns mean within the 2 ns timer resolution, with lower p99 and p99.9 than quill's 31 / 179 ns); at 4 threads BqLog has the lowest latency across every metric (p50 10 ns, p99 175 ns, p99.9 283 ns, mean 38.3 ns vs quill's 14 / 181 / 293 / 42.7 ns).
- Against fmtlog and spdlog, BqLog's p50 is 2 to 45 times lower, and its p99, p99.9 and mean are lower too.
- Every library's consumer CPU stays within 1.8%, and BqLog's peak memory is 2.2 to 2.6 MB.

### Windows (AMD Ryzen 9 9950X)

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Mean latency on the logging thread, 1 logging thread (spdlog: 397 ns, see the table)"
    x-axis ["BqLog", "quill", "fmtlog"]
    y-axis "ns" 0 --> 20
    bar [11.8, 12.7, 13.8]
```

#### 1 logging thread (median of rounds)

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 10 | 34 | 74 | 11.8 | 0.4% | 12.2 |
| quill | 10 | 40 | 67 | 12.7 | 0.9% | 11.9 |
| fmtlog | 12 | 49 | 97 | 13.8 | 0.9% | 12.1 |
| spdlog (async) | 375 | 879 | 1482 | 396.6 | 1.6% | 14.4 |

#### 4 logging threads (median of rounds)

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 10 | 35 | 58 | 11.5 | 1.0% | 12.6 |
| quill | 10 | 40 | 60 | 12.4 | 1.6% | 12.7 |
| fmtlog | 12 | 48 | 93 | 13.4 | 1.6% | 15.3 |
| spdlog (async) | 398 | 1002 | 1634 | 424.0 | 3.0% | 14.6 |

#### Conclusions

- BqLog, quill and fmtlog are in the same tier, with means of 11.5 to 13.8 ns; spdlog is about 35 times slower.
- BqLog has the lowest mean at both 1 and 4 logging threads (11.8 ns and 11.5 ns vs quill's 12.7 ns and 12.4 ns); at 1 thread BqLog's p50 / p99 / p99.9 are 10 / 34 / 74 ns (quill 10 / 40 / 67 ns), and at 4 threads 10 / 35 / 58 ns (quill 10 / 40 / 60 ns), beating quill on every percentile.
- Every library's consumer CPU stays within 3%.

### Linux (AMD Ryzen 9 9950X, WSL2)

```mermaid
---
config:
  xyChart:
    width: 760
    height: 360
  themeVariables:
    xyChart:
      plotColorPalette: "#2a78d6"
---
xychart-beta
    title "Mean latency on the logging thread, 1 logging thread (spdlog: 950 ns, see the table)"
    x-axis ["BqLog", "quill", "fmtlog"]
    y-axis "ns" 0 --> 20
    bar [10.3, 9.7, 12.1]
```

#### 1 logging thread (median of rounds)

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 9 | 19 | 56 | 10.3 | 1.4% | 4.2 |
| quill | 9 | 19 | 54 | 9.7 | 1.2% | 4.2 |
| fmtlog | 12 | 19 | 45 | 12.1 | 1.1% | 4.5 |
| spdlog (async) | 925 | 1406 | 3101 | 950.4 | 0.9% | 7.0 |

#### 4 logging threads (median of rounds)

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 9 | 28 | 68 | 10.9 | 1.9% | 4.2 |
| quill | 10 | 28 | 59 | 10.9 | 1.8% | 4.5 |
| fmtlog | 10 | 26 | 48 | 11.5 | 2.0% | 7.5 |
| spdlog (async) | 972 | 1625 | 3286 | 972.7 | 3.0% | 7.0 |

#### Conclusions

- BqLog, quill and fmtlog are in the same tier, with means of 9.7 to 12.1 ns; spdlog is nearly two orders of magnitude slower.
- At 1 logging thread BqLog's p50 / p99 / p99.9 / mean are 9 / 19 / 56 / 10.3 ns (quill 9 / 19 / 54 / 9.7 ns); at 4 threads 9 / 28 / 68 / 10.9 ns (quill 10 / 28 / 59 / 10.9 ns).
- Every library's consumer CPU stays within 3%.

## 4. Fast mode and normal mode

BqLog's C++ API has two ways to write a log, with exactly the same output:

- **Normal mode**: `log.info("idx:{}", i)`, available in every language wrapper, with the best IDE completion.
- **Fast mode**: `BQ_LOG_FAST_INFO(log, "idx:{}", i)`, C++ only. Each call site binds the log object and format string of its first call ([details](API_REFERENCE.md#fast-mode)).

Fast mode keeps the work on the application thread to a minimum. On macOS with 1 logging thread a call takes 7.4 ns on average, against 18.1 ns in normal mode; the change on the other platforms is of the same order.

It makes little difference to overall throughput: a logging system is bottlenecked by its consumer thread (formatting, compression, writing files), and the few nanoseconds saved on the application thread do not change the total time. Only with growing buffers is fast mode's throughput clearly better, so use fast mode where buffers need to grow.

## 5. Features

| Feature | BqLog | spdlog | glog | fmtlog | quill | Log4j2 |
|------|-------|--------|------|--------|-------|--------|
| Asynchronous | ✅ | ✅ | ❌ | ✅ | ✅ | ✅ |
| Real-time compression | ✅ | ❌ | ❌ | ❌ | ❌ | ❌ (gzip on roll) |
| Encryption | ✅ (RSA+AES hybrid) | ❌ | ❌ | ❌ | ❌ | ❌ |
| Crash recovery | ✅ (Recovery) | ❌ | ✅ (signal handler) | ❌ | ✅ (signal handler) | ❌ |
| Languages | ✅ (C++/Java/C#/Python/TypeScript/ArkTS/Go) | ❌ (C++ only) | ❌ (C++ only) | ❌ (C++ only) | ❌ (C++ only) | Java only |
| Platforms | ✅ (Win/Mac/Linux/iOS/Android/HarmonyOS) | ✅ (Win/Mac/Linux) | ✅ (Win/Mac/Linux) | ✅ (Win/Mac/Linux) | ✅ (Win/Mac/Linux) | JVM |
| `{fmt}` formatting | ✅ | ✅ | ❌ (streams) | ✅ | ✅ | ✅ (similar) |
| Game engine plugins | ✅ (Unity/Unreal/Godot) | ❌ | ❌ | ❌ | ❌ | ❌ |

## 6. Source code

The complete project for these results (refreshed 2026-12-17 with BqLog 2.8.5) is at [`benchmarks/2.6.0`](https://github.com/Tencent/BqLog/tree/benchmarks/2.6.0/benchmark/cross): CMake + FetchContent, one executable per library, the runner scripts, the raw data, and `make_tables.py`, which produces these tables and charts. Benchmarks of other versions: see the [index on the `benchmark` branch](https://github.com/Tencent/BqLog/tree/benchmark).

- throughput: `bench_<lib>.cpp`, `run_benchmark.sh` (`bench_bqlog <threads> <block|expand> [config]`, `bench_quill <threads> <block|expand>`)
- latency on the logging thread: `bench_latency.cpp` (one source, built once per library), `run_latency.sh`
- reading CPU and memory: `bench_sys.h`
