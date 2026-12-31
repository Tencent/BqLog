/* Copyright (C) 2025 Tencent.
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
#include "native_src_bq_common_bq_common.h"
#include "native_src_bq_log_log_appender_appender_base.h"
#include "native_src_bq_log_log_log_types.h"
#include "native_src_bq_log_log_log_level_bitmap.h"
#include "native_src_bq_log_log_log_worker.h"
#include "native_src_bq_log_types_buffer_log_buffer.h"
#include "native_src_bq_log_types_storage_log_storage.h"

namespace bq {
    constexpr uint64_t log_id_magic_number = 0x24FE284C23EA5821;
    class log_imp {
        friend class log_manager;
        friend const uint8_t* bq::api::__api_get_log_category_masks_array_by_log_id(uint64_t log_id);
        friend const uint32_t* bq::api::__api_get_log_merged_log_level_bitmap_by_log_id(uint64_t log_id);
        friend const uint32_t* bq::api::__api_get_log_print_stack_level_bitmap_by_log_id(uint64_t log_id);
        friend const uint32_t* bq::api::__api_get_log_category_level_words_by_log_id(uint64_t log_id);

    public:
        log_imp();
        ~log_imp();
        bool init(const bq::string& name, const property_value& config, const bq::array<bq::string>& category_names);
        bool reset_config(const property_value& config);

        const bq::string& take_snapshot_string(const bq::string& time_zone_config);
        void release_snapshot_string();

        const bq::string& get_name() const;
        uint32_t get_categories_count() const;
        const bq::string& get_category_name_by_index(uint32_t index) const;
        const bq::array<bq::string>& get_categories_name() const;

        void set_appender_enable(const bq::string& appender_name, bool enable);

        bq_forceinline log_buffer& get_buffer()
        {
            if (buffer_) {
                return *buffer_;
            }
            assert(false && "null log buffer");
            return *reinterpret_cast<log_buffer*>(this);
        }

        bq_forceinline const log_buffer& get_buffer() const
        {
            if (buffer_) {
                return *buffer_;
            }
            assert(false && "null log buffer");
            return *reinterpret_cast<const log_buffer*>(this);
        }

        bq_forceinline uint64_t id() const
        {
            return id_;
        }

        bq_forceinline log_thread_mode get_thread_mode() const
        {
            return thread_mode_;
        }

        bq_forceinline log_worker& get_worker()
        {
            return worker_;
        }

        void set_config(const bq::string& config);

        bq::string& get_config();

        bool process(bool is_force_flush);

        void sync_process(bool is_force_flush);

        uint8_t* get_sync_buffer(uint32_t data_size);

#if defined(BQ_JAVA)
        java_buffer_info get_sync_java_buffer_info(JNIEnv* env, const log_buffer_write_handle& handle);
#endif

        const layout& get_layout() const;

        const log_storage* get_storage() const { return storage_.get(); }

        bq_forceinline bool is_enable_for(uint32_t category_index, bq::log_level level) const
        {
            return merged_log_level_bitmap_.have_level(level) && categories_mask_array_[category_index];
        }

        bq_forceinline bool is_stack_trace_enable_for(bq::log_level level) const
        {
            return print_stack_level_bitmap_.have_level(level);
        }

        bq_forceinline bool is_enable_without_stack_for(uint32_t category_index, bq::log_level level) const
        {
            return category_index < fast_level_words_.size() && ((fast_level_words_[category_index] >> static_cast<uint32_t>(level)) & 1U) != 0;
        }

        // enabled with or without stack trace
        bq_forceinline bool is_enable_in_level_word(uint32_t category_index, bq::log_level level) const
        {
            return category_index < fast_level_words_.size()
                && ((fast_level_words_[category_index] >> static_cast<uint32_t>(level)) & (1U | (1U << BQ_LOG_LEVEL_WORD_STACK_SHIFT))) != 0;
        }

        // stable address, read by the inline fast path
        bq_forceinline const uint32_t* get_fast_level_word(uint32_t category_index) const
        {
            return category_index < fast_level_words_.size() ? &fast_level_words_[category_index] : nullptr;
        }

    private:
        bool add_appender(const string& name, const bq::property_value& jobj);
        void refresh_merged_log_level_bitmap();
        void refresh_fast_level_words();
        void refresh_appender_routes();
        void refresh_batch_layout();
        void flush_appenders_cache();
        void flush_appenders_io();
        void clear();
        void process_recovery_chunk(bq::log_entry_handle& read_handle, uint64_t& current_epoch_ms, bool recovery_error);
        bq_forceinline void log(const log_entry_handle& handle);
        bq_forceinline bool prepare_live_chunk(bq::log_entry_handle& read_handle, uint64_t& current_epoch_ms, bool recovery_error = false);

        // Producers on different threads can commit out of clock order, so the consumer never lets time go back.
        bq_forceinline void keep_timestamp_monotonic(_log_entry_head_def& head)
        {
            if (head.timestamp_epoch > last_log_entry_epoch_ms_) {
                last_log_entry_epoch_ms_ = head.timestamp_epoch;
            } else {
                head.timestamp_epoch = last_log_entry_epoch_ms_;
            }
        }
        void log_recovered(const log_entry_handle& handle, bool recovery_error = false);

    private:
        enum class recover_status_enum {
            not_started, // not started recovery or no recovery data found
            in_recovering, // in recovering
            recovered, // recovered finished
        };

    private:
        uint64_t id_;
        log_thread_mode thread_mode_;
        log_worker worker_;
        layout layout_;
        bq::string name_;
        bq::platform::spin_lock spin_lock_;
        log_level_bitmap merged_log_level_bitmap_;
        log_level_bitmap print_stack_level_bitmap_;
        log_level_bitmap no_stack_level_bitmap_;
        log_buffer* buffer_;
        bq::unique_ptr<log_storage> storage_;
        class log_snapshot* snapshot_;
        uint64_t last_log_entry_epoch_ms_;
        uint64_t last_flush_io_epoch_ms_;
        recover_status_enum recover_status_;
        bq::array_inline<bq::unique_ptr<appender_base>> appenders_list_;
        bq::array_inline<appender_base*> recovery_appenders_;
        bool recovery_appenders_need_begin_;
        bq::array<bq::string> categories_name_array_;
        bq::array_inline<uint8_t> categories_mask_array_;
        bq::array<uint32_t> fast_level_words_; // sized once at init, so addresses handed to call sites stay valid

        static constexpr uint32_t route_level_count = static_cast<uint32_t>(log_level::fatal) + 1;
        struct appender_route {
            uint8_t targets_[route_level_count];
        };
        bq::array<appender_route> appender_routes_;
        enum class layout_reuse : uint8_t {
            none,
            prefix,
            entry,
        };
        layout_reuse layout_reuse_ = layout_reuse::none;

        bq::string last_config_;
        bq::array<uint8_t, bq::aligned_allocator<uint8_t, 8>> recovery_error_data_;
#if defined(BQ_UNIT_TEST)
        bq::platform::atomic<bool> test_consumer_paused_ { false };

    public:
        // While paused the worker leaves the buffer alone, so everything written stays for recovery.
        void test_pause_consumer(bool paused) { test_consumer_paused_.store_release(paused); }

        // Destroys the appenders without flushing them first, as process teardown does.
        void test_teardown_appenders()
        {
            appender_routes_.clear();
            appenders_list_.clear();
            recovery_appenders_.clear();
            recovery_appenders_need_begin_ = false;
        }
#endif
    };
}
