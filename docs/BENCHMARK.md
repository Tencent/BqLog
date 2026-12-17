# Benchmark

[← Back to home](../README.md) | [简体中文](./BENCHMARK_CHS.md)

BqLog is measured the way real applications use it: logs go to files on disk; buffers have a fixed size by default and block when full, so nothing is lost; the consumer thread sleeps when idle instead of burning CPU; and nothing needs tuning.

Logging is not the core of an application. A logger must not buy fast calls with a lot of CPU or with memory that grows without bound, so every result comes with time, CPU and memory.

## Summary

- **Throughput**: on Windows (BqLog 2.8.4, quill 14.1.0, refreshed 2026-12-17) BqLog's compressed format has the shortest total time and the lowest CPU time at every thread count, 4.0 to 4.8 times faster than the best of the others; its text format is 4% to 10% faster than quill with 4 parameters and 1.5 to 1.8 times faster with no parameter. On macOS (October 2026 results with BqLog 2.6.0 and quill 13.0.0) the compressed format is 4 to 12 times and the text format 1.5 to 4.6 times faster than the best of the others.
- **Latency on the logging thread**: BqLog, quill and fmtlog are in the same tier; spdlog is about 35 times slower.
- **Memory**: with fixed size buffers BqLog's peak memory is in the lowest tier (14.6 to 15.5 MB on Windows) and barely grows with more threads; with growing buffers it is 52% to 80% of quill's.
- **File size**: the compressed format is about 1/6 the size of text.

BqLog's C++ numbers all use fast mode (the `BQ_LOG_FAST_INFO` family of macros); section 4 explains how it differs from normal mode.

## 1. Environment

| | macOS | Windows | Linux (latency only) |
|---|---|---|---|
| Machine | MacBook Pro, Apple M4 Pro (10 performance + 4 efficiency cores), 48 GB | Desktop PC, AMD Ryzen 9 9950X (16 cores / 32 threads), 96 GB | the same desktop PC, WSL2 with all 32 logical processors, 62 GB |
| OS | macOS 15.6.1 | Windows 11 Pro 24H2 (10.0.26100) | Ubuntu 24.04 (Linux 6.6, WSL2) |
| Compiler | Apple clang 17, Release, arm64 | MSVC 19.52 (Visual Studio 2026), Release, x64 | GCC 13.3.0, Release, x64 |
| Date | 2026-10-05 | 2026-12-17 | 2026-12-17 |

Libraries (Windows & Linux, 2026-12-17): BqLog 2.8.4 (`develop`), quill 14.1.0, fmtlog 2.3.0, spdlog 1.17.0, glog 0.7.1, Log4j2 2.26.1 + Disruptor 4.0.0. The macOS results below are from the October 2026 measurement with BqLog 2.6.0, quill 13.0.0, fmtlog 2.3.0, spdlog 1.17.0, glog 0.7.1, Log4j2 2.26.0 + Disruptor 4.0.0.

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
    bar [375, 1548, 4338, 2982, 3754]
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
    bar [504, 1718, 3751]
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
    bar [3984, 16307, 29048, 32093, 19383]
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
    bar [1613, 4079, 5475]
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
    bar [3.0, 3.1, 10.3, 12.0]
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
    bar [657, 746, 1383]
