#pragma once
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
#include "test_base.h"
#include "bq_log/bq_log.h"
#include "bq_log/log/log_record_reader.h"
#include "bq_log/log/log_manager.h"
#include "bq_log/types/storage/instance_storage.h"
#include "bq_log/types/storage/log_storage.h"
#include "bq_log/types/meta/meta_registry.h"
#include "test_category_log.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>
#include <initializer_list>

namespace bq {
    namespace test {
        class test_fast_log : public test_base {
            // abort() rather than assert: GCC's -Wnull-dereference needs a non-null path in release builds too.
            static bq::log_buffer& buffer_of(const bq::log& log)
            {
                bq::log_imp* imp = bq::log_manager::get_log_by_id(log.get_id());
                if (!imp) {
                    abort();
                }
                return imp->get_buffer();
            }

            static void write_fast(const bq::log& log, int32_t value)
            {
                BQ_LOG_FAST_INFO(log, "fast {}", value);
            }

            static void write_fast_level(const bq::log& log, bq::log_level level, int32_t value)
            {
                if (level == bq::log_level::warning) {
                    BQ_LOG_FAST_WARNING(log, "dynamic {}", value);
                } else {
                    BQ_LOG_FAST_INFO(log, "dynamic {}", value);
                }
            }

            static void write_fast_dynamic(const bq::log& log, const bq::string& format,
                int32_t value)
            {
                BQ_LOG_FAST_INFO(log, format, value);
            }

            class fast_writer_thread : public bq::platform::thread {
                bq::log log_;

            public:
                explicit fast_writer_thread(const bq::log& log)
                    : log_(log)
                {
                }

                void run() override
                {
                    for (int32_t i = 0; i < 100; ++i) {
                        write_fast(log_, 1000 + i);
                        log_.info("normal {}", 1000 + i);
                    }
                }
            };

            class named_writer_thread : public bq::platform::thread {
                bq::log log_;

            public:
                bool hp_without_ext_ = false;
                char thread_tag_[64] = {}; // "[tid-<id> <name>]" as layout prints it
                char thread_id_tag_[32] = {}; // "[tid-<id> "
                explicit named_writer_thread(const bq::log& log)
                    : log_(log)
                {
                    set_thread_name("bq_named_w");
                }

                void run() override
                {
                    const auto& info = buffer_of(log_).get_buffer_info_for_this_thread();
                    for (int32_t i = 0; i < 2000000 && !info.cur_block_; ++i) {
                        log_.info("named warmup {}", i);
                    }
                    hp_without_ext_ = info.cur_block_ != nullptr;
                    const auto& thread_info = bq::get_log_thread_info();
                    snprintf(thread_tag_, sizeof(thread_tag_), "[tid-%" PRIu64 " %.*s]", thread_info.thread_id_,
                        static_cast<int32_t>(thread_info.thread_name_len_), thread_info.thread_name_);
                    snprintf(thread_id_tag_, sizeof(thread_id_tag_), "[tid-%" PRIu64 " ", thread_info.thread_id_);
                    log_.info("named standard {}", 5001);
                    BQ_LOG_FAST_INFO(log_, "named fast {}", 5002);
                }
            };

            static bool decode_has_line(const bq::string& path, const char* text, const char* thread_name)
            {
                bq::tools::log_decoder decoder(path);
                while (decoder.decode() == bq::appender_decode_result::success) {
                    const auto& line = decoder.get_last_decoded_log_entry();
                    if (line.find(text) != bq::string::npos) {
                        return line.find(thread_name) != bq::string::npos;
                    }
                }
                return false;
            }

            static bool text_has_line(const bq::string& data, const char* text, const char* thread_name)
            {
                const size_t pos = data.find(text);
                if (pos == bq::string::npos) {
                    return false;
                }
                size_t line_begin = pos;
                while (line_begin > 0 && data[line_begin - 1] != '\n') {
                    --line_begin;
                }
                return data.substr(line_begin, pos - line_begin).find(thread_name) != bq::string::npos;
            }

            // A fresh log (so layout's thread name cache is empty) written by a named thread that reaches HP.
            // records of changing size cross the end of the ring many times; the inline path splits them like
            // siso_ring_buffer::alloc_write_chunk, and every one must come out whole and in order
            // BQ_LOG_FAST_* with a generated category log: the same macro takes log.cat.xxx before the format
            static void test_generated_category(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_generated_category_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                bq::test_category_log log = bq::test_category_log::create_log(name, (bq::string("log.high_perform_mode_freq_threshold_per_second=1\n") + "log.categories_mask=[ModuleA.SystemA,ModuleB]\n" + "appenders_config.test.type=text_file\n" + "appenders_config.test.levels=[all]\n" + "appenders_config.test.file_name=" + file_name + "\n" + "appenders_config.test.base_dir_type=0\n" + "appenders_config.test.enable_rolling_log_file=false\n").c_str());
                result.add_result(log.is_valid(), "generated category log create");
                if (!log.is_valid()) {
                    return;
                }
                for (int32_t i = 0; i < 3; ++i) {
                    BQ_LOG_FAST_INFO(log, "cat none {}", i);
                    BQ_LOG_FAST_INFO(log, log.cat.ModuleA.SystemA, "cat system {}", i);
                    BQ_LOG_FAST_WARNING(log, log.cat.ModuleA.SystemA.ClassA, "cat class {} {}", i, "x");
                    BQ_LOG_FAST_INFO(log, log.cat.ModuleB, "cat module b");
                    BQ_LOG_FAST_INFO(log, log.cat.ModuleA, "cat module a {}", i);
                }
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                result.add_result(data.find("[ModuleA.SystemA]\tcat system 2") != bq::string::npos, "fast category: ModuleA.SystemA");
                result.add_result(data.find("[ModuleA.SystemA.ClassA]\tcat class 2 x") != bq::string::npos, "fast category: nested category and level");
                result.add_result(data.find("[ModuleB]\tcat module b") != bq::string::npos, "fast category: no arguments");
                result.add_result(data.find("cat module a") == bq::string::npos, "fast category: masked out category is filtered");
                result.add_result(data.find("cat none") == bq::string::npos, "fast category: default category is filtered by the mask");
            }

            // The inline path looks at a reallocation request every check_interval_ticks; this makes the next write look.
            static void check_reallocation_now()
            {
                bq::fast_inline::get_thread_slot().check_counter_ = 0;
            }

            // A cached read cursor a whole lap old says the ring is full; the inline path must reload it and
            // keep the record instead of sending a record that fits to the slow path.
            static void test_stale_read_cursor_cache(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_stale_cursor_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                bq::log log = bq::log::create_log(name, (bq::string("log.high_perform_mode_freq_threshold_per_second=1\n") + "appenders_config.test.type=text_file\n" + "appenders_config.test.levels=[all]\n" + "appenders_config.test.file_name=" + file_name + "\n" + "appenders_config.test.base_dir_type=0\n" + "appenders_config.test.enable_rolling_log_file=false\n").c_str());
                result.add_result(log.is_valid(), "stale cursor log create");
                if (!log.is_valid()) {
                    return;
                }
                alignas(8) static bq::_api_fast_log_site_handle site = BQ_FAST_LOG_SITE_INITIALIZER;
                for (int32_t i = 0; i < 4; ++i) {
                    bq::fast_log_call(site, log, bq::log_level::info, "stale cursor warm");
                }
                const auto& state = bq::fast_inline::get_thread_slot().state_;
                if (~state.buffer_key != site.buffer_id || state.siso_head == nullptr) {
                    result.add_result(true, "inline path not bound on this platform, stale cursor test skipped");
                    return;
                }
                log.force_flush();
                typedef bq::fast_inline::expected_layout l;
                auto& wt_read = bq::fast_inline::cursor_at(state.siso_head, l::head_wt_reading_cursor_cache);
                const uint32_t write_cursor = bq::fast_inline::cursor_at(state.siso_head, l::head_wt_writing_cursor_cache).load_relaxed();
                wt_read.store_relaxed(write_cursor - state.unit_count);
                const bool inline_written = bq::fast_log_inline(site, bq::log_level::info, 0, [](uint8_t*) {});
                result.add_result(inline_written, "a lap old read cursor cache is reloaded on the inline path");
                result.add_result(wt_read.load_relaxed() == bq::fast_inline::cursor_at(state.siso_head, l::head_reading_cursor).load_relaxed(),
                    "the reloaded cache matches the consumer's cursor");
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                size_t lines = 0;
                for (size_t pos = data.find("stale cursor warm"); pos != bq::string::npos; pos = data.find("stale cursor warm", pos + 1)) {
                    ++lines;
                }
                result.add_result(lines == 5, "every record arrives (%" PRIu64 " of 5)", static_cast<uint64_t>(lines));
            }

            // The inline path reads a site relaxed, so on a weakly ordered CPU it can see the published level word before
            // the other fields. Each such field still holding its initial value must send the call to the slow path.
            static void test_partially_visible_site(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_partial_site_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                bq::log log = bq::log::create_log(name, (bq::string("log.high_perform_mode_freq_threshold_per_second=1\n") + "appenders_config.test.type=text_file\n" + "appenders_config.test.levels=[all]\n" + "appenders_config.test.file_name=" + file_name + "\n" + "appenders_config.test.base_dir_type=0\n" + "appenders_config.test.enable_rolling_log_file=false\n").c_str());
                result.add_result(log.is_valid(), "partial site log create");
                if (!log.is_valid()) {
                    return;
                }
                alignas(8) static bq::_api_fast_log_site_handle site = BQ_FAST_LOG_SITE_INITIALIZER;
                for (int32_t i = 0; i < 4; ++i) {
                    bq::fast_log_call(site, log, bq::log_level::info, "partial site warm");
                }
                const auto& state = bq::fast_inline::get_thread_slot().state_;
                if (~state.buffer_key != site.buffer_id || state.siso_head == nullptr) {
                    result.add_result(true, "inline path not bound on this platform, partial site test skipped");
                    return;
                }
                result.add_result(bq::fast_log_inline(site, bq::log_level::info, 0, [](uint8_t*) {}), "the complete site writes inline");
                typedef bq::fast_inline::expected_layout l;
                const auto& writing = bq::fast_inline::cursor_at(state.siso_head, l::head_wt_writing_cursor_cache);
                alignas(8) bq::_api_fast_log_site_handle no_meta = site;
                no_meta.format_meta_addr = 0;
                const uint32_t before_meta = writing.load_relaxed();
                result.add_result(!bq::fast_log_inline(no_meta, bq::log_level::info, 0, [](uint8_t*) {}) && writing.load_relaxed() == before_meta,
                    "a site whose meta address is not visible yet takes the slow path and writes nothing");
                alignas(8) bq::_api_fast_log_site_handle no_buffer = site;
                no_buffer.buffer_id = 0;
                const uint32_t before_buffer = writing.load_relaxed();
                result.add_result(!bq::fast_log_inline(no_buffer, bq::log_level::info, 0, [](uint8_t*) {}) && writing.load_relaxed() == before_buffer,
                    "a site whose buffer id is not visible yet takes the slow path and writes nothing");
                alignas(8) bq::_api_fast_log_site_handle no_level = site;
                no_level.level_word = &bq::fast_inline::fast_inline_state<>::no_level;
                result.add_result(!bq::fast_log_inline(no_level, bq::log_level::info, 0, [](uint8_t*) {}), "a site whose level word is not visible yet takes the slow path");
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                size_t lines = 0;
                for (size_t pos = data.find("partial site warm"); pos != bq::string::npos; pos = data.find("partial site warm", pos + 1)) {
                    ++lines;
                }
                result.add_result(lines == 5, "only the complete site's records arrive (%" PRIu64 " of 5)", static_cast<uint64_t>(lines));
            }

