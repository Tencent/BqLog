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

#include "native_include_bq_log_api_bq_log_api.h"
#include "native_src_bq_common_bq_common.h"
#include "native_include_bq_log_bq_log.h"
#include "native_src_bq_log_log_log_types.h"
#include "native_src_bq_log_log_log_manager.h"
#include "native_src_bq_log_log_log_imp.h"
#include "native_src_bq_log_utils_log_utils.h"
#include "native_src_bq_log_log_appender_appender_file_base.h"
#include "native_src_bq_log_log_appender_appender_console.h"
#include "native_src_bq_log_log_decoder_appender_decoder_manager.h"
#include "native_src_bq_log_log_decoder_appender_decoder_helper.h"
#include "native_src_bq_log_types_buffer_log_buffer.h"
#include "native_src_bq_log_types_meta_meta_registry.h"
#include "native_src_bq_log_types_storage_instance_storage.h"

#ifdef BQ_POSIX
#if BQ_HAS_CRASH_HANDLER
#include <signal.h>
#endif
#include <unistd.h>
#include <pthread.h>
#endif

namespace bq {
    const char* get_bq_log_version();
    BQ_TLS_NON_POD(bq::string, tls_base_dir_cache_0_)
    BQ_TLS_NON_POD(bq::string, tls_base_dir_cache_1_)

    namespace api {
        static_assert(sizeof(uintptr_t) == sizeof(log_imp*), "invalid pointer size");

        BQ_API const char* __api_get_log_version()
        {
            return get_bq_log_version();
        }

        BQ_API bq::recovery_capability __api_get_recovery_capability()
        {
            return log_utils::get_recovery_capability();
        }

        BQ_API uint32_t __api_get_platform_capabilities()
        {
            uint32_t count = 0;
            const platform_capability_row* rows = platform_capability_rows(count);
            uint32_t bits = 0;
            for (uint32_t i = 0; i < count; ++i) {
                if (rows[i].supported_) {
                    bits |= rows[i].bit_;
                }
            }
            return bits;
        }

#if defined(BQ_POSIX) && BQ_HAS_CRASH_HANDLER

        // compatible to siginfo_t or siginfo
        static struct sigaction tmp_action_static;
        using siginfo_ptr_type = function_argument_type_t<decltype(tmp_action_static.sa_sigaction), 1>;

        static struct signal_stack_holder_type {
            char* signal_stack = NULL;
            signal_stack_holder_type()
            {
                signal_stack = (char*)malloc(static_cast<size_t>(SIGSTKSZ));
            }
            ~signal_stack_holder_type()
            {
                free(signal_stack);
            }
        } signal_stack_holder;

        template <int32_t SIG>
        class log_signal_handler {
        public:
            typedef void (*sigaction_func_type)(int32_t, siginfo_ptr_type, void*);

        private:
            static bool registered;
            static struct sigaction original_sigaction;
            static sigaction_func_type handler;

        private:
            static void on_signal(int32_t sig, siginfo_ptr_type info, void* context)
            {
                (void)tmp_action_static;
                struct sigaction tmp;
                sigaction(SIG, &original_sigaction, &tmp);
                registered = false;
                handler(sig, info, context);
                pthread_kill(pthread_self(), sig);
            }

#ifdef BQ_IOS
#if TARGET_OS_TV || TARGET_OS_WATCH
#define BQ_SIGNAL_STACK_SUPPORT 0
#endif
#endif
#ifndef BQ_SIGNAL_STACK_SUPPORT
#define BQ_SIGNAL_STACK_SUPPORT 1
#endif