```

#### Total time, 4 parameters (ms, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 39 | 74 | 148 | 223 | 299 | 375 |
| BqLog, text | 152 | 312 | 617 | 935 | 1236 | 1548 |
| quill | 331 | 706 | 1517 | 2328 | 3350 | 4338 |
| fmtlog | 254 | 508 | 1089 | 1577 | 2097 | 2982 |
| spdlog (async) | 535 | 1762 | 6758 | 25056 | - | - |
| glog (synchronous) | 2322 | 4033 | 9929 | 21544 | - | - |
| Log4j2 (Java) | 665 | 954 | 1872 | 2388 | 3424 | 3754 |
| BqLog, compressed, expand | 43 | 91 | 196 | 302 | 392 | 504 |
| BqLog, text, expand | 161 | 327 | 667 | 1017 | 1368 | 1718 |
| quill, default queue (grows) | 348 | 690 | 1433 | 2212 | 2952 | 3751 |

#### CPU time, 4 parameters (ms, all threads, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 76 | 219 | 734 | 1506 | 2427 | 3984 |
| BqLog, text | 303 | 784 | 3047 | 6453 | 10992 | 16307 |
| quill | 493 | 1350 | 4697 | 9621 | 18139 | 29048 |
| fmtlog | 475 | 1461 | 5310 | 10809 | 18490 | 32093 |
| spdlog (async) | 966 | 3675 | 20142 | 85372 | - | - |
| glog (synchronous) | 2318 | 7342 | 30661 | 92488 | - | - |
| Log4j2 (Java) | 2810 | 4386 | 9206 | 12036 | 17525 | 19383 |
| BqLog, compressed, expand | 85 | 195 | 461 | 804 | 1161 | 1613 |
| BqLog, text, expand | 322 | 670 | 1404 | 2218 | 3095 | 4079 |
| quill, default queue (grows) | 487 | 968 | 2032 | 3194 | 4287 | 5475 |

#### Peak memory, 4 parameters (MB)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 2.3 | 2.5 | 2.6 | 2.8 | 3.0 | 3.0 |
| BqLog, text | 2.3 | 2.4 | 2.5 | 2.7 | 3.0 | 3.1 |
| quill | 5.4 | 7.3 | 5.4 | 7.2 | 8.9 | 10.3 |
| fmtlog | 2.3 | 3.3 | 5.5 | 7.7 | 9.9 | 12.0 |
| spdlog (async) | 4.5 | 4.5 | 4.6 | 4.7 | - | - |
| glog (synchronous) | 1.1 | 1.3 | 1.4 | 1.5 | - | - |
| BqLog, compressed, expand | 62.0 | 136.7 | 278.2 | 408.1 | 532.2 | 657.3 |
| BqLog, text, expand | 75.0 | 150.6 | 303.3 | 451.3 | 598.3 | 745.6 |
| quill, default queue (grows) | 142.9 | 278.1 | 552.0 | 835.2 | 1111.7 | 1383.4 |

#### Total time, no parameter (ms, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 42 | 68 | 123 | 171 | 228 | 287 |
| BqLog, text | 71 | 145 | 288 | 435 | 568 | 715 |
| quill | 211 | 437 | 977 | 1542 | 2242 | 2905 |
| fmtlog | 158 | 311 | 671 | 1017 | 1333 | 1797 |
| spdlog (async) | 509 | 1521 | 5956 | 24097 | - | - |
| glog (synchronous) | 1730 | 3012 | 7203 | 19185 | - | - |
| BqLog, compressed, expand | 48 | 56 | 116 | 198 | 250 | 324 |
| BqLog, text, expand | 73 | 149 | 303 | 463 | 608 | 771 |
| quill, default queue (grows) | 222 | 448 | 910 | 1439 | 1935 | 2520 |

#### CPU time, no parameter (ms, all threads, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 84 | 198 | 612 | 1170 | 2006 | 3080 |
| BqLog, text | 141 | 363 | 1214 | 2717 | 4837 | 7291 |
| quill | 328 | 885 | 3100 | 6585 | 12403 | 19828 |
| fmtlog | 285 | 879 | 3205 | 6843 | 11597 | 19095 |
| spdlog (async) | 839 | 2988 | 17195 | 79658 | - | - |
| glog (synchronous) | 1726 | 5401 | 21206 | 74055 | - | - |
| BqLog, compressed, expand | 96 | 159 | 420 | 721 | 971 | 1170 |
| BqLog, text, expand | 146 | 356 | 811 | 1269 | 1712 | 2072 |
| quill, default queue (grows) | 373 | 801 | 1666 | 2611 | 3507 | 4380 |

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

- **Fixed size buffers (the default)**: at every thread count and for both lines, BqLog has the lowest total time and CPU time of all libraries. With 4 parameters, against the best other library at each thread count: BqLog compressed is 6.5 to 8 times faster with 1/4.9 to 1/7.2 of the CPU time; BqLog text is 1.6 to 1.9 times faster with 16% to 42% less CPU time. BqLog's peak memory stays within 3.1 MB.
- **Growing buffers**: against a queue that grows as well, BqLog compressed is 7 to 8 times faster with 1/3.4 to 1/5.7 of the CPU time; BqLog text is about 2 times faster with 25% to 34% less CPU time; peak memory is about half.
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
    bar [544, 2394, 2632, 10112, 8330]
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
    bar [563, 2316, 2393]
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
    bar [5000, 23765, 28687, 108343, 27000]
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
    bar [2218, 5765, 2687]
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
    y-axis "MB" 0 --> 50
    bar [13.7, 13.7, 17.3, 23.1]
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
    bar [641, 751, 939]
```

