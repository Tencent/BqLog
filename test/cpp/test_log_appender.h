#pragma once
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
#include <atomic>
#include <cstdio>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include "test_base.h"
#include "bq_log/log/log_imp.h"
#include "bq_log/types/storage/instance_storage.h"
#include "bq_log/log/appender/appender_console.h"
#include "bq_log/log/appender/appender_file_base.h"
#include "bq_log/log/appender/appender_file_binary.h"
#include "bq_log/log/appender/appender_file_compressed.h"
#include "bq_log/log/appender/appender_file_text.h"
#include "bq_log/global/log_vars.h"
#include "bq_log/types/buffer/log_buffer.h"
#include "bq_log/log/decoder/appender_decoder_base.h"
#include "bq_log/log/decoder/appender_decoder_compressed.h"

namespace bq {
    namespace test {
        void clear_appender_file_base_test_folder()
        {
            if (bq::file_manager::is_dir(TO_ABSOLUTE_PATH("appender_test", 0))) {
                bq::file_manager::remove_file_or_dir(TO_ABSOLUTE_PATH("appender_test", 0));
            }
        }
        class appender_file_base_for_test : public appender_file_base {
            template <typename AppenderType>
            friend void do_appender_test(test_result& result, const bq::string test_name, bool use_decoder, const bq::string& pub_key, const bq::string& private_key);

        protected:
            virtual bool parse_exist_log_file(parse_file_context& context) override
            {
                (void)context;
                return true;
            }
            virtual bq::string get_file_ext_name() override
            {
                return ".ft";
            }
            virtual bool init_impl(const bq::property_value& config_obj) override
            {
                if (!appender_file_base::init_impl(config_obj)) {
                    return false;
                }
                set_flush_when_destruct(false);
                open_new_indexed_file_by_name();
                return true;
            }

        public:
            void read_mode()
            {
                seek_read_file_absolute(static_cast<size_t>(0));
            }
        };
        class appender_file_binary_for_test : public appender_file_binary {
            template <typename AppenderType>
            friend void do_appender_test(test_result& result, const bq::string test_name, bool use_decoder, const bq::string& pub_key, const bq::string& private_key);

        protected:
            virtual bool parse_exist_log_file(parse_file_context& context) override
            {
                return appender_file_binary::parse_exist_log_file(context);
            }
            virtual bq::string get_file_ext_name() override
            {
                return ".bt";
            }
            virtual appender_file_binary::appender_format_type get_appender_format() const override
            {
                return appender_format_type::compressed;
            }
            virtual uint32_t get_binary_format_version() const override
            {
                return 1;
            }
            virtual bool init_impl(const bq::property_value& config_obj) override
            {
                appender_file_binary::init_impl(config_obj);
                set_flush_when_destruct(false);
                open_new_indexed_file_by_name();
                return true;
            }

        public:
            void read_mode()
            {
                parse_file_context context("test_appender_file");
                ;
                parse_exist_log_file(context); // used to seek file to begin of data section
            }

            bool new_begin_for_test(bq::log_entry_handle& handle)
            {
                return on_log_item_new_begin(handle);
            }

            bool write_payload_for_test(const bq::array<uint8_t>& data)
            {
                auto handle = alloc_write_cache(data.size());
                memcpy(handle.data(), data.begin(), data.size());
                return_write_cache(handle);
                mark_write_finished();
                flush_write_cache();
                return get_pendding_flush_written_size() == 0;
            }
        };
        class appender_file_binary_recovery_for_test : public appender_file_binary_for_test {
        public:
            bool begin_log_buffer_recovery_for_test()
            {
                _log_entry_head_def head {};
                head.timestamp_epoch = bq::platform::high_performance_epoch_ms();
                log_entry_handle handle(reinterpret_cast<const uint8_t*>(&head), sizeof(head));
                return on_log_item_recovery_begin(handle);
            }

            const bq::string& get_output_path_for_test() const
            {
                return const_cast<appender_file_binary_recovery_for_test*>(this)->get_file_handle().abs_file_path();
            }
        };
        class appender_file_binary_appender_recovery_for_test : public appender_file_binary {
        protected:
            virtual bool parse_exist_log_file(parse_file_context& context) override
            {
                return appender_file_binary::parse_exist_log_file(context);
            }
            virtual bq::string get_file_ext_name() override
            {
                return ".bt";
            }
            virtual appender_file_binary::appender_format_type get_appender_format() const override
            {
                return appender_format_type::compressed;
            }
            virtual uint32_t get_binary_format_version() const override
            {
                return 1;
            }
            virtual bool init_impl(const bq::property_value& config_obj) override
            {
                return appender_file_binary::init_impl(config_obj);
            }

        public:
            bool append_appender_recovery_to_file_for_test(const bq::string& path)
            {
                bq::array<uint8_t> empty;
                return append_appender_recovery_to_file_for_test(path, empty);
            }

            bool append_appender_recovery_to_file_for_test(const bq::string& path, const bq::array<uint8_t>& data)
            {
                if (!open_file_with_write_exclusive(path)) {
                    return false;
                }
                if (!on_appender_file_recovery_begin()) {
                    return false;
                }
                if (!data.is_empty()) {
                    auto handle = alloc_write_cache(data.size());
                    memcpy(handle.data(), data.begin(), data.size());
                    return_write_cache(handle);
                    mark_write_finished();
                    flush_write_cache();
                }
                return get_pendding_flush_written_size() == 0;
            }
        };
        class appender_file_text_recovery_for_test : public appender_file_text {
        public:
            // Same order as appender_file_base::try_recover(): begin marker, cached data, end marker.
            bool write_recovery_block_for_test(const bq::string& path, const bq::string& cached_line)
            {
                if (!open_file_with_write_exclusive(path)) {
                    return false;
                }
                if (!on_appender_file_recovery_begin()) {
                    return false;
                }
                auto handle = alloc_write_cache(cached_line.size());
                memcpy(handle.data(), cached_line.c_str(), cached_line.size());
                return_write_cache(handle);
                mark_write_finished();
                flush_write_cache();
                on_appender_file_recovery_end();
                return get_pendding_flush_written_size() == 0;
            }
        };
        class appender_file_compressed_mmap_for_test : public appender_file_compressed {
        protected:
            virtual bool init_impl(const bq::property_value& config_obj) override
            {
                if (!appender_file_compressed::init_impl(config_obj)) {
                    return false;
                }
                set_flush_when_destruct(false);
                return true;
            }

        public:
            bq::string get_output_path_for_test()
            {
                return get_file_handle().abs_file_path();
            }

            bq::string get_mmap_path_for_test()
            {
                return get_mmap_file_path();
            }
        };
        class appender_file_binary_rolling_for_test : public appender_file_binary_for_test {
            template <typename AppenderType>
            friend void do_appender_test(test_result& result, const bq::string test_name, bool use_decoder, const bq::string& pub_key, const bq::string& private_key);

        protected:
            virtual bool init_impl(const bq::property_value& config_obj)
            {
                const_cast<bq::property_value&>(config_obj).add_object_item("max_file_size", static_cast<bq::property_value::integral_type>(1024 * 1024 * 3));
                return appender_file_binary_for_test::init_impl(config_obj);
            }
        };
        class appender_decoder_for_test : public appender_decoder_base {
            template <typename AppenderType>
            friend void do_appender_test(test_result& result, const bq::string test_name, bool use_decoder, const bq::string& pub_key, const bq::string& private_key);

        protected:
            virtual appender_decode_result init_private() override
            {
                return appender_decode_result::success;
            }
            virtual appender_decode_result decode_private() override
            {
                return appender_decode_result::success;
            }
            virtual uint32_t get_binary_format_version() const override
            {
                return 1;
            }

            // The runtime segment layer without the record layer: walks segments, returns payload bytes.
            virtual bool is_supported_enc_type(appender_file_binary::appender_encryption_type type) const override
            {
                return type == appender_file_binary::appender_encryption_type::plaintext
                    || type == appender_file_binary::appender_encryption_type::rsa_kem_chacha;
            }

            virtual bool setup_segment(const appender_file_binary::appender_file_segment_head& head, uint64_t seg_start) override
            {
                seg_enc_type_ = head.enc_type;
                seg_rounds_ = 0;
                seg_payload_base_ = seg_start + appender_file_binary::plaintext_payload_base_offset;
                if (head.enc_type == appender_file_binary::appender_encryption_type::plaintext) {
                    return true;
                }
                appender_file_binary::appender_segment_encryption_head enc_head;
                if (read_from_file_directly(&enc_head, sizeof(enc_head)) < sizeof(enc_head)) {
                    return false;
                }
                if (!appender_file_binary::derive_segment_key_from_head(enc_head, private_key_, seg_key_, seg_rounds_)) {
                    return false;
                }
                seg_payload_base_ = seg_start + appender_file_binary::encrypted_payload_base_offset;
                return true;
            }

            virtual bool decrypt_segment_chunk(uint8_t* data, size_t size, uint64_t file_pos) override
            {
                if (seg_enc_type_ == appender_file_binary::appender_encryption_type::plaintext) {
                    return true;
                }
                if (file_pos < seg_payload_base_) {
                    return false;
                }
                bq::appender_file_binary::transform_segment_payload(data, size, file_pos - seg_payload_base_, seg_key_, seg_rounds_);
                return true;
            }

        public:
            bool read_payload_for_test(const bq::array<uint8_t>& expected)
            {
                auto handle = read_with_cache(expected.size());
                return handle.len() == expected.size()
                    && memcmp(handle.data(), expected.begin(), expected.size()) == 0;
            }

            bool is_eof_for_test()
            {
                return read_with_cache(1).len() == 0;
            }

        private:
            bq::appender_file_binary::segment_key seg_key_ {};
            uint8_t seg_rounds_ = 0;
            uint64_t seg_payload_base_ = 0;
            bq::appender_file_binary::appender_encryption_type seg_enc_type_ = bq::appender_file_binary::appender_encryption_type::plaintext;
        };

        template <typename AppenderType>
        void do_appender_test(test_result& result, const bq::string test_name, bool use_decoder, const bq::string& pub_key, const bq::string& private_key)
        {
            test_output_dynamic_param(bq::log_level::info, "%s test begin, please wait...                \r", test_name.c_str());
            clear_appender_file_base_test_folder();
            log_imp log_obj;
            bq::array<bq::string> categories;
            categories.push_back("");
            categories.push_back("CategoryA");
            categories.push_back("CategoryA.ModuleB");
            categories.push_back("CategoryB");
            bq::property_value log_config = bq::property_value::create_from_string(
                bq::string("log.recovery=") + (recovery_available() ? "true" : "false")
                + "\nappenders_config.appender_0.type=console\n");
            log_obj.init(test_name, log_config, categories);
            bq::string appender_config_str = R"(
                        type=text_file
                        levels=[all]
                        file_name=appender_test/%appender_name%
                        base_dir_type=0
                        enable_rolling_log_file=false
                        %pub_key%
                        )";
            appender_config_str = appender_config_str.replace("%appender_name%", test_name);
            appender_config_str = appender_config_str.replace("%pub_key%", pub_key.is_empty() ? "" : ("pub_key=" + pub_key));
            bq::property_value appender_config = bq::property_value::create_from_string(appender_config_str);
            size_t total_write_size = 0;
            while (true) {
                AppenderType appender_write;
                appender_write.init("test_appender", appender_config, &log_obj);
                // Simulate lost caches only when recovery is actually enabled.
                appender_write.set_flush_when_destruct(!log_obj.get_buffer().get_config().need_recovery);
                for (int32_t i = 0; i < 32; ++i) {
                    std::random_device sd;
                    std::minstd_rand linear_ran(sd());
                    std::uniform_int_distribution<size_t> rand_seq(1, 128 * 1024);
                    size_t new_size = rand_seq(linear_ran);
                    auto handle = appender_write.alloc_write_cache(new_size);
                    result.add_result(handle.allcoated_len() == new_size, "%s alloc test", test_name.c_str());
                    for (size_t pos = 0; pos < handle.allcoated_len(); ++pos) {
                        size_t byte_pos = total_write_size + pos;
                        uint32_t value = static_cast<uint32_t>(byte_pos & (~(sizeof(uint32_t) - static_cast<size_t>(1))));
                        size_t offset = byte_pos & (sizeof(uint32_t) - static_cast<size_t>(1));
                        uint8_t value_byte = *(static_cast<uint8_t*>(static_cast<void*>(&value)) + offset);
                        handle.data()[pos] = value_byte;
                    }
                    if (new_size % 24 == 0) {
                        std::uniform_int_distribution<size_t> rand_seq2(1, new_size);
                        new_size = rand_seq2(linear_ran);
                        handle.reset_used_len(new_size);
                    }
                    appender_write.return_write_cache(handle);
                    if ((i % bq::max_value(i % 4, 1)) == 0) {
                        appender_write.mark_write_finished();
                    }
                    total_write_size += new_size;
                }
                appender_write.mark_write_finished();
                size_t total_size = private_key.is_empty() ? (128 * 1024 * 1024) : (4 * 1024 * 1024);
                if (total_write_size > total_size) {
                    appender_write.flush_write_cache();
                    appender_write.flush_write_io();
                    break;
                }
            }
            if (use_decoder) {
                size_t left_read_size = total_write_size;
                size_t byte_pos = 0;
                bool check_result = true;
                for (int32_t file_idx = 1;; ++file_idx) {
                    char idx_str[32];
                    snprintf(idx_str, sizeof(idx_str), "%" PRId32, file_idx);
                    auto file_path = TO_ABSOLUTE_PATH("appender_test/" + test_name + +idx_str + ".bt", 0);
                    bq::file_handle file;
                    if (bq::file_manager::is_file(file_path)) {
                        file = bq::file_manager::instance().open_file(file_path, bq::file_open_mode_enum::read);
                    }
                    if (!file) {
                        if (left_read_size != 0) {
                            result.add_result(check_result, "%s read size test", test_name.c_str());
                        }
                        break;
                    }
                    appender_decoder_for_test decoder_read;
                    decoder_read.init(file, private_key);
                    while (left_read_size > 0 && check_result) {
                        std::random_device sd;
                        std::minstd_rand linear_ran(sd());
                        std::uniform_int_distribution<size_t> rand_seq(1, 128 * 1024);
                        size_t read_size = rand_seq(linear_ran);
                        auto handle = decoder_read.read_with_cache(read_size);
                        if (handle.len() > left_read_size) {
                            result.add_result(false, "%s read size test", test_name.c_str());
                            check_result = false;
                            break;
                        }
                        if (handle.len() == 0) {
                            break;
                        }
                        left_read_size -= handle.len();
                        for (size_t i = 0; i < handle.len(); ++i) {
                            uint32_t expected_read_value = static_cast<uint32_t>(byte_pos & (~(sizeof(uint32_t) - static_cast<size_t>(1))));
                            size_t offset = byte_pos & (sizeof(uint32_t) - static_cast<size_t>(1));
                            uint8_t expected_value_byte = *(static_cast<uint8_t*>(static_cast<void*>(&expected_read_value)) + offset);
                            if (expected_value_byte != handle.data()[i]) {
                                check_result = false;
                                break;
                            }
                            byte_pos++;
                        }
                    }
                }
                result.add_result(check_result, "%s read content test", test_name.c_str());
            } else {
                AppenderType appender_read;
                appender_read.init("test_appender", appender_config, &log_obj);
                appender_read.read_mode();
                size_t left_read_size = total_write_size;
                size_t byte_pos = 0;
                bool check_result = true;
                while (left_read_size > 0 && check_result) {
                    std::random_device sd;
                    std::minstd_rand linear_ran(sd());
                    std::uniform_int_distribution<size_t> rand_seq(1, 128 * 1024);
                    size_t read_size = rand_seq(linear_ran);
                    auto handle = appender_read.read_with_cache(read_size);
                    if (handle.len() > left_read_size || handle.len() == 0) {
                        result.add_result(false, "%s read size test", test_name.c_str());
                        check_result = false;
                        break;
                    }
                    left_read_size -= handle.len();
                    for (size_t i = 0; i < handle.len(); ++i) {
                        uint32_t expected_read_value = static_cast<uint32_t>(byte_pos & (~(sizeof(uint32_t) - static_cast<size_t>(1))));
                        size_t offset = byte_pos & (sizeof(uint32_t) - static_cast<size_t>(1));
                        uint8_t expected_value_byte = *(static_cast<uint8_t*>(static_cast<void*>(&expected_read_value)) + offset);
                        if (expected_value_byte != handle.data()[i]) {
                            check_result = false;
                            break;
                        }
                        byte_pos++;
                    }
                }
                result.add_result(check_result, "%s read content test", test_name.c_str());
            }
            test_output_dynamic(bq::log_level::info, "                                                                              \r");
        }