        public:
            static void set_handler(sigaction_func_type func)
            {
#if BQ_SIGNAL_STACK_SUPPORT
                stack_t ss;
                ss.ss_sp = signal_stack_holder.signal_stack;
                ss.ss_size = static_cast<size_t>(SIGSTKSZ);
                ss.ss_flags = 0;
                if (sigaltstack(&ss, NULL) == -1) {
                    bq::util::log_device_console(log_level::error, "sigaltstack failed");
                }
#endif
                struct sigaction new_sig;
                new_sig.sa_sigaction = on_signal;
                new_sig.sa_flags = SA_RESTART | SA_SIGINFO;
#if BQ_SIGNAL_STACK_SUPPORT
                new_sig.sa_flags |= SA_ONSTACK;
#endif
                sigemptyset(&new_sig.sa_mask);

                int32_t result = 0;
                if (registered) {
                    struct sigaction tmp;
                    result = sigaction(SIG, &new_sig, &tmp);
                } else {
                    result = sigaction(SIG, &new_sig, &original_sigaction);
                }
                if (result == 0) {
                    registered = true;
                    handler = func;
                }
            }
        };

        template <int32_t SIG>
        bool log_signal_handler<SIG>::registered; // false (according to C++ Zero Initialization);
        template <int32_t SIG>
        struct sigaction log_signal_handler<SIG>::original_sigaction;
        template <int32_t SIG>
        typename log_signal_handler<SIG>::sigaction_func_type log_signal_handler<SIG>::handler; // nullptr (according to C++ Zero Initialization);

        static void log_crash_handler(int32_t signal, siginfo_ptr_type info, void*)
        {
            (void)info;
            bq::util::log_device_console(log_level::error, "crash occurred, signal:%" PRId32 ", now try to force flush logs", signal);
            log_manager::instance().force_flush_all();
#ifdef BQ_UNIT_TEST
            bq::_api_string_def stack_trace_str;
            bq::api::__api_get_stack_trace(&stack_trace_str, 0);
            bq::util::log_device_console(log_level::fatal, "crash occurred, signal:%" PRId32 ", Stack, Trace:%s", signal, stack_trace_str.str);
#endif
        }
#endif

        BQ_API void __api_enable_auto_crash_handler()
        {
#if BQ_HAS_CRASH_HANDLER
            log_signal_handler<SIGSEGV>::set_handler(log_crash_handler);
            log_signal_handler<SIGABRT>::set_handler(log_crash_handler);
            log_signal_handler<SIGFPE>::set_handler(log_crash_handler);
            log_signal_handler<SIGILL>::set_handler(log_crash_handler);
            log_signal_handler<SIGTRAP>::set_handler(log_crash_handler);
            log_signal_handler<SIGBUS>::set_handler(log_crash_handler);
#else
            bq::util::log_device_console(log_level::warning, "crash handler is unsupported on this platform, no signal handler was installed");
#endif
        }

        BQ_API uint64_t __api_create_log(const char* log_name_utf8, const char* config_content_utf8, uint32_t category_count, const char* const* category_names_array_utf8)
        {
            bq::array<bq::string> category_names;
            category_names.set_capacity(category_count);
            if (category_count == 0) {
                category_names.push_back("");
            }
            for (uint32_t i = 0; i < category_count; ++i) {
                category_names.push_back(category_names_array_utf8[i]);
            }
            uint64_t log_handle = log_manager::instance().create_log(log_name_utf8, config_content_utf8, category_names);
            return log_handle;
        }

        BQ_API bool __api_log_reset_config(const char* log_name_utf8, const char* config_content_utf8)
        {
            return log_manager::instance().reset_config(log_name_utf8, config_content_utf8);
        }

        static void awake_log_worker(bq::log_imp* log)
        {
            auto& worker = log->get_thread_mode() == log_thread_mode::independent ? log->get_worker() : log_manager::instance().get_public_worker();
            worker.awake();
        }