            // The inline path stores the raw counter and the consumer converts it. Headers up to 2.8.4 (layout 4) and the
            // slow path store epoch milliseconds; the core reads both, record by record, even within one ring.
            static void test_counter_records(test_result& result)
            {
                bq::_api_fast_log_layout layout4 = {};
                bq::_api_fast_log_layout layout5 = {};
                const bool has4 = bq::api::__api_fast_log_get_layout(&layout4, 4);
                const bool has5 = bq::api::__api_fast_log_get_layout(&layout5, BQ_FAST_LOG_LAYOUT_VERSION);
                result.add_result(has4 && layout4.layout_version == 4, "counter records: a 2.8.4 header gets the layout it asks for");
                result.add_result(has5 && layout5.layout_version == BQ_FAST_LOG_LAYOUT_VERSION, "counter records: the current header gets its layout");
                layout4.layout_version = layout5.layout_version;
                result.add_result(memcmp(&layout4, &layout5, sizeof(layout4)) == 0, "counter records: layouts 4 and 5 differ only in their version");
                result.add_result(!bq::api::__api_fast_log_get_layout(&layout4, 3), "counter records: a header older than layout 4 is refused");
                layout4.layout_version = 4;
                result.add_result(!bq::fast_inline::is_expected_layout(layout4), "counter records: the current header writes inline only to a core that answers layout 5");

                bq::platform::fast_clock_anchor anchor;
                uint64_t probe = 0;
                if (!bq::platform::fast_clock_read_counter(probe) || !bq::platform::fast_clock_get_anchor(anchor)) {
                    result.add_result(true, "no anchored hardware counter here, counter record test skipped");
                    return;
                }
                // one ring holding epoch records (old headers, the slow path) and counter records (the inline path)
                bq::log_buffer_config config;
                config.log_name = "fast_mode_counter_records";
                config.log_categories_name = { "" };
                config.need_recovery = false;
                config.policy = bq::log_memory_policy::auto_expand_when_full;
                bq::log_buffer buffer(config);
                const uint8_t arg_type = static_cast<uint8_t>(bq::log_arg_type_enum::int32_type);
                const bq::fast_format_meta* format = buffer.register_fast_log_format("time {}", 7,
                    static_cast<uint8_t>(bq::log_level::info), 0, static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type), &arg_type, 1);
                const uint64_t before_ms = bq::platform::high_performance_epoch_ms();
                for (int32_t i = 0; i < 6; ++i) {
                    auto handle = buffer.test_alloc_fast_record(format, sizeof(int32_t));
                    if (handle.result != bq::enum_buffer_result_code::success) {
                        continue;
                    }
                    if (i % 2 == 1) {
                        uint64_t counter = 0;
                        bq::platform::fast_clock_read_counter(counter);
                        reinterpret_cast<bq::log_head_fast_def*>(handle.data_addr)->timestamp_epoch = bq::log_head_base_def::set_fast_counter(counter);
                    }
                    memcpy(handle.data_addr + sizeof(bq::log_head_fast_def), &i, sizeof(i));
                    buffer.commit_write_chunk(handle);
                }
                const uint64_t after_ms = bq::platform::high_performance_epoch_ms();
                bq::platform::fast_clock_thread_cache clock = {};
                bq::array<uint8_t, bq::aligned_allocator<uint8_t, 8>> converted;
                int32_t read = 0;
                int32_t counters = 0;
                int32_t in_time = 0;
                for (int32_t attempt = 0; attempt < 64 && read < 6; ++attempt) {
                    auto chunk = buffer.read_chunk();
                    bq::scoped_log_buffer_handle<bq::log_buffer> guard(buffer, chunk);
                    if (chunk.result != bq::enum_buffer_result_code::success) {
                        continue;
                    }
                    ++read;
                    uint64_t word = 0;
                    memcpy(&word, chunk.data_addr, sizeof(word));
                    counters += bq::log_head_base_def::is_counter(word) ? 1 : 0;
                    bq::log_entry_handle entry(chunk.data_addr, chunk.data_size);
                    if (bq::log_record_reader::read(buffer, chunk.data_addr, chunk.data_size, converted, entry)) {
                        const uint64_t ms = entry.get_log_head().timestamp_epoch;
                        in_time += (ms + 2 >= before_ms && ms <= after_ms + 2) ? 1 : 0;
                    }
                }
                result.add_result(read == 6 && counters == 3, "counter records: epoch and counter records share one ring (%" PRId32 " read, %" PRId32 " counters)", read, counters);
                result.add_result(in_time == 6, "counter records: every record converts to the millisecond it was written (%" PRId32 " of 6)", in_time);

                // the inline path itself: the record carries the counter read during the call
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_counter_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                bq::log log = bq::log::create_log(name, (bq::string("log.high_perform_mode_freq_threshold_per_second=1\n") + "appenders_config.test.type=text_file\n" + "appenders_config.test.levels=[all]\n" + "appenders_config.test.file_name=" + file_name + "\n" + "appenders_config.test.base_dir_type=0\n" + "appenders_config.test.enable_rolling_log_file=false\n").c_str());
                result.add_result(log.is_valid(), "counter records: log create");
                if (!log.is_valid()) {
                    return;
                }
                alignas(8) static bq::_api_fast_log_site_handle site = BQ_FAST_LOG_SITE_INITIALIZER;
                for (int32_t i = 0; i < 4; ++i) {
                    bq::fast_log_call(site, log, bq::log_level::info, "counter inline");
                }
                const auto& state = bq::fast_inline::get_thread_slot().state_;
                if (~state.buffer_key != site.buffer_id || state.siso_head == nullptr) {
                    result.add_result(true, "inline path not bound on this platform, inline counter test skipped");
                    return;
                }
                typedef bq::fast_inline::expected_layout l;
                const uint32_t index = bq::fast_inline::cursor_at(state.siso_head, l::head_wt_writing_cursor_cache).load_relaxed() & (state.unit_count - 1);
                // no arguments: the chunk head and the 16 byte record head take 3 blocks
                const uint8_t* record = state.unit_count - index < 3 ? state.siso_units : state.siso_units + (static_cast<size_t>(index) << l::block_size_log2) + l::chunk_data_offset;
                uint64_t counter_before = 0;
                uint64_t counter_after = 0;
                bq::platform::fast_clock_read_counter(counter_before);
                const bool written = bq::fast_log_inline(site, bq::log_level::info, 0, [](uint8_t*) {});
                bq::platform::fast_clock_read_counter(counter_after);
                uint64_t word = 0;
                memcpy(&word, record, sizeof(word));
                const uint64_t counter = bq::log_head_base_def::get_counter(word);
                result.add_result(written && bq::log_head_base_def::is_fast(word) && bq::log_head_base_def::is_counter(word)
                        && counter >= counter_before && counter <= counter_after,
                    "counter records: the inline path stores the counter of the call");
                uint64_t ms = 0;
                const uint64_t now_ms = bq::platform::high_performance_epoch_ms();
                result.add_result(bq::platform::fast_clock_counter_to_epoch_ms(clock, counter, ms) && ms + 2 >= now_ms && ms <= now_ms + 2,
                    "counter records: the stored counter converts to the call's millisecond");
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                size_t lines = 0;
                for (size_t pos = data.find("counter inline"); pos != bq::string::npos; pos = data.find("counter inline", pos + 1)) {
                    ++lines;
                }
                result.add_result(lines == 5, "counter records: every record arrives (%" PRIu64 " of 5)", static_cast<uint64_t>(lines));
            }

            // With a log worker alive, the worker keeps the clock's anchor fresh, so a normal mode logging thread
            // never re-takes it; the inline fast path reads only the counter. No system clock read on either.
            static void test_clock_off_logging_thread(test_result& result)
            {
                uint64_t counter = 0;
                if (!bq::platform::fast_clock_read_counter(counter)) {
                    result.add_result(true, "fast clock not available, clock off logging thread test skipped");
                    return;
                }
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_clock_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                bq::log log = bq::log::create_log(name, (bq::string("log.high_perform_mode_freq_threshold_per_second=1\n") + "appenders_config.test.type=text_file\n" + "appenders_config.test.levels=[all]\n" + "appenders_config.test.file_name=" + file_name + "\n" + "appenders_config.test.base_dir_type=0\n" + "appenders_config.test.enable_rolling_log_file=false\n").c_str());
                result.add_result(log.is_valid(), "clock test log create");
                if (!log.is_valid()) {
                    return;
                }
                bq::platform::fast_clock_stats before = {};
                bq::platform::fast_clock_get_stats(before);
                uint32_t normal_renewals = 0;
                uint64_t records = 0;
                std::thread writer([&]() {
                    // warm up: the first records of a thread may run before the worker has taken any anchor
                    for (int32_t i = 0; i < 100; ++i) {
                        BQ_LOG_FAST_INFO(log, "clock warm {}", i);
                        log.info("clock warm normal {}", i);
                    }
                    bq::platform::thread::sleep(100);
                    const uint32_t normal_from = bq::platform::epoch_ms_cache_.renewals_;
                    const uint64_t end_ms = bq::platform::system_epoch_ms() + (BQ_FAST_CLOCK_RESYNC_INTERVAL_MS * 5) / 2;
                    while (bq::platform::system_epoch_ms() < end_ms) {
                        for (int32_t i = 0; i < 64; ++i) {
                            BQ_LOG_FAST_INFO(log, "clock fast {}", static_cast<int32_t>(records));
                            log.info("clock normal {}", static_cast<int32_t>(records));
                            ++records;
                        }
                        bq::platform::thread::sleep(1);
                    }
                    normal_renewals = bq::platform::epoch_ms_cache_.renewals_ - normal_from;
                });
                writer.join();
                log.force_flush();
                bq::platform::fast_clock_stats after = {};
                bq::platform::fast_clock_get_stats(after);
                result.add_result(normal_renewals == 0, "normal mode logging thread never takes the anchor (%" PRIu32 " renewals, %" PRIu64 " records)", normal_renewals, records);
                result.add_result(after.renewals_ > before.renewals_, "the worker took it instead (%" PRIu64 " anchors)", after.renewals_ - before.renewals_);
                result.add_result(after.unavailable_reads_ == before.unavailable_reads_, "no read fell back to the system clock (%" PRIu64 ")", after.unavailable_reads_ - before.unavailable_reads_);
            }

            static void test_inline_wrap(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_wrap_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                bq::log log = bq::log::create_log(name, (bq::string("log.buffer_size=4096\n") + "log.high_perform_mode_freq_threshold_per_second=1\n" + "appenders_config.test.type=text_file\n" + "appenders_config.test.levels=[all]\n" + "appenders_config.test.file_name=" + file_name + "\n" + "appenders_config.test.base_dir_type=0\n" + "appenders_config.test.enable_rolling_log_file=false\n").c_str());
                result.add_result(log.is_valid(), "inline wrap log create");
                if (!log.is_valid()) {
                    return;
                }
                const bq::string padding("abcdefghijklmnopqrstuvwxyz0123456789");
                constexpr int32_t count = 20000;
                for (int32_t i = 0; i < count; ++i) {
                    BQ_LOG_FAST_INFO(log, "wrap {} {}", i, padding.substr(0, static_cast<size_t>(i % 37)));
                }
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                int32_t expected = 0;
                bool whole = true;
                size_t pos = 0;
                char line[128];
                while (expected < count) {
                    snprintf(line, sizeof(line), "wrap %" PRId32 " ", expected);
                    const size_t found = data.find(line, pos);
                    if (found == bq::string::npos) {
                        break;
                    }
                    const size_t text_begin = found + strlen(line);
                    const size_t text_len = static_cast<size_t>(expected % 37);
                    const size_t line_end = data.find("\n", text_begin);
                    whole = whole && line_end != bq::string::npos && line_end - text_begin == text_len
                        && memcmp(data.c_str() + text_begin, padding.c_str(), text_len) == 0;
                    pos = text_begin;
                    ++expected;
                }
                result.add_result(expected == count, "inline wrap: every record in order (%" PRId32 " of %" PRId32 ")", expected, count);
                result.add_result(whole, "inline wrap: every record whole");
            }

            static void test_hp_thread_info(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_thread_info_%" PRIu64,
                    bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                const bq::string config = bq::string("appenders_config.test.type=text_file\n")
                    + "appenders_config.test.levels=[all]\n"
                    + "appenders_config.test.file_name=" + file_name + "\n"
                    + "appenders_config.test.base_dir_type=0\n"
                    + "appenders_config.test.enable_rolling_log_file=false\n"
                    + "appenders_config.compressed.type=compressed_file\n"
                    + "appenders_config.compressed.levels=[all]\n"
                    + "appenders_config.compressed.file_name=" + file_name + "_compressed\n"
                    + "appenders_config.compressed.enable_rolling_log_file=false\n"
                    + "log.thread_mode=async\n"
                    + "log.high_perform_mode_freq_threshold_per_second=1\n"
                    + "snapshot.buffer_size=65536\n";
                bq::log log = bq::log::create_log(name, config);
                named_writer_thread writer(log);
                writer.start();
                writer.join();
                result.add_result(writer.hp_without_ext_, "named thread reaches hp");
                log.force_flush();
                const char* tag = writer.thread_tag_;
                // The text layout is shared and caches names by thread id, which the OS may reuse, so only the id is checked here.
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                result.add_result(text_has_line(data, "named standard 5001", writer.thread_id_tag_), "hp standard record thread id in text");
                result.add_result(text_has_line(data, "named fast 5002", writer.thread_id_tag_), "hp fast record thread id in text");
                const bq::string snapshot = log.take_snapshot("localtime");
                result.add_result(text_has_line(snapshot, "named standard 5001", tag), "hp standard record thread info in snapshot");
                const bq::string compressed_path = TO_ABSOLUTE_PATH(file_name + "_compressed_1.logcompr", 0);
                result.add_result(decode_has_line(compressed_path, "named standard 5001", tag), "hp standard record thread info in compressed file");
                result.add_result(decode_has_line(compressed_path, "named fast 5002", tag), "hp fast record thread info in compressed file");
            }