        class test_log_appender : public test_base {
        private:
            enum class recovery_encryption_mode : uint8_t {
                plaintext,
                key_a,
                key_b,
            };

            bool recovery_mmap_test_done_ = false;

            static appender_file_binary::appender_encryption_type get_encryption_type(recovery_encryption_mode mode)
            {
                return mode == recovery_encryption_mode::plaintext
                    ? appender_file_binary::appender_encryption_type::plaintext
                    : appender_file_binary::appender_encryption_type::rsa_kem_chacha;
            }

            static const char* get_encryption_mode_name(recovery_encryption_mode mode)
            {
                switch (mode) {
                case recovery_encryption_mode::plaintext:
                    return "plain";
                case recovery_encryption_mode::key_a:
                    return "key_a";
                case recovery_encryption_mode::key_b:
                    return "key_b";
                }
                return "unknown";
            }

            static bq::string get_recovery_pub_key(recovery_encryption_mode mode, const bq::string& pub_key_a, const bq::string& pub_key_b)
            {
                if (mode == recovery_encryption_mode::key_a) {
                    return pub_key_a;
                }
                if (mode == recovery_encryption_mode::key_b) {
                    return pub_key_b;
                }
                return "";
            }

            static bq::array<uint8_t> make_recovery_log_entry(uint64_t id)
            {
                static const char format[] = "recovery";
                const size_t format_size = sizeof(format) - 1;
                const size_t ext_offset = sizeof(_log_entry_head_def) + bq::align_4(format_size);
                bq::array<uint8_t> data;
                data.fill_uninitialized(ext_offset + sizeof(_log_entry_ext_head_def));
                memset(data.begin(), 0, data.size());
                auto* head = reinterpret_cast<_log_entry_head_def*>(&data[0]);
                head->timestamp_epoch = bq::platform::high_performance_epoch_ms() + id;
                head->ext_info_offset = static_cast<uint32_t>(ext_offset);
                head->category_idx = 0;
                head->log_thread_id = 1;
                head->format_hash = id;
                head->log_format_str_type = static_cast<uint8_t>(log_arg_type_enum::string_utf8_type);
                head->level = static_cast<uint8_t>(log_level::info);
                head->log_format_data_len = static_cast<uint32_t>(format_size);
                memcpy(data.begin() + static_cast<ptrdiff_t>(sizeof(_log_entry_head_def)), format, format_size);
                reinterpret_cast<_log_entry_ext_head_def*>(&data[ext_offset])->thread_name_len_ = 0;
                return data;
            }

            static bq::array<uint8_t> make_segment_payload(uint32_t case_index, uint32_t segment_index)
            {
                bq::array<uint8_t> data;
                data.fill_uninitialized(73 + segment_index * 29);
                for (size_t i = 0; i < data.size(); ++i) {
                    data[i] = static_cast<uint8_t>((case_index * 31 + segment_index * 17 + i) & 0xFF);
                }
                return data;
            }

            static bool write_recovery_log_entry(log_buffer& buffer, const bq::array<uint8_t>& data)
            {
                auto write_handle = buffer.alloc_write_chunk(static_cast<uint32_t>(data.size()), reinterpret_cast<const _log_entry_head_def*>(&data[0])->timestamp_epoch);
                if (write_handle.result != enum_buffer_result_code::success) {
                    buffer.commit_write_chunk(write_handle);
                    return false;
                }
                memcpy(write_handle.data_addr, data.begin(), data.size());
                buffer.commit_write_chunk(write_handle);
                return true;
            }

            static bq::property_value make_recovery_log_config(const bq::string& file_name, const bq::string& pub_key)
            {
                bq::string config = "log.thread_mode=async\n"
                                    "log.recovery=true\n"
                                    "log.buffer_size=4096\n"
                                    "appenders_config.appender.type=compressed_file\n"
                                    "appenders_config.appender.levels=[all]\n"
                                    "appenders_config.appender.file_name="
                    + file_name + "\n"
                                  "appenders_config.appender.base_dir_type=0\n"
                                  "appenders_config.appender.enable_rolling_log_file=false\n";
                if (!pub_key.is_empty()) {
                    config += "appenders_config.appender.pub_key=" + pub_key + "\n";
                }
                return bq::property_value::create_from_string(config);
            }

            static bq::property_value make_recovery_parent_log_config()
            {
                return bq::property_value::create_from_string(R"(
                    log.thread_mode=async
                    log.recovery=true
                    log.buffer_size=4096
                    appenders_config.parent_console.type=console
                    appenders_config.parent_console.levels=[all]
                )");
            }

            void do_console_appender_test(test_result& result)
            {
                test_output_dynamic(bq::log_level::info, "appender_console test begin, please wait...                \r");
                clear_appender_file_base_test_folder();
                (void)result;
            }
            static uint64_t get_log_dir_size(const bq::string& relative_dir)
            {
                bq::array<bq::string> files;
                bq::file_manager::get_all_files(TO_ABSOLUTE_PATH(relative_dir, 0), files, true);
                uint64_t total = 0;
                for (const auto& file : files) {
                    if (!file.end_with("/")) {
                        total += bq::file_manager::get_file_size(file);
                    }
                }
                return total;
            }

            // A file appender configured without file_name used to fail while setting up the write
            // cache, reading a member only a successful parse assigns.
            void do_appender_config_reject_test(test_result& result)
            {
                test_output_dynamic(bq::log_level::info, "appender config validation test begin, please wait...          \r");
                // a folder of its own: the log created here stays alive and keeps its file open,
                // so it must not share the folder the later cases delete
                bq::file_manager::remove_file_or_dir(TO_ABSOLUTE_PATH("appender_config_test", 0));

                const bq::string appender_without_file_name = "appenders_config.no_name.type=text_file\n"
                                                              "appenders_config.no_name.levels=[all]\n";

                {
                    bq::log log_obj = bq::log::create_log("reject_text_file_without_file_name", appender_without_file_name);
                    result.add_result(!log_obj.is_valid(), "create_log fails when a text_file appender has no file_name");
                }
                {
                    bq::log log_obj = bq::log::create_log("reject_compressed_file_without_file_name",
                        "appenders_config.no_name.type=compressed_file\n"
                        "appenders_config.no_name.levels=[all]\n");
                    result.add_result(!log_obj.is_valid(), "create_log fails when a compressed_file appender has no file_name");
                }
                {
                    bq::log log_obj = bq::log::create_log("reject_blank_file_name",
                        "appenders_config.blank.type=text_file\n"
                        "appenders_config.blank.file_name=   \n"
                        "appenders_config.blank.levels=[all]\n");
                    result.add_result(!log_obj.is_valid(), "create_log fails when file_name holds only blanks");
                }

                // a type this version does not know is skipped, the log itself still works
                {
                    bq::log log_obj = bq::log::create_log("ignore_unknown_appender_type",
                        "appenders_config.removed.type=raw_file\n"
                        "appenders_config.removed.file_name=appender_config_test/ignored\n"
                        "appenders_config.console.type=console\n"
                        "appenders_config.console.enable=false\n"
                        "appenders_config.console.levels=[all]\n");
                    result.add_result(log_obj.is_valid(), "create_log survives an appender type it does not know");
                }

                // a rejected reset must not disturb the appender that is working right now
                {
                    const bq::string keep_dir = "appender_config_test/reset_reject";
                    bq::log log_obj = bq::log::create_log("reset_reject_keeps_appender",
                        bq::string("appenders_config.f.type=text_file\n") + "appenders_config.f.file_name=" + keep_dir + "/keep\n" + "appenders_config.f.levels=[all]\n");
                    result.add_result(log_obj.is_valid(), "create_log for the reset test succeeds");

                    log_obj.info("before the rejected reset %d", 1);
                    log_obj.force_flush();
                    const uint64_t size_before = get_log_dir_size(keep_dir);

                    result.add_result(!log_obj.reset_config(appender_without_file_name), "reset_config fails when an appender has no file_name");

                    log_obj.info("after the rejected reset %d", 2);
                    log_obj.force_flush();
                    const uint64_t size_after = get_log_dir_size(keep_dir);
                    result.add_result(size_before > 0 && size_after > size_before,
                        "the appender keeps writing after a rejected reset_config, size %" PRIu64 " -> %" PRIu64,
                        size_before, size_after);

                    const bq::string new_dir = "appender_config_test/reset_accept";
                    result.add_result(log_obj.reset_config(bq::string("appenders_config.f.type=text_file\n") + "appenders_config.f.file_name=" + new_dir + "/new\n" + "appenders_config.f.levels=[all]\n"),
                        "reset_config accepts a valid appender config");
                    log_obj.info("after the accepted reset %d", 3);
                    log_obj.force_flush();
                    result.add_result(get_log_dir_size(new_dir) > 0, "the replaced appender writes into the new file");
                }
            }

            static void write_8k_test_file(const bq::string& relative_path)
            {
                char bytes[8192];
                memset(bytes, 'o', sizeof(bytes));
                auto handle = bq::file_manager::instance().open_file(TO_ABSOLUTE_PATH(relative_path, 0), file_open_mode_enum::auto_create | file_open_mode_enum::read_write);
                bq::file_manager::instance().truncate_file(handle, 0);
                bq::file_manager::instance().write_file(handle, bytes, sizeof(bytes));
                bq::file_manager::instance().flush_file(handle);
            }

            void do_file_size_rotation_test(test_result& result)
            {
                const bq::string dir = TO_ABSOLUTE_PATH("appender_size_test", 0);
                bq::file_manager::remove_file_or_dir(dir);
                bq::file_manager::create_directory(dir);
                write_8k_test_file("appender_size_test/limit_1.log");

                const bq::string config = "log.thread_mode=sync\n"
                                          "appenders_config.f.type=text_file\n"
                                          "appenders_config.f.levels=[all]\n"
                                          "appenders_config.f.file_name=appender_size_test/limit\n"
                                          "appenders_config.f.always_create_new_file=false\n"
                                          "appenders_config.f.enable_rolling_log_file=false\n"
                                          "appenders_config.f.max_file_size=";
                bq::log log_obj = bq::log::create_log("file_size_rotation", config + "8192\n");
                log_obj.info("first");
                const uint64_t size = bq::file_manager::get_file_size(dir + "/limit_2.log");
                result.add_result(size > 0 && bq::file_manager::get_file_size(dir + "/limit_1.log") == 8192,
                    "a reopened file exactly at its size limit is skipped");
                if (size == 0) {
                    return;
                }

                char limit[32];
                snprintf(limit, sizeof(limit), "%" PRIu64 "\n", size);
                result.add_result(log_obj.reset_config(config + limit), "lower the limit to the size of the open file");
                log_obj.info("second entry crosses the new limit");
                const uint64_t third_size = bq::file_manager::get_file_size(dir + "/limit_3.log");
                result.add_result(third_size >= size && bq::file_manager::get_file_size(dir + "/limit_2.log") == size
                        && !bq::file_manager::is_file(dir + "/limit_4.log"),
                    "a new limit applies immediately, and a flush leaves rotation to the next entry");

                log_obj.info("third entry crosses the new limit");
                const uint64_t fourth_size = bq::file_manager::get_file_size(dir + "/limit_4.log");
                result.add_result(fourth_size >= size && bq::file_manager::get_file_size(dir + "/limit_3.log") == third_size,
                    "the next entry rotates after a flush reaches the limit");
                result.add_result(log_obj.reset_config(config + "0\n"), "remove the size limit from the open file");
                log_obj.info("fourth entry");
                result.add_result(bq::file_manager::get_file_size(dir + "/limit_4.log") > fourth_size
                        && !bq::file_manager::is_file(dir + "/limit_5.log"),
                    "removing the limit cancels pending size rotation");
            }