        BQ_API bq::_api_log_write_handle __api_log_write_begin(uint64_t log_id, uint8_t log_level, uint32_t category_index, uint8_t format_string_type, uint32_t format_str_bytes_len, const void* format_str_data, uint32_t args_data_bytes_len)
        {
            auto log = bq::log_manager::get_log_by_id(log_id);
            if (!log) {
                bq::_api_log_write_handle handle;
                handle.result = enum_buffer_result_code::err_buffer_not_inited;
                return handle;
            }
            const auto& thread_info = bq::get_log_thread_info();

            uint32_t length_without_ext_info = static_cast<uint32_t>(sizeof(bq::_log_entry_head_def) + static_cast<uint32_t>(bq::align_4(format_str_bytes_len)) + args_data_bytes_len);
            uint32_t ext_info_length = static_cast<uint32_t>(sizeof(_log_entry_ext_head_def) + thread_info.thread_name_len_);
            auto epoch_ms = bq::platform::high_performance_epoch_ms();

            bq::_api_log_write_handle handle;
            bool ext_info_reserved = true;
            if (log->get_thread_mode() == log_thread_mode::sync) {
                handle.result = enum_buffer_result_code::success;
                handle.format_data_addr = log->get_sync_buffer(length_without_ext_info + ext_info_length) + sizeof(_log_entry_head_def);
            } else {
                auto& log_buffer = log->get_buffer();
                auto write_handle = log_buffer.alloc_write_chunk(length_without_ext_info, ext_info_length, epoch_ms);
                bool need_awake_worker = (write_handle.result == enum_buffer_result_code::err_not_enough_space || write_handle.result == enum_buffer_result_code::err_wait_and_retry || write_handle.low_space_flag);
                if (need_awake_worker) {
                    awake_log_worker(log);
                }
                while (write_handle.result == enum_buffer_result_code::err_wait_and_retry) {
                    bq::platform::thread::yield();
                    log_buffer.commit_write_chunk(write_handle);
                    write_handle = log_buffer.alloc_write_chunk(length_without_ext_info, ext_info_length, epoch_ms);
                }
                ext_info_reserved = write_handle.ext_info_reserved;
                handle.result = write_handle.result;
                handle.format_data_addr = write_handle.data_addr + sizeof(_log_entry_head_def);
                if (write_handle.result != enum_buffer_result_code::success) {
                    log_buffer.commit_write_chunk(write_handle);
                    return handle;
                }
            }

            uint8_t* chunk_data_ptr = handle.format_data_addr - sizeof(_log_entry_head_def);
            bq::_log_entry_head_def* head = reinterpret_cast<bq::_log_entry_head_def*>(chunk_data_ptr);
#if defined(BQ_LOG_BUFFER_DEBUG)
            // 8 bytes alignment to ensure best performance and avoid SIG_BUS on some platforms
            assert((((uintptr_t)(&(head->timestamp_epoch))) & 0x7) == 0 && "log buffer alignment error");
#endif
            head->timestamp_epoch = epoch_ms;
            // 0: no ext info in the record, the reader takes the thread info from the HP block
            head->ext_info_offset = ext_info_reserved ? length_without_ext_info : 0;
            head->level = log_level;
            head->category_idx = category_index;
            head->log_format_str_type = format_string_type;
            head->log_thread_id = thread_info.thread_id_;
            head->log_format_data_len = format_str_bytes_len;
            head->format_hash = 0;
            if (format_str_data) {
                switch (format_string_type) {
                case static_cast<uint8_t>(log_arg_type_enum::string_utf8_type):
                case static_cast<uint8_t>(log_arg_type_enum::string_utf16_type):
                    head->format_hash = bq::util::bq_memcpy_with_hash(handle.format_data_addr, format_str_data, format_str_bytes_len);
                    break;
                case static_cast<uint8_t>(log_arg_type_enum::string_utf32_type):
                    bq::tools::_serialize_str_helper_by_encode<char32_t>::c_style_string_copy(handle.format_data_addr, static_cast<const char32_t*>(format_str_data), format_str_bytes_len);
                    break;
                default:
                    assert(false && "unsupported format string type");
                }
            }
            return handle;
        }