            // a category argument of the same base type as a generated log's log.cat.xxx
            static void write_fast_category(const bq::log& log, uint32_t category, int32_t value)
            {
                if (category == 0) {
                    BQ_LOG_FAST_INFO(log, bq::log_category_base<0>(), "category {} {}", category, value);
                } else {
                    BQ_LOG_FAST_INFO(log, bq::log_category_base<1>(), "category {} {}", category, value);
                }
            }

            // The inline level check reads only the call site's level word: it must follow reset_config and category masks.
            static void test_site_level_word(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_site_level_%" PRIu64,
                    bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                const bq::string base_config = bq::string("appenders_config.test.type=text_file\n")
                    + "appenders_config.test.levels=[all]\n"
                    + "appenders_config.test.file_name=" + file_name + "\n"
                    + "appenders_config.test.base_dir_type=0\n"
                    + "appenders_config.test.enable_rolling_log_file=false\n"
                    + "log.thread_mode=async\n"
                    + "log.high_perform_mode_freq_threshold_per_second=1\n";
                const char* categories[] = { "ModuleA", "ModuleB" };
                uint64_t log_id = bq::api::__api_create_log(name, (base_config + "log.categories_mask=[ModuleA,ModuleB]\n").c_str(), 2, categories);
                (void)log_id;
                bq::log log = bq::log::get_log_by_name(name);
                result.add_result(log.is_valid(), "site level log create");
                if (!log.is_valid()) {
                    return;
                }
                bq::_api_fast_log_site_handle unregistered = BQ_FAST_LOG_SITE_INITIALIZER;
                result.add_result(*unregistered.level_word == 0, "unregistered site fails the inline level check");
                // flush before each reset_config: the worker filters by the current mask, so records still in the buffer
                // would be judged by the new configuration
                write_fast_category(log, 0, 1);
                write_fast_category(log, 1, 2);
                log.force_flush();
                bq::api::__api_log_reset_config(name, (base_config + "log.categories_mask=[ModuleA]\n").c_str());
                write_fast_category(log, 0, 3);
                write_fast_category(log, 1, 4);
                log.force_flush();
                bq::api::__api_log_reset_config(name, (base_config + "log.categories_mask=[ModuleA,ModuleB]\nappenders_config.test.levels=[error]\n").c_str());
                write_fast_category(log, 0, 5);
                log.force_flush();
                bq::api::__api_log_reset_config(name, (base_config + "log.categories_mask=[ModuleA,ModuleB]\n").c_str());
                write_fast_category(log, 1, 6);
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                result.add_result(data.find("category 0 1") != bq::string::npos && data.find("category 1 2") != bq::string::npos,
                    "site level word: both categories enabled");
                result.add_result(data.find("category 0 3") != bq::string::npos && data.find("category 1 4") == bq::string::npos,
                    "site level word: category disabled by reset_config");
                result.add_result(data.find("category 0 5") == bq::string::npos, "site level word: level disabled by reset_config");
                result.add_result(data.find("category 1 6") != bq::string::npos, "site level word: re-enabled by reset_config");
            }

            // A site whose registration the registry refuses must write through the ordinary log path
            // and must not repeat the registration: otherwise every call would add the format
            // normalization, the allocation and the registry lock on top of the ordinary path.
            static void test_meta_capacity_refusal(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_capacity_%" PRIu64,
                    bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                const bq::string config = bq::string("appenders_config.test.type=text_file\n")
                    + "appenders_config.test.levels=[all]\n"
                    + "appenders_config.test.file_name=" + file_name + "\n"
                    + "appenders_config.test.base_dir_type=0\n"
                    + "appenders_config.test.enable_rolling_log_file=false\n"
                    + "log.thread_mode=async\n";
                bq::log log = bq::log::create_log(name, config);
                result.add_result(log.is_valid(), "capacity refusal: log create");
                if (!log.is_valid()) {
                    return;
                }
                auto& registry = bq::meta_registry::instance();
                const uint32_t saved_max_entries = registry.max_entries();
                // a full registry: every format this test registers is refused
                registry.test_set_max_entries(static_cast<uint32_t>(registry.test_entry_count()));
                bq::_api_fast_log_site_handle site = BQ_FAST_LOG_SITE_INITIALIZER;
                const bq::string format = "capacity refused {}";
                const uint32_t registers_before = registry.test_register_count();
                result.add_result(bq::fast_log_call(site, log, bq::log_level::info, format, int32_t(11)),
                    "capacity refusal: the first call writes through the ordinary path");
                result.add_result(site.format_meta_addr == bq::fast_log_refused_meta,
                    "capacity refusal: the site is marked refused");
                const uint32_t registers_after_first = registry.test_register_count();
                result.add_result(registers_after_first == registers_before + 1,
                    "capacity refusal: one registration attempt for the refused site");
                result.add_result(bq::fast_log_call(site, log, bq::log_level::info, format, int32_t(12)),
                    "capacity refusal: the second call writes through the ordinary path");
                result.add_result(registry.test_register_count() == registers_after_first,
                    "capacity refusal: a refused site does not register again");
                // several rounds, each with a fresh site and threads released together: the threads that
                // lose the site lock must find the refusal and take the ordinary path, never write
                // through a site that has no buffer
                const bq::string race_format = "capacity refused race {}";
                std::atomic<int32_t> race_written { 0 };
                for (int32_t round = 0; round < 8; ++round) {
                    bq::_api_fast_log_site_handle race_site = BQ_FAST_LOG_SITE_INITIALIZER;
                    std::atomic<int32_t> race_go { 0 };
                    std::vector<std::thread> race_threads;
                    for (int32_t t = 0; t < 8; ++t) {
                        race_threads.emplace_back(
                            [&race_site, &log, &race_format, &race_written, &race_go, t, round]() {
                                while (race_go.load() == 0) {
                                }
                                for (int32_t i = 0; i < 50; ++i) {
                                    const int32_t value = round * 100000 + t * 1000 + i;
                                    if (bq::fast_log_call(race_site, log, bq::log_level::info, race_format, value)) {
                                        race_written.fetch_add(1);
                                    }
                                }
                            });
                    }
                    race_go.store(1);
                    for (auto& race_thread : race_threads) {
                        race_thread.join();
                    }
                }
                result.add_result(race_written.load() == 8 * 8 * 50,
                    "capacity refusal: every racing call wrote through the ordinary path");
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                result.add_result(data.find("capacity refused 11") != bq::string::npos
                        && data.find("capacity refused 12") != bq::string::npos,
                    "capacity refusal: both calls are in the log file");
                result.add_result(data.find("capacity refused race 0") != bq::string::npos
                        && data.find("capacity refused race 707049") != bq::string::npos,
                    "capacity refusal: the first and last racing records are in the log file");
                registry.test_set_max_entries(bq::max_value(saved_max_entries,
                    static_cast<uint32_t>(registry.test_entry_count())));
            }

            // An anchor in 2001 at counter 1e6, ticking at 10 MHz: no counter of this boot maps to that time.
            static bq::platform::fast_clock_anchor recovery_anchor()
            {
                bq::platform::fast_clock_anchor anchor;
                anchor.counter_ = 1000000;
                anchor.epoch_ns_ = UINT64_C(1000000000000000000);
                anchor.frequency_ = 10000000;
                return anchor;
            }

            // 5.0005 s after the anchor: away from a millisecond boundary, where the rounding of the rate could tip it
            static uint64_t recovery_counter()
            {
                return recovery_anchor().counter_ + 5 * recovery_anchor().frequency_ + 5000;
            }

            static uint64_t recovery_counter_epoch_ms()
            {
                return recovery_anchor().epoch_ns_ / 1000000 + 5000;
            }

            // Writes the anchor fields of a meta record file's head (offsetof(meta_record_head, clock_counter) is 32).
            static bool write_meta_clock_anchor(const bq::string& path, const bq::platform::fast_clock_anchor& anchor)
            {
                uint64_t fields[4] = { anchor.counter_, anchor.epoch_ns_, anchor.frequency_, 0 };
                fields[3] = bq::util::get_hash_64(fields, 3 * sizeof(uint64_t));
                auto file = bq::file_manager::instance().open_file(path, bq::file_open_mode_enum::read_write);
                if (!file.is_valid()) {
                    return false;
                }
                const size_t written = bq::file_manager::instance().write_file(file, fields, sizeof(fields), bq::file_manager::seek_option::begin, 32);
                bq::file_manager::instance().close_file(file);
                return written == sizeof(fields);
            }

