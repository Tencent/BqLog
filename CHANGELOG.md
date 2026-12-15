# Changelog

[简体中文](CHANGELOG_CHS.md)

## [Unreleased]
- **Latency**: the hardware counter clock no longer reads the system clock on a logging thread. Its anchor (counter value, wall clock and tick rate) is published as one snapshot, re-taken by whichever thread finds the lease expired — normally the log worker, which refreshes it at the half way point of each lease — and each thread keeps a copy, so a millisecond boundary is computed from the thread's own memory.
- **Latency**: the inline fast path (`BQ_LOG_FAST_*`, `fast_info`) asks for the ring's cache lines a few records before it writes them (the consumer has read them since), reloads a read cursor cache that has fallen a whole lap behind instead of falling back to the slow path, writes the chunk head with one store, and checks a block reallocation request once per millisecond rather than on every call. Measured on the 1-thread/4-thread logging latency benchmark against 2.8.4 (20 interleaved rounds, medians): p99 29 to 24 ns and 29 to 24 ns, p99.9 73 to 43.5 ns and 62 to 45 ns, mean 10.2 to 9.7 ns and 10.9 to 10.5 ns. quill 14.1 in the same rounds: p99 26 and 25 ns, p99.9 41.5 and 45 ns, mean 10.2 and 11.0 ns. Throughput is unchanged.
- **Bug fix**: the first ~20 ms of a process read the system clock on every log call. The counter frequency is measured over a 20 ms window, and until it is known a failed re-anchor reset the clock's cursors, so every following call retried and fell back to the slow path: 123,206 re-anchors and 37,300 slow-path entries in the first 33 ms of a single-threaded run. A failed re-anchor now backs off in counter ticks and stamps records from the system clock, which brings that to 197 and 0.
- **Behavior change**: when the system clock cannot be read, a record is stamped from the last anchor instead of falling back on every call; a wall clock correction is therefore followed within one lease (one second, `BQ_FAST_CLOCK_RESYNC_INTERVAL_MS`) rather than on the next call.
- **`bq_common`**: `fast_clock_keep_fresh()` lets a component keep the clock anchored for other threads, `fast_clock_get_stats()` reports how often the anchor was taken, and `fast_clock_expire_anchor()` expires the lease.

## [v2.8.4] - 2026-11-27
- **Godot 4 support (GDExtension)**: official `addons/bqlog` plugin for Godot 4.2+ covering Windows (`x86_64`, `arm64`), macOS (`universal`), Linux (`x86_64`, `arm64`), Android (`arm64-v8a`, `armeabi-v7a`, `x86_64`, `x86`), HarmonyOS / OpenHarmony (`arm64-v8a`, `armeabi-v7a`, `x86_64`), and iOS (dynamic `.xcframework`).
  - Zero-GC GDScript logging path via native vararg bindings, O(1) level/category fast filtering, lazy string slot construction, and direct UTF-32-to-UTF-16 ring buffer encoding;
  - Dynamic linking against the shared `BqLog` core library so GDScript, Godot C# (NuGet), and C++ (`godot-cpp`) share a single in-process log instance seamlessly;
  - Single-header C++ adapter (`bq_log_godot_adapter.h`) with single-pass formatting for `godot::String`, `StringName`, `NodePath`, `Vector2/2i/3/3i/4/4i`, `Color`, `Quaternion`, and `Rect2/2i` (including `BQ_LOG_FAST_*`);
  - Preserves BqLog's native default `base_dir` on every platform and automatically redirects console output to Godot's Output/Errors panel in Editor environments (with reentrancy protection);
  - `BqLog_CategoryLogGenerator` now emits `<ClassName>.gd` for Godot 4 strongly-typed category logs;
  - Includes a Godot 4 demo (`demo/godot`) and automated CI test suites covering GDScript, C++, and C# interop (`test/godot`, `test/godot_cpp`, `test/godot_csharp`).

