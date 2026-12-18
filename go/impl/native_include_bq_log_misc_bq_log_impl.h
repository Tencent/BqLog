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
 * \author pippocao
 * \date 2022.08.03
 */
#if !defined(BQ_MODULE_SYSTEM_HEADERS_PREINCLUDED)
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#endif
#include "native_include_bq_log_bq_log.h"
#include "native_include_bq_log_misc_bq_log_fast_inline.h"

namespace bq {
    namespace impl {
        template <bool INCLUDE_TYPE_INFO, typename First>
        inline void _do_log_args_fill(uint8_t* data_addr, const bq::tools::size_seq<INCLUDE_TYPE_INFO, First>& seq, const First& first)
        {
            size_t data_size = seq.get_element().get_value();
            bq::tools::_type_copy<INCLUDE_TYPE_INFO>(first, data_addr, data_size);
        }

        template <bool INCLUDE_TYPE_INFO, typename First, typename... Args>
        inline void _do_log_args_fill(uint8_t* data_addr, const bq::tools::size_seq<INCLUDE_TYPE_INFO, First, Args...>& seq, const First& first, const Args&... rest)
        {
            size_t data_size = seq.get_element().get_value();
            bq::tools::_type_copy<INCLUDE_TYPE_INFO>(first, data_addr, data_size);
            size_t alloc_size = seq.get_element().get_aligned_value();
            data_addr += alloc_size;
            _do_log_args_fill<INCLUDE_TYPE_INFO>(data_addr, seq.get_next(), rest...);
        }
    }

    inline bq::string log::get_version()
    {
        return api::__api_get_log_version();
    }

    inline recovery_capability log::get_recovery_capability()
    {
        return api::__api_get_recovery_capability();
    }

    inline uint32_t log::get_platform_capabilities()
    {
        return api::__api_get_platform_capabilities();
    }

    inline void log::enable_auto_crash_handle()
    {
        api::__api_enable_auto_crash_handler();
    }

    inline log log::create_log(const bq::string& log_name, const bq::string& config_content)
    {
        uint64_t log_id = api::__api_create_log(log_name.c_str(), config_content.c_str(), 0, nullptr);
        log result = get_log_by_id(log_id);
        return result;
    }

    inline log::log(const bq::log& rhs)
        : merged_log_level_bitmap_(rhs.merged_log_level_bitmap_)
        , categories_mask_array_(rhs.categories_mask_array_)
        , print_stack_level_bitmap_(rhs.print_stack_level_bitmap_)
        , category_level_words_(rhs.category_level_words_)
        , log_id_(rhs.log_id_)
        , buffer_id_(rhs.buffer_id_)
        , name_(rhs.name_)
        , categories_name_array_(rhs.categories_name_array_)
    {
    }

    inline log& log::operator=(const bq::log& rhs)
    {
        merged_log_level_bitmap_ = rhs.merged_log_level_bitmap_;
        categories_mask_array_ = rhs.categories_mask_array_;
        print_stack_level_bitmap_ = rhs.print_stack_level_bitmap_;
        category_level_words_ = rhs.category_level_words_;
        log_id_ = rhs.log_id_;
        buffer_id_ = rhs.buffer_id_;
        name_ = rhs.name_;
        categories_name_array_ = rhs.categories_name_array_;
        return *this;
    }

    inline bool log::reset_config(const bq::string& config_content)
    {
        bool result = api::__api_log_reset_config(name_.c_str(), config_content.c_str());
        return result;
    }

    inline void log::set_appender_enable(const bq::string& appender_name, bool enable)
    {
        api::__api_set_appender_enable(log_id_, appender_name.c_str(), enable);
    }

    inline void log::force_flush()
    {
        api::__api_force_flush(log_id_);
    }

    inline void log::set_secure_random_source(bq::type_func_ptr_secure_random_source fn)
    {
        api::__api_set_secure_random_source(fn);
    }

    inline bool log::has_secure_random_source()
    {
        return api::__api_has_secure_random_source();
    }

    inline bq::string log::get_file_base_dir(int32_t base_dir_type)
    {
        return api::__api_get_file_base_dir(base_dir_type);
    }