            static void test_recovery(test_result& result)
            {
                if (!recovery_available()) {
                    return;
                }
                if (auto* inst0 = bq::instance_storage::get()) {
                    inst0->test_begin_new_run(); // simulate a relaunch
                }
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_recovery_%" PRIu64,
                    bq::platform::high_performance_epoch_ms());
                bq::log_buffer_config config;
                config.log_name = name;
                config.log_categories_name = { "" };
                config.need_recovery = true;
                config.policy = bq::log_memory_policy::auto_expand_when_full;
                auto storage = bq::log_storage::create(config.log_name, true);
                config.storage = storage.get();
                const uint16_t old_version = [&]() {
                    bq::log_buffer buffer(config);
                    result.add_result(bq::meta_registry::instance().enable_meta_records(),
                        "fast recovery meta records enabled");
                    uint8_t arg_type = static_cast<uint8_t>(bq::log_arg_type_enum::int32_type);
                    const bq::fast_format_meta* first = nullptr;
                    const bq::fast_format_meta* last = nullptr;
                    for (uint32_t i = 0; i < 1600; ++i) {
                        const auto* meta = buffer.register_fast_log_format("recover {}", 10,
                            static_cast<uint8_t>(bq::log_level::info), 0,
                            static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type),
                            &arg_type, 1);
                        if (i == 0) {
                            first = meta;
                        }
                        last = meta;
                    }
                    result.add_result(first && last && first == last,
                        "fast recovery dedupe: 1600 same-format registrations return one pointer");
                    // distinct formats cross the 1 MiB segment boundary: each recorded
                    // entry is 16 + align_8(40 + len + 1) bytes, so 20000 of them exceed it
                    // (the platform cap can be lower than that: raise it for this test)
                    const uint32_t saved_max_entries = bq::meta_registry::instance().max_entries();
                    bq::meta_registry::instance().test_set_max_entries(
                        static_cast<uint32_t>(bq::meta_registry::instance().test_entry_count()) + 20000 + 8);
                    char format_buf[64];
                    const auto* seg_cross = static_cast<const bq::fast_format_meta*>(nullptr);
                    for (uint32_t i = 0; i < 20000; ++i) {
                        int32_t len = snprintf(format_buf, sizeof(format_buf), "recover %u", i);
                        const auto* meta = buffer.register_fast_log_format(format_buf, static_cast<uint32_t>(len),
                            static_cast<uint8_t>(bq::log_level::info), 0,
                            static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type),
                            &arg_type, 1);
                        if (i == 0) {
                            seg_cross = meta;
                        }
                    }
                    bq::array<char> large_format;
                    large_format.fill_uninitialized(1100000); // larger than BQ_LOG_META_SEGMENT_SIZE - head
                    memset(&large_format[0], 'z', large_format.size());
                    const auto* large = buffer.register_fast_log_format(&large_format[0],
                        static_cast<uint32_t>(large_format.size()),
                        static_cast<uint8_t>(bq::log_level::info), 0,
                        static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type),
                        &arg_type, 1);
                    bq::meta_registry::instance().test_set_max_entries(bq::max_value(saved_max_entries,
                        static_cast<uint32_t>(bq::meta_registry::instance().test_entry_count())));
                    result.add_result(seg_cross != nullptr, "fast recovery distinct formats register");
                    result.add_result(large != nullptr, "fast recovery oversize metadata register");
                    auto* inst = bq::instance_storage::get();
                    const bq::string meta_dir = inst ? inst->meta_dir() : bq::string();
                    char seg0_name[32];
                    char seg1_name[32];
                    snprintf(seg0_name, sizeof(seg0_name), "%" PRIu16 ".mmap", buffer.get_version());
                    snprintf(seg1_name, sizeof(seg1_name), "%" PRIu16 "_1.mmap", buffer.get_version());
                    result.add_result(bq::file_manager::is_file(bq::file_manager::combine_path(meta_dir, seg0_name)),
                        "fast recovery first segment persisted");
                    result.add_result(bq::file_manager::is_file(bq::file_manager::combine_path(meta_dir, seg1_name)),
                        "fast recovery multiple segments persisted");
                    // the 1.1 MB format cannot fit in a fresh 1 MiB segment: it gets an
                    // own exact-capacity segment; find it by its oversized committed size
                    bool found_large_segment = false;
                    char version_prefix[16];
                    snprintf(version_prefix, sizeof(version_prefix), "%" PRIu16 "_", buffer.get_version());
                    bq::meta_registry::instance().test_flush_meta_records();
                    for (const auto& file_name : bq::file_manager::get_sub_dirs_and_files_name(meta_dir)) {
                        if (file_name.find(version_prefix) != 0) {
                            continue;
                        }
                        auto file = bq::file_manager::instance().open_file(bq::file_manager::combine_path(meta_dir, file_name), bq::file_open_mode_enum::read);
                        if (!file.is_valid()) {
                            continue;
                        }
                        struct head_layout {
                            uint64_t magic;
                            uint32_t format_version;
                            uint16_t run_version;
                            uint16_t segment_index;
                            uint64_t run_serial;
                            uint32_t committed_size;
                        } head;
                        bq::file_manager::instance().read_file(file, &head, sizeof(head), bq::file_manager::seek_option::begin, 0);
                        bq::file_manager::instance().close_file(file);
                        if (head.committed_size > 1024 * 1024) {
                            found_large_segment = true;
                        }
                    }
                    result.add_result(found_large_segment, "fast recovery oversize metadata gets own segment");
                    auto& tls = bq::log_tls_info__get_direct().get_buffer_info(&buffer);
                    tls.fast_mode_ = true;
                    tls.cur_block_ = buffer.alloc_new_hp_block();
                    const bq::fast_format_meta* formats[] = { first, seg_cross, large };
                    for (int32_t i = 0; i < 3; ++i) {
                        auto seq = bq::tools::make_size_seq<false>(int32_t(73 + i));
                        auto handle = buffer.alloc_write_chunk(
                            static_cast<uint32_t>(sizeof(bq::log_head_fast_def) + seq.get_total()),
                            bq::platform::high_performance_epoch_ms());
                        result.add_result(handle.result == bq::enum_buffer_result_code::success,
                            "fast recovery write");
                        if (formats[i] && handle.result == bq::enum_buffer_result_code::success) {
                            auto& head = *reinterpret_cast<bq::log_head_fast_def*>(handle.data_addr);
                            head.timestamp_epoch = bq::log_head_base_def::set_fast(
                                bq::platform::high_performance_epoch_ms());
                            head.format_meta_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(formats[i]));
                            bq::impl::_do_log_args_fill<false>(handle.data_addr + sizeof(head),
                                seq, int32_t(73 + i));
                        }
                        buffer.commit_write_chunk(handle);
                    }
                    auto damaged = buffer.alloc_write_chunk(
                        sizeof(bq::log_head_fast_def), bq::platform::high_performance_epoch_ms());
                    if (damaged.result == bq::enum_buffer_result_code::success) {
                        auto& head = *reinterpret_cast<bq::log_head_fast_def*>(damaged.data_addr);
                        head.timestamp_epoch = bq::log_head_base_def::set_fast(
                            bq::platform::high_performance_epoch_ms());
                        head.format_meta_addr = 1;
                    }
                    buffer.commit_write_chunk(damaged);
                    // a counter record, converted on recovery with the anchor saved by the run that wrote it
                    auto seq = bq::tools::make_size_seq<false>(int32_t(76));
                    auto counted = buffer.alloc_write_chunk(
                        static_cast<uint32_t>(sizeof(bq::log_head_fast_def) + seq.get_total()),
                        bq::platform::high_performance_epoch_ms());
                    if (first && counted.result == bq::enum_buffer_result_code::success) {
                        auto& head = *reinterpret_cast<bq::log_head_fast_def*>(counted.data_addr);
                        head.timestamp_epoch = bq::log_head_base_def::set_fast_counter(recovery_counter());
                        head.format_meta_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(first));
                        bq::impl::_do_log_args_fill<false>(counted.data_addr + sizeof(head), seq, int32_t(76));
                    }
                    buffer.commit_write_chunk(counted);
                    return buffer.get_version();
                }();
                auto* inst = bq::instance_storage::get();
                const bq::string meta_dir = inst ? inst->meta_dir() : bq::string();
                char seg0_name[32];
                snprintf(seg0_name, sizeof(seg0_name), "%" PRIu16 ".mmap", old_version);
                const bq::string seg0_path = bq::file_manager::combine_path(meta_dir, seg0_name);
                if (auto* inst1 = bq::instance_storage::get()) {
                    inst1->test_begin_new_run(); // the second buffer construction is the relaunch
                }
                // Moves the meta records to the new run, which closes the old run's files, then stands in for an
                // anchor of another boot: the current clock maps that run's counters to a different time.
                const uint8_t recover_arg_type = static_cast<uint8_t>(bq::log_arg_type_enum::int32_type);
                bq::meta_registry::instance().register_format("recover {}", 10, static_cast<uint8_t>(bq::log_level::info), 0,
                    static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type), &recover_arg_type, 1);
                result.add_result(write_meta_clock_anchor(seg0_path, recovery_anchor()), "fast recovery: previous run's anchor replaced");
                {
                    bq::log_buffer buffer(config);
                    const auto& thread_info = bq::get_log_thread_info();
                    bool found_first = false;
                    bool found_second = false;
                    bool found_large = false;
                    bool found_recovery_error = false;
                    bool found_counter = false;
                    bq::array<uint8_t, bq::aligned_allocator<uint8_t, 8>> converted;
                    for (int32_t i = 0; i < 64; ++i) {
                        auto chunk = buffer.read_chunk();
                        bq::scoped_log_buffer_handle<bq::log_buffer> guard(buffer, chunk);
                        if (chunk.result != bq::enum_buffer_result_code::success) {
                            continue;
                        }
                        bq::log_entry_handle entry(chunk.data_addr, chunk.data_size);
                        if (bq::log_record_reader::read(buffer, chunk.data_addr, chunk.data_size,
                                converted, entry)) {
                            const bool valid = entry.validate()
                                && entry.get_log_head().log_thread_id == thread_info.thread_id_
                                && entry.get_ext_head().thread_name_len_ == thread_info.thread_name_len_
                                && entry.get_log_head().level == static_cast<uint8_t>(bq::log_level::info);
                            const uint8_t first_arg = entry.is_fast_layout() ? entry.get_fast_args_data()[0] : entry.get_log_args_data()[4];
                            found_first |= valid && first_arg == 73;
                            found_second |= valid && first_arg == 74;
                            found_large |= valid && entry.get_log_head().log_format_data_len == 1100000
                                && first_arg == 75;
                            found_counter |= valid && first_arg == 76 && entry.get_log_head().timestamp_epoch == recovery_counter_epoch_ms();
                        } else if (bq::log_record_reader::make_recovery_error(buffer,
                                       chunk.data_addr, chunk.data_size, converted, entry)) {
                            found_recovery_error = entry.validate()
                                && entry.get_level() == bq::log_level::warning
                                && bq::string(entry.get_format_string_data(),
                                       entry.get_log_head().log_format_data_len)
                                        .find("fast log recovery failed")
                                    != bq::string::npos;
                        }
                    }
                    result.add_result(found_first && found_second,
                        "fast recovery reads metadata from multiple segments");
                    result.add_result(found_large, "fast recovery reads oversize metadata");
                    result.add_result(found_recovery_error,
                        "fast recovery corrupt metadata warning record");
                    result.add_result(found_counter, "fast recovery converts a counter with the anchor of the run that wrote it");
                }
                // The previous run's segments stay within the recovery window
                // (cur - old_version <= 16); only enable_meta_records of a run further
                // than MAX_RECOVERY_VERSION_RANGE ahead retires them
                result.add_result(bq::file_manager::is_file(seg0_path),
                    "fast recovery segments kept within recovery window");
            }

            // normal records add a byte: 1 when oversize
            struct recovery_cross_record {
                uint32_t lifetime_;
                uint32_t thread_;
                uint32_t seq_;
            };

            static constexpr uint32_t recovery_cross_lifetimes = 3;
            static constexpr uint32_t recovery_cross_threads = 3;
            static constexpr uint32_t recovery_cross_records = 3000;

            static bq::log_buffer_config recovery_cross_config(const char* name)
            {
                bq::log_buffer_config config;
                config.log_name = name;
                config.log_categories_name = { "" };
                config.need_recovery = true;
                config.policy = bq::log_memory_policy::auto_expand_when_full;
                config.high_frequency_threshold_per_second = 1000;
                static bq::array<bq::unique_ptr<bq::log_storage>> storages;
                auto storage = bq::log_storage::create(config.log_name, true);
                config.storage = storage.get();
                storages.push_back(bq::move(storage));
                return config;
            }

            // fast and normal records interleaved, with LP fallback, oversize records and compaction
            static void write_recovery_cross(bq::log_buffer& buffer, const bq::fast_format_meta* format, uint32_t lifetime,
                uint32_t thread, test_result& result)
            {
                bq::array<uint8_t> oversize;
                oversize.fill_uninitialized(200000);
                for (uint32_t seq = 0; seq < recovery_cross_records; ++seq) {
                    const recovery_cross_record value = { lifetime, thread, seq };
                    const bool fast = (seq % 3) != 2;
                    if (fast) {
                        auto handle = buffer.test_alloc_fast_record(format, sizeof(value));
                        result.add_result(handle.result == bq::enum_buffer_result_code::success, "cross recovery fast write");
                        if (handle.result == bq::enum_buffer_result_code::success) {
                            memcpy(handle.data_addr + sizeof(bq::log_head_fast_def), &value, sizeof(value));
                        }
                        buffer.commit_write_chunk(handle);
                        if (seq % 997 == 0) {
                            const auto* block = buffer.get_buffer_info_for_this_thread().cur_block_;
                            if (block) {
                                const_cast<bq::block_node_head*>(block)->get_misc_data<bq::log_buffer::block_misc_data>().need_reallocate_ = true;
                            }
                        }
                        continue;
                    }
                    const bool is_oversize = seq % 501 == 2;
                    const uint32_t size = is_oversize ? static_cast<uint32_t>(oversize.size()) : static_cast<uint32_t>(sizeof(value) + 1);
                    auto handle = buffer.alloc_write_chunk(size, bq::platform::high_performance_epoch_ms());
                    result.add_result(handle.result == bq::enum_buffer_result_code::success, "cross recovery normal write");
                    if (handle.result == bq::enum_buffer_result_code::success) {
                        memcpy(handle.data_addr, &value, sizeof(value));
                        handle.data_addr[sizeof(value)] = static_cast<uint8_t>(is_oversize ? 1 : 0);
                    }
                    buffer.commit_write_chunk(handle);
                    if (seq % 1201 == 2) {
                        // drop back to LP
                        bq::platform::thread::sleep(bq::log_buffer::HP_BUFFER_CALL_FREQUENCY_CHECK_INTERVAL + 10);
                    }
                }
            }

            class recovery_cross_writer : public bq::platform::thread {
            public:
                bq::log_buffer* buffer_ = nullptr;
                const bq::fast_format_meta* format_ = nullptr;
                test_result* result_ = nullptr;
                uint32_t lifetime_ = 0;
                uint32_t thread_ = 0;
                uint64_t thread_id_ = 0;
                void run() override
                {
                    thread_id_ = bq::get_log_thread_info().thread_id_;
                    write_recovery_cross(*buffer_, format_, lifetime_, thread_, *result_);
                }
            };

            // destroying a log_buffer with unread records leaves the same memory map as a crash
            static void test_recovery_cross(test_result& result)
            {
                if (!recovery_available()) {
                    return;
                }
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_recovery_cross_%" PRIu64, bq::platform::high_performance_epoch_ms());
                uint64_t thread_ids[recovery_cross_lifetimes][recovery_cross_threads] = {};
                for (uint32_t lifetime = 0; lifetime < recovery_cross_lifetimes; ++lifetime) {
                    if (auto* inst = bq::instance_storage::get()) {
                        inst->test_begin_new_run(); // simulate a relaunch
                    }
                    auto config = recovery_cross_config(name);
                    bq::log_buffer buffer(config);
                    const uint8_t u32 = static_cast<uint8_t>(bq::log_arg_type_enum::uint32_type);
                    const uint8_t arg_types[] = { u32, u32, u32 };
                    const auto* format = buffer.register_fast_log_format("cross {} {} {}", 14, static_cast<uint8_t>(bq::log_level::info), 0,
                        static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type), arg_types, 3);
                    result.add_result(format != nullptr, "cross recovery format register");
                    recovery_cross_writer writers[recovery_cross_threads];
                    for (uint32_t t = 0; t < recovery_cross_threads; ++t) {
                        writers[t].buffer_ = &buffer;
                        writers[t].format_ = format;
                        writers[t].result_ = &result;
                        writers[t].lifetime_ = lifetime;
                        writers[t].thread_ = t;
                        writers[t].start();
                    }
                    for (uint32_t t = 0; t < recovery_cross_threads; ++t) {
                        writers[t].join();
                        thread_ids[lifetime][t] = writers[t].thread_id_;
                    }
                }

                if (auto* inst = bq::instance_storage::get()) {
                    inst->test_begin_new_run(); // the recovery buffer below is the relaunch
                }
                auto config = recovery_cross_config(name);
                bq::log_buffer buffer(config);
                uint32_t next_seq[recovery_cross_lifetimes][recovery_cross_threads] = {};
                uint32_t out_of_order = 0;
                uint32_t bad_record = 0;
                uint32_t bad_owner = 0;
                uint32_t oversize_count = 0;
                bq::array<uint8_t, bq::aligned_allocator<uint8_t, 8>> converted;
                const uint32_t expected = recovery_cross_lifetimes * recovery_cross_threads * recovery_cross_records;
                uint32_t read_count = 0;
                for (uint32_t i = 0; i < expected * 2 && read_count < expected; ++i) {
                    auto chunk = buffer.read_chunk();
                    bq::scoped_log_buffer_handle<bq::log_buffer> guard(buffer, chunk);
                    if (chunk.result != bq::enum_buffer_result_code::success) {
                        continue;
                    }
                    ++read_count;
                    recovery_cross_record value = {};
                    uint64_t owner_thread_id = 0;
                    if (bq::log_record_reader::is_fast_record(chunk.data_addr, chunk.data_size)) {
                        bq::log_entry_handle entry(chunk.data_addr, chunk.data_size);
                        if (!bq::log_record_reader::read(buffer, chunk.data_addr, chunk.data_size, converted, entry) || !entry.validate()) {
                            ++bad_record;
                            continue;
                        }
                        memcpy(&value, chunk.data_addr + sizeof(bq::log_head_fast_def), sizeof(value));
                        owner_thread_id = entry.get_log_head().log_thread_id;
                    } else {
                        if (chunk.data_size < sizeof(value) + 1) {
                            ++bad_record;
                            continue;
                        }
                        memcpy(&value, chunk.data_addr, sizeof(value));
                        oversize_count += chunk.data_addr[sizeof(value)] == 1 ? 1U : 0U;
                    }
                    if (value.lifetime_ >= recovery_cross_lifetimes || value.thread_ >= recovery_cross_threads) {
                        ++bad_record;
                        continue;
                    }
                    if (owner_thread_id && owner_thread_id != thread_ids[value.lifetime_][value.thread_]) {
                        ++bad_owner;
                    }
                    uint32_t& next = next_seq[value.lifetime_][value.thread_];
                    if (value.seq_ != next) {
                        ++out_of_order;
                    }
                    next = value.seq_ + 1;
                }
                bool all_complete = true;
                for (uint32_t l = 0; l < recovery_cross_lifetimes; ++l) {
                    for (uint32_t t = 0; t < recovery_cross_threads; ++t) {
                        all_complete &= next_seq[l][t] == recovery_cross_records;
                    }
                }
                result.add_result(read_count == expected, "cross recovery reads every record (%" PRIu32 " of %" PRIu32 ")", read_count, expected);
                result.add_result(all_complete, "cross recovery reaches the last record of every thread and lifetime");
                result.add_result(out_of_order == 0, "cross recovery keeps per-thread order (%" PRIu32 " out of order)", out_of_order);
                result.add_result(bad_record == 0, "cross recovery records decode (%" PRIu32 " bad)", bad_record);
                result.add_result(bad_owner == 0, "cross recovery fast records keep their owner thread (%" PRIu32 " wrong)", bad_owner);
                result.add_result(oversize_count > 0, "cross recovery includes oversize records (%" PRIu32 ")", oversize_count);
                auto tail = buffer.read_chunk();
                bq::scoped_log_buffer_handle<bq::log_buffer> tail_guard(buffer, tail);
                result.add_result(tail.result == bq::enum_buffer_result_code::err_empty_log_buffer, "cross recovery leaves nothing behind");
            }

            static constexpr uint32_t log_crash_rounds = 3;
            static constexpr uint32_t log_crash_threads = 3;
            static constexpr uint32_t log_crash_records = 1500;

            // One fast site per (level, category) pair, so recovery has to bring back each site's own format meta.
            // Templated on the round: a site stays bound to its first log, and each round stands for a new process.
            template <uint32_t ROUND>
            static void write_log_crash_record(const bq::log& log, uint32_t thread, uint32_t seq, const bq::string& oversize)
            {
                const uint32_t round = ROUND;
                const uint32_t kind = seq % 6;
                if (kind == 0) {
                    BQ_LOG_FAST_INFO(log, "crash fast info r{} t{} s{}", round, thread, seq);
                } else if (kind == 1) {
                    BQ_LOG_FAST_WARNING(log, "crash fast warning r{} t{} s{}", round, thread, seq);
                } else if (kind == 2) {
                    BQ_LOG_FAST_ERROR(log, bq::log_category_base<1>(), "crash fast category r{} t{} s{}", round, thread, seq);
                } else if (kind == 3) {
                    log.info("crash normal r{} t{} s{}", round, thread, seq);
                } else if (kind == 4) {
                    BQ_LOG_FAST_DEBUG(log, "crash fast debug r{} t{} s{}", round, thread, seq);
                } else if (seq % 300 == 5) {
                    BQ_LOG_FAST_INFO(log, "crash fast oversize r{} t{} s{} {}", round, thread, seq, oversize);
                } else {
                    log.warning("crash normal warning r{} t{} s{}", round, thread, seq);
                }
                if (seq % 700 == 699) {
                    // drop back to LP, then burst into HP again
                    bq::platform::thread::sleep(bq::log_buffer::HP_BUFFER_CALL_FREQUENCY_CHECK_INTERVAL + 10);
                }
            }

            class log_crash_writer : public bq::platform::thread {
            public:
                const char* log_name_ = nullptr;
                uint32_t round_ = 0;
                uint32_t thread_ = 0;
                char thread_tag_[64] = {};
                void run() override
                {
                    const bq::log log = bq::log::get_log_by_name(log_name_);
                    // id only: the text layout caches names by thread id, which the OS reuses across rounds
                    snprintf(thread_tag_, sizeof(thread_tag_), "[tid-%" PRIu64 " ", bq::get_log_thread_info().thread_id_);
                    bq::array<char> text;
                    text.fill_uninitialized(150000);
                    memset(&text[0], 'o', text.size());
                    const bq::string oversize(&text[0], text.size());
                    for (uint32_t seq = 0; seq < log_crash_records; ++seq) {
                        if (round_ == 0) {
                            write_log_crash_record<0>(log, thread_, seq, oversize);
                        } else if (round_ == 1) {
                            write_log_crash_record<1>(log, thread_, seq, oversize);
                        } else {
                            write_log_crash_record<2>(log, thread_, seq, oversize);
                        }
                    }
                }
            };

            // Reads "<prefix><digits>" at pos and moves pos past the digits.
            static bool parse_tagged_u32(const bq::string& line, size_t& pos, const char* prefix, uint32_t& out)
            {
                const size_t prefix_len = strlen(prefix);
                if (pos + prefix_len > line.size() || memcmp(line.c_str() + pos, prefix, prefix_len) != 0) {
                    return false;
                }
                pos += prefix_len;
                const size_t digits_begin = pos;
                uint32_t value = 0;
                while (pos < line.size() && line[pos] >= '0' && line[pos] <= '9') {
                    value = value * 10U + static_cast<uint32_t>(line[pos] - '0');
                    ++pos;
                }
                out = value;
                return pos > digits_begin;
            }

            static bool log_crash_line_matches(const bq::string& line, uint32_t kind, const char* thread_tag)
            {
                static const char* const expected[] = { "[I]\t[ModuleA]\tcrash fast info", "[W]\t[ModuleA]\tcrash fast warning",
                    "[E]\t[ModuleB]\tcrash fast category", "[I]\t[ModuleA]\tcrash normal r", "[D]\t[ModuleA]\tcrash fast debug", "" };
                if (line.find(thread_tag) == bq::string::npos) {
                    return false;
                }
                if (kind < 5) {
                    return line.find(expected[kind]) != bq::string::npos;
                }
                return line.find("[I]\t[ModuleA]\tcrash fast oversize") != bq::string::npos
                    || line.find("[W]\t[ModuleA]\tcrash normal warning") != bq::string::npos;
            }

            // The whole log, not just log_buffer: fast format metadata, block thread info, appender recovery. Each round
            // writes from several threads and is then destroyed unread; the next create_log of the same name recovers it.
            static void test_log_crash_recovery(test_result& result)
            {
                if (!recovery_available()) {
                    return;
                }
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_crash_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                const bq::string config = bq::string("appenders_config.text.type=text_file\n")
                    + "appenders_config.text.levels=[all]\n"
                    + "appenders_config.text.file_name=" + file_name + "\n"
                    + "appenders_config.text.base_dir_type=0\n"
                    + "appenders_config.text.enable_rolling_log_file=false\n"
                    + "log.recovery=true\n"
                    + "log.thread_mode=async\n"
                    + "log.buffer_size=65536\n"
                    + "log.buffer_policy_when_full=expand\n"
                    + "log.high_perform_mode_freq_threshold_per_second=1000\n";
                const char* categories[] = { "ModuleA", "ModuleB" };
                char thread_tags[log_crash_rounds][log_crash_threads][64] = {};
                for (uint32_t round = 0; round <= log_crash_rounds; ++round) {
                    if (auto* inst = bq::instance_storage::get()) {
                        inst->test_begin_new_run(); // each round simulates a relaunch
                    }
                    const uint64_t log_id = bq::api::__api_create_log(name, config.c_str(), 2, categories);
                    bq::log log = bq::log::get_log_by_name(name);
                    result.add_result(log.is_valid() && log.get_id() == log_id, "log crash: create round %" PRIu32, round);
                    if (!log.is_valid() || round == log_crash_rounds) {
                        break;
                    }
                    bq::log_manager::get_log_by_id(log_id)->test_pause_consumer(true);
                    log_crash_writer writers[log_crash_threads];
                    for (uint32_t t = 0; t < log_crash_threads; ++t) {
                        writers[t].log_name_ = name;
                        writers[t].round_ = round;
                        writers[t].thread_ = t;
                        writers[t].start();
                    }
                    for (uint32_t t = 0; t < log_crash_threads; ++t) {
                        writers[t].join();
                        memcpy(thread_tags[round][t], writers[t].thread_tag_, sizeof(writers[t].thread_tag_));
                    }
                    bq::log_manager::instance().test_crash_log(log.get_id());
                }
                bq::log log = bq::log::get_log_by_name(name);
                log.force_flush();
                bq::log_manager::instance().test_crash_log(log.get_id());

                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                uint32_t found = 0;
                uint32_t wrong = 0;
                uint32_t oversize = 0;
                bq::array<bool> seen;
                seen.fill_uninitialized(log_crash_rounds * log_crash_threads * log_crash_records);
                memset(&seen[0], 0, seen.size());
                size_t begin = 0;
                while (begin < data.size()) {
                    size_t end = data.find("\n", begin);
                    if (end == bq::string::npos) {
                        end = data.size();
                    }
                    const bq::string line = data.substr(begin, end - begin);
                    begin = end + 1;
                    size_t tag = line.find(" r");
                    uint32_t round = 0;
                    uint32_t thread = 0;
                    uint32_t seq = 0;
                    if (line.find("crash ") == bq::string::npos || tag == bq::string::npos || !parse_tagged_u32(line, tag, " r", round)
                        || !parse_tagged_u32(line, tag, " t", thread) || !parse_tagged_u32(line, tag, " s", seq)
                        || round >= log_crash_rounds || thread >= log_crash_threads || seq >= log_crash_records) {
                        continue;
                    }
                    const uint32_t index = (round * log_crash_threads + thread) * log_crash_records + seq;
                    if (seen[index]) {
                        ++wrong;
                        continue;
                    }
                    seen[index] = true;
                    ++found;
                    wrong += log_crash_line_matches(line, seq % 6, thread_tags[round][thread]) ? 0U : 1U;
                    oversize += line.find("crash fast oversize") != bq::string::npos ? 1U : 0U;
                }
                const uint32_t expected = log_crash_rounds * log_crash_threads * log_crash_records;
                result.add_result(found == expected, "log crash: every record recovered (%" PRIu32 " of %" PRIu32 ")", found, expected);
                result.add_result(wrong == 0, "log crash: format, level, category and thread recovered (%" PRIu32 " wrong)", wrong);
                result.add_result(oversize > 0, "log crash: oversize fast records recovered (%" PRIu32 ")", oversize);
            }

            static bool decode_has_both(const bq::string& path)
            {
                bq::tools::log_decoder decoder(path);
                bool has_fast = false;
                bool has_standard = false;
                for (int32_t i = 0; i < 3000; ++i) {
                    const auto state = decoder.decode();
                    if (state == bq::appender_decode_result::eof) {
                        break;
                    }
                    if (state != bq::appender_decode_result::success) {
                        return false;
                    }
                    const auto& text = decoder.get_last_decoded_log_entry();
                    has_fast |= text.find("fast 2001") != bq::string::npos;
                    has_standard |= text.find("normal 999") != bq::string::npos;
                }
                return has_fast && has_standard;
            }

        public:
            // Library state seen through the exported layout and the pushed thread state must match the library's own view.
            static void test_inline_support(test_result& result, const bq::log& log)
            {
                bq::_api_fast_log_layout layout;
                result.add_result(!bq::api::__api_fast_log_get_layout(&layout, BQ_FAST_LOG_LAYOUT_VERSION + 1), "layout rejects unknown version");
                result.add_result(bq::api::__api_fast_log_get_layout(&layout, BQ_FAST_LOG_LAYOUT_VERSION), "layout accepts current version");
                result.add_result(layout.struct_size == sizeof(layout) && layout.layout_version == BQ_FAST_LOG_LAYOUT_VERSION, "layout header");

                // a thread that entered HP through the normal API but never used the fast path
                class normal_first_thread : public bq::platform::thread {
                public:
                    bq::log log_;
                    bool thread_info_after_slow_ = false;
                    bool block_after_slow_ = false;
                    explicit normal_first_thread(const bq::log& l)
                        : log_(l)
                    {
                    }
                    void run() override
                    {
                        for (int32_t i = 0; i < 2000000; ++i) {
                            log_.info("hp by normal {}", i);
                            if (buffer_of(log_).get_buffer_info_for_this_thread().cur_block_) {
                                break;
                            }
                        }
                        write_fast(log_, 3000);
                        const auto& info = buffer_of(log_).get_buffer_info_for_this_thread();
                        thread_info_after_slow_ = info.cur_block_
                            && info.cur_block_->get_misc_data<bq::log_buffer::block_misc_data>().thread_info_.thread_id_ == bq::platform::thread::get_current_thread_id();
                        block_after_slow_ = info.cur_block_ != nullptr && info.fast_mode_;
                    }
                };
                normal_first_thread t(log);
                t.start();
                t.join();
                result.add_result(t.thread_info_after_slow_ && t.block_after_slow_, "slow path keeps a block owned by a thread already in HP");

                // the inline path only exists for the 64-bit layout; elsewhere every fast write takes the exported path
                if (!bq::fast_inline::is_expected_layout(layout)) {
                    write_fast(log, 3001);
                    result.add_result(bq::fast_inline::get_thread_slot().state_.buffer_key == 0, "inline path stays unbound without the expected layout");
                    return;
                }
                // the inline path also needs an anchored fast clock; without one it stays on the slow path
                bq::platform::fast_clock_anchor clock_anchor = {};
                if (!bq::platform::fast_clock_get_anchor(clock_anchor)) {
                    write_fast(log, 3001);
                    result.add_result(bq::fast_inline::get_thread_slot().state_.buffer_key == 0, "inline path stays unbound without an anchored fast clock");
                    return;
                }

                // the pushed thread state describes the block the library sees as current
                write_fast(log, 3001);
                auto& buffer = buffer_of(log);
                const auto& info = buffer.get_buffer_info_for_this_thread();
                const auto& state = bq::fast_inline::get_thread_slot().state_;
                auto expect_state_matches = [&](const char* when) {
                    bq::block_node_head* block = info.cur_block_;
                    result.add_result(block && ~state.buffer_key == buffer.get_id(), "thread state: buffer key %s", when);
                    if (!block) {
                        return;
                    }
                    result.add_result(state.need_reallocate == &block->get_misc_data<bq::log_buffer::block_misc_data>().need_reallocate_, "thread state: need_reallocate %s", when);
                    result.add_result(state.siso_units == block->get_buffer().get_buffer_addr()
                            && state.unit_count == block->get_buffer().get_total_blocks_count()
                            && state.half_unit_count == state.unit_count / 2,
                        "thread state: siso fields %s", when);
                };
                expect_state_matches("after first write");
                const auto& block_thread = info.cur_block_->get_misc_data<bq::log_buffer::block_misc_data>().thread_info_;
                result.add_result(block_thread.thread_id_ == bq::get_log_thread_info().thread_id_
                        && block_thread.thread_name_len_ == bq::get_log_thread_info().thread_name_len_
                        && memcmp(block_thread.thread_name_, bq::get_log_thread_info().thread_name_, block_thread.thread_name_len_) == 0,
                    "hp block records its owner thread");
                result.add_result(state.unit_count > 0 && (state.unit_count & (state.unit_count - 1)) == 0, "thread state: unit count is a power of two");
                result.add_result(layout.chunk_data_offset == 8 && layout.block_size_log2 == 3, "layout: chunk format");

                // the library republishes on every block change: compaction, then an oversize record (block dropped and re-allocated)
                bq::block_node_head* before_compaction = info.cur_block_;
                const uint32_t seq_before_compaction = before_compaction->get_misc_data<bq::log_buffer::block_misc_data>().context_.seq_;
                before_compaction->get_misc_data<bq::log_buffer::block_misc_data>().need_reallocate_ = true;
                result.add_result(*state.need_reallocate, "thread state: reallocate flag read through the state");
                check_reallocation_now();
                write_fast(log, 3010);
                result.add_result(info.cur_block_ && info.cur_block_->get_misc_data<bq::log_buffer::block_misc_data>().context_.seq_ != seq_before_compaction,
                    "thread state: compaction switched block");
                expect_state_matches("after compaction");
                bq::array<char> big_text;
                big_text.fill_uninitialized(200000);
                memset(&big_text[0], 'y', big_text.size());
                const bq::string big_arg(&big_text[0], big_text.size());
                // the block is dropped and a new one allocated (possibly at the same recycled address): its seq moves on
                const uint32_t seq_before_oversize = info.cur_block_->get_misc_data<bq::log_buffer::block_misc_data>().context_.seq_;
                BQ_LOG_FAST_INFO(log, "state oversize {}", big_arg);
                result.add_result(info.cur_block_ && info.cur_block_->get_misc_data<bq::log_buffer::block_misc_data>().context_.seq_ != seq_before_oversize,
                    "thread state: oversize record replaced block");
                expect_state_matches("after oversize");
                write_fast(log, 3011);
                expect_state_matches("after write following oversize");

                // thread exit: the library clears the bound state when the thread's log_tls_info dies
                class bound_state_thread : public bq::platform::thread {
                public:
                    bq::log log_;
                    bq::_api_fast_log_thread_state* heap_state_ = nullptr; // outlives the thread so the clearing is observable
                    bool bound_ = false;
                    explicit bound_state_thread(const bq::log& l)
                        : log_(l)
                    {
                    }
                    void run() override
                    {
                        write_fast(log_, 3002);
                        write_fast(log_, 3003);
                        bound_ = bq::fast_inline::get_thread_slot().state_.buffer_key != 0;
                        bq::api::__api_fast_log_bind_thread_state(heap_state_);
                        bound_ = bound_ && heap_state_->buffer_key != 0;
                    }
                };
                bq::_api_fast_log_thread_state* heap_state = new bq::_api_fast_log_thread_state();
                bound_state_thread* bt = new bound_state_thread(log);
                bt->heap_state_ = heap_state;
                bt->start();
                bt->join();
                result.add_result(bt->bound_, "inline path binds the thread state");
#if !defined(BQ_WIN) || !defined(BQ_GCC) // thread_local destructors are unreliable on MinGW GCC
                result.add_result(heap_state->buffer_key == 0 && heap_state->need_reallocate && !*heap_state->need_reallocate,
                    "thread exit clears the bound state");
#endif
                delete bt;
                delete heap_state;

                // two logs alternating on one thread keep their own per-log state (one call site per log: a site is bound to its first log)
                bq::log log2 = bq::log::create_log("fast_mode_second_log", "appenders_config.c.type=text_file\nappenders_config.c.levels=[all]\nappenders_config.c.file_name=fast_mode_output/second_log\nlog.high_perform_mode_freq_threshold_per_second=1\n");
                for (int32_t i = 0; i < 100; ++i) {
                    write_fast(log, 4000 + i);
                    BQ_LOG_FAST_INFO(log2, "second {}", 4000 + i);
                }
                auto& buffer2 = buffer_of(log2);
                result.add_result(&buffer2.get_buffer_info_for_this_thread() != &buffer.get_buffer_info_for_this_thread(), "two logs keep separate tls state");
                result.add_result(buffer2.get_buffer_info_for_this_thread().cur_block_ != nullptr
                        && buffer2.get_buffer_info_for_this_thread().cur_block_ != buffer.get_buffer_info_for_this_thread().cur_block_,
                    "second log uses its own hp block");

                // low space notification on a real site, and on a site whose log no longer resolves
                bq::_api_fast_log_site_handle site = {};
                result.add_result(bq::init_fast_log_site<bq::tuple<int32_t>>(site, log, 0, bq::log_level::info, "notify {}"), "site init");
                result.add_result(site.log_id == log.get_id() && site.buffer_id == buffer.get_id(), "site carries log id and buffer id");
                bq::api::__api_fast_log_notify_low_space(&site);
                bq::_api_fast_log_site_handle dead_site = site;
                dead_site.log_id = 0;
                bq::api::__api_fast_log_notify_low_space(&dead_site);
            }

            static void test_level_bitmaps(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_levels_%" PRIu64,
                    bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                const bq::string base_config = bq::string("appenders_config.test.type=text_file\n")
                    + "appenders_config.test.levels=[info,warning,error]\n"
                    + "appenders_config.test.file_name=" + file_name + "\n"
                    + "appenders_config.test.base_dir_type=0\n"
                    + "appenders_config.test.enable_rolling_log_file=false\n"
                    + "log.thread_mode=sync\n";
                bq::log log = bq::log::create_log(name, base_config + "log.print_stack_levels=[error]\n");
                result.add_result(log.is_valid(), "level bitmap log create");
                if (!log.is_valid()) {
                    return;
                }
                const uint32_t* merged = bq::api::__api_get_log_merged_log_level_bitmap_by_log_id(log.get_id());
                const uint32_t* stack = bq::api::__api_get_log_print_stack_level_bitmap_by_log_id(log.get_id());
                const uint32_t* words = bq::api::__api_get_log_category_level_words_by_log_id(log.get_id());
                // low half: enabled without stack trace, the only part read by 2.5-era style readers; high half: with stack
                const auto expected_word = [&]() {
                    return (*merged & ~*stack) | ((*merged & *stack) << BQ_LOG_LEVEL_WORD_STACK_SHIFT);
                };
                result.add_result(words != nullptr && words[0] == expected_word(), "category level word holds no stack and stack levels");
                result.add_result(log.is_enabled_without_stack_trace_for(0, bq::log_level::info)
                        && !log.is_enabled_without_stack_trace_for(0, bq::log_level::error)
                        && !log.is_enabled_without_stack_trace_for(0, bq::log_level::debug),
                    "inline enable uses no stack bitmap");
                log.reset_config(base_config + "log.print_stack_levels=[warning]\n");
                result.add_result(words[0] == expected_word()
                        && log.is_enabled_without_stack_trace_for(0, bq::log_level::error)
                        && !log.is_enabled_without_stack_trace_for(0, bq::log_level::warning),
                    "no stack bitmap follows reset_config");
                result.add_result(!log.debug("level bitmap disabled"), "standard disabled level rejected");
                const uint8_t* masks = bq::api::__api_get_log_category_masks_array_by_log_id(log.get_id());
                result.add_result(*merged == ((1U << 2) | (1U << 3) | (1U << 4)) && *stack == (1U << 3) && masks && masks[0],
                    "separate bitmaps unchanged for older wrappers");
                log.info("level bitmap plain {}", 1);
                log.warning("level bitmap stack {}", 2);
                BQ_LOG_FAST_WARNING(log, "level bitmap fast stack {}", 3);
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                const size_t plain_pos = data.find("level bitmap plain 1");
                const size_t stack_pos = data.find("level bitmap stack 2");
                const size_t fast_pos = data.find("level bitmap fast stack 3");
                result.add_result(plain_pos != bq::string::npos && stack_pos != bq::string::npos && fast_pos != bq::string::npos,
                    "level bitmap records written");
                result.add_result(stack_pos != bq::string::npos && fast_pos != bq::string::npos
                        && fast_pos - stack_pos > bq::string("level bitmap stack 2\n").size(),
                    "standard stack level still prints stack trace");
            }

            // one distinct call site per N: each expansion has its own function scope static site
            template <int32_t N>
            static void race_site(const bq::log& log, int32_t tid)
            {
                BQ_LOG_FAST_INFO(log, "race {} {}", N, tid);
            }

            template <int32_t... N>
            struct race_seq {
                static void build(void (**out)(const bq::log&, int32_t))
                {
                    int32_t i = 0;
                    (void)std::initializer_list<int> { (out[i++] = &race_site<N>, 0)... };
                }
            };

            // COLS indices starting at OFFSET, one recursion level per column (keeps template depth low)
            template <int32_t I, int32_t OFFSET, int32_t... N>
            struct race_gen : race_gen<I - 1, OFFSET, OFFSET + I - 1, N...> {};
            template <int32_t OFFSET, int32_t... N>
            struct race_gen<0, OFFSET, N...> {
                typedef race_seq<N...> type;
            };

            template <int32_t ROW, int32_t COLS>
            struct race_table {
                static constexpr int32_t count = (ROW + 1) * COLS;
                typedef void (*site_func)(const bq::log&, int32_t);
                static void build(site_func* out)
                {
                    typedef typename race_gen<COLS, ROW * COLS>::type row;
                    row::build(out);
                    race_table<ROW - 1, COLS>::build(out + COLS);
                }
            };
            template <int32_t COLS>
            struct race_table<-1, COLS> {
                static constexpr int32_t count = 0;
                typedef void (*site_func)(const bq::log&, int32_t);
                static void build(site_func*)
                {
                }
            };

            // Blocking wait: yield-spinning starves the two cores of the emulated BSD runners.
            class race_barrier {
                std::mutex mutex_;
                std::condition_variable cv_;
                const int32_t total_;
                int32_t arrived_ = 0;
                int32_t phase_ = 0;

            public:
                explicit race_barrier(int32_t total)
                    : total_(total)
                {
                }

                void wait()
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    const int32_t phase = phase_;
                    if (++arrived_ < total_) {
                        cv_.wait(lock, [this, phase]() { return phase_ != phase; });
                        return;
                    }
                    arrived_ = 0;
                    ++phase_;
                    lock.unlock();
                    cv_.notify_all();
                }
            };

            // The log handle carries buffer_id_ and never dereferences null level words
            static void test_log_handle(test_result& result)
            {
                // 1. default constructed (invalid) log: zero words, no fast path
                bq::log invalid = bq::log::get_log_by_name("not_exist_log_handle");
                result.add_result(!invalid.is_valid(), "handle: invalid log is not valid");
                result.add_result(invalid.buffer_id_ == 0, "handle: invalid log has no buffer id");
                result.add_result(invalid.category_level_words_[0] == 0, "handle: invalid log level word is zero");

                // 2. async log: buffer id matches the manager's buffer and copies
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_handle_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                const bq::string config = bq::string("appenders_config.test.type=text_file\n")
                    + "appenders_config.test.levels=[all]\n"
                    + "appenders_config.test.file_name=" + file_name + "\n"
                    + "appenders_config.test.base_dir_type=0\n"
                    + "appenders_config.test.enable_rolling_log_file=false\n"
                    + "log.thread_mode=async\n"
                    + "log.buffer_size=65536\n";
                bq::log log = bq::log::create_log(name, config);
                result.add_result(log.is_valid(), "handle: async log create");
                if (!log.is_valid()) {
                    return;
                }
                bq::log_imp* imp = bq::log_manager::get_log_by_id(log.get_id());
                result.add_result(imp && log.buffer_id_ == imp->get_buffer().get_id(),
                    "handle: async log buffer id matches buffer");
                bq::log copy = log;
                result.add_result(copy.buffer_id_ == log.buffer_id_, "handle: copied handle keeps buffer id");

                // 3. sync log: no fast path
                snprintf(name, sizeof(name), "fast_mode_handle_sync_%" PRIu64, bq::platform::high_performance_epoch_ms());
                bq::log sync_log = bq::log::create_log(name, config + "log.thread_mode=sync\n");
                result.add_result(sync_log.is_valid() && sync_log.buffer_id_ == 0,
                    "handle: sync log has no buffer id");

                // 4. generated category class of an invalid log: every category's level word is zero
                bq::test_category_log cat_invalid = bq::test_category_log::get_log_by_name("not_exist_log_handle");
                result.add_result(!cat_invalid.is_valid(), "handle: generated invalid log is not valid");
                bool cat_zero = true;
                for (uint32_t i = 0; i < 5; ++i) {
                    if (cat_invalid.category_level_words_[i] != 0) {
                        cat_zero = false;
                    }
                }
                result.add_result(cat_zero, "handle: generated invalid log zero words cover all categories");

                // 5. __api_fast_meta_register dedupes against the registry
                const uint8_t arg_types[] = { static_cast<uint8_t>(bq::log_arg_type_enum::int32_type), 0 };
                const uint64_t addr1 = bq::api::__api_fast_meta_register(static_cast<uint8_t>(bq::log_level::info),
                    0, static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type), "handle meta {}", 14, arg_types, 1);
                const uint64_t addr2 = bq::api::__api_fast_meta_register(static_cast<uint8_t>(bq::log_level::info),
                    0, static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type), "handle meta {}", 14, arg_types, 1);
                const auto* registry_meta = bq::meta_registry::instance().register_format("handle meta {}", 14,
                    static_cast<uint8_t>(bq::log_level::info), 0,
                    static_cast<uint8_t>(bq::log_arg_type_enum::string_utf8_type), arg_types, 1);
                result.add_result(addr1 != 0 && addr1 == addr2
                        && addr1 == static_cast<uint64_t>(reinterpret_cast<uintptr_t>(registry_meta)),
                    "handle: fast meta register dedupes to registry entry");

                // 6. by-id write path produces a correct record
                BQ_LOG_FAST_INFO(log, "by id before {}", int32_t(1));
                bq::_api_fast_log_write_handle handle = bq::api::__api_fast_log_write_begin_by_id(
                    log.get_id(), addr1, static_cast<uint32_t>(sizeof(int32_t)));
                result.add_result(handle.result == bq::enum_buffer_result_code::success,
                    "handle: begin by id succeeds");
                if (handle.result == bq::enum_buffer_result_code::success) {
                    int32_t arg = 73;
                    memcpy(handle.args_addr, &arg, sizeof(arg));
                    bq::api::__api_fast_log_write_finish_by_id(log.get_id(), handle.args_addr);
                }
                BQ_LOG_FAST_INFO(log, "by id after {}", int32_t(2));
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                result.add_result(data.find("by id before 1") != bq::string::npos
                        && data.find("by id after 2") != bq::string::npos,
                    "handle: surrounding fast records decode");
                result.add_result(data.find("handle meta 73") != bq::string::npos,
                    "handle: by id record decodes with format and argument");

                // 7. invalid log id fails safely
                result.add_result(!bq::api::__api_fast_log_write_no_args_by_id(0, addr1),
                    "handle: no args by id fails on invalid log id");
                bq::_api_fast_log_write_handle bad = bq::api::__api_fast_log_write_begin_by_id(0, addr1, 4);
                result.add_result(bad.result == bq::enum_buffer_result_code::err_fast_path_failed,
                    "handle: begin by id fails on invalid log id");
                bq::api::__api_fast_log_write_finish_by_id(0, nullptr); // must not crash
                bq::api::__api_fast_log_notify_low_space_by_id(0); // must not crash
            }

            static bool parse_two_indices(const char* text, int32_t& first, int32_t& second)
            {
                int32_t* out[2] = { &first, &second };
                for (int32_t k = 0; k < 2; ++k) {
                    while (*text == ' ') {
                        ++text;
                    }
                    if (*text < '0' || *text > '9') {
                        return false;
                    }
                    uint32_t value = 0;
                    while (*text >= '0' && *text <= '9') {
                        value = value * 10U + static_cast<uint32_t>(*text - '0');
                        if (value > static_cast<uint32_t>(INT32_MAX)) {
                            return false;
                        }
                        ++text;
                    }
                    *out[k] = static_cast<int32_t>(value);
                }
                return true;
            }

            // Every thread's first call of every site happens simultaneously: the publication of a site's
            // fields races with other threads' reads, which must neither drop a record nor register twice.
            static void test_site_init_race(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_site_race_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                const bq::string config = bq::string("appenders_config.test.type=text_file\n")
                    + "appenders_config.test.levels=[all]\n"
                    + "appenders_config.test.file_name=" + file_name + "\n"
                    + "appenders_config.test.base_dir_type=0\n"
                    + "appenders_config.test.enable_rolling_log_file=false\n"
                    + "log.thread_mode=async\n"
                    + "log.buffer_size=65536\n"
                    + "log.buffer_policy_when_full=expand\n"
                    + "log.high_perform_mode_freq_threshold_per_second=1000000\n";
                bq::log log = bq::log::create_log(name, config);
                result.add_result(log.is_valid(), "site race log create");
                if (!log.is_valid()) {
                    return;
                }
                // register_format calls are counted process-wide (the meta registry is
                // instance-level), so measure the delta around this test's sites
                const uint32_t registers_before = bq::meta_registry::instance().test_register_count();
#if defined(BQ_UNITE_TEST_LOW_PERFORMANCE_MODE)
                const int32_t thread_count = 16;
                typedef race_table<3, 25> sites;
#else
                // The emulated BSD runners have two cores; 64 threads there only reach the scheduler.
                const int32_t thread_count = std::thread::hardware_concurrency() >= 8 ? 64 : 8;
                typedef race_table<24, 40> sites;
#endif
                constexpr int32_t rounds = 3;
                typedef typename sites::site_func site_func;
                site_func table[sites::count];
                sites::build(table);

                for (int32_t round = 0; round < rounds; ++round) {
                    race_barrier barrier(thread_count);
                    std::vector<std::thread> threads;
                    for (int32_t t = 0; t < thread_count; ++t) {
                        threads.emplace_back([&barrier, &log, &table, t]() {
                            for (int32_t i = 0; i < sites::count; ++i) {
                                barrier.wait();
                                table[i](log, t);
                            }
                        });
                    }
                    for (auto& thread : threads) {
                        thread.join();
                    }
                }
                log.force_flush();
                bq::log_imp* imp = bq::log_manager::get_log_by_id(log.get_id());
                result.add_result(imp != nullptr, "site race log imp");
                if (imp) {
                    const uint32_t registers = bq::meta_registry::instance().test_register_count() - registers_before;
                    result.add_result(registers == static_cast<uint32_t>(sites::count),
                        "site race: each site registers exactly once (%u of %d)",
                        registers, sites::count);
                }
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                const uint32_t expected_records = static_cast<uint32_t>(sites::count)
                    * static_cast<uint32_t>(thread_count) * static_cast<uint32_t>(rounds);
                bq::array<uint32_t> seen;
                seen.fill_uninitialized(static_cast<size_t>(sites::count) * static_cast<size_t>(thread_count));
                memset(&seen[0], 0, seen.size() * sizeof(uint32_t));
                uint32_t total_lines = 0;
                uint32_t bad_lines = 0;
                size_t begin = 0;
                while (begin < data.size()) {
                    size_t end = data.find("\n", begin);
                    if (end == bq::string::npos) {
                        end = data.size();
                    }
                    const bq::string line = data.substr(begin, end - begin);
                    begin = end + 1;
                    const size_t race_pos = line.find("race ");
                    if (race_pos == bq::string::npos) {
                        continue;
                    }
                    int32_t site = -1;
                    int32_t tid = -1;
                    if (!parse_two_indices(line.c_str() + race_pos + 5, site, tid)
                        || site < 0 || site >= sites::count || tid < 0 || tid >= thread_count) {
                        ++bad_lines;
                        continue;
                    }
                    ++total_lines;
                    ++seen[static_cast<size_t>(static_cast<uint32_t>(site) * static_cast<uint32_t>(thread_count) + static_cast<uint32_t>(tid))];
                }
                result.add_result(bad_lines == 0, "site race: no unexpected lines (%u)", bad_lines);
                result.add_result(total_lines == expected_records,
                    "site race: every record written (%u of %u)", total_lines, expected_records);
                uint32_t missing = 0;
                uint32_t duplicated = 0;
                for (size_t i = 0; i < seen.size(); ++i) {
                    missing += seen[i] < rounds ? 1U : 0U;
                    duplicated += seen[i] > rounds ? 1U : 0U;
                }
                result.add_result(missing == 0, "site race: no dropped records (%u combos short)", missing);
                result.add_result(duplicated == 0, "site race: no duplicated records (%u combos over)", duplicated);
            }

            static constexpr int32_t live_meta_records = 400;

            static void test_live_meta_other_thread(test_result& result)
            {
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_live_meta_%" PRIu64, bq::platform::high_performance_epoch_ms());
                const bq::string file_name = bq::string("fast_mode_output/") + name;
                bq::log log = bq::log::create_log(name, (bq::string("log.buffer_size=65536\n") + "log.high_perform_mode_freq_threshold_per_second=1\n" + "appenders_config.test.type=text_file\n" + "appenders_config.test.levels=[all]\n" + "appenders_config.test.file_name=" + file_name + "\n" + "appenders_config.test.base_dir_type=0\n" + "appenders_config.test.enable_rolling_log_file=false\n").c_str());
                result.add_result(log.is_valid(), "live meta: log create");
                if (!log.is_valid()) {
                    return;
                }
                // one record per format registers the site, then this thread is gone for good
                std::thread registrar([&log]() {
                    BQ_LOG_FAST_INFO(log, "live meta a {}", int32_t(0));
                    BQ_LOG_FAST_INFO(log, "live meta b {}", int32_t(0));
                    BQ_LOG_FAST_INFO(log, "live meta c {} {}", int32_t(0), int32_t(0));
                    BQ_LOG_FAST_INFO(log, "live meta d");
                });
                registrar.join();
                for (int32_t i = 0; i < live_meta_records; ++i) {
                    switch (i & 3) {
                    case 0:
                        BQ_LOG_FAST_INFO(log, "live meta a {}", i);
                        break;
                    case 1:
                        BQ_LOG_FAST_INFO(log, "live meta b {}", i);
                        break;
                    case 2:
                        BQ_LOG_FAST_INFO(log, "live meta c {} {}", i, i);
                        break;
                    default:
                        BQ_LOG_FAST_INFO(log, "live meta d");
                        break;
                    }
                }
                log.force_flush();
                const bq::string data = bq::file_manager::read_all_text(TO_ABSOLUTE_PATH(file_name + "_1.log", 0));
                int32_t missing = 0;
                for (int32_t i = 0; i < live_meta_records; ++i) {
                    char message[64];
                    switch (i & 3) {
                    case 0:
                        snprintf(message, sizeof(message), "live meta a %d\n", i);
                        break;
                    case 1:
                        snprintf(message, sizeof(message), "live meta b %d\n", i);
                        break;
                    case 2:
                        snprintf(message, sizeof(message), "live meta c %d %d\n", i, i);
                        break;
                    default:
                        snprintf(message, sizeof(message), "live meta d\n");
                        break;
                    }
                    if (data.find(message) == bq::string::npos) {
                        ++missing;
                    }
                }
                result.add_result(missing == 0, "live meta: every record decodes (%d missing)", missing);
            }

            test_result test() override
            {
                test_result result;
                test_live_meta_other_thread(result);
                char name[96];
                snprintf(name, sizeof(name), "fast_mode_text_%" PRIu64,
                    bq::platform::high_performance_epoch_ms());
                bq::string file_name = bq::string("fast_mode_output/") + name;
                bq::string config = bq::string("appenders_config.test.type=text_file\n")
                    + "appenders_config.test.levels=[all]\n"
                    + "appenders_config.test.file_name=" + file_name + "\n"
                    + "appenders_config.test.base_dir_type=0\n"
                    + "appenders_config.test.enable_rolling_log_file=false\n"
                    + "appenders_config.raw.type=raw_file\n"
                    + "appenders_config.compressed.type=compressed_file\n"
                    + "appenders_config.compressed.levels=[all]\n"
                    + "appenders_config.compressed.file_name=" + file_name + "_compressed\n"
                    + "appenders_config.compressed.enable_rolling_log_file=false\n"
                    + "log.thread_mode=async\n"
                    + "log.buffer_size=65536\n"
                    + "log.buffer_policy_when_full=expand\n"
                    + "log.high_perform_mode_freq_threshold_per_second=1000000\n"
                    + "snapshot.buffer_size=65536\n";
                bq::log log = bq::log::create_log(name, config);
                result.add_result(log.is_valid(), "fast log create");
                if (!log.is_valid()) {
                    return result;
                }
                for (int32_t i = 0; i < 1000; ++i) {
                    write_fast(log, i);
                    log.info("normal {}", i);
                }
                auto& buffer = buffer_of(log);
                bq::platform::thread::sleep(1100);
                log.info("normal after idle {}", int32_t(42));
                result.add_result(buffer.get_buffer_info_for_this_thread().cur_block_ != nullptr
                        && buffer.get_buffer_info_for_this_thread().fast_mode_,
                    "fast hp retained across idle standard write");
                write_fast_dynamic(log, bq::string("dynamic first {}"), 1);
                write_fast_dynamic(log, bq::string("dynamic second {}"), 2);
                auto* old_block = buffer.get_buffer_info_for_this_thread().cur_block_;
                old_block->get_misc_data<bq::log_buffer::block_misc_data>().need_reallocate_ = true;
                check_reallocation_now();
                write_fast(log, 2000);
                result.add_result(buffer.get_buffer_info_for_this_thread().cur_block_ != old_block,
                    "fast record compaction switched block");
                fast_writer_thread writer(log);
                writer.start();
                writer.join();
                write_fast(log, 2001);
                int32_t evaluation_count = 0;
                BQ_LOG_FAST_INFO(log, "single evaluation {}", ++evaluation_count);
                result.add_result(evaluation_count == 1, "fast macro evaluates arguments once");
                BQ_LOG_FAST_INFO(log, "fast without arguments");
                BQ_LOG_FAST_INFO(log, u"utf16 {}", int32_t(7));
                BQ_LOG_FAST_INFO(log, U"utf32 {}", int32_t(8));
                const char unterminated_format[] = { 'a', 'r', 'r', 'a', 'y', ' ', '{', '}' };
                BQ_LOG_FAST_INFO(log, unterminated_format, int32_t(9));
                const char terminated_format[] = "array copy {}";
                BQ_LOG_FAST_INFO(log, terminated_format, int32_t(10));
                bq::array<char> large_text;
                large_text.fill_uninitialized(100000);
                memset(&large_text[0], 'x', large_text.size());
                const bq::string large_arg(&large_text[0], large_text.size());
                BQ_LOG_FAST_INFO(log, "oversize {}", large_arg);
                result.add_result(buffer.get_buffer_info_for_this_thread().cur_block_ != nullptr,
                    "fast hp restored after oversize record");
                log.info("normal after oversize {}", int32_t(2002));
                write_fast(log, 2003);
                log.info("normal oversize {}", large_arg);
                write_fast(log, 2004);
                write_fast_level(log, bq::log_level::info, 1);
                write_fast_level(log, bq::log_level::warning, 2);
                log.force_flush();
                const bq::string path = TO_ABSOLUTE_PATH(file_name + "_1.log", 0);
                const bq::string data = bq::file_manager::read_all_text(path);
                result.add_result(data.find("fast 0") != bq::string::npos, "fast text first");
                result.add_result(data.find("fast 999") != bq::string::npos, "fast text last");
                result.add_result(data.find("normal 0") != bq::string::npos, "standard text first");
                result.add_result(data.find("normal 999") != bq::string::npos, "standard text last");
                result.add_result(data.find("normal after idle 42") != bq::string::npos,
                    "standard text after idle fast mode");
                result.add_result(data.find("dynamic first 1") != bq::string::npos
                        && data.find("dynamic first 2") != bq::string::npos,
                    "fast dynamic format uses first normalized value");
                result.add_result(data.find("fast 2000") != bq::string::npos, "fast text after compaction");
                result.add_result(data.find("fast 1099") != bq::string::npos, "fast text from exited thread");
                result.add_result(data.find("fast 2001") != bq::string::npos, "fast text after thread exit");
                result.add_result(data.find("single evaluation 1") != bq::string::npos,
                    "fast argument evaluated once in text");
                result.add_result(data.find("fast without arguments") != bq::string::npos,
                    "fast text without arguments");
                result.add_result(data.find("utf16 7") != bq::string::npos, "fast utf16 format");
                result.add_result(data.find("utf32 8") != bq::string::npos, "fast utf32 format");
                result.add_result(data.find("array 9") != bq::string::npos, "fast format from a char array without terminator");
                result.add_result(data.find("array copy 10") != bq::string::npos, "fast format from a terminated char array");
                result.add_result(data.find("oversize xxx") != bq::string::npos, "fast oversize text");
                result.add_result(data.find("normal after oversize 2002") != bq::string::npos,
                    "standard text after fast oversize");
                result.add_result(data.find("fast 2003") != bq::string::npos, "fast text after oversize");
                result.add_result(data.find("normal oversize xxx") != bq::string::npos,
                    "standard oversize after fast records");
                result.add_result(data.find("fast 2004") != bq::string::npos,
                    "fast record after standard oversize");
                result.add_result(data.find("[W]\tdynamic 2") != bq::string::npos,
                    "fast site level rebinding");
                const bq::string snapshot = log.take_snapshot("localtime");
                result.add_result(snapshot.find("fast 2003") != bq::string::npos,
                    "fast record snapshot");
                result.add_result(log.is_valid() && !bq::file_manager::is_file(TO_ABSOLUTE_PATH(file_name + "_raw_1.lograw", 0)),
                    "removed raw_file appender is ignored");
                result.add_result(decode_has_both(TO_ABSOLUTE_PATH(file_name + "_compressed_1.logcompr", 0)),
                    "fast and standard compressed file");
                test_site_init_race(result);
                test_inline_support(result, log);
                test_inline_wrap(result);
                test_clock_off_logging_thread(result);
                test_stale_read_cursor_cache(result);
                test_counter_records(result);
                test_partially_visible_site(result);
                test_generated_category(result);
                test_level_bitmaps(result);
                test_site_level_word(result);
                test_meta_capacity_refusal(result);
                test_hp_thread_info(result);
                test_recovery(result);
                test_recovery_cross(result);
                test_log_crash_recovery(result);
                test_log_handle(result);
                return result;
            }
        };
    }
}