#### Total time, 4 parameters (ms, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 62 | 105 | 195 | 302 | 417 | 544 |
| BqLog, text | 222 | 443 | 890 | 1354 | 1886 | 2394 |
| quill | 247 | 463 | 932 | 1393 | 1960 | 2632 |
| fmtlog | 769 | 1499 | 3068 | 5034 | 7691 | 10112 |
| spdlog (async) | 659 | 2003 | 11644 | 27661 | - | - |
| glog (synchronous) | 4670 | 9883 | 24706 | 39743 | - | - |
| Log4j2 (Java) | 548 | 935 | 1741 | 2421 | 5257 | 8330 |
| BqLog, compressed, expand | 62 | 104 | 208 | 331 | 446 | 563 |
| BqLog, text, expand | 224 | 440 | 905 | 1340 | 1805 | 2316 |
| quill, default queue (grows) | 247 | 477 | 927 | 1420 | 1877 | 2393 |

#### CPU time, 4 parameters (ms, all threads, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 140 | 281 | 859 | 1875 | 3390 | 5000 |
| BqLog, text | 453 | 1281 | 4406 | 8703 | 15062 | 23765 |
| quill | 468 | 1359 | 4593 | 9703 | 17375 | 28687 |
| fmtlog | 1218 | 3968 | 14312 | 33625 | 66953 | 108343 |
| spdlog (async) | 1187 | 4484 | 37000 | 87531 | - | - |
| glog (synchronous) | 4546 | 18578 | 88703 | 211984 | - | - |
| Log4j2 (Java) | 3187 | 4468 | 9046 | 12109 | 16953 | 27000 |
| BqLog, compressed, expand | 125 | 265 | 562 | 968 | 1546 | 2218 |
| BqLog, text, expand | 484 | 921 | 2015 | 3015 | 4359 | 5765 |
| quill, default queue (grows) | 250 | 484 | 1046 | 1500 | 2093 | 2687 |

#### Peak memory, 4 parameters (MB)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 12.9 | 13.0 | 13.2 | 13.3 | 13.5 | 13.7 |
| BqLog, text | 12.9 | 13.0 | 13.2 | 13.3 | 13.5 | 13.7 |
| quill | 13.7 | 13.2 | 14.0 | 15.0 | 16.2 | 17.3 |
| fmtlog | 13.9 | 14.9 | 17.0 | 19.0 | 21.1 | 23.1 |
| spdlog (async) | 16.6 | 16.2 | 16.2 | 16.2 | - | - |
| glog (synchronous) | 14.3 | 13.7 | 13.9 | 14.1 | - | - |
| BqLog, compressed, expand | 51.8 | 111.4 | 247.4 | 384.4 | 518.0 | 641.2 |
| BqLog, text, expand | 77.3 | 153.0 | 305.0 | 456.3 | 605.9 | 751.0 |
| quill, default queue (grows) | 104.4 | 197.8 | 382.7 | 568.3 | 753.9 | 939.4 |

#### Total time, no parameter (ms, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 33 | 67 | 135 | 209 | 279 | 368 |
| BqLog, text | 86 | 174 | 357 | 535 | 747 | 1109 |
| quill | 135 | 269 | 537 | 816 | 1235 | 1968 |
| fmtlog | 559 | 1050 | 1997 | 3147 | 5473 | 7025 |
| spdlog (async) | 538 | 2243 | 14887 | 28955 | - | - |
| glog (synchronous) | 3348 | 7214 | 17639 | 29433 | - | - |
| BqLog, compressed, expand | 33 | 70 | 141 | 221 | 301 | 387 |
| BqLog, text, expand | 87 | 177 | 363 | 561 | 775 | 1112 |
| quill, default queue (grows) | 133 | 272 | 542 | 824 | 1157 | 2032 |

#### CPU time, no parameter (ms, all threads, lower is better)