## [v2.8.3] - 2026-11-23
- **Bug fix**: encrypted logs: RSA key fingerprints disagreed across platforms in 2.8.0 and 2.8.1 due to two hash bugs — two wrong entries in the software CRC32C table (Android, HarmonyOS, iOS/tvOS devices, ARM Linux/Windows, x86 without SSE4.2) and IEEE 802.3 CRC32 instead of CRC32C on the ARM hardware path (Apple Silicon Macs, Apple simulators, watchOS `arm64_32`, visionOS) — causing cross-platform decoding to fail with `private key does not match the public key this file was encrypted with`. Every platform now computes the same CRC32C fingerprint, and existing 2.8.0/2.8.1 files decode and recover everywhere ([#96](https://github.com/Tencent/BqLog/issues/96), [#101](https://github.com/Tencent/BqLog/issues/101)).
- **Bug fix**: `capacity_limit` and `expire_time_*` also counted and deleted the files of another appender in the same directory whose `file_name` starts with this one's followed by `_` (`logs/app` took the files of `logs/app_error`). An appender now cleans only the files it wrote. Thanks to [@0z5a](https://github.com/0z5a) for the report and the fix ([#97](https://github.com/Tencent/BqLog/issues/97), [#98](https://github.com/Tencent/BqLog/pull/98)).
- **Bug fix**: C++20 modules: with Clang on Windows, a Debug build that imports `bq.log` failed to link against the library with duplicate symbols (`bq::fast_format_meta::arg_types` and others). What `import bq.log;` exports is unchanged, and category log modules generated by an earlier `BqLog_CategoryLogGenerator` keep working as they are.

## [v2.8.1] - 2026-11-16
- **Node.js package**: the types resolve under `moduleResolution` `node16`, `node18`, `node20` and `nodenext`. They used to error there, and turn into `any` once `skipLibCheck` was on; `main` pointed at a file that did not exist ([#95](https://github.com/Tencent/BqLog/issues/95)).
- **CI**: the packed tarball is checked the way a consumer gets it - entry points, module resolution, loading the native library, type-checking under TypeScript 4.0 to 7.0 and tsgo, and `arethetypeswrong`.

## [v2.8.0] - 2026-11-05
- **Encrypted log format v11**: the encryption layer was rebuilt, so it resists known-plaintext attacks and AI-assisted analysis; the decoder's private-key operation no longer branches on or indexes memory by key values, and every result is checked against the public key.
- **BqLog_LogDecoder**: decodes compressed log files written by every release since 2.x, and decodes encrypted files noticeably faster (a small one about 6x).
- **Unreal Engine 6 — Verse**: experimental Verse support, provided by the optional `BqLogVerse` plugin in the `ue6` package. See [Engine Integration — Verse](docs/ENGINE_INTEGRATION.md#4-using-bqlog-in-verse-ue6).
- **Code size**: the slow path behind `log.fast_info<"...">()` is shared by argument types instead of duplicated per format, so the code it generates shrinks noticeably (50%~65% measured with GCC and Clang, about 25% with MSVC) while the call site's instructions and runtime cost stay the same.
- **Behavior change**: on console platforms (PS4, PS5, Switch) an encrypted appender keeps working when the application has not injected a random source with `bq::log::set_secure_random_source()`, but the segment keys then come from a software mix of clocks, thread ids and addresses, and one warning says so at creation. Inject a source there: key material that does not come from a CSPRNG can be searched offline by anyone who reads the file. Plaintext loggers are unaffected.
- **Behavior change**: a public key is validated before an encrypted appender is created - the modulus must be exactly 2048 bits and the exponent odd and at least 65537. A 1024-bit or 4096-bit key used to produce files that could not be decoded (the segment head reserves a fixed 256-byte field for the wrapped key).
- **Behavior change**: on Android, files BqLog writes are now group writable (`0660` instead of `0640`), including a file left narrower by an earlier version once it is opened for writing again. Some ROMs (seen on vivo, Android 16) hide a file in app-specific external storage from the system file manager unless the group can write it; the app sandbox still keeps other apps out. Other platforms are unchanged ([#93](https://github.com/Tencent/BqLog/issues/93)).
- **Bug fixes**:
  - Java, Node.js, Python: log text handed back to the wrapper (snapshot, `log_decoder`, console buffer, and the Java and Python console callbacks) was cut off at the first `\0`. On desktop JVMs (HotSpot), Java also turned a character outside the BMP, such as an emoji, into four wrong ones, and lost three characters from the end of the text for each.
  - console callback: a message BqLog prints itself could arrive with the length of an earlier log entry, and be read past its end.
  - Unreal Engine: an `FName` argument lost its number suffix (`Actor_12` came out as `Actor`), and on UE 4.x–5.1 an ANSI `FName` was read from a buffer that had already been freed.
  - iOS: the Unity plugin left `BqLog.framework` out of Embedded Binaries, so an app linking the dynamic library crashed at launch; the dSYM packaging location is fixed as well.

## [v2.7.3] - 2026-10-29
- **Bug fix**: removed the `fork()` handling. BqLog is multi-threaded, so it supports only a `fork()` that is followed immediately by `exec()` of a new process; a child must not keep using what it inherited.

## [v2.7.2] - 2026-10-23
- **Console platforms**: PlayStation 4, PlayStation 5 and Nintendo Switch support (experimental).
- **Unreal Engine**: the plugin compiles on the console platforms from the source package, and the prebuilt package no longer lists platforms it has no binaries for.

## [v2.7.1] - 2026-10-21
- **Bug fix**: (fast mode throughput) the throughput regression against 2.6.0.
- **Code conventions**: a few include-order fixes.

## [v2.7.0] - 2026-10-11
- **C++20 modules**: `import bq.log;` as an alternative to `#include "bq_log/bq_log.h"`, with no change to the logging code. `BqLog_CategoryLogGenerator` also writes a `.cppm` for each category log class (`import bq.business_log;`). See [Integration Guide](docs/INTEGRATION_GUIDE.md#c20-modules-import).
- **Macro-free fast log (C++20)**: modules do not export macros, so with `import bq.log;` the fast mode is written as `log.fast_info<"...">(args...)` (plus `fast_verbose` … `fast_fatal`), with an optional category as the first template argument. Same cost as `BQ_LOG_FAST_*`, real IDE support, and not bound to one log object per call site. See [API Reference — fast mode](docs/API_REFERENCE.md#fast-info).
- **Package managers**: Homebrew (`brew install bqlog`, library and tools), vcpkg (tools via the `tools` feature) and NuGet (C# bindings with native libraries for six platforms). The CMake install provides `find_package(BqLog)` and pkg-config.
- **Multi-process**: several processes may log into the same directory, each with its own recovery data; a log with `log.recovery=false` no longer touches the disk.
- **Recovery**: the window grows from the last 2 runs to the last 16; `bq::log::get_recovery_capability()` (in every wrapper) reports whether the platform supports recovery.
- **Compatibility**: the ABI changed; headers, wrappers and library must be upgraded together. A category log written by an older `BqLog_CategoryLogGenerator` no longer compiles (its empty-base macro is now `BQ_EBCO`), so regenerate it. On Windows, `cmake --install` now puts `BqLog.dll` under `bin/`; the release archives keep their layout.
- **Bug fixes**:
  - fast mode: a call site could be initialized twice by concurrent first calls; the format registry had no size limit.
  - recovery: a crash mid-batch replayed the whole batch; fast-log metadata in continuation segments could be lost on restart; text-file recovery wrote no `RECOVER END` marker ([#90](https://github.com/Tencent/BqLog/pull/90)).
  - formatting: sign, rounding and range of floating-point values ([#82](https://github.com/Tencent/BqLog/pull/82)); format specs longer than 10 characters ([#83](https://github.com/Tencent/BqLog/pull/83)); integer sign, `0x`/`0b`/octal prefixes, zero padding and centre fill ([#89](https://github.com/Tencent/BqLog/pull/89), [#91](https://github.com/Tencent/BqLog/pull/91)).
  - time zone: `UTC-0:30` lost its sign, out-of-range offsets were accepted ([#84](https://github.com/Tencent/BqLog/pull/84)).
  - config: line continuation hung on the last line and aborted on a blank one ([#86](https://github.com/Tencent/BqLog/pull/86)).
  - decoder: malformed files, short writes and broken segment chains are rejected instead of producing partial output ([#81](https://github.com/Tencent/BqLog/pull/81), [#85](https://github.com/Tencent/BqLog/issues/85)).
  - wide strings: reading a UTF-16/UTF-32 argument could run past the end of a memory page.
  - prebuilt desktop libraries were missing the Go bridge.
- **Thanks to [@mvanslobbe](https://github.com/mvanslobbe)** for [#81](https://github.com/Tencent/BqLog/pull/81), [#82](https://github.com/Tencent/BqLog/pull/82), [#83](https://github.com/Tencent/BqLog/pull/83), [#84](https://github.com/Tencent/BqLog/pull/84), [#86](https://github.com/Tencent/BqLog/pull/86), [#89](https://github.com/Tencent/BqLog/pull/89), [#90](https://github.com/Tencent/BqLog/pull/90) and [#91](https://github.com/Tencent/BqLog/pull/91).

## [v2.6.0] - 2026-10-05
- **C++ only fast mode**: Added `BQ_LOG_FAST_VERBOSE` … `BQ_LOG_FAST_FATAL`. They write the same entries as `log.info` and friends, but the work on the calling thread is inlined at the call site: a level check, the timestamp and the raw arguments. The same macros take a category too: `BQ_LOG_FAST_INFO(log, log.cat.xxx, "...", ...)`; with or without a category is decided at compile time and costs the same. Trade-offs: slightly more memory, weaker IDE hints (macros), and a fixed log object and format string per call site. See [API Reference — fast mode](docs/API_REFERENCE.md#fast-mode).
- **Performance — normal mode, logging thread**: `log.info` and the other level functions run about 16% fewer instructions on the calling thread; a disabled level now costs a single memory load and bit test.
- **Performance — whole pipeline**: Against 2.5.0 on the same benchmark (macOS, Apple M4 Pro), text output is 14–30% faster and compressed output up to about 40% faster; compressed output with 4 threads and 4 arguments is unchanged.
- **Performance — clock**: Timestamps come from the CPU hardware counter where it is reliable (with continuous checks against the system clock), falling back to the system clock automatically.
- **New setting `log.worker_interval_ms`**: the longest the consumer thread sleeps when idle, in milliseconds (default `66`). In `async` mode it applies to the shared worker of every `async` log. See [Configuration — log.worker_interval_ms](docs/CONFIGURATION.md#logworker_interval_ms).

## [v2.5.0] - 2026-09-23
- **Performance**: Improved log-writing performance and reduced unnecessary worker wakeups and Java argument allocations.
- **Go support**: Added a Go wrapper with automatic argument conversion, category support, and source-module distribution.

## [v2.4.1] - 2026-07-26
- **Compatibility**: [Python wheel requires glibc 2.38+ #72](https://github.com/Tencent/BqLog/issues/72) — all release artifacts are now built on Ubuntu 22.04 (glibc 2.35), Windows Server 2022, and the lowest supported BSD releases (FreeBSD 13.2/13.5, OpenBSD 7.7, NetBSD 10.1, DragonFlyBSD 6.4.2, OmniOS r151054), so older Linux distros and BSD systems work out of the box.
- **Build/CI**: BSD build-time dependencies are now installed from self-hosted, immutable dependency snapshots instead of upstream package repos (which delete packages for EOL releases), making the release pipeline reproducible.

## [v2.4.0] - 2026-07-21
- **Performance — Raising the bar once again**: Typical workloads improve by approximately **10%–20%**; actual gains vary with thread count, log format, argument types, and output mode.
- **Bug fix**: [Slight memory leak #70](https://github.com/Tencent/BqLog/issues/70) — internal caches of the compressed file Appender are now strictly bounded, completely resolving the issue where memory usage could keep growing in certain cases.
- **Bug fix**: Fixed parsing of `log.buffer_policy_when_full`; the configured `discard`, `block`, or `expand` policy is now applied correctly instead of silently falling back to the default `block` policy.
- **Configuration**: Added `write_cache_size` for file Appenders, allowing the per-Appender write cache to be tuned from 64 KiB to 4 MiB.
- **Configuration**: Added `format_template_cache_max_entries` and `thread_info_cache_max_entries` for compressed file Appenders. Defaults remain `100000` and `2048`; exceeding the configured entry limit keeps memory bounded but may emit repeated templates and increase compressed file size.
- **Robustness**: Simplified the compressed-appender lookup cache (removed the redundant hot sub-table) and hardened its slot hashing with a murmur3-style full-avalanche finalizer, so the known structured key families (4-aligned thread ids, high-bits-only entropy, XOR/multiplier-cancelling keys) can no longer collapse the table into a single probe chain.

## [v2.3.2] - 2026-07-12
- **Bug fix**: [Embedded null bytes were dropped in decoder output #69](https://github.com/Tencent/BqLog/issues/69) — the log decoder now preserves embedded null bytes intact.
- **Bug fix**: Fixed decoding and recovery in the extreme case where different encryption modes are switched repeatedly within the same log file (mixed-encryption multi-segment), so such files now decode and recover correctly.
- **Robustness**: Hardened parsing of corrupted log files (guarding against unexpected-size memory allocations) and improved truncate validation and mmap allocation so disk-space errors surface before mapping access.
- **Docs**: Completed missing Java wrapper API comments (Javadoc).

## [v2.3.1] - 2026-06-16
- **Bug fix**: [Library crashes (SIGBUS) or hangs when the disk is full #67](https://github.com/Tencent/BqLog/issues/67)
- **Bug fix**: [\[C#\] \[\[Unity Editor\] fetch_and_remove_console_buffer occasionally crashes — delegate recycled by GC during native call #66](https://github.com/Tencent/BqLog/issues/66)
- **Unreal Engine**: Added UE 5.8 support — Fab, Prebuilt, and Source distributions now cover UE 5.0 – 5.8.
- **Unreal Engine 6**: Added Source and Prebuilt plugin packages for current UE6 development builds. UE6 packages are distributed through GitHub Releases only; Fab support is pending Epic's official UE6 availability.

## [v2.3.0] - 2026-06-03
- **OpenHarmony compatibility**: Replaced ES2020 `0n` BigInt literals with `BigInt(0)` in the TypeScript wrapper so the same `bqlog` package on ohpm works on **OpenHarmony 4.1+ (API 11+)** as well as HarmonyOS NEXT — no separate package needed.
- **Recovery hardening**: Strengthened data validation during recovery to detect malformed entries earlier and avoid potential crashes when consuming a corrupted ring buffer.

## [v2.2.9] - 2026-05-06
- **Compatibility**: Improved code compatibility with earlier Clang toolchains and frameworks such as MFC.
- **Compatibility**: Improved code compatibility across all supported Unreal Engine versions.

## [v2.2.8] - 2026-04-10
- **Code quality**: Refactored all SFINAE usages — moved `enable_if` from return types to template parameters for improved readability and consistency.
- **Bug fix**: [Crash when enable stack trace in C++ #62](https://github.com/Tencent/BqLog/issues/62)

## [v2.2.7] - 2026-04-01
- **Python 3.7+ support**: Added Python 3.7+ support via CPython C Extension wrapper (Stable ABI).
- **npm publishing**: Node.js wrapper is now published to npm as [`@pippocao/bqlog`](https://www.npmjs.com/package/@pippocao/bqlog), installable via `npm install @pippocao/bqlog`.
- **PyPI publishing**: Python wrapper is now published to PyPI as [`bqlog`](https://pypi.org/project/bqlog/), installable via `pip install bqlog`.
- **Python category log generator**: The `BqLog_CategoryLogGenerator` tool now generates Python category log wrappers (`.py`).
- **TypeScript dual-target generation**: The generator now produces separate TypeScript outputs for Node.js (`_nodejs.ts`, imports `@pippocao/bqlog`) and HarmonyOS (`_ohos.ts`, imports `bqlog`).
- **Category log test coverage**: Added category log test suites for Python, Java, C#, and TypeScript, covering category output, hierarchy, format parameters, and category mask filtering.
- **Package registry publishing**: BqLog is now published to npm (@pippocao/bqlog), PyPI (bqlog), Maven Central (com.tencent.bqlog), and OHPM (bqlog) — installable via npm install @pippocao/bqlog, pip install bqlog, Gradle/Maven dependency, and ohpm install bqlog respectively.

## [v2.1.2] - 2026-03-17
- **Bug fix**:  [Incorrect base_dir in GBox Sandbox environment on Android #61](https://github.com/Tencent/BqLog/issues/61)

## [v2.1.1] - 2026-02-25
- **Bug fix**: Fixed incorrect handling of unsigned long type on MSVC.  [无符号数输出为负数 #60](https://github.com/Tencent/BqLog/issues/60)

## [v2.1.0] - 2026-02-08

**BqLog 2.x is a brand-new major version, rebuilt from the ground up to deliver better performance, broader platform coverage, and more robust features.**

### 🌟 Major Changes from 1.x to 2.x
- **HarmonyOS support**: Added native HarmonyOS support, including ArkTS and C++.
- **Node.js support**: Added Node.js support (CJS and ESM).
- **Cross-platform improvements**: Improved cross-platform compatibility, stability and generality; supports more Unix systems.
- **Performance boost**: Average performance improved by ~80% for UTF-8, and by >500% for UTF-16 environments (C#, Unreal, Unity).
- **Android standalone C++**: Android no longer must be used together with Java.
- **Configuration changes**: Removed the `is_in_sandbox` config and replaced it with `base_dir_type`; added filters for snapshots and support for opening a new log file on each startup.
- **Hybrid asymmetric encryption**: Added high-performance hybrid asymmetric encryption with almost zero overhead.
- **Game engine plugins**: Provides Unity, Tuanjie Engine, and Unreal Engine plugins, making it easy to use in game engines; provides ConsoleAppender redirection to game-engine editors and Blueprint support for Unreal.
- **Binary distribution**: The repository no longer ships binaries. From 2.x on, please download platform- and language-specific packages from the [Releases page](https://github.com/Tencent/BqLog/releases).
- **Unlimited single log size**: The size of a single log entry is no longer limited by `log.buffer_size`.
- **Manual timezone**: The timezone can now be specified manually.
- **Deprecated raw_file appender**: The `raw_file` appender is deprecated and no longer maintained in 2.x; please use the `compressed_file` appender instead.
- **Recovery promoted to stable**: The Recovery feature's reliability has been improved and it has been promoted from experimental (beta) to stable (release).

---

## [v1.5.0] - 2025-09-22
- Changed the company entity of the open source License from "THL A29 Limited" to "Tencent"
- Android binary artifacts now support 16 KB page sizes
- Fixed a potential infinite loop issue when writing large-size logs
- **Bug fix**: [Help: After initializing on Android as per the documentation, is_valid always returns false, but logging is unaffected. The documentation mentions checking is_valid before use or there may be risks. How should I troubleshoot this?](https://github.com/Tencent/BqLog/issues/43).
- **Bug fix**: [The program crashed on exit, please help check the cause](https://github.com/Tencent/BqLog/issues/46), temporarily fixed in the current version. Will be completely resolved in the new 2.x version.
- **Pull Request**: [Retain local variables and other information in jar files for easier source code reading](https://github.com/Tencent/BqLog/pull/52).
  **v1.5.0 will be the final stable version before the 2.x series.**

## [v1.4.9] - 2025-05-29
- **Bug fix**: [能帮忙看一下这个crash是怎么回事吗？libsystem_kernel.dylib ___pthread_kill](https://github.com/Tencent/BqLog/issues/43), crash fix: crash caused by array overflow.

## [v1.4.7] - 2024-11-15
- **Bug fix**: [Enabling mmap on Android Devices May Cause Freezes or Crashes](https://github.com/Tencent/BqLog/issues/34), mmap recover feature is reopen.

## [v1.4.6] - 2024-11-15
- **Bug fix**: [mmap is not working on linux](https://github.com/Tencent/BqLog/issues/25)
- **Bug fix**: [static initialization order fiasco](https://github.com/Tencent/BqLog/issues/26)
- **Bug fix**: [mmap leads to hang on Android](https://github.com/Tencent/BqLog/issues/32)
- **Bug fix**: [Enabling mmap on Android Devices May Cause Freezes or Crashes](https://github.com/Tencent/BqLog/issues/34)
We have to temporarily disable the mmap recover feature until we can resolve its stability issues.

## [v1.4.5] - 2024-10-10
- **Improvement**: The configuration for the snapshot feature has been migrated from the API to the configuration file, supporting configurations for buffer size, category mask, and levels. For details, refer to [Snapshot Configuration](./README.md#snapshot).
- **Improvement**: The Linux and Unix binaries will be automatically placed in the 32-bit and 64-bit directories based on the hardware architecture.
- **Bug fix**: Here, we found that in cases of high-concurrency `reset_config` operations, some thread safety issues may arise. We have fixed these issues and added corresponding checks for this scenario in the automated test cases.

## [v1.4.4] - 2024-09-06
- **Improvement**: Add 2 tech articles to docs folder.
- **Bug fix**: Fix the bugs about `C++ 20 format`, Thanks the [issue report](https://github.com/Tencent/BqLog/issues/13) from [sdaereew](https://github.com/sdaereew).  Thanks to the contribution from [fkxingkong](https://github.com/fkxingkong), [see pull request](https://github.com/Tencent/BqLog/pull/17).

## [v1.4.3] - 2024-09-06
- **Improvement**: Support to Unix like OS, which has passed the test on FreeBSD. Thanks to the contribution from [bedwardly-down](https://github.com/bedwardly-down), [see commit](https://github.com/Tencent/BqLog/commit/77cfbc68fc38cceeb25ef75b6ccce3798e9c12e1).
- **Bug fix**: Fix a bug in the layout, which would cause data residue after using `C++ 20 format specifications`, leading to incorrect formatting of subsequent logs.  Thanks to the contribution from [fkxingkong](https://github.com/fkxingkong), [see pull request](https://github.com/Tencent/BqLog/pull/11).
- **Bug fix**: fix the side effects of `assert` in the include files.

## [v1.4.2] - 2024-09-04
- **Improvement**: An `uninit()` API has been added for calling before the program exits, to avoid issues where the program cannot exit normally in some cases. For details, see the API documentation.

## [v1.4.1] - 2024-08-30
- **Improvement**: In addition to passively intercepting the output of console appenders through console callbacks, it is also possible to cache the output of console appenders through a console buffer and actively retrieve it via API.
- **Bug fix**: Fix the compiling issue with C++ 20.
- **Bug fix**: Fix the issue where JNI_Onload sometimes is not called.

## [v1.4.0] - 2024-08-03
- **First Release**