    inline void log::reset_base_dir(int32_t base_dir_type, const bq::string& dir)
    {
        bq::api::__api_reset_base_dir(base_dir_type, dir.c_str());
    }

    inline log log::get_log_by_id(uint64_t log_id)
    {
        log log;
        bq::_api_string_def log_name_tmp;
        if (!bq::api::__api_get_log_name_by_id(log_id, &log_name_tmp)) {
            return log;
        }
        log.log_id_ = log_id;
        log.name_ = log_name_tmp.str;
        log.merged_log_level_bitmap_ = bq::api::__api_get_log_merged_log_level_bitmap_by_log_id(log_id);
        log.categories_mask_array_ = bq::api::__api_get_log_category_masks_array_by_log_id(log_id);
        log.print_stack_level_bitmap_ = bq::api::__api_get_log_print_stack_level_bitmap_by_log_id(log_id);
        const uint32_t* words = bq::api::__api_get_log_category_level_words_by_log_id(log_id);
        log.category_level_words_ = words ? words : bq::log_zero_level_words<>::value;
        log.buffer_id_ = bq::api::__api_get_log_buffer_id(log_id);
        uint32_t category_count = bq::api::__api_get_log_categories_count(log_id);
        log.categories_name_array_.set_capacity(category_count);
        for (uint32_t i = 0; i < category_count; ++i) {
            bq::_api_string_def category_name_tmp;
            bq::api::__api_get_log_category_name_by_index(log_id, i, &category_name_tmp);
            const char* name_str = category_name_tmp.str; // avoid directly reference packed field
            log.categories_name_array_.push_back(name_str);
        }
        return log;
    }

    inline log log::get_log_by_name(const bq::string& log_name)
    {
        uint32_t log_count = bq::api::__api_get_logs_count();
        for (uint32_t i = 0; i < log_count; ++i) {
            auto id = bq::api::__api_get_log_id_by_index(i);
            bq::_api_string_def log_name_tmp;
            if (bq::api::__api_get_log_name_by_id(id, &log_name_tmp)) {
                if (log_name == log_name_tmp.str) {
                    return get_log_by_id(id);
                }
            }
        }
        log log;
        return log;
    }

    inline void log::force_flush_all_logs()
    {
        api::__api_force_flush(0);
    }

    inline void log::register_console_callback(bq::type_func_ptr_console_callback callback)
    {
        bq::api::__api_register_console_callbacks(callback);
    }

    inline void log::unregister_console_callback(bq::type_func_ptr_console_callback callback)
    {
        bq::api::__api_unregister_console_callbacks(callback);
    }

    inline void log::set_console_buffer_enable(bool enable)
    {
        bq::api::__api_set_console_buffer_enable(enable);
    }

    inline void BQ_STDCALL fetch_and_remove_console_buffer_callback_wrapper(void* pass_through_param, uint64_t log_id, int32_t category_idx, bq::log_level log_level, const char* content, int32_t length)
    {
        bq::type_func_ptr_console_callback real_callback = (bq::type_func_ptr_console_callback)pass_through_param;
        real_callback(log_id, category_idx, log_level, content, length);
    }

    inline bool log::fetch_and_remove_console_buffer(bq::type_func_ptr_console_callback on_console_callback)
    {
        return bq::api::__api_fetch_and_remove_console_buffer(fetch_and_remove_console_buffer_callback_wrapper, (const void*)on_console_callback);
    }

    template <typename STR, bq::enable_if_t<bq::is_same<bq::decay_t<bq::remove_cv_t<STR>>, char*>::value || bq::is_same<bq::decay_t<bq::remove_cv_t<STR>>, const char*>::value, bool>>
    inline void log::console(bq::log_level level, const STR& str)
    {
        bq::api::__api_log_device_console(level, str);
    }

    template <typename STR, bq::enable_if_t<!(bq::is_same<bq::decay_t<bq::remove_cv_t<STR>>, char*>::value || bq::is_same<bq::decay_t<bq::remove_cv_t<STR>>, const char*>::value), bool>>
    inline void log::console(bq::log_level level, const STR& str)
    {
        bq::api::__api_log_device_console(level, str.c_str());
    }