        BQ_API void __api_log_write_finish(uint64_t log_id, bq::_api_log_write_handle write_handle)
        {
            auto log = bq::log_manager::get_log_by_id(log_id);
            if (!log) {
                assert(false && "commit invalid log buffer");
                return;
            }
            uint8_t* chunk_data_ptr = write_handle.format_data_addr - sizeof(_log_entry_head_def);
            bq::_log_entry_head_def* head = reinterpret_cast<bq::_log_entry_head_def*>(chunk_data_ptr);
            if (head->ext_info_offset != 0) {
                bq::_log_entry_ext_head_def* ext_info = reinterpret_cast<bq::_log_entry_ext_head_def*>(chunk_data_ptr + head->ext_info_offset);
                // initialized in __api_log_write_begin on the same thread
                const auto& thread_info = bq::get_log_thread_info();
                memcpy(&ext_info->thread_name_len_, &thread_info.thread_name_len_, sizeof(thread_info.thread_name_len_));
                if (thread_info.thread_name_len_ > 0) {
                    memcpy((uint8_t*)ext_info + sizeof(_log_entry_ext_head_def), thread_info.thread_name_, thread_info.thread_name_len_);
                }
            }

            if (log->get_thread_mode() == log_thread_mode::sync) {
                log->sync_process(true);
            } else {
                bq::log_buffer_write_handle handle;
                handle.data_addr = write_handle.format_data_addr - sizeof(_log_entry_head_def);
                handle.result = write_handle.result;
                auto& log_buffer = log->get_buffer();
                log_buffer.commit_write_chunk(handle);
            }
        }

        BQ_API bool __api_fast_log_site_init(bq::_api_fast_log_site_handle* site, uint64_t log_id,
            uint8_t level, uint32_t category_idx, uint8_t format_type, const char* format,
            uint32_t format_size, const uint8_t* arg_types, uint16_t arg_count)
        {
            if (!site) {
                return false;
            }
            auto* log = bq::log_manager::get_log_by_id(log_id);
            if (!log || log->get_thread_mode() == log_thread_mode::sync) {
                return false;
            }
            const uint32_t* level_word = log->get_fast_level_word(category_idx);
            if (!level_word) {
                return false;
            }
            auto& buffer = log->get_buffer();
            const auto* meta = buffer.register_fast_log_format(format, format_size, level, category_idx,
                format_type, arg_types, arg_count);
            if (!meta) {
                return false;
            }
            site->format_meta_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(meta));
            site->buffer_id = buffer.get_id();
            site->log_id = log_id;
            site->buffer_ptr = &buffer;
            site->level_word = level_word;
            return true;
        }

        BQ_API void __api_fast_log_notify_low_space(const bq::_api_fast_log_site_handle* site);

        static bq_forceinline bq::log_buffer::log_tls_buffer_info* get_fast_log_tls_info(
            bq::log_buffer* buffer)
        {
            auto& tls_info = log_tls_info__get_direct().get_buffer_info(buffer);
            tls_info.fast_mode_ = true;
            // the inline fast path relies on buffer being this thread's current one afterwards
            return buffer->ensure_fast_hp_block(tls_info) ? &tls_info : nullptr;
        }

        static bq_forceinline void fill_fast_log_head(uint8_t* data_addr, uint64_t meta_addr)
        {
            auto& head = *reinterpret_cast<bq::log_head_fast_def*>(data_addr);
            head.timestamp_epoch = log_head_base_def::set_fast(bq::platform::high_performance_epoch_ms());
            head.format_meta_addr = meta_addr;
        }

