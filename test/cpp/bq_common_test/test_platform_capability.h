/* Copyright (C) 2026 Tencent.
 * BQLOG is licensed under the Apache License, Version 2.0.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 */
#pragma once
#include <string.h>
#include <time.h>
#include "test_base.h"
#include "bq_common/bq_common.h"
#if defined(BQ_ANDROID)
#if BQ_HAS_FORK
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <atomic>
#include <thread>
#endif

namespace bq {
    namespace test {
        class test_platform_capability : public test_base {
        private:
            static bool has(uint32_t caps, uint32_t bit)
            {
                return (caps & bit) != 0;
            }

            static void test_report(test_result& result)
            {
                const uint32_t caps = bq::log::get_platform_capabilities();
                namespace pc = bq::platform_capability;
                result.add_result(has(caps, pc::memory_map) == (BQ_HAS_MMAP != 0), "report: mmap");
                result.add_result(has(caps, pc::multi_process) == (BQ_HAS_MULTI_PROCESS != 0), "report: multi process");
                result.add_result(has(caps, pc::cross_process_file_lock) == (BQ_HAS_CROSS_PROCESS_FILE_LOCK != 0), "report: file lock");
                result.add_result(has(caps, pc::crash_handler) == (BQ_HAS_CRASH_HANDLER != 0), "report: crash handler");
                result.add_result(has(caps, pc::backtrace) == (BQ_HAS_BACKTRACE != 0), "report: backtrace");
                result.add_result(has(caps, pc::dirent) == (BQ_HAS_DIRENT != 0), "report: dirent");
                result.add_result(has(caps, pc::thread_name) == (BQ_HAS_THREAD_NAME != 0), "report: thread name");
                result.add_result(has(caps, pc::default_base_dir) == (BQ_HAS_DEFAULT_BASE_DIR != 0), "report: default base dir");
                result.add_result(has(caps, pc::user_counter) == (BQ_HAS_USER_COUNTER != 0), "report: user counter");
                result.add_result(bq::memory_map::is_platform_support() == has(caps, pc::memory_map), "report: mmap matches the runtime check");
            }

            static void test_recovery_rule(test_result& result)
            {
                const uint32_t caps = bq::log::get_platform_capabilities();
                const bool lock_or_alone = !has(caps, bq::platform_capability::multi_process) || bq::platform::is_cross_process_file_lock_supported();
                const bool expected = has(caps, bq::platform_capability::memory_map) && lock_or_alone;
                result.add_result((bq::log::get_recovery_capability() == bq::recovery_capability::ready) == expected,
                    "recovery needs mmap and either a lock or a single process");
            }

            static void test_mount_paths(test_result& result)
            {
#if defined(BQ_POSIX)
                result.add_result(bq::file_manager::is_absolute("sdmc:/logs"), "sdmc:/ is absolute");
                result.add_result(bq::file_manager::is_absolute("save:/a/b.log"), "save:/ is absolute");
                result.add_result(!bq::file_manager::is_absolute("logs/a:/b"), "a colon after the first slash is not a mount");
                result.add_result(!bq::file_manager::is_absolute("a:b"), "a colon without a slash is not a mount");
                result.add_result(TO_ABSOLUTE_PATH("save:/logs/a.log", 0) == "save:/logs/a.log", "a mount path is not joined to the base dir");
#else
                (void)result;
#endif
            }

            static void test_epoch_clock(test_result& result)
            {
                // A monotonic clock reads as hours or days since boot, a wall clock as decades.
                const uint64_t wall_ms = static_cast<uint64_t>(time(nullptr)) * 1000;
                const uint64_t epoch_ms = bq::platform::system_epoch_ms();
                const uint64_t diff = epoch_ms > wall_ms ? epoch_ms - wall_ms : wall_ms - epoch_ms;
                result.add_result(diff < 10 * 1000, "system_epoch_ms is the wall clock (diff %" PRIu64 " ms)", diff);
            }

