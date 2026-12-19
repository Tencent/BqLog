/*
 * Copyright (C) 2025 Tencent.
 * BQLOG is licensed under the Apache License, Version 2.0.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 */
#include "test_log.h"

namespace bq {
    namespace test {

        struct test_4_log_entry {
            uint64_t log_id;
            int32_t category_idx;
            bq::log_level log_level;
            bq::string content;
        };
        enum class test_4_check_type {
            callback,
            fetch
        };

        static bq::platform::thread* test_4_callback_thread_ = nullptr;
        static bq::platform::thread* test_4_fetch_thread_ = nullptr;
        static test_result* result_ = nullptr;
        static constexpr int32_t total_test_4_test_round_ = 200000;
        static bq::platform::spin_lock test_4_lock_;
        static bq::platform::atomic<int32_t> left_test_4_round_ = total_test_4_test_round_;
        static test_4_check_type test_4_check_status_ = test_4_check_type::callback;
        static bq::array<test_4_log_entry> test_4_check_array_;

        static bool check(test_4_check_type type, uint64_t log_id, int32_t category_idx, bq::log_level log_level, const char* content, int32_t length)
        {
            (void)length;
            bq::platform::scoped_spin_lock lock(test_4_lock_);
            left_test_4_round_.add_fetch_seq_cst(-1);

            bool result = true;
            if (test_4_check_array_.is_empty()) {
                test_4_check_array_.push_back(test_4_log_entry { log_id, category_idx, log_level, bq::string(content) });
                test_4_check_status_ = type;
            } else if (test_4_check_status_ == type) {
                test_4_check_array_.push_back(test_4_log_entry { log_id, category_idx, log_level, bq::string(content) });
            } else {
                const auto& first = test_4_check_array_[0];
                result = (log_id == first.log_id && category_idx == first.category_idx && log_level == first.log_level && content == first.content);
                test_4_check_array_.erase(test_4_check_array_.begin());
            }
            if (!result) {
                test_4_callback_thread_->cancel();
                test_4_fetch_thread_->cancel();
            }
            return result;
        }

        static void BQ_STDCALL test_4_console_callback(uint64_t log_id, int32_t category_idx, bq::log_level log_level, const char* content, int32_t length)
        {
            bool check_result = check(test_4_check_type::callback, log_id, category_idx, log_level, content, length);
            result_->add_result(check_result, "console callback check failed:%s", content);
        }

        static void BQ_STDCALL test_4_console_fetch(uint64_t log_id, int32_t category_idx, bq::log_level log_level, const char* content, int32_t length)
        {
            bool check_result = check(test_4_check_type::fetch, log_id, category_idx, log_level, content, length);
            result_->add_result(check_result, "console callback check failed:%s", content);
        }

        class test_4_callback_thread : public bq::platform::thread {
        protected:
            void run() override
            {
                bq::log::register_console_callback(test_4_console_callback);
                auto log1 = test_category_log::create_log("test_log", R"(
						appenders_config.ConsoleAppender.type=console
						appenders_config.ConsoleAppender.time_zone=localtime
						appenders_config.ConsoleAppender.levels=[all]
						log.thread_mode=sync
						log.buffer_size=64000000
			    )");
                auto log2 = test_category_log::create_log("test_log", R"(
						appenders_config.ConsoleAppender.type=console
						appenders_config.ConsoleAppender.time_zone=localtime
						appenders_config.ConsoleAppender.levels=[all]
						log.thread_mode=independent
						log.buffer_size=64000000
			    )");
                auto log3 = test_category_log::create_log("test_log", R"(
						appenders_config.ConsoleAppender.type=console
						appenders_config.ConsoleAppender.time_zone=localtime
						appenders_config.ConsoleAppender.levels=[all]
						log.thread_mode=async
						log.buffer_size=64000000
			    )");
                for (int32_t i = 0; i < total_test_4_test_round_; ++i) {
                    if (is_cancelled()) {
                        break;
                    }
                    log1.info(log1.cat.ModuleA.SystemA, "Log1 log, {}", i);
                    log2.warning(log2.cat.ModuleA.SystemA, "Log2 logLog2 logLog2 logLog2 logLog2 logLog2 logLog2 logLog2 logLog2 logLog2 logLog2 logLog2 logLog2 logLog2 log, {}", i);
                    log3.fatal(log3.cat.ModuleA.SystemA, u"Log3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 logLog3 log, {}", i);
                }
                log1.force_flush();
                log2.force_flush();
                log3.force_flush();
                bq::log::unregister_console_callback(test_4_console_callback);
            }
        };

        class test_4_fetch_thread : public bq::platform::thread {
        protected:
            void run() override
            {
                while (left_test_4_round_.load() > 0) {
                    if (is_cancelled()) {
                        break;
                    }
                    if (!bq::log::fetch_and_remove_console_buffer(test_4_console_fetch)) {
                        bq::platform::thread::yield();
                    }
                }
            }
        };