            // capacity_limit and expire_time clean only the files this appender wrote, which are "<file_name>_<index><ext>"
            // and "<file_name>_<YYYYMMDD>_<index><ext>". A second appender named "app_error" in the same directory keeps its files.
            void do_file_cleanup_test(test_result& result)
            {
                test_output_dynamic(bq::log_level::info, "appender file cleanup test begin, please wait...          \r");
                struct cleanup_case {
                    const char* name;
                    const char* limit_config;
                    bool rolling;
                    bool expire;
                };
                const cleanup_case cases[] = {
                    { "capacity", "capacity_limit=4096", false, false },
                    { "expire", "expire_time_seconds=1", false, true },
                    { "rolling_date", "capacity_limit=4096", true, false }
                };
                for (const cleanup_case& cleanup : cases) {
                    const bq::string dir = bq::string("appender_cleanup_test/") + cleanup.name;
                    bq::file_manager::remove_file_or_dir(TO_ABSOLUTE_PATH(dir, 0));
                    bq::file_manager::create_directory(TO_ABSOLUTE_PATH(dir, 0));
                    bq::array<bq::string> own_files;
                    bq::array<bq::string> other_files;
                    if (cleanup.rolling) {
                        // Own file of a past date: the rolling form has to be recognized whatever the day is.
                        own_files.push_back(dir + "/app_20240101_1.log");
                        other_files.push_back(dir + "/app_error_20240101_1.log");
                    } else {
                        own_files.push_back(dir + "/app_7.log");
                        own_files.push_back(dir + "/app_20250101_3.log");
                        other_files.push_back(dir + "/app_error_7.log");
                        other_files.push_back(dir + "/app_error_20250101_3.log");
                        other_files.push_back(dir + "/app_backup.log");
                    }
                    for (const bq::string& file : own_files) {
                        write_8k_test_file(file);
                    }
                    for (const bq::string& file : other_files) {
                        write_8k_test_file(file);
                    }
                    bool prepared = bq::file_manager::get_file_size(TO_ABSOLUTE_PATH(own_files[0], 0)) == 8192;
                    result.add_result(prepared, "the %s cleanup case starts with an 8KB file of the appender", cleanup.name);
                    if (cleanup.expire) {
                        bq::platform::thread::sleep(2100);
                    }
                    bq::string config = bq::string("log.thread_mode=sync\n") + "appenders_config.f.type=text_file\n" + "appenders_config.f.levels=[all]\n" + "appenders_config.f.always_create_new_file=true\n" + "appenders_config.f.file_name=" + dir + "/app\n" + "appenders_config.f." + cleanup.limit_config + "\n"
                        + (cleanup.rolling ? "appenders_config.f.enable_rolling_log_file=true\n" : "appenders_config.f.enable_rolling_log_file=false\n");
                    bq::log log_obj = bq::log::create_log(bq::string("cleanup_") + cleanup.name, config);
                    result.add_result(log_obj.is_valid(), "create_log for the %s cleanup case succeeds", cleanup.name);
                    log_obj.info("cleanup test %d", 1);
                    log_obj.force_flush();
                    for (const bq::string& file : own_files) {
                        result.add_result(!bq::file_manager::is_file(TO_ABSOLUTE_PATH(file, 0)), "%s cleanup removes the appender's own file %s", cleanup.name, file.c_str());
                    }
                    for (const bq::string& file : other_files) {
                        result.add_result(bq::file_manager::is_file(TO_ABSOLUTE_PATH(file, 0)), "%s cleanup keeps the file of another appender %s", cleanup.name, file.c_str());
                    }
                }
            }

            void do_file_appender_test(test_result& result)
            {
                do_appender_test<appender_file_base_for_test>(result, "appender_file_base_test", false, "", "");
            }
            void do_binary_appender_test(test_result& result)
            {
                do_appender_test<appender_file_binary_for_test>(result, "appender_file_binary_test", false, "", "");
            }
            void do_binary_appender_rolling_test(test_result& result)
            {
                do_appender_test<appender_file_binary_rolling_for_test>(result, "appender_file_binary_rolling_test", true, "", "");
            }
            void do_binary_appender_test_with_enc(test_result& result)
            {
                bq::string pub_key = bq::string("ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQCwv3QtDXB/fQN+FonyOHuS2uC6IZc16bfd6qQk4ykBOt3nTfBFc")
                    + "Nr8ZWvvcf4H0hFkrpMtQ0AJO057GhVTQCCfnvfStSq2Yra+O5VGpI5Q6NLrUuVERimjNgwtxbXt3P8Nw87jEIJiY/8m2FUXhZE"
                    + "PwoA7t+2/953cNE1itJskJtojwaUlMN0dXBJxs4NP8MfBPPZQ5vNV8xgEf1SCQzQBAJsofy1kPHHqJNBXUBsNA44SP5H95JOz+"
                    + "r0oaNkYxT88Zk4tbk5N3hk5aXyZVp49OqhrXCPf5owDa4Lqk4UzVTk9EimxvtSuiUTzr7IJhHYy7jsGnSgq6dH0xlUfxKeX pippocao@PIPPOCAO-PC6";
                bq::string priv_key = bq::string("-----BEGIN RSA PRIVATE KEY-----\n")
                    + "MIIEpAIBAAKCAQEAsL90LQ1wf30DfhaJ8jh7ktrguiGXNem33eqkJOMpATrd503w\n"
                    + "RXDa/GVr73H+B9IRZK6TLUNACTtOexoVU0Agn5730rUqtmK2vjuVRqSOUOjS61Ll\n"
                    + "REYpozYMLcW17dz/DcPO4xCCYmP/JthVF4WRD8KAO7ftv/ed3DRNYrSbJCbaI8Gl\n"
                    + "JTDdHVwScbODT/DHwTz2UObzVfMYBH9UgkM0AQCbKH8tZDxx6iTQV1AbDQOOEj+R\n"
                    + "/eSTs/q9KGjZGMU/PGZOLW5OTd4ZOWl8mVaePTqoa1wj3+aMA2uC6pOFM1U5PRIp\n"
                    + "sb7UrolE86+yCYR2Mu47Bp0oKunR9MZVH8SnlwIDAQABAoIBACtaWpmuYTi0JkYo\n"
                    + "Kx/hoNXtoA+nq5pKwJHLOwXdPjKSCNnycQvnWZ9tFSN/V2r9qMyEUY9ZnnxlMqPZ\n"
                    + "Sv/Hi/j7Ghhx3Y8s+VwB62SPemT4JrwX8ipj91SULjqP80br3Re4PqfNZd3SX0Rc\n"
                    + "7co+Nc2izKdZPxTGHM9leNHMMP2VrVbZeSlQBnqlFVMqi2g9ukMGZG10vPdIJV7z\n"
                    + "5dqWaKuW/2F8dp/o6i/uUDWAH4fITLD1PLqx5/kP8ohOXup8wxYaY8jhKlvswuCh\n"
                    + "qlY773SamnrIGctQWe63Fe9q7hzs3vcCOfciFYsVX2qfHPvGORzd8DgMwe3TFbrM\n"
                    + "nmUijcECgYEA5zyarIPQfbEsmMtKgY7OSz+M1SaOE9r/I0Hl2dz7f0r7JocZ6KUj\n"
                    + "NinbX/zvJ7AMzDUefbptjf9F4vNa0eBZmSZDAiWm3byvMKS5uLboFNrKnYptIc3c\n"
                    + "0CzDzC+nMi4NrPoAZZrUyJw1Emr7gWVVG2FW2NatOVqfPq3XBbk9dncCgYEAw60H\n"
                    + "FqcvrSTAVSk9L+TB8Fn92p5YQtaV7CSZj9GQdvfs+pIkPlq+jYvSH7nYjK2Qlq+h\n"
                    + "sn+3YcVVczbGuhSLuq4bHPd46HOjya3rbAq39RxlpFRFjZ4hici4XIFKnB7Kylta\n"
                    + "Ph6nNq9m5tdFZ1SurgLlOaxg2AwLAia2V5L5/+ECgYAzmhmmP/Ap7HzYSB2DVfwB\n"
                    + "XNgvxN/V3HwtQQprGN5i5LexPFryyM9XyfVzsT0pbScd9wir5AuIsZvF7qqoxVkZ\n"
                    + "TSmM9BwNxYqO32O2rdKSvNSUXYzHC2qoZiT3jvbPwuk4Xb3y7p9neTx6tLcVhCh+\n"
                    + "6LT5xMZ5UxjQYvjmBRWLNwKBgQC5Ta9rzXHB5w7Y1w/hviHHKoHTOabdzPb3RQXD\n"
                    + "g7LqZwkdla4K+sZ/pwybDNU9C9TkTnizYG1agpTUYeg6KeDVLbHxcY4nm/Nct349\n"
                    + "t7zTu0uqHkArx7d9Ev88Yxgz1pk2nuJL951klSC+tNg97Zzqn0VSo6KmlmkKZXzC\n"
                    + "XCayIQKBgQC+hPlGE7T6WLKvsmaH3IJI/TAjbuSu25o+aar7ecPoeax6YnSgyF/8\n"
                    + "Xx7f0BFCYEzprftfqDBcfa6D8GKkcsqAMDeJRz8meD+55o3qdL6LKFkjCKvmRxuv\n"
                    + "OmO+42HqCD4mqxMU1rgcWOn+LLW3HSqbE5kYA9XDwEtxCnMiKqP7sA==\n"
                    + "-----END RSA PRIVATE KEY-----\n";
                bq::string pub_key_b = bq::string("ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQCwOxf6ZHiNn4T1jcjuCoBDbQ9nvDn3HEwyRCYjiHh/f6Hz+CmNQqd6ErccjjqQO/B5R2LpC2/BrESSXa08u3oe1e+AhFCcdFmTOvzlamfTjOwFEwiOxt2aBOkFmhe4UTibKxNWK4ODOgSpN/4xZqo+Njpx/NRyGwj6b0oxUrdN+LIXU4NhOBz8aovF9wdbmgvAAUdRToSthO1gS1k5w15/XvtGV2mxRtU3gGtrmpl6KvWq+r3oYSAgBO4N+4DQ7oGsp/k5NkaZXumlUD4LRPLTuh/iEx7V68FMTh6BJklkE6ZtBxwJD94NO4Yut3LPM2bUE2aLCf5unloezAdytKrB pippocao@PIPPOCAO-PC6");
                if (!recovery_mmap_test_done_) {
                    do_binary_appender_reset_to_plaintext_test(result, pub_key);
                    do_binary_segment_encryption_matrix_test(result, pub_key, priv_key);
                    do_binary_segment_key_boundary_test(result, pub_key, priv_key, pub_key_b);
                    do_binary_segment_legacy_fingerprint_test(result, pub_key, priv_key);
                    do_binary_recovery_segment_test(result, pub_key);
                    do_text_recovery_marker_test(result);
                    do_binary_recovery_mmap_test(result, pub_key, pub_key_b);
                    recovery_mmap_test_done_ = true;
                }
                do_appender_test<appender_file_binary_for_test>(result, "appender_file_binary_test_with_enc", true, pub_key, priv_key);
            }

            void do_binary_appender_reset_to_plaintext_test(test_result& result, const bq::string& pub_key)
            {
                clear_appender_file_base_test_folder();
                log_imp log_obj;
                bq::array<bq::string> categories;
                categories.push_back("");
                bq::property_value log_config = bq::property_value::create_from_string(R"(
                    log.recovery=false
                    appenders_config.appender_0.type=console
                )");
                log_obj.init("appender_reset_encryption_test", log_config, categories);

                bq::property_value encrypted_config = bq::property_value::create_from_string(
                    "type=compressed_file\n"
                    "levels=[all]\n"
                    "file_name=appender_test/reset_encryption\n"
                    "base_dir_type=0\n"
                    "enable_rolling_log_file=false\n"
                    "pub_key="
                    + pub_key);
                bq::property_value plaintext_config = bq::property_value::create_from_string(R"(
                    type=compressed_file
                    levels=[all]
                    file_name=appender_test/reset_encryption
                    base_dir_type=0
                    enable_rolling_log_file=false
                )");

                appender_file_binary_for_test appender;
                bool initialized = appender.init("test_appender", encrypted_config, &log_obj);
                bool reused = initialized && appender.reset(plaintext_config);
                result.add_result(initialized && !reused, "encrypted appender must be recreated when pub_key is removed");
            }

            static bool read_binary_segment_chain_for_test(const bq::string& path,
                bq::array<appender_file_binary::appender_file_segment_head>& segment_heads,
                bq::array<uint64_t>* fingerprints = nullptr,
                bq::array<uint64_t>* key_data_hashes = nullptr)
            {
                segment_heads.clear();
                if (fingerprints) {
                    fingerprints->clear();
                }
                if (key_data_hashes) {
                    key_data_hashes->clear();
                }
                auto file = bq::file_manager::instance().open_file(path, bq::file_open_mode_enum::read);
                if (!file) {
                    return false;
                }
                const uint64_t file_size = bq::file_manager::instance().get_file_size(file);
                appender_file_binary::appender_file_header file_head;
                bool success = bq::file_manager::instance().seek(file, bq::file_manager::seek_option::begin, 0)
                    && file_size >= sizeof(file_head)
                    && bq::file_manager::instance().read_file(file, &file_head, sizeof(file_head)) == sizeof(file_head);
                uint64_t segment_pos = sizeof(file_head);
                while (success) {
                    if (segment_pos > file_size || file_size - segment_pos < sizeof(appender_file_binary::appender_file_segment_head)
                        || !bq::file_manager::instance().seek(file, bq::file_manager::seek_option::begin, static_cast<int64_t>(segment_pos))) {
                        success = false;
                        break;
                    }
                    appender_file_binary::appender_file_segment_head segment_head;
                    if (bq::file_manager::instance().read_file(file, &segment_head, sizeof(segment_head)) != sizeof(segment_head)) {
                        success = false;
                        break;
                    }
                    segment_heads.push_back(segment_head);
                    uint64_t segment_end = segment_head.next_seg_pos == UINT64_MAX ? static_cast<uint64_t>(file_size) : segment_head.next_seg_pos;
                    uint64_t min_segment_end = segment_pos + sizeof(segment_head);
                    uint64_t fingerprint = 0;
                    uint64_t key_data_hash = 0;
                    if (segment_head.enc_type == appender_file_binary::appender_encryption_type::rsa_kem_chacha) {
                        min_segment_end += sizeof(appender_file_binary::appender_segment_encryption_head);
                        appender_file_binary::appender_segment_encryption_head enc_head;
                        if (segment_end < min_segment_end
                            || bq::file_manager::instance().read_file(file, &enc_head, sizeof(enc_head)) != sizeof(enc_head)) {
                            success = false;
                            break;
                        }
                        fingerprint = enc_head.rsa_key_fingerprint;
                        // A fresh seed per segment, so these must all differ.
                        key_data_hash = bq::util::get_hash_64(enc_head.kem_ciphertext, sizeof(enc_head.kem_ciphertext));
                    } else if (segment_head.enc_type != appender_file_binary::appender_encryption_type::plaintext) {
                        success = false;
                        break;
                    } else if (segment_end < min_segment_end) {
                        success = false;
                        break;
                    }
                    if (fingerprints) {
                        fingerprints->push_back(fingerprint);
                    }
                    if (key_data_hashes) {
                        key_data_hashes->push_back(key_data_hash);
                    }
                    if (segment_head.next_seg_pos == UINT64_MAX) {
                        break;
                    }
                    if (segment_head.next_seg_pos <= segment_pos
                        || segment_head.next_seg_pos > file_size
                        || file_size - segment_head.next_seg_pos < sizeof(segment_head)
                        || segment_heads.size() > 16) {
                        success = false;
                        break;
                    }
                    segment_pos = segment_head.next_seg_pos;
                }
                bq::file_manager::instance().close_file(file);
                return success && !segment_heads.is_empty();
            }