            static void test_thread_name(test_result& result)
            {
#if !BQ_HAS_THREAD_NAME
                const bq::string name = bq::platform::thread::get_current_thread_name();
                result.add_result(name.begin_with("pthread_") && name.size() > strlen("pthread_"), "a handle based thread name (%s)", name.c_str());
#else
                (void)result;
#endif
            }

            static void test_remove_without_dirent(test_result& result)
            {
#if !BQ_HAS_DIRENT
                const bq::string dir = TO_ABSOLUTE_PATH("capability_no_dirent", 0);
                bq::file_manager::create_directory(dir + "/sub");
                result.add_result(!bq::file_manager::remove_file_or_dir(dir), "a non-empty directory is reported, not silently kept");
                result.add_result(bq::file_manager::is_dir(dir + "/sub"), "its content is still there");
                result.add_result(bq::file_manager::remove_file_or_dir(dir + "/sub"), "an empty directory is removed");
                result.add_result(bq::file_manager::remove_file_or_dir(dir), "and then its parent");
#else
                (void)result;
#endif
            }

            static void test_max_file_size_cap(test_result& result)
            {
                const int64_t no_limit = 0;
                result.add_result(bq::platform::cap_max_file_size(0, no_limit) == 0, "an unbounded file stays unbounded where the platform has no limit");
                result.add_result(bq::platform::cap_max_file_size(1234, no_limit) == 1234, "a configured size is kept where the platform has no limit");

                const int64_t limit = static_cast<int64_t>(100);
                result.add_result(bq::platform::cap_max_file_size(0, limit) == limit, "an unbounded file is capped where the platform is bounded");
                result.add_result(bq::platform::cap_max_file_size(50, limit) == 50, "a size below the platform limit is kept");
                result.add_result(bq::platform::cap_max_file_size(200, limit) == limit, "a size above the platform limit is lowered to it");
                result.add_result(bq::platform::cap_max_file_size(limit, limit) == limit, "capping is idempotent");

                // A limit exists exactly where a file position does not fit in off_t, which is the
                // whole reason an appender has to stop one file short of that size.
#if defined(BQ_POSIX)
                const bool has_64_bit_positions = sizeof(off_t) >= sizeof(int64_t);
#else
                const bool has_64_bit_positions = true;
#endif
                const int64_t reported = bq::platform::get_max_supported_file_size();
                result.add_result((reported == 0) == has_64_bit_positions,
                    "the file size limit follows off_t: %" PRId64, reported);
            }

#if defined(BQ_ANDROID)
            static bool& android_probe_saw_base_apk()
            {
                static bool flag = false;
                return flag;
            }

            static uint32_t& android_probe_call_count()
            {
                static uint32_t count = 0;
                return count;
            }

            static bool android_mock_probe_owned_pkg(const bq::string& dir)
            {
                ++android_probe_call_count();
                if (dir.find("/base.apk/") != bq::string::npos) {
                    android_probe_saw_base_apk() = true;
                }
                return dir == "/data/user/10/com.Tencent.My_App_2/files";
            }

            static bool android_mock_probe_reject_all(const bq::string& dir)
            {
                ++android_probe_call_count();
                if (dir.find("/base.apk/") != bq::string::npos) {
                    android_probe_saw_base_apk() = true;
                }
                return false;
            }

            static void test_android_base_dir_probe(test_result& result)
            {
                struct scoped_android_probe_cleanup {
                    bq::string root_dir_;
                    explicit scoped_android_probe_cleanup(const bq::string& root_dir)
                        : root_dir_(root_dir)
                    {
                        bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::none);
                        bq::platform::test_inject::set_path_filter(nullptr);
                        bq::file_manager::remove_file_or_dir(root_dir_);
                    }
                    ~scoped_android_probe_cleanup()
                    {
                        bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::none);
                        bq::platform::test_inject::set_path_filter(nullptr);
                        bq::file_manager::remove_file_or_dir(root_dir_);
                    }
                };

                const bq::string root_dir = TO_ABSOLUTE_PATH("android_probe_test", 0);
                scoped_android_probe_cleanup cleanup(root_dir);