        void test_log::test_4(test_result& result, const test_category_log& log_inst)
        {
            (void)log_inst;
            test_output(bq::log_level::info, "console test begin              \n");
            result_ = &result;
            bq::log::set_console_buffer_enable(true);
            test_4_callback_thread_ = new test_4_callback_thread();
            test_4_callback_thread_->start();
            test_4_fetch_thread_ = new test_4_fetch_thread();
            test_4_fetch_thread_->start();
            test_4_callback_thread_->join();
            delete test_4_callback_thread_;
            test_4_callback_thread_ = nullptr;
            test_4_fetch_thread_->join();
            delete test_4_fetch_thread_;
            test_4_fetch_thread_ = nullptr;
            result_ = nullptr;

            bq::log::set_console_buffer_enable(false);
            test_output(bq::log_level::info, "console test finished           \n");
        }

        static uint64_t routed_log_id_ = 0;

        void BQ_STDCALL test_log::capture_routed_console(uint64_t log_id, int32_t, bq::log_level, const char* content, int32_t length)
        {
            if (log_id == routed_log_id_) {
                log_str.insert_batch(log_str.end(), content, static_cast<size_t>(length));
                log_str += "\n";
            }
        }

        void test_log::test_async_appender_routing(test_result& result)
        {
            const auto dir = TO_ABSOLUTE_PATH("async_route_test", 0);
            bq::file_manager::remove_file_or_dir(dir);
            const bq::string base = R"(
                log.thread_mode=async
                appenders_config.screen.type=console
                appenders_config.disk.type=text_file
                appenders_config.disk.file_name=async_route_test/output
                appenders_config.disk.base_dir_type=0
                appenders_config.disk.enable_rolling_log_file=false
                appenders_config.disk.time_zone=UTC
            )";
            auto log = test_category_log::create_log("async_route", base + R"(
                appenders_config.screen.time_zone=UTC
                appenders_config.screen.levels=[warning,error]
                appenders_config.disk.levels=[info,warning]
                appenders_config.disk.categories_mask=[ModuleA]
            )");
            result.add_result(log.is_valid(), "create async routing log");
            if (!log.is_valid()) {
                return;
            }
            log_str.clear();
            routed_log_id_ = log.get_id();
            bq::log::register_console_callback(capture_routed_console);
            log.info(log.cat.ModuleB, "neither");
            log.force_flush();
            log.warning(log.cat.ModuleA.SystemA, u"shared {}", 42);
            log.warning(log.cat.ModuleB, "screen by category");
            log.info(log.cat.ModuleA, "disk by level");
            log.force_flush();

            log.set_appender_enable("disk", false);
            log.warning(log.cat.ModuleA, "disk muted");
            log.force_flush();
            log.set_appender_enable("disk", true);
            log.set_appender_enable("screen", false);
            log.warning(log.cat.ModuleA, "screen muted");
            log.force_flush();
            log.set_appender_enable("screen", true);

            result.add_result(log.reset_config(base + R"(
                appenders_config.screen.time_zone=UTC-0:30
                appenders_config.screen.levels=[error]
                appenders_config.disk.levels=[error]
                appenders_config.disk.categories_mask=[ModuleB]
            )"),
                "reset async routing and time zones");
            log.error(log.cat.ModuleA, "screen after reset");
            BQ_LOG_FAST_ERROR(log, log.cat.ModuleB, "separate zones {}", 17);
            log.force_flush();
            const auto screen = log_str.split("\n");
            const auto disk = bq::file_manager::read_all_text(dir + "/output_1.log").split("\n");
            result.add_result(screen.size() == 5 && disk.size() == 4, "async screen and disk record counts");
            if (screen.size() == 5 && disk.size() == 4) {
                result.add_result(screen[0] == bq::string("[async_route]\t") + disk[0]
                        && disk[0].end_with("[W]\t[ModuleA.SystemA]\tshared 42"),
                    "identical layout apart from console prefix");
                result.add_result(screen[1].end_with("screen by category") && disk[1].end_with("disk by level"), "async appender filters");
                result.add_result(screen[2].end_with("disk muted") && disk[2].end_with("screen muted"), "runtime appender enable");
                result.add_result(screen[3].end_with("screen after reset") && screen[4].begin_with("[async_route]\tUTC-0:30 ")
                        && disk[3].begin_with("UTC0 ") && screen[4].end_with("[E]\t[ModuleB]\tseparate zones 17")
                        && disk[3].end_with("[E]\t[ModuleB]\tseparate zones 17"),
                    "reconfigured appenders keep their own time zones and categories");
            }

            bq::string many = "log.thread_mode=async\n";
            for (int i = 0; i < 9; ++i) {
                char config[128];
                snprintf(config, sizeof(config), "appenders_config.out%d.type=console\nappenders_config.out%d.levels=[info]\n", i, i);
                many += config;
                if (i < 7) {
                    continue;
                }
                result.add_result(log.reset_config(many), "replace active appenders");
                log_str.clear();
                log.info(log.cat.ModuleB, "fan out");
                log.force_flush();
                const auto outputs = log_str.split("\n");
                result.add_result(outputs.size() == static_cast<size_t>(i + 1), "all console appenders receive the record");
                for (const auto& output : outputs) {
                    result.add_result(output == outputs[0] && output.end_with("[I]\t[ModuleB]\tfan out"), "identical console output after reset");
                }
            }
            bq::log::unregister_console_callback(capture_routed_console);
        }
    }
}