| | 1 Thread | 2 Threads | 4 Threads | 6 Threads | 8 Threads | 10 Threads |
|---|---:|---:|---:|---:|---:|---:|
| BqLog, compressed | 62 | 203 | 562 | 1265 | 2281 | 3781 |
| BqLog, text | 156 | 437 | 1421 | 3234 | 6078 | 11046 |
| quill | 265 | 765 | 2609 | 5578 | 10921 | 21437 |
| fmtlog | 828 | 2640 | 8984 | 20453 | 46703 | 73875 |
| spdlog (async) | 906 | 4406 | 47484 | 90609 | - | - |
| glog (synchronous) | 3328 | 13500 | 63140 | 156875 | - | - |
| BqLog, compressed, expand | 62 | 156 | 328 | 515 | 734 | 921 |
| BqLog, text, expand | 156 | 359 | 796 | 1187 | 1656 | 2390 |
| quill, default queue (grows) | 156 | 296 | 609 | 921 | 1406 | 2265 |

#### Output file size (1 thread, 2,000,000 entries of each line)

| | Format | Size | Bytes per entry |
|---|---|---:|---:|
| BqLog, compressed | binary | 47 MB | 12 |
| BqLog, compressed+encrypted | binary, encrypted | 47 MB | 12 |
| BqLog, text | text | 297 MB | 74 |
| quill | text | 255 MB | 64 |
| fmtlog | text | 283 MB | 71 |
| spdlog (async) | text | 297 MB | 74 |
| glog | text | 3289 MB | 822 |

#### Conclusions

- **Fixed size buffers (the default)**: at every thread count BqLog compressed has the lowest total time and CPU time of all libraries, 4.0 to 4.8 times faster than the best other library (quill) with 1/3.6 to 1/5.7 of its CPU time; BqLog text is 4% to 10% faster than quill with 4 parameters and 1.5 to 1.8 times faster with no parameter. BqLog's peak memory stays within 15.5 MB.
- **Growing buffers**: against quill's default queue, BqLog compressed is 4.0 to 4.5 times faster with 28% to 52% less CPU time and 50% to 70% of the peak memory; BqLog text is 2% to 9% faster in time and uses 75% to 80% of the memory.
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
    title "Mean latency on the logging thread, 1 logging thread (spdlog: 220 ns, see the table)"
    x-axis ["BqLog", "quill", "fmtlog"]
    y-axis "ns" 0 --> 50
    bar [6.3, 6.9, 27.7]
```

#### 1 logging thread

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 4 | 29 | 77 | 6.3 | 0.5% | 1.9 |
| quill | 4 | 29 | 154 | 6.9 | 0.5% | 1.9 |
| fmtlog | 16 | 166 | 227 | 27.7 | 0.5% | 2.4 |
| spdlog (async) | 177 | 458 | 907 | 220.2 | 0.4% | 4.7 |

#### 4 logging threads

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 6 | 166 | 250 | 19.2 | 1.1% | 2.5 |
| quill | 6 | 168 | 252 | 18.4 | 1.2% | 2.9 |
| fmtlog | 18 | 175 | 294 | 34.3 | 0.9% | 5.7 |
| spdlog (async) | 193 | 573 | 1175 | 228.4 | 1.5% | 5.0 |

#### Conclusions

- BqLog's cost on the logging thread is in the lowest tier of the libraries measured: with 1 thread p50 4 ns, p99 29 ns, p99.9 77 ns, none above any other library; with 4 threads it matches the best other library (the means differ by 0.8 ns, within the timer resolution).
- Against fmtlog and spdlog, BqLog's p50 is 3 to 40 times lower, and its p99 and p99.9 are lower too.
- Every library's consumer CPU stays within 1.5%.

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
    title "Mean latency on the logging thread, 1 logging thread (spdlog: 395 ns, see the table)"
    x-axis ["BqLog", "quill", "fmtlog"]
    y-axis "ns" 0 --> 20
    bar [11.3, 11.4, 12.5]
```

#### 1 logging thread

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 9 | 29 | 72 | 11.3 | 0.3% | 12.2 |
| quill | 9 | 31 | 60 | 11.4 | 0.3% | 11.9 |
| fmtlog | 11 | 40 | 84 | 12.5 | 1.6% | 12.1 |
| spdlog (async) | 373 | 803 | 1285 | 395.4 | 1.2% | 14.4 |