                result.add_result(bq::platform::android_test_build_internal_files_dir(10U, "com.tencent.app") == "/data/user/10/com.tencent.app/files",
                    "android internal dir uses per-user path");
                result.add_result(bq::platform::android_test_build_external_files_dir(999U, "com.tencent.app") == "/storage/emulated/999/Android/data/com.tencent.app/files",
                    "android external dir uses per-user path");

                result.add_result(bq::platform::android_test_is_valid_pkg("com.tencent.bqlog"), "standard package name is valid");
                result.add_result(bq::platform::android_test_is_valid_pkg("com.Tencent.My_Game_2"), "uppercase and underscore package name is valid");
                result.add_result(!bq::platform::android_test_is_valid_pkg(""), "empty package name is rejected");
                result.add_result(!bq::platform::android_test_is_valid_pkg("single"), "single-segment package name is rejected");
                result.add_result(!bq::platform::android_test_is_valid_pkg(".com.app"), "leading-dot package name is rejected");
                result.add_result(!bq::platform::android_test_is_valid_pkg("com.app."), "trailing-dot package name is rejected");
                result.add_result(!bq::platform::android_test_is_valid_pkg("com..app"), "double-dot package name is rejected");
                result.add_result(!bq::platform::android_test_is_valid_pkg("com.1app"), "digit-leading segment in package name is rejected");
                result.add_result(!bq::platform::android_test_is_valid_pkg("com._app"), "underscore-leading segment in package name is rejected");
                result.add_result(!bq::platform::android_test_is_valid_pkg("com.my-app"), "hyphenated package name is rejected");

                android_probe_saw_base_apk() = false;
                android_probe_call_count() = 0;
                bq::string parsed_pkg;
                const bq::string maps_line = "7a12340000-7a12380000 r-xp 00124000 fd:05 123456 /data/app/~~xYz_12-34==/com.Tencent.My_App_2-aBc_56-78==/base.apk!/lib/arm64-v8a/libUMI.so";
                const bool parsed_ok = bq::platform::android_test_try_parse_line_for_pkg(maps_line, 10U, &android_mock_probe_owned_pkg, parsed_pkg);
                result.add_result(parsed_ok && parsed_pkg == "com.Tencent.My_App_2",
                    "maps parser extracts uppercase/underscore package name (%s)", parsed_pkg.c_str());
                result.add_result(!android_probe_saw_base_apk(), "maps parser does not probe base.apk as a package");

                parsed_pkg.clear();
                const bq::string unowned_maps_line = "7a00000000-7a00040000 r--p 00000000 fd:05 111 /data/app/~~wV==/com.google.android.webview-zZ==/base.apk";
                result.add_result(!bq::platform::android_test_try_parse_line_for_pkg(unowned_maps_line, 0U, &android_mock_probe_reject_all, parsed_pkg),
                    "maps parser skips unowned apk entries");

                android_probe_call_count() = 0;
                const bq::string non_apk_line = "7a00000000-7a00040000 r-xp 00000000 fd:05 222 /apex/com.android.art/lib64/libart.so";
                result.add_result(!bq::platform::android_test_try_parse_line_for_pkg(non_apk_line, 0U, &android_mock_probe_owned_pkg, parsed_pkg)
                        && android_probe_call_count() == 0U,
                    "maps parser ignores lines without /base.apk");

                result.add_result(!bq::platform::android_test_can_write_to_dir(""), "empty path is not writable");

                const bq::string writable_dir = root_dir + "/writable";
                result.add_result(bq::platform::android_test_can_write_to_dir(writable_dir), "creatable directory is writable");
                result.add_result(bq::file_manager::is_dir(writable_dir), "probe creates missing target directory");
                result.add_result(bq::file_manager::get_sub_dirs_and_files_name(writable_dir).is_empty(), "probe leaves no residual files");
                result.add_result(bq::platform::android_test_can_write_to_dir(writable_dir + "/"), "trailing-slash directory is writable");
                result.add_result(bq::file_manager::get_sub_dirs_and_files_name(writable_dir).is_empty(), "trailing-slash probe leaves no residual files");