    inline bool log::is_enable_for(uint32_t category_index, bq::log_level level) const
    {
        return ((*merged_log_level_bitmap_ & (1U << (int32_t)level)) != 0) && categories_mask_array_[category_index];
    }

    inline bq::string log::take_snapshot(const bq::string& time_zone_config) const
    {
        bq::_api_string_def snapshot_def;
        bq::api::__api_take_snapshot_string(log_id_, time_zone_config.c_str(), &snapshot_def);
        bq::string result;
        result.insert_batch(result.begin(), snapshot_def.str, snapshot_def.len);
        bq::api::__api_release_snapshot_string(log_id_, &snapshot_def);
        return result;
    }

    template <typename STR>
    bq_forceinline bq::tuple<const char*, uint32_t> get_stack_trace()
    {
        if (bq::tools::_get_log_param_type_enum<STR>() == log_arg_type_enum::string_utf8_type) {
            bq::_api_string_def str;
            bq::api::__api_get_stack_trace(&str, 0);
            const char* trace_str = str.str;
            uint32_t trace_len = str.len;
            return bq::make_tuple(trace_str, trace_len);
        } else {
            bq::_api_u16string_def str;
            bq::api::__api_get_stack_trace_utf16(&str, 0);
            const char* trace_str = (const char*)str.str;
            uint32_t trace_len = str.len << 1;
            return bq::make_tuple(trace_str, trace_len);
        }
    }

    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>>
    inline bool log::do_log(uint32_t category_index, bq::log_level level, const STR& log_format_content) const
    {
        const uint32_t level_word = category_level_words_[category_index] >> static_cast<uint32_t>(level);
        BQ_UNLIKELY_IF((level_word & (1U | (1U << BQ_LOG_LEVEL_WORD_STACK_SHIFT))) == 0)
        {
            return false;
        }
        const bool should_print_stack = (level_word & 1U) == 0;
        bq::tuple<const char*, uint32_t> stack_info = should_print_stack ? get_stack_trace<STR>() : bq::make_tuple((const char*)nullptr, (uint32_t)0);
        size_t format_size = bq::tools::_serialize_str_helper_by_type<STR>::get_storage_data_size(log_format_content);
        size_t total_format_data_size = format_size + bq::get<1>(stack_info);
        bq::_api_log_write_handle handle;
        const void* format_data_ptr = should_print_stack ? nullptr : bq::tools::_serialize_str_helper_by_type<STR>::get_storage_data_addr(log_format_content);
        handle = bq::api::__api_log_write_begin(log_id_,
            static_cast<uint8_t>(level),
            category_index,
            static_cast<uint8_t>(is_bq_log_format<STR>::arg_type),
            static_cast<uint32_t>(total_format_data_size),
            format_data_ptr,
            0);
        if (handle.result != bq::enum_buffer_result_code::success) {
            return false;
        }
        if (!format_data_ptr) {
            // Ugly hack
            bq::tools::_type_copy<false>(log_format_content, handle.format_data_addr - sizeof(uint32_t), format_size + sizeof(uint32_t));
            memcpy(handle.format_data_addr + format_size, bq::get<0>(stack_info), bq::get<1>(stack_info));
            *reinterpret_cast<uint32_t*>(handle.format_data_addr - sizeof(uint32_t)) = static_cast<uint32_t>(total_format_data_size);
        }
        bq::api::__api_log_write_finish(log_id_, handle);
        return true;
    }

    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>, typename... Args>
    inline bool log::do_log(uint32_t category_index, bq::log_level level, const STR& log_format_content, const Args&... args) const
    {
        const uint32_t level_word = category_level_words_[category_index] >> static_cast<uint32_t>(level);
        BQ_UNLIKELY_IF((level_word & (1U | (1U << BQ_LOG_LEVEL_WORD_STACK_SHIFT))) == 0)
        {
            return false;
        }
        const bool should_print_stack = (level_word & 1U) == 0;
        bq::tuple<const char*, uint32_t> stack_info = should_print_stack ? get_stack_trace<STR>() : bq::make_tuple((const char*)nullptr, (uint32_t)0);
        size_t format_size = bq::tools::_serialize_str_helper_by_type<STR>::get_storage_data_size(log_format_content);
        size_t total_format_data_size = format_size + bq::get<1>(stack_info);
        auto args_size_seq = bq::tools::make_size_seq<true>(args...);
        size_t total_args_size = args_size_seq.get_total();
        bq::_api_log_write_handle handle;
        const void* format_data_ptr = should_print_stack ? nullptr : bq::tools::_serialize_str_helper_by_type<STR>::get_storage_data_addr(log_format_content);
        handle = bq::api::__api_log_write_begin(log_id_,
            static_cast<uint8_t>(level),
            category_index,
            static_cast<uint8_t>(is_bq_log_format<STR>::arg_type),
            static_cast<uint32_t>(total_format_data_size),
            format_data_ptr,
            static_cast<uint32_t>(total_args_size));
        if (handle.result != bq::enum_buffer_result_code::success) {
            return false;
        }
        if (!format_data_ptr) {
            // Ugly hack
            bq::tools::_type_copy<false>(log_format_content, handle.format_data_addr - sizeof(uint32_t), format_size + sizeof(uint32_t));
            memcpy(handle.format_data_addr + format_size, bq::get<0>(stack_info), bq::get<1>(stack_info));
            *reinterpret_cast<uint32_t*>(handle.format_data_addr - sizeof(uint32_t)) = static_cast<uint32_t>(total_format_data_size);
        }
        uint8_t* log_args_addr = handle.format_data_addr + bq::align_4(total_format_data_size);
        bq::impl::_do_log_args_fill(log_args_addr, args_size_seq, args...);
        bq::api::__api_log_write_finish(log_id_, handle);
        return true;
    }

    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>>
    inline bool log::verbose(const STR& log_content) const
    {
        return do_log(0, log_level::verbose, log_content);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>>
    inline bool log::debug(const STR& log_content) const
    {
        return do_log(0, log_level::debug, log_content);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>>
    inline bool log::info(const STR& log_content) const
    {
        return do_log(0, log_level::info, log_content);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>>
    inline bool log::warning(const STR& log_content) const
    {
        return do_log(0, log_level::warning, log_content);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>>
    inline bool log::error(const STR& log_content) const
    {
        return do_log(0, log_level::error, log_content);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>>
    inline bool log::fatal(const STR& log_content) const
    {
        return do_log(0, log_level::fatal, log_content);
    }

    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>, typename... Args>
    inline bool log::verbose(const STR& log_content, const Args&... args) const
    {
        return do_log(0, log_level::verbose, log_content, args...);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>, typename... Args>
    inline bool log::debug(const STR& log_content, const Args&... args) const
    {
        return do_log(0, log_level::debug, log_content, args...);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>, typename... Args>
    inline bool log::info(const STR& log_content, const Args&... args) const
    {
        return do_log(0, log_level::info, log_content, args...);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>, typename... Args>
    inline bool log::warning(const STR& log_content, const Args&... args) const
    {
        return do_log(0, log_level::warning, log_content, args...);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>, typename... Args>
    inline bool log::error(const STR& log_content, const Args&... args) const
    {
        return do_log(0, log_level::error, log_content, args...);
    }
    template <typename STR, bq::enable_if_t<bq::log::is_bq_log_format<STR>::value, bool>, typename... Args>
    inline bool log::fatal(const STR& log_content, const Args&... args) const
    {
        return do_log(0, log_level::fatal, log_content, args...);
    }

    template <typename ARGS>
    struct fast_log_arg_types;

    template <typename... Args>
    struct fast_log_arg_types<bq::tuple<Args...>> {
        static constexpr uint16_t count = static_cast<uint16_t>(sizeof...(Args));
        // constant data, so the site initialization taking it needs no copy per argument types
        static constexpr uint8_t values[sizeof...(Args) + 1] = {
            static_cast<uint8_t>(bq::tools::_get_log_param_type_enum<Args>())..., 0
        };

        static const uint8_t* data()
        {
            return count ? values : nullptr;
        }
    };
#if !defined(BQ_CPP_17)
    // before C++17 an odr-used static constexpr member still needs its definition
    template <typename... Args>
    constexpr uint8_t fast_log_arg_types<bq::tuple<Args...>>::values[sizeof...(Args) + 1];
#endif

    BQ_INLINE_CONSTEXPR uint64_t fast_log_refused_meta = ~UINT64_C(0);

    // One per format type: the argument types arrive as data, so sites that differ only in their
    // argument types share this code.
    template <typename STR>
    bq_noinline bool init_fast_log_site_by_types(bq::_api_fast_log_site_handle& site, const bq::log& log,
        uint32_t category_index, bq::log_level level, const STR& format, const uint8_t* arg_types, uint16_t arg_count)
    {
        const size_t format_size = bq::tools::_serialize_str_helper_by_type<STR>::get_storage_data_size(format);
        if (format_size > UINT32_MAX - sizeof(uint32_t)) {
            return false;
        }
        bq::fast_inline::site_init_guard guard(&site);
        auto& level_word = bq::fast_inline::site_field<const uint32_t*>(site, offsetof(bq::_api_fast_log_site_handle, level_word));
        const uint32_t* current_level_word = level_word.load_acquire();
        // a zeroed handle (no BQ_FAST_LOG_SITE_INITIALIZER) has a null level_word: also uninitialized
        if (current_level_word && current_level_word != &bq::fast_inline::fast_inline_state<>::no_level) {
            return true;
        }
        bq::array<uint8_t> normalized;
        normalized.fill_uninitialized(format_size + sizeof(uint32_t));
        bq::tools::_type_copy<false>(format, &normalized[0], format_size + sizeof(uint32_t));
        bq::_api_fast_log_site_handle new_site = {};
        if (!bq::api::__api_fast_log_site_init(&new_site, log.get_id(), static_cast<uint8_t>(level),
                category_index, static_cast<uint8_t>(bq::tools::_is_bq_log_format_type<STR>::arg_type),
                reinterpret_cast<const char*>(&normalized[sizeof(uint32_t)]),
                static_cast<uint32_t>(format_size), arg_types, arg_count)) {
            bq::fast_inline::site_field<uint64_t>(site, offsetof(bq::_api_fast_log_site_handle, format_meta_addr)).store_relaxed(fast_log_refused_meta);
            return false;
        }
        // level_word is published last with release order; the inline path reads the meta address and the buffer id
        // relaxed, so they are atomic stores (each changes once, from its initial value, which the inline path refuses)
        bq::fast_inline::site_field<uint64_t>(site, offsetof(bq::_api_fast_log_site_handle, format_meta_addr)).store_relaxed(new_site.format_meta_addr);
        bq::fast_inline::site_field<uint64_t>(site, offsetof(bq::_api_fast_log_site_handle, buffer_id)).store_relaxed(new_site.buffer_id);
        site.log_id = new_site.log_id;
        site.buffer_ptr = new_site.buffer_ptr;
        level_word.store_release(new_site.level_word);
        return true;
    }

    template <typename ARGS, typename STR>
    bq_forceinline bool init_fast_log_site(bq::_api_fast_log_site_handle& site, const bq::log& log,
        uint32_t category_index, bq::log_level level, const STR& format)
    {
        return init_fast_log_site_by_types<STR>(site, log, category_index, level, format,
            fast_log_arg_types<ARGS>::data(), fast_log_arg_types<ARGS>::count);
    }

    // What the macro slow path does next, decided without the arguments, so it exists once per
    // format type instead of once per argument types.
    enum class fast_log_slow_step : uint8_t {
        skip, // the level or category is off: nothing to log
        fallback, // log through do_log
        write // the site is initialized: write a fast record
    };

    template <typename STR>
    bq_noinline fast_log_slow_step fast_log_slow_prepare(bq::_api_fast_log_site_handle& site, const bq::log& log,
        uint32_t category_index, bq::log_level level, const STR& format, const uint8_t* arg_types, uint16_t arg_count)
    {
        if (!log.is_enabled_for(category_index, level)) {
            return fast_log_slow_step::skip;
        }
        const uint32_t* level_word = bq::fast_inline::site_field<const uint32_t*>(site, offsetof(bq::_api_fast_log_site_handle, level_word)).load_acquire();
        if (bq::fast_inline::site_field<uint64_t>(site, offsetof(bq::_api_fast_log_site_handle, format_meta_addr)).load_relaxed() == fast_log_refused_meta) {
            return fast_log_slow_step::fallback;
        }
        const bool inited = level_word != &bq::fast_inline::fast_inline_state<>::no_level;
        if (log.is_stack_trace_enabled_for(level) || (!inited && !init_fast_log_site_by_types(site, log, category_index, level, format, arg_types, arg_count))) {
            return fast_log_slow_step::fallback;
        }
        return fast_log_slow_step::write;
    }

    template <typename ARGS, typename STR>
    bq_noinline bool fast_log_slow(bq::_api_fast_log_site_handle& site, const bq::log& log,
        uint32_t category_index, bq::log_level level, STR format)
    {
        const fast_log_slow_step step = fast_log_slow_prepare(site, log, category_index, level, format,
            fast_log_arg_types<ARGS>::data(), fast_log_arg_types<ARGS>::count);
        if (step == fast_log_slow_step::skip) {
            return false;
        }
        if (step == fast_log_slow_step::write && bq::api::__api_fast_log_write_no_args(&site)) {
            bq::fast_inline::refresh_thread_slot();
            return true;
        }
        return log.do_log(category_index, level, format);
    }

    // by value, so the caller's scalars need not be spilled around the inlined fast path
    template <typename T>
    struct fast_slow_arg {
        typedef bq::condition_type_t<bq::tools::is_type_constexpr_size<bq::decay_t<T>>::value, bq::decay_t<T>, const T&> type;
    };

    // Only what needs the arguments: one fast write and one do_log fallback.
    template <typename ARGS, typename STR, typename First, typename... Args>
    bq_noinline bool fast_log_slow(bq::_api_fast_log_site_handle& site, const bq::log& log,
        uint32_t category_index, bq::log_level level, STR format,
        typename fast_slow_arg<First>::type first, typename fast_slow_arg<Args>::type... args)
    {
        const fast_log_slow_step step = fast_log_slow_prepare(site, log, category_index, level, format,
            fast_log_arg_types<ARGS>::data(), fast_log_arg_types<ARGS>::count);
        if (step == fast_log_slow_step::skip) {
            return false;
        }
        if (step == fast_log_slow_step::write) {
            auto size_seq = bq::tools::make_size_seq<false>(first, args...);
            if (size_seq.get_total() <= UINT32_MAX - sizeof(bq::log_head_fast_def)) {
                auto handle = bq::api::__api_fast_log_write_begin(&site, static_cast<uint32_t>(size_seq.get_total()));
                if (handle.result == bq::enum_buffer_result_code::success) {
                    bq::impl::_do_log_args_fill<false>(handle.args_addr, size_seq, first, args...);
                    bq::api::__api_fast_log_write_finish(&site, handle.args_addr);
                    bq::fast_inline::refresh_thread_slot();
                    return true;
                }
            }
        }
        return log.do_log(category_index, level, format, first, args...);
    }

    // A null terminated char array format decays to a pointer, so the slow path is shared per argument types.
    template <typename STR>
    struct fast_slow_format {
        typedef const STR& type;
        static bq_forceinline bool can_decay(const STR&)
        {
            return false;
        }
    };
    template <typename CHAR, size_t N>
    struct fast_slow_format<CHAR[N]> {
        typedef const CHAR* type;
        static bq_forceinline bool can_decay(const CHAR (&format)[N])
        {
            return format[N - 1] == 0;
        }
    };

    template <typename FILL>
    bq_forceinline bool fast_log_inline(const bq::_api_fast_log_site_handle& site, bq::log_level level,
        uint32_t args_size, const FILL& fill)
    {
        // A stale site field takes the slow path. The ring's release store publishes the record.
        const uint32_t* level_word = bq::fast_inline::site_field<const uint32_t*>(site, offsetof(bq::_api_fast_log_site_handle, level_word)).load_relaxed();
        BQ_UNLIKELY_IF(((*level_word >> static_cast<uint32_t>(level)) & 1U) == 0)
        {
            return false;
        }
        const auto buffer_id = bq::fast_inline::site_field<uint64_t>(site, offsetof(bq::_api_fast_log_site_handle, buffer_id)).load_relaxed();
        const int32_t result = bq::fast_inline::write(buffer_id,
            bq::fast_inline::site_field<uint64_t>(site, offsetof(bq::_api_fast_log_site_handle, format_meta_addr)), args_size, fill);
        BQ_UNLIKELY_IF(result > 0)
        {
            bq::api::__api_fast_log_notify_low_space(&site);
        }
        return result >= 0;
    }

    template <typename ARGS, typename STR>
    bq_forceinline bool fast_log(bq::_api_fast_log_site_handle& site, const bq::log& log,
        uint32_t category_index, bq::log_level level, const STR& format)
    {
        BQ_LIKELY_IF(fast_log_inline(site, level, 0, [](uint8_t*) {}))
        {
            return true;
        }
        BQ_LIKELY_IF(fast_slow_format<STR>::can_decay(format))
        {
            return fast_log_slow<ARGS, typename fast_slow_format<STR>::type>(site, log, category_index, level, format);
        }
        return fast_log_slow<ARGS, const STR&>(site, log, category_index, level, format);
    }

    template <typename ARGS, typename STR, typename First, typename... Args>
    bq_forceinline bool fast_log(bq::_api_fast_log_site_handle& site, const bq::log& log,
        uint32_t category_index, bq::log_level level, const STR& format,
        const First& first, const Args&... args)
    {
        const auto size_seq = bq::tools::make_size_seq<false>(first, args...);
        BQ_LIKELY_IF(size_seq.get_total() <= UINT32_MAX - sizeof(bq::log_head_fast_def)
            && fast_log_inline(site, level, static_cast<uint32_t>(size_seq.get_total()),
                [&](uint8_t* args_addr) { bq::impl::_do_log_args_fill<false>(args_addr, size_seq, first, args...); }))
        {
            return true;
        }
        BQ_LIKELY_IF(fast_slow_format<STR>::can_decay(format))
        {
            return fast_log_slow<ARGS, typename fast_slow_format<STR>::type, First, Args...>(site, log, category_index, level, format, first, args...);
        }
        return fast_log_slow<ARGS, const STR&, First, Args...>(site, log, category_index, level, format, first, args...);
    }

    // A generated category type (log.cat.xxx) derives from log_category_base<CAT_INDEX>.
    template <typename T>
    struct fast_log_category_index {
        static constexpr uint32_t tag = bq::log_category_index<T>::value;
    };

    // BQ_LOG_FAST_*(log, format, args...): category 0
    template <typename STR, typename... Args, bq::enable_if_t<bq::tools::_is_bq_log_format_type<STR>::value, bool> = true>
    bq_forceinline bool fast_log_call(bq::_api_fast_log_site_handle& site, const bq::log& log, bq::log_level level,
        const STR& format, const Args&... args)
    {
        return bq::fast_log<bq::tuple<bq::decay_t<Args>...>>(site, log, 0, level, format, args...);
    }

    // BQ_LOG_FAST_*(log, log.cat.xxx, format, args...): the category is a type, its index a constant
    template <typename CAT, typename STR, typename... Args, bq::enable_if_t<(bq::fast_log_category_index<CAT>::tag != 0), bool> = true>
    bq_forceinline bool fast_log_call(bq::_api_fast_log_site_handle& site, const bq::log& log, bq::log_level level,
        const CAT&, const STR& format, const Args&... args)
    {
        return bq::fast_log<bq::tuple<bq::decay_t<Args>...>>(site, log, bq::fast_log_category_index<CAT>::tag - 1, level, format, args...);
    }

    inline category_log::category_log()
        : log()
    {
    }

    inline category_log::category_log(const log& child_inst)
        : log(child_inst)
    {
    }

    inline size_t category_log::get_categories_count() const
    {
        return categories_name_array_.size();
    }

    inline const bq::array<bq::string>& category_log::get_categories_name_array() const
    {
        return categories_name_array_;
    }

    namespace tools {
        inline log_decoder::log_decoder(const bq::string& log_file_path, const bq::string& priv_key)
        {
            result_ = bq::api::__api_log_decoder_create(log_file_path.c_str(), priv_key.c_str(), &handle_);
            if (result_ != appender_decode_result::success) {
                handle_ = 0xFFFFFFFF;
            }
        }

        inline log_decoder::~log_decoder()
        {
            bq::api::__api_log_decoder_destroy(handle_);
        }

        inline bq::appender_decode_result log_decoder::decode()
        {
            if (result_ != bq::appender_decode_result::success) {
                return result_;
            }
            bq::_api_string_def text;
            decode_text_.clear();
            result_ = bq::api::__api_log_decoder_decode(handle_, &text);
            if (result_ == bq::appender_decode_result::success) {
                decode_text_.insert_batch(decode_text_.begin(), text.str, (size_t)text.len);
            }
            return result_;
        }

        inline bq::appender_decode_result log_decoder::get_last_decode_result() const
        {
            return result_;
        }

        inline const bq::string& log_decoder::get_last_decoded_log_entry() const
        {
            return decode_text_;
        }

        inline bool log_decoder::decode_file(const bq::string& log_file_path, const bq::string& output_file, const bq::string& priv_key)
        {
            return bq::api::__api_log_decode(log_file_path.c_str(), output_file.c_str(), priv_key.c_str());
        }
    }

}

// BQ_LOG_FAST_*: lower latency log.info() and friends, BQ_LOG_FAST_INFO(log, [log.cat.xxx,] format, args...). A call site
// binds the log object, category and format string of its first call and must keep using them; reset_config level and
// category mask changes still apply.
#define BQ_FAST_LOG_SITE_INITIALIZER { 0, 0, 0, nullptr, &bq::fast_inline::fast_inline_state<>::no_level }

#define BQ_LOG_FAST_VERBOSE(log_obj, ...)                                                            \
    do {                                                                                             \
        alignas(8) static bq::_api_fast_log_site_handle bq_fast_site = BQ_FAST_LOG_SITE_INITIALIZER; \
        bq::fast_log_call(bq_fast_site, (log_obj), bq::log_level::verbose, __VA_ARGS__);             \
    } while (false)

#define BQ_LOG_FAST_DEBUG(log_obj, ...)                                                              \
    do {                                                                                             \
        alignas(8) static bq::_api_fast_log_site_handle bq_fast_site = BQ_FAST_LOG_SITE_INITIALIZER; \
        bq::fast_log_call(bq_fast_site, (log_obj), bq::log_level::debug, __VA_ARGS__);               \
    } while (false)

#define BQ_LOG_FAST_INFO(log_obj, ...)                                                               \
    do {                                                                                             \
        alignas(8) static bq::_api_fast_log_site_handle bq_fast_site = BQ_FAST_LOG_SITE_INITIALIZER; \
        bq::fast_log_call(bq_fast_site, (log_obj), bq::log_level::info, __VA_ARGS__);                \
    } while (false)

#define BQ_LOG_FAST_WARNING(log_obj, ...)                                                            \
    do {                                                                                             \
        alignas(8) static bq::_api_fast_log_site_handle bq_fast_site = BQ_FAST_LOG_SITE_INITIALIZER; \
        bq::fast_log_call(bq_fast_site, (log_obj), bq::log_level::warning, __VA_ARGS__);             \
    } while (false)

#define BQ_LOG_FAST_ERROR(log_obj, ...)                                                              \
    do {                                                                                             \
        alignas(8) static bq::_api_fast_log_site_handle bq_fast_site = BQ_FAST_LOG_SITE_INITIALIZER; \
        bq::fast_log_call(bq_fast_site, (log_obj), bq::log_level::error, __VA_ARGS__);               \
    } while (false)

#define BQ_LOG_FAST_FATAL(log_obj, ...)                                                              \
    do {                                                                                             \
        alignas(8) static bq::_api_fast_log_site_handle bq_fast_site = BQ_FAST_LOG_SITE_INITIALIZER; \
        bq::fast_log_call(bq_fast_site, (log_obj), bq::log_level::fatal, __VA_ARGS__);               \
    } while (false)

#if defined(BQ_CPP_20)
// after class log is complete: defines fast_info_detail::fast_impl used by log::fast_*
#include "native_include_bq_log_misc_bq_log_fast_info.h"
#endif