            void do_binary_segment_encryption_matrix_test(test_result& result, const bq::string& pub_key, const bq::string& private_key)
            {
                clear_appender_file_base_test_folder();
                rsa::public_key parsed_key;
                const bool key_ok = rsa::parse_public_key_ssh(pub_key, parsed_key);
                const uint64_t expected_fingerprint = key_ok ? rsa::get_public_key_fingerprint(parsed_key) : 0;
                result.add_result(key_ok, "parse segment matrix RSA key");
                if (!key_ok) {
                    return;
                }

                log_imp log_obj;
                bq::array<bq::string> categories;
                categories.push_back("");
                const auto log_config = bq::property_value::create_from_string(R"(
                    log.recovery=false
                    appenders_config.appender_0.type=console
                )");
                if (!log_obj.init("binary_segment_encryption_matrix", log_config, categories)) {
                    result.add_result(false, "init segment matrix parent log");
                    return;
                }

                constexpr uint32_t segment_count = 4;
                for (uint32_t mask = 0; mask < (1U << segment_count); ++mask) {
                    char case_id[32];
                    snprintf(case_id, sizeof(case_id), "%" PRIu32, mask);
                    const bq::string file_name = bq::string("appender_test/segment_matrix_") + case_id;
                    const bq::string file_path = TO_ABSOLUTE_PATH(file_name + "_1.bt", 0);
                    bool case_ok = true;

                    {
                        appender_file_binary_for_test writer;
                        const bq::string segment_pub_key = (mask & 1U) ? pub_key : "";
                        case_ok = writer.init("segment_matrix_first", make_binary_recovery_test_config(file_name, segment_pub_key), &log_obj)
                            && writer.write_payload_for_test(make_segment_payload(mask, 0));
                    }
                    for (uint32_t i = 1; i < segment_count && case_ok; ++i) {
                        appender_file_binary_appender_recovery_for_test writer;
                        const bq::string segment_pub_key = (mask & (1U << i)) ? pub_key : "";
                        case_ok = writer.init("segment_matrix_append", make_binary_recovery_test_config(file_name, segment_pub_key), &log_obj)
                            && writer.append_appender_recovery_to_file_for_test(file_path, make_segment_payload(mask, i));
                    }

                    bq::array<appender_file_binary::appender_file_segment_head> segment_heads;
                    bq::array<uint64_t> fingerprints;
                    bq::array<uint64_t> key_data_hashes;
                    case_ok = case_ok
                        && read_binary_segment_chain_for_test(file_path, segment_heads, &fingerprints, &key_data_hashes)
                        && segment_heads.size() == segment_count;
                    for (uint32_t i = 0; i < segment_count && case_ok; ++i) {
                        const bool encrypted = (mask & (1U << i)) != 0;
                        case_ok = segment_heads[i].enc_type == (encrypted ? appender_file_binary::appender_encryption_type::rsa_kem_chacha : appender_file_binary::appender_encryption_type::plaintext)
                            && fingerprints[i] == (encrypted ? expected_fingerprint : 0);
                        if (encrypted) {
                            for (uint32_t j = 0; j < i; ++j) {
                                if ((mask & (1U << j)) && key_data_hashes[i] == key_data_hashes[j]) {
                                    case_ok = false;
                                    break;
                                }
                            }
                        }
                    }

                    auto file = bq::file_manager::instance().open_file(file_path, bq::file_open_mode_enum::read);
                    appender_decoder_for_test decoder;
                    case_ok = case_ok && file
                        && decoder.init(file, mask == 0 ? "" : private_key) == appender_decode_result::success;
                    for (uint32_t i = 0; i < segment_count && case_ok; ++i) {
                        case_ok = decoder.read_payload_for_test(make_segment_payload(mask, i));
                    }
                    case_ok = case_ok && decoder.is_eof_for_test();
                    bq::file_manager::instance().close_file(file);
                    result.add_result(case_ok, "binary segment encryption sequence:%" PRIu32, mask);
                }
            }

            void do_binary_segment_key_boundary_test(test_result& result, const bq::string& pub_key_a, const bq::string& private_key_a, const bq::string& pub_key_b)
            {
                clear_appender_file_base_test_folder();
                log_imp log_obj;
                bq::array<bq::string> categories;
                categories.push_back("");
                const auto log_config = bq::property_value::create_from_string(R"(
                    log.recovery=false
                    appenders_config.appender_0.type=console
                )");
                bool test_ok = log_obj.init("binary_segment_key_boundary", log_config, categories);
                const bq::string file_name = "appender_test/segment_key_boundary";
                const bq::string file_path = TO_ABSOLUTE_PATH(file_name + "_1.bt", 0);

                {
                    appender_file_binary_for_test writer;
                    test_ok = test_ok
                        && writer.init("segment_key_first", make_binary_recovery_test_config(file_name, pub_key_a), &log_obj)
                        && writer.write_payload_for_test(make_segment_payload(100, 0));
                }
                const uint64_t file_size_before_mismatch = bq::file_manager::get_file_size(file_path);
                bool different_key_rejected = false;
                {
                    appender_file_binary_appender_recovery_for_test writer;
                    different_key_rejected = writer.init("segment_key_b", make_binary_recovery_test_config(file_name, pub_key_b), &log_obj)
                        && !writer.append_appender_recovery_to_file_for_test(file_path, make_segment_payload(100, 1));
                }
                test_ok = test_ok && different_key_rejected
                    && bq::file_manager::get_file_size(file_path) == file_size_before_mismatch;

                {
                    appender_file_binary_appender_recovery_for_test writer;
                    test_ok = test_ok
                        && writer.init("segment_key_plain", make_binary_recovery_test_config(file_name, ""), &log_obj)
                        && writer.append_appender_recovery_to_file_for_test(file_path, make_segment_payload(100, 1));
                }
                {
                    appender_file_binary_appender_recovery_for_test writer;
                    test_ok = test_ok
                        && writer.init("segment_key_alias", make_binary_recovery_test_config(file_name, pub_key_a + " alias"), &log_obj)
                        && writer.append_appender_recovery_to_file_for_test(file_path, make_segment_payload(100, 2));
                }

                bq::array<appender_file_binary::appender_file_segment_head> segment_heads;
                bq::array<uint64_t> fingerprints;
                bq::array<uint64_t> key_data_hashes;
                test_ok = test_ok
                    && read_binary_segment_chain_for_test(file_path, segment_heads, &fingerprints, &key_data_hashes)
                    && segment_heads.size() == 3
                    && fingerprints[0] != 0
                    && fingerprints[1] == 0
                    && fingerprints[2] == fingerprints[0]
                    && key_data_hashes[0] != key_data_hashes[2];

                auto file = bq::file_manager::instance().open_file(file_path, bq::file_open_mode_enum::read);
                appender_decoder_for_test decoder;
                test_ok = test_ok && file
                    && decoder.init(file, private_key_a) == appender_decode_result::success
                    && decoder.read_payload_for_test(make_segment_payload(100, 0))
                    && decoder.read_payload_for_test(make_segment_payload(100, 1))
                    && decoder.read_payload_for_test(make_segment_payload(100, 2))
                    && decoder.is_eof_for_test();
                bq::file_manager::instance().close_file(file);
                result.add_result(test_ok, "binary segment single RSA key boundary");

                const bq::string wrong_key_name = "appender_test/segment_wrong_private_key";
                const bq::string wrong_key_path = TO_ABSOLUTE_PATH(wrong_key_name + "_1.bt", 0);
                bool wrong_private_key_rejected = false;
                {
                    appender_file_binary_for_test writer;
                    wrong_private_key_rejected = writer.init("segment_wrong_private", make_binary_recovery_test_config(wrong_key_name, pub_key_b), &log_obj)
                        && writer.write_payload_for_test(make_segment_payload(101, 0));
                }
                file = bq::file_manager::instance().open_file(wrong_key_path, bq::file_open_mode_enum::read);
                appender_decoder_for_test wrong_key_decoder;
                wrong_private_key_rejected = wrong_private_key_rejected && file
                    && wrong_key_decoder.init(file, private_key_a) == appender_decode_result::failed_decode_error;
                bq::file_manager::instance().close_file(file);
                result.add_result(wrong_private_key_rejected, "binary segment wrong private key rejected");

                const bq::string old_version_name = "appender_test/segment_old_version";
                const bq::string old_version_path = TO_ABSOLUTE_PATH(old_version_name + "_1.bt", 0);
                {
                    appender_file_binary_for_test writer;
                    test_ok = writer.init("segment_old_version", make_binary_recovery_test_config(old_version_name, ""), &log_obj)
                        && writer.write_payload_for_test(make_segment_payload(102, 0));
                }
                file = bq::file_manager::instance().open_file(old_version_path, bq::file_open_mode_enum::read_write);
                appender_file_binary::appender_file_header file_head;
                bool old_version_rejected = test_ok && file
                    && bq::file_manager::instance().read_file(file, &file_head, sizeof(file_head), bq::file_manager::seek_option::begin, 0) == sizeof(file_head);
                file_head.version = 0;
                old_version_rejected = old_version_rejected
                    && bq::file_manager::instance().write_file(file, &file_head, sizeof(file_head), bq::file_manager::seek_option::begin, 0) == sizeof(file_head);
                bq::file_manager::instance().close_file(file);
                const uint64_t old_version_size = bq::file_manager::get_file_size(old_version_path);
                {
                    appender_file_binary_appender_recovery_for_test writer;
                    old_version_rejected = old_version_rejected
                        && writer.init("segment_old_version_append", make_binary_recovery_test_config(old_version_name, ""), &log_obj)
                        && !writer.append_appender_recovery_to_file_for_test(old_version_path)
                        && bq::file_manager::get_file_size(old_version_path) == old_version_size;
                }
                result.add_result(old_version_rejected, "binary segment old format recovery rejected");

                const bq::string truncated_name = "appender_test/segment_truncated_metadata";
                const bq::string truncated_path = TO_ABSOLUTE_PATH(truncated_name + "_1.bt", 0);
                {
                    appender_file_binary_for_test writer;
                    test_ok = writer.init("segment_truncated", make_binary_recovery_test_config(truncated_name, pub_key_a), &log_obj)
                        && writer.write_payload_for_test(make_segment_payload(103, 0));
                }
                file = bq::file_manager::instance().open_file(truncated_path, bq::file_open_mode_enum::read_write);
                const size_t truncated_size = sizeof(appender_file_binary::appender_file_header)
                    + sizeof(appender_file_binary::appender_file_segment_head) + sizeof(uint64_t) + 16;
                bool truncated_rejected = test_ok && file
                    && bq::file_manager::instance().truncate_file(file, truncated_size);
                bq::file_manager::instance().close_file(file);
                {
                    appender_file_binary_appender_recovery_for_test writer;
                    truncated_rejected = truncated_rejected
                        && writer.init("segment_truncated_append", make_binary_recovery_test_config(truncated_name, ""), &log_obj)
                        && !writer.append_appender_recovery_to_file_for_test(truncated_path)
                        && bq::file_manager::get_file_size(truncated_path) == truncated_size;
                }
                result.add_result(truncated_rejected, "binary segment truncated encryption metadata rejected");

                clear_appender_file_base_test_folder();
                const bq::string encryption_switch_name = "appender_test/segment_encryption_switch";
                const bq::string plaintext_path = TO_ABSOLUTE_PATH(encryption_switch_name + "_1.bt", 0);
                const bq::string encrypted_path = TO_ABSOLUTE_PATH(encryption_switch_name + "_2.bt", 0);
                bool encryption_switch_ok = false;
                {
                    appender_file_binary_for_test writer;
                    encryption_switch_ok = writer.init("segment_switch_plain", make_binary_recovery_test_config(encryption_switch_name, ""), &log_obj)
                        && writer.write_payload_for_test(make_segment_payload(104, 0));
                }
                {
                    appender_file_binary_for_test writer;
                    encryption_switch_ok = encryption_switch_ok
                        && writer.init("segment_switch_encrypted", make_binary_recovery_test_config(encryption_switch_name, pub_key_a), &log_obj)
                        && writer.write_payload_for_test(make_segment_payload(104, 1));
                }
                bq::array<appender_file_binary::appender_file_segment_head> plaintext_segments;
                bq::array<appender_file_binary::appender_file_segment_head> encrypted_segments;
                encryption_switch_ok = encryption_switch_ok
                    && read_binary_segment_chain_for_test(plaintext_path, plaintext_segments)
                    && plaintext_segments.size() == 1
                    && plaintext_segments[0].enc_type == appender_file_binary::appender_encryption_type::plaintext
                    && read_binary_segment_chain_for_test(encrypted_path, encrypted_segments)
                    && encrypted_segments.size() == 1
                    && encrypted_segments[0].enc_type == appender_file_binary::appender_encryption_type::rsa_kem_chacha;
                result.add_result(encryption_switch_ok, "normal appender encryption switch starts a new file");

                const bq::string fresh_keys[] = { "", pub_key_a };
                for (uint32_t i = 0; i < 2; ++i) {
                    clear_appender_file_base_test_folder();
                    const bq::string fresh_name = "appender_test/segment_fresh_file";
                    const bq::array<uint8_t> entry = make_recovery_log_entry(105);
                    bq::log_entry_handle handle(entry.begin(), static_cast<uint32_t>(entry.size()));
                    bool fresh_ok = false;
                    {
                        appender_file_binary_for_test writer;
                        fresh_ok = writer.init("segment_fresh", make_binary_recovery_test_config(fresh_name, fresh_keys[i]), &log_obj)
                            && writer.new_begin_for_test(handle)
                            && writer.write_payload_for_test(make_segment_payload(105, i))
                            && writer.new_begin_for_test(handle);
                    }
                    bq::array<appender_file_binary::appender_file_segment_head> fresh_segments;
                    fresh_ok = fresh_ok
                        && read_binary_segment_chain_for_test(TO_ABSOLUTE_PATH(fresh_name + "_1.bt", 0), fresh_segments)
                        && fresh_segments.size() == 2;
                    result.add_result(fresh_ok, "fresh file reuses its metadata segment, encrypted:%d, segment_count:%zu",
                        static_cast<int32_t>(i), fresh_segments.size());
                }
            }