                const bq::string regular_file = root_dir + "/not_a_dir.txt";
                bq::file_manager::write_all_text(regular_file, "x");
                result.add_result(!bq::platform::android_test_can_write_to_dir(regular_file), "regular file path is rejected");

                bq::platform::test_inject::set_path_filter("android_probe_test");
                bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::eacces_on_open);
                result.add_result(!bq::platform::android_test_can_write_to_dir(writable_dir), "EACCES on open is rejected");
                result.add_result(!bq::platform::android_test_can_write_to_dir(root_dir + "/uncreated_eacces/files"), "EACCES on mkdir is rejected");

                bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::enospc_on_open);
                result.add_result(bq::platform::android_test_can_write_to_dir(writable_dir), "ENOSPC on open still accepts owned directory");
                result.add_result(bq::platform::android_test_can_write_to_dir(root_dir + "/uncreated_enospc/files"), "ENOSPC on mkdir still accepts owned directory");

                bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::edquot_on_open);
                result.add_result(bq::platform::android_test_can_write_to_dir(writable_dir), "EDQUOT on open still accepts owned directory");
                result.add_result(bq::platform::android_test_can_write_to_dir(root_dir + "/uncreated_edquot/files"), "EDQUOT on mkdir still accepts owned directory");

                bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::none);
                bq::platform::test_inject::set_path_filter(nullptr);

                result.add_result(!bq::platform::android_test_can_write_to_dir("/proc/1/bq_forbidden_probe"), "kernel-protected directory is rejected");

                const bq::string shared_dir = root_dir + "/concurrent_shared";
                constexpr uint32_t iterations_per_worker = 32U;
                bool children_ok = true;
#if BQ_HAS_FORK
                constexpr size_t child_count = 3U;
                pid_t children[child_count] = { 0 };
                size_t spawned_children = 0U;
                for (size_t c = 0U; c < child_count; ++c) {
                    const pid_t pid = fork();
                    if (pid == 0) {
                        signal(SIGALRM, SIG_DFL);
                        alarm(15);
                        bq::util::set_log_device_console_min_level(bq::log_level::log_level_max);
                        for (uint32_t iter = 0U; iter < iterations_per_worker; ++iter) {
                            if (!bq::platform::android_test_can_write_to_dir(shared_dir)) {
                                _exit(1);
                            }
                        }
                        _exit(0);
                    }
                    if (pid < 0) {
                        children_ok = false;
                        break;
                    }
                    children[spawned_children++] = pid;
                }
#endif
                std::atomic<bool> threads_ok(true);
                constexpr size_t thread_count = 4U;
                std::thread workers[thread_count];
                for (size_t t = 0U; t < thread_count; ++t) {
                    workers[t] = std::thread([&shared_dir, &threads_ok]() {
                        for (uint32_t iter = 0U; iter < iterations_per_worker; ++iter) {
                            if (!bq::platform::android_test_can_write_to_dir(shared_dir)) {
                                threads_ok.store(false, std::memory_order_relaxed);
                                return;
                            }
                        }
                    });
                }
                for (size_t t = 0U; t < thread_count; ++t) {
                    workers[t].join();
                }
#if BQ_HAS_FORK
                for (size_t c = 0U; c < spawned_children; ++c) {
                    int status = 0;
                    if (waitpid(children[c], &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                        children_ok = false;
                    }
                }
#endif
                result.add_result(threads_ok.load(std::memory_order_relaxed) && children_ok,
                    "concurrent multi-process and multi-thread probes do not collide");
                result.add_result(bq::file_manager::get_sub_dirs_and_files_name(shared_dir).is_empty(),
                    "concurrent probes leave no residual files");
            }
#endif

        public:
            virtual test_result test() override
            {
                test_result result;
                test_report(result);
                test_recovery_rule(result);
                test_mount_paths(result);
                test_epoch_clock(result);
                test_thread_name(result);
                test_remove_without_dirent(result);
                test_max_file_size_cap(result);
#if defined(BQ_ANDROID)
                test_android_base_dir_probe(result);
#endif
                return result;
            }
        };
    }
}