#### 4 logging threads

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 9 | 38 | 60 | 11.4 | 0.7% | 12.6 |
| quill | 9 | 35 | 69 | 11.7 | 0.9% | 12.7 |
| fmtlog | 10 | 48 | 85 | 12.9 | 2.5% | 15.3 |
| spdlog (async) | 405 | 980 | 1802 | 431.9 | 3.7% | 14.6 |

#### Conclusions

- BqLog, quill and fmtlog are in the same tier, with means of 11.3 to 12.9 ns; spdlog is about 35 times slower.
- BqLog has the lowest mean at both 1 and 4 logging threads (11.3 ns and 11.4 ns vs quill's 11.4 ns and 11.7 ns); at 1 thread BqLog's p50 / p99 / p99.9 are 9 / 29 / 72 ns (quill 9 / 31 / 60 ns), and at 4 threads 9 / 38 / 60 ns (quill 9 / 35 / 69 ns).
- Every library's consumer CPU stays within 4%.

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
    title "Mean latency on the logging thread, 1 logging thread (spdlog: 981 ns, see the table)"
    x-axis ["BqLog", "quill", "fmtlog"]
    y-axis "ns" 0 --> 20
    bar [11.4, 9.7, 10.3]
```

#### 1 logging thread

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 10 | 21 | 56 | 11.4 | 1.5% | 4.5 |
| quill | 9 | 22 | 51 | 9.7 | 1.3% | 4.2 |
| fmtlog | 9 | 22 | 47 | 10.3 | 1.3% | 4.5 |
| spdlog (async) | 939 | 1528 | 3272 | 981.5 | 0.9% | 7.0 |

#### 4 logging threads

| | p50 (ns) | p99 (ns) | p99.9 (ns) | mean (ns) | consumer CPU | peak memory (MB) |
|---|---:|---:|---:|---:|---:|---:|
| BqLog | 10 | 32 | 59 | 12.1 | 2.2% | 4.2 |
| quill | 9 | 26 | 54 | 10.7 | 1.9% | 4.8 |
| fmtlog | 10 | 25 | 54 | 11.3 | 2.0% | 7.5 |
| spdlog (async) | 959 | 1713 | 6292 | 983.6 | 2.9% | 7.0 |

#### Conclusions

- BqLog, quill and fmtlog are in the same tier, with means of 9.7 to 12.1 ns; spdlog is nearly two orders of magnitude slower.
- At 1 logging thread BqLog's p50 / p99 / p99.9 / mean are 10 / 21 / 56 / 11.4 ns; at 4 threads 10 / 32 / 59 / 12.1 ns.
- Every library's consumer CPU stays within 3%.

## 4. Fast mode and normal mode

BqLog's C++ API has two ways to write a log, with exactly the same output:

- **Normal mode**: `log.info("idx:{}", i)`, available in every language wrapper, with the best IDE completion.
- **Fast mode**: `BQ_LOG_FAST_INFO(log, "idx:{}", i)`, C++ only. Each call site binds the log object and format string of its first call ([details](API_REFERENCE.md#fast-mode)).

Fast mode keeps the work on the application thread to a minimum. On macOS with 1 logging thread a call takes 6.3 ns on average, against 16.2 ns in normal mode; the change on the other platforms is of the same order.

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

The complete project for these results (Windows & Linux refreshed 2026-12-17 with BqLog 2.8.4) is at [`benchmarks/2.6.0`](https://github.com/Tencent/BqLog/tree/benchmarks/2.6.0/benchmark/cross): CMake + FetchContent, one executable per library, the runner scripts, the raw data, and `make_tables.py`, which produces these tables and charts. Benchmarks of other versions: see the [index on the `benchmark` branch](https://github.com/Tencent/BqLog/tree/benchmark).

- throughput: `bench_<lib>.cpp`, `run_benchmark.sh` (`bench_bqlog <threads> <block|expand> [config]`, `bench_quill <threads> <block|expand>`)
- latency on the logging thread: `bench_latency.cpp` (one source, built once per library), `run_latency.sh`
- reading CPU and memory: `bench_sys.h`