        BQ_API bool __api_fast_log_write_no_args(const bq::_api_fast_log_site_handle* site)
        {
            auto* buffer = static_cast<bq::log_buffer*>(site->buffer_ptr);
            auto* tls_info = get_fast_log_tls_info(buffer);
            if (!tls_info) {
                return false;
            }
            auto* block = tls_info->cur_block_;
            auto write_handle = block->get_buffer().alloc_write_chunk(
                static_cast<uint32_t>(sizeof(log_head_fast_def)));
            if (write_handle.result != enum_buffer_result_code::success) {
                return false;
            }
            fill_fast_log_head(write_handle.data_addr, site->format_meta_addr);
            block->get_buffer().commit_write_chunk(write_handle);
            if (write_handle.low_space_flag) {
                __api_fast_log_notify_low_space(site);
            }
            return true;
        }

        BQ_API bq::_api_fast_log_write_handle __api_fast_log_write_begin(
            const bq::_api_fast_log_site_handle* site, uint32_t args_size)
        {
            bq::_api_fast_log_write_handle handle = {};
            handle.result = enum_buffer_result_code::err_fast_path_failed;
            auto* buffer = static_cast<bq::log_buffer*>(site->buffer_ptr);
            auto* tls_info = get_fast_log_tls_info(buffer);
            if (!tls_info) {
                return handle;
            }
            auto* block = tls_info->cur_block_;
            auto write_handle = block->get_buffer().alloc_write_chunk(
                args_size + static_cast<uint32_t>(sizeof(log_head_fast_def)));
            handle.result = write_handle.result;
            if (handle.result != enum_buffer_result_code::success) {
                return handle;
            }
            fill_fast_log_head(write_handle.data_addr, site->format_meta_addr);
            handle.args_addr = write_handle.data_addr + sizeof(log_head_fast_def);
            if (write_handle.low_space_flag) {
                __api_fast_log_notify_low_space(site);
            }
            return handle;
        }

        BQ_API void __api_fast_log_write_finish(
            const bq::_api_fast_log_site_handle* site, uint8_t* args_addr)
        {
            bq::log_buffer_write_handle write_handle;
            write_handle.data_addr = args_addr - sizeof(bq::log_head_fast_def);
            write_handle.result = enum_buffer_result_code::success;
            auto* buffer = static_cast<bq::log_buffer*>(site->buffer_ptr);
            auto* block = log_tls_info__get_direct().get_buffer_info_directly(buffer).cur_block_;
            block->get_buffer().commit_write_chunk(write_handle);
        }

        BQ_API uint64_t __api_get_log_buffer_id(uint64_t log_id)
        {
            auto* log = bq::log_manager::get_log_by_id(log_id);
            if (!log || log->get_thread_mode() == log_thread_mode::sync) {
                return 0;
            }
            return log->get_buffer().get_id();
        }

