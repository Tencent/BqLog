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
/*!
 * \file layout.h
 *
 *
 * This is text formatter of Bq log.
 *
 * A layout and its scratch buffer belong to one consumer at a time.
 */

#include "native_src_bq_common_bq_common.h"
#include "native_src_bq_log_log_log_types.h"
#include "native_src_bq_log_utils_time_zone.h"

namespace bq {
    class layout {
        struct format_info {
            bool used = false;
            bool upper = true;
            char fill = ' ';
            char align = '>'; // <>^=
            char sign = '-'; //+ - default(-)
            char prefix = ' ';
            uint32_t offset = 0;
            uint32_t width = 0; // total width
            uint32_t precision = 0xFFFFFFFF; // float width
            char type = ' '; // b d x f e
            void reset()
            {
                used = false;
                upper = true;
                fill = ' ';
                align = '<'; // <>^=
                sign = '-'; //+ - default(-)
                prefix = ' ';
                offset = 0;
                width = 0; // total width
                precision = 0xFFFFFFFF; // float width
                type = ' '; // b d x f e
            }
        };

    public:
        enum class enum_layout_result {
            finished, // layout succeed, all the contents have been formated.
            to_be_continue, // cache not enough, read the formated content and call layout again to get the rest content
            parse_error, // error
        };

    public:
        layout();

        enum_layout_result do_layout(const bq::log_entry_handle& log_entry, time_zone& input_time_zone, const bq::array<bq::string>* categories_name_array_ptr);

        // A worker can share its layout across logs. Only one log and time zone use it within a batch.
        void begin_batch(bool reuse_prefix)
        {
            // A console callback may have terminated the previous worker before end_shared_entry.
            entry_state_ = entry_state::standalone;
            prefix_size_ = 0;
            reuse_prefix_ = reuse_prefix;
        }
        void end_batch()
        {
            reuse_prefix_ = false;
            prefix_size_ = 0;
        }

        void begin_shared_entry() { entry_state_ = entry_state::pending; }
        void end_shared_entry()
        {
            entry_state_ = entry_state::standalone;
            tidy_memory();
        }

        inline const char* get_formated_str()
        {
            if (format_content.is_empty()) {
                return nullptr;
            }
            return &format_content[0];
        }

        inline uint32_t get_formated_str_len() const
        {
            return format_content_cursor;
        }

        inline void tidy_memory()
        {
            if (entry_state_ == entry_state::formatted) {
                return;
            }
            if (format_content.capacity() > 1024) {
                prefix_size_ = 0;
                format_content.clear();
                format_content.set_capacity(1024, true);
            }
            format_content_cursor = 0;
        }

    private:
        enum_layout_result layout_prefix(const bq::log_entry_handle& log_entry);

        enum_layout_result insert_time(const bq::log_entry_handle& log_entry);

        enum_layout_result insert_thread_info(const bq::log_entry_handle& log_entry);

        /// <summary>
        /// example    ("This is param0:{0}, param1:{1}, param0, param1")
        /// </summary>
        /// <param name="log_item"></param>
        void python_style_format_content(const bq::log_entry_handle& log_entry);

        template <typename ARGS_CURSOR>
        void python_style_format_content_utf8(const bq::log_entry_handle& log_entry, ARGS_CURSOR args);

        template <typename ARGS_CURSOR>
        void python_style_format_content_utf16(const bq::log_entry_handle& log_entry, ARGS_CURSOR args);

        template <typename T>
        format_info c20_format(const T* style, int32_t len);

        void fill_and_alignment(uint32_t write_begin_pos);

        bq_forceinline void expand_format_content_buff_size(uint32_t new_size)
        {
            if (format_info_.offset != 0) {
                new_size += (format_info_.width + format_info_.precision + 2); // #will add 2 byte
            }
            BQ_UNLIKELY_IF(new_size > format_content.size())
            {
                grow_format_content_buff(new_size);
            }
        }

        void grow_format_content_buff(uint32_t new_size);

        //------------------------- insert functions begin ----------------------//
        uint32_t insert_str_utf8(const char* str, const uint32_t len);

        uint32_t insert_str_utf16(const char* str, const uint32_t len);

        // The serialized 8-byte value, which a 32-bit void* would truncate.
        void insert_pointer(uint64_t ptr_value);

        void insert_bool(bool value);

        void insert_char(char value);

        void insert_char16(char16_t value);

        void insert_char32(char32_t value);

        uint32_t insert_integral_unsigned(uint64_t value, uint32_t base = 10);

        uint32_t insert_integral_signed(int64_t value, uint32_t base = 10);

        void insert_integral_e_style(uint64_t magnitude, bool negative);

        void insert_decimal(double value, uint32_t default_precision);

        void reverse(uint32_t begin_cursor, uint32_t end_cursor);
        //------------------------- insert functions end ----------------------//

#ifdef BQ_UNIT_TEST
    public:
        static uint32_t test_find_brace_and_copy_sw(const char* src, uint32_t len, char* dst, bool& found_brace);
        static uint32_t test_find_brace_and_convert_u16_sw(const char16_t* src, uint32_t len, char* dst, bool& found_brace, bool& non_ascii);

        // Throughput test wrappers
        void test_python_style_format_content_legacy(const bq::log_entry_handle& log_entry);
        void test_python_style_format_content_sw(const bq::log_entry_handle& log_entry);
        void test_python_style_format_content_simd(const bq::log_entry_handle& log_entry);

#if defined(BQ_X86)
        static uint32_t test_find_brace_and_copy_avx2(const char* src, uint32_t len, char* dst, bool& found_brace);
        static uint32_t test_find_brace_and_copy_sse(const char* src, uint32_t len, char* dst, bool& found_brace);
        static uint32_t test_find_brace_and_convert_u16_avx2(const char16_t* src, uint32_t len, char* dst, bool& found_brace, bool& non_ascii);
        static uint32_t test_find_brace_and_convert_u16_sse(const char16_t* src, uint32_t len, char* dst, bool& found_brace, bool& non_ascii);
#elif defined(BQ_ARM_NEON)
        static uint32_t test_find_brace_and_copy_neon(const char* src, uint32_t len, char* dst, bool& found_brace);
        static uint32_t test_find_brace_and_convert_u16_neon(const char16_t* src, uint32_t len, char* dst, bool& found_brace, bool& non_ascii);
#endif
#endif

    private:
        // Legacy implementation for benchmark comparison
        void python_style_format_content_legacy(const bq::log_entry_handle& log_entry);
        void python_style_format_content_utf8_legacy(const bq::log_entry_handle& log_entry);
        void python_style_format_content_utf16_legacy(const bq::log_entry_handle& log_entry);

        time_zone* time_zone_ptr_;
        const bq::array<bq::string>* categories_name_array_ptr_;
        // todo: use bq::string instead, but need optimize performance
        bq::array<char> format_content;
        uint32_t format_content_cursor;
        enum class entry_state : uint8_t {
            standalone,
            pending,
            formatted,
        };
        entry_state entry_state_ = entry_state::standalone;
        bool reuse_prefix_ = false;
        uint8_t prefix_level_ = 0;
        uint32_t level_offset_ = 0;
        uint32_t prefix_size_ = 0;
        uint32_t prefix_category_ = 0;
        uint64_t prefix_epoch_ = 0;
        bq::hash_map<uint64_t, bq::string> thread_names_cache_;
        uint64_t last_thread_id_ = 0;
        bq::string last_thread_name_;
        format_info format_info_;
    };
}