            // Rewrites segment 0 with `fingerprint` and re-encrypts its payload under the derived key.
            static bool rewrite_first_segment_fingerprint_for_test(const bq::string& path, const bq::string& private_key_pem, uint64_t fingerprint)
            {
                rsa::private_key key;
                if (!rsa::parse_private_key_pem(private_key_pem, key)) {
                    return false;
                }
                const size_t file_size = static_cast<size_t>(bq::file_manager::get_file_size(path));
                const size_t segment_pos = sizeof(appender_file_binary::appender_file_header);
                appender_file_binary::appender_file_segment_head segment_head;
                appender_file_binary::appender_segment_encryption_head enc_head;
                if (file_size < segment_pos + appender_file_binary::encrypted_payload_base_offset) {
                    return false;
                }
                auto file = bq::file_manager::instance().open_file(path, bq::file_open_mode_enum::read_write);
                if (!file) {
                    return false;
                }
                bq::array<uint8_t> data;
                data.fill_uninitialized(file_size);
                bool ok = bq::file_manager::instance().read_file(file, data.begin(), file_size, bq::file_manager::seek_option::begin, 0) == file_size;
                memcpy(&segment_head, data.begin() + segment_pos, sizeof(segment_head));
                memcpy(&enc_head, data.begin() + segment_pos + sizeof(segment_head), sizeof(enc_head));
                const size_t payload_begin = segment_pos + appender_file_binary::encrypted_payload_base_offset;
                const size_t payload_end = segment_head.next_seg_pos == UINT64_MAX ? file_size : static_cast<size_t>(segment_head.next_seg_pos);
                ok = ok && segment_head.enc_type == appender_file_binary::appender_encryption_type::rsa_kem_chacha
                    && payload_begin <= payload_end && payload_end <= file_size;
                bq::array<uint8_t> kem_ciphertext;
                kem_ciphertext.insert_batch(kem_ciphertext.end(), enc_head.kem_ciphertext, appender_file_binary::kem_ciphertext_size);
                bq::array<uint8_t> shared_secret;
                appender_file_binary::segment_key old_key {};
                appender_file_binary::segment_key new_key {};
                ok = ok && rsa::kem_decapsulate(key, kem_ciphertext, shared_secret)
                    && appender_file_binary::derive_segment_key(enc_head, shared_secret.begin(), shared_secret.size(), old_key);
                enc_head.rsa_key_fingerprint = fingerprint;
                ok = ok && appender_file_binary::derive_segment_key(enc_head, shared_secret.begin(), shared_secret.size(), new_key);
                if (ok) {
                    uint8_t* payload = data.begin() + payload_begin;
                    appender_file_binary::transform_segment_payload(payload, payload_end - payload_begin, 0, old_key, enc_head.chacha_rounds);
                    appender_file_binary::transform_segment_payload(payload, payload_end - payload_begin, 0, new_key, enc_head.chacha_rounds);
                    memcpy(data.begin() + segment_pos + sizeof(segment_head), &enc_head, sizeof(enc_head));
                    ok = bq::file_manager::instance().write_file(file, data.begin(), file_size, bq::file_manager::seek_option::begin, 0) == file_size;
                }
                bq::file_manager::instance().close_file(file);
                return ok;
            }

            // Verifies the fixed CRC32C key fingerprint and backward compatibility with 2.8.0/2.8.1 legacy fingerprints.
            void do_binary_segment_legacy_fingerprint_test(test_result& result, const bq::string& pub_key, const bq::string& private_key)
            {
                constexpr uint64_t fingerprint = 0xf5e6cddd4762302cULL;
                constexpr uint64_t legacy_fingerprints[] = { 0x08c7b6c58ab5bf09ULL, 0xfb596fc229299747ULL };
                rsa::public_key parsed_key;
                result.add_result(rsa::parse_public_key_ssh(pub_key, parsed_key)
                        && rsa::get_public_key_fingerprint(parsed_key) == fingerprint,
                    "RSA key fingerprint fixed value");

                clear_appender_file_base_test_folder();
                log_imp log_obj;
                bq::array<bq::string> categories;
                categories.push_back("");
                const auto log_config = bq::property_value::create_from_string(R"(
                    log.recovery=false
                    appenders_config.appender_0.type=console
                )");
                if (!log_obj.init("binary_segment_legacy_fingerprint", log_config, categories)) {
                    result.add_result(false, "init legacy fingerprint parent log");
                    return;
                }
                for (uint32_t i = 0; i < 3; ++i) {
                    // case 2 carries a fingerprint of no variant, as a file of another key would
                    const bool is_same_key = i < 2;
                    const uint64_t written_fingerprint = is_same_key ? legacy_fingerprints[i] : (legacy_fingerprints[0] ^ 1ULL);
                    char case_id[32];
                    snprintf(case_id, sizeof(case_id), "%" PRIu32, i);
                    const bq::string file_name = bq::string("appender_test/segment_legacy_fingerprint_") + case_id;
                    const bq::string file_path = TO_ABSOLUTE_PATH(file_name + "_1.bt", 0);
                    bool written = false;
                    {
                        appender_file_binary_for_test writer;
                        written = writer.init("segment_legacy_first", make_binary_recovery_test_config(file_name, pub_key), &log_obj)
                            && writer.write_payload_for_test(make_segment_payload(110 + i, 0));
                    }
                    written = written && rewrite_first_segment_fingerprint_for_test(file_path, private_key, written_fingerprint);
                    result.add_result(written, "binary segment legacy fingerprint, write, case:%" PRIu32, i);

                    // An upgraded build appends the crash recovery of the previous run to the old file.
                    bool appended = false;
                    {
                        appender_file_binary_appender_recovery_for_test writer;
                        appended = writer.init("segment_legacy_append", make_binary_recovery_test_config(file_name, pub_key), &log_obj)
                            && writer.append_appender_recovery_to_file_for_test(file_path, make_segment_payload(110 + i, 1));
                    }
                    bq::array<appender_file_binary::appender_file_segment_head> segment_heads;
                    bq::array<uint64_t> fingerprints;
                    bool chain_ok = appended == is_same_key
                        && read_binary_segment_chain_for_test(file_path, segment_heads, &fingerprints)
                        && segment_heads.size() == (is_same_key ? 2U : 1U);
                    for (size_t k = 0; k < fingerprints.size() && chain_ok; ++k) {
                        chain_ok = fingerprints[k] == written_fingerprint;
                    }
                    result.add_result(chain_ok, "binary segment legacy fingerprint, append, case:%" PRIu32, i);

                    auto file = bq::file_manager::instance().open_file(file_path, bq::file_open_mode_enum::read);
                    appender_decoder_for_test decoder;
                    bool decoded = false;
                    if (is_same_key) {
                        decoded = file
                            && decoder.init(file, private_key) == appender_decode_result::success
                            && decoder.read_payload_for_test(make_segment_payload(110 + i, 0))
                            && decoder.read_payload_for_test(make_segment_payload(110 + i, 1))
                            && decoder.is_eof_for_test();
                    } else {
                        decoded = file
                            && decoder.init(file, private_key) == appender_decode_result::failed_decode_error;
                    }
                    bq::file_manager::instance().close_file(file);
                    result.add_result(decoded, "binary segment legacy fingerprint, decode, case:%" PRIu32, i);
                }
            }

            static bq::property_value make_binary_recovery_test_config(const bq::string& file_name, const bq::string& pub_key)
            {
                bq::string config = "type=compressed_file\n"
                                    "levels=[all]\n"
                                    "file_name="
                    + file_name + "\n"
                                  "base_dir_type=0\n"
                                  "enable_rolling_log_file=false\n";
                if (!pub_key.is_empty()) {
                    config += "pub_key=" + pub_key + "\n";
                }
                return bq::property_value::create_from_string(config);
            }

            void do_binary_recovery_mmap_case(test_result& result, uint32_t case_index, recovery_encryption_mode source_mode, recovery_encryption_mode target_mode, const bq::string& pub_key_a, const bq::string& pub_key_b)
            {
                char case_id[32];
                snprintf(case_id, sizeof(case_id), "%" PRIu32, case_index);
                const bq::string log_name = bq::string("binary_recovery_mmap_") + case_id;
                const bq::string file_name = "appender_test/" + log_name;
                const bq::string source_file_path = TO_ABSOLUTE_PATH(file_name + "_1.logcompr", 0);
                const bq::string target_file_path = TO_ABSOLUTE_PATH(file_name + "_2.logcompr", 0);
                const bq::string source_pub_key = get_recovery_pub_key(source_mode, pub_key_a, pub_key_b);
                const bq::string target_pub_key = get_recovery_pub_key(target_mode, pub_key_a, pub_key_b);
                bq::array<bq::string> categories;
                categories.push_back("");
                const bq::array<uint8_t> source_entry = make_recovery_log_entry(static_cast<uint64_t>(case_index) * 3 + 1);
                const bq::array<uint8_t> buffer_entry = make_recovery_log_entry(static_cast<uint64_t>(case_index) * 3 + 2);

                bool source_appender_ok = false;
                bool source_appender_mmap_ok = false;
                bool source_buffer_ok = false;
                {
                    log_imp parent_log;
                    source_appender_ok = parent_log.init(log_name, make_recovery_parent_log_config(), categories);
                    appender_file_compressed_mmap_for_test source_appender;
                    source_appender_ok = source_appender_ok
                        && source_appender.init("appender", make_binary_recovery_test_config(file_name, source_pub_key), &parent_log)
                        && source_appender.log(log_entry_handle(source_entry.begin(), static_cast<uint32_t>(source_entry.size())));
                    source_appender_mmap_ok = source_appender_ok
                        && parent_log.get_buffer().get_config().need_recovery
                        && source_appender.get_output_path_for_test() == source_file_path
                        && bq::file_manager::is_file(source_appender.get_mmap_path_for_test());
                    std::atomic<bool> source_buffer_result(false);
                    std::thread source_buffer_thread([&parent_log, &buffer_entry, &source_buffer_result]() {
                        source_buffer_result.store(write_recovery_log_entry(parent_log.get_buffer(), buffer_entry), std::memory_order_relaxed);
                    });
                    source_buffer_thread.join();
                    source_buffer_ok = source_appender_ok && source_buffer_result.load(std::memory_order_relaxed);
                }

                bool target_log_ok = false;
                {
                    // the target log_imp init is the relaunch; it must see a new run
                    // or its buffer stale-discards the source's data
                    if (auto* inst = bq::instance_storage::get()) {
                        inst->test_begin_new_run();
                    }
                    log_imp target_log;
                    target_log_ok = target_log.init(log_name, make_recovery_log_config(file_name, target_pub_key), categories);
                    if (target_log_ok) {
                        target_log.process(true);
                    }
                }

                bq::array<appender_file_binary::appender_file_segment_head> source_segments;
                bq::array<appender_file_binary::appender_file_segment_head> target_segments;
                const auto source_enc_type = get_encryption_type(source_mode);
                const auto target_enc_type = get_encryption_type(target_mode);
                const bool append_to_source = source_mode == recovery_encryption_mode::plaintext && target_mode == recovery_encryption_mode::plaintext;
                const bool appender_recovery_compatible = source_mode == recovery_encryption_mode::plaintext
                    || target_mode == recovery_encryption_mode::plaintext
                    || source_mode == target_mode;
                bool segment_chain_ok = false;
                if (append_to_source) {
                    segment_chain_ok = read_binary_segment_chain_for_test(source_file_path, source_segments)
                        && source_segments.size() == 3
                        && source_segments[0].enc_type == source_enc_type
                        && source_segments[1].enc_type == target_enc_type
                        && source_segments[1].seg_type == appender_file_binary::appender_segment_type::recovery_by_appender
                        && source_segments[2].enc_type == target_enc_type
                        && source_segments[2].seg_type == appender_file_binary::appender_segment_type::recovery_by_log_buffer
                        && !bq::file_manager::is_file(target_file_path);
                } else {
                    segment_chain_ok = read_binary_segment_chain_for_test(source_file_path, source_segments)
                        && source_segments.size() == (appender_recovery_compatible ? 2 : 1)
                        && source_segments[0].enc_type == source_enc_type
                        && read_binary_segment_chain_for_test(target_file_path, target_segments)
                        && target_segments.size() == 2
                        && target_segments[0].enc_type == target_enc_type
                        && target_segments[1].enc_type == target_enc_type
                        && target_segments[1].seg_type == appender_file_binary::appender_segment_type::recovery_by_log_buffer;
                    if (segment_chain_ok && appender_recovery_compatible) {
                        segment_chain_ok = source_segments[1].enc_type == target_enc_type
                            && source_segments[1].seg_type == appender_file_binary::appender_segment_type::recovery_by_appender;
                    }
                }
                result.add_result(source_appender_ok && source_appender_mmap_ok && source_buffer_ok && target_log_ok && segment_chain_ok,
                    "mmap recovery case:%" PRIu32 " source:%s target:%s", case_index, get_encryption_mode_name(source_mode), get_encryption_mode_name(target_mode));

                const bq::string mmap_dir = TO_ABSOLUTE_PATH("bqlog_mmap/mmap_" + log_name, 0);
                if (bq::file_manager::is_dir(mmap_dir)) {
                    bq::file_manager::remove_file_or_dir(mmap_dir);
                }
            }

            void do_binary_recovery_mmap_test(test_result& result, const bq::string& pub_key_a, const bq::string& pub_key_b)
            {
                if (!recovery_available()) {
                    skip_recovery_tests("appender recovery");
                    return;
                }
                clear_appender_file_base_test_folder();
                uint32_t case_index = 0;
                for (uint8_t source = 0; source < 3; ++source) {
                    for (uint8_t target = 0; target < 3; ++target) {
                        do_binary_recovery_mmap_case(result, case_index++, static_cast<recovery_encryption_mode>(source), static_cast<recovery_encryption_mode>(target), pub_key_a, pub_key_b);
                    }
                }

                std::minstd_rand random(0x5b0c2a71);
                recovery_encryption_mode source_mode = static_cast<recovery_encryption_mode>(random() % 3);
                for (uint32_t i = 0; i < 16; ++i) {
                    const recovery_encryption_mode target_mode = static_cast<recovery_encryption_mode>(random() % 3);
                    do_binary_recovery_mmap_case(result, case_index++, source_mode, target_mode, pub_key_a, pub_key_b);
                    source_mode = target_mode;
                }
                clear_appender_file_base_test_folder();
            }

            void do_text_recovery_marker_test(test_result& result)
            {
                clear_appender_file_base_test_folder();
                log_imp log_obj;
                bq::array<bq::string> categories;
                categories.push_back("");
                const auto log_config = bq::property_value::create_from_string(R"(
                    log.recovery=false
                    appenders_config.appender_0.type=console
                )");
                if (!log_obj.init("text_recovery_marker_test", log_config, categories)) {
                    result.add_result(false, "init text recovery marker parent log");
                    return;
                }
                const auto appender_config = bq::property_value::create_from_string("type=text_file\n"
                                                                                    "levels=[all]\n"
                                                                                    "file_name=appender_test/text_recovery_marker\n"
                                                                                    "base_dir_type=0\n"
                                                                                    "enable_rolling_log_file=false\n");
                const bq::string file_path = TO_ABSOLUTE_PATH("appender_test/text_recovery_marker_1.log", 0);
                bool written = false;
                {
                    appender_file_text_recovery_for_test writer;
                    written = writer.init("text_recovery_marker", appender_config, &log_obj)
                        && writer.write_recovery_block_for_test(file_path, "recovered line\n");
                }
                result.add_result(written, "write text recovery block");
                const bq::string expected = bq::string(log_global_vars::get().log_recover_start_str_) + "\n"
                    + "recovered line\n"
                    + log_global_vars::get().log_recover_end_str_ + "\n";
                const bq::string content = bq::file_manager::read_all_text(file_path);
                result.add_result(content == expected, "text appender recovery block ends with the RECOVER END marker, got:\n%s", content.c_str());
            }