        BQ_API uint64_t __api_fast_meta_register(uint8_t level, uint32_t category_idx, uint8_t format_type,
            const char* format, uint32_t format_size, const uint8_t* arg_types, uint16_t arg_count)
        {
            const auto* meta = bq::meta_registry::instance().register_format(format, format_size, level,
                category_idx, format_type, arg_types, arg_count);
            return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(meta));
        }

        BQ_API bool __api_fast_log_write_no_args_by_id(uint64_t log_id, uint64_t meta_addr)
        {
            auto* log = bq::log_manager::get_log_by_id(log_id);
            if (!log || log->get_thread_mode() == log_thread_mode::sync) {
                return false;
            }
            auto& buffer = log->get_buffer();
            auto* tls_info = get_fast_log_tls_info(&buffer);
            if (!tls_info) {
                return false;
            }
            auto* block = tls_info->cur_block_;
            auto write_handle = block->get_buffer().alloc_write_chunk(
                static_cast<uint32_t>(sizeof(log_head_fast_def)));
            if (write_handle.result != enum_buffer_result_code::success) {
                return false;
            }
            fill_fast_log_head(write_handle.data_addr, meta_addr);
            block->get_buffer().commit_write_chunk(write_handle);
            if (write_handle.low_space_flag) {
                __api_fast_log_notify_low_space_by_id(log_id);
            }
            return true;
        }

        BQ_API bq::_api_fast_log_write_handle __api_fast_log_write_begin_by_id(
            uint64_t log_id, uint64_t meta_addr, uint32_t args_size)
        {
            bq::_api_fast_log_write_handle handle = {};
            handle.result = enum_buffer_result_code::err_fast_path_failed;
            auto* log = bq::log_manager::get_log_by_id(log_id);
            if (!log || log->get_thread_mode() == log_thread_mode::sync) {
                return handle;
            }
            auto& buffer = log->get_buffer();
            auto* tls_info = get_fast_log_tls_info(&buffer);
            if (!tls_info) {
                return handle;
            }
            auto* block = tls_info->cur_block_;
            auto write_handle = block->get_buffer().alloc_write_chunk(
                args_size + static_cast<uint32_t>(sizeof(log_head_fast_def)));
            handle.result = write_handle.result;
            if (handle.result != enum_buffer_result_code::success) {
                return handle;
            }
            fill_fast_log_head(write_handle.data_addr, meta_addr);
            handle.args_addr = write_handle.data_addr + sizeof(log_head_fast_def);
            if (write_handle.low_space_flag) {
                __api_fast_log_notify_low_space_by_id(log_id);
            }
            return handle;
        }

        BQ_API void __api_fast_log_write_finish_by_id(uint64_t log_id, uint8_t* args_addr)
        {
            auto* log = bq::log_manager::get_log_by_id(log_id);
            if (!log) {
                return; // finish never runs on a failed begin
            }
            auto& buffer = log->get_buffer();
            bq::log_buffer_write_handle write_handle;
            write_handle.data_addr = args_addr - sizeof(bq::log_head_fast_def);
            write_handle.result = enum_buffer_result_code::success;
            auto* block = log_tls_info__get_direct().get_buffer_info_directly(&buffer).cur_block_;
            block->get_buffer().commit_write_chunk(write_handle);
        }

        BQ_API void __api_fast_log_notify_low_space_by_id(uint64_t log_id)
        {
            auto* log = bq::log_manager::get_log_by_id(log_id);
            if (log) {
                awake_log_worker(log);
            }
        }

        // Version 4 headers differ only in writing epoch milliseconds, which the consumer still reads.
        static constexpr uint32_t oldest_fast_log_layout_version = 4;

        BQ_API bool __api_fast_log_get_layout(bq::_api_fast_log_layout* out_layout, uint32_t layout_version)
        {
            if (!out_layout || layout_version < oldest_fast_log_layout_version || layout_version > BQ_FAST_LOG_LAYOUT_VERSION) {
                return false;
            }
            memset(out_layout, 0, sizeof(*out_layout));
            out_layout->struct_size = static_cast<uint32_t>(sizeof(*out_layout));
            out_layout->layout_version = layout_version;
            bq::siso_ring_buffer::fill_fast_log_layout(*out_layout);
            return true;
        }

        BQ_API void __api_fast_log_bind_thread_state(bq::_api_fast_log_thread_state* state)
        {
            if (!state) {
                return;
            }
            log_tls_info__get_direct().bind_fast_state(state);
        }

        BQ_API void __api_fast_log_notify_low_space(const bq::_api_fast_log_site_handle* site)
        {
            auto* log = bq::log_manager::get_log_by_id(site->log_id);
            if (log) {
                awake_log_worker(log);
            }
        }

        BQ_API void __api_set_appender_enable(uint64_t log_id, const char* appender_name, bool enable)
        {
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (log) {
                log->set_appender_enable(appender_name, enable);
            }
        }

        BQ_API uint32_t __api_get_logs_count()
        {
            return bq::log_manager::instance().get_logs_count();
        }

        BQ_API uint64_t __api_get_log_id_by_index(uint32_t index)
        {
            bq::log_imp* log = bq::log_manager::instance().get_log_by_index(index);
            if (log) {
                return log->id();
            }
            return 0;
        }

        BQ_API bool __api_get_log_name_by_id(uint64_t log_id, bq::_api_string_def* name_ptr)
        {
            if (!name_ptr) {
                return false;
            }
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (log) {
                const auto& name = log->get_name();
                name_ptr->str = name.c_str();
                name_ptr->len = (uint32_t)name.size();
                return true;
            }
            return false;
        }

        BQ_API uint32_t __api_get_log_categories_count(uint64_t log_id)
        {
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (log) {
                return log->get_categories_count();
            }
            return 0;
        }

        BQ_API bool __api_get_log_category_name_by_index(uint64_t log_id, uint32_t category_index, bq::_api_string_def* category_name_ptr)
        {
            if (!category_name_ptr) {
                return false;
            }
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (!log) {
                return false;
            }
            uint32_t count = log->get_categories_count();
            if (category_index >= count) {
                return false;
            }
            const auto& category_name_str = log->get_category_name_by_index(category_index);
            category_name_ptr->str = category_name_str.c_str();
            category_name_ptr->len = (uint32_t)category_name_str.size();
            return true;
        }

        BQ_API const uint32_t* __api_get_log_merged_log_level_bitmap_by_log_id(uint64_t log_id)
        {
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (log) {
                return log->merged_log_level_bitmap_.get_bitmap_ptr();
            }
            return nullptr;
        }

        BQ_API const uint8_t* __api_get_log_category_masks_array_by_log_id(uint64_t log_id)
        {
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (!log || log->get_categories_count() == 0) {
                return nullptr;
            }
            return &(log->categories_mask_array_[0]);
        }

        BQ_API const uint32_t* __api_get_log_print_stack_level_bitmap_by_log_id(uint64_t log_id)
        {
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (log) {
                return log->print_stack_level_bitmap_.get_bitmap_ptr();
            }
            return nullptr;
        }

        BQ_API const uint32_t* __api_get_log_category_level_words_by_log_id(uint64_t log_id)
        {
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (!log || log->fast_level_words_.is_empty()) {
                return nullptr;
            }
            return &log->fast_level_words_[0];
        }

        BQ_API void __api_log_device_console(bq::log_level level, const char* content)
        {
            bq::util::log_device_console_plain_text(level, content);
        }

        BQ_API void __api_force_flush(uint64_t log_id)
        {
            if (0 == log_id) {
                bq::log_manager::instance().force_flush_all();
            } else {
                bq::log_manager::instance().force_flush(log_id);
            }
        }

        BQ_API const char* __api_get_file_base_dir(int32_t base_dir_type)
        {
            bq::string& cache = (base_dir_type == 0) ? tls_base_dir_cache_0_.get() : tls_base_dir_cache_1_.get();
            if (!bq::platform::try_get_base_dir(base_dir_type, cache)) {
                cache.clear();
            }
            return cache.c_str();
        }

        BQ_API bq::appender_decode_result __api_log_decoder_create(const char* log_file_path, const char* priv_key, uint32_t* out_handle)
        {
            return bq::appender_decoder_manager::instance().create_decoder(log_file_path, priv_key, *out_handle);
        }

        BQ_API bq::appender_decode_result __api_log_decoder_decode(uint32_t handle, bq::_api_string_def* out_decoded_log_text)
        {
            const bq::string* decoded_text;
            auto result = bq::appender_decoder_manager::instance().decode_single_item(handle, decoded_text);
            if (result == bq::appender_decode_result::success) {
                out_decoded_log_text->str = decoded_text->c_str();
                out_decoded_log_text->len = (uint32_t)decoded_text->size();
            }
            return result;
        }

        BQ_API void __api_log_decoder_destroy(uint32_t handle)
        {
            bq::appender_decoder_manager::instance().destroy_decoder(handle);
        }

        BQ_API bool __api_log_decode(const char* in_file_path, const char* out_file_path, const char* priv_key)
        {
            return appender_decoder_helper::decode(in_file_path, out_file_path, priv_key);
        }

        BQ_API void __api_register_console_callbacks(bq::type_func_ptr_console_callback on_console_callback)
        {
            appender_console::register_console_callback(on_console_callback);
        }

        BQ_API void __api_unregister_console_callbacks(bq::type_func_ptr_console_callback on_console_callback)
        {
            appender_console::unregister_console_callback(on_console_callback);
        }

        BQ_API void __api_set_console_buffer_enable(bool enable)
        {
            appender_console::set_console_buffer_enable(enable);
        }

        BQ_API void __api_reset_base_dir(int32_t base_dir_type, const char* dir)
        {
            if (0 == base_dir_type) {
                return common_global_vars::get().base_dir_init_inst_.set_base_dir_0(dir);
            } else if (1 == base_dir_type) {
                return common_global_vars::get().base_dir_init_inst_.set_base_dir_1(dir);
            } else {
                bq::util::log_device_console(bq::log_level::warning, "[reset_base_dir] unknown base dir type:%" PRId32, base_dir_type);
            }
        }

        BQ_API bool __api_fetch_and_remove_console_buffer(bq::type_func_ptr_console_buffer_fetch_callback on_console_callback, const void* pass_through_param)
        {
            return appender_console::fetch_and_remove_from_console_buffer(on_console_callback, pass_through_param);
        }

        BQ_API void __api_take_snapshot_string(uint64_t log_id, const char* time_zone_config_utf8, bq::_api_string_def* out_snapshot_string)
        {
            // An empty string when the log does not exist; callers read str and len unconditionally.
            out_snapshot_string->str = "";
            out_snapshot_string->len = 0;
            bq::log_manager::instance().force_flush(log_id);
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (!log) {
                return;
            }
            const bq::string& result = log->take_snapshot_string(time_zone_config_utf8);
            out_snapshot_string->str = result.c_str();
            out_snapshot_string->len = (uint32_t)result.size();
        }

        BQ_API void __api_release_snapshot_string(uint64_t log_id, bq::_api_string_def* snapshot_string)
        {
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (!log) {
                return;
            }
            snapshot_string->len = 0;
            snapshot_string->str = nullptr;
            log->release_snapshot_string();
        }

        BQ_API void __api_get_stack_trace(bq::_api_string_def* out_name_ptr, uint32_t skip_frame_count)
        {
            const char* str;
            uint32_t len;
            bq::platform::get_stack_trace(skip_frame_count, str, len);
            out_name_ptr->str = str;
            out_name_ptr->len = len;
        }

        BQ_API void __api_get_stack_trace_utf16(bq::_api_u16string_def* out_name_ptr, uint32_t skip_frame_count)
        {
            const char16_t* str;
            uint32_t len;
            bq::platform::get_stack_trace_utf16(skip_frame_count, str, len);
            out_name_ptr->str = str;
            out_name_ptr->len = len;
        }

#if defined(BQ_UNIT_TEST) || defined(BQ_MULTI_INSTANCE_TEST)
        BQ_API bool __api_test_get_storage_report(uint64_t log_id, uint32_t* out_instance, bool* out_lp_mapped, bool* out_hp_mapped)
        {
            bq::log_imp* log = bq::log_manager::get_log_by_id(log_id);
            if (!log) {
                return false;
            }
            auto* inst = bq::instance_storage::get();
            *out_instance = inst ? inst->index() : UINT32_MAX;
            *out_lp_mapped = log->get_buffer().is_lp_memory_mapped();
            *out_hp_mapped = log->get_buffer().is_first_hp_group_memory_mapped();
            return true;
        }
#endif

        BQ_API void __api_set_secure_random_source(bq::type_func_ptr_secure_random_source fn)
        {
            bq::encryption::set_secure_random_source(fn);
        }

        BQ_API bool __api_has_secure_random_source()
        {
            return bq::encryption::has_secure_random_source();
        }
    }
}