            void do_binary_recovery_segment_test(test_result& result, const bq::string& pub_key)
            {
                if (!recovery_available()) {
                    skip_recovery_tests("appender recovery");
                    return;
                }
                clear_appender_file_base_test_folder();
                log_imp log_obj;
                bq::array<bq::string> categories;
                categories.push_back("");
                bq::property_value log_config = bq::property_value::create_from_string(R"(
                    log.recovery=true
                    appenders_config.appender_0.type=console
                )");
                log_obj.init("binary_recovery_segment_test", log_config, categories);

                const bq::string plain_file_name = "appender_test/recovery_plain";
                const auto plain_config = make_binary_recovery_test_config(plain_file_name, "");
                const bq::string plain_file_path = TO_ABSOLUTE_PATH(plain_file_name + "_1.bt", 0);
                {
                    appender_file_binary_recovery_for_test original;
                    result.add_result(original.init("plain_recovery", plain_config, &log_obj), "create plaintext recovery source file");
                }
                bool plain_recovery_ok = false;
                bq::string plain_recovery_output_path;
                {
                    appender_file_binary_recovery_for_test recovery_writer;
                    plain_recovery_ok = recovery_writer.init("plain_recovery", plain_config, &log_obj)
                        && recovery_writer.begin_log_buffer_recovery_for_test();
                    plain_recovery_output_path = recovery_writer.get_output_path_for_test();
                }
                bq::array<appender_file_binary::appender_file_segment_head> segment_heads;
                const bool plain_chain_ok = read_binary_segment_chain_for_test(plain_file_path, segment_heads)
                    && segment_heads.size() == 2
                    && segment_heads[0].enc_type == appender_file_binary::appender_encryption_type::plaintext
                    && segment_heads[1].enc_type == appender_file_binary::appender_encryption_type::plaintext
                    && segment_heads[1].seg_type == appender_file_binary::appender_segment_type::recovery_by_log_buffer;
                result.add_result(plain_recovery_ok, "plaintext log-buffer recovery emits a recovery segment");
                result.add_result(plain_recovery_output_path == plain_file_path, "plaintext log-buffer recovery reuses the original indexed file, got:%s", plain_recovery_output_path.c_str());
                result.add_result(plain_chain_ok, "plaintext log-buffer recovery appends to original segment chain, segment_count:%zu", segment_heads.size());

                clear_appender_file_base_test_folder();
                const bq::string encrypted_file_name = "appender_test/recovery_encrypted";
                const auto encrypted_config = make_binary_recovery_test_config(encrypted_file_name, pub_key);
                const auto encrypted_plain_config = make_binary_recovery_test_config(encrypted_file_name, "");
                const bq::string encrypted_file_path_1 = TO_ABSOLUTE_PATH(encrypted_file_name + "_1.bt", 0);
                const bq::string encrypted_file_path_2 = TO_ABSOLUTE_PATH(encrypted_file_name + "_2.bt", 0);
                {
                    appender_file_binary_recovery_for_test original;
                    result.add_result(original.init("encrypted_recovery", encrypted_config, &log_obj), "create encrypted recovery source file");
                }
                bool new_file_recovery_ok = false;
                bq::string new_file_recovery_output_path;
                {
                    appender_file_binary_recovery_for_test recovery_writer;
                    new_file_recovery_ok = recovery_writer.init("encrypted_recovery", encrypted_plain_config, &log_obj)
                        && recovery_writer.begin_log_buffer_recovery_for_test();
                    new_file_recovery_output_path = recovery_writer.get_output_path_for_test();
                }
                segment_heads.clear();
                const bool new_file_chain_ok = bq::file_manager::is_file(encrypted_file_path_1)
                    && read_binary_segment_chain_for_test(encrypted_file_path_2, segment_heads)
                    && segment_heads.size() == 2
                    && segment_heads[0].enc_type == appender_file_binary::appender_encryption_type::plaintext
                    && segment_heads[1].seg_type == appender_file_binary::appender_segment_type::recovery_by_log_buffer;
                result.add_result(new_file_recovery_ok, "encrypted original recovery emits into a new file");
                result.add_result(new_file_recovery_output_path == encrypted_file_path_2, "encrypted original recovery selects the next indexed file, got:%s", new_file_recovery_output_path.c_str());
                result.add_result(new_file_chain_ok, "encrypted original starts a new plaintext recovery file, segment_count:%zu", segment_heads.size());

                clear_appender_file_base_test_folder();
                const bq::string plain_to_encrypted_file_name = "appender_test/recovery_plain_to_encrypted";
                const auto plain_to_encrypted_plain_config = make_binary_recovery_test_config(plain_to_encrypted_file_name, "");
                const auto plain_to_encrypted_encrypted_config = make_binary_recovery_test_config(plain_to_encrypted_file_name, pub_key);
                const bq::string plain_to_encrypted_file_path_1 = TO_ABSOLUTE_PATH(plain_to_encrypted_file_name + "_1.bt", 0);
                const bq::string plain_to_encrypted_file_path_2 = TO_ABSOLUTE_PATH(plain_to_encrypted_file_name + "_2.bt", 0);
                {
                    appender_file_binary_recovery_for_test original;
                    result.add_result(original.init("plain_to_encrypted_original", plain_to_encrypted_plain_config, &log_obj), "create plaintext source for encrypted recovery");
                }
                bool encrypted_writer_recovery_ok = false;
                bq::string encrypted_writer_recovery_output_path;
                {
                    appender_file_binary_recovery_for_test recovery_writer;
                    encrypted_writer_recovery_ok = recovery_writer.init("plain_to_encrypted_writer", plain_to_encrypted_encrypted_config, &log_obj)
                        && recovery_writer.begin_log_buffer_recovery_for_test();
                    encrypted_writer_recovery_output_path = recovery_writer.get_output_path_for_test();
                }
                segment_heads.clear();
                const bool encrypted_writer_chain_ok = bq::file_manager::is_file(plain_to_encrypted_file_path_1)
                    && read_binary_segment_chain_for_test(plain_to_encrypted_file_path_2, segment_heads)
                    && segment_heads.size() == 2
                    && segment_heads[0].enc_type == appender_file_binary::appender_encryption_type::rsa_kem_chacha
                    && segment_heads[1].enc_type == appender_file_binary::appender_encryption_type::rsa_kem_chacha
                    && segment_heads[1].seg_type == appender_file_binary::appender_segment_type::recovery_by_log_buffer;
                result.add_result(encrypted_writer_recovery_ok, "encrypted log-buffer recovery emits into a new file after a plaintext original");
                result.add_result(encrypted_writer_recovery_output_path == plain_to_encrypted_file_path_2, "encrypted recovery selects the next indexed file after a plaintext original, got:%s", encrypted_writer_recovery_output_path.c_str());
                result.add_result(encrypted_writer_chain_ok, "plaintext original is not reused by encrypted recovery, segment_count:%zu", segment_heads.size());

                clear_appender_file_base_test_folder();
                const bq::string appender_file_name = "appender_test/recovery_appender";
                const auto appender_plain_config = make_binary_recovery_test_config(appender_file_name, "");
                const bq::string appender_file_path = TO_ABSOLUTE_PATH(appender_file_name + "_1.bt", 0);
                {
                    appender_file_binary_recovery_for_test original;
                    result.add_result(original.init("appender_recovery_plain", appender_plain_config, &log_obj), "create appender recovery source file");
                }
                bool appender_recovery_ok = false;
                {
                    appender_file_binary_appender_recovery_for_test recovery_writer;
                    const auto writer_config = make_binary_recovery_test_config("appender_test/recovery_writer", pub_key);
                    appender_recovery_ok = recovery_writer.init("appender_recovery_writer", writer_config, &log_obj)
                        && recovery_writer.append_appender_recovery_to_file_for_test(appender_file_path);
                }
                segment_heads.clear();
                const bool appender_chain_ok = read_binary_segment_chain_for_test(appender_file_path, segment_heads)
                    && segment_heads.size() == 2
                    && segment_heads[0].next_seg_pos != UINT64_MAX
                    && segment_heads[1].enc_type == appender_file_binary::appender_encryption_type::rsa_kem_chacha
                    && segment_heads[1].seg_type == appender_file_binary::appender_segment_type::recovery_by_appender;
                result.add_result(appender_recovery_ok, "appender recovery appends across an encryption boundary");
                result.add_result(appender_chain_ok, "appender recovery links plaintext and encrypted segments without an orphan tail, segment_count:%zu", segment_heads.size());

                clear_appender_file_base_test_folder();
                const bq::string invalid_file_name = "appender_test/recovery_invalid";
                const auto invalid_plain_config = make_binary_recovery_test_config(invalid_file_name, "");
                const bq::string invalid_file_path = TO_ABSOLUTE_PATH(invalid_file_name + "_1.bt", 0);
                {
                    appender_file_binary_recovery_for_test original;
                    result.add_result(original.init("invalid_recovery_plain", invalid_plain_config, &log_obj), "create invalid-topology recovery source file");
                }
                auto invalid_file = bq::file_manager::instance().open_file(invalid_file_path, bq::file_open_mode_enum::read_write);
                const uint64_t invalid_next_pos = static_cast<uint64_t>(bq::file_manager::instance().get_file_size(invalid_file)) + 1;
                const bool corrupt_link_ok = invalid_file
                    && bq::file_manager::instance().write_file(invalid_file, &invalid_next_pos, sizeof(invalid_next_pos), bq::file_manager::seek_option::begin, sizeof(appender_file_binary::appender_file_header)) == sizeof(invalid_next_pos);
                bq::file_manager::instance().close_file(invalid_file);
                const uint64_t invalid_file_size_before = bq::file_manager::get_file_size(invalid_file_path);
                bool invalid_recovery_ok = false;
                {
                    appender_file_binary_appender_recovery_for_test recovery_writer;
                    const auto writer_config = make_binary_recovery_test_config("appender_test/invalid_recovery_writer", pub_key);
                    invalid_recovery_ok = recovery_writer.init("invalid_recovery_writer", writer_config, &log_obj)
                        && recovery_writer.append_appender_recovery_to_file_for_test(invalid_file_path);
                }
                const bool invalid_file_unchanged = bq::file_manager::get_file_size(invalid_file_path) == invalid_file_size_before;
                result.add_result(corrupt_link_ok && !invalid_recovery_ok && invalid_file_unchanged, "invalid appender recovery topology is discarded without appending an orphan segment");

                const auto unavailable_config = make_binary_recovery_test_config("appender_test/recovery_unavailable", "");
                bq::platform::test_inject::set_path_filter("recovery_unavailable");
                bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::enospc_on_open);
                appender_file_binary_recovery_for_test unavailable_writer;
                const bool unavailable_init_ok = unavailable_writer.init("unavailable_recovery", unavailable_config, &log_obj);
                const bool unavailable_recovery_ok = unavailable_writer.begin_log_buffer_recovery_for_test();
                bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::none);
                bq::platform::test_inject::set_path_filter(nullptr);
                result.add_result(unavailable_init_ok && !unavailable_recovery_ok, "log-buffer recovery is discarded when a new indexed file cannot be opened");
            }

            // Hand-built compressed log files: the decoder must reject malformed input instead of
            // allocating from untrusted lengths or formatting garbage.
            // Values of the private appender_file_compressed::item_type and template_sub_type enums.
            enum : uint8_t {
                malformed_item_log_template = 0,
                malformed_item_log_entry = 128,
                malformed_template_format_utf8 = 0,
                malformed_template_thread_info = 1
            };

            static void malformed_put_u32(std::vector<uint8_t>& out, uint32_t value)
            {
                for (uint32_t i = 0; i < 4; ++i) {
                    out.push_back(static_cast<uint8_t>(value >> (8 * i)));
                }
            }

            static void malformed_put_u64_at(std::vector<uint8_t>& out, size_t offset, uint64_t value)
            {
                for (uint32_t i = 0; i < 8; ++i) {
                    out[offset + static_cast<size_t>(i)] = static_cast<uint8_t>(value >> (8 * i));
                }
            }

            static std::vector<uint8_t> malformed_file_head(uint32_t category_name_len, const char* category_name)
            {
                std::vector<uint8_t> out;
                malformed_put_u32(out, appender_file_compressed::format_version);
                out.push_back(static_cast<uint8_t>(appender_file_binary::appender_format_type::compressed));
                out.insert(out.end(), 3, static_cast<uint8_t>(0));
                out.insert(out.end(), 8, static_cast<uint8_t>(0xFF)); // next_seg_pos = UINT64_MAX: last segment
                out.push_back(static_cast<uint8_t>(appender_file_binary::appender_segment_type::normal));
                out.push_back(static_cast<uint8_t>(appender_file_binary::appender_encryption_type::plaintext));
                out.insert(out.end(), 2, static_cast<uint8_t>(0));
                const uint8_t magic_and_local_time[] = { 2, 2, 7, 0 };
                out.insert(out.end(), magic_and_local_time, magic_and_local_time + sizeof(magic_and_local_time));
                malformed_put_u32(out, 0); // gmt_offset_hours
                malformed_put_u32(out, 0); // gmt_offset_minutes
                malformed_put_u32(out, 0); // time_zone_diff_to_gmt_ms
                char time_zone_str[32] = "UTC0";
                out.insert(out.end(), time_zone_str, time_zone_str + sizeof(time_zone_str));
                malformed_put_u32(out, 1); // category_count
                malformed_put_u32(out, category_name_len);
                out.insert(out.end(), category_name, category_name + strlen(category_name));
                return out;
            }

            static void malformed_add_item(std::vector<uint8_t>& out, uint8_t item_type, const std::vector<uint8_t>& payload)
            {
                out.push_back(item_type);
                out.push_back(static_cast<uint8_t>(0x80 | payload.size())); // 1 byte VLQ, payload < 128 bytes
                out.insert(out.end(), payload.begin(), payload.end());
            }

            // template "x={}", one thread info template carrying the given name, then one log entry with
            // the given argument bytes
            static void malformed_add_entry_items(std::vector<uint8_t>& out, const char* thread_name, const std::vector<uint8_t>& arg_bytes)
            {
                malformed_add_item(out, malformed_item_log_template, { malformed_template_format_utf8, static_cast<uint8_t>(log_level::info), 0x80, 'x', '=', '{', '}' });
                std::vector<uint8_t> thread_info_template = { malformed_template_thread_info, 0x80, 0x80 }; // thread info index, thread id
                thread_info_template.insert(thread_info_template.end(), thread_name, thread_name + strlen(thread_name));
                malformed_add_item(out, malformed_item_log_template, thread_info_template);
                std::vector<uint8_t> entry = { 0x80, 0x80, 0x80 }; // epoch offset, template index, thread info index
                entry.insert(entry.end(), arg_bytes.begin(), arg_bytes.end());
                malformed_add_item(out, malformed_item_log_entry, entry);
            }

            // A payload metadata block belongs to the first segment only, so a later segment is a
            // header followed directly by items.
            static std::vector<uint8_t> malformed_segment_head(uint64_t next_seg_pos)
            {
                std::vector<uint8_t> out;
                for (uint32_t i = 0; i < 8; ++i) {
                    out.push_back(static_cast<uint8_t>(next_seg_pos >> (8 * i)));
                }
                out.push_back(static_cast<uint8_t>(appender_file_binary::appender_segment_type::normal));
                out.push_back(static_cast<uint8_t>(appender_file_binary::appender_encryption_type::plaintext));
                out.insert(out.end(), 2, static_cast<uint8_t>(0));
                return out;
            }

            static std::vector<uint8_t> malformed_file_with_thread_name(const char* thread_name, const std::vector<uint8_t>& arg_bytes)
            {
                std::vector<uint8_t> out = malformed_file_head(0, "");
                malformed_add_entry_items(out, thread_name, arg_bytes);
                return out;
            }

            static std::vector<uint8_t> malformed_file_with_entry(const std::vector<uint8_t>& arg_bytes)
            {
                return malformed_file_with_thread_name("t", arg_bytes);
            }

            // A valid first segment linked to a corrupt head: the reader used to end the file there, so
            // everything after the corruption was dropped with no sign of an incomplete decode.
            static std::vector<uint8_t> malformed_file_with_broken_segment_chain()
            {
                std::vector<uint8_t> out = malformed_file_with_entry({ static_cast<uint8_t>(log_arg_type_enum::int32_type), 0x8A });
                const uint64_t corrupt_head_pos = out.size();
                for (uint32_t i = 0; i < 8; ++i) {
                    out[8 + i] = static_cast<uint8_t>(corrupt_head_pos >> (8 * i)); // next_seg_pos of the first segment
                }
                out.insert(out.end(), sizeof(appender_file_binary::appender_file_segment_head), static_cast<uint8_t>(0));
                return out;
            }

            static appender_decode_result malformed_decode(const char* name, const std::vector<uint8_t>& bytes, bq::string& out_text)
            {
                bq::string path = TO_ABSOLUTE_PATH(bq::string("bq_decoder_malformed_") + name + ".logcompr", 0);
                {
                    auto handle = bq::file_manager::instance().open_file(path, file_open_mode_enum::auto_create | file_open_mode_enum::read_write);
                    bq::file_manager::instance().truncate_file(handle, 0);
                    bq::file_manager::instance().write_file(handle, bytes.data(), bytes.size());
                    bq::file_manager::instance().flush_file(handle);
                }
                appender_decode_result result;
                {
                    bq::tools::log_decoder decoder(path);
                    result = decoder.decode();
                    out_text = decoder.get_last_decoded_log_entry();
                }
                bq::file_manager::remove_file_or_dir(path);
                return result;
            }

            // The end of the file reaches the caller as eof, so draining tells a broken segment chain from
            // a decode that simply ran to the end.
            static appender_decode_result malformed_decode_all(const char* name, const std::vector<uint8_t>& bytes)
            {
                bq::string path = TO_ABSOLUTE_PATH(bq::string("bq_decoder_drain_") + name + ".logcompr", 0);
                {
                    auto handle = bq::file_manager::instance().open_file(path, file_open_mode_enum::auto_create | file_open_mode_enum::read_write);
                    bq::file_manager::instance().truncate_file(handle, 0);
                    bq::file_manager::instance().write_file(handle, bytes.data(), bytes.size());
                    bq::file_manager::instance().flush_file(handle);
                }
                appender_decode_result result = appender_decode_result::success;
                {
                    bq::tools::log_decoder decoder(path);
                    while (result == appender_decode_result::success) {
                        result = decoder.decode();
                    }
                }
                bq::file_manager::remove_file_or_dir(path);
                return result;
            }

            void do_decoder_malformed_file_test(test_result& result)
            {
                bq::string text;
                const uint8_t int32_type = static_cast<uint8_t>(log_arg_type_enum::int32_type);
                const uint8_t double_type = static_cast<uint8_t>(log_arg_type_enum::double_type);
                result.add_result(malformed_decode("valid", malformed_file_with_entry({ int32_type, 0x8A /* zigzag(5) */ }), text) == appender_decode_result::success && text.end_with("x=5"),
                    "decoder malformed file: hand-built control file decodes");
                result.add_result(malformed_decode("huge_name", malformed_file_head(0xFFFFFFF0U, "abc"), text) != appender_decode_result::success,
                    "decoder malformed file: category name length larger than the file is rejected");
                result.add_result(malformed_decode("unknown_type", malformed_file_with_entry({ 0x7F }), text) != appender_decode_result::success,
                    "decoder malformed file: unknown argument type is rejected");
                result.add_result(malformed_decode("short_double", malformed_file_with_entry({ double_type, 1, 2 }), text) != appender_decode_result::success,
                    "decoder malformed file: truncated double argument is rejected");
                // A thread name longer than the format allows must be rejected (found by fuzzing).
                const std::vector<uint8_t> valid_arg = { int32_type, 0x8A };
                result.add_result(malformed_decode("max_thread_name", malformed_file_with_thread_name("0123456789abcdef", valid_arg), text) == appender_decode_result::success,
                    "decoder malformed file: a thread name of exactly the format limit decodes");
                result.add_result(malformed_decode("long_thread_name", malformed_file_with_thread_name("0123456789abcdefg", valid_arg), text) != appender_decode_result::success,
                    "decoder malformed file: a thread name longer than the format limit is rejected");
                std::vector<uint8_t> huge_item = malformed_file_head(0, "");
                huge_item.push_back(malformed_item_log_entry);
                const uint8_t vlq_4g[] = { 0x08, 0xFF, 0xFF, 0xFF, 0xE0 }; // 5 byte VLQ: item size close to 4 GiB
                huge_item.insert(huge_item.end(), vlq_4g, vlq_4g + sizeof(vlq_4g));
                huge_item.insert(huge_item.end(), 16, static_cast<uint8_t>(0));
                result.add_result(malformed_decode("huge_item", huge_item, text) != appender_decode_result::success,
                    "decoder malformed file: item size larger than the file is rejected");
                result.add_result(malformed_decode_all("valid", malformed_file_with_entry({ int32_type, 0x8A })) == appender_decode_result::eof,
                    "decoder malformed file: draining a well formed file reaches the end of the file");
                result.add_result(malformed_decode_all("broken_chain", malformed_file_with_broken_segment_chain()) == appender_decode_result::failed_decode_error,
                    "decoder malformed file: a corrupt segment head linked from a valid one fails instead of ending the file");
            }

            static bq::string read_text_file(const bq::string& path)
            {
                std::string content;
                FILE* file = fopen(path.c_str(), "rb");
                if (file == nullptr) {
                    return bq::string();
                }
                char buffer[4096];
                size_t read_size = 0;
                while ((read_size = fread(buffer, 1, sizeof(buffer), file)) > 0) {
                    content.append(buffer, read_size);
                }
                fclose(file);
                return bq::string(content.c_str());
            }

            // After a corrupt item decode() jumps to the next segment; a stale read cache there rewound
            // into the segment header (found by fuzzing, sample under test/data/decode_fuzz).
            void do_decoder_resync_test(test_result& result)
            {
                bq::string case_path = bq::test::test_data_dir(__FILE__, "decode_fuzz");
                case_path += "/v11_enc_resync.logcompr";
                bq::string key_path = bq::test::test_data_dir(__FILE__, "legacy");
                key_path += "/legacy_key.pem";
                const bq::string priv_key = read_text_file(key_path);
                result.add_result(priv_key.size() > 0, "decoder resync: the regression sample's private key is readable");
                appender_decode_result decode_result = appender_decode_result::success;
                {
                    bq::tools::log_decoder decoder(case_path, priv_key);
                    // Bounded: a decoder that neither fails nor reaches the end is a hang, not a pass.
                    for (int32_t i = 0; i < 64 && decode_result == appender_decode_result::success; ++i) {
                        decode_result = decoder.decode();
                    }
                }
                result.add_result(decode_result == appender_decode_result::failed_decode_error,
                    "decoder resync: a corrupt item that forces a segment jump fails cleanly (got %d)",
                    static_cast<int32_t>(decode_result));
            }

            // Builds a file whose first segment ends with a decode failure linked to a second segment
            // at second_seg_pos, decodes it, and returns the decoded text of the whole run.
            std::string decode_file_with_segment_at(uint64_t second_seg_pos, uint64_t& out_file_size)
            {
                const uint8_t int32_type = static_cast<uint8_t>(log_arg_type_enum::int32_type);
                // One byte VLQ: 0x8A is zigzag(5) and 0x8C is zigzag(6). The two records have to be
                // distinguishable, otherwise "the second segment was read" is not observable.
                std::vector<uint8_t> first = malformed_file_with_entry({ int32_type, 0x8A });
                // An unknown template sub type ends the first segment with a decode failure, which is
                // what makes the reader jump to the next segment instead of walking the hole byte by byte.
                malformed_add_item(first, malformed_item_log_template, { 0x7F, 0x00 });
                malformed_put_u64_at(first, sizeof(appender_file_binary::appender_file_header), second_seg_pos);
                // The second segment carries the same templates again, like a file the writer rolled,
                // and is marked as the last one so the chain ends there.
                std::vector<uint8_t> second_seg = malformed_segment_head(UINT64_MAX);
                malformed_add_entry_items(second_seg, "t", { int32_type, 0x8C });

                const bq::string path = TO_ABSOLUTE_PATH("appender_test/decoder_large_offset.logcompr", 0);
                bq::file_manager::create_directory(TO_ABSOLUTE_PATH("appender_test", 0));
                bq::file_manager::remove_file_or_dir(path);
                {
                    auto handle = bq::file_manager::instance().open_file(path, file_open_mode_enum::auto_create | file_open_mode_enum::read_write);
                    bool write_ok = handle
                        && bq::file_manager::instance().write_file(handle, first.data(), first.size()) == first.size()
                        && bq::file_manager::instance().write_file(handle, second_seg.data(), second_seg.size(), bq::file_manager::seek_option::begin, static_cast<int64_t>(second_seg_pos)) == second_seg.size();
                    out_file_size = write_ok ? bq::file_manager::instance().get_file_size(handle) : 0;
                    bq::file_manager::instance().flush_file(handle);
                    bq::file_manager::instance().close_file(handle);
                }

                std::string text;
                {
                    bq::tools::log_decoder decoder(path);
                    appender_decode_result decode_result = decoder.get_last_decode_result();
                    // Bounded: a decoder that neither fails nor reaches the end is a hang, not a pass.
                    for (int32_t calls = 0; calls < 16 && decode_result == appender_decode_result::success; ++calls) {
                        decode_result = decoder.decode();
                        text += decoder.get_last_decoded_log_entry().c_str();
                    }
                }
                bq::file_manager::remove_file_or_dir(path);
                return text;
            }

            // Segment starts above 2 GiB and 4 GiB fail differently when narrowed to 32 bits. The files are
            // sparse, but not every file system keeps holes, so this runs as its own step.
            void do_decoder_large_offset_test(test_result& result)
            {
                if (sizeof(size_t) < 8) {
                    result.add_result(true, "decoder large offset: skipped, size_t is narrower than 64 bit");
                    return;
                }
                const uint64_t segment_positions[] = { 0x80000000ULL + 0x100000ULL, 0x100000000ULL + 0x100000ULL };
                for (size_t i = 0; i < sizeof(segment_positions) / sizeof(segment_positions[0]); ++i) {
                    const uint64_t second_seg_pos = segment_positions[i];
                    uint64_t file_size = 0;
                    const std::string text = decode_file_with_segment_at(second_seg_pos, file_size);
                    result.add_result(file_size > second_seg_pos,
                        "decoder large offset: a segment at %" PRIu64 " can be written (size %" PRIu64 ")",
                        second_seg_pos, static_cast<uint64_t>(file_size));
                    result.add_result(text.find("x=5") != std::string::npos && text.find("x=6") != std::string::npos,
                        "decoder large offset: the segment at %" PRIu64 " is read instead of silently dropped (text:\"%.160s\")",
                        second_seg_pos, text.c_str());
                }
            }

            // Writes bytes to a test file under appender_test/.
            static bq::string write_bytes_for_test(const char* name, const uint8_t* bytes, size_t size)
            {
                bq::file_manager::create_directory(TO_ABSOLUTE_PATH("appender_test", 0));
                bq::string path = TO_ABSOLUTE_PATH(bq::string("appender_test/") + name, 0);
                auto handle = bq::file_manager::instance().open_file(path, file_open_mode_enum::auto_create | file_open_mode_enum::read_write);
                bq::file_manager::instance().truncate_file(handle, 0);
                bq::file_manager::instance().write_file(handle, bytes, size);
                bq::file_manager::instance().flush_file(handle);
                return path;
            }

            // Decodes a file through the internal decoder, so the test can read its peak read cache size.
            static appender_decode_result decode_internal_for_test(const bq::string& path, size_t& out_peak_cache_size)
            {
                auto handle = bq::file_manager::instance().open_file(path, file_open_mode_enum::read);
                appender_decoder_compressed decoder;
                appender_decode_result result = decoder.init(handle, "");
                if (result == appender_decode_result::success) {
                    result = decoder.decode();
                }
                out_peak_cache_size = decoder.get_peak_cache_read_size_for_test();
                return result;
            }

            // The existing size checks only reject these files after the fact, so the result alone does not prove
            // the fix: the read cache must stay near its default size instead of following the length in the file.
            void do_decoder_untrusted_size_allocation_test(test_result& result)
            {
                constexpr size_t max_sane_cache = 1024 * 1024;

                std::vector<uint8_t> huge_name = malformed_file_head(0xFFFFFFF0U, "abc");
                size_t peak = 0;
                appender_decode_result decode_result = decode_internal_for_test(write_bytes_for_test("decoder_huge_name.logcompr", huge_name.data(), huge_name.size()), peak);
                result.add_result(decode_result != appender_decode_result::success && peak < max_sane_cache,
                    "decoder: category name length from the file does not drive the read cache size (peak %" PRIu64 ")", static_cast<uint64_t>(peak));

                std::vector<uint8_t> huge_item = malformed_file_head(0, "");
                huge_item.push_back(malformed_item_log_entry);
                const uint8_t vlq_4g[] = { 0x08, 0xFF, 0xFF, 0xFF, 0xE0 };
                huge_item.insert(huge_item.end(), vlq_4g, vlq_4g + sizeof(vlq_4g));
                huge_item.insert(huge_item.end(), 16, static_cast<uint8_t>(0));
                decode_result = decode_internal_for_test(write_bytes_for_test("decoder_huge_item.logcompr", huge_item.data(), huge_item.size()), peak);
                result.add_result(decode_result != appender_decode_result::success && peak < max_sane_cache,
                    "decoder: item size from the file does not drive the read cache size (peak %" PRIu64 ")", static_cast<uint64_t>(peak));
            }

            // An output file that stops in the middle of a record is indistinguishable from a complete one
            // for the caller, so a failed write must be reported instead of a successful decode.
            void do_decoder_write_failure_test(test_result& result)
            {
                const std::vector<uint8_t> file_bytes = malformed_file_with_entry({ static_cast<uint8_t>(log_arg_type_enum::int32_type), 0x8A });
                const bq::string in_path = write_bytes_for_test("decoder_write_fail.logcompr", file_bytes.data(), file_bytes.size());
                const bq::string out_path = TO_ABSOLUTE_PATH("appender_test/decoder_write_fail_out.txt", 0);
                bq::file_manager::remove_file_or_dir(out_path);

                const bool complete_decode_ok = bq::tools::log_decoder::decode_file(in_path, out_path, "");
                bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::enospc_on_write);
                const bool failed_decode_ok = bq::tools::log_decoder::decode_file(in_path, out_path, "");
                bq::platform::test_inject::set_fault(bq::platform::test_inject::fault_kind::none);

                result.add_result(complete_decode_ok && !failed_decode_ok,
                    "decoder: a failed write is reported instead of a successful decode (clean:%d, disk_full:%d)",
                    static_cast<int32_t>(complete_decode_ok), static_cast<int32_t>(failed_decode_ok));
                bq::file_manager::remove_file_or_dir(out_path);
                bq::file_manager::remove_file_or_dir(in_path);
            }

            // A truncated double must be rejected before any of its bytes are copied, and an entry ending right
            // after a fixed size argument must still decode.
            void do_decoder_fixed_size_arg_test(test_result& result)
            {
                bq::string text;
                const uint8_t double_type = static_cast<uint8_t>(log_arg_type_enum::double_type);
                const uint8_t float_type = static_cast<uint8_t>(log_arg_type_enum::float_type);
                const uint8_t pointer_type = static_cast<uint8_t>(log_arg_type_enum::pointer_type);
                const uint8_t bool_type = static_cast<uint8_t>(log_arg_type_enum::bool_type);
                for (uint8_t short_len = 0; short_len < 8; ++short_len) {
                    std::vector<uint8_t> args = { double_type };
                    args.insert(args.end(), short_len, static_cast<uint8_t>(0x40));
                    result.add_result(malformed_decode("short_double_n", malformed_file_with_entry(args), text) != appender_decode_result::success,
                        "decoder: double with %" PRIu32 " of 8 bytes is rejected", static_cast<uint32_t>(short_len));
                }
                for (uint8_t short_len = 0; short_len < 4; ++short_len) {
                    std::vector<uint8_t> args = { float_type };
                    args.insert(args.end(), short_len, static_cast<uint8_t>(0x40));
                    result.add_result(malformed_decode("short_float_n", malformed_file_with_entry(args), text) != appender_decode_result::success,
                        "decoder: float with %" PRIu32 " of 4 bytes is rejected", static_cast<uint32_t>(short_len));
                }
                result.add_result(malformed_decode("short_pointer", malformed_file_with_entry({ pointer_type, 1, 2, 3 }), text) != appender_decode_result::success,
                    "decoder: truncated pointer is rejected");
                result.add_result(malformed_decode("short_bool", malformed_file_with_entry({ bool_type }), text) != appender_decode_result::success,
                    "decoder: bool without its value byte is rejected");
                result.add_result(malformed_decode("bool_value_7", malformed_file_with_entry({ bool_type, 7 }), text) == appender_decode_result::success && text.end_with("x=TRUE"),
                    "decoder: any non-zero bool byte decodes as true (got \"%s\")", text.c_str());
                // 1.5 as a little-endian double
                result.add_result(malformed_decode("exact_double", malformed_file_with_entry({ double_type, 0, 0, 0, 0, 0, 0, 0xF8, 0x3F }), text) == appender_decode_result::success && text.end_with("x=1.500000000000000"),
                    "decoder: double ending exactly at the end of the entry decodes (got \"%s\")", text.c_str());
            }

            // A truncated VLQ argument must be rejected; an int16 must not be zigzag decoded from a value that
            // was never written.
            void do_decoder_truncated_vlq_arg_test(test_result& result)
            {
                bq::string text;
                const uint8_t int16_type = static_cast<uint8_t>(log_arg_type_enum::int16_type);
                const uint8_t int32_type = static_cast<uint8_t>(log_arg_type_enum::int32_type);
                const uint8_t int64_type = static_cast<uint8_t>(log_arg_type_enum::int64_type);
                const uint8_t utf8_type = static_cast<uint8_t>(log_arg_type_enum::string_utf8_type);
                // 0x40: prefix of a 2 byte VLQ, 0x08: prefix of a 5 byte VLQ, 0x01: prefix of an 8 byte VLQ
                result.add_result(malformed_decode("short_vlq16", malformed_file_with_entry({ int16_type, 0x40 }), text) != appender_decode_result::success,
                    "decoder: truncated int16 VLQ is rejected");
                result.add_result(malformed_decode("short_vlq32", malformed_file_with_entry({ int32_type, 0x08, 1, 2 }), text) != appender_decode_result::success,
                    "decoder: truncated int32 VLQ is rejected");
                result.add_result(malformed_decode("short_vlq64", malformed_file_with_entry({ int64_type, 0x01, 1, 2, 3 }), text) != appender_decode_result::success,
                    "decoder: truncated int64 VLQ is rejected");
                result.add_result(malformed_decode("short_vlq_str", malformed_file_with_entry({ utf8_type, 0x40 }), text) != appender_decode_result::success,
                    "decoder: truncated string length VLQ is rejected");
                result.add_result(malformed_decode("vlq16_neg", malformed_file_with_entry({ int16_type, 0x85 /* zigzag(-3) */ }), text) == appender_decode_result::success && text.end_with("x=-3"),
                    "decoder: int16 zigzag value decodes");
            }

            // Writes one entry with the given string through a real compressed appender and decodes the file.
            // Returns the decoded line, or an empty string if the file did not decode.
            template <typename STR>
            static bq::string compressed_round_trip_line(const char* case_name, const STR& value)
            {
                clear_appender_file_base_test_folder();
                bq::string file_name = bq::string("appender_test/") + case_name;
                bq::string config = bq::string(
                                        "log.thread_mode=sync\n"
                                        "log.recovery=false\n"
                                        "appenders_config.file.type=compressed_file\n"
                                        "appenders_config.file.levels=[all]\n"
                                        "appenders_config.file.time_zone=UTC\n"
                                        "appenders_config.file.base_dir_type=0\n"
                                        "appenders_config.file.always_create_new_file=true\n"
                                        "appenders_config.file.enable_rolling_log_file=false\n"
                                        "appenders_config.file.file_name=")
                    + file_name + "\n";
                {
                    bq::log log_obj = bq::log::create_log(bq::string("round_trip_") + case_name, config);
                    log_obj.info("s=[{}]", value);
                    log_obj.force_flush();
                    log_obj.reset_config("log.thread_mode=sync\nappenders_config.c.type=console\nappenders_config.c.enable=false\n");
                }
                bq::array<bq::string> names = bq::file_manager::get_sub_dirs_and_files_name(TO_ABSOLUTE_PATH("appender_test", 0));
                for (const auto& name : names) {
                    if (!name.begin_with(case_name) || !name.end_with(".logcompr")) {
                        continue;
                    }
                    bq::tools::log_decoder decoder(bq::file_manager::combine_path(TO_ABSOLUTE_PATH("appender_test", 0), name));
                    if (decoder.decode() != appender_decode_result::success) {
                        return "";
                    }
                    return decoder.get_last_decoded_log_entry();
                }
                return "";
            }

            static bq::string bracketed(const char* text, size_t len)
            {
                return bq::string("s=[") + bq::string(text, len) + "]";
            }

            // The writer stores a UTF-8 argument as its length followed by its bytes; only UTF-16 arguments
            // (written as UTF-mixed) may carry a 0 placeholder byte after the length. A UTF-8 argument that
            // starts with '\0' must round trip unchanged instead of being read as placeholder + shifted text.
            void do_compressed_utf8_leading_null_test(test_result& result)
            {
                const char leading_null[] = { '\0', 'a', 'b', 'c' };
                bq::string line = compressed_round_trip_line("utf8_leading_null", bq::string(leading_null, sizeof(leading_null)));
                result.add_result(line.end_with(bracketed(leading_null, sizeof(leading_null))),
                    "compressed round trip: UTF-8 argument starting with '\\0' keeps every byte (decoded %" PRIu64 " bytes)", static_cast<uint64_t>(line.size()));

                const char only_null[] = { '\0' };
                line = compressed_round_trip_line("utf8_only_null", bq::string(only_null, sizeof(only_null)));
                result.add_result(line.end_with(bracketed(only_null, sizeof(only_null))),
                    "compressed round trip: UTF-8 argument \"\\0\" keeps its byte (decoded %" PRIu64 " bytes)", static_cast<uint64_t>(line.size()));

                // two arguments: a shifted first string would swallow the start of the second
                const char two_nulls[] = { '\0', '\0', 'x' };
                line = compressed_round_trip_line("utf8_two_nulls", bq::string(two_nulls, sizeof(two_nulls)));
                result.add_result(line.end_with(bracketed(two_nulls, sizeof(two_nulls))),
                    "compressed round trip: UTF-8 argument \"\\0\\0x\" keeps every byte (decoded %" PRIu64 " bytes)", static_cast<uint64_t>(line.size()));

                // the UTF-16 placeholder path must keep working: for 50 non-ASCII chars the writer estimates
                // 3 * 50 + 1 = 151 bytes (2 byte VLQ) but the UTF-mixed length is 1 + 100 = 101 (1 byte VLQ),
                // so it writes a 0 placeholder after the length
                char16_t wide_chars[50];
                bq::string expected_wide;
                for (int32_t i = 0; i < 50; ++i) {
                    wide_chars[i] = static_cast<char16_t>(0x4E2D);
                    expected_wide += "\xE4\xB8\xAD";
                }
                line = compressed_round_trip_line("utf16_placeholder", bq::u16string(wide_chars, 50));
                result.add_result(line.end_with(bq::string("s=[") + expected_wide + "]"),
                    "compressed round trip: UTF-16 argument written with a placeholder byte decodes");

                // The same leading '\0' in a UTF-16 argument: its UTF-mixed form starts with a
                // 0 byte, which the decoder must not read as the placeholder above.
                const char16_t utf16_leading_null[] = { u'\0', u'a', u'b', u'c' };
                line = compressed_round_trip_line("utf16_leading_null", bq::u16string(utf16_leading_null, 4));
                result.add_result(line.end_with(bracketed(leading_null, sizeof(leading_null))),
                    "compressed round trip: UTF-16 argument starting with '\\0' keeps every byte (decoded %" PRIu64 " bytes)", static_cast<uint64_t>(line.size()));

                const char16_t utf16_only_null[] = { u'\0' };
                line = compressed_round_trip_line("utf16_only_null", bq::u16string(utf16_only_null, 1));
                result.add_result(line.end_with(bracketed(only_null, sizeof(only_null))),
                    "compressed round trip: UTF-16 argument \"\\0\" keeps its byte (decoded %" PRIu64 " bytes)", static_cast<uint64_t>(line.size()));
            }

            // parse_exist_log_file decides whether an existing file can be appended to. A log entry item whose
            // epoch VLQ claims more bytes than the item holds must make the file rejected (a new file opened),
            // not be decoded from the bytes of the next item. The bad item is followed by a valid one because an
            // item in the last 6 bytes of a file is never parsed (the item header read hits the end of file first).
            void do_parse_exist_truncated_vlq_test(test_result& result)
            {
                clear_appender_file_base_test_folder();
                bq::string config_str = "log.thread_mode=sync\n"
                                        "log.recovery=false\n"
                                        "appenders_config.file.type=compressed_file\n"
                                        "appenders_config.file.levels=[all]\n"
                                        "appenders_config.file.time_zone=UTC\n"
                                        "appenders_config.file.base_dir_type=0\n"
                                        "appenders_config.file.always_create_new_file=false\n"
                                        "appenders_config.file.enable_rolling_log_file=false\n"
                                        "appenders_config.file.file_name=appender_test/parse_exist\n";
                {
                    bq::log log_obj = bq::log::create_log("parse_exist_first", config_str);
                    log_obj.info("first {}", 1);
                    log_obj.force_flush();
                    log_obj.reset_config("log.thread_mode=sync\nappenders_config.c.type=console\nappenders_config.c.enable=false\n");
                }
                bq::string first_path = TO_ABSOLUTE_PATH("appender_test/parse_exist_1.logcompr", 0);
                bool first_exists = bq::file_manager::is_file(first_path);
                {
                    // [type][1 byte VLQ size = 2][0x01: prefix of an 8 byte VLQ][0x00], then a valid entry with a 2 byte payload
                    auto handle = bq::file_manager::instance().open_file(first_path, file_open_mode_enum::read_write);
                    const uint8_t items[] = { malformed_item_log_entry, 0x82, 0x01, 0x00, malformed_item_log_entry, 0x82, 0x80, 0x80 };
                    bq::file_manager::instance().write_file(handle, items, sizeof(items), bq::file_manager::seek_option::end, 0);
                    bq::file_manager::instance().flush_file(handle);
                }
                uint64_t corrupt_size = bq::file_manager::get_file_size(first_path);
                {
                    bq::log log_obj = bq::log::create_log("parse_exist_second", config_str);
                    log_obj.info("second {}", 2);
                    log_obj.force_flush();
                    log_obj.reset_config("log.thread_mode=sync\nappenders_config.c.type=console\nappenders_config.c.enable=false\n");
                }
                bool corrupt_untouched = bq::file_manager::get_file_size(first_path) == corrupt_size;
                bool second_created = bq::file_manager::is_file(TO_ABSOLUTE_PATH("appender_test/parse_exist_2.logcompr", 0));
                result.add_result(first_exists && corrupt_untouched && second_created,
                    "compressed appender: existing file with a truncated VLQ in an entry is not reused (first_exists:%d, untouched:%d, second_created:%d)",
                    static_cast<int32_t>(first_exists), static_cast<int32_t>(corrupt_untouched), static_cast<int32_t>(second_created));
            }

        public:
            // Kept out of test(): it writes a file larger than 2 GiB, which is only cheap where the
            // file system stores a hole as a hole, so it runs as its own step instead.
            test_result test_large_offset_only()
            {
                test_result result;
                do_decoder_large_offset_test(result);
                return result;
            }

            virtual test_result test() override
            {
                test_result result;
#ifdef BQ_UNITE_TEST_LOW_PERFORMANCE_MODE
                constexpr int32_t loop_count = 1;
#else
                constexpr int32_t loop_count = 4;
#endif
                do_binary_appender_test_with_enc(result);
                do_appender_config_reject_test(result);
                do_file_size_rotation_test(result);
                do_file_cleanup_test(result);
                do_decoder_malformed_file_test(result);
                do_decoder_resync_test(result);
                do_decoder_untrusted_size_allocation_test(result);
                do_decoder_write_failure_test(result);
                do_decoder_fixed_size_arg_test(result);
                do_decoder_truncated_vlq_arg_test(result);
                do_compressed_utf8_leading_null_test(result);
                do_parse_exist_truncated_vlq_test(result);
                for (int32_t i = 0; i < loop_count; ++i) {
                    do_console_appender_test(result);
                }
                for (int32_t i = 0; i < loop_count; ++i) {
                    do_file_appender_test(result);
                }
                for (int32_t i = 0; i < loop_count; ++i) {
                    do_binary_appender_test(result);
                }
                for (int32_t i = 0; i < loop_count; ++i) {
                    do_binary_appender_rolling_test(result);
                }
                for (int32_t i = 0; i < loop_count; ++i) {
                    do_binary_appender_test_with_enc(result);
                }
                return result;
            }
        };
    }
}
